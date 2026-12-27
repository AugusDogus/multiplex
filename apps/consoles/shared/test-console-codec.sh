#!/usr/bin/env sh
# Host ASan/UBSan test of the shared decoder, with the system FFmpeg and the
# emulator's HLS fixtures.
set -eu
cd "$(dirname "$0")"
root=$(cd ../../.. && pwd)
core=$root/packages/mpx-core
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# shellcheck disable=SC2046
${CC:-clang} -std=c11 -g -O1 -Wall -Wextra -Werror -pedantic \
  -fsanitize=address,undefined -fno-sanitize-recover=all \
  -I"$core/include" test_console_codec.c mpx_console_codec.c \
  "$core/src/mpx_player.c" "$core/src/mpx_hls.c" "$core/src/mpx_ts.c" \
  "$core/src/mpx_drawlist.c" "$core/src/mpx_cjk.c" "$core/src/mpx_fb_render.c" \
  "$core/src/mpx_fb_prims.c" \
  "$core/src/mpx_console_io.c" "$core/src/mpx_sock_hal.c" "$core/src/mpx_http.c" "$core/src/mpx_ws.c" \
  $(pkg-config --cflags --libs libavcodec libavutil) -lm -o "$tmp/codec"
cd "$root/packages/emulate/fixtures"
"$tmp/codec"
