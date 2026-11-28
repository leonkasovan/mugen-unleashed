<#
.SYNOPSIS
    Download a file with BITS, Windows' own transfer service, showing progress.

.DESCRIPTION
    Used by the port build scripts instead of curl.exe. BITS is part of
    Windows: it follows HTTP redirects, uses the system proxy, and retries a
    transfer from where it stopped when the connection drops. The job is
    given a stable display name, so a run that is interrupted leaves the job
    in the BITS queue and the next run resumes it instead of starting over.

    BITS is not always usable. Hosted CI runners ship it disabled, and
    Start-BitsTransfer then fails immediately with "the service cannot be
    started" -- which is how every port's first download died on
    windows-2022, nine seconds in, before anything was fetched. So there are
    three providers, tried in this order:

      1. BITS                     -- resumable, no external program at all
      2. curl.exe                 -- every Windows since 1803 carries it
      3. Invoke-WebRequest        -- pure PowerShell, no external program

    The third exists for a host where neither BITS nor curl.exe can be used
    (a stripped Windows image, an AppLocker policy that blocks curl.exe). It
    is the slowest of the three -- it reports no progress and buffers through
    the HTTP stack rather than streaming -- but it needs nothing that
    PowerShell itself does not provide. Every caller verifies a pinned SHA-256
    afterwards whichever provider ran, so a truncated transfer cannot pass.

    Set MUGEN_NO_BITS=1 to skip BITS (that is also how the curl fallback is
    tested on a machine where BITS works); MUGEN_NO_CURL=1 skips curl.exe and
    so exercises Invoke-WebRequest.

.PARAMETER TimeoutSeconds
    Turn a transfer that has made no progress for this long into a failed
    attempt, so a dead connection cannot hang a build forever.

.PARAMETER Quiet
    Print errors only. Used by the repository-root build.bat, which reports
    each download once in its own format.

    Progress is printed as a percentage line every couple of seconds; a
    transfer that makes no progress for -StallSeconds is abandoned but its
    job is kept, so rerunning the build resumes it.

.PARAMETER Url
    Source URL. BITS supports HTTP and HTTPS.

.PARAMETER Destination
    Full path of the file to write. The parent directory must exist.

.PARAMETER Attempts
    Attempts after a hard failure (a BITS job that ends in Error/Cancelled
    or a stalled transfer). Transient network errors are retried by BITS
    itself and do not consume an attempt.

