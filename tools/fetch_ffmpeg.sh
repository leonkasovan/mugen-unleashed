#!/bin/sh
# Fetch the pinned FFmpeg 7.1.5 source into third_party/ffmpeg-7.1.5.
#
# The build needs FFmpeg's source tree, not a git checkout: only its configure
# script and sources are used, and WebM backgrounds are opt-out. This downloads
# the official release archive (ffmpeg.org) and unpacks it, rather than running
# `git submodule update` -- so the source archive is a plain HTTPS download the
# ports' existing downloader and cache already handle, and a checkout without
# git history still gets it.
#
#   tools/fetch_ffmpeg.sh               fetch into third_party/ffmpeg-7.1.5
#   tools/fetch_ffmpeg.sh --check       report only, exit 1 when missing
#   tools/fetch_ffmpeg.sh --dest DIR    a tree somewhere other than the default
#
# The archive is cached in build/downloads/ and checked against a pinned
# SHA-256 before anything is unpacked. An existing source tree (one that already
# has configure) is never touched, and a non-empty destination is never removed:
# an interrupted or foreign directory there is refused rather than overwritten.
#
# Concurrency: staging and download paths are unique per invocation (mktemp), so
# two builds in one checkout do not share a scratch directory or a partial
# download. The shared archive is only ever published by an atomic rename, and a
# run that cannot publish it still builds from its own verified copy.
#
# FFMPEG_SRC_DIR / FFMPEG_URL / FFMPEG_SHA256 override the destination, source
# and digest (for a mirrored or re-published release).
#
# POSIX sh on purpose: port/psvita and port/android call it from their devkit
# shell, the Makefile and build.bat from the w64devkit's sh.exe, and build.sh
# from the host shell.
set -eu

VERSION=7.1.5
URL="${FFMPEG_URL:-https://ffmpeg.org/releases/ffmpeg-$VERSION.tar.xz}"
SHA256="${FFMPEG_SHA256:-de668509caf9e35e3cd162473441fdb29538c6d96ed080292b3cf9e6fc5d558f}"
FILE="ffmpeg-$VERSION.tar.xz"

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/.." && pwd)
DEST="${FFMPEG_SRC_DIR:-$ROOT/third_party/ffmpeg-$VERSION}"
DOWNLOADS="$ROOT/build/downloads"
SCRATCH="$ROOT/build/tmp"
ARCHIVE="$DOWNLOADS/$FILE"

CHECK=0

# Per-invocation scratch paths, created below once DOWNLOADS/SCRATCH exist. They
# are cleared by the trap so a failure never leaves a stage or partial download
# behind -- and, being mktemp paths, two concurrent runs never touch each
# other's.
STAGE=
DL=
cleanup() {
    [ -n "$STAGE" ] && rm -rf "$STAGE"
    [ -n "$DL" ] && rm -f "$DL"
    return 0
}
trap cleanup EXIT
trap 'cleanup; exit 1' HUP INT TERM

say()  { printf '\n==> %s\n' "$*"; }
info() { printf '    %s\n' "$*"; }
fail() { printf '\nerror: %s\n' "$*" >&2; exit 1; }
usage() { awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; }

while [ $# -gt 0 ]; do
    case "$1" in
        --check) CHECK=1 ;;
        --dest)
            [ $# -ge 2 ] || fail "--dest requires a directory"
            DEST=$2
            shift ;;
        --dest=*)
            DEST=${1#*=}
            [ -n "$DEST" ] || fail "--dest= requires a directory (empty value)" ;;
        --help|-h) usage; exit 0 ;;
        *) fail "unknown argument: $1 (--help)" ;;
    esac
    shift
done

[ -n "$DEST" ] || fail "destination is empty; refusing to continue"

