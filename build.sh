#!/bin/sh
# build.sh - build mugen-unleashed on Linux from nothing
#
#   ./build.sh              verify the toolchain and packages, fetch the game
#                           data when absent, then build and install
#   ./build.sh --build      the same thing, spelled out
#   ./build.sh --setup      verify and fetch only, build nothing
#   ./build.sh --check      only verify what is installed, install nothing
#   ./build.sh --tools      build only sndcli, sffcli and validate (CMake and Ninja required)
#   ./build.sh --model3d / --no-model3d   compile glTF stage models in/out
#                                         (models are on by default)
#   ./build.sh --no-shaderset             omit custom sprite effects (on by default)
#   ./build.sh --no-video                 omit WebM backgrounds (on by default)
#   ./build.sh --zss / --no-zss           compile ZSS scripting in/out (on by default)
#   ./build.sh --lite                     the three --no-* switches together
#   ./build.sh --debug      unoptimised build with debug info, in its own tree;
#                           the output gains a -debug suffix
#   ./build.sh --jobs N     parallel jobs (default: the CPU count)
#   ./build.sh --help
#
# The Linux counterpart of build.ps1, and named the same way: no arguments is
# "do the whole job". There is nothing to install beyond the distribution's
# development packages -- SDL2, SDL2_mixer, SDL2_ttf, zlib and libpng are
# linked as the system's shared objects, and Lua, glad, minizip, lz4 and
# libresample are built from third_party/ -- so this script verifies them
# instead of downloading a kit and a dependency tree.
#
# What it does:
#
#   1. checks cc/gcc, make, pkg-config, ar and strip, and the pkg-config
#      packages the target links (sdl2 SDL2_mixer SDL2_ttf zlib libpng, plus
#      GL/GLU for the desktop renderer)
#   2. fetches the default M.U.G.E.N 1.1b1 tree into install/ when there is
#      none (tools/fetch_game_data.sh; a failed download only warns, because
#      the engine still builds without game data). Nothing is downloaded while
#      install/ already holds a tree or build/downloads/ already holds a
#      verified archive: both are checked first and a hit skips the network.
#   3. runs `make -j<jobs>` and `make install`, then reports what it built
#
# Downloads are cached in build/downloads and unpacking happens in
# build/tmp, so the folders under build/ follow the project rule: downloads
# are network caches, tmp is scratch. Nothing is written outside build/,
# install/ and the source tree.
#
# Overrides (environment variables):
#   CC            compiler                  (default gcc)
#   JOBS          parallel jobs             (default: nproc)
#   BUILD         build directory           (default build/<target>-sdl2,
#                                            build/<target>-sdl2-debug with --debug)
#   MUGEN_GLES    GLES renderer, 0 or 1     (linux-arm64 defaults to 1)
#   MUGEN_MODEL3D glTF models, 0 or 1       (default 1)
#   MUGEN_SHADERSET custom sprite effects, 0 or 1 (default 1)
#   MUGEN_VIDEO_BG WebM backgrounds, 0 or 1 (default 1)
#   MUGEN_ZSS     ZSS scripting, 0 or 1     (default 1)
#   MUGEN_TARGET  the target, if not the host's
#
# See docs/BUILDING.md.
set -eu

# Resolve the script before changing directory, so a relative invocation from
# another directory still reads the right header for --help.
SELF=$(cd "$(dirname "$0")" && pwd)/$(basename "$0")
ROOT=$(dirname "$SELF")
cd "$ROOT"

MODE=build
DEBUG_BUILD=0
JOBS=${JOBS:-}

# Feature defaults: glTF stage models, custom sprite effects and WebM
# backgrounds are all compiled in unless a --no-* flag turns one off. An
# exported value of 0 in the environment is respected; anything else gives the
# on default. These are handed to make on the command line rather than merely
# exported, matching build.ps1.
if [ "${MUGEN_MODEL3D:-}" != 0 ]; then MUGEN_MODEL3D=1; fi
if [ "${MUGEN_SHADERSET:-}" != 0 ]; then MUGEN_SHADERSET=1; fi
if [ "${MUGEN_VIDEO_BG:-}" != 0 ]; then MUGEN_VIDEO_BG=1; fi
if [ "${MUGEN_ZSS:-}" != 0 ]; then MUGEN_ZSS=1; fi

# Port fix: DEBUG is read exactly the way the Makefile reads it (1 is a debug
# build; 0 and an empty value are not; anything else is treated as 0 while
# still being recorded in the build stamp). The Makefile does this itself, so
# an exported `DEBUG=yes` used to make make build the -debug tree while this
# script checked the release path: a clean tree failed after building, and a
# stale release binary could make the check pass. Normalising here keeps the
# tree name, the -debug suffix and the make line in agreement.
is_debug()
{
    case "${1:-}" in
        1) return 0 ;;
        *) return 1 ;;
    esac
}
if [ -n "${DEBUG:-}" ] && [ "${DEBUG}" != 0 ] && ! is_debug "$DEBUG"; then
    printf 'WARNING: DEBUG="%s" is not 1; treating it as 0 (the Makefile does the same)\n' \
        "$DEBUG" >&2
