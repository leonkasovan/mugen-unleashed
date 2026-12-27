#!/usr/bin/env bash
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
package_args=()
case "$#:${1:-}" in
  0:) ;;
  1:--pkg)
    command -v ps5-pkgkit >/dev/null || {
      echo "The PKG target requires ps5-pkgkit on PATH. See port/ps5/README.md." >&2
      exit 2
    }
    package_args+=(--pkg)
    ;;
  *)
    echo "Usage: bash port/ps5/build.sh [--pkg]" >&2
    exit 2
    ;;
esac
: "${PS5_OPENGL_REFERENCE:?set to the ps5-opengl checkout}"
: "${PS5_NATIVE_APP_TEMPLATE:?set to the prepared native app boilerplate}"
: "${PS5_OPENGL_PREFIX:?set to the verified PS5 OpenGL SDK}"
: "${MUGEN_PS5_SDL:?set to the verified PS5 SDL2 bridge prefix}"
export PS5_PAYLOAD_SDK="${PS5_PAYLOAD_SDK:-$PS5_NATIVE_APP_TEMPLATE/.deps/native/ps5-payload-sdk}"
compiler="$PS5_NATIVE_APP_TEMPLATE/tooling/prospero-clang18"
test -x "$compiler" || { echo "The compiler wrapper must be executable: $compiler" >&2; exit 1; }
ports=$(bash "$PS5_NATIVE_APP_TEMPLATE/tools/setup-pacbrew-dependencies.sh" --all)
output="${MUGEN_PS5_BUILD_DIR:-$root/build/ps5}"
cmake -S "$root/port/ps5" -B "$output/engine" -G Ninja \
  -DCMAKE_SYSTEM_NAME=Generic -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
  -DCMAKE_C_COMPILER="$compiler" -DCMAKE_BUILD_TYPE=Release \
  -DMUGEN_PS5_SDL="$MUGEN_PS5_SDL" -DMUGEN_PS5_PORTS="$ports/user/homebrew"
cmake --build "$output/engine" --parallel "${MUGEN_PS5_JOBS:-4}"
app=$(mktemp -d "$output/app.XXXXXX")
rmdir "$app"
python3 "$root/port/ps5/package.py" --reference "$PS5_OPENGL_REFERENCE" \
  --template "$PS5_NATIVE_APP_TEMPLATE" --gl "$PS5_OPENGL_PREFIX" \
  --sdl "$MUGEN_PS5_SDL" --engine "$output/engine/libmugen_ps5.a" --out "$app" "${package_args[@]}"
