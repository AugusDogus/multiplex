#!/usr/bin/env sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
APP_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
EBOOT=${1:-"$APP_DIR/build/eboot.bin"}
LOG=${2:-"$APP_DIR/build/shadps4-smoke.log"}
SHADPS4_BIN=${SHADPS4_BIN:-shadps4}
TIMEOUT_SEC=${MULTIPLEX_PS4_EMULATOR_TIMEOUT:-30}

if [ ! -s "$EBOOT" ]; then
  echo "PS4 eboot.bin missing: $EBOOT (build first with: make -C apps/consoles/ps4 podman-build)" >&2
  exit 1
fi

mkdir -p "$(dirname "$LOG")"
timeout "$TIMEOUT_SEC" "$SHADPS4_BIN" "$EBOOT" > "$LOG" 2>&1 || status=$?
status=${status:-0}
if [ "$status" -ne 0 ] && [ "$status" -ne 124 ]; then
  echo "shadPS4 exited with status $status (log: $LOG)" >&2
  exit "$status"
fi
if ! grep -q "MPX_PERF" "$LOG"; then
  echo "shadPS4 smoke FAIL: the app printed no MPX_PERF line (log: $LOG)" >&2
  exit 1
fi
echo "shadPS4 smoke PASS: MPX_PERF detected in $LOG"
