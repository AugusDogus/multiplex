#!/usr/bin/env sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
APP_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
NRO=${1:-"$APP_DIR/build/multiplex.nro"}
LOG=${2:-"$APP_DIR/build/ryujinx-smoke.log"}
RYUJINX_BIN=${RYUJINX_BIN:-Ryujinx}
TIMEOUT_SEC=${MULTIPLEX_SWITCH_EMULATOR_TIMEOUT:-60}

if [ ! -s "$NRO" ]; then
  echo "Switch NRO missing: $NRO (build first with: make -C apps/consoles/switch podman-build)" >&2
  exit 1
fi

mkdir -p "$(dirname "$LOG")"
# Homebrew needs no keys and no firmware. The default memory mode makes tens of
# thousands of mappings, which .NET then reads for most of a minute.
timeout "$TIMEOUT_SEC" "$RYUJINX_BIN" --no-gui \
  --memory-manager-mode SoftwarePageTable --enable-internet-connection \
  --enable-keyboard "$NRO" > "$LOG" 2>&1 || status=$?
status=${status:-0}
if [ "$status" -ne 0 ] && [ "$status" -ne 124 ]; then
  echo "Ryujinx exited with status $status (log: $LOG)" >&2
  exit "$status"
fi
if ! grep -q "MPX_PERF" "$LOG"; then
  echo "Ryujinx smoke FAIL: the app printed no MPX_PERF line (log: $LOG)" >&2
  exit 1
fi
echo "Ryujinx smoke PASS: MPX_PERF detected in $LOG"
