#!/usr/bin/env sh
# Host ASan/UBSan tests of the portable Dreamcast code. Decoding uses the
# system FFmpeg and the emulator's HLS fixtures.
set -eu
cd "$(dirname "$0")/.."
root=$(cd ../../.. && pwd)
core=$root/packages/mpx-core
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {
  out=$1
  shift
  ${CC:-clang} -std=c11 -g -O1 -Wall -Wextra -Werror -pedantic \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I. -I../shared -I"$core/include" "$@" -lm -o "$tmp/$out"
}
build platform tests/test_platform.c dreamcast_vmu.c dreamcast_pvr.c \
  "$core/src/mpx_console_io.c" "$core/src/mpx_drawlist.c" "$core/src/mpx_cjk.c" \
  "$core/src/mpx_fb_render.c" "$core/src/mpx_fb_prims.c"
"$tmp/platform"
# shellcheck disable=SC2046
build media tests/test_media.c ../shared/mpx_media_decoder.c "$core/src/mpx_player.c" "$core/src/mpx_stretch.c" \
  "$core/src/mpx_hls.c" "$core/src/mpx_ts.c" "$core/src/mpx_console_io.c" \
  $(pkg-config --cflags --libs libavcodec libavutil)
film=$PWD/tests/film.mpegts
cd "$root/packages/emulate/fixtures"
"$tmp/media" "$film"