.PARAMETER StallSeconds
    How long a transfer may make no progress before the run gives up.

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File tools\download.ps1 `
        -Url https://example.invalid/x.zip -Destination C:\cache\x.zip
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Url,
    [Parameter(Mandatory = $true)][string]$Destination,
    [int]$Attempts = 3,
    [int]$StallSeconds = 600,
    [int]$TimeoutSeconds = 3600,
    [switch]$Quiet
)

$ErrorActionPreference = 'Stop'
$Destination = [IO.Path]::GetFullPath($Destination)

# Not informational chatter: a silent transfer with no progress output is
# indistinguishable from a hang, so the stages print unless -Quiet is given.
function Write-Note([string]$text) {
    if (-not $Quiet) { Write-Output $text }
}

$leaf = Split-Path -Leaf $Destination
$jobName = 'mugen-' + $leaf

function Format-MB([double]$bytes) {
    return ($bytes / 1MB).ToString('N1', [Globalization.CultureInfo]::InvariantCulture) + ' MB'
}

# True when a BITS transfer can actually be started. A disabled service makes
# Get-BitsTransfer throw; a stopped-but-startable one succeeds and starts it.
#
# The messages go to Write-Host, not Write-Output: everything a function writes
# to the output stream joins its return value, so a Write-Output here turned the
# result into @('...', $false) -- an array is truthy, -not made it false, and the
# fallback was skipped even though BITS was unusable.
function Test-BitsAvailable {
    if ($env:MUGEN_NO_BITS -eq '1') {
        Write-Host '    BITS disabled by MUGEN_NO_BITS=1'
        return $false
    }
    try {
        Get-BitsTransfer -ErrorAction Stop | Out-Null
        return $true
    } catch {
        Write-Host ('    BITS unavailable: {0}' -f $_.Exception.Message)
        return $false
    }
}

# curl.exe ships with Windows (System32, since 1803). --retry covers the
# transient failures BITS would have absorbed; there is no resume here because
# a stale partial is a worse failure mode than re-fetching, and every caller
# checks a pinned hash anyway.
function Get-CurlPath {
    if ($env:MUGEN_NO_CURL -eq '1') { return $null }
    $curl = Join-Path $env:SystemRoot 'System32\curl.exe'
    if (Test-Path -LiteralPath $curl) { return $curl }
    $found = Get-Command 'curl.exe' -ErrorAction SilentlyContinue
    if ($null -ne $found) { return $found.Source }
    return $null
}

function Invoke-CurlDownload {
    param([string]$Curl, [string]$Url, [string]$Destination)

    $partial = $Destination + '.part'
    if (Test-Path -LiteralPath $partial) { Remove-Item -LiteralPath $partial -Force }

    Write-Note ('    downloading {0} (curl.exe)' -f (Split-Path -Leaf $Destination))
    Write-Note ('    {0}' -f $Url)
    # --show-error keeps a failure legible even when the meter is off;
    # --no-progress-meter is what -Quiet turns the meter off with (curl writes
    # it to stderr, so it would otherwise leak through a quiet caller).
    $curlArgs = @('--location', '--fail', '--retry', '5', '--retry-delay', '5',
        '--retry-connrefused', '--show-error', '--output', $partial, $Url)
    if ($Quiet) { $curlArgs = @('--no-progress-meter') + $curlArgs }
    & $Curl @curlArgs
    if ($LASTEXITCODE -ne 0) {
        if (Test-Path -LiteralPath $partial) { Remove-Item -LiteralPath $partial -Force }
        throw ('curl.exe exited {0}' -f $LASTEXITCODE)
    }
    if (-not (Test-Path -LiteralPath $partial)) { throw 'curl.exe reported success but wrote no file' }
    Move-Item -LiteralPath $partial -Destination $Destination -Force
    Write-Note ('    downloaded {0}' -f (Format-MB ([double](Get-Item -LiteralPath $Destination).Length)))
}

# Last resort: PowerShell's own HTTP client, for a host where BITS is disabled
# and curl.exe is absent or blocked by policy. -UseBasicParsing keeps it
# working on a Server Core image without the IE engine; the partial file is
# moved into place only after the write is complete, so a caller's SHA-256
# check never sees a half-written destination.
function Invoke-WebRequestDownload {
    param([string]$Url, [string]$Destination, [int]$TimeoutSeconds)

    $partial = $Destination + '.part'
    if (Test-Path -LiteralPath $partial) { Remove-Item -LiteralPath $partial -Force }

    Write-Note ('    downloading {0} (Invoke-WebRequest)' -f (Split-Path -Leaf $Destination))
    Write-Note ('    {0}' -f $Url)
    $ProgressPreference = 'SilentlyContinue'
    Invoke-WebRequest -UseBasicParsing -Uri $Url -OutFile $partial -TimeoutSec $TimeoutSeconds
    if (-not (Test-Path -LiteralPath $partial)) {
        throw 'Invoke-WebRequest reported success but wrote no file'
    }
    Move-Item -LiteralPath $partial -Destination $Destination -Force
    Write-Note ('    downloaded {0}' -f (Format-MB ([double](Get-Item -LiteralPath $Destination).Length)))
}

# A job left in the queue by an earlier run is reused when it belongs to this
# URL. Jobs in a terminal error state, or for a different URL, are discarded.
function Find-ReusableJob {
    param([string]$Name, [string]$Source)

    $job = Get-BitsTransfer -Name $Name -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($null -eq $job) { return $null }
    if ($job.Description -ne $Source) {
        Remove-BitsTransfer -BitsJob $job -ErrorAction SilentlyContinue
        return $null
    }
    if ($job.JobState -eq 'Transferred') { return $job }
    if (@('Connecting', 'Queued', 'Transferring', 'TransientError', 'Suspended') -contains $job.JobState) {
        return $job
    }
    Remove-BitsTransfer -BitsJob $job -ErrorAction SilentlyContinue
    return $null
}

# Waits for a job, printing progress. Returns 'done' or 'stalled'; any
# terminal error is thrown.
function Wait-BitsJob {
    param([object]$Job, [int]$StallSeconds)

    $lastBytes = -1.0
    $lastChange = Get-Date
    $connectingSince = $null
    while ($true) {
        $state = $Job.JobState
        if ($state -eq 'Transferred') { return 'done' }
        if ($state -eq 'Error' -or $state -eq 'Cancelled') {
            throw ('BITS job ended as {0}: {1}' -f $state, $Job.ErrorDescription)
        }
        if ($state -eq 'Connecting') {
            if ($null -eq $connectingSince) { $connectingSince = Get-Date }
            if (((Get-Date) - $connectingSince).TotalSeconds -ge 60) { return 'stalled' }
        } else {
            $connectingSince = $null
        }
        if ($state -eq 'Suspended') {
            Resume-BitsTransfer -BitsJob $Job | Out-Null
        } else {
            $done = [double]$Job.BytesTransferred
            $total = [double]$Job.BytesTotal
            if ($done -ne $lastBytes) {
                $lastBytes = $done
                $lastChange = Get-Date
            } elseif (((Get-Date) - $lastChange).TotalSeconds -ge $StallSeconds) {
                return 'stalled'
            }
            if ($state -eq 'Transferring' -and $total -gt 0) {
                $pct = [int](100 * $done / $total)
                Write-Host ('    {0,3}%  {1} of {2}' -f $pct, (Format-MB $done), (Format-MB $total))
            }
        }
        Start-Sleep -Seconds 2
        $next = Get-BitsTransfer -JobId $Job.JobId -ErrorAction SilentlyContinue
        if ($null -eq $next) { throw 'the BITS job disappeared from the queue' }
        $Job = $next
    }
}

# One attempt of a provider, retried by the caller, which throws when every
# attempt failed. It must not return a value: the notes it prints join the
# output stream, and an array holding a note plus $false is still truthy -- the
# same trap Test-BitsAvailable documents below.
function Invoke-DownloadAttempts {
    param([string]$Name, [scriptblock]$Body)

    for ($try = 1; $try -le $Attempts; $try++) {
        try {
            & $Body
            return
        } catch {
            Write-Note ('    attempt {0} failed: {1}' -f $try, $_.Exception.Message)
        }
        if ($try -lt $Attempts) { Start-Sleep -Seconds 3 }
    }
    Write-Note ('    {0} could not fetch {1}' -f $Name, $Url)
    throw ('{0} failed after {1} attempts' -f $Name, $Attempts)
}

# The providers, strongest first. One that is unusable here (BITS disabled,
# curl.exe absent or MUGEN_NO_CURL=1) is skipped, and one that runs but cannot
# fetch moves on to the next -- a blocked or broken command never ends the
# download while an alternative exists. The caller still checks its pinned
# SHA-256, so a provider that lies about success is caught either way.
$curlPath = Get-CurlPath

if (Test-BitsAvailable) {
    try {
        Invoke-DownloadAttempts -Name 'BITS' -Body {
            Write-Note ('    downloading {0} (attempt {1} of {2}, BITS)' -f $leaf, $try, $Attempts)
            Write-Note ('    {0}' -f $Url)
            $job = Find-ReusableJob -Name $jobName -Source $Url
            if ($null -ne $job) {
                Write-Note '    resuming the queued BITS transfer'
            } else {
                $job = Start-BitsTransfer -Source $Url -Destination $Destination -Asynchronous `
                    -DisplayName $jobName -Description $Url
            }
            $result = Wait-BitsJob -Job $job -StallSeconds $StallSeconds
            if ($result -eq 'stalled') {
                $current = Get-BitsTransfer -JobId $job.JobId -ErrorAction SilentlyContinue
                if ($null -ne $current -and [double]$current.BytesTransferred -gt 0) {
                    Write-Note ('    stalled after {0}; the BITS job was kept, so a rerun resumes it' -f
                        (Format-MB ([double]$current.BytesTransferred)))
                } else {
                    if ($null -ne $current) { Remove-BitsTransfer -BitsJob $current -ErrorAction SilentlyContinue }
                }
                throw 'the transfer stalled'
            }
            Complete-BitsTransfer -BitsJob $job
            Write-Note ('    downloaded {0}' -f (Format-MB ([double](Get-Item -LiteralPath $Destination).Length)))
        }
        exit 0
    } catch { }
}

if ($null -ne $curlPath) {
    try {
        Invoke-DownloadAttempts -Name 'curl.exe' -Body {
            Invoke-CurlDownload -Curl $curlPath -Url $Url -Destination $Destination
        }
        exit 0
    } catch { }
} else {
    Write-Note '    curl.exe not used (absent on this host, or MUGEN_NO_CURL=1)'
}

try {
    Invoke-DownloadAttempts -Name 'Invoke-WebRequest' -Body {
        Invoke-WebRequestDownload -Url $Url -Destination $Destination -TimeoutSeconds $TimeoutSeconds
    }
    exit 0
} catch { }

Write-Output ('error: download failed after {0} attempts: {1}' -f $Attempts, $Url)
exit 1
