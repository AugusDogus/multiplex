#!/usr/bin/env sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
APP_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
EBOOT=${1:-"$APP_DIR/build/eboot.bin"}
SHADPS4_BIN=${SHADPS4_BIN:-shadps4}
TIMEOUT_SEC=${MULTIPLEX_PS4_EMULATOR_TIMEOUT:-30}

if [ ! -s "$EBOOT" ]; then
  echo "PS4 eboot.bin missing: $EBOOT (build first with: make -C apps/consoles/ps4 podman-build)" >&2
  exit 1
fi

timeout "$TIMEOUT_SEC" "$SHADPS4_BIN" "$EBOOT" || status=$?
status=${status:-0}
if [ "$status" -ne 0 ] && [ "$status" -ne 124 ]; then
  exit "$status"
fi
