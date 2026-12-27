#!/bin/sh
# Host ASan/UBSan tests of the GameCube and Wii code: a room through the real
# frame loop, and the Wii's controllers. ../dreamcast/scripts/test-host.sh
# covers the decoder they share.
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
core=../../../packages/mpx-core
build_test() {
  name=$1
  shift
  ${CC:-clang} -std=c11 -g -O1 -Wall -Wextra -Werror -pedantic \
    -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
    -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$core/include" \
    -I../dreamcast "test_gx_$name.c" "$@" -o "$tmp/$name"
  "$tmp/$name"
}
build_test wii
sources=
for src in "$core"/src/*.c; do
  case "$src" in
  */mpx_tls_mbedtls.c) ;;
  *) sources="$sources $src" ;;
  esac
done
# shellcheck disable=SC2046,SC2086
build_test room gx_hal.c ../dreamcast/dreamcast_media.c $sources \
  $(pkg-config --cflags --libs libavcodec libavutil) -lm
