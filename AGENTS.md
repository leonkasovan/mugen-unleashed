# AGENTS

Working notes for anyone (human or agent) building, testing or changing
mugen-unleashed. Read this first, then the doc it points at for the topic.

## The one rule that overrides everything

**Keep temporary files inside this project.** Write scratch files, logs, build
output and test artefacts under this repository — `build/` (ignored by git) or a
new ignored directory — and nowhere else. Do not write to `$HOME`, `/tmp`,
`%TEMP%`, `C:/Users/...`, or any path outside the project tree. If a tool
insists on a system temp directory, point it back inside the project
(`TMPDIR=./build/tmp`, `-B build/tmp`, …). When you are done, delete what you
created.

Corollaries learned the hard way:

- MSYS bash rewrites `/tmp/x` to `C:/Users/<user>/AppData/Local/Temp/x` when it
  hands a path to a native Windows binary. That silently puts files outside the
  project. Use project-relative paths.
- Native Windows tools do not inherit the MSYS working directory. Use absolute
  paths or `cd` inside the same command.
- **Two sanctioned exceptions**, both because the thing is not our artefact and
  cannot work anywhere else:
  - CBM keeps its own config and index under the user profile. That is the
    tool's state, not ours, and it is not ours to move — see
    [Exploring the code with CBM](#exploring-the-code-with-cbm).
  - VitaSDK lives at `C:/vitasdk` (or `VITASDK_DIR=`), installed there by
    `port\psvita\build.bat`. A toolchain has to sit at the path the environment
    variables name and other Vita tools expect; its 600 MB of unpacked SDK does
    not belong in a git-ignored build tree. What the script *downloads* still
    goes to `build/downloads/`, and its staging still happens in `build/tmp/`.

Everything *we* create still goes in the project.

## What this is

A C reconstruction of the M.U.G.E.N 1.1 Beta 1 engine, rebuilt from the original
`mugen.exe` (32-bit PE, MSVC 2008). The original's modules are reproduced one
file each, alongside the port, renderer, scripting and asset-format additions;
`src/` now holds 123 `.c` files and 92 `.h`. The original addresses and
prototypes are in `src/symbols.h`, and each reconstructed module's header
comment names its original address range.

**Fidelity is the product.** The goal is the original's behaviour *including its
bugs*. Do not "fix" quirks: they are documented in each function's comment
("Quirks kept from the original"). Fixes and new features must be marked as such
in the code.

## Layout

```
src/            124 .c + 93 .h — the engine: the reconstructed original modules
                plus the port, renderer, scripting and asset additions
  mugen.h       common header; type headers describe the original's structs
  symbols.h     every prototype and global, with the original's addresses
  globals.c     the globals, with their initial values from the original .data
  platform_main_win32.c  SDL2 Windows command-line/log entry
  sdl2video.c   explicit engine display operations over SDL2
  sdl2surface.c shared SDL2 scaler, proven against SDL_gfx by test_zoomdiff
  mugen.rc      error dialog (200), version info, icon 101 from res/icons
third_party/    Lua 5.1.4, libpng 1.2.38, glad 2.1 and glad-es-3.0, minizip
                0.15, physfs 3.3.0 (optional ZIP asset packs, MUGEN_PHYSFS=1),
                lz4 1.10.0 (sprite format 13, a mugen-unleashed addition),
                ggpo (rollback netplay), sdk, libresample, vitagl,
                cgltf-1.14 and stb (upstream desktop 3D model support).
                ffmpeg-7.1.5 is NOT tracked: tools/fetch_ffmpeg.sh downloads the
                release archive into it (docs/BUILDING.md, "WebM video backgrounds")
port/cmake/     platform-only CMake helpers (also port/psvita/cmake/); no root
                MSVC build
build.bat       installs the two Windows devkits + dependency trees, then builds
build.sh        the same job natively on Linux: verifies the -dev packages,
                fetches the game data, builds and installs
res/icons/      the window/bubble icon as one .ico per size (see below)
res/configs/    the shipped configurations: mugen.cfg (the default, embedded and
                extracted as data/mugen.cfg) plus one overlay per target, with a
                comment on every key. See "The default configuration"
src/shaders/    every shader, embedded into the binary as C string literals for
                all targets: glTF model shaders at the root, and the sprite
                dialects gles/, vita/, desktop/ (see "Shaders" below)
tools/          extract_icon.py, iconpack.py, compare_logs.py,
                validate.c (asset-path checker, `make validate`),
                sffcli.c (standalone SFF inspector/exporter/optimizer, `make sffcli`),
                test_*.sh                     (make_win_sysroot.sh was removed
                                              with the MSYS2 entry points)
port/           android/, psvita/ and arm64/ — the platform ports, each with a
                cmd.exe build.bat as its only entry point (the MSYS2 build.sh
                scripts were removed; the plan documents below still name them
                as a record of what was done, not as instructions)
docs/           BUILDING.md, 3D_STAGES.md, ASSET_TOOLS.md, CNS_SCRIPTING.md,
                LUA_SCRIPTING.md, ROLLBACK.md, SFFv3.md, SHADERSET.md,
                ZSS_SCRIPTING.md
install/        a real M.U.G.E.N 1.1b1 installation (untracked, for testing;
                tools/fetch_game_data.sh fetches it when absent)
build/          all build output (git-ignored) — layout below
```

### What lives under `build/`

Each entry point owns its own subtree and never writes into another's.

| Path | Written by | Contents |
|---|---|---|
| `build/mingw-sdl2/` | root `Makefile` (Windows, default) | `obj/`, `lib/`, `mugen-win32.exe`, `-stripped.exe` (SDL2 backend) |
| `build/mingw64-sdl2/` | plain `make` with the 64-bit kit on `PATH`, or `make MUGEN_TARGET=win64` (Windows, experimental) | the same shape, `mugen-win64.exe` |
| `build/<linux-target>-sdl2/` | root `Makefile` (Linux) | same shape, `mugen-linux-<arch>` |
| `build/<linux-target>-<cross-prefix>-<sdl>/` | root `Makefile` with `CROSS_COMPILE=`/`XSYSROOT=` (via `port\arm64\build.bat`) | same shape, `mugen-linux-<arch>-<prefix>`; the dependency tree it links against is `build/sysroots/arm64-sysroot/` |
| `build/mingw-sdl2-debug/`, `build/mingw64-sdl2-debug/`, `build/<linux-target>-sdl2-debug/` | `make DEBUG=1` (no `BUILD=`) | the debug default, chosen by the Makefile itself |
| `build/mingw-debug/` | `make DEBUG=1 BUILD=build/mingw-debug` | an explicit `BUILD=` override |
| `build/linux-arm64-<prefix>-sdl2-debug/` | `port\arm64\build.bat --debug` | the same shape, built `-O0 -g3 -DMUGEN_DEBUG`. A separate tree is what keeps the two modes' objects apart; the config stamp also records `debug=`/`debug_raw=`, so even an explicit `BUILD=` shared by both modes recompiles instead of reusing release objects under the `-debug` name |
| `build/psvita*/` | `port\psvita\build.bat` (default `build/psvita/`) or `port/psvita/CMakeLists.txt` by hand (`BUILD=<dir>` picks another) | `mugen`, `mugen-psvita[-debug].self`, `mugen-psvita[-debug].vpk`, `vita-mugen.cfg` |
| `build/android/` | `port\android\build.bat` | `toolchains/` (JDK/SDK/NDK/CMake, `env.sh`/`env.bat`), `sdl2/<abi>/`, `android-deps/<abi>/`, `android-deps-src/`, `sources/`, `build-sdl2/`, `gradle-user-home/`, `asset-list.txt`, `mugen-android-<abi>[-debug].apk` |
| `build/baseline/` | hand-made, not tracked | an SDL1 reference binary and log for log comparison; recreate it from commit `6753f6b` when needed |

Three of those are not any single entry point's private output, so they are named
by *kind* rather than by owner and every script uses the same ones:

| Path | Written by | Contents |
|---|---|---|
| `build/downloads/` | `port\arm64\build.bat`, `port\psvita\build.bat`, `build.bat` | every file fetched from the network: the Arm toolchain archive, `arm64-sysroot.zip`, `vitasdk.zip` (196 MB), `mugen_elecbyte_assets.zip` (the default game tree), the two w64devkit self-extractors, `win32-sysroot.zip`, `win64-sysroot.zip`. Purely a cache — safe to delete, and re-verifying it costs a download |
| `build/sysroots/` | `port\arm64\build.bat`, `build.bat` | the installed dependency trees: `arm64-sysroot/`, `win32-sysroot/`, `win64-sysroot/`. Each holds `usr/{include,lib/lib/pkgconfig}` and is consumed through `XSYSROOT=` (Arm) or found automatically by the `Makefile` (Windows) |
| `build/tmp/` | anything | scratch: staging directories during an install, test output (`build/tmp/<test-name>/`), probe programs and logs. Nothing here is expected to survive; `make` never reads it, and deleting it must never break a build |

Two rules follow from the "keep temporary files inside the project" rule above:

- **Delete only what you created, or whose owner the table names.** The table
  maps the common cases; it is not a whitelist. `make` accepts any `BUILD=<dir>`,
  and a tree from an older entry point (such as `build/mingw64/`) is a
  legitimate output too, so a directory that is absent from the table may still
  be someone's build. "Not in the table" is not evidence of garbage.
- Fair game: scratch files from your own session — probe programs, stub headers,
  one-off scripts, the `.exe`/`.log` your runs produced. Remove those when you
  are done instead of letting them accumulate; several debugging scripts and
  stray binaries once piled up in `build/` itself. If you cannot tell whether a
  directory is yours, leave it.
- `port\android\build.bat` also writes `port/android/app/src/main/assets/`
  (staging) and `port/android/app/build/`, `port/android/app/.cxx/` (Gradle's
  own output). Those are Gradle-owned, are git-ignored, and are recreated from
  `src/main/assets` and the NDK on every build.

## Building

**32-bit x86 is the reference.** Every struct in `src/` has the original's field
offsets, checked at compile time with `MUGEN_ASSERT_SIZE` / `MUGEN_ASSERT_OFFSET`.
Those assertions describe the original binary, so `MUGEN_LAYOUT_32BIT`
(`src/mugen.h`) compiles them out when pointers are not 4 bytes.

**Disabling the assertions is not evidence that a 64-bit build is correct.**
They only stop *checking*; they do not make offset-dependent code safe. After the
last audit no source reads a struct of ours through a hardcoded byte offset, but
the pattern can reappear: before claiming a 64-bit target works, grep for
`(const char *)… + 0x` / `(char *)… + 0x` and confirm none does.

The five struct reads that used to be hardcoded offsets are member accesses now:
`camera.c` `Bg.legacy` (0x64, 0x7c on 64-bit) and `BgElem.y` (0x88),
`char.c` `Projectile.afterimage` (0x504, 0x548 on 64-bit), `ai.c`
`InputBuf.keys` (0x78) and `sprite.c` `GlTex.size` (0x18). Their comments keep
the original offset and say why it must not come back; `tools/test_abi_layout.sh`
prints both layouts.

The other 64-bit trap is a `memset`/`memcpy` with a byte count that spans
pointer-bearing fields. `char.c` clears the `states` block and the `nohit_time`
block with `offsetof(Player, <end>) - offsetof(Player, <start>)`, which is the
original's 0x420 / 0x158 on 32-bit and the grown span on 64-bit. `ai.c`
`Ai_ResetPlayer` and `PLAYER_AI_BLOCK_SIZE` (`player.h`) derive their two spans
the same way (0xDF8 / 0x64C on 32-bit, 0xF34 / 0x654 on LP64), and
`Player_Create` builds its target array with `sizeof(TargetEntry)` rather than
the original's 0x1C. `tools/test_abi_layout.c` prints both spans per ABI, so a
change to `Player` shows up there.

Layout assertions are not the only thing that hides on 64-bit: a size passed as
a literal to a container is just as wrong and never fails an assertion. When
adding a `KeyedArray_Create`, pass `sizeof`.

So the 64-bit targets are **portable in progress, not audited**: the layout
assertions are compiled out there and only the win32 build is log-diffed. Before
claiming a 64-bit target works, grep for `(const char *)… + 0x` /
`(char *)… + 0x` and confirm no struct of ours is read by absolute offset, then
run the same scenario under both builds and compare the logs with
`tools/compare_logs.py`.

The root MSVC/CMake build is retired. The SDL2-only Makefile
builds Linux x64/arm64 and an experimental `win64` target (a 64-bit static kit).
On Windows the target follows the compiler's own triple, so the kit on `PATH`
chooses it: `x86devkit`'s `i686-w64-mingw32` gcc builds win32, `w64devkit`'s
`x86_64-w64-mingw32` gcc builds win64 — no variable needed, and `MUGEN_TARGET=`
still overrides. Do not describe either as verified until the offsets above are
dealt with.

Output names: `mugen-win32.exe`, `mugen-win64.exe`, `mugen-linux-<arch>`;
a `DEBUG=1` build appends `-debug` (`mugen-win32-debug.exe`,
`mugen-linux-x64-debug`). The ports follow the same rule (`mugen-android-<abi>`
and `mugen-android-<abi>-debug`, `mugen-psvita.vpk` and
`mugen-psvita-debug.vpk`).
SDL2 is the only backend; root MSVC/CMake is removed. Android and Vita retain
platform CMake.

### Linux (same Makefile, auto-detected)

The `Makefile` also builds Linux targets, chosen from `uname` + the compiler's
triple. See `docs/BUILDING.md` for the dependency list.

```sh
./build.sh            # check, fetch game data if absent, build, install
make -j8              # build/linux-x64-sdl2/mugen-linux-x64
make install          # → install/mugen-linux-x64 (not a .exe)
```

`mugen.log` from the Linux build is identical to the Windows build's, so the
same validation method works. Windows stays the reference build; the Linux
target is additive and must not disturb it.

**`linux-arm64` defaults to `MUGEN_GLES=1`**, the GLES 3.0 backend, instead of
desktop OpenGL: the handhelds that target exists for expose OpenGL ES only, and
their `libGL.so.1` is the GLX stub, so `gladLoadGL()` resolves nothing against
the EGL context SDL2 creates. That build compiles `third_party/glad-es-3.0`,
excludes `src/glrender.c`/`src/gldetect.c` (they define the same `Gl_*` entry
points as `src/gles_render.c`), links no `-lGL -lGLU`, and embeds its GLSL ES
programs from `src/shaders/gles/` into the binary (no `data/gles/` files).
`linux-x64` and the Windows
targets keep desktop GL — they are the reference builds. `make MUGEN_GLES=0`
(or `=1`) overrides the default. See `docs/BUILDING.md`.

### Cross-compiling a Linux target

`CROSS_COMPILE=<prefix>` renames the toolchain and `XSYSROOT=<dir>` names the
dependency tree (SDL2, SDL2_mixer, SDL2_ttf, zlib, libpng, FreeType as shared
objects, plus headers and `.pc` files laid out as
`<dir>/usr/{include,lib,lib/pkgconfig}`). The output takes the prefix into its
name and directory, so a cross build never shares objects with a host build of
the same triple.

For arm64 the wiring lives in **`port/arm64/`** (like `port/android`), not in the
top-level `tools/`. The Makefile stays generic: it only knows `CROSS_COMPILE=` and
`XSYSROOT=`, so another target can reuse them.

```sh
port\arm64\build.bat --setup   # once: the toolchain, ~330 MB
port\arm64\build.bat           # dependency tree + build
DEVICE_PASS=ark port\arm64\build.bat --upload   # ... and copy to the device
```

**`port\arm64\build.bat` is the same build for cmd.exe**, and it is the one to
use on Windows if MSYS2/Git Bash is not wanted: it uses a devkit (`w64devkit`,
else `x86devkit`) for `make`, `sh`, `sed`, `grep`, `strings`, `md5sum` and
`tar`, and passes that BusyBox `sh` to make as `SHELL=` so the Makefile's POSIX
recipes run without any MSYS layer. Downloads go through `tools\download.ps1`
(BITS, then `curl.exe`, then `Invoke-WebRequest`), and PowerShell `Get-FileHash`
verifies checksums. The devkit's `tar` extracts the 9.2 `.tar.xz` when available;
System32's bsdtar extracts ZIPs and is the fallback for older kits. The script
takes the same flags; `--upload` needs `ssh` with a key or an
interactive password (Windows has no `sshpass`).

`--upload` sends the binary to `ark@192.168.7.2:~/mugen/mugen-linux-arm64`,
keeping the old one as `.prev`. It uses **tar over ssh, not scp/sftp**: that
device's sshd has a dangling `sftp` subsystem path
(`/usr/local/crosware/.../dropbear/.../sftp-server`), so scp and sftp both fail
there while plain ssh works. The upload is md5-verified and only then renamed
into place. See `port/arm64/README.md`.

**The toolchain is chosen by the device's glibc**, and this is the one thing
that silently produces a binary that will not start. `ARM64_TOOLCHAIN=9.2` is
the default because it targets glibc 2.30 (binary needs `GLIBC_2.29`), which is
what an ArkOS/RG351MP has — verified on hardware there, GLES renderer included.
`ARM64_TOOLCHAIN=15.3` targets glibc 2.42 and produces a binary wanting
`GLIBC_2.38`, which that device's loader rejects outright. Always ask the device
first: `ssh ark@<device> 'ldd --version | head -1'`.

`--setup` downloads Arm's Mingw-w64 toolchain into `TOOLCHAIN_DIR`
(`C:/arm-gnu-toolchain` by default) and verifies it against the checksum Arm
publishes. The 9.2 release is a `.tar.xz` from `developer.arm.com/-/media/Files/
downloads/gnu-a/9.2-2019.12/binrel/` with a top-level version directory and an
**MD5** (in a file named `.sha256asc`); 15.3 is a `.zip` from GitLab with
SHA-256 and no version directory. The GitLab URL needs `%2F` in the project
path — a literal `/` returns 404.

The dependency tree those libraries live in is a **release asset**, not something
this repository builds: `build.bat` downloads `arm64-sysroot.zip` from the
project's `toolchains-v1.0` release into `build/sysroots/arm64-sysroot/` (cache
in `build/downloads/`) and verifies it against a SHA-256 pinned in `build.bat`; `ARM64_SYSROOT_URL`/`ARM64_SYSROOT_SHA256` override both for a fork or
a republished asset. Assembling it needs an aarch64 Ubuntu root filesystem and
produces the same tree every time, so it is published once and consumed as data;
the generator that used to do it locally is no longer in the tree. The toolchain
directory is written to by `--setup` alone, and nowhere else — see
`docs/BUILDING.md` ("Linux ARM64 cross-build") for what it holds and why.

