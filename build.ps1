# Windows build entry point. GNU Make owns the engine build graph; this script
# owns downloads, toolchain selection and asset installation. Only FFmpeg's
# source build (when needed) uses the POSIX configure pipeline.
#requires -Version 5.1
$ErrorActionPreference = 'Stop'

function Show-Usage {
    @'
Usage: .\build.ps1 [--build32 | --build64 | --build] [options]
  No target flag builds and installs both Win32 and Win64.
  --setup             Prepare and verify the kits and game data; do not build
  --check             Verify existing kits and report game data; do not write
  --clean             Remove the Windows build trees (not caches or install/)
  --tools             Build only sndcli, sffcli and validate (static libsndfile)
  --force             Re-download and refresh managed kits and dependencies
  --jobs N            Parallel make jobs (default: CPU count)
  --debug             Build separate debug executables
  --model3d / --no-model3d, --no-shaderset, --zss / --no-zss
  --no-video          Disable WebM (default: reuse or build static FFmpeg)
  --lite              Disable models, custom shaders and WebM
  --help              Show this help

Options also accept /flag and -flag. See docs/BUILDING.md for kit and SDK overrides.
'@ | Write-Host
}

function Invoke-Native([string]$Program, [string[]]$Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Program exited with code $LASTEXITCODE" }
}

function Resolve-BuildPath([string]$Path) {
    if (-not [IO.Path]::IsPathRooted($Path)) { $Path = Join-Path $root $Path }
    return [IO.Path]::GetFullPath($Path)
}

function Convert-MakePath([string]$Path) {
    if ($Path -match '[\s''#\$%]') { throw "GNU Make requires a path without spaces or shell metacharacters: $Path" }
    return $Path.Replace('\', '/')
}

function Get-Archive([string]$Url, [string]$Hash, [bool]$Refresh = $false, [string]$FileName) {
    if ($Url -notmatch '^https://') { throw "Expected an HTTPS download URL: $Url" }
    [void][IO.Directory]::CreateDirectory($cache)
    if (-not $FileName) { $FileName = [IO.Path]::GetFileName(([uri]$Url).AbsolutePath) }
    $file = Join-Path $cache $FileName
    if (-not $Refresh -and (Test-Path -LiteralPath $file -PathType Leaf) -and
            (Get-FileHash -LiteralPath $file).Hash -eq $Hash) {
        Write-Host "  cached: $file"
        return $file
    }
    $pending = "$file.pending"
    try {
        & "$root/tools/download.ps1" -Url $Url -Destination $pending | Out-Host
        if ($LASTEXITCODE -ne 0) { throw "Download failed: $Url" }
        $actual = (Get-FileHash -LiteralPath $pending).Hash
        if ($actual -ne $Hash) { throw "SHA-256 mismatch for ${Url}: expected $Hash, got $actual" }
        Move-Item -LiteralPath $pending -Destination $file -Force
        return $file
    } finally {
        if (Test-Path -LiteralPath $pending) { Remove-Item -LiteralPath $pending -Force }
    }
}

function Expand-Devkit([string]$Archive, [string]$Stage) {
    # Windows Server 2022's bsdtar lacks the LZMA decoder for this 7-Zip
    # payload. Prefer the standalone 7-Zip that ships on GitHub runners.
    $sevenZip = Get-Command '7z.exe' -CommandType Application -ErrorAction SilentlyContinue |
        Select-Object -First 1 -ExpandProperty Source
    if (-not $sevenZip) {
        foreach ($base in @($env:ProgramFiles, ${env:ProgramFiles(x86)})) {
            if (-not $base) { continue }
            $candidate = Join-Path $base '7-Zip/7z.exe'
            if (Test-Path -LiteralPath $candidate -PathType Leaf) { $sevenZip = $candidate; break }
        }
    }
    if ($sevenZip) {
        Write-Host '  unpacking with 7-Zip'
        Invoke-Native $sevenZip @('x', '-t7z', '-y', "-o$Stage", $Archive)
        return
    }
    # Newer versions of Windows tar can unpack the payload directly.
    $tar = "$env:SystemRoot/System32/tar.exe"
    if (Test-Path -LiteralPath $tar -PathType Leaf) {
        try {
            Invoke-Native $tar @('-xf', $Archive, '-C', $Stage)
            return
        } catch {
            throw "$($_.Exception.Message). Install 7-Zip to extract the devkit on this Windows version."
        }
    }
    throw 'Install 7-Zip to extract the devkit, or point to an existing devkit.'
}

function Install-BuildInput($Target, [bool]$IsKit) {
    if ($IsKit) {
        $destination = $Target.Kit
        $sentinel = 'bin/gcc.exe'
        $top = 'w64devkit'
        $file = "w64devkit-$($Target.Arch)-2.11.0.7z.exe"
        $url = "https://github.com/skeeto/w64devkit/releases/download/v2.11.0/$file"
        $hash = $Target.KitHash
        # Existing external kits may be used but never modified by this script.
        if ($destination -ne $Target.ManagedKit) { return }
    } else {
        $destination = $Target.Sysroot
        $sentinel = 'usr/lib/pkgconfig/sdl2.pc'
        $top = "$($Target.Name)-sysroot"
        $url = "$release/$top.zip"
        $hash = $Target.SysHash
    }
    if (-not $force -and (Test-Path -LiteralPath (Join-Path $destination $sentinel) -PathType Leaf)) { return }
    if ($IsKit -and -not $force -and (Test-Path -LiteralPath $destination) -and
            (Get-ChildItem -LiteralPath $destination -Force | Select-Object -First 1)) {
        throw "Incomplete kit at $destination. Use --force to replace the managed kit."
    }
    $archive = Get-Archive $url $hash $force
    $stage = Join-Path $scratch $(if ($IsKit) { 'kit' } else { $top })
    [void][IO.Directory]::CreateDirectory($stage)
    Write-Host "  extracting $archive"
    if ($IsKit) {
        Expand-Devkit $archive $stage
    } else {
        Expand-Archive -LiteralPath $archive -DestinationPath $stage
    }
    $tree = Join-Path $stage $top
    if (-not (Test-Path -LiteralPath (Join-Path $tree $sentinel) -PathType Leaf)) {
        throw "Archive did not produce $top/$sentinel"
    }
    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($destination))
    if (Test-Path -LiteralPath $destination) { Remove-Item -LiteralPath $destination -Recurse -Force }
    # Both paths are in the workspace. Rename the directory in one operation;
    # Move-Item can hit MAX_PATH while enumerating deeply nested GCC headers.
    [IO.Directory]::Move($tree, $destination)
}

