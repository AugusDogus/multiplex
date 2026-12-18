#!/usr/bin/env sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
APP_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
NRO=${1:-"$APP_DIR/build/multiplex-switch.nro"}
RYUJINX_BIN=${RYUJINX_BIN:-Ryujinx}
TIMEOUT_SEC=${MULTIPLEX_SWITCH_EMULATOR_TIMEOUT:-30}

if [ ! -s "$NRO" ]; then
  echo "Switch NRO missing: $NRO (build first with: make -C apps/consoles/switch podman-build)" >&2
  exit 1
fi

timeout "$TIMEOUT_SEC" "$RYUJINX_BIN" "$NRO" || status=$?
status=${status:-0}
if [ "$status" -ne 0 ] && [ "$status" -ne 124 ]; then
  exit "$status"
fi