**Build switches on `port\arm64\build.bat`.** `--debug` builds `-O0 -g3` with the
diagnostics of "Testing" above into a *separate* tree (the config stamp does not
record `DEBUG=`, so a shared tree would leave both optimisation levels under one
stamp). Models are **on by default** here, unlike a bare `make`; `--no-model3d`
compiles them out.

A trap worth remembering, because it silently produced a wrong binary twice:
**environment variables do not reliably reach a native `make.exe` under MSYS2** —
only a whitelisted set (`PATH`, `HOME`, `SYSTEMROOT`, …) gets through. So
`MUGEN_MODEL3D=1 port\arm64\build.bat` built the Makefile's *default* instead, and
`MUGEN_MODEL3D` had to become a command-line variable and a `--model3d` flag. The
same reason is why `BUILD=` must be handed over repository-relative: gcc writes
`C:/…/x.o` in the generated `.d` files whatever form it is given, so an absolute
POSIX `BUILD=` made every header dependency name a target make never matched —
touching a header then rebuilt nothing. Prefer a flag or a make command-line
variable over an exported one.


**Pad binding.** Every SDL2 target binds controllers through SDL's
game-controller semantics, configured by `[P<n> Gamepad]` in `mugen.cfg`; a missing group falls back to the built-in
1..11 layout and is written into the file. The raw `[P<n> Joystick]` indices are
the original model and only line up with a pad whose axis/hat/button topology
matches the PC pad they were written for — on a handheld the d-pad arrives as
buttons, so those indices land on the wrong controls. The original numeric binding IDs remain an engine configuration contract.