function Initialize-GameData([bool]$ReadOnly) {
    $install = Join-Path $root 'install'
    foreach ($name in @('system.def', 'kfm.def', 'kfm.sff', 'kfm.snd')) {
        if (Test-Path -LiteralPath "$install/data/$name" -PathType Leaf) {
            Write-Host "  Game data: $install"
            return
        }
    }
    if ($ReadOnly) { Write-Warning "Game data missing at $install"; return }
    try {
        $url = if ($env:GAME_ASSETS_URL) { $env:GAME_ASSETS_URL } else { "$release/mugen_elecbyte_assets.zip" }
        $hash = if ($env:GAME_ASSETS_SHA256) { $env:GAME_ASSETS_SHA256 } else {
            '9d6b5ef6d7f1a01059661eb7bd12b03de483e2337c707569470c892cfa204416'
        }
        $archive = Get-Archive $url $hash
        $stage = Join-Path $scratch 'game-data'
        Expand-Archive -LiteralPath $archive -DestinationPath $stage
        if (-not (Test-Path -LiteralPath "$stage/data/system.def" -PathType Leaf) -or
            -not (Test-Path -LiteralPath "$stage/data/mugen.cfg" -PathType Leaf)) {
            throw 'Archive does not contain the default game tree'
        }
        foreach ($item in (Get-ChildItem -LiteralPath $stage -Recurse -File -Force)) {
            $dest = Join-Path $install $item.FullName.Substring($stage.Length + 1)
            # Never overwrite the player's configuration or any other existing asset.
            if (Test-Path -LiteralPath $dest) { continue }
            [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($dest))
            [IO.File]::Copy($item.FullName, $dest, $false)
        }
        Write-Host "  Game data: $install"
    } catch {
        Write-Warning "Could not install default game data: $($_.Exception.Message). The engine can still be built."
    }
}

