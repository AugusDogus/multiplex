#!/usr/bin/env sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
APP_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
ISO=${1:-"$APP_DIR/Multiplex.iso"}
LOG=${2:-"$APP_DIR/build/xemu-smoke.log"}
XEMU_BIN=${XEMU_BIN:-xemu}
TIMEOUT_SEC=${MULTIPLEX_XBOX_EMULATOR_TIMEOUT:-60}

: "${XEMU_MCPX_PATH:?Set XEMU_MCPX_PATH to your legal MCPX 1.0 ROM dump.}"
: "${XEMU_BIOS_PATH:?Set XEMU_BIOS_PATH to your legal Xbox debug/modded BIOS dump.}"
: "${XEMU_HDD_PATH:?Set XEMU_HDD_PATH to your xemu qcow2 HDD image.}"

if [ ! -s "$ISO" ]; then
  echo "Xbox XISO missing: $ISO (build first with: make -C apps/consoles/xbox podman-build)" >&2
  exit 1
fi

mkdir -p "$(dirname "$LOG")"
rm -f "$LOG"
# xemu takes these from its settings file only.
CONFIG=$(mktemp "${TMPDIR:-/tmp}/xemu.XXXXXX")
trap 'rm -f "$CONFIG"' EXIT
cat > "$CONFIG" <<EOF
[general]
show_welcome = false
skip_boot_anim = true
[sys.files]
bootrom_path = '$XEMU_MCPX_PATH'
flashrom_path = '$XEMU_BIOS_PATH'
hdd_path = '$XEMU_HDD_PATH'
EOF
# The kernel's debug port is the serial line of a chip xemu leaves out.
timeout "$TIMEOUT_SEC" xvfb-run -a "$XEMU_BIN" \
  -config_path "$CONFIG" -dvd_path "$ISO" \
  -device lpc47m157 -serial "file:$LOG" || status=$?
status=${status:-0}
if [ "$status" -ne 0 ] && [ "$status" -ne 124 ]; then
  echo "xemu exited with status $status (log: $LOG)" >&2
  exit "$status"
fi
grep -q "MPX_PERF" "$LOG" && echo "xemu smoke PASS: MPX_PERF detected in $LOG"
