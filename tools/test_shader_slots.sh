#!/bin/sh
# ShaderSet slot-reuse regression (src/explod.c,
# src/sprite_shader.c). Host-only: no GL, no window, no device.
#
#   sh tools/test_shader_slots.sh
#   CC=... RUNNER=... SANITIZE=1 sh tools/test_shader_slots.sh
#
# Link the real removal and reset code with the sprite-set free boundary stubbed.
set -eu
cd "$(dirname "$0")/.."
TARGET_FLAGS=""
if [ -n "${MUGEN_TEST_TARGET:-}" ]; then
    . tools/lib_target.sh
    TARGET_FLAGS="$ARCHFLAGS"
fi
CC="${CC:-cc}"
OUT="${OUT:-$PWD/build/tmp/shader-slots-test}"
mkdir -p "$OUT/tmp"
export TMPDIR="$OUT/tmp"
FLAGS="$TARGET_FLAGS ${CFLAGS:-} -DMUGEN_MEMPROF_NO_WRAP=1 -std=gnu11 -O1 -g -UNDEBUG -Wall -Wextra"
FLAGS="$FLAGS -Wno-unused-parameter -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables"
FLAGS="$FLAGS -DSDL_MAIN_HANDLED"
FLAGS="$FLAGS -Isrc ${SDL_CFLAGS:-$(${PKG_CONFIG:-pkg-config} --cflags sdl2)} -idirafter third_party/sdk/include"
FLAGS="$FLAGS -Ithird_party/glad-2.1 -Ithird_party/minizip-0.15 -Ithird_party/libpng-1.2.38"
FLAGS="$FLAGS -Ithird_party/lua-5.1.4/src -Ithird_party/libresample/include"
# Some PE linkers keep references from unused functions despite gc-sections.
# Use serial LTO so the tiny link does not require a compatible make on PATH.
case "$($CC -dumpmachine)" in
    *mingw*) FLAGS="$FLAGS -flto=1" ;;
esac
SAN=""
if [ "${SANITIZE:-0}" = 1 ]; then SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"; fi
for mode in enabled disabled; do
    defs=""
    if [ "$mode" = disabled ]; then defs="-DMUGEN_NO_SHADERSET"; fi
    # shellcheck disable=SC2086
    $CC $FLAGS $SAN $defs tools/test_shader_slots.c src/explod.c src/sprite_shader.c \
        -Wl,--gc-sections ${LDFLAGS:-} -lm -o "$OUT/test_shader_slots-$mode"
    ${RUNNER:-} "$OUT/test_shader_slots-$mode"
done