case "$DEST" in
    /*|[A-Za-z]:*) ;;
    *) DEST="$ROOT/$DEST" ;;
esac

# A destination of the repository root, or a filesystem root, is a mistake that
# must never reach the extraction step. The non-empty guard below would already
# refuse these, but naming them is clearer than "exists and is not empty".
if [ "$DEST" = "$ROOT" ] || [ "$DEST" = "/" ]; then
    fail "refusing to use $DEST as the destination"
fi

present() { [ -f "$DEST/configure" ]; }

if present; then
    info "FFmpeg source present: $DEST"
    exit 0
fi

if [ "$CHECK" = 1 ]; then
    printf 'FFmpeg source missing: %s (no configure)\n' "$DEST" >&2
    exit 1
fi

# Refuse an existing, non-empty destination that is not an FFmpeg tree: it is
# either someone's interrupted run or another project's directory, and silently
# deleting it is worse than asking. An empty directory is fine -- rmdir only.
if [ -e "$DEST" ] && [ ! -d "$DEST" ]; then
    fail "$DEST exists and is not a directory; refusing to replace it"
fi
if [ -d "$DEST" ] && [ -n "$(ls -A "$DEST" 2>/dev/null)" ]; then
    # A concurrent build can publish a whole tree after the `present` check
    # above; that tree is what we came for, so accept it instead of failing.
    if present; then
        info "another fetch published $DEST; using it"
        exit 0
    fi
    fail "$DEST exists, is not empty, and has no configure;
       refusing to replace it. Move it away or choose another --dest."
fi

hash_of() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | awk '{print $1}'
    elif command -v shasum >/dev/null 2>&1; then
        shasum -a 256 "$1" | awk '{print $1}'
    elif command -v openssl >/dev/null 2>&1; then
        openssl dgst -sha256 "$1" | awk '{print $NF}'
    else
        fail "no SHA-256 verifier (install sha256sum, shasum or openssl)"
    fi
}

# Download $1 into the (unique, empty) file $2. On success $2 holds the bytes;
# the caller verifies the hash before trusting it.
fetch() {
    command -v curl >/dev/null 2>&1 ||
        fail "curl is required to download $FILE (https://curl.se/download.html)"
    case "$1" in https://*) ;; *) fail "refusing non-HTTPS download: $1" ;; esac
    if ! curl --fail --location --silent --show-error --proto '=https' \
            --retry 2 --connect-timeout 20 --max-time 3600 \
            --output "$2" "$1"; then
        rm -f "$2"
        fail "download failed: $1; rerun to retry, or put the archive at $ARCHIVE"
    fi
}

say "Pinned FFmpeg $VERSION source ($FILE)"
mkdir -p "$DOWNLOADS"

# The archive to unpack: the shared cache when it verifies, else this run's own
# verified download. Publishing to the cache is best-effort and atomic, so a run
# never depends on winning that race.
SOURCE_ARCHIVE=
if [ -f "$ARCHIVE" ] && [ "$(hash_of "$ARCHIVE")" = "$SHA256" ]; then
    info "cached download verified (sha256)"
    SOURCE_ARCHIVE=$ARCHIVE
else
    if [ -f "$ARCHIVE" ]; then
        info "cached $FILE does not match the pinned sha256; downloading again"
    fi
    info "downloading $FILE (about 11 MB, 65 MB unpacked)"
    info "$URL"
    DL=$(mktemp "$DOWNLOADS/dl.XXXXXX") || fail "cannot create a download file in $DOWNLOADS"
    fetch "$URL" "$DL"
    _got=$(hash_of "$DL")
    if [ "$_got" != "$SHA256" ]; then
        mv -f "$DL" "$ARCHIVE.rejected.$$" 2>/dev/null || rm -f "$DL"
        DL=
        fail "$FILE failed its SHA-256; nothing was unpacked
       expected $SHA256
       got      $_got
       (a re-published release needs FFMPEG_SHA256=<new hash>)"
    fi
    info "sha256 verified"
    SOURCE_ARCHIVE=$DL
    # Populate the shared cache by atomic rename. If another process holds the
    # archive open (Windows) or won the race, keep our own verified copy instead
    # of failing the build over a cache.
    if mv -f "$DL" "$ARCHIVE" 2>/dev/null; then
        SOURCE_ARCHIVE=$ARCHIVE
        DL=
    fi
fi

mkdir -p "$SCRATCH"
STAGE=$(mktemp -d "$SCRATCH/ffmpeg-stage.XXXXXX") ||
    fail "cannot create a staging directory under $SCRATCH"
# Windows' bundled bsdtar and the devkits' tar both read .tar.xz directly; GNU
# tar may need xz behind it, which the kits also ship.
tar -xf "$SOURCE_ARCHIVE" -C "$STAGE" ||
    fail "cannot unpack $SOURCE_ARCHIVE (need tar with xz support)"
[ -f "$STAGE/ffmpeg-$VERSION/configure" ] ||
    fail "$FILE does not look like the FFmpeg source tree (no configure)"

# Publish by rename, and refuse to rename *into* an existing directory.
#
# A plain `mv src dest` when dest appeared in the meantime puts src *inside*
# dest (dest/ffmpeg-7.1.5), which leaves the destination looking half-populated
# and makes every later run fail the "not empty, no configure" guard. Another
# build can publish between the emptiness check and the move, so the check
# alone is not a guard.
#
# `-T` (GNU mv, BusyBox mv -- both the kits' and Linux's) renames onto the path
# instead of into it, so an existing directory makes the move fail and leaves
# our staged tree intact. Exit status is not enough to tell the cases apart
# (`mv -n` reports success when it declines), so the outcome is decided from
# the destination itself: a `configure` there means some run published a whole
# tree -- ours or a competitor's, and the two are interchangeable -- and we
# accept it.
if [ -d "$DEST" ]; then
    if [ -n "$(ls -A "$DEST" 2>/dev/null)" ]; then
        # Published by a competitor while this run was unpacking: that tree is
        # complete (it appears by rename), so use it rather than fail.
        if present; then
            info "another fetch published $DEST; using it"
            exit 0
        fi
        fail "$DEST was populated by another process; refusing to replace it"
    fi
    rmdir "$DEST" || fail "cannot remove the empty $DEST"
fi
mkdir -p "$(dirname "$DEST")"
if ! _mv_error=$(mv -T "$STAGE/ffmpeg-$VERSION" "$DEST" 2>&1); then
    if [ -f "$DEST/configure" ]; then
        info "another fetch published $DEST; using it"
        exit 0
    fi
    fail "cannot publish the source tree into $DEST: $_mv_error
       (a concurrent build may have left a partial tree; move it away and rerun)"
fi
# A mv without -T support would have treated the old directory as a target and
# nested the tree; refuse that outcome rather than build from a half tree.
if [ -d "$DEST/ffmpeg-$VERSION" ]; then
    fail "$DEST contains a nested ffmpeg-$VERSION: this mv has no -T, and the
       tree was renamed into the destination instead of onto it.
       Move $DEST away and rerun."
fi
[ -f "$DEST/configure" ] ||
    fail "$DEST was renamed into place without a configure; move it away and rerun"
info "unpacked into $DEST"