fi
if is_debug "${DEBUG:-}"; then
    DEBUG_BUILD=1
fi

say()  { printf '\n==> %s\n' "$*"; }
info() { printf '    %s\n' "$*"; }
warn() { printf '    WARNING: %s\n' "$*" >&2; }
fail() { printf '\nERROR: %s\n' "$*" >&2; exit 1; }

usage() {
    awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$SELF"
}

while [ $# -gt 0 ]; do
    case "$1" in
        --build)   MODE=build ;;
        --setup)   MODE=setup ;;
        --check)   MODE=check ;;
        --tools)   MODE=tools ;;
        --debug)          DEBUG_BUILD=1 ;;
        --model3d)        MUGEN_MODEL3D=1 ;;
        --no-model3d)     MUGEN_MODEL3D=0 ;;
        --no-shaderset)   MUGEN_SHADERSET=0 ;;
        --no-video)       MUGEN_VIDEO_BG=0 ;;
        --zss)            MUGEN_ZSS=1 ;;
        --no-zss)         MUGEN_ZSS=0 ;;
        --lite)           MUGEN_MODEL3D=0
                          MUGEN_SHADERSET=0
                          MUGEN_VIDEO_BG=0 ;;
        --jobs)    [ $# -ge 2 ] || fail "--jobs requires a number"
                   JOBS=$2
                   shift ;;
        --jobs=*)  JOBS=${1#*=} ;;
        --help|-h) usage; exit 0 ;;
        *) fail "unknown argument: $1 (--help)" ;;
    esac
    shift
done

# This script is the native Linux entry point. Windows has build.ps1, and a
# cross build owns its own wiring (port/arm64/build.bat, or the Makefile's
# CROSS_COMPILE=/XSYSROOT= by hand) because it needs a foreign toolchain and a
# dependency tree that this script neither installs nor verifies.
UNAME_S=$(uname -s 2>/dev/null || echo unknown)
if [ "$UNAME_S" != "Linux" ]; then
    fail "build.sh builds Linux natively; on $UNAME_S use build.ps1 (Windows) or a platform port"
fi
if [ -n "${CROSS_COMPILE:-}" ]; then
    fail "build.sh is the native Linux entry point; run make directly with CROSS_COMPILE=/XSYSROOT= (docs/BUILDING.md)"
fi

# ------------------------------------------------------------- toolchain --
# The compiler's own triple decides the target, exactly as the Makefile does.
# uname -m never decides the architecture: the compiler wins on disagreement.
CC=${CC:-gcc}
command -v "$CC" >/dev/null 2>&1 ||
    fail "no '$CC' in PATH; install build-essential (docs/BUILDING.md)"

TRIPLE=$("$CC" -dumpmachine 2>/dev/null || true)
if [ -z "$TRIPLE" ]; then
    TRIPLE=$("$CC" -v 2>&1 </dev/null | sed -n 's/^Target: *//p' | head -n 1 || true)
fi
[ -n "$TRIPLE" ] || fail "cannot determine the target triple of '$CC'"

if [ -n "${MUGEN_TARGET:-}" ]; then
    TARGET_NAME=$MUGEN_TARGET
else
    case "$TRIPLE" in
        x86_64-*)  TARGET_NAME=linux-x64 ;;
        aarch64-*) TARGET_NAME=linux-arm64 ;;
        i686-*)    TARGET_NAME=linux-x86 ;;
        *) fail "unsupported Linux triple \"$TRIPLE\"; supported: x86_64-, i686-, aarch64-" ;;
    esac
fi
case "$TARGET_NAME" in
    linux-x64|linux-arm64|linux-x86) ;;
    *) fail "MUGEN_TARGET=$TARGET_NAME is not a Linux target (linux-x64, linux-arm64, linux-x86)" ;;
esac
case "$TARGET_NAME" in
    *64) PTRBITS=64 ;;
    *)   PTRBITS=32 ;;
esac

# The renderer default is the Makefile's: GLES on linux-arm64 (the handhelds
# expose OpenGL ES only), desktop GL everywhere else.
if [ -n "${MUGEN_GLES:-}" ]; then
    GLES=$MUGEN_GLES
elif [ "$TARGET_NAME" = linux-arm64 ]; then
    GLES=1
else
    GLES=0
fi
case "$GLES" in
    0|1) ;;
    *) fail "MUGEN_GLES must be 0 or 1, not \"$GLES\"" ;;
