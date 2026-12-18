#!/usr/bin/env sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
APP_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
ELF=${1:-"$APP_DIR/build/multiplex-ps3.elf"}
RPCS3_BIN=${RPCS3_BIN:-rpcs3}
TIMEOUT_SEC=${MULTIPLEX_PS3_EMULATOR_TIMEOUT:-30}

if [ ! -s "$ELF" ]; then
  echo "PS3 ELF missing: $ELF (build first with: make -C apps/consoles/ps3 podman-build)" >&2
  exit 1
fi

timeout "$TIMEOUT_SEC" "$RPCS3_BIN" --no-gui "$ELF" || status=$?
status=${status:-0}
if [ "$status" -ne 0 ] && [ "$status" -ne 124 ]; then
  exit "$status"
fi
