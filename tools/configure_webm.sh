#!/bin/sh
# Run in the FFmpeg build directory. Keep all probes inside the build tree.
set -eu
src=$1
shell=$2
shift 2
if [ ! -f "$src/configure" ]; then
    echo 'Run git submodule update --init third_party/ffmpeg-7.1.5' >&2
    exit 1
fi
mkdir -p tmp
export TMPDIR=./tmp TMP=./tmp TEMP=./tmp
exec "$shell" "$src/configure" "$@" \
    --disable-everything --disable-autodetect --disable-programs --disable-doc \
    --disable-network --disable-iconv --disable-avdevice --disable-avfilter \
    --disable-swresample --disable-postproc --disable-x86asm \
    --disable-shared --enable-static --disable-debug \
    --enable-protocol=file --enable-demuxer=matroska \
    --enable-decoder=vp8,vp9 --enable-parser=vp8,vp9
