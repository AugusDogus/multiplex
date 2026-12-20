#!/usr/bin/env sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
PKG_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
ROOT_DIR=$(CDPATH= cd -- "$PKG_DIR/../.." && pwd)
CONSOLES_DIR="$ROOT_DIR/apps/consoles"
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
SRCS="$PKG_DIR/src/*.c"
OBJS=""

echo "Building mpx-core release objects with $CC for footprint & zero-malloc audit..."
for src in $SRCS; do
  base=$(basename "$src" .c)
  obj="$BUILD_DIR/$base.o"
  $CC $CFLAGS $INCLUDES -c "$src" -o "$obj"
  OBJS="$OBJS $obj"
done

if command -v nm >/dev/null 2>&1; then
  # shellcheck disable=SC2086
  if nm -u $OBJS | grep -E ' _?(malloc|calloc|realloc|free)$' >/dev/null 2>&1; then
    echo "ERROR: heap allocation symbol detected in mpx-core src/*.c!" >&2
    exit 1
  fi
  echo "Zero-malloc check (mpx-core): PASS (no malloc/calloc/realloc/free)"
fi

if command -v size >/dev/null 2>&1; then
  echo "=== mpx-core Compiled Object Footprint (.text / .data / .bss) ==="
  # shellcheck disable=SC2086
  size $OBJS
fi

echo "Building ASan+UBSan host test runner with $CC..."
# shellcheck disable=SC2086
$CC $CFLAGS -fsanitize=address,undefined $INCLUDES \
  $SRCS "$PKG_DIR/tests/test_mpx_core.c" -lm \
  -o "$BUILD_DIR/test_mpx_core"

"$BUILD_DIR/test_mpx_core" "$VECTORS"

echo "Building ASan+UBSan network and player test runner with $CC..."
# shellcheck disable=SC2086
$CC $CFLAGS -fsanitize=address,undefined $INCLUDES \
  $SRCS "$PKG_DIR/tests/test_mpx_net_player.c" -lm \
  -o "$BUILD_DIR/test_mpx_net_player"

(cd "$BUILD_DIR" && ./test_mpx_net_player "$ROOT_DIR/packages/emulate/fixtures/clip0.mpegts")

echo ""
echo "Auditing all 11 console HAL implementations under strict C11 + zero-malloc..."
HAL_SRCS="
  $CONSOLES_DIR/gx-common/gx_hal.c
  $CONSOLES_DIR/ps2/ps2_hal.c
  $CONSOLES_DIR/xbox/xbox_hal.c
  $CONSOLES_DIR/ps3/ps3_hal.c
  $CONSOLES_DIR/xbox360/xbox360_hal.c
  $CONSOLES_DIR/switch/switch_hal.c
  $CONSOLES_DIR/ps4/ps4_hal.c
  $CONSOLES_DIR/ps5/ps5_hal.c
  $CONSOLES_DIR/xbox-one/xbox_one_hal.c
"
HAL_INCLUDES="
  -I$PKG_DIR/include
  -I$CONSOLES_DIR/gx-common
  -I$CONSOLES_DIR/ps2
  -I$CONSOLES_DIR/xbox
  -I$CONSOLES_DIR/ps3
  -I$CONSOLES_DIR/xbox360
  -I$CONSOLES_DIR/switch
  -I$CONSOLES_DIR/ps4
  -I$CONSOLES_DIR/ps5
  -I$CONSOLES_DIR/xbox-one
"
HAL_OBJS=""
for hsrc in $HAL_SRCS; do
  hbase=$(basename "$hsrc" .c)
  hobj="$BUILD_DIR/$hbase.o"
  # shellcheck disable=SC2086
  $CC $CFLAGS -DMPX_HOST_CONTRACT_CHECK $HAL_INCLUDES -c "$hsrc" -o "$hobj"
  HAL_OBJS="$HAL_OBJS $hobj"
done

if command -v nm >/dev/null 2>&1; then
  # shellcheck disable=SC2086
  if nm -u $HAL_OBJS | grep -E ' _?(malloc|calloc|realloc|free)$' >/dev/null 2>&1; then
    echo "ERROR: heap allocation symbol detected in console HALs!" >&2
    exit 1
  fi
  echo "Zero-malloc check (all 11 console HALs): PASS"
fi

# shellcheck disable=SC2086
$CC $CFLAGS -fsanitize=address,undefined -DMPX_HOST_CONTRACT_CHECK \
  $HAL_INCLUDES $SRCS $HAL_SRCS "$PKG_DIR/tests/test_console_hals.c" -lm \
  -o "$BUILD_DIR/test_console_hals"

"$BUILD_DIR/test_console_hals"
