#!/usr/bin/env sh
# Host ASan/UBSan tests of the portable PS2 code.
set -eu
cd "$(dirname "$0")/.."
core=../../../packages/mpx-core
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
${CC:-clang} -std=c11 -g -O1 -Wall -Wextra -Werror -pedantic \
  -fsanitize=address,undefined -fno-sanitize-recover=all -I. \
  -I"$core/include" tests/test_card.c ps2_card.c "$core/src/mpx_console_io.c" \
  -o "$tmp/card"
"$tmp/card"
