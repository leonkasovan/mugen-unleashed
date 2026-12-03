#!/bin/sh
# Path_JoinChecked: exact results, truncation, and the single warning that
# reports it. SANITIZE=1 enables ASan/UBSan on a host toolchain.
set -eu
cd "$(dirname "$0")/.."
. tools/lib_target.sh
OUT="${OUT:-$PWD/build/tmp/test-pathjoin}"
mkdir -p "$OUT/tmp"
export TMPDIR="$OUT/tmp"
san=""
if [ "${SANITIZE:-0}" = 1 ]; then
    san="-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer"
fi
flags="-std=gnu11 -O1 -g -UNDEBUG -Wall -Wextra -Wno-unused-parameter"
flags="$flags -ffunction-sections -fdata-sections -DSDL_MAIN_HANDLED"
flags="$flags -Isrc -Ithird_party/glad-2.1 -Ithird_party/minizip-0.15"
flags="$flags -Ithird_party/lua-5.1.4/src -Ithird_party/libresample/include"
# The real util.c is linked so the weak hook and its report-once flag are the
# shipped ones; globals.c supplies the globals util.c's other helpers touch.
#
# globals.c stays UNINSTRUMENTED even under SANITIZE, as in test_cns_abi.sh:
# the sanitizer registers its data objects, so --gc-sections can no longer
# discard the unused subsystem tables and every BGM/SDL entry point they name
# becomes an undefined reference.
# shellcheck disable=SC2086
"$CC" $ARCHFLAGS $CFLAGS $flags $(pc_cflags sdl2 libpng16) \
    -c src/globals.c -o "$OUT/globals.o"
# shellcheck disable=SC2086
"$CC" $ARCHFLAGS $CFLAGS $flags $san $(pc_cflags sdl2 libpng16) \
    tools/test_pathjoin.c src/util.c "$OUT/globals.o" \
    -Wl,--gc-sections -lm -o "$OUT/probe"
run_harness "$OUT/probe"
