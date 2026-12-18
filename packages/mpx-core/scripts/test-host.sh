#!/usr/bin/env sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
PKG_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
ROOT_DIR=$(CDPATH= cd -- "$PKG_DIR/../.." && pwd)
BUILD_DIR="$PKG_DIR/build"
VECTORS="$ROOT_DIR/spec/conformance/syncplay.vectors.json"

mkdir -p "$BUILD_DIR"

if command -v clang >/dev/null 2>&1; then
  CC=clang
elif command -v gcc >/dev/null 2>&1; then
  CC=gcc
else
  echo "ERROR: neither clang nor gcc found in PATH" >&2
  exit 1
fi

CFLAGS="-std=c11 -Wall -Wextra -Werror -pedantic -O2 -g"
INCLUDES="-I$PKG_DIR/include"
SRCS="$PKG_DIR/src/mpx_syncplay.c $PKG_DIR/src/mpx_social.c $PKG_DIR/src/mpx_drawlist.c"

echo "Building mpx-core release objects with $CC for footprint & zero-malloc audit..."
for src in $SRCS; do
  base=$(basename "$src" .c)
  $CC $CFLAGS $INCLUDES -c "$src" -o "$BUILD_DIR/$base.o"
done

if command -v nm >/dev/null 2>&1; then
  if nm -u "$BUILD_DIR/mpx_syncplay.o" "$BUILD_DIR/mpx_social.o" "$BUILD_DIR/mpx_drawlist.o" | grep -E ' (malloc|calloc|realloc|free)$' >/dev/null 2>&1; then
    echo "ERROR: heap allocation symbol detected in mpx-core src/*.c!" >&2
    exit 1
  fi
  echo "Zero-malloc check: PASS (no malloc/calloc/realloc/free in mpx-core objects)"
fi

if command -v size >/dev/null 2>&1; then
  echo "=== mpx-core Compiled Object Footprint (.text / .data / .bss) ==="
  size "$BUILD_DIR/mpx_syncplay.o" "$BUILD_DIR/mpx_social.o" "$BUILD_DIR/mpx_drawlist.o"
fi

echo "Building ASan+UBSan host test runner with $CC..."
$CC $CFLAGS -fsanitize=address,undefined $INCLUDES \
  $SRCS "$PKG_DIR/tests/test_mpx_core.c" -lm \
  -o "$BUILD_DIR/test_mpx_core"

"$BUILD_DIR/test_mpx_core" "$VECTORS"
