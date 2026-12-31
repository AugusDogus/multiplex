#!/usr/bin/env sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
PKG_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
ROOT_DIR=$(CDPATH= cd -- "$PKG_DIR/../.." && pwd)
CONSOLES_DIR="$ROOT_DIR/apps/consoles"
BUILD_DIR=$(mktemp -d "${TMPDIR:-/tmp}/mpx-core-test.XXXXXX")
trap 'rm -rf "$BUILD_DIR"' EXIT
VECTORS="$ROOT_DIR/spec/conformance/syncplay.vectors.json"
ROOM_VECTORS="$ROOT_DIR/spec/conformance/room.vectors.json"
PARITY="$ROOT_DIR/spec/conformance/parity.contract.json"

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
SRCS=""
TLS_SRC=""
TLS_FLAGS=""
TLS_LIBS=""
TLS_OBJ=""
EMBEDDED_TLS_OBJ=""
OBJS=""

echo "Building mpx-core release objects with $CC for footprint & zero-malloc audit..."
for src in "$PKG_DIR"/src/*.c; do
  case "$src" in */mpx_tls_mbedtls.c) continue ;; esac
  SRCS="$SRCS $src"
  base=$(basename "$src" .c)
  obj="$BUILD_DIR/$base.o"
  $CC $CFLAGS $INCLUDES -c "$src" -o "$obj"
  OBJS="$OBJS $obj"
done

if command -v pkg-config >/dev/null && pkg-config --exists mbedtls; then
  echo "Testing Mbed TLS $(pkg-config --modversion mbedtls) with an OpenSSL loopback server..."
  TLS_SRC="$PKG_DIR/src/mpx_tls_mbedtls.c"
  TLS_FLAGS="-DMPX_ENABLE_TLS $(pkg-config --cflags mbedtls mbedx509 mbedcrypto openssl)"
  TLS_LIBS=$(pkg-config --libs mbedtls mbedx509 mbedcrypto openssl)
  TLS_OBJ="$BUILD_DIR/mpx_tls_mbedtls.o"
  $CC $CFLAGS $INCLUDES $TLS_FLAGS -c "$TLS_SRC" -o "$TLS_OBJ"
  EMBEDDED_TLS_OBJ="$BUILD_DIR/mpx_tls_embedded.o"
  $CC $CFLAGS $INCLUDES $TLS_FLAGS -U__unix__ -U__APPLE__ \
    -c "$TLS_SRC" -o "$EMBEDDED_TLS_OBJ"
else
  echo "SKIP: Mbed TLS unavailable"
fi

if command -v nm >/dev/null 2>&1; then
  # shellcheck disable=SC2086
  if nm -u $OBJS $TLS_OBJ $EMBEDDED_TLS_OBJ | grep -E ' _?(malloc|calloc|realloc|free)$' >/dev/null 2>&1; then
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

"$BUILD_DIR/test_mpx_core" "$VECTORS" "$ROOM_VECTORS" "$PARITY"

echo "Building ASan+UBSan console interface test runner with $CC..."
# shellcheck disable=SC2086
$CC $CFLAGS -fsanitize=address,undefined $INCLUDES \
  $SRCS "$PKG_DIR/tests/test_mpx_app.c" -lm \
  -o "$BUILD_DIR/test_mpx_app"

"$BUILD_DIR/test_mpx_app"

# shellcheck disable=SC2086
$CC $CFLAGS -fsanitize=address,undefined $INCLUDES \
  $SRCS "$PKG_DIR/tests/test_mpx_succession.c" -lm \
  -o "$BUILD_DIR/test_mpx_succession"

"$BUILD_DIR/test_mpx_succession" \
  "$ROOT_DIR/spec/conformance/succession.vectors.json"

# shellcheck disable=SC2086
$CC $CFLAGS -fsanitize=address,undefined $INCLUDES \
  $SRCS "$PKG_DIR/tests/test_mpx_standstill.c" -lm \
  -o "$BUILD_DIR/test_mpx_standstill"

