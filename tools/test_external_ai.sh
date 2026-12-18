#!/bin/sh
# Host gate for the external AI controller: feature-off/feature-on C tests
# (config, codec, scripted input, lifecycle, real loopback UDP peer) and the
# Python companion unit tests. No game data, window or GPU is needed.
set -eu
cd "$(dirname "$0")/.."
OUT="${OUT:-$PWD/build/tmp/external-ai-tests}"
case "$OUT" in "$PWD"/build/*) ;; *) echo "OUT must be inside repository/build" >&2; exit 2;; esac
mkdir -p "$OUT/tmp"
export TMPDIR="$OUT/tmp" PYTHONDONTWRITEBYTECODE=1

. tools/lib_target.sh

case "$TARGET" in
win32) SYSROOT="$PWD/build/sysroots/win32-sysroot" ;;
win64) SYSROOT="$PWD/build/sysroots/win64-sysroot" ;;
linux-x64|linux-arm64) SYSROOT="" ;;
esac

INC="-Isrc -Itools -Ithird_party/glad-2.1 -Ithird_party/minizip-0.15 -Ithird_party/libpng-1.2.38"
INC="$INC -Ithird_party/lua-5.1.4/src -Ithird_party/libresample/include"
if [ -n "$SYSROOT" ]; then
    INC="$INC -I$SYSROOT/usr/include -I$SYSROOT/usr/include/SDL2"
    SDL_CFLAGS=""
else
    SDL_CFLAGS=$(pc_cflags sdl2)
fi
INC="$INC $PLAT_INC"
LIB=""
if [ "$TARGET" = win32 ] || [ "$TARGET" = win64 ]; then
    LIB="-lws2_32"
fi

# shellcheck disable=SC2086
"$CC" $ARCHFLAGS -DMUGEN_MEMPROF_NO_WRAP=1 -std=gnu11 -O1 -g -UNDEBUG \
    -Wall -Wextra -Wno-unused-parameter -Wno-unused-result \
    -Wno-stringop-truncation -Wno-format-truncation \
    -DMUGEN_EXTERNAL_AI -DMUGEN_EXTERNAL_AI_TEST \
    -DSDL_MAIN_HANDLED -ffunction-sections -fdata-sections \
    $INC $SDL_CFLAGS tools/test_external_ai.c \
    -Wl,--gc-sections $LIB -lm -o "$OUT/test_external_ai_on"
run_harness "$OUT/test_external_ai_on"

# shellcheck disable=SC2086
"$CC" $ARCHFLAGS -DMUGEN_MEMPROF_NO_WRAP=1 -std=gnu11 -O1 -g -UNDEBUG \
    -Wall -Wextra -Wno-unused-parameter -Wno-unused-result \
    -Wno-stringop-truncation -Wno-format-truncation \
    -DSDL_MAIN_HANDLED -ffunction-sections -fdata-sections \
    $INC $SDL_CFLAGS tools/test_external_ai.c \
    -Wl,--gc-sections -lm -o "$OUT/test_external_ai_off"
run_harness "$OUT/test_external_ai_off"

PY="${PYTHON:-python3}"
if ! "$PY" -c 'import sys' >/dev/null 2>&1; then
    PY=python
fi
"$PY" tools/test_external_ai.py
