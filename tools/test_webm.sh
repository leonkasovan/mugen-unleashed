#!/bin/sh
set -eu
binary=$1
out=$2
mkdir -p "$out"
for codec in libvpx libvpx-vp9; do
    ffmpeg -v error -y -f lavfi -i 'color=red:size=32x16:rate=4:duration=1' \
        -f lavfi -i 'color=blue:size=32x16:rate=4:duration=1' \
        -filter_complex '[0:v][1:v]concat=n=2:v=1:a=0' -c:v "$codec" \
        -threads 1 -an "$out/$codec.webm"
    printf '[BG Test]\ntype = video\npath = %s.webm\n' "$codec" > "$out/$codec.def"
    "$binary" "$out/$codec.webm" "$out/$codec.def" "$out/"
done
printf 'WebM VP8/VP9 decode, reset, loop and software draw passed\n'