"$BUILD_DIR/test_mpx_standstill" \
  "$ROOT_DIR/spec/conformance/standstill.vectors.json"

echo "Building ASan+UBSan test of odd answers with $CC..."
# shellcheck disable=SC2086
$CC $CFLAGS -fsanitize=address,undefined $INCLUDES \
  $SRCS "$PKG_DIR/tests/test_mpx_odd.c" -lm \
  -o "$BUILD_DIR/test_mpx_odd"

"$BUILD_DIR/test_mpx_odd"

echo "Building ASan+UBSan playback settings test with $CC..."
# shellcheck disable=SC2086
$CC $CFLAGS -fsanitize=address,undefined $INCLUDES \
  $SRCS "$PKG_DIR/tests/test_mpx_settings.c" -lm \
  -o "$BUILD_DIR/test_mpx_settings"

"$BUILD_DIR/test_mpx_settings" \
  "$ROOT_DIR/spec/conformance/playback-preferences.vectors.json" \
  "$ROOT_DIR/apps/web/src/client/languages.json"

echo "Building ASan+UBSan test of places the server does not know with $CC..."
# shellcheck disable=SC2086
$CC $CFLAGS -fsanitize=address,undefined $INCLUDES "$PKG_DIR/src/mpx_places.c" \
  "$PKG_DIR/tests/test_mpx_places.c" -o "$BUILD_DIR/test_mpx_places"

"$BUILD_DIR/test_mpx_places"

echo "Building ASan+UBSan sound stretching test with $CC..."
# shellcheck disable=SC2086
$CC $CFLAGS -fsanitize=address,undefined $INCLUDES "$PKG_DIR/src/mpx_stretch.c" \
  "$PKG_DIR/tests/test_mpx_stretch.c" -lm -o "$BUILD_DIR/test_mpx_stretch"

"$BUILD_DIR/test_mpx_stretch"

echo "Building TSan text drawing test with $CC..."
# shellcheck disable=SC2086
$CC $CFLAGS -fsanitize=thread -pthread $INCLUDES \
  $SRCS "$PKG_DIR/tests/test_text_threads.c" -lm \
  -o "$BUILD_DIR/test_text_threads"

"$BUILD_DIR/test_text_threads"

echo "Building ASan+UBSan Tear host at $PKG_DIR/build/mpx_tear_host..."
mkdir -p "$PKG_DIR/build"
# shellcheck disable=SC2086
$CC $CFLAGS -fsanitize=address,undefined $INCLUDES \
  $SRCS "$PKG_DIR/tests/mpx_tear_host.c" -lm -o "$PKG_DIR/build/mpx_tear_host"

echo "Building ASan+UBSan network and player test runner with $CC..."
# shellcheck disable=SC2086
$CC $CFLAGS -fsanitize=address,undefined $INCLUDES \
  $TLS_FLAGS $SRCS $TLS_SRC "$PKG_DIR/tests/test_mpx_net_player.c" $TLS_LIBS -lm \
  -o "$BUILD_DIR/test_mpx_net_player"