esac

if [ -n "${BUILD:-}" ]; then
    BUILD_DIR=$BUILD
elif [ "$DEBUG_BUILD" = 1 ]; then
    # The config stamp does not record DEBUG=, so -O0 -g3 gets its own tree:
    # a shared one would leave both optimisation levels under one stamp.
    BUILD_DIR=build/$TARGET_NAME-sdl2-debug
else
    BUILD_DIR=build/$TARGET_NAME-sdl2
fi
if [ "$DEBUG_BUILD" = 1 ]; then
    BIN_SUFFIX=-debug
else
    BIN_SUFFIX=
fi
INSTALL_NAME=mugen-$TARGET_NAME$BIN_SUFFIX
BIN=$BUILD_DIR/$INSTALL_NAME
INSTALLED=install/$INSTALL_NAME

if [ -z "$JOBS" ]; then
    JOBS=$(nproc 2>/dev/null || getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)
fi
case "$JOBS" in
    ''|*[!0-9]*) fail "--jobs must be a positive number, not \"$JOBS\"" ;;
esac
# Port fix: 0 passed the digit-only test and reached make as -j0, which make
# rejects outright.
[ "$JOBS" -gt 0 ] || fail "--jobs must be a positive number, not \"$JOBS\""

if [ "$MODE" = tools ]; then
    for t in make cmake ninja; do
        command -v "$t" >/dev/null 2>&1 || fail "$t not found in PATH (docs/ASSET_TOOLS.md)"
    done
    say "build standalone tools in $BUILD_DIR"
    make -j"$JOBS" CC="$CC" MUGEN_TARGET="$TARGET_NAME" DEBUG="$DEBUG_BUILD" \
        BUILD="$BUILD_DIR" MUGEN_VIDEO_BG=0 SNDCLI_JOBS="$JOBS" sndcli sffcli validate
    exit 0
fi

for t in make ar strip; do
    command -v "$t" >/dev/null 2>&1 ||
        fail "$t not found in PATH; install build-essential (docs/BUILDING.md)"
done
command -v pkg-config >/dev/null 2>&1 ||
    fail "pkg-config not found; install pkg-config (docs/BUILDING.md)"

if [ "$GLES" = 1 ]; then
    RENDERER='OpenGL ES 3.0'
else
    RENDERER='desktop OpenGL'
fi
if [ "$DEBUG_BUILD" = 1 ]; then
    DEBUG_NOTE=' (debug)'
else
    DEBUG_NOTE=
fi

printf '\n'
printf 'mugen-unleashed - Linux native build\n'
printf '  compiler  %s (%s)\n' "$("$CC" --version 2>/dev/null | head -n 1)" "$TRIPLE"
printf '  target    %s (%s-bit)\n' "$TARGET_NAME" "$PTRBITS"
printf '  renderer  %s\n' "$RENDERER"
printf '  build     %s%s\n' "$BUILD_DIR" "$DEBUG_NOTE"
printf '  install   install/%s\n' "$INSTALL_NAME"
printf '  jobs      %s\n' "$JOBS"

# --------------------------------------------------------------- packages --
# The same five the Makefile's check-pkgconfig asks for, so a missing -dev
# package is named here with the command that fixes it instead of surfacing as
# undefined Mix_*/TTF_*/SDL_* symbols at the link. GL/GLU are not pkg-config
# packages in the Makefile -- it links -lGL -lGLU directly -- so they are
# probed through the compiler's own header search.
PKGS='sdl2 SDL2_mixer SDL2_ttf zlib libpng'
MISSING=
for p in $PKGS; do
    pkg-config --exists "$p" 2>/dev/null || MISSING="$MISSING $p"
done
if [ -n "$MISSING" ]; then
    printf '\nERROR: pkg-config cannot find:%s\n' "$MISSING" >&2
    printf '       install the development packages (docs/BUILDING.md):\n' >&2
    printf '         sudo apt-get install build-essential pkg-config libsdl2-dev \\\n' >&2
    printf '             libsdl2-mixer-dev libsdl2-ttf-dev zlib1g-dev libpng-dev libglu1-mesa-dev\n' >&2
    exit 1
fi
if [ "$GLES" != 1 ]; then
    if ! printf '#include <GL/gl.h>\n#include <GL/glu.h>\n' |
            "$CC" -x c -fsyntax-only - >/dev/null 2>&1; then
        printf '\nERROR: GL/GLU headers not found (needed by the desktop renderer)\n' >&2
        printf '       install libglu1-mesa-dev (Debian/Ubuntu) or mesa-libGLU-devel (Fedora),\n' >&2
        printf '       or build with MUGEN_GLES=1\n' >&2
        exit 1
    fi
fi
SDLVER=$(pkg-config --modversion sdl2 2>/dev/null || true)

