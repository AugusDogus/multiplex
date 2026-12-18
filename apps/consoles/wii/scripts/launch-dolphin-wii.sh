#!/usr/bin/env sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
APP_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
DOL=${1:-"$APP_DIR/build/boot.dol"}
USER_DIR="$APP_DIR/build/dolphin-wii-user"

if [ ! -s "$DOL" ]; then
  echo "Wii boot.dol missing: $DOL (build first with: make -C apps/consoles/wii podman-build)" >&2
  exit 1
fi

mkdir -p "$USER_DIR/Config"
cp "$APP_DIR/dolphin/Dolphin.wii.ini" "$USER_DIR/Config/Dolphin.ini"

DOLPHIN_BIN=${DOLPHIN_BIN:-dolphin-emu-nogui}
exec "$DOLPHIN_BIN" -u "$USER_DIR" -e "$DOL"
