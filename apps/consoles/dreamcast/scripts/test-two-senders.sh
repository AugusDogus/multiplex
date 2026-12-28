#!/usr/bin/env sh
# Two threads that send at once through the Broadband Adapter, in Flycast on a
# private display. Fails when the adapter is left with a frame it never sends,
# as it is without patches/kos-bba-transmit-lock.patch.
set -eu
ROOT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")/../../../.." && pwd)
OUT=apps/consoles/dreamcast/build/two-senders
mkdir -p "$ROOT_DIR/$OUT"
"${PODMAN:-podman}" run --rm --init --shm-size 512m \
  -v "$ROOT_DIR:/workspace" -w /workspace "${KOS_IMAGE:-multiplex-kos}" sh -ec '
    kos-cc -std=gnu11 -Wall -Wextra -Werror -O2 -o "$1/test.elf" \
      apps/consoles/dreamcast/tests/test_two_senders.c $KOS_LIBS
    export XDG_CONFIG_HOME=/tmp/config XDG_DATA_HOME=/tmp/data
    export LIBGL_ALWAYS_SOFTWARE=1 SDL_AUDIODRIVER=dummy
    mkdir -p "$XDG_CONFIG_HOME/flycast" "$XDG_DATA_HOME/flycast"
    timeout 80 xvfb-run -a flycast -config \
      "config:aica.Volume=0,config:Debug.SerialConsoleEnabled=yes,network:Enable=yes,network:EmulateBBA=yes" \
      "$1/test.elf" >"$1/log" 2>&1 &
    n=0
    until grep -Eq "MPX_TWO_SENDERS (PASS|FAIL)" "$1/log" || [ "$n" -ge 75 ]; do
      n=$((n + 1))
      sleep 1
    done
    grep MPX_TWO_SENDERS "$1/log" || tail -n 20 "$1/log"
    grep -q "MPX_TWO_SENDERS PASS" "$1/log"
  ' sh "$OUT"
