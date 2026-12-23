#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
core=../../../packages/mpx-core
build_test() {
  name=$1
  shift
  ${CC:-clang} -std=c11 -g -O1 -Wall -Wextra -Werror -pedantic -DMPX_GX_DEBUG_STATS \
    -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
    -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$core/include" \
    "test_gx_$name.c" gx_media_codec.c gx_aac_faad.c gx_hal.c \
    "$core/src/mpx_player.c" "$core/src/mpx_hls.c" "$core/src/mpx_ts.c" "$@" \
    $(pkg-config --cflags --libs libavcodec libavutil faad2) -o "$tmp/$name"
}
room=
for src in "$core"/src/*.c; do
  case "$src" in
  */mpx_player.c | */mpx_hls.c | */mpx_ts.c | */mpx_tls_mbedtls.c) ;;
  *) room="$room $src" ;;
  esac
done
# shellcheck disable=SC2086
build_test room $room
"$tmp/room"
build_test codec
cd ../../../packages/emulate/fixtures
"$tmp/codec"
