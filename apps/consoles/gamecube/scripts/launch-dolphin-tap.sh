#!/usr/bin/env sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
APP_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
DOL=${1:-"$APP_DIR/build/multiplex-gamecube.dol"}
USER_DIR="$APP_DIR/build/dolphin-user"

if [ ! -s "$DOL" ]; then
  echo "GameCube DOL missing: $DOL (build first with: make -C apps/consoles/gamecube podman-build)" >&2
  exit 1
fi

mkdir -p "$USER_DIR/Config"
cp "$APP_DIR/dolphin/Dolphin.tap.ini" "$USER_DIR/Config/Dolphin.ini"
cp "$APP_DIR/dolphin/GFX.ini" "$USER_DIR/Config/GFX.ini"

DOLPHIN_BIN=${DOLPHIN_BIN:-dolphin-emu-nogui}
exec "$DOLPHIN_BIN" -u "$USER_DIR" -e "$DOL"