(
  cd "$BUILD_DIR"
  clip="$ROOT_DIR/packages/emulate/fixtures/clip0.mpegts"
  if [ -n "$TLS_SRC" ]; then
    dir=tls
    mkdir "$dir"
    openssl req -new -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes \
      -days 1 -subj /CN=TestCA -addext basicConstraints=critical,CA:TRUE \
      -keyout "$dir/ca.key" -out "$dir/ca.pem"
    openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes \
      -subj /CN=loopback -keyout "$dir/server.key" -out "$dir/server.csr"
    printf 'subjectAltName=IP:127.0.0.1\nextendedKeyUsage=serverAuth\n' > "$dir/ext"
    openssl x509 -req -in "$dir/server.csr" -CA "$dir/ca.pem" -CAkey "$dir/ca.key" \
      -days 1 -extfile "$dir/ext" -out "$dir/server.pem"
    ./test_mpx_net_player "$clip" "$dir/ca.pem" "$dir/server.pem" "$dir/server.key"
    echo "Testing non-POSIX embedded roots against a self-signed peer..."
    $CC $CFLAGS $INCLUDES $TLS_FLAGS $OBJS "$EMBEDDED_TLS_OBJ" \
      "$PKG_DIR/tests/test_mpx_net_player.c" $TLS_LIBS -lm -o test_embedded_tls
    openssl req -new -x509 -key "$dir/server.key" -days 1 -subj /CN=loopback \
      -addext subjectAltName=IP:127.0.0.1 -out "$dir/self.pem"
    # The explicit CA trusts this peer. The same HTTPS and WSS connections
    # must be rejected with the adapter's NULL, 0 default trust store.
    ./test_embedded_tls "$clip" "$dir/self.pem" "$dir/self.pem" "$dir/server.key"
  else
    ./test_mpx_net_player "$clip"
  fi
)

TMPDIR="$BUILD_DIR" sh "$SCRIPT_DIR/test-socket-targets.sh" "$CC"

echo ""
echo "Auditing all 12 console HAL implementations under strict C11 + zero-malloc..."
HAL_SRCS="
  $CONSOLES_DIR/gx-common/gx_hal.c
  $CONSOLES_DIR/ps2/ps2_hal.c
  $CONSOLES_DIR/ps2/ps2_card.c
  $CONSOLES_DIR/ps2/ps2_gs.c
  $CONSOLES_DIR/xbox/xbox_hal.c
  $CONSOLES_DIR/ps3/ps3_hal.c
  $CONSOLES_DIR/xbox360/xbox360_hal.c
  $CONSOLES_DIR/switch/switch_hal.c
  $CONSOLES_DIR/ps4/ps4_hal.c
  $CONSOLES_DIR/ps5/ps5_hal.c
  $CONSOLES_DIR/xbox-one/xbox_one_hal.c
  $CONSOLES_DIR/dreamcast/dreamcast_hal.c
  $CONSOLES_DIR/dreamcast/dreamcast_pvr.c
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
  -I$CONSOLES_DIR/dreamcast
  -I$CONSOLES_DIR/shared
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
  echo "Zero-malloc check (all 12 console HALs): PASS"
fi

# shellcheck disable=SC2086
$CC $CFLAGS -fsanitize=address,undefined -DMPX_HOST_CONTRACT_CHECK \
  $HAL_INCLUDES $SRCS $HAL_SRCS "$CONSOLES_DIR/host-sim/scenes.c" \
  "$PKG_DIR/tests/test_console_hals.c" -lm \
  -o "$BUILD_DIR/test_console_hals"

"$BUILD_DIR/test_console_hals"

CC="$CC" sh "$CONSOLES_DIR/ps2/scripts/test-host.sh"
# shellcheck disable=SC2086
$CC $CFLAGS -fsanitize=address,undefined "$CONSOLES_DIR/ps5/test_tiles.c" \
  -o "$BUILD_DIR/test_ps5_tiles"
"$BUILD_DIR/test_ps5_tiles"

CC="$CC" sh "$CONSOLES_DIR/shared/test-console-bands.sh"
CC="$CC" sh "$CONSOLES_DIR/shared/test-console-audio.sh"
CC="$CC" sh "$CONSOLES_DIR/xbox360/tests/test-host.sh"
if command -v pkg-config >/dev/null && pkg-config --exists libavcodec libavutil; then
  echo "Testing the FFmpeg decoders of the consoles that have one..."
  CC="$CC" sh "$CONSOLES_DIR/shared/test-console-codec.sh"
  CC="$CC" sh "$CONSOLES_DIR/dreamcast/scripts/test-host.sh"
  CC="$CC" sh "$CONSOLES_DIR/gx-common/test-gx.sh"
else
  echo "SKIP: FFmpeg unavailable"
fi

sh "$CONSOLES_DIR/scripts/test-scripts.sh"
