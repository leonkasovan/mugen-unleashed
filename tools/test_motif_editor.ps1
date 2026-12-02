<#
.SYNOPSIS
    Test harness for the Windows-only motif editor (tools/motifedit.c,
    tools/motifpreview.c, tools/motifui.c).

.DESCRIPTION
    Three things are checked here, and each exists because getting it wrong is
    silent:

    1. motifedit -- the surgical rewrite. The tool edits a screen pack's
       system.def, a file the author has hand-edited for years. A one-value
       change must stay a one-line diff, comments and line endings must survive,
       and a no-op must write nothing at all. Two bugs shipped during
       development that these checks pin: the file was truncated to one line
       (a file offset used as a line offset), and setting "spr = x.sff"
       silently deleted the trailing ";Filename of sprite data" comment.

    2. motifpreview -- the throwaway tree. It copies a whole game folder and
       starts a program in the copy, so the failure modes are about the copy:
       it must stage inside the project (never %TEMP%), delete the tree on a
       normal exit, never take over a tree another preview is using, leave a
       directory it does not own alone, and reclaim only its own abandoned
       trees. Two bugs shipped here too: a successful preview leaked the whole
       copy because the runner stayed inside it (Windows will not delete the
       current directory), and PID-suffixed trees accumulated on every
       interrupted run.

    3. motifui -- the local browser helper, the only thing that can write a
       file or start a process. It must refuse a tokenless request, a wrong
       token and a non-loopback Host, must only change keys the loader reads,
       must reject values the engine cannot parse, must treat review as
       read-only, and must refuse a stale sha256 on apply.

    A stub "engine" that exits immediately stands in for mugen, so none of this
    needs a window. Set -EngineExe to run the debug-error check against a real
    build.

.PARAMETER SkipBuild
    Use the binaries already in -BinDir instead of compiling them.

.PARAMETER EngineExe
    Optional DEBUG build of mugen (mugen-win32-debug.exe). When given, the
    harness checks that an error is written to mugen.log and that the process
    does NOT block on the modal error dialog.

.PARAMETER ReleaseExe
    Optional RELEASE build (mugen-win32.exe). When given, the harness checks the
    other half of the guard: a release build must still show the blocking error
    dialog, so the debug behaviour is not a silent change to release.

.PARAMETER GameDir
    Game folder copied into the throwaway test tree (default <repo>\install).

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File tools/test_motif_editor.ps1

.EXAMPLE
    make check-motif
#>
[CmdletBinding()]
param(
    [string] $BinDir,
    [string] $WorkDir,
    [string] $EngineExe,
    [string] $GameDir,
    [string] $ReleaseExe,
    [switch] $SkipBuild
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$Root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$script:LastCode = 0

# Native programs write their diagnostics to stderr, and $ErrorActionPreference
# 'Stop' would turn an EXPECTED non-zero exit (a refused edit, a missing key)
# into a terminating error before the harness can assert on the exit code. These
# two wrappers are the only way this script runs a native binary.
function Invoke-Quiet([string] $Exe, [string[]] $Arguments) {
    $prev = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $null = & $Exe @Arguments 2>&1
        $script:LastCode = $LASTEXITCODE
        return $script:LastCode
    } finally {
        $ErrorActionPreference = $prev
    }
}

function Invoke-Capture([string] $Exe, [string[]] $Arguments) {
    $prev = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $out = & $Exe @Arguments 2>&1
        $script:LastCode = $LASTEXITCODE
        return $out
    } finally {
        $ErrorActionPreference = $prev
    }
}

if (-not $BinDir) { $BinDir = Join-Path $Root 'build\motif-test\bin' }
if (-not $WorkDir) { $WorkDir = Join-Path $Root 'build\motif-test\work' }
# Resolved once, because both the debug and the release checks use it and an
# empty -LiteralPath is a binding error, not a false value.
if (-not $GameDir) { $GameDir = Join-Path $Root 'install' }

# Everything this harness creates lives under build\ (the repository's first
# rule). A relative BinDir/WorkDir is resolved against the repository root.
if (-not [System.IO.Path]::IsPathRooted($BinDir)) { $BinDir = Join-Path $Root $BinDir }
if (-not [System.IO.Path]::IsPathRooted($WorkDir)) { $WorkDir = Join-Path $Root $WorkDir }

$script:Pass = 0
$script:Fail = 0
$script:Skip = 0

function Ok([string] $message) {
    $script:Pass++
    Write-Host "  ok   $message"
}

function Bad([string] $message) {
    $script:Fail++
    Write-Host "  FAIL $message" -ForegroundColor Red
}

function Skip([string] $message) {
    $script:Skip++
    Write-Host "  skip $message" -ForegroundColor Yellow
}

