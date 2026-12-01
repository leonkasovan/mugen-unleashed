#!/bin/sh
# Asset I/O and asset-pack checks (docs/FILE_IO_PLAN.md).
#
# Two halves, both cheap:
#
#   1. the native seam, through the engine's own objects -- a loose file wins,
#      and a build without the backend refuses "-pack" instead of reading
#      nothing from a tree;
#   2. the backend's sources compile for this target, which is the check that
#      matters when the backend is being brought up on a new platform.
#
# A full packed run (the fixture archive actually mounted) needs the backend in
# the engine and links FFmpeg, so it is a deliberate, separate invocation:
#
#   make MUGEN_PHYSFS=1 check-assetio
set -eu
cd "$(dirname "$0")/.."

make check-assetio

# Separate BUILD: this compiles the same sources under a different configuration
# and must not leave the caller's object tree in that configuration.
make MUGEN_PHYSFS=1 BUILD=build/physfs-check check-physfs-sources
