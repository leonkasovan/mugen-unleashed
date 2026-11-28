<#
.SYNOPSIS
    Build mugen-unleashed from PowerShell.
.DESCRIPTION
    Runs build.bat on Windows or build.sh on Linux. With no options, runs
    the native script's default build. Android, Vita and Windows-to-ARM64
    cross-builds have their own scripts under port/. See docs/BUILDING.md.
.PARAMETER Setup
    Prepare dependencies or game data without compiling.
.PARAMETER Check
    Check the installed prerequisites without building or downloading.
.PARAMETER DebugBuild
    Build a Linux debug binary. On Windows, use make DEBUG=1 instead.
.EXAMPLE
    .\build.ps1 -Build32 -Jobs 8
.EXAMPLE
    pwsh -File ./build.ps1 -DebugBuild -Jobs 8
#>
[CmdletBinding(PositionalBinding = $false)]
param(
    [switch]$Help,
    [switch]$Build,
    [switch]$Build32,
    [switch]$Build64,
    [switch]$Setup,
    [switch]$Check,
    [switch]$Clean,
    [switch]$Force,
    [switch]$DebugBuild,
    [ValidateRange(1, 2147483647)][int]$Jobs
)

$ErrorActionPreference = 'Stop'
# Let the script's native exit code pass through, even if a caller enabled
# native-command error handling in newer versions of PowerShell.
$PSNativeCommandUseErrorActionPreference = $false

if ($Help) {
    Write-Output @'
Usage: build.ps1 [-Build | -Setup | -Check] [-Jobs N]
Windows: -Build32 or -Build64 selects one target; -Clean removes build output;
         -Force refreshes the setup inputs. Uses build.bat.
Linux:   -DebugBuild enables the Linux debug build. Uses build.sh.
No options: run the native build. See docs/BUILDING.md for platform ports.
'@
    exit 0
}

$modes = @($Build, $Build32, $Build64, $Setup, $Check, $Clean)
if (@($modes | Where-Object { $_ }).Count -gt 1) {
    [Console]::Error.WriteLine('Choose only one of -Build, -Build32, -Build64, -Setup, -Check and -Clean.')
    exit 2
}

$nativeArgs = @()
if ($Build) { $nativeArgs += '--build' }
if ($Setup) { $nativeArgs += '--setup' }
if ($Check) { $nativeArgs += '--check' }
if ($PSBoundParameters.ContainsKey('Jobs')) { $nativeArgs += @('--jobs', [string]$Jobs) }

if ([Environment]::OSVersion.Platform -eq [PlatformID]::Win32NT) {
    if ($DebugBuild) {
        [Console]::Error.WriteLine('-DebugBuild is Linux-only; on Windows use make DEBUG=1 as described in docs/BUILDING.md.')
        exit 2
    }
    if ($Force -or $PSBoundParameters.ContainsKey('Jobs')) {
        # build.bat builds both only with no arguments; modifiers alone must
        # not turn this wrapper's default build into setup-only.
        if (-not ($Build -or $Build32 -or $Build64 -or $Setup -or $Check -or $Clean)) {
            $nativeArgs += '--build'
        }
    }
    if ($Build32) { $nativeArgs += '--build32' }
    if ($Build64) { $nativeArgs += '--build64' }
    if ($Clean) { $nativeArgs += '--clean' }
    if ($Force) { $nativeArgs += '--force' }
    & (Join-Path $PSScriptRoot 'build.bat') @nativeArgs
} elseif ($IsLinux) {
    if ($Build32 -or $Build64 -or $Clean -or $Force) {
        [Console]::Error.WriteLine('-Build32, -Build64, -Clean and -Force are Windows-only. On Linux use make clean or make distclean to clean.')
        exit 2
    }
    if ($DebugBuild) { $nativeArgs += '--debug' }
    & sh (Join-Path $PSScriptRoot 'build.sh') @nativeArgs
} else {
    [Console]::Error.WriteLine('The root build supports Windows and Linux hosts only.')
    exit 2
}
exit $LASTEXITCODE
