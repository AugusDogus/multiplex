#!/usr/bin/env sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
APP_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
ELF=${1:-"$APP_DIR/build/multiplex.elf"}
LOG=${2:-"$APP_DIR/build/pcsx2-smoke.log"}
PCSX2_BIN=${PCSX2_BIN:-pcsx2-qt}
TIMEOUT_SEC=${MULTIPLEX_PS2_EMULATOR_TIMEOUT:-30}

if [ ! -s "$ELF" ]; then
  echo "PS2 ELF missing: $ELF (build first with: make -C apps/consoles/ps2 podman-build)" >&2
  exit 1
fi

mkdir -p "$(dirname "$LOG")"
rm -f "$LOG"
env -u WAYLAND_DISPLAY QT_QPA_PLATFORM=xcb \
  timeout "$TIMEOUT_SEC" xvfb-run -a "$PCSX2_BIN" \
    -portable -nogui -fastboot -elf "$ELF" -logfile "$LOG" -earlyconsolelog || status=$?
status=${status:-0}
if [ "$status" -ne 0 ] && [ "$status" -ne 124 ]; then
  echo "PCSX2 exited with status $status (log: $LOG)" >&2
  exit "$status"
fi
grep -q "MPX_PERF" "$LOG" && echo "PCSX2 smoke PASS: MPX_PERF detected in $LOG"
