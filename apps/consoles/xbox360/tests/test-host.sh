#!/usr/bin/env sh
# Host ASan/UBSan test of the socket layer, with fake_lwip.h for libxenon.
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/lwip" "$tmp/network"
for header in lwip/tcp.h lwip/udp.h network/network.h; do
  echo '#include "fake_lwip.h"' > "$tmp/$header"
done
${CC:-clang} -std=c11 -D_POSIX_C_SOURCE=200809L -g -O1 -Wall -Wextra -Werror \
  -pedantic -Wno-builtin-macro-redefined -Wno-reserved-macro-identifier \
  -fsanitize=address,undefined -fno-sanitize-recover=all -I"$tmp" -I. \
  test_sockets.c ../x360_sockets.c -o "$tmp/sockets"
"$tmp/sockets"