SDL's game-controller API reports only the controls its *mapping* names, and
some handheld entries in its database stop at the face buttons: the GO-Super
Gamepad (RG351MP/ArkOS) names `b0..b11` and nothing else, so SELECT, START and
the stick clicks never arrived as controller buttons at all — the raw joystick
saw them, but a controller-driven slot ignores raw codes. `pad_mapping_fixups[]`
in `src/pads.c` completes such a mapping before the controller is opened
(query the mapping SDL uses, append the missing `back:`/`start:`/stick-click
bindings, register it again), keyed by GUID so no other pad is affected and
skipped when the mapping is already complete. Its indices are raw joystick
button numbers — the same numbering the kernel reports through the `BTN_*` order
and that ArkOS's own `~/.config/retroarch/autoconfig/udev/GO-Super Gamepad.cfg`
uses (`select=12, start=13`). Read a pad's numbering with `EVIOCGBIT(EV_KEY)`
on its `/dev/input/eventN`, not from the `BTN_*` names: the vendor driver
reports SELECT/START on the codes the kernel calls `THUMBL`/`THUMBR`.

Three things neither script can fix, all in `docs/BUILDING.md` ("Linux ARM64 cross-build"):

- the toolchain's glibc must be no newer than the device's (see above);
- a `--sysroot` merge into the toolchain does not link against a distribution
  SDL2, because its X11/ALSA/Pulse/Wayland closure is not reachable there;
- the libraries are **shared**, so the target needs its distro's SDL2 packages.

### GNU Make + MinGW (Windows, fully static)

`build.ps1` is the Windows PowerShell entry point. WebM is enabled by
default: it reuses static FFmpeg archives or fetches the pinned source in
PowerShell and builds it with the shared POSIX configure pipeline. See
`docs/BUILDING.md` ("PowerShell"). New kits stay under `build/toolchains/`.

`build.bat` is the legacy Windows entry point and needs no MSYS2: it uses a devkit's `make`/`sh`/`sed` plus PowerShell and Windows'
own tar/bsdtar, and hands make the kit's busybox `sh` as `SHELL=`. Downloads go
through `tools\download.ps1` (BITS, then `curl.exe`, then `Invoke-WebRequest`),
so no `curl` or `wget` has to be installed.

