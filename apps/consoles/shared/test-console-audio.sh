#!/usr/bin/env sh
# Host ASan/UBSan test of how consoles take sound from the queue.
set -eu
cd "$(dirname "$0")"
core=$(cd ../../../packages/mpx-core && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
${CC:-clang} -std=c11 -g -O2 -Wall -Wextra -Werror -pedantic \
  -fsanitize=address,undefined -fno-sanitize-recover=all \
  -I"$core/include" test_console_audio.c "$core/src/mpx_console_io.c" \
  "$core/src/mpx_stretch.c" -lm \
  -o "$tmp/audio"
"$tmp/audio"
