# Building mugen-unleashed

Run the commands from the repository root unless noted otherwise. Start with the script for **the platform you want to run on**, not just the shell you have open.

| Target | Build host | Entry point | Main output |
|---|---|---|---|
| [Windows 32-bit or 64-bit](#windows) | Windows | [`build.bat`](../build.bat) or [`build.ps1`](../build.ps1) | `mugen-win32.exe` / `mugen-win64.exe` |
| [Native Linux](#native-linux) | Linux | [`build.sh`](../build.sh) or [`build.ps1`](../build.ps1) with PowerShell 7 | `mugen-linux-x64`, `mugen-linux-x86` or `mugen-linux-arm64` |
| [Linux ARM64 handheld](#linux-arm64-cross-build) | Windows | [`port/arm64/build.bat`](../port/arm64/build.bat) or [`port/arm64/build.ps1`](../port/arm64/build.ps1) | `mugen-linux-arm64` |
| [Android ARM64](#android) | Windows | [`port/android/build.bat`](../port/android/build.bat) or [`port/android/build.ps1`](../port/android/build.ps1) | `mugen-android-arm64-v8a.apk` |
| [PS Vita](#ps-vita) | Windows | [`port/psvita/build.bat`](../port/psvita/build.bat) or [`port/psvita/build.ps1`](../port/psvita/build.ps1) | `mugen-psvita.vpk` |

The root `build.ps1` is a launcher, not a separate build implementation. It accepts PowerShell parameters and forwards the exit code from `build.bat` on Windows or `build.sh` on Linux. The port PowerShell launchers each call their own `build.bat`. On Windows, use the batch command instead if local PowerShell execution policy does not allow the wrapper to run.

Build products go under `build/`; downloads and setup scratch space normally go in `build/downloads/` and `build/tmp/`. Windows scripts can fetch setup inputs with the shared PowerShell downloader (BITS, optional `curl.exe`, then `Invoke-WebRequest`); no separately installed `curl` or `wget` is needed. Build-time compilers, SDKs and runtime graphics requirements still apply.

For the standalone sprite, sound bank and path-checking utilities, see the [asset tools guide](ASSET_TOOLS.md).

## Windows

Use the 32-bit build for fidelity comparisons with the original engine. The 64-bit build is available but is not equivalent to a full compatibility or fidelity audit.

**Command Prompt:**

```bat
build.bat /build32
build.bat /build64
build.bat /check
```

**PowerShell:**

```powershell
.\build.ps1 -Build32 -Jobs 8
.\build.ps1 -Build64
.\build.ps1 -Check
```

Use just `build.bat` or `.\build.ps1` with no arguments to build and install both architectures. The batch file accepts `/flag` and `--flag`. The PowerShell launcher accepts `-Build`, `-Build32`, `-Build64`, `-Setup`, `-Check`, or `-Clean` as alternative modes; `-Force` and `-Jobs N` are modifiers.

| Batch / PowerShell | What it does |
|---|---|
| `/setup` / `-Setup` | Prepare the devkits, dependencies and game data without compiling. |
| `/check` / `-Check` | Verify what is installed; neither fetch nor build. |
| `/force` / `-Force` | Reinstall kits and dependency trees even if they exist. A verified download cache can still be reused. Pair with `/setup` or `-Setup` to stop before building. |
| `/clean` / `-Clean` | Remove root build output and `build/tmp/`, not the game tree, download cache or installed sysroots. |

The script installs the MinGW kits under `C:\x86devkit` and `C:\w64devkit` by default (`X86DEVKIT_DIR` and `W64DEVKIT_DIR` override them). It verifies the pinned kit and dependency downloads, unpacks `build/sysroots/win32-sysroot` and `build/sysroots/win64-sysroot`, builds with the selected kit, and copies the stripped executable into `install/`. No MSYS2 is required. SDL2, SDL2_mixer, SDL2_ttf and their dependencies link statically; the executables still use Windows system DLLs.

| Target | Build output | Installed executable |
|---|---|---|
| Win32 | `build/mingw-sdl2/mugen-win32.exe` | `install/mugen-win32.exe` |
| Win64 | `build/mingw64-sdl2/mugen-win64.exe` | `install/mugen-win64.exe` |

### Windows: build with Make directly

After setup, put the matching kit first on `PATH`. The compiler triple (`gcc -dumpmachine`) selects the target: `i686-w64-mingw32` for Win32 and `x86_64-w64-mingw32` for Win64. The 64-bit kit's `-m32` is not a substitute for the 32-bit kit and its dependencies.

```bat
set "PATH=C:\x86devkit\bin;%PATH%"
make SHELL=C:/x86devkit/bin/sh.exe check-toolchain
make SHELL=C:/x86devkit/bin/sh.exe -j8 DEBUG=1
make SHELL=C:/x86devkit/bin/sh.exe DEBUG=1 install
```

Use the w64devkit `PATH` and `SHELL` for Win64. Omit `DEBUG=1` for release; debug builds use a separate `-debug` directory and executable name. The root Windows launchers target release; use Make for Windows debug builds. The Makefile finds the default dependency trees automatically; set `WINSYSROOT=<dir>` to use another one. If pkg-config can't find packages, check the compiler triple, the sysroot for that architecture and the `.pc` files. Use `C:/...` paths for native pkg-config, not `/c/...`. `make V=1` shows the full commands.

`make validate sffcli` builds the standalone path checker and SFF tool into the same `BUILD` directory; neither needs the engine or SDL. `make sndcli` builds the optional SND converter, which needs libsndfile's development files or `SNDCLI_CFLAGS` / `SNDCLI_LIBS` pointing at a libsndfile install (Windows: unpack the release ZIP and keep `sndfile.dll` beside the executable). See the [asset tools guide](ASSET_TOOLS.md#build) for the overrides and command-line options.

## Native Linux

Install the distribution development packages first. On Debian or Ubuntu:

```sh
sudo apt-get install build-essential pkg-config libsdl2-dev libsdl2-mixer-dev \
    libsdl2-ttf-dev libpng-dev zlib1g-dev libglu1-mesa-dev
```

For GLES builds, install GLES development headers (`libgles-dev` on current Debian/Ubuntu) instead of desktop GL/GLU when the target does not use them. Linux links the distribution's SDL2 and other system libraries dynamically. WebM backgrounds are enabled by default; see [WebM video backgrounds](#webm-video-backgrounds) for the source dependency and opt-out.

The standalone asset tools need no SDL or engine objects, and the engine build does not need them: `make sndcli` additionally needs `libsndfile1-dev` (1.1 or newer with Ogg Vorbis support), while `make sndcli sffcli validate` covers all three. Leave `libsndfile1-dev` out if you only want the engine. See the [asset tools guide](ASSET_TOOLS.md).

```sh
./build.sh --check          # check tools and packages only
./build.sh                 # fetch missing default game data, build and install
./build.sh --debug --jobs 8
# Same debug build from PowerShell 7 on Linux:
pwsh -File ./build.ps1 -DebugBuild -Jobs 8
```

`--setup` (PowerShell `-Setup`) verifies prerequisites and prepares game data without building. The host compiler triple selects `linux-x64`, `linux-x86`, or `linux-arm64`. Output is `build/<target>-sdl2/mugen-<target>` and `install/mugen-<target>`; debug adds `-debug` to the output directory and binary. Missing game data does not prevent compiling the engine, but is required to run it.

To build by hand, use `make -j8`, then `make install`. `make clean` removes intermediates; `make distclean` removes the selected output tree. Native ARM64 defaults to GLES 3.0, other native Linux builds to desktop OpenGL. For GLES with 3D models, use `MUGEN_GLES=1 MUGEN_MODEL3D=1 ./build.sh` or pass the same variables to Make. See [Using 3D stages](3D_STAGES.md) for runtime settings. `build.sh` is for native builds: if you are cross-compiling from Linux, drive Make with `CROSS_COMPILE=aarch64-linux-gnu-` (including the trailing hyphen for this toolchain) and `XSYSROOT=<dir>` instead.

## Linux ARM64 cross-build

From Windows, first check the target's architecture and glibc. Choose a toolchain whose binary can run with that glibc; an incompatible binary fails at loader startup before the engine can log anything. For ArkOS on the RG351MP (glibc 2.30), use the default Arm GNU 9.2 kit. The optional `ARM64_TOOLCHAIN=15.3` is for newer devices, not that handheld.

**Command Prompt:**

```bat
ssh ark@192.168.7.2 "uname -m; ldd --version | head -1"
build.bat /setup
port\arm64\build.bat --setup
port\arm64\build.bat --jobs 8
```

**PowerShell:**

```powershell
.\build.ps1 -Setup
.\port\arm64\build.ps1 -Setup
.\port\arm64\build.ps1 -Jobs 8
```

The root setup supplies the host devkit's Make and shell; the port uses its own cross-compiler and verifies `build/sysroots/arm64-sysroot`. Use `--check-tools` / `-CheckTools` to check setup. The output is `build/linux-arm64-aarch64-none-linux-gnu-sdl2/mugen-linux-arm64`; `--debug` / `-Debug` uses a separate debug directory and binary. GLES and 3D models are on by default. `--no-model3d` / `-NoModel3d` disables models; `--no-video` skips the default WebM support.

The ARM64 sysroot is a published dependency tree, not the compiler's glibc sysroot. It supplies shared SDL libraries, headers, relocatable pkg-config metadata and link-only dependency libraries under `usr/lib/rpath/`. The target still needs the matching runtime libraries. Do not merge an arbitrary distribution root into the cross-toolchain or assume a successful link proves glibc compatibility. See the [ARM64 port README](../port/arm64/README.md#the-dependency-tree) for sysroot overrides and inspection.

To build and upload the binary to an existing game tree, use `port\arm64\build.bat --upload --device ark@192.168.7.2` or `.\port\arm64\build.ps1 -Upload -Device ark@192.168.7.2`. The script uses tar over SSH rather than SFTP and normally keeps the previous binary as `.prev`. Check `ldd ./mugen-linux-arm64` on the device before launching it from the game directory. See [ARM64 upload options](../port/arm64/README.md#uploading-to-the-device) and [device testing](#arm64-device-testing).

## Android

The Windows port scripts bootstrap the JDK, SDK/NDK and native dependency prefixes, then run Gradle and CMake. The root Makefile does not build the APK. Setup needs internet access on a fresh checkout; no Bash or Python is required for the default workflow.

**Command Prompt:**

```bat
port\android\build.bat --setup
port\android\build.bat --check-tools
port\android\build.bat
```

**PowerShell:**

```powershell
.\port\android\build.ps1 -Setup
$env:GAME_DATA_DIR = (Resolve-Path .\install).Path
.\port\android\build.ps1 -Debug -NoAssets
```

A plain build packages assets from `install/` by default (override with `GAME_DATA_DIR`). Omit `-NoAssets` / `--no-assets` when you want to package that tree. `--setup` stops before APK packaging; `--check-tools` checks the installed toolchain without fetching. `--clean` removes generated app build/staging output, not downloaded tools. The current app packages only `arm64-v8a`; output is `build/android/mugen-android-arm64-v8a.apk` or `build/android/mugen-android-arm64-v8a-debug.apk`.

| Input | Current version / location |
|---|---|
| JDK | 17 (Temurin when downloaded by setup) |
| Android SDK | Platform 34; build-tools 33.0.1; platform-tools for `adb` |
| NDK / CMake | 27.1.12297006 / 3.22.1, as pinned in [app/build.gradle](../port/android/app/build.gradle) |
| Gradle / Android Gradle Plugin | Wrapper 8.1.1 / plugin 8.1.1 |
| Native SDL2 libraries | Default prefixes under `build/android/`; override with `SDL2_DEPS_DIR` and `SDL2_COMPANION_DIR` |

The GLES 3.0 renderer is built by default; `--model3d` / `-Model3d` enables models, and `--no-video` disables the default WebM support. For a custom release key set `ANDROID_KEYSTORE`, `ANDROID_KEYSTORE_PASS`, `ANDROID_KEY_ALIAS` (defaults to `androidkey`) and `ANDROID_KEY_PASS` (defaults to the store password). Without a keystore, the release variant falls back to debug signing. To install a built APK onto a connected test device use `adb install -r <path-to-apk>` from the SDK's platform-tools. See the [Android port README](../port/android/README.md) for custom dependency prefixes, game data staging and renderer diagnostics.

For Linux host tests (not an Android device or APK test), install the native SDL2 development packages, plus CMake, then run:

```sh
cmake -S port/android/tests -B build/android-native-tests -DNATIVE_SDL2_SANITIZE=ON
cmake --build build/android-native-tests -j4
ctest --test-dir build/android-native-tests --output-on-failure
```

## PS Vita

Use the Vita-specific Windows script, not the root Makefile. It verifies and installs the published VitaSDK when missing (`C:\vitasdk` by default; override with `VITASDK_DIR`), then runs the SDK's CMake and Ninja and packages the VPK.

**Command Prompt:**

```bat
port\psvita\build.bat --setup
port\psvita\build.bat --check-tools
port\psvita\build.bat
```

**PowerShell:**

```powershell
.\port\psvita\build.ps1 -Setup
.\port\psvita\build.ps1 -Debug
```

Output: `build/psvita/mugen-psvita.vpk` by default, with the corresponding `.self`; debug adds `-debug` to the names. The default VPK packages game data; `--data DIR` selects another tree and `--no-data` / `-NoData` packages the engine without it. The basic 3D model profile is on by default; `--no-model3d` disables it. OpenGL via vitaGL needs `libshacccg.suprx`; the port bundles it by default. Copy the VPK to the Vita and install it in VitaShell. See [Vita installation and verification](../port/psvita/README.md#installing) for device paths, package checks and game-data handling.

## Optional features

The Windows, Linux, ARM64, Android and PS Vita build scripts accept `--model3d` / `--no-model3d`, `--no-shaderset` and `--no-video`. Model defaults are unchanged (for example, Android models are still opt-in). These switches can be combined, e.g. `./build.sh --no-model3d --no-shaderset --no-video` or `build.bat /build32 --no-model3d --no-shaderset --no-video`. Port PowerShell wrappers also accept `-Model3d`, `-NoModel3d`, `-NoShaderSet` and `-NoVideo`.

For direct Make builds use `MUGEN_MODEL3D=0` and `MUGEN_SHADERSET=0`; for CMake use `-DMUGEN_MODEL3D=OFF` and `-DMUGEN_SHADERSET=OFF`. Direct Android Gradle builds use `-PmugenModel3d=OFF` and `-PmugenShaderSet=OFF`.

`--no-shaderset` omits custom sprite effects, not the renderer's built-in shaders. To compare with and without pack effects using the same executable, set `[Video] ShaderSet = 0` in `data/mugen.cfg` and restart. See [ShaderSet](SHADERSET.md).

## WebM video backgrounds

Windows (32- and 64-bit), Linux (including ARM64), Android and PS Vita builds enable WebM by default. The build compiles the pinned FFmpeg source with local-file VP8/VP9 decoding only. The build scripts initialize the submodule if needed. Before running Make, CMake or Gradle directly, run:

```sh
git submodule update --init --depth 1 third_party/ffmpeg-7.1.5
```

FFmpeg needs a host POSIX shell and GNU Make, including with Ninja-based Android and Vita builds. On Windows put a supported devkit's `bin` directory on `PATH`; for Android, the root `build.bat /setup` can install the kit. The engine does not require a system FFmpeg install or FFmpeg runtime DLLs. Distributions of the statically linked binaries must follow [FFmpeg's LGPL requirements](https://ffmpeg.org/legal.html).

Use `make MUGEN_VIDEO_BG=0` (or set `MUGEN_VIDEO_BG=0` in the environment for `build.bat`/`build.sh`), `--no-video` for the port scripts, `-DMUGEN_VIDEO_BG=OFF` for direct CMake builds, or `-PmugenVideoBg=OFF` for direct Android Gradle builds.

For a stage, add a layer like this and put `backdrop.webm` beside the DEF:

```ini
[BG Backdrop]
type = video
path = backdrop.webm
loop = 1
```

Video plays silently and fits the render target while preserving its aspect ratio. OpenGL uses a texture; System and OpenGLScreen use the software sprite path. Use low-resolution clips on handhelds. `make check-webm` exercises decoding, reset, looping and software drawing with synthetic VP8/VP9 clips; the test additionally needs the `ffmpeg` command with libvpx encoders.

## Verify a build

For Windows or Linux, start the installed executable from the game directory so it finds `data/`, `chars/`, and `stages/`. For example:

```bat
cd install
mugen-win32.exe -nosound -p1 kfm -p2 kfm
```

On Linux use `./mugen-linux-x64` or the installed binary for your architecture. Check `mugen.log` for the renderer, stage and character loads. For a fidelity check, run the original and the rebuilt engine with the same scenario and timeout and compare the logs with `tools/compare_logs.py`; a successful build alone is not a fidelity check. See [binary analysis and validation](ANALYSIS.md) for context.

### ARM64 device testing

For a renderer or sprite benchmark, build into a separate directory. With the ARM64 toolchain and x86devkit on `PATH` on Windows, a sprite-only baseline is:

```powershell
make -j8 MUGEN_TARGET=linux-arm64 CROSS_COMPILE=aarch64-none-linux-gnu- `
  XSYSROOT=build/sysroots/arm64-sysroot BUILD=build/tmp/arm64-test `
  MUGEN_GLES=1 MUGEN_MODEL3D=0 MUGEN_VIDEO_BG=0 SHELL=C:/x86devkit/bin/sh.exe
```

Put the candidate under the device game tree's `build/tmp/` rather than replacing its launcher binary. If manually piping a tar stream into SSH on Windows, use `cmd.exe` or PowerShell 7.4+ to preserve binary bytes.

Run a fixed-seed match from the device's game directory. Capture `MUGEN_FRAME_TRACE=build/tmp/arm64-test/match.csv`, exit the game cleanly to flush the trace, and compare the same steady-state window in each run. Count rendered frames separately from skipped ones, and keep the game assets, renderer, zoom and config fixed between runs. For pixel checks, use matching round ticks and keep overlay text constant; the pre-presentation capture does not include the ShowFPS overlay. See the [ARM64 optimization notes](../port/arm64/OPTIMIZING_ARM64_PLAN.md) for the benchmark methodology and device limitations.

For CPU profiles, set `MUGEN_PROF=1` and `MUGEN_PROF_OUT=build/tmp/arm64-test/mugen.prof` on the device, then copy the profile back. Symbolize it with `python3 tools/prof_symbolize.py <profile> --binary <matching-unstripped-binary>`. SELF counts leaf samples; INCLUSIVE counts stacks containing the function. This samples CPU time, not time spent waiting in swap. Use `--lib NAME=PATH` with the matching shared library to resolve its frames. Keep the binary and libraries from the measured build; host builds or stripped replacements are not appropriate substitutes.

The original platform guides also contain older renderer experiments, ABI audits and toolchain research. They are historical records, not build instructions. For example, `git show d11d12f:docs/BUILD-LINUX.md` retrieves the pre-consolidation Linux guide.