# PowerShell counterpart of tools/fetch_ffmpeg.sh (still used by the other builds).
function Initialize-FFmpegSource([string]$Kit) {
    $name = 'ffmpeg-7.1.5'
    $destination = Resolve-BuildPath "third_party/$name"
    $configure = Join-Path $destination 'configure'
    if (Test-Path -LiteralPath $configure -PathType Leaf) { return }
    if (Test-Path -LiteralPath $destination) {
        if (-not (Test-Path -LiteralPath $destination -PathType Container) -or
            (Get-ChildItem -LiteralPath $destination -Force | Select-Object -First 1)) {
            throw "$destination has no configure script. Move it aside before building FFmpeg."
        }
    }
    $url = if ($env:FFMPEG_URL) { $env:FFMPEG_URL } else { "https://ffmpeg.org/releases/$name.tar.xz" }
    $hash = if ($env:FFMPEG_SHA256) { $env:FFMPEG_SHA256 } else {
        'de668509caf9e35e3cd162473441fdb29538c6d96ed080292b3cf9e6fc5d558f'
    }
    $archive = Get-Archive $url $hash -FileName "$name.tar.xz"
    # The devkit tar has XZ support even when the Windows build's tar does not.
    $tar = Join-Path $Kit 'bin/tar.exe'
    if (-not (Test-Path -LiteralPath $tar -PathType Leaf)) { $tar = "$env:SystemRoot/System32/tar.exe" }
    Write-Host "  extracting $archive"
    Invoke-Native $tar @('-xf', $archive, '-C', $scratch)
    $tree = Join-Path $scratch $name
    if (-not (Test-Path -LiteralPath "$tree/configure" -PathType Leaf)) {
        throw "Archive did not produce $name/configure"
    }
    # Publish by rename; do not merge into an incomplete or concurrent tree.
    try {
        if (Test-Path -LiteralPath $destination -PathType Container) { [IO.Directory]::Delete($destination) }
        [IO.Directory]::Move($tree, $destination)
    } catch {
        if (-not (Test-Path -LiteralPath $configure -PathType Leaf)) { throw }
    }
}

function Get-VideoArguments($Target) {
    if (-not $video) { return 'MUGEN_VIDEO_BG=0' }
    $sdk = [Environment]::GetEnvironmentVariable("FFMPEG_$($Target.Name.ToUpperInvariant())_DIR")
    if ($sdk) {
        $sdk = Resolve-BuildPath $sdk
        $libs = @('avformat', 'avcodec', 'swscale', 'avutil' | ForEach-Object { "$sdk/lib/lib$_.a" })
        $headers = @('libavformat/avformat.h', 'libavcodec/avcodec.h', 'libswscale/swscale.h', 'libavutil/avconfig.h')
        $files = $libs + @($headers | ForEach-Object { "$sdk/include/$_" })
        if (-not ($files | Where-Object { -not (Test-Path -LiteralPath $_ -PathType Leaf) })) {
            return @('MUGEN_VIDEO_BG=1', "FFMPEG_PREBUILT_INCLUDES=$(Convert-MakePath "$sdk/include")",
                ('FFMPEG_PREBUILT_LIBS=' + (($libs | ForEach-Object { Convert-MakePath $_ }) -join ' ')))
        }
        Write-Warning "$($Target.Name): incomplete FFmpeg SDK at $sdk; using the source build instead."
    }
    Initialize-FFmpegSource $Target.Kit
    # The regular Make rules reuse the architecture-specific archives and only
    # run the configure pipeline when the source build is out of date.
    return @('MUGEN_VIDEO_BG=1', 'FFMPEG_PREBUILT_LIBS=')
}

$root = $PSScriptRoot
$release = 'https://github.com/leonkasovan/mugen-unleashed/releases/download/toolchains-v1.0'
$targets = @(
    @{ Name = 'win64'; Arch = 'x64'; Triple = 'x86_64-w64-mingw32'; Build = 'build/mingw64-sdl2';
       KitVar = 'W64DEVKIT_DIR'; LegacyKit = 'C:\w64devkit';
       KitHash = '54c2bb9962e8a30c8270e34c5efc3d5fee579f53087fa7d435b95fbba2af7b2b';
       SysHash = '156f6139e8c52f9e398fdb1beb6042f62f503d218d6b55bdc72b4b29558c291c' },
    @{ Name = 'win32'; Arch = 'x86'; Triple = 'i686-w64-mingw32'; Build = 'build/mingw-sdl2';
       KitVar = 'X86DEVKIT_DIR'; LegacyKit = 'C:\x86devkit';
       KitHash = 'f7e8c79eacc4cbdd718a4cbb6519f2f370311017dc08f7750abedb4340d1b65d';
       SysHash = '7e13139cdf9be50ba828a6f54510c5fa0749f74c1a74fcd979d6746d58505603' }
)