```bat
build.bat /build32                      :: win32 reference build, cmd.exe
```

Driving `make` by hand still works, from a shell that has the kit first:

```sh
export PATH=/c/x86devkit/bin:$PATH      # MSYS2/Git Bash: the 32-bit kit, not w64devkit
make check-toolchain
make -j8
make install                            # strips and copies into install/; the
                                        # engine extracts its embedded configs
                                        # on first run
```

```bat
set "PATH=C:\x86devkit\bin;%PATH%"      :: or cmd.exe, with the same effect
make check-toolchain
```

→ `build/mingw-sdl2/mugen-win32.exe`, and `install/mugen-win32.exe` after
`make install`.

This build links **everything statically** (SDL2, SDL2_mixer, SDL2_ttf, zlib,
pthread from the kit; Lua, libpng, glad, minizip, libresample from source). The
result needs no `Elecbyte.MUGEN.libs` — only Windows system DLLs and
`msvcrt.dll`. There is no game-DLL or MSVC build path.

SDL2 is mandatory. `SDL_BACKEND=1` fails explicitly. The configuration stamp
tracks target, GLES/model options and include roots, so changing configuration
rebuilds objects and a stable configuration recompiles nothing.

SDL2_mixer is the only BGM decoder. WAV, MP3 and Ogg Vorbis need no external
engine plugin DLL. Old `[Music]` blocks such as `mpg123` or `vorbisplug` are
ignored; builds other than Android still read settings from the first `sdlmix`
block. Android advertises only the formats its SDL2_mixer build enables.

`make check-toolchain` (Windows) refuses a compiler whose triple does not match
the target (unless `MUGEN_TARGET` is given explicitly),
verifies `pkg-config` resolves every package in `STATIC_PKGS`, and checks the
static archives exist (not just `.pc` files). Under a Linux target it checks
that triple instead and skips the archive/`windres` checks. `make DEBUG=1
BUILD=build/mingw-debug` for an unoptimised build. `DEBUG` is read one way
everywhere: `1` is a debug build, `0` and an empty value are not, and any other
spelling (`yes`, `true`, `2`) is treated as `0` while still being recorded in the
stamp, so changing it recompiles rather than silently reusing objects. Details:
`docs/BUILDING.md`.

Do not assume the shell's default `gcc` is the 32-bit one: this environment has
both `w64devkit` (x86_64) and `x86devkit` (i686) on `PATH`, and the x64 kit
compiles `-m32` but cannot link. The Makefile therefore asks the compiler for
its own triple (`gcc -dumpmachine`, falling back to the `Target:` line of
`gcc -v`) and builds the target that triple belongs to: with `w64devkit` first
on `PATH` a plain `make` produces the experimental win64 build, not win32. For
the 32-bit reference build, put `x86devkit` first or pass the compiler
(`CC=/c/x86devkit/bin/gcc make`).

`build.bat` (repository root) installs both devkits and both dependency trees
from nothing, verifies them and builds: with no arguments it does the whole
job (install what is missing, then build win32 and win64); `/build`,
`/build32`, `/build64`, `/setup`, `/check`, `/force`, `/jobs N` and `/clean`
narrow it (`/setup` installs the kits and trees and builds nothing, which is
what the CI port jobs need before they run a port's own `build.bat`; `/clean`
removes the build trees and never touches `install/`, `build/downloads` or
`build/sysroots`). Every flag takes `/flag` or `--flag` interchangeably, so the
ports' and `build.sh`'s `--flag` spelling works here too. The kits go to
`C:\w64devkit` and `C:\x86devkit`; the trees go to `build/sysroots/win64-sysroot`
and `build/sysroots/win32-sysroot`.

A kit from skeeto's w64devkit ships **no SDL, no libpng and no `.pc` files**, so
the tree is what supplies the libraries — and because it sits at a fixed path
inside the repository, the `Makefile` finds it by itself and points pkg-config
at it (in Windows `C:/...` spelling, since `sh` does not convert POSIX paths for
a native `pkg-config.exe`). So the whole Windows build is `PATH=/c/w64devkit/bin:$PATH
make`; `WINSYSROOT=<dir>` picks another tree and `WINSYSROOT=` disables the
automatic one. `make check-toolchain` prints which tree it resolved. See
`docs/BUILDING.md`.

Both kits ship their own `pkg-config`, and MSYS `sh` does not convert POSIX
paths for a native executable, so `PKG_CONFIG_PATH=/c/...` in a make variable
silently resolves nothing while the same value typed into bash works — use
`C:/...` spellings. A kit without the SDL add-ons fails `check-pkgconfig`;
the dependency tree is what supplies them, published as
`win32-sysroot.zip`/`win64-sysroot.zip` (same shape as `arm64-sysroot.zip`)
and unpacked by `build.bat`. The packer that produced those assets,
`tools/make_win_sysroot.sh`, went with the MSYS2 entry points. Both traps:
`docs/BUILDING.md`.

### PS Vita (VitaSDK)

```sh
port\psvita\build.bat              # installs VitaSDK if absent, then builds
port\psvita\build.bat --check-tools
```

```bat
port\psvita\build.bat            :: the same, from cmd.exe, with no POSIX shell
```

`port\psvita\build.bat` is the cmd.exe entry point and takes the same flags: it
uses VitaSDK's own `cmake`, `ninja` and `vita-pack-vpk`, Windows' `curl`,
PowerShell `Get-FileHash` and System32's bsdtar (no `unzip`, no `cygpath`, no
`uname`), and it exports `VITASDK` with forward slashes because CMake's
`FindPkgConfig` dies on the `\v` in `C:\vitasdk`. Like the other ports, one
`build.bat` exists per port: `port\arm64\build.bat`, `port\android\build.bat`,
`port\psvita\build.bat`, plus the repository root's `build.bat` for the
Windows/MinGW targets. The root Windows build also has the independent
`build.ps1` entry point; the port scripts are unchanged.

VitaSDK is a release asset (`vitasdk.zip`, SHA-256 pinned in the script) and is
unpacked to `C:/vitasdk` — one of the two sanctioned exceptions to the
temp-file rule above. It is a complete SDK: `sdl2`, `sdl2_mixer`,
`sdl2_ttf`, `zlib`, `libpng`, `vitaGL` and vitaGL's helpers are already in it, so
a clean machine needs no `vdpm` run; the script checks the artefacts and only
calls `vdpm` for something genuinely missing. Output is
`build/psvita/mugen-psvita[-debug].{self,vpk}`, and the VPK packs `install/` as `/data`
unless `--no-data` is given. The build needs Windows (the SDK's compiler is
`arm-vita-eabi-gcc.exe`). Every build entry point is online: an archive already
in `build/downloads/` is reused after its checksum is verified, and only a miss
downloads. Details:
`port/psvita/README.md`.

