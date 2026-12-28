#!/usr/bin/env sh
# Host ASan/UBSan tests of the portable PS2 code.
set -eu
cd "$(dirname "$0")/.."
core=../../../packages/mpx-core
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {
  out=$1
  shift
  ${CC:-clang} -std=c11 -g -O2 -Wall -Wextra -Werror -pedantic \
    -fsanitize=address,undefined -fno-sanitize-recover=all -I. \
    -I"$core/include" "$@" -lm -o "$tmp/$out"
}
build card tests/test_card.c ps2_card.c "$core/src/mpx_console_io.c"
"$tmp/card"
set --
for src in "$core"/src/*.c; do
  case "$src" in
  */mpx_tls_mbedtls.c) ;;
  *) set -- "$@" "$src" ;;
  esac
done
build gs tests/test_gs.c ps2_gs.c ../dreamcast/dreamcast_pvr.c \
  ../host-sim/scenes.c "$@"
"$tmp/gs"
