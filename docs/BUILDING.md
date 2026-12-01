# Building mugen-unleashed

Run the commands from the repository root unless noted otherwise. Start with the script for **the platform you want to run on**, not just the shell you have open.

| Target | Build host | Entry point | Main output |
|---|---|---|---|
| [Windows 32-bit or 64-bit](#windows) | Windows | [`build.ps1`](../build.ps1) or [`build.bat`](../build.bat) | `mugen-win32.exe` / `mugen-win64.exe` |
| [Native Linux](#native-linux) | Linux | [`build.sh`](../build.sh) | `mugen-linux-x64`, `mugen-linux-x86` or `mugen-linux-arm64` |
| [Linux ARM64 handheld](#linux-arm64-cross-build) | Windows | [`port/arm64/build.bat`](../port/arm64/build.bat) | `mugen-linux-arm64` |
| [Android ARM64](#android) | Windows | [`port/android/build.bat`](../port/android/build.bat) | `mugen-android-arm64-v8a.apk` |
| [PS Vita](#ps-vita) | Windows | [`port/psvita/build.bat`](../port/psvita/build.bat) | `mugen-psvita.vpk` |

Build products go under `build/`; downloads and setup scratch space normally go in `build/downloads/` and `build/tmp/`. Windows scripts can fetch setup inputs with the shared PowerShell downloader (BITS, optional `curl.exe`, then `Invoke-WebRequest`); no separately installed `curl` or `wget` is needed. Build-time compilers, SDKs and runtime graphics requirements still apply.

For the standalone sprite, sound bank and path-checking utilities, see the [asset tools guide](ASSET_TOOLS.md).

## Windows

Use the 32-bit build for fidelity comparisons with the original engine. The 64-bit build is available but is not equivalent to a full compatibility or fidelity audit.

### PowerShell

```powershell
.\build.ps1                 # build and install both architectures
.\build.ps1 --build32       # Win32 only
.\build.ps1 --build64 --debug --jobs 8
.\build.ps1 --check         # verify prerequisites without installing or building
```

The script works from any working directory and requires Windows PowerShell 5.1 or PowerShell 7 on Windows. It does not invoke `build.bat` or require Bash or MSYS2. It uses the devkit's GNU Make and bundled `sh.exe` for inline recipes and, when FFmpeg must be compiled from source, its POSIX configure pipeline. Python is optional for merging the window icons. When execution policy blocks a local run, use `powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\build.ps1` for that invocation.

`--setup`, `--check`, and `--clean` do not build; combine them with `--build32` or `--build64` to limit the operation to one architecture. `--clean` removes only the selected release/debug build trees. `--force` refreshes managed kits and sysroots from pinned downloads. The script verifies SHA-256 before extraction and never overwrites existing game assets. Options also accept `/flag` or `-flag`.

New kits install under `build/toolchains/` using 7-Zip if installed (including on GitHub Actions), or Windows `tar.exe` if it supports the archive's LZMA compression. Existing `C:\x86devkit` and `C:\w64devkit` installations are reused when no managed kit is present. `X86DEVKIT_DIR` and `W64DEVKIT_DIR` point to **existing** kits and are never modified. `WINKIT_CACHE` can point to another directory under `build/` (default `build/downloads/`). The sysroots and executable locations are the same as for `build.bat`.

**WebM is enabled by default.** The build reuses FFmpeg archives in the matching build tree or uses `FFMPEG_WIN32_DIR` / `FFMPEG_WIN64_DIR` to find a MinGW static SDK with `include/` and `lib/`. Supply `libavformat.a`, `libavcodec.a`, `libswscale.a`, and `libavutil.a` built for the selected architecture with the project's minimal WebM configuration (no extra codec-library dependencies). Otherwise, PowerShell downloads and verifies the pinned FFmpeg 7.1.5 release, unpacks it into `third_party/ffmpeg-7.1.5` with Windows' `tar.exe`, and Make builds the static libraries. `FFMPEG_URL` and `FFMPEG_SHA256` can select a mirror and its verified digest. Use `--no-video` to skip FFmpeg. Models, custom sprite effects and ZSS are also enabled by default.

### Legacy batch entry point

```bat
build.bat /build32
build.bat /build64
build.bat /check
```

Use `build.bat` with no arguments to build and install both architectures. It accepts `/flag` and `--flag` interchangeably and can build FFmpeg from source.

| Flag | What it does |
|---|---|
| `/setup` | Prepare the devkits, dependencies and game data without compiling. |
| `/check` | Verify what is installed; neither fetch nor build. |
| `/force` | Reinstall kits and dependency trees even if they exist. A verified download cache can still be reused. Pair with `/setup` to stop before building. |
| `/clean` | Remove root Windows build output and the batch script's staging directory, not the game tree, download cache or installed sysroots. |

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

Use the w64devkit `PATH` and `SHELL` for Win64. Omit `DEBUG=1` for release; debug builds use a separate `-debug` directory and executable name. The root Windows `build.bat` targets release; use Make for Windows debug builds. The Makefile finds the default dependency trees automatically; set `WINSYSROOT=<dir>` to use another one. If pkg-config can't find packages, check the compiler triple, the sysroot for that architecture and the `.pc` files. Use `C:/...` paths for native pkg-config, not `/c/...`. `make V=1` shows the full commands.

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
```

`--setup` verifies prerequisites and prepares game data without building. The host compiler triple selects `linux-x64`, `linux-x86`, or `linux-arm64`. Output is `build/<target>-sdl2/mugen-<target>` and `install/mugen-<target>`; debug adds `-debug` to the output directory and binary. Missing game data does not prevent compiling the engine, but is required to run it.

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

The root setup supplies the host devkit's Make and shell; the port uses its own cross-compiler and verifies `build/sysroots/arm64-sysroot`. Use `--check-tools` to check setup. The output is `build/linux-arm64-aarch64-none-linux-gnu-sdl2/mugen-linux-arm64`; `--debug` uses a separate debug directory and binary. GLES and 3D models are on by default. `--no-model3d` disables models; `--no-video` skips the default WebM support.

The ARM64 sysroot is a published dependency tree, not the compiler's glibc sysroot. It supplies shared SDL libraries, headers, relocatable pkg-config metadata and link-only dependency libraries under `usr/lib/rpath/`. The target still needs the matching runtime libraries. Do not merge an arbitrary distribution root into the cross-toolchain or assume a successful link proves glibc compatibility. See the [ARM64 port README](../port/arm64/README.md#the-dependency-tree) for sysroot overrides and inspection.

To build and upload the binary to an existing game tree, use `port\arm64\build.bat --upload --device ark@192.168.7.2`. The script uses tar over SSH rather than SFTP and normally keeps the previous binary as `.prev`. Check `ldd ./mugen-linux-arm64` on the device before launching it from the game directory. See [ARM64 upload options](../port/arm64/README.md#uploading-to-the-device) and [device testing](#arm64-device-testing).

## Android

The Windows port scripts bootstrap the JDK, SDK/NDK and native dependency prefixes, then run Gradle and CMake. The root Makefile does not build the APK. Setup needs internet access on a fresh checkout; no Bash or Python is required for the default workflow.

```bat
port\android\build.bat --setup
port\android\build.bat --check-tools
port\android\build.bat
```

A plain build packages assets from `install/` by default (override with `GAME_DATA_DIR`). Pass `--no-assets` when you do not want to package that tree. `--setup` stops before APK packaging; `--check-tools` checks the installed toolchain without fetching. `--clean` removes generated app build/staging output, not downloaded tools. The current app packages only `arm64-v8a`; output is `build/android/mugen-android-arm64-v8a.apk` or `build/android/mugen-android-arm64-v8a-debug.apk`.

| Input | Current version / location |
|---|---|
| JDK | 17 (Temurin when downloaded by setup) |
| Android SDK | Platform 34; build-tools 33.0.1; platform-tools for `adb` |
| NDK / CMake | 27.1.12297006 / 3.22.1, as pinned in [app/build.gradle](../port/android/app/build.gradle) |
| Gradle / Android Gradle Plugin | Wrapper 8.1.1 / plugin 8.1.1 |
| Native SDL2 libraries | Default prefixes under `build/android/`; override with `SDL2_DEPS_DIR` and `SDL2_COMPANION_DIR` |

The GLES 3.0 renderer is built by default; `--model3d` enables models, and `--no-video` disables the default WebM support. For a custom release key set `ANDROID_KEYSTORE`, `ANDROID_KEYSTORE_PASS`, `ANDROID_KEY_ALIAS` (defaults to `androidkey`) and `ANDROID_KEY_PASS` (defaults to the store password). Without a keystore, the release variant falls back to debug signing. To install a built APK onto a connected test device use `adb install -r <path-to-apk>` from the SDK's platform-tools. See the [Android port README](../port/android/README.md) for custom dependency prefixes, game data staging and renderer diagnostics.

For Linux host tests (not an Android device or APK test), install the native SDL2 development packages, plus CMake, then run:

```sh
cmake -S port/android/tests -B build/android-native-tests -DNATIVE_SDL2_SANITIZE=ON
cmake --build build/android-native-tests -j4
ctest --test-dir build/android-native-tests --output-on-failure
```

## PS Vita

Use the Vita-specific Windows script, not the root Makefile. It verifies and installs the published VitaSDK when missing (`C:\vitasdk` by default; override with `VITASDK_DIR`), then runs the SDK's CMake and Ninja and packages the VPK.

```bat
port\psvita\build.bat --setup
port\psvita\build.bat --check-tools
port\psvita\build.bat
```

Output: `build/psvita/mugen-psvita.vpk` by default, with the corresponding `.self`; debug adds `-debug` to the names. The default VPK packages game data; `--data DIR` selects another tree and `--no-data` packages the engine without it. The basic 3D model profile is on by default; `--no-model3d` disables it. OpenGL via vitaGL needs `libshacccg.suprx`; the port bundles it by default. Copy the VPK to the Vita and install it in VitaShell. See [Vita installation and verification](../port/psvita/README.md#installing) for device paths, package checks and game-data handling.

## Background music

All targets decode background music through SDL2_mixer. Existing `[Music]`
blocks for `mpg123`, `vorbisplug`, or any other external plugin are ignored;
no plugin library is loaded. The first `plugin = sdlmix` block still supplies
settings outside Android. If that block is absent, playback uses the defaults.
Android always uses its defaults and advertises only WAV, MP3 and Ogg Vorbis.
MIDI and tracker support elsewhere depends on the SDL2_mixer build. Legacy
ReplayGain settings and sample-accurate loop points are no longer applied;
looping repeats the whole track.

## Optional features

The Windows (`build.ps1` and `build.bat`) and Linux (`build.sh`) scripts compile models, custom sprite sets, WebM backgrounds and ZSS scripting in by default; `--no-model3d`, `--no-shaderset`, `--no-video` and `--no-zss` turn any of them off. `--model3d` is still accepted as an explicit enable (it matches the default, so existing commands keep working). `--lite` turns all three off at once, the same as `--no-model3d --no-shaderset --no-video`, for a smaller, faster build. These switches can be combined, e.g. `./build.sh --no-model3d --no-shaderset --no-video`, `./build.sh --lite` or `build.bat /build32 --no-model3d --no-shaderset --no-video`. The ARM64 and PS Vita scripts also default models on and accept `--model3d` / `--no-model3d`, `--no-shaderset` and `--no-video`; the Android script keeps models opt-in (`--model3d`). All three accept `--zss` / `--no-zss`.

For direct Make builds use `MUGEN_MODEL3D=0` and `MUGEN_SHADERSET=0`; for CMake use `-DMUGEN_MODEL3D=OFF` and `-DMUGEN_SHADERSET=OFF`. Direct Android Gradle builds use `-PmugenModel3d=OFF` and `-PmugenShaderSet=OFF`.

ZSS scripting is compiled in by default on every target. `--no-zss` turns it off, and `--zss` is accepted as an explicit enable (it matches the default). `--lite` does **not** disable it — that flag is about renderer size, and a build without ZSS cannot load a `.zss` character. Direct builds use `make MUGEN_ZSS=0`, `-DMUGEN_ZSS=OFF` for CMake, or `-PmugenZss=OFF` for Android Gradle. A disabled build rejects a character whose DEF names a `.zss` file in `st`, `st0`-`st9` or `stcommon`, printing `ZSS scripting is not enabled in this build` and the path; it does not fall back to running the character's CNS, because the states that file holds are simply absent. Rebuild without `--no-zss` to play such a character. See [ZSS scripting](ZSS_SCRIPTING.md).

`--no-shaderset` omits custom sprite effects, not the renderer's built-in shaders. To compare with and without pack effects using the same executable, set `[Video] ShaderSet = 0` in `data/mugen.cfg` and restart. See [ShaderSet](SHADERSET.md).

## Asset packs (PhysicsFS)

`MUGEN_PHYSFS=1` adds a read-only ZIP backend behind `src/assetio.c`, selected at
run time with `-pack <zipfile>`. It is off by default: without the switch the
engine has no pack code at all and `-pack` is refused, so a default build reads
the game tree exactly as before. The full design, precedence rules and limits are
in [the file I/O plan](FILE_IO_PLAN.md).

```sh
make MUGEN_PHYSFS=1                       # GNU Make (Windows and Linux)
make MUGEN_PHYSFS=1 check-assetio         # the layer's own test
```

```bat
mugen-win32.exe -nosound -pack assets.zip -p1 kfm -p2 kfm
```

A pack holds the same layout as the game tree (`chars/kfm/kfm.cns`,
`data/fight.def`, `stages/stage0.sff`, ...) and is consulted only when the loose
file is absent, so a pack can add or replace individual assets without changing
how the tree is searched. What a pack must not hold is anything the engine
writes or owns: `data/mugen.cfg` and the platform overlay, `cmdline`, saves,
learned AI, logs and screenshots stay native files, and a pack's copy of a
config is never read.

Only the ZIP archiver is compiled (the other PhysicsFS archivers are switched
off with `PHYSFS_SUPPORTS_*`), and the vendored 3.3.0 source is consumed as-is
under its zlib licence. The pack is mounted after the game directory is entered,
so a relative `-pack` path means the tree being played, and it is unmounted at
shutdown and on an Android folder switch.

Status of this feature, stated plainly:

- Verified here: Windows win32 build and `make check-assetio`; a quick-VS run with
  `chars/kfm/kfm.cns`, `chars/kfm/kfm.sff`, `data/fight.def` and a stage SFF
  deleted from the tree and served from the pack produced a log identical to the
  loose run except for the `Mounted asset pack` line.
- Not yet supported from a pack: TrueType fonts (`font.c` still calls
  `TTF_OpenFont`), WebM backgrounds (FFmpeg opens a path), glTF models (cgltf
  opens a path) and Lua sources loaded with `luaL_loadfile`. These log the same
  failure they would for a missing file.
- Not verified: Linux, Linux ARM64/GLES, Android and PS Vita builds with the
  switch on. The Makefile selects `physfs_platform_posix.c` +
  `physfs_platform_unix.c` there, and `port/cmake/PhysFS.cmake` selects the
  Android/Vita drivers, but none of those has been built or run. Android's
  driver additionally needs a `PHYSFS_AndroidInit` handoff that is not wired up
  yet.

## WebM video backgrounds

Windows (32- and 64-bit), Linux (including ARM64), Android and PS Vita builds enable WebM by default. The build compiles the pinned FFmpeg source with local-file VP8/VP9 decoding only.

The FFmpeg 7.1.5 source is **downloaded**, not a git submodule: `tools/fetch_ffmpeg.sh` fetches the official release archive from ffmpeg.org into `third_party/ffmpeg-7.1.5/`, verifies a pinned SHA-256 and unpacks it, caching the archive in `build/downloads/`. This is what lets a zip checkout — no `.git`, so no submodules — build WebM. Every build entry point fetches it on demand; to do it yourself before running Make, CMake or Gradle directly:

```sh
sh tools/fetch_ffmpeg.sh
```

FFmpeg needs a host POSIX shell and GNU Make, including with Ninja-based Android and Vita builds. On Windows put a supported devkit's `bin` directory on `PATH`; for Android, the root `build.bat /setup` can install the kit. The engine does not require a system FFmpeg install or FFmpeg runtime DLLs. Distributions of the statically linked binaries must follow [FFmpeg's LGPL requirements](https://ffmpeg.org/legal.html).

Use `make MUGEN_VIDEO_BG=0` (or set `MUGEN_VIDEO_BG=0` in the environment for `build.ps1`/`build.bat`/`build.sh`), `--no-video` for the build scripts, `-DMUGEN_VIDEO_BG=OFF` for direct CMake builds, or `-PmugenVideoBg=OFF` for direct Android Gradle builds.

For a stage, add a layer like this and put `backdrop.webm` beside the DEF:

```ini
[BG Backdrop]
type = video
path = backdrop.webm
loop = 1
```

Video plays silently and fits the render target while preserving its aspect ratio. OpenGL uses a texture; System and OpenGLScreen use the software sprite path. Use low-resolution clips on handhelds. `make check-webm` exercises decoding, reset, looping and software drawing with synthetic VP8/VP9 clips; the test additionally needs the `ffmpeg` command with libvpx encoders.

`path` is resolved against the directory of the file that names it, like `spr` and every other asset key — the working directory is not searched. A clip kept in `video/` needs `path = ../video/backdrop.webm`; there is no `video/` search path. A layer whose file is missing or cannot be decoded logs the resolved path before the stage or storyboard load fails.

## Verify a build

For Windows or Linux, start the installed executable from the game directory so it finds `data/`, `chars/`, and `stages/`. For example:

```bat
cd install
mugen-win32.exe -nosound -p1 kfm -p2 kfm
```

On Linux use `./mugen-linux-x64` or the installed binary for your architecture. Check `mugen.log` for the renderer, stage and character loads. For a fidelity check, run the original and the rebuilt engine with the same scenario and timeout and compare the logs with `tools/compare_logs.py`; a successful build alone is not a fidelity check. See [validation](../README.md#validation) for the test gates and `AGENTS.md` for the log-comparison workflow.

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