# -------------------------------------------------------------- game data --
# install/ is the game tree the binary runs inside. In build mode a fetch
# failure only warns -- the engine builds and the binary reports the missing
# tree at start-up -- but --setup fails, because fetching is all it does.
#
# The presence test is fetch_game_data.sh --check, not `-f data/mugen.cfg`: the
# engine writes that file into any tree it starts in, so a config left behind by
# a run that failed on missing assets used to read as a complete installation and
# the download was never retried. The same test the fetcher itself uses is the
# only one guaranteed to agree with it.
say 'game data'
if sh tools/fetch_game_data.sh --check --dest install >/dev/null 2>&1; then
    info "present: $ROOT/install"
elif [ "$MODE" = check ]; then
    info 'MISSING - run ./build.sh to fetch the default assets'
else
    # Always online: the default assets are fetched when the tree is absent.
    # fetch_game_data.sh downloads nothing when build/downloads/ already holds
    # a verified archive, so a warm cache never touches the network.
    if sh tools/fetch_game_data.sh --dest install; then
        info "installed: $ROOT/install"
    elif [ "$MODE" = setup ]; then
        fail 'could not fetch the default game data, and --setup does nothing else'
    else
        warn 'could not fetch the default game data'
    fi
    if ! sh tools/fetch_game_data.sh --check --dest install >/dev/null 2>&1; then
        warn 'the built binary will exit at start until install/ has a tree'
        warn '(see tools/fetch_game_data.sh --help)'
    fi
fi

# ------------------------------------------------------------------- check --
say 'check'
info "packages: $PKGS"
if [ -n "$SDLVER" ]; then
    info "SDL2 $SDLVER"
fi
info "build directory: $BUILD_DIR"
info 'ok'

if [ "$MODE" = check ]; then
    say 'check complete'
    info 'nothing was built.'
    info 'run ./build.sh to fetch what is missing and build.'
    exit 0
fi
if [ "$MODE" = setup ]; then
    say 'setup complete'
    info 'nothing was built (--setup).'
    info 'run ./build.sh to build and install.'
    exit 0
fi

# ------------------------------------------------------------------- build --
# BUILD= is handed over repository-relative on purpose: gcc writes the path it
# was given into the generated .d files, and an absolute POSIX spelling makes
# every header dependency name a target make never matches.
run_make() {
    # DEBUG is handed over explicitly, including 0. A bare `make` and
    # `make DEBUG=0` are the same build, so this changes nothing except that the
    # recipe and this script's tree/suffix choice can never disagree.
    make -j"$JOBS" DEBUG="$DEBUG_BUILD" BUILD="$BUILD_DIR" \
        MUGEN_MODEL3D="$MUGEN_MODEL3D" \
        MUGEN_SHADERSET="$MUGEN_SHADERSET" \
        MUGEN_VIDEO_BG="$MUGEN_VIDEO_BG" \
        MUGEN_ZSS="$MUGEN_ZSS" "$@"
}

say "build $TARGET_NAME"
# WebM needs the pinned FFmpeg source, which is downloaded (not a git submodule)
# so a zip checkout has it too. The Makefile fetches it on demand, but doing it
# here names the failure once instead of deep inside the FFmpeg recipe.
if [ "${MUGEN_VIDEO_BG:-1}" = 1 ] && [ ! -f third_party/ffmpeg-7.1.5/configure ]; then
    sh tools/fetch_ffmpeg.sh ||
        fail 'FFmpeg source unavailable; use --no-video to build without WebM'
fi
info "make -j$JOBS"
if ! run_make; then
    fail "the $TARGET_NAME build failed"
fi
[ -f "$BIN" ] || fail "make reported success but $BIN is missing"

# ----------------------------------------------------------------- install --
# The Makefile's install target strips the binary and copies it into install/.
# No configuration is copied: the base mugen.cfg and the platform overlay are
# embedded in the executable and written into data/ on first run when absent.
say 'install'
if ! run_make install; then
    fail 'make install failed'
fi
[ -f "$INSTALLED" ] || fail "make install reported success but $INSTALLED is missing"

# ----------------------------------------------------------------- summary --
file_size() {
    wc -c < "$1" | tr -d '[:space:]'
}

say 'done'
printf '  built      %s (%s bytes)\n' "$BIN" "$(file_size "$BIN")"
printf '  installed  %s (%s bytes)\n' "$INSTALLED" "$(file_size "$INSTALLED")"
if sh tools/fetch_game_data.sh --check --dest install >/dev/null 2>&1; then
    printf '  data       %s\n' "$ROOT/install"
else
    printf '  data       MISSING - the binary exits at start until install/ has a tree\n'
fi
printf '\nRun it from the game directory:\n'
printf '  cd install\n'
printf '  ./%s\n' "$INSTALL_NAME"
