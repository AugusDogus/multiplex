#!/usr/bin/env sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
APP_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
ELF=${1:-"$APP_DIR/build/multiplex.elf"}
LOG=${2:-"$APP_DIR/build/rpcs3-smoke.log"}
RPCS3_BIN=${RPCS3_BIN:-rpcs3}
TIMEOUT_SEC=${MULTIPLEX_PS3_EMULATOR_TIMEOUT:-30}

if [ ! -s "$ELF" ]; then
  echo "PS3 ELF missing: $ELF (build first with: make -C apps/consoles/ps3 podman-build)" >&2
  exit 1
fi

mkdir -p "$(dirname "$LOG")"
timeout "$TIMEOUT_SEC" "$RPCS3_BIN" --no-gui --stdout "$ELF" > "$LOG" 2>&1 || status=$?
status=${status:-0}
if [ "$status" -ne 0 ] && [ "$status" -ne 124 ]; then
  echo "RPCS3 exited with status $status (log: $LOG)" >&2
  exit "$status"
fi
if ! grep -q "MPX_PERF" "$LOG"; then
  echo "RPCS3 smoke FAIL: the app printed no MPX_PERF line (log: $LOG)" >&2
  exit 1
fi
echo "RPCS3 smoke PASS: MPX_PERF detected in $LOG"
