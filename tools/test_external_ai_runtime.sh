#!/bin/sh
# Runtime qualification for the external AI controller. Builds a test-only
# Win32/Win64/Linux-x64 engine with --wrap=Round_Tick (MUGEN_EXTERNAL_AI=1,
# MUGEN_EXTERNAL_AI_TEST) and runs parity, companion and missing-companion
# cases through tools/test_external_ai_runtime.py.
set -eu
cd "$(dirname "$0")/.."
OUT="${OUT:-$PWD/build/tmp/external-ai-runtime}"
case "$OUT" in "$PWD"/build/*) ;; *) echo "OUT must be inside repository/build" >&2; exit 2;; esac
OUT_REL="${OUT#$PWD/}"
mkdir -p "$OUT/tmp" "$OUT/cases"
export TMPDIR="$OUT/tmp" PYTHONDONTWRITEBYTECODE=1

. tools/lib_target.sh

case "$TARGET" in
win32) SYSROOT="$PWD/build/sysroots/win32-sysroot"; EXE=".exe" ;;
win64) SYSROOT="$PWD/build/sysroots/win64-sysroot"; EXE=".exe" ;;
linux-x64|linux-arm64) SYSROOT=""; EXE="" ;;
esac
INC="-Isrc -Ithird_party/glad-2.1 -Ithird_party/minizip-0.15 -Ithird_party/libpng-1.2.38"
INC="$INC -Ithird_party/lua-5.1.4/src -Ithird_party/libresample/include"
if [ -n "$SYSROOT" ]; then
    INC="$INC -I$SYSROOT/usr/include -I$SYSROOT/usr/include/SDL2"
    SDL_CFLAGS=""
else
    SDL_CFLAGS=$(pc_cflags sdl2)
fi
INC="$INC $PLAT_INC"

# shellcheck disable=SC2086
"$CC" $ARCHFLAGS -DMUGEN_MEMPROF_NO_WRAP=1 -std=gnu11 -O1 -g -UNDEBUG \
    -Wall -Wextra -Wno-unused-parameter -Wno-unused-result \
    -Wno-stringop-truncation -Wno-format-truncation \
    -DMUGEN_EXTERNAL_AI -DMUGEN_EXTERNAL_AI_TEST \
    -DSDL_MAIN_HANDLED -ffunction-sections -fdata-sections \
    $INC $SDL_CFLAGS -c tools/test_external_ai_runtime.c -o "$OUT_REL/runtime.o"

TARGET_BIN="$OUT_REL/engine/mugen-$TARGET$EXE"
rm -f "$TARGET_BIN"
# shellcheck disable=SC2086
make "$@" MUGEN_TARGET="$TARGET" MUGEN_EXTERNAL_AI=1 MUGEN_VIDEO_BG=0 \
    BUILD="$OUT_REL/engine" BUILD_DEFS="-DMUGEN_EXTERNAL_AI_TEST" \
    PLAT_LDFLAGS="-Wl,--gc-sections -Wl,--wrap=Round_Tick $OUT_REL/runtime.o"

PY="${PYTHON:-python3}"
if ! "$PY" -c 'import sys' >/dev/null 2>&1; then
    PY=python
fi
"$PY" tools/test_external_ai_runtime.py --binary "$TARGET_BIN" --out "$OUT_REL/cases"