The VPK carries two configs: the game tree's `data/mugen.cfg` unchanged, and
`data/mugen.psvita.cfg` packed verbatim from `res/configs/mugen.psvita.cfg` (no
build step and no flag rewrites a value in it; edit the file and rebuild). The
overlay is packed whether or not a game tree is — `--no-data` installs onto a
memory card that already holds the game, so a VPK without it would leave the
console merging nothing and falling back to defaults for exactly the settings
the port has an opinion about (`RenderMode`, the panel size). At
start-up `src/configmerge.c` layers the platform file over the game's **per key**
— a key the platform file names wins, everything else comes from the game's
file — and never writes the result anywhere. It also refuses to force the groups
the engine writes back at runtime (`[Options]`, `[P<n> Keys]`, `[P<n> Joystick]`,
`[P<n> Gamepad]`, the volume keys, `p1/p2.joystick.type`), because a forced
value there would be reverted by the next `Options_Save`. Every target has such
an overlay in `res/configs/` (`mugen.android.cfg`, `mugen.linux_arm64.cfg`,
`mugen.linux_x64.cfg`, `mugen.win32.cfg`, `mugen.win64.cfg`), and all of them
are embedded in the executable: the engine writes whichever config file a tree
lacks on start-up (`src/configembed.c`), so no build step copies one in. An
arm64 tree upgraded from before the `linux_`/`win` naming unification keeps its
settings: the old `data/mugen.arm64.cfg` is read when the new name is absent
(`CONFIG_PORT_LEGACY`, in both `src/configembed.c` and the `config.c` merge), and
the new default is not extracted beside it. Do not
reintroduce a wholesale `data/mugen.cfg` replacement in a port: it discards
whatever the user set.

The vitaGL shader compiler is a decrypted Sony module, so it is **not tracked**
in this repository. It is the `lib-for-vita.zip` release asset: `build.bat`
fetches it into `build/downloads/`, verifies it against a SHA-256 pinned in the
script and unpacks `build/downloads/libshacccg.suprx`, which is then bundled as
`module/libshacccg.suprx` by default (no flag needed); `--shader-compiler FILE`
bundles another file, `--no-shader-compiler` none. `VITA_LIBS_URL` /
`VITA_LIBS_SHA256` override the asset, like `VITASDK_URL` / `VITASDK_SHA256`.

## Exploring the code with CBM

This repository is indexed in **codebase-memory-mcp** (CBM), a code knowledge
graph. Prefer it over `grep`/`find` for structural questions — where something is
defined, who calls it, what a file contains. It returns precise results in a
fraction of the tokens that grepping the 123-module `src/` tree costs.

Project name: **`C-Projects-mugen-unleashed`**. Always pass it as `--project`.

### Invoking it

When the MCP tools are available in your session, call them directly
(`search_graph`, `trace_path`, `get_code_snippet`, …). Otherwise drive the CLI:

```sh
CBM="C:/Users/dhani/AppData/Local/Programs/codebase-memory-mcp/codebase-memory-mcp.exe"
"$CBM" cli <tool> --project C-Projects-mugen-unleashed [flags]
```

Add `--json` for the raw envelope, omit it for the human summary. The server
resolves its config and index databases through `HOME`; **if `HOME` is not your
user profile (this environment has exported it as a project directory before),
every call fails with `could not load saved runtime settings`** — the server
exits while loading settings, before it even parses the tool name. Fix with
`export HOME="$USERPROFILE"`, or per call: `env -u HOME "$CBM" cli …`.

### The queries worth knowing

| Question | Command |
|---|---|
| Where is a symbol defined? | `search_graph --name-pattern '^Pal_Convert$'` |
| What is in this file? | `get_file_outline --file-path src/luautil.c` |
| Who calls this? | `trace_path --function-name Pal_Convert --direction inbound` |
| What does this call? | `trace_path --function-name Lua_Init --direction outbound` |
| Read one function | `get_code_snippet --qualified-name C-Projects-mugen-unleashed.src.palette.Pal_Convert` |
| Text search | `search_graph --query "palette conversion rgb565"` |
| Is the index stale/partial? | `index_status` / `check_index_coverage` |

`--name-pattern` takes a regex anchored how you write it; `^Name$` finds an exact
symbol. `get_code_snippet` needs the **fully qualified** name
(`C-Projects-mugen-unleashed.src.<file>.<Function>`); get it from
`search_graph`/`get_file_outline` first.

### Traps, all of them observed here

- **`--file-pattern` does not filter `search_graph`.** Passed `src/` and still got
  `third_party/` results. Use `--name-pattern`/`--qn-pattern` for narrowing, or
  `get_file_outline` when you know the file.
- **`full` mode indexes all of `third_party/`** (Lua, libpng, glad, minizip),
  which outweighs `src/` in the 21k nodes. Unfiltered searches get buried in
  vendored code — a search for "lua state" returned only `third_party/lua-5.1.4`
  hits. Qualify symbols, or filter after the fact.
- **Vector/semantic search is broken in this build.** `--semantic-query` returns
  nonsense (`Makefile.clean` for "sprite blend render target") and
  `CBM_SEMANTIC_ENABLED=1` changes nothing. Use `--query` (BM25), which is
  precise. The *stored* `SEMANTICALLY_RELATED` / `SIMILAR_TO` edges are good and
  can be walked with `query_graph`.
- **The graph is not a source of truth.** Some files are `parse_partial`; check
  `check_index_coverage` for the paths you relied on and read any flagged ranges.
  As of the last index, `src/symbols.h` parses, `src/luautil.c` is partial
  (lines 83, 91). Arguments for array-valued flags such as `--paths` must be
  JSON via `--args-file` or stdin, not repeated flags.
- **The index does not auto-update.** CLI sessions do not watch the tree. After
  editing sources, re-run `index_repository --repo-path <project> --mode full`
  or your queries describe the old code. That is the worst failure mode here:
  stale results that look authoritative.

Config and index live outside this repository, in the CBM cache under the user
profile — that is the one sanctioned exception to the temp-file rule, because it
is the tool's own state, not ours.

## The icon

`res/icons/` holds the project's own artwork as one single-size `.ico` per size:
`1.ico` 64x64, `2.ico` 48, `8.ico` 32, `3.ico` 24, `4.ico` 16 (all 32-bit with
alpha); `5`, `6`, `7` and `9` are the same drawing as 8-bit palette images.
All three platforms use it, and nothing else: the artwork is edited in one place.

- The Windows Makefile merges the 32-bit set into `build/mingw-sdl2/icon/mugen.ico`
  with `tools/iconpack.py` and `windres` embeds it as icon group 101. Windows
  picks the size it needs per context, so the file must carry all of them; a
  single-size icon is scaled and looks soft. Without `python3` the first icon is
  copied as-is and the build still works. `MUGEN_ICONS=` picks other files,
  `MUGEN_GAME_DIR=` reverts to the original `mugen.exe`'s icon.
- The PS Vita build derives all of `sce_sys/` from `res/icons/1.ico` at
  configure time (`port/psvita/cmake/Icon.cmake`, run through
  `cmake -P` by `tools/test_vita_icon.sh`): the 128x128 bubble icon, the 840x500
  LiveArea background and the 280x158 start-up image. They are written into the
  build tree; the committed copies under `port/psvita/sce_sys/` are the same
  derivation and are packed only when the conversion cannot run.

  **These three PNGs must be 8-bit indexed (colour type 3), not RGBA.** The Vita's
  package validation refuses RGBA artwork at install time with `0x8010113D` — the
  file packs and copies fine, only the console says no, with a code that names
  neither the file nor the reason. `tools/iconpack.py --indexed` writes the
  palette PNG (`--flatten` drops the alpha, which `icon0`/`bg` require; the
  start-up image keeps transparency as a `tRNS` chunk) and `Icon.cmake` reads
  each packed asset's IHDR afterwards, failing the configure unless it is type 3,
  bit depth 8 (or 1, as the VitaSDK sample backgrounds are) and non-interlaced.
  Every VitaSDK sample ships that format under
  `$VITASDK/share/gcc-arm-vita-eabi/samples/*/sce_sys`; treat it as the
  reference. The committed fallbacks are regenerated with the same commands, so
  a machine without Python still packs a VPK the console accepts.
