#!/usr/bin/env sh
# Makes bars0.mpegts to bars3.mpegts from the emulator's own clips. All show the same
# picture, with a few muted patches added: 0 and 1 in the colors of SD, unsaid as
# in the originals, 2 and 3 in those of HD, and saying so. Needs ffmpeg.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
patches= y=3
for color in 285AC8 C8783C 5AA05A 808080 A03C8C; do
  patches="$patches,drawbox=x=2:y=$y:w=14:h=12:color=0x$color:t=fill"
  y=$((y + 14))
done
exact=flags=accurate_rnd+full_chroma_int
for i in 0 1 2 3; do
  matrix=bt601
  set --
  if [ "$i" -ge 2 ]; then
    matrix=bt709
    set -- -colorspace bt709 -color_primaries bt709 -color_trc bt709 -color_range tv
  fi
  ffmpeg -v error -y -copyts \
    -i "$here/../../../packages/emulate/fixtures/clip$i.mpegts" \
    -vf "scale=in_color_matrix=bt601:$exact,format=gbrp$patches,scale=out_color_matrix=$matrix:out_range=tv:$exact,format=yuv420p" \
    -c:v libx264 -preset slow -crf 16 -profile:v high -g 24 -bf 0 "$@" \
    -c:a copy -muxpreload 0 -muxdelay 0 -f mpegts "$here/bars$i.mpegts"
done
