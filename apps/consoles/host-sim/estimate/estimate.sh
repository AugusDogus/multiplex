#!/bin/sh
# Estimates how long one core of a console takes to draw a frame:
#
#   podman build -t mpx-estimate apps/consoles/host-sim/estimate
#   podman run --rm -v "$PWD":/w:ro mpx-estimate \
#     sh /w/apps/consoles/host-sim/estimate/estimate.sh switch [case]
#
# These are ESTIMATES, not measurements. The bench is compiled for the console's
# kind of CPU and run in QEMU, which counts the real instructions. How fast the
# CPU gets through them, and what its memory costs, are the assumptions below.
# Expect the truth within a factor of two, either way.
set -eu

# cpi: cycles per instruction when nothing misses a cache. An in-order CPU waits
# for each result, so it is well above the one or half its makers quote.
# l2cycles, mem: what a miss costs. stream: the same for the next line of a run,
# on a CPU whose hardware fetches ahead. Without that it equals mem.
case ${1:?name a console} in
switch) # Cortex-A57, 1.02 GHz, 3-wide, out of order
  gcc=aarch64-linux-gnu-gcc qemu="aarch64 -cpu cortex-a57" tier=3
  flags="-march=armv8-a+crc+crypto -mtune=cortex-a57"
  cpu=mhz=1020,line=64,l1=32/2,l2=2048/16,cpi=0.7,l2cycles=12,mem=150,stream=25
  ;;
ps2) # R5900, 295 MHz, 2-wide, in order, no second cache
  gcc=mips64el-linux-gnuabi64-gcc qemu=mips64el tier=4 flags=
  cpu=mhz=295,line=64,l1=8/2,l2=0/0,cpi=1.3,l2cycles=0,mem=40,stream=40
  ;;
ps3) # Cell PPU, 3.2 GHz, 2-wide, in order
  gcc=powerpc64-linux-gnu-gcc qemu="ppc64 -cpu power8" tier=3
  flags="-mcpu=cell -maltivec"
  cpu=mhz=3200,line=128,l1=32/4,l2=512/8,cpi=2,l2cycles=30,mem=400,stream=400
  ;;
xbox360) # Xenon, 3.2 GHz, 2-wide, in order. Its programs have 32-bit pointers.
  gcc=powerpc64-linux-gnu-gcc qemu="ppc64 -cpu power8" tier=3
  flags="-mcpu=cell -maltivec"
  cpu=mhz=3200,line=128,l1=32/4,l2=1024/8,cpi=2,l2cycles=39,mem=550,stream=550
  ;;
xbox) # Pentium III, 733 MHz, 3-wide, out of order
  gcc=i686-linux-gnu-gcc qemu=i386 tier=4
  flags="-march=pentium3 -mno-sse2 -mfpmath=387"
  cpu=mhz=733,line=32,l1=16/4,l2=128/8,cpi=0.9,l2cycles=7,mem=90,stream=90
  ;;
ps4) # Jaguar, 1.6 GHz, 2-wide, out of order. An Xbox One's runs at 1.75 GHz.
  gcc=x86_64-linux-gnu-gcc qemu=x86_64 tier=2 flags=-mtune=btver2
  cpu=mhz=1600,line=64,l1=32/8,l2=2048/16,cpi=0.8,l2cycles=22,mem=220,stream=35
  ;;
ps5) # Zen 2, 3.5 GHz, out of order. l2 also stands for its share of the third.
  gcc=x86_64-linux-gnu-gcc qemu=x86_64 tier=2 flags=-mtune=znver2
  cpu=mhz=3500,line=64,l1=32/8,l2=4096/16,cpi=0.4,l2cycles=12,mem=350,stream=40
  ;;
*)
  echo "no figures for $1" >&2
  exit 2
  ;;
esac

here=$(cd "$(dirname "$0")/.." && pwd)
core=$here/../../../packages/mpx-core
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
gcc -O2 -shared -fPIC -I/opt/qemu $(pkg-config --cflags glib-2.0) \
  "$here/estimate/qemu_cost.c" -o "$out/cost.so"
# shellcheck disable=SC2086
$gcc -std=c11 -O2 -static $flags -DBENCH_ESTIMATE -D_DEFAULT_SOURCE \
  -I"$core/include" "$here/bench.c" "$here/scenes.c" "$core"/src/*.c \
  -lm -o "$out/bench" 2>"$out/log" || { cat "$out/log" >&2; exit 1; }
echo "$1, one core, ESTIMATED"
# shellcheck disable=SC2086
BENCH_ANSWER=$out/answer /opt/qemu/qemu-$qemu \
  -plugin "$out/cost.so,answer=$out/answer,$cpu" "$out/bench" $tier ${2:+"$2"}