- The Android build used to run `tools/make_android_icons.sh` from `port\android\build.bat`
  before Gradle, deriving the five density buckets (`ic_launcher.png`,
  48/72/96/144/192) and the adaptive icon's foreground (108dp canvas,
  108/162/216/324/432, artwork confined to the 66% safe zone). It writes into
  `app/build/generated/res/mugen-icons`, which `build.gradle` adds to the debug
  and release source sets so it overrides — rather than collides with — the
  committed copies in `app/src/main/res/mipmap-*`, which are that same
  generation and serve a build without Python. That generator and the Python
  checker that watched it went with the MSYS2 entry points, so **nothing now
  regenerates or verifies the committed set**: after editing `res/icons/`,
  re-derive the five density buckets and the adaptive foreground with
  `tools/iconpack.py` and commit the result.

`tools/iconpack.py` is standard-library only, so no build needs an imaging
package. It is the only place that decodes `.ico` (BMP/DIB entries with an AND
mask) and writes PNG; keep it that way rather than duplicating the decoder. Its
`png` subcommand makes a square icon, `canvas` composes the artwork onto a
larger frame (Vita LiveArea, Android adaptive foreground).

## Shaders

Every shader lives in `src/shaders/` and is **embedded into the binary as a C
string literal for every target** — desktop GL, GLES 3.0 and PS Vita. Nothing is
read from disk at run time and no port stages shader files any more.

```
src/shaders/
  model.vert model.frag model_basic.vert model_basic.frag            glTF models
  shadow.vert shadow.frag env.vert env_panorama.frag env_filter.frag
  gles/indexed.vert gles/indexed.frag gles/rgba.vert gles/rgba.frag
  vita/indexed.vert vita/indexed.frag vita/rgba.vert vita/rgba.frag
  desktop/indexed.vert desktop/indexed.frag desktop/rgba.vert desktop/rgba.frag
  README.md     the dialect and EB_DEFINES contract
```

`tools/embed_shader.sh` (GNU Make) and `port/cmake/Model3D.cmake` +
`port/cmake/EmbedModelShader.cmake` (CMake ports) turn each file into a
`g_shader_<flattened-name>` literal; `/` and `.` become `_`, so
`gles/indexed.vert` is `g_shader_gles_indexed_vert` and cannot collide with the
model shaders or another dialect. CMake entry points are `mugen_embed_shaders`,
`mugen_enable_model3d` and `mugen_enable_sprite_shaders(<target> <root>
[gles|vita|desktop]...)`.

- **Model shaders** are shared by every renderer and read by `src/model.c`.
- **GLES** (`src/gles_render.c`) and **Vita** (`src/glrender.c` under
  `MUGEN_VITA_GL`) read their embedded dialect directly. The Vita VPK no longer
  substitutes `data/*.{vert,frag}`, and there is no `data/gles/` directory.
- **Desktop** keeps the game's own `data/{indexed,rgba}.{vert,frag}` as primary —
  they are Elecbyte content and stay untracked in `install/`, so log-based
  fidelity validation still compares against them. `desktop/` is a
  reproduction of the same four shaders, used only when the file is absent;
  `Glr_LoadShader` logs one line and skips the stock-file fingerprint/atlas
  rewrite for that case (the atlas path has no embedded equivalent).

The marker `////*EB_DEFINES*////` must stay verbatim and appear exactly once in
each sprite shader: both loaders replace the first occurrence with the variant
`#define` block. `src/shader_src.h` owns the marker.

## The default configuration

`res/configs/mugen.cfg` is the one default configuration, and every target ships
it as `data/mugen.cfg`:

| Target | How |
|---|---|
| All | Embedded in the executable; written as `data/mugen.cfg` when the tree has none (`src/configembed.c`) |
| `make install` | Copies no config at all; the installed binary extracts it on first run |
| Android | Embedded in `libmain.so`; the APK stages no `data/mugen.cfg` |
| PS Vita | `MUGEN_VITA_GAME_CFG` (default `res/configs/mugen.cfg`) is packed as `data/mugen.cfg`, and also embedded; `--data DIR` packs that tree's own instead |

It is the same file everywhere so the values and the comments cannot drift,
and it carries a comment on every key saying what it accepts, its range and its
clamp, and what happens when it is absent — including the keys that are parsed
but have no effect in this build (`[Video] Depth`, `[Input] ForceFeedback`,
`[Input] PSXDelay`, `[Debug] HideDevelopmentBuildBanner`). **Update it when a
config key is added, removed or its handling changes**, and keep those
"no effect" notes honest rather than dropping them.

What is *not* in it is anything device-specific: `res/configs/` holds one
overlay per target (`mugen.psvita.cfg`, `mugen.android.cfg`,
`mugen.linux_arm64.cfg`, `mugen.linux_x64.cfg`, `mugen.win32.cfg`,
`mugen.win64.cfg`), and the engine writes the missing ones as
`data/mugen.<platform>.cfg` and layers them over the base per key at start-up
(`src/configmerge.c`). Those files may not force the groups the engine writes
back. The engine rewrites `[Options]`, the three `[Sound]` volumes,
`[Input] p<n>.joystick.type` and the four `[P<n> Keys]` / `[P<n> Joystick]`
groups in place, which is why extraction never overwrites an existing
`data/mugen.cfg`: that file is the player's.

## Asset packs (optional)

`MUGEN_PHYSFS=1` adds `src/assetio.c`, one read-only view over the game tree and
a ZIP named with `-pack <zipfile>`. The rules it must keep are in
`docs/FILE_IO_PLAN.md`; the short version:

- A loose file always wins, per candidate, and the pack is consulted only when
  that open failed. `File_Find`'s base → motif → `./` → `data/` order and the
  atlas-sibling rule are the original's and must not be reordered.
- Only assets go through it. `data/mugen.cfg`, the platform overlay, `cmdline`,
  saves, learned AI, logs and screenshots are native files, and a pack's copy of
  a config is never read. `Stream_OpenFile` and `Ini_Open`/`Ini_OpenEditable`
  stay native for that reason; asset callers use `Stream_OpenAssetFile` and
  `Ini_OpenAsset(Mode)`.