$jobs = [Environment]::ProcessorCount
$model = [int]($env:MUGEN_MODEL3D -ne '0')
$shaders = [int]($env:MUGEN_SHADERSET -ne '0')
$zss = [int]($env:MUGEN_ZSS -ne '0')
$debug = [int]($env:DEBUG -eq '1')
$video = $env:MUGEN_VIDEO_BG -ne '0'
$selected = @()
$check = $clean = $setup = $force = $tools = $false
$scratch = $null
$environment = @{}
$enteredRoot = $false
try {
    for ($i = 0; $i -lt $args.Count; $i++) {
        $flag = $args[$i]
        if ($flag -notmatch '^(--?\w|/\w)') { throw "Unknown option: $flag (see --help)" }
        switch ($flag.TrimStart('-','/')) {
            { $_ -in 'help', 'h' } { Show-Usage; exit 0 }
            'build' { $selected += 'win32', 'win64' }
            'build32' { $selected += 'win32' }
            'build64' { $selected += 'win64' }
            'check' { $check = $true }
            'clean' { $clean = $true }
            'setup' { $setup = $true }
            'tools' { $tools = $true }
            'force' { $force = $true }
            'debug' { $debug = 1 }
            'jobs' {
                $i++
                if ($i -ge $args.Count -or $args[$i] -notmatch '^\d+$' -or
                    -not [int]::TryParse($args[$i], [ref]$jobs) -or $jobs -lt 1) {
                    throw '--jobs requires a positive integer'
                }
            }
            'model3d' { $model = 1 }
            'no-model3d' { $model = 0 }
            'no-shaderset' { $shaders = 0 }
            'zss' { $zss = 1 }
            'no-zss' { $zss = 0 }
            'no-video' { $video = $false }
            'lite' { $model = $shaders = 0; $video = $false }
            default { throw "Unknown option: $flag (see --help)" }
        }
    }
    if ($tools -and ($clean -or $check -or $setup)) {
        throw '--tools cannot be combined with --clean, --check or --setup'
    }
    if ($env:OS -ne 'Windows_NT') { throw 'build.ps1 targets Windows. Use build.sh on Linux.' }
    if ($selected.Count -gt 0) { $targets = @($targets | Where-Object { $_.Name -in $selected }) }
    if ($clean) {
        foreach ($target in $targets) {
            foreach ($path in @($target.Build, "$($target.Build)-debug")) {
                $dir = Join-Path $root $path
                if (Test-Path -LiteralPath $dir) {
                    Remove-Item -LiteralPath $dir -Recurse -Force
                    Write-Host "  Removed $dir"
                }
            }
        }
        exit 0
    }
    [void](Convert-MakePath $root)
    $cache = Resolve-BuildPath $(if ($env:WINKIT_CACHE) { $env:WINKIT_CACHE } else { 'build/downloads' })
    if (-not $cache.StartsWith((Resolve-BuildPath 'build') + '\', [StringComparison]::OrdinalIgnoreCase)) {
        throw 'WINKIT_CACHE must be inside this project''s build directory.'
    }
    foreach ($name in @('Path', 'TMP', 'TEMP', 'TMPDIR', 'MAKEFLAGS', 'MFLAGS', 'GNUMAKEFLAGS', 'MAKEFILES',
            'PKG_CONFIG_SYSROOT_DIR')) {
        $environment[$name] = [Environment]::GetEnvironmentVariable($name, 'Process')
    }
    foreach ($name in @('MAKEFLAGS', 'MFLAGS', 'GNUMAKEFLAGS', 'MAKEFILES', 'PKG_CONFIG_SYSROOT_DIR')) {
        [Environment]::SetEnvironmentVariable($name, $null, 'Process')
    }
    Push-Location -LiteralPath $root
    $enteredRoot = $true
    if (-not $check) {
        $token = [guid]::NewGuid().ToString('N').Substring(0, 12)
        $scratch = Join-Path $root "build/tmp/win-$token"
        [void][IO.Directory]::CreateDirectory($scratch)
        $env:TMP = $env:TEMP = $env:TMPDIR = $scratch
    }

    foreach ($target in $targets) {
        $kitFolder = Split-Path -Leaf $target.LegacyKit
        $target.ManagedKit = Resolve-BuildPath "build/toolchains/$kitFolder"
        $target.Sysroot = Resolve-BuildPath "build/sysroots/$($target.Name)-sysroot"
        $override = [Environment]::GetEnvironmentVariable($target.KitVar)
        $target.Kit = if ($override) { Resolve-BuildPath $override }
            elseif (-not $force -and -not (Test-Path -LiteralPath "$($target.ManagedKit)/bin/gcc.exe") -and
                (Test-Path -LiteralPath "$($target.LegacyKit)/bin/gcc.exe")) { $target.LegacyKit }
            else { $target.ManagedKit }
        Write-Host "[$($target.Name)] $($target.Kit)"
        if (-not $check) {
            Install-BuildInput $target $true
            if (-not $tools) { Install-BuildInput $target $false }
        }
        if (-not $tools -and -not (Test-Path -LiteralPath "$($target.Sysroot)/usr/lib/pkgconfig/sdl2.pc" -PathType Leaf)) {
            throw "Missing $($target.Sysroot); run without --check."
        }
        $bin = "$($target.Kit)/bin"
        $required = @('gcc', 'make', 'sh')
        if ($tools) { $required += 'cmake', 'ninja' }
        else { $required += 'ar', 'strip', 'windres', 'pkg-config' }
        foreach ($tool in $required) {
            if (-not (Test-Path -LiteralPath "$bin/$tool.exe" -PathType Leaf)) {
                throw "Missing $bin/$tool.exe; run --setup or check $($target.KitVar)."
            }
        }
        $env:Path = "$bin;$($environment['Path'])"
        $triple = Invoke-Native "$bin/gcc.exe" @('-dumpmachine')
        if ($triple -ne $target.Triple) { throw "Expected $($target.Triple), got $triple" }
        $buildDir = if ($debug) { "$($target.Build)-debug" } else { $target.Build }
        if ($tools) {
            $target.MakeArgs = @("SHELL=$(Convert-MakePath "$bin/sh.exe")", 'CC=gcc', 'CROSS_COMPILE=',
                "MUGEN_TARGET=$($target.Name)", "BUILD=$buildDir", "DEBUG=$debug",
                "SNDCLI_JOBS=$jobs", 'WINSYSROOT=', 'MUGEN_GLES=0', 'MUGEN_ROLLBACK=0', 'MUGEN_VIDEO_BG=0')
            continue
        }
        $kitVersion = Invoke-Native "$bin/gcc.exe" @('-dumpfullversion')
        $powershell = "$env:SystemRoot/System32/WindowsPowerShell/v1.0/powershell.exe"
        $makeArgs = @("SHELL=$(Convert-MakePath "$bin/sh.exe")", "WINDOWS_POWERSHELL=$($powershell.Replace('\','/'))",
            'CC=gcc', 'AR=ar', 'WINDRES=windres', 'STRIP=strip',
            'WINDOWS_PS_BUILD=1', "WINDOWS_PS_KIT=$(Convert-MakePath $target.Kit)@$kitVersion",
            "MUGEN_TARGET=$($target.Name)", "BUILD=$buildDir", 'CROSS_COMPILE=',
            "WINSYSROOT=build/sysroots/$($target.Name)-sysroot", 'INSTALL_DIR=install',
            "INSTALL_NAME=mugen-$($target.Name)$(if ($debug) { '-debug' }).exe", "DEBUG=$debug",
            "MUGEN_MODEL3D=$model", "MUGEN_SHADERSET=$shaders", "MUGEN_ZSS=$zss", 'MUGEN_GLES=0', 'MUGEN_ROLLBACK=0')
        if ($check -or $setup) {
            Invoke-Native "$bin/make.exe" ($makeArgs + @('MUGEN_VIDEO_BG=0', 'check-toolchain'))
        } else {
            $target.MakeArgs = $makeArgs + @(Get-VideoArguments $target)
        }
    }
    if (-not $tools) { Initialize-GameData $check }
    if (-not ($check -or $setup)) {
        $goals = if ($tools) { @('sndcli', 'sffcli', 'validate') } else { @('check-libs', 'install') }
        $action = if ($tools) { 'build tools' } else { 'build' }
        foreach ($target in $targets) {
            $bin = "$($target.Kit)/bin"
            $env:Path = "$bin;$($environment['Path'])"
            Write-Host "[$action $($target.Name)] $jobs jobs"
            Invoke-Native "$bin/make.exe" ($target.MakeArgs + @('-j', "$jobs") + $goals)
        }
    }
} catch {
    [Console]::Error.WriteLine("Error: $($_.Exception.Message)")
    exit 1
} finally {
    foreach ($name in $environment.Keys) {
        [Environment]::SetEnvironmentVariable($name, $environment[$name], 'Process')
    }
    if ($enteredRoot) { Pop-Location }
    if ($scratch -and (Test-Path -LiteralPath $scratch)) { Remove-Item -LiteralPath $scratch -Recurse -Force }
}
exit 0
