#!/usr/bin/env sh
# Host ASan/UBSan test of band drawing.
set -eu
cd "$(dirname "$0")"
core=$(cd ../../../packages/mpx-core && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
set --
for src in "$core"/src/*.c; do
  case "$src" in
  */mpx_tls_mbedtls.c) ;;
  *) set -- "$@" "$src" ;;
  esac
done
${CC:-clang} -std=c11 -g -O2 -Wall -Wextra -Werror -pedantic \
  -fsanitize=address,undefined -fno-sanitize-recover=all \
  -I"$core/include" test_console_bands.c "$@" -lm -o "$tmp/bands"
"$tmp/bands"