- A packed stream is `STREAM_PACKED`, which reuses `Stream.zip` for its handle
  (the struct's layout is asserted) and applies the platform's text-mode rules
  in `Stream_Gets`, because the backend is binary.
- A path that names an OS location or climbs out of the pack is refused, not
  reinterpreted: rooted paths, drive letters, `:`, and `.`/`..` components.

`make check-assetio` runs the fixture (loose tree plus a ZIP with the same
paths); it skips the packed half and checks the refusal when the switch is off.
Still unsupported from a pack: TrueType fonts, WebM, glTF, Lua sources, and a
legacy character ZIP stored inside a pack. `docs/BUILDING.md` ("Asset packs")
lists what has actually been verified, and the Linux/Android/Vita backends are
not among it.

## Testing

There are two kinds of check, and they answer different questions.

**0. Check game data with the standalone asset tools**

Use `make validate-run VALIDATE_DIR=install` to report asset-path problems.
Run on the target's filesystem to catch case mismatches that a case-insensitive
Windows volume accepts. Use the engine's `CROSS_COMPILE` to build `validate`
for the device and run it there. Use `make sffcli` to build the SFF inspector,
exporter and repacker. See [docs/ASSET_TOOLS.md](docs/ASSET_TOOLS.md) for usage
and [docs/SFFv3.md](docs/SFFv3.md) for atlas conversion and the wire format.

**1. Differential tests — does the port match the original?**

`tools/test_zoomdiff.sh` checks 21 SDL2 scaling cases against committed
synthetic outputs recorded at `6753f6b`. `test_render_baseline.sh` checks three
render fixtures. No SDL1 development headers/libraries are needed. Keep the
fixture hashes fixed; never regenerate expected values from a failing candidate.
Historical SDL1 differential evidence remains in Git.

The Android port has a host suite under `port/android/tests/`: its own
CMakeLists compiles `src/` except the Windows entry point, the desktop GL
renderer and the desktop SDL2 video backend, plus Lua/libpng/libresample/
minizip and the Android platform files other than `android_main.c`, and runs
`test_native_sdl2` under ctest. It uses Linux with native
SDL2/SDL2_mixer/SDL2_ttf (commands in `docs/BUILDING.md`). The Vita port
has `port/psvita/validation/`.
Those cover pieces the desktop build cannot reach.

**2. Log comparison — does it behave like the original?**

Behaviour is validated by **running both binaries on the same scenario and
diffing `mugen.log`** (see the commands below).

`install/` holds a real M.U.G.E.N 1.1b1 tree, so tests can be run end to end.
`make install` puts the static executable there for you; on first run it writes
the embedded `data/mugen.cfg` and platform overlay into a tree that lacks them
without replacing existing files. Windows and Linux/Android normally publish
a completed temporary file without replacement. Vita and filesystems without an
atomic no-replace operation use exclusive creation instead, which reports a
failed write rather than deleting what is at the destination; a process killed
mid-write can leave a partial config there:

```sh
make install
cd install
./mugen-win32.exe                     # startup/mode select
```

Copy the original `mugen.exe` log out of the way first, then compare:

```sh
python ../tools/compare_logs.py <original.log> <rebuilt.log>
```

Exit 0 means the logs match after numeric normalisation (timings, RNG seed,
palette ids); exit 1 lists the differing fragments. A difference is either a
regression or a deliberate change — decide which and say so.

| Scenario | Command |
|---|---|
| startup → mode select | `./mugen-win32.exe -nosound` (or `mugen-linux-x64` under Linux) |
| quick VS, one character per side | `-nosound -p1 kfm -p2 kfm` |
| AI vs AI, two rounds | `-nosound -rounds 2 -p1.ai 1 -p2.ai 1` |

Known test-environment quirks:

- Both binaries run until closed; use a timeout or the `-rounds` flag, otherwise
  the run has to be killed (exit 124).
- `-log <file>` produces no file in either binary — a faithful quirk, not a bug.
  The OpenGL draw statistics from `Gl_Deinit` therefore never print.
- The console (`stats`, `lexec`, `lmode`, and the rest) is key-binding driven and
  cannot be exercised headlessly.
- `mugen.log` is written to the working directory. Delete it between runs or you
  will compare stale logs.
- **Give both binaries the same timeout.** The original runs until closed; if
  one side is killed earlier its log is simply shorter, and
  `compare_logs.py` reports that as hundreds of differences. Every "mismatch"
  chased during this project that came from a short timeout looked exactly like
  a regression. Use a self-terminating scenario (`-p1 kfm -p2 kfm`) where you
  can.

Clean up afterwards: remove the copied executable and any logs from `install/`.

**3. Pixel identity and performance — did the renderer change what it draws, and
is the change worth anything?**

Renderer changes are checked against a **previous build**, with a fixed RNG seed
so the same scenario produces the same frame:

```sh
# the screenshot hook is temporary (see below); then, per build:
MUGEN_AUTOSHOT_TICK=180 ./mugen-linux-arm64 -nosound -sessionseed 424242 \
    -p1 kfm -p2 kfm -s kfm.def      # -> mugen000.png
md5sum mugen000.png                 # or tools/prof_symbolize.py for CPU time
```

Two rules, both learned by getting them wrong:

- **Sample a steady-state moment, not a draw frame.** Frame indices drift with
  frame rate, so a transition (a fade, a round start) lands at a different point
  in each build: `MUGEN_AUTOSHOT=300` and `round_ticks 400` both produced
  different images from the *same* binary run twice. `round_ticks 180` and title
  frames 40/120 were stable across repeats and are what the renderer work was
  validated against.
- **Never conclude from one run per side.** The handheld scatters ±4 fps; the
  first single-run pairs suggested batching was both faster and slower than it
  is. Alternate the two builds five times and compare means (batching measured
  52.7 vs 51.9 fps over five pairs — noise).

The screenshot hook (`MUGEN_AUTOSHOT` / `MUGEN_AUTOSHOT_TICK` in
`src/frame.c`) is **added for a measurement and removed before committing**; it
was accidentally committed once already.

Performance instrumentation, all off by default:

| switch | what it does |
|---|---|
| `--debug` (`port\arm64\build.bat`) | `-O0 -g3 -DMUGEN_DEBUG`: the `perf:` and `batch:` lines, driver capability dump |
| `BUILD_DEFS=-DMUGEN_DEBUG` on the make line | the same diagnostics in an `-O2` build — batchprof is otherwise tied to `DEBUG=1`'s `-O0`, which exaggerates engine cost |
| `MUGEN_SPRITEBATCH=0` | disable the current GLES sprite queue for a one-draw-per-sprite comparison; see `port/arm64/OPTIMIZING_ARM64_PLAN.md` |
| `MUGEN_GPUTIME=1` | `EXT_disjoint_timer_query` probe; returns sentinels on the reference device |
| `MUGEN_PROF=1`, `MUGEN_PROF_OUT=<file>` | 100 Hz sampling profiler; symbolize with `tools/prof_symbolize.py` |

Host gates added alongside those (all in CI): `tools/test_batchplan.sh` (draw-call
boundaries and texture slots — silent when wrong), `test_batchprof.sh` (the
profiler's own arithmetic), `test_textwrap.sh` (the TrueType line-break search),
`test_ttfcache.sh` (the rasterized-line cache), `test_ini_groups.sh` (a group
count must leave the selected group and its cursor where they were — the
`[StageInfo]` `autoturn` read depended on it and failed silently).

**Measure before optimising, and check the driver's own numbers.** The renderer
work in the historical Linux guide (`git show d11d12f:docs/BUILD-LINUX.md`, "Where the 2D frame goes now") is the record: three
plausible optimisations (buffer orphaning, blend/texture state caching, a
dedicated VAO) changed nothing measurable, one real cost (a sprite re-uploaded
per draw) was worth 3.5 -> 58 fps on one screen, and two larger ones (a sprite
atlas, instanced batching) were measured, implemented, and rejected on evidence.
The current SFF v3 and seven-slot GLES queue are a later implementation; see
`port/arm64/OPTIMIZING_ARM64_PLAN.md` for its device measurements and open checks.
That directory is the pristine game tree; leave it as you found it.

**A mean over loop frames hides what a drawn frame costs.** `perf:` divides by
*all* loop frames, and the engine skips most of them when it falls behind
(`Frame_UpdateSkip`). On the HyperDBZ pack 79 % of frames are skipped and do no
draw work, so the mean reported `draw=4.6 ms` while an actually-drawn frame costs
**20.6 ms** -- with present 12.9 ms and logic 9.0 ms against a 42.6 ms period.
`MUGEN_FRAME_TRACE=<csv>` (src/perf.c) records the per-frame split and is the
right instrument; read `drawn` and split the distribution before drawing
conclusions from `perf:`. The trap caught this project once already: "logic
dominates, so optimise the trigger VM" was wrong, logic is 21 % of a drawn frame.

**A profiler line does not say *when* it ran.** `tools/test_memprof_buckets.sh`
(`make check-memprof-buckets`) is the cautionary case, kept because the lesson
cost real time to learn twice. A cross-pack profile put
`Memprof_FindEntryLocked` at 12.2 % of all samples, and the table is provably
costly: `MEMPROF_BUCKETS` is 1024, an explod-heavy pack holds ~99k live
allocations, and the benchmark shows teardown-time frees going from 2263 ms to
105 ms on the device as buckets rise (21x; `drain` is the metric, not `churn`,
because an alloc+free pair lands on the chain head and is O(1) either way).

But 7 paired frame-rate runs could not resolve the change at all (t=1.85, well
under the 2.45 needed at p<0.05), and the reason is in the stacks: **100 % of
those samples are during teardown** (`Expr_Free`, `StateCtrl_Free` at match
unload) and none during gameplay. The same pack allocates ~38 objects and frees
~42 in 15 s of steady state. So the bucket count is an exit-time knob, never a
frame-rate one, and no amount of paired fps runs was going to show it. Attribute
samples to a phase (teardown / load / in-match) before choosing a metric.

The in-match profile of that pack, which is the answer the fps runs could not
give:

| share of in-match CPU | function | note |
|---|---|---|
| 33.7 % | `Explods_Count` | O(`ExplodMax`=500) scan per `numexplod`; faithful to 0x00411790 |
| 24.4 % | `Expr_EvalCtx` | expression evaluation |
| 14.0 % | `Trigger_EvalCtx` | trigger dispatch |
| 6.6 % | `KeyedArray_Find` | |

No Lua appears in the top entries: this is the engine's own cost model, not a
pack's scripts. Optimising any of it is a fidelity decision, not a free win.

The table is therefore **suspended while a match runs** (`Memprof_Suspend` in
`src/gameflow.c` `Match_Run`, resumed when `Screen_Run` returns). Its only
consumers — the once-a-second `mem:` line and `Memprof_Tick`/`Dump`, the latter
already gated on `MUGEN_MEMPROF=1` — run at a match boundary, so load, between-
match and teardown accounting is unchanged while gameplay stops taking a spin
lock and a chain walk per allocation. Because blocks allocated meanwhile are not
in the table, `heap_live`/`lua_live` are not a live total then: `Memprof_Stats`
zeroes them and the `mem:` line ends in `tracking=suspended` rather than print a
number that is quietly wrong. `tools/compare_logs.py` ignores `mem:` lines for
the same reason it ignores seeds — they are instrumentation, not behaviour.

**`Explods_Count` (0x00411790) was the one case where a change costs nothing in
behaviour.** It scanned all `ExplodMax` slots per `numexplod` poll; it now stops
once it has seen `list->count` live items, but only when `count * 2 <=
capacity` — the bookkeeping is not free, and on a nearly full list the early exit
measured 0.6x (a regression). Gated, the worst case is 1.04x and the normal case
is 10-745x. `make check-explods-count` pins it: exhaustive, randomised and
boundary layouts must match the original scan exactly, and a deliberately
inconsistent `count` must make them diverge (otherwise the test proves nothing).

The same treatment applies to `Explods_RemoveOwner` (7.9 % under OpenGL), with
one extra rule: it **mutates** the list, so `list->count` must be snapshotted
before the scan. Reading the live field lowers the stopping point with every
removal and leaves matching explods alive -- `make check-explods-count` shows
that concretely (9 entries left behind in its fixture). `seen` must count every
used slot, including other players' entries, or later matches are missed.

Validated on the RG351MP: five scenarios with `-sessionseed 424242` produce
byte-identical logs before/after (excluding timing lines), and over 8 alternating
15 s pairs logic fell 14.92 -> 10.38 ms (t=12.41) with drawn fps 5.35 -> 8.82
(t=8.72). With the RG351MP overlay on `RenderMode = OpenGL` (the pack's own
`OpenGLScreen` cannot be presented by this build and silently falls back to
System), `Explods_RemoveOwner` then took logic 10.80 -> 9.47 ms (t=6.35) and
drawn fps 10.06 -> 12.26 (t=6.02) over 5 interleaved pairs. It does not reach 60, and **the renderer changes how much the fix is worth**:
+74 % drawn frames under the System renderer but +161 % under
`RenderMode = OpenGL`, because GL leaves draw+present at ~2.5 ms rather than
~10.5 ms, so the logic saving is what takes the frame to the 16.67 ms budget
(18.07 -> 16.90 ms). Note OpenGL alone is *not* an improvement over System for
drawn frames, and System + fix trades game rate for draw rate. The remaining
in-match cost is the software scaler (`Soft_Scale` 18.6 %, `Blend_Scale` 11.8 %)
plus `Expr_EvalCtx` 17.9 % and `Trigger_EvalCtx` 11.2 %.

## Changing code

1. Read the module's header comment first. It states what the module is, the
   original's address range, and which quirks are preserved.
2. Keep the address comments (`/* 0x0042E390: ... */`) and the
   `/* 0x... */` prototype comments in `symbols.h` in sync with any change.
3. Never put `<SDL.h>` or `<GL/gl.h>` above `#include "mugen.h"` in a source
   file: glad must see the GL headers first or it refuses to load.
   `<GL/glu.h>` goes after `mugen.h`.
4. Prefer the existing helpers: `Ftol`/`Trunc64` for float→int (`src/ftol.h`),
   `Mem_Calloc`/`Mem_Malloc` for allocation, `Log_Printf`/`MatchLog_Printf` for
   output.
5. Validate supported MinGW/Linux builds and Android/Vita platform paths for
   shared changes. Report unavailable cross-compilers/device tests honestly.
6. If you change behaviour on purpose, add a comment saying so. If you fix an
   original bug, mark it as a fix — silently diverging is the one thing this
   project does not accept.

### Style

Match the surrounding code. It is C11 with the original layout/comments preserved: avoid compiler-specific
extensions, declarations at the top of a block, `__cdecl` on prototypes, explicit
comparisons against `NULL`/`0`. Warnings are `-Wall` with
`-Wno-unused-parameter`, because reconstructed functions keep every original
parameter.

### Float precision

The engine's maths reproduces x87 semantics: intermediates stay `double`, values
stored to memory are `float`, and rounding happens on assignment. Both builds
pin this (`/arch:IA32`, `-mfpmath=387 -fexcess-precision=standard`). Do not
"simplify" an expression into a different order of operations, and do not let a
compiler rearrange it.

## Notes on this file

Verify claims before writing them here. Anything in AGENTS.md that is not true of
the tree is worse than nothing.

## Model renderer portability

`docs/3D_STAGES.md` records the profiles each build supports and their limits;
device qualification lives in the `port/*/` documents. Desktop GL remains the
reference and defaults to model support.
Linux GLES models are opt-in with `MUGEN_GLES=1 MUGEN_MODEL3D=1` (on by default
through `port\arm64\build.bat`, off for a bare `make`); Android uses
`port\android\build.bat --model3d` (implies GLES); Vita compiles its restricted
basic profile by default and `--no-model3d` turns it off. Vita rejects skinning
and omits lighting/outlines/shadow/IBL; GLES omits shadow/IBL.

`Model_LoadAsset` is GL-free; CPU images/geometry outlive GPU contexts.
`model_gpu.c` owns residency and `model_pass.c` owns explicit state restoration.
`Model_OnContextLost` must never call GL; orderly teardown deletes live objects
before context destruction. Do not free CPU backing after upload or reuse a
program/texture/buffer name across context generations. These APIs and their
registry belong to the engine/render thread.

`tools/test_model.sh` tests synthetic glTF/GLB fixtures, caller state and live
model restoration. MODEL_TEST_GLES=1 or MODEL_TEST_BASIC=1 selects host variants;
use separate OUT directories in parallel. Missing GL returns 77. The Vita API
syntax and Android build-orchestration checks are not native device passes.