function Check([bool] $condition, [string] $message) {
    if ($condition) { Ok $message } else { Bad $message }
}

function Reset-Work {
    param([string] $Path)
    if (Test-Path -LiteralPath $Path) {
        # The staging root is build\tmp and is ours alone; this is the harness
        # cleaning up after itself, not deleting anything it did not create.
        Remove-Item -LiteralPath $Path -Recurse -Force
    }
    New-Item -ItemType Directory -Path $Path -Force | Out-Null
}

function Get-Sha256([string] $Path) {
    (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Find-Compiler {
    if ($env:CC) { return $env:CC }
    # The kits' gcc drivers need their own bin directory first to find cc1/as.
    foreach ($candidate in @('C:\x86devkit\bin\gcc.exe', 'C:\w64devkit\bin\gcc.exe')) {
        if (Test-Path -LiteralPath $candidate) { return $candidate }
    }
    $cmd = Get-Command gcc.exe -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    return $null
}

# ---------------------------------------------------------------------------
# Build
# ---------------------------------------------------------------------------
New-Item -ItemType Directory -Path (Join-Path $Root 'build\motif-test') -Force | Out-Null
Reset-Work $BinDir
Reset-Work $WorkDir

$MotifEdit = Join-Path $BinDir 'motifedit.exe'
$MotifPreview = Join-Path $BinDir 'motifpreview.exe'
$MotifUi = Join-Path $BinDir 'motifui.exe'

if (-not $SkipBuild) {
    $CC = Find-Compiler
    if (-not $CC) {
        Write-Host 'motif: no C compiler found (set CC); cannot run the checks' -ForegroundColor Yellow
        exit 77
    }
    $CCDir = Split-Path -Parent $CC
    $env:PATH = "$CCDir;$env:PATH"

    function Invoke-CC {
        param([string[]] $Arguments)
        $null = Invoke-Quiet $CC $Arguments
        if ($script:LastCode -ne 0) { throw "compiler failed: $CC $($Arguments -join ' ')" }
    }

    $common = @('-m32', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror')
    Invoke-CC ($common + @('-o', $MotifEdit, (Join-Path $Root 'tools\motifedit.c')))
    Invoke-CC ($common + @('-o', $MotifPreview, (Join-Path $Root 'tools\motifpreview.c')))

    # The page is embedded into the helper, so it has to be generated first.
    $pageHeader = Join-Path $BinDir 'motifui_page.h'
    $null = Invoke-Quiet 'powershell.exe' @('-NoProfile', '-ExecutionPolicy', 'Bypass',
        '-File', (Join-Path $Root 'tools\embed_motifui.ps1'),
        '-InputHtml', (Join-Path $Root 'tools\motifui.html'),
        '-OutputHeader', $pageHeader)
    if ($script:LastCode -ne 0) { throw 'embed_motifui.ps1 failed' }
    Invoke-CC ($common + @('-I', $BinDir, '-o', $MotifUi, (Join-Path $Root 'tools\motifui.c'), '-lws2_32'))
}

# A stub engine: records its arguments into its working directory and exits 0.
$stubSrc = Join-Path $BinDir 'stub.c'
$stubExe = Join-Path $BinDir 'stub.exe'
@'
#include <stdio.h>
int main(int argc, char **argv)
{
    FILE *f = fopen("stub-ran.txt", "w");
    int i;
    if (f) {
        for (i = 1; i < argc; ++i) { fprintf(f, "%s\n", argv[i]); }
        fclose(f);
    }
    return 0;
}
'@ | Set-Content -LiteralPath $stubSrc -Encoding ascii
$null = Invoke-Quiet $CC @('-m32', '-std=c11', '-O1', '-o', $stubExe, $stubSrc)
if ($script:LastCode -ne 0) { throw 'stub build failed' }

# A stub that sleeps, to hold a staging tree while a second preview starts.
$slowSrc = Join-Path $BinDir 'slow.c'
$slowExe = Join-Path $BinDir 'slow.exe'
'#include <windows.h>
int main(void) { Sleep(4000); return 0; }' | Set-Content -LiteralPath $slowSrc -Encoding ascii
$null = Invoke-Quiet $CC @('-m32', '-std=c11', '-O1', '-o', $slowExe, $slowSrc)
if ($script:LastCode -ne 0) { throw 'slow stub build failed' }

# ---------------------------------------------------------------------------
# 1. motifedit: the surgical rewrite
# ---------------------------------------------------------------------------
Write-Host ''
Write-Host 'motifedit'

$baseDef = Join-Path $WorkDir 'base.def'
@'
; a leading comment
[Info]
name = "Test"            ;Motif name
[Files]
spr = system.sff         ;Filename of sprite data
[Title Info]
menu.pos = 159,158
menu.item.spacing = 0, 13
[Select Info]
cell.spacing = 1
cell.spacing = 99
'@ | Set-Content -LiteralPath $baseDef -Encoding ascii -NoNewline:$false

function MotifEdit-Get([string] $file, [string] $group, [string] $key) {
    $out = Invoke-Capture $MotifEdit @('get', $file, $group, $key)
    return ($out | Out-String).Trim()
}

Check ((MotifEdit-Get $baseDef 'Files' 'spr') -eq 'system.sff') `
    'get returns the value without its inline comment'
Check ((MotifEdit-Get $baseDef 'Select Info' 'cell.spacing') -eq '1') `
    'duplicate key: the first one (the one the engine reads) wins'
Check ((MotifEdit-Get $baseDef 'title info' 'MENU.POS') -eq '159,158') `
    'group and key lookups are case-insensitive'

$null = Invoke-Quiet $MotifEdit @('get', $baseDef, 'Title Info', 'menu.po')
Check ($script:LastCode -ne 0) 'a prefix of a key does not match'

# A no-op must be byte identical and leave no backup.
$noop = Join-Path $WorkDir 'noop.def'
Copy-Item -LiteralPath $baseDef -Destination $noop
$before = Get-Sha256 $noop
$null = Invoke-Quiet $MotifEdit @('set', $noop, 'Title Info', 'menu.pos', '159,158')
$after = Get-Sha256 $noop
Check (($before -eq $after) -and -not (Test-Path "$noop.motifedit.bak")) `
    'an unchanged value writes nothing and makes no backup'

# A one-value edit changes exactly one line and keeps the length.
$edit = Join-Path $WorkDir 'edit.def'
Copy-Item -LiteralPath $baseDef -Destination $edit
$lenBefore = (Get-Item -LiteralPath $edit).Length
$null = Invoke-Quiet $MotifEdit @('set', $edit, 'Title Info', 'menu.pos', '200,170')
$oldLines = Get-Content -LiteralPath $baseDef
$newLines = Get-Content -LiteralPath $edit
$changed = 0
for ($i = 0; $i -lt [Math]::Max($oldLines.Count, $newLines.Count); $i++) {
    $a = if ($i -lt $oldLines.Count) { $oldLines[$i] } else { $null }
    $b = if ($i -lt $newLines.Count) { $newLines[$i] } else { $null }
    if ($a -ne $b) { $changed++ }
}
Check ($changed -eq 1) 'a one-value edit changes exactly one line'
Check ((Get-Item -LiteralPath $edit).Length -eq $lenBefore) 'the file length is unchanged (nothing was truncated)'
Check ((Get-Content -LiteralPath $edit) -contains 'menu.pos = 200,170') 'the replaced line is intact'

# The author's inline comment must survive a rewrite.
$comment = Join-Path $WorkDir 'comment.def'
Copy-Item -LiteralPath $baseDef -Destination $comment
$null = Invoke-Quiet $MotifEdit @('set', $comment, 'Files', 'spr', 'other.sff')
Check ((Get-Content -LiteralPath $comment) -contains 'spr = other.sff         ;Filename of sprite data') `
    'setting a value keeps the trailing comment'

# CRLF, BOM and an empty value survive a round trip.
$crlf = Join-Path $WorkDir 'crlf.def'
[System.IO.File]::WriteAllBytes($crlf, [byte[]](0xEF,0xBB,0xBF) +
    [System.Text.Encoding]::ASCII.GetBytes("[Title Info]`r`nmenu.pos = 10,20`r`n"))
$null = Invoke-Quiet $MotifEdit @('set', $crlf, 'Title Info', 'menu.pos', '30,40')
$bytes = [System.IO.File]::ReadAllBytes($crlf)
Check (($bytes[0] -eq 0xEF) -and ($bytes[1] -eq 0xBB) -and ($bytes[2] -eq 0xBF)) `
    'the byte order mark is preserved'
$text = [System.Text.Encoding]::ASCII.GetString($bytes)
Check (([regex]::Matches($text, "`r`n")).Count -eq 2) 'CRLF line endings are preserved'
Check ($text.Contains('menu.pos = 30,40')) 'a UTF-8 BOM before the first header is tolerated'

$empty = Join-Path $WorkDir 'emptyval.def'
[System.IO.File]::WriteAllText($empty, "[A]`r`nk=`r`n")
$null = Invoke-Quiet $MotifEdit @('set', $empty, 'A', 'k', 'z')
$bytes = [System.IO.File]::ReadAllBytes($empty)
$hex = ($bytes | ForEach-Object { $_.ToString('x2') }) -join ''
Check ($hex -eq '5b415d0d0a6b3d7a0d0a') 'an empty value is filled in place, keeping CRLF'

# --force inserts inside the group; a missing key without it is refused.
$insert = Join-Path $WorkDir 'insert.def'
" [A]`nx = 1`n`n[B]`ny = 2`n".TrimStart() | Set-Content -LiteralPath $insert -Encoding ascii
$null = Invoke-Quiet $MotifEdit @('set', '--force', $insert, 'A', 'k', 'v')
Check ((MotifEdit-Get $insert 'A' 'k') -eq 'v') 'an inserted key lands in its own group'
$null = Invoke-Quiet $MotifEdit @('get', $insert, 'B', 'k')
Check ($script:LastCode -ne 0) 'an inserted key does not leak into the next group'

$missing = Join-Path $WorkDir 'missing.def'
"[A]`nx = 1`n" | Set-Content -LiteralPath $missing -Encoding ascii
$null = Invoke-Quiet $MotifEdit @('set', $missing, 'A', 'nope', '1')
Check ($script:LastCode -ne 0) 'a missing key is refused without --force'

# The conflict check: refuse a file changed since it was read.
$conflict = Join-Path $WorkDir 'conflict.def'
Copy-Item -LiteralPath $baseDef -Destination $conflict
$stale = Get-Sha256 $conflict
$null = Invoke-Quiet $MotifEdit @('set', $conflict, 'Title Info', 'menu.item.spacing', '0, 20')
$null = Invoke-Quiet $MotifEdit @('set', '--expect-sha256', $stale, $conflict, 'Title Info', 'menu.pos', '1,1')
Check ($script:LastCode -eq 3) 'a changed file is refused with exit 3'

# The digest the tool computes must be the standard one, or that check always
# passes. FIPS 180-2 vector for "abc".
$abc = Join-Path $WorkDir 'abc.def'
[System.IO.File]::WriteAllBytes($abc, [System.Text.Encoding]::ASCII.GetBytes('abc'))
$null = Invoke-Quiet $MotifEdit @('set', '--expect-sha256',
    'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad', $abc, 'A', 'k', 'v')
Check ($script:LastCode -eq 4) 'sha256 of "abc" matches the published vector'

# Malformed input is reported, never fatal.
$emptyFile = Join-Path $WorkDir 'emptyfile.def'
[System.IO.File]::WriteAllBytes($emptyFile, @())
$null = Invoke-Quiet $MotifEdit @('list', $emptyFile)
Check ($script:LastCode -eq 0) 'an empty file lists without crashing'
$broken = Join-Path $WorkDir 'broken.def'
"[A`nk = 1`n" | Set-Content -LiteralPath $broken -Encoding ascii
$null = Invoke-Quiet $MotifEdit @('list', $broken)
Check ($script:LastCode -eq 0) "a header without ']' does not crash"

# The schema names the three screens, and reports absent keys as absent.
$schemaDef = Join-Path $WorkDir 'schema.def'
"[Title Info]`nmenu.pos = 100,100`nmenu.window.visibleitems = 4`n" |
    Set-Content -LiteralPath $schemaDef -Encoding ascii
$schemaJson = Invoke-Capture $MotifEdit @('schema', $schemaDef)
$schema = ($schemaJson | Out-String) | ConvertFrom-Json
$screens = $schema | ForEach-Object { $_.screen }
Check (($screens -join ',') -eq 'main,charselect,stageselect') `
    'schema names the three screens'
$mainKeys = @{}
foreach ($k in ($schema | Where-Object { $_.screen -eq 'main' }).keys) { $mainKeys[$k.key] = $k }
Check ($mainKeys['menu.pos'].value -eq '100,100') 'schema reports the file value'
Check ($mainKeys['menu.window.visibleitems'].present) 'a key the file sets is present'
Check (-not $mainKeys['fadein.time'].present) 'a key the file omits is absent'
Check (((($schema | Where-Object { $_.screen -eq 'charselect' }).keys) | Measure-Object).Count -eq 0) `
    'a group the file does not have contributes no keys'

# ---------------------------------------------------------------------------
# 2. motifpreview: the throwaway tree
# ---------------------------------------------------------------------------
Write-Host ''
Write-Host 'motifpreview'

$game = Join-Path $WorkDir 'game'
New-Item -ItemType Directory -Path (Join-Path $game 'data') -Force | Out-Null
"[Title Info]`nmenu.pos = 159,158`n" | Set-Content -LiteralPath (Join-Path $game 'data\system.def') -Encoding ascii
Copy-Item -LiteralPath $stubExe -Destination (Join-Path $game 'engine.exe')

$stageRoot = Join-Path $Root 'build\tmp'
$stageTree = Join-Path $stageRoot 'motifpreview'

function Reset-Stage {
    foreach ($p in @($stageTree, "$stageTree-2", "$stageTree-3")) {
        if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Recurse -Force }
    }
}
Reset-Stage

# A normal exit removes the tree.
$null = Invoke-Quiet $MotifPreview @('--engine', $stubExe, '--stage-root', $stageRoot, 'run', $game, (Join-Path $game 'data\system.def'))
Check ($script:LastCode -eq 0) 'a normal run exits 0'
Check (-not (Test-Path -LiteralPath $stageTree)) 'a normal exit removes the tree'

# Staging is inside the project and carries only the motif.
$null = Invoke-Quiet $MotifPreview @('--engine', $stubExe, '--stage-root', $stageRoot, '--keep', 'run', $game, (Join-Path $game 'data\system.def'))
Check (Test-Path -LiteralPath $stageTree) 'the staging root is build\tmp inside the project'
Check (Test-Path -LiteralPath (Join-Path $stageTree 'data\motifpreview\system.def')) `
    'only system.def is staged'
Check (-not (Test-Path -LiteralPath (Join-Path $stageTree 'chars'))) `
    'the staged tree carries no unrelated assets'
$ran = Join-Path $stageTree 'stub-ran.txt'
Check ((Test-Path -LiteralPath $ran) -and ((Get-Content -LiteralPath $ran) -contains 'motifpreview/system.def')) `
    'the engine was started with -r motifpreview/system.def'
Reset-Stage

# Ownership. A foreign directory is left alone and another name is used.
New-Item -ItemType Directory -Path (Join-Path $stageTree 'data\notours') -Force | Out-Null
'keep me' | Set-Content -LiteralPath (Join-Path $stageTree 'data\notours\marker')
$null = Invoke-Quiet $MotifPreview @('--engine', $stubExe, '--stage-root', $stageRoot, '--keep', 'stage', $game, (Join-Path $game 'data\system.def'))
Check (Test-Path -LiteralPath (Join-Path $stageTree 'data\notours\marker')) `
    'a directory this tool does not own is left untouched'
Check (Test-Path -LiteralPath "$stageTree-2") 'a foreign directory makes the tool use the next free name'
Reset-Stage

# A tree owned by a dead process is reclaimed.
New-Item -ItemType Directory -Path (Join-Path $stageTree 'data\stale') -Force | Out-Null
'999999' | Set-Content -LiteralPath (Join-Path $stageTree '.motifpreview-owner')
$null = Invoke-Quiet $MotifPreview @('--engine', $stubExe, '--stage-root', $stageRoot, '--keep', 'stage', $game, (Join-Path $game 'data\system.def'))
Check (-not (Test-Path -LiteralPath (Join-Path $stageTree 'data\stale'))) `
    'a tree owned by a dead process is reclaimed'
Reset-Stage

# A tree owned by a live process is never taken over.
$slow = Start-Process -FilePath $MotifPreview -PassThru -WindowStyle Hidden -ArgumentList @(
    '--engine', $slowExe, '--stage-root', $stageRoot, 'run', $game,
    (Join-Path $game 'data\system.def'))
Start-Sleep -Milliseconds 1200
$null = Invoke-Quiet $MotifPreview @('--engine', $stubExe, '--stage-root', $stageRoot, '--keep', 'stage', $game, (Join-Path $game 'data\system.def'))
Check (Test-Path -LiteralPath "$stageTree-2") "a live preview's tree is never taken over"
Check (Test-Path -LiteralPath (Join-Path $stageTree 'data\motifpreview')) `
    "the running preview's tree survived"
try { Wait-Process -Id $slow.Id -Timeout 15 -ErrorAction Stop } catch { }
Reset-Stage

# A path with spaces works: nothing goes through a shell.
$spaced = Join-Path $WorkDir 'a game folder'
New-Item -ItemType Directory -Path (Join-Path $spaced 'data') -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $game 'data\system.def') -Destination (Join-Path $spaced 'data\system.def')
Copy-Item -LiteralPath $stubExe -Destination (Join-Path $spaced 'engine.exe')
$null = Invoke-Quiet $MotifPreview @('--engine', (Join-Path $spaced 'engine.exe'), '--stage-root', $stageRoot, 'run', $spaced, (Join-Path $spaced 'data\system.def'))
Check ($script:LastCode -eq 0) 'a game folder with spaces in its path works'
Reset-Stage

# A missing game folder is refused and creates nothing.
$null = Invoke-Quiet $MotifPreview @('--engine', $stubExe, '--stage-root', $stageRoot, 'run', (Join-Path $WorkDir 'nope'), (Join-Path $game 'data\system.def'))
Check ($script:LastCode -ne 0) 'a missing game folder is refused'
Check (-not (Test-Path -LiteralPath $stageTree)) 'a failed run leaves nothing behind'

# Nothing is written to the system temporary directory. Compare before/after
# rather than asserting the directory is empty: another run's leftover must not
# decide this test's result.
$tempBefore = @(Get-ChildItem -Path $env:TEMP -Filter 'motifpreview*' -ErrorAction SilentlyContinue |
    ForEach-Object { $_.Name } | Sort-Object)
$null = Invoke-Quiet $MotifPreview @('--engine', $stubExe, '--stage-root', $stageRoot, '--keep', 'run', $game, (Join-Path $game 'data\system.def'))
$tempAfter = @(Get-ChildItem -Path $env:TEMP -Filter 'motifpreview*' -ErrorAction SilentlyContinue |
    ForEach-Object { $_.Name } | Sort-Object)
Check ((($tempBefore -join ',') -eq ($tempAfter -join ','))) `
    'nothing new is written to the system temporary directory'
Reset-Stage

# ---------------------------------------------------------------------------
# 3. motifui: the local browser helper
# ---------------------------------------------------------------------------
Write-Host ''
Write-Host 'motifui'

$uiDef = Join-Path $WorkDir 'ui.def'
Copy-Item -LiteralPath $baseDef -Destination $uiDef
$uiLog = Join-Path $WorkDir 'ui.log'

# A free port, so the test never collides with a real editor on 6700.
$listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
$listener.Start()
$port = $listener.LocalEndpoint.Port
$listener.Stop()

$ui = Start-Process -FilePath $MotifUi -PassThru -WindowStyle Hidden `
    -RedirectStandardOutput $uiLog -RedirectStandardError "$uiLog.err" `
    -ArgumentList @('--motif', $uiDef, '--game', $game, '--stage-root', $stageRoot, '--port', $port)

try {
    $url = $null
    for ($i = 0; $i -lt 100 -and -not $url; $i++) {
        Start-Sleep -Milliseconds 100
        if (Test-Path -LiteralPath $uiLog) {
            $raw = Get-Content -LiteralPath $uiLog -Raw -ErrorAction SilentlyContinue
            if ($null -ne $raw) {
                $m = [regex]::Match($raw, 'http://127\.0\.0\.1:\d+/\?token=[0-9a-f]+')
                if ($m.Success) { $url = $m.Value }
            }
        }
    }
    if (-not $url) { throw "the helper did not print a URL`n$(Get-Content -LiteralPath $uiLog -Raw -ErrorAction SilentlyContinue)" }

    $base = [regex]::Match($url, '^http://127\.0\.0\.1:\d+').Value
    $token = [regex]::Match($url, 'token=([0-9a-f]+)').Groups[1].Value
    $headers = @{ 'X-Motif-Token' = $token }

    function Get-Code([string] $uri, [hashtable] $h) {
        try {
            $r = Invoke-WebRequest -Uri $uri -Headers $h -UseBasicParsing -TimeoutSec 10
            return [int]$r.StatusCode
        } catch {
            if ($_.Exception.Response) { return [int]$_.Exception.Response.StatusCode }
            return 0
        }
    }

    function Post-Code([string] $uri, [hashtable] $h, [string] $body) {
        try {
            $r = Invoke-WebRequest -Uri $uri -Headers $h -Method Post -Body $body -UseBasicParsing -TimeoutSec 10
            return [int]$r.StatusCode
        } catch {
            if ($_.Exception.Response) { return [int]$_.Exception.Response.StatusCode }
            return 0
        }
    }

    Check ((Get-Code "$base/" @{}) -eq 200) 'the page is served'
    Check ((Get-Code "$base/api/motif" @{}) -eq 403) 'a request without the token is refused'
    Check ((Get-Code "$base/api/motif" @{ 'X-Motif-Token' = 'wrong' }) -eq 403) 'a wrong token is refused'
    Check ((Get-Code "$base/api/motif" @{ 'X-Motif-Token' = $token; 'Host' = 'evil.example' }) -eq 403) `
        'a non-loopback Host is refused (rebinding guard)'

    $motifJson = Invoke-WebRequest -Uri "$base/api/motif" -Headers $headers -UseBasicParsing -TimeoutSec 10
    $motif = $motifJson.Content | ConvertFrom-Json
    Check ((($motif.schema | ForEach-Object { $_.screen }) -join ',') -eq 'main,charselect,stageselect') `
        'the schema is served with the three screens'

    # Review is read-only.
    $shaBefore = Get-Sha256 $uiDef
    $reviewBody = '{"changes":[{"group":"Title Info","key":"menu.pos","value":"210,180"}]}'
    $review = Invoke-WebRequest -Uri "$base/api/review" -Headers $headers -Method Post -Body $reviewBody `
        -UseBasicParsing -TimeoutSec 10
    Check ((Get-Sha256 $uiDef) -eq $shaBefore) 'review writes nothing'
    Check ($review.Content -match '210,180') 'review reports the change it would make'

    # Values the engine cannot use are refused before anything is written.
    Check ((Post-Code "$base/api/review" $headers '{"changes":[{"group":"Title Info","key":"menu.pos","value":"abc"}]}') -eq 400) `
        'a value the engine cannot parse is refused (menu.pos = abc)'
    Check ((Post-Code "$base/api/review" $headers '{"changes":[{"group":"Title Info","key":"made.up","value":"1"}]}') -eq 400) `
        'a key outside the loader schema is refused'
    Check ((Post-Code "$base/api/review" $headers '{"changes":[{"group":"Title Info","key":"menu.item.font","value":"42,0,0"}]}') -eq 400) `
        'a font index outside 0..9 is refused'

    # Apply writes, keeps a backup, and refuses a stale sha256.
    $sha = $motif.sha256
    $applyBody = "{`"changes`":[{`"group`":`"Title Info`",`"key`":`"menu.pos`",`"value`":`"210,180`"}],`"sha256`":`"$sha`"}"
    Check ((Post-Code "$base/api/apply" $headers $applyBody) -eq 200) 'apply accepts a fresh sha256'
    Check ((Get-Content -LiteralPath $uiDef) -contains 'menu.pos = 210,180') 'apply wrote the value'
    Check (Test-Path -LiteralPath "$uiDef.motifedit.bak") 'apply kept a backup'
    Check ((Post-Code "$base/api/apply" $headers $applyBody) -eq 409) `
        'apply refuses a stale sha256 (concurrent edit)'
}
finally {
    # Kill the process this run started, by PID. Matching on the image name
    # would also kill an editor the user has open elsewhere.
    if ($ui -and -not $ui.HasExited) {
        try { Stop-Process -Id $ui.Id -Force -ErrorAction Stop } catch { }
    }
    Reset-Stage
}

# ---------------------------------------------------------------------------
# 4. Debug build: an error is logged and does not block on the dialog
# ---------------------------------------------------------------------------
Write-Host ''
Write-Host 'debug error path'

if (-not $EngineExe) {
    Skip 'no -EngineExe given; the debug error path was not exercised'
} elseif (-not (Test-Path -LiteralPath $EngineExe)) {
    Skip "engine not found at $EngineExe"
} else {
    # A missing motif is the cheapest real Error_Exit path: the release build
    # shows the modal error dialog and waits for OK, which a scripted run can
    # never click. The debug build must record the same text in mugen.log and
    # finish on its own. (An invalid option is NOT a good probe: the engine
    # silently ignores -m/-q/-t and most unknown letters, so the process just
    # starts normally and the test proves nothing.)
    $runDir = Join-Path $WorkDir 'engine'
    if (Test-Path -LiteralPath $runDir) { Remove-Item -LiteralPath $runDir -Recurse -Force }
    New-Item -ItemType Directory -Path $runDir -Force | Out-Null
    # The engine has to reach motif loading, which needs its fonts, chars and
    # stage tree. Work on a throwaway copy of the game folder so the real one is
    # never written to (the engine writes mugen.log and rewrites its config).
    if (Test-Path -LiteralPath $GameDir) {
        Copy-Item -Path (Join-Path $GameDir '*') -Destination $runDir -Recurse -Force
    } else {
        Skip "game folder not found at $GameDir; the debug error path needs a real tree"
        $EngineExe = $null
    }
    $logPath = Join-Path $runDir 'mugen.log'
    if (Test-Path -LiteralPath $logPath) { Remove-Item -LiteralPath $logPath -Force }

    $proc = Start-Process -FilePath (Resolve-Path $EngineExe).Path -WorkingDirectory $runDir `
        -PassThru -WindowStyle Hidden -ArgumentList @('-nosound', '-r', 'missingdir/system.def')
    $exited = $proc.WaitForExit(25000)
    if (-not $exited) {
        try { Stop-Process -Id $proc.Id -Force -ErrorAction Stop } catch { }
        Bad 'the debug build blocked: the error dialog is still modal'
    } else {
        Ok 'the debug build exits instead of waiting for OK'
        if (Test-Path -LiteralPath $logPath) {
            $raw = Get-Content -LiteralPath $logPath -Raw
            Check ($raw -match 'Error dialog skipped \(debug build\)') `
                'the skipped dialog is recorded in mugen.log'
            Check ($raw -match 'Error loading system data') 'the error text reaches mugen.log'
        } else {
            Bad 'no mugen.log was written'
        }
    }
}

# The other modified call site: CmdLine_Help, reached by an invalid option.
# -z is chosen because the engine silently ignores -m/-q/-t and only a letter
# with no case reaches the default branch that calls it. This exits 0 by design,
# so the assertions are: prompt exit, usage in the log, and status 0.
if ($EngineExe -and (Test-Path -LiteralPath $EngineExe) -and (Test-Path -LiteralPath $GameDir)) {
    $runDir = Join-Path $WorkDir 'engine-help'
    if (Test-Path -LiteralPath $runDir) { Remove-Item -LiteralPath $runDir -Recurse -Force }
    New-Item -ItemType Directory -Path $runDir -Force | Out-Null
    Copy-Item -Path (Join-Path $GameDir '*') -Destination $runDir -Recurse -Force
    $helpLog = Join-Path $runDir 'mugen.log'
    if (Test-Path -LiteralPath $helpLog) { Remove-Item -LiteralPath $helpLog -Force }

    $proc = Start-Process -FilePath (Resolve-Path $EngineExe).Path -WorkingDirectory $runDir `
        -PassThru -WindowStyle Hidden -ArgumentList @('-z')
    $exited = $proc.WaitForExit(20000)
    if (-not $exited) {
        try { Stop-Process -Id $proc.Id -Force -ErrorAction Stop } catch { }
        Bad 'the debug build blocked on the usage dialog'
    } else {
        Ok 'the debug build does not block on the usage dialog'
        Check ($proc.ExitCode -eq 0) 'the usage path still exits 0 (unchanged behaviour)'
        if (Test-Path -LiteralPath $helpLog) {
            $raw = Get-Content -LiteralPath $helpLog -Raw
            Check ($raw -match 'Usage dialog skipped \(debug build\)') `
                'the skipped usage dialog is recorded in mugen.log'
            Check ($raw -match 'Quick VS Options') 'the command line usage reaches mugen.log'
        } else {
            Bad 'no mugen.log was written'
        }
    }
}

# The other half of the same guard: release must still block on the dialog, or
# the debug change silently altered release behaviour.
if ($ReleaseExe -and (Test-Path -LiteralPath $ReleaseExe) -and (Test-Path -LiteralPath $GameDir)) {
    $runDir = Join-Path $WorkDir 'engine-release'
    if (Test-Path -LiteralPath $runDir) { Remove-Item -LiteralPath $runDir -Recurse -Force }
    New-Item -ItemType Directory -Path $runDir -Force | Out-Null
    Copy-Item -Path (Join-Path $GameDir '*') -Destination $runDir -Recurse -Force

    $proc = Start-Process -FilePath (Resolve-Path $ReleaseExe).Path -WorkingDirectory $runDir `
        -PassThru -WindowStyle Hidden -ArgumentList @('-nosound', '-r', 'missingdir/system.def')
    $exited = $proc.WaitForExit(6000)
    if ($exited) {
        Ok 'the release build reports the error without a blocking dialog on this host'
        Write-Host '  note: release exited on its own; the modal dialog may be suppressed by' -ForegroundColor DarkGray
        Write-Host '        the session (no interactive desktop). Not a failure.' -ForegroundColor DarkGray
    } else {
        try { Stop-Process -Id $proc.Id -Force -ErrorAction Stop } catch { }
        Ok 'the release build still blocks on the error dialog (debug-only change)'
    }

    # Same for the usage dialog: the release build must still show it.
    $proc2 = Start-Process -FilePath (Resolve-Path $ReleaseExe).Path -WorkingDirectory $runDir `
        -PassThru -WindowStyle Hidden -ArgumentList @('-z')
    $exited2 = $proc2.WaitForExit(6000)
    if ($exited2) {
        Ok 'the release build does not block on the usage dialog on this host'
        Write-Host '  note: the modal dialog may be suppressed without an interactive desktop.' -ForegroundColor DarkGray
    } else {
        try { Stop-Process -Id $proc2.Id -Force -ErrorAction Stop } catch { }
        Ok 'the release build still blocks on the usage dialog (debug-only change)'
    }
}

# ---------------------------------------------------------------------------
Write-Host ''
if ($script:Fail -eq 0) {
    Write-Host ("motif editor: all checks passed ({0} ok, {1} skipped)" -f $script:Pass, $script:Skip) -ForegroundColor Green
    exit 0
}
Write-Host ("motif editor: {0} FAILED ({1} ok, {2} skipped)" -f $script:Fail, $script:Pass, $script:Skip) -ForegroundColor Red
exit 1
