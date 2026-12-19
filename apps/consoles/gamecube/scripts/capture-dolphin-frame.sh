#!/bin/sh
# Requires Dolphin (Qt), Xvfb, xauth and ImageMagick. No user config is changed.
set -eu
app=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
dol="$app/build/multiplex-gc.dol"
out=${1:-/tmp/dolphin-gc-live.png}
if [ ! -s "$dol" ]; then
  echo "Build the GameCube DOL first with make -C apps/consoles/gamecube podman-build" >&2
  exit 1
fi
user=$(mktemp -d)
trap 'rm -rf "$user"' EXIT
mkdir -p "$user/Config"
cat > "$user/Config/Dolphin.ini" <<'INI'
[Core]
FallbackRegion = 1
[Movie]
DumpFrames = True
[Interface]
ConfirmStop = False
OnScreenDisplayMessages = False
[Analytics]
Enabled = False
PermissionAsked = True
[DSP]
Backend = No Audio Output
INI
cat > "$user/Config/GFX.ini" <<'INI'
[Settings]
DumpFramesAsImages = True
DumpFramesSilent = True
FrameDumpsResolutionType = 2
INI

# Use NTSC-U and raw XFB dumps. Wait for the next frame so the PNG is closed.
export QT_QPA_PLATFORM=xcb LIBGL_ALWAYS_SOFTWARE=1
if ! xvfb-run -a sh -eu -c '
  dolphin-emu -b -v OGL -u "$1" -e "$2" &
  pid=$!
  stop_dolphin() {
    kill -TERM "$pid" 2>/dev/null || return 0
    for n in $(seq 1 20); do
      kill -0 "$pid" 2>/dev/null || break
      sleep 0.1
    done
    kill -KILL "$pid" 2>/dev/null || true
    wait "$pid" || true
  }
  trap stop_dolphin EXIT
  for i in $(seq 1 300); do
    kill -0 "$pid" || exit 1
    [ -s "$1/Dump/Frames/framedump_31.png" ] && exit 0
    sleep 0.1
  done
  exit 1
' sh "$user" "$dol" > "$user/log" 2>&1; then
  cat "$user/log" >&2
  echo "Dolphin did not finish dumping the Home frame." >&2
  exit 1
fi
frame="$user/Dump/Frames/framedump_30.png"
if [ "$(magick identify -format '%m %wx%h' "$frame")" != "PNG 640x480" ] ||
   [ "$(magick "$frame" -format '%k' info:)" -lt 256 ]; then
  echo "Expected a nonblank 640x480 Dolphin PNG. Check the video backend and region." >&2
  exit 1
fi
cp "$frame" "$out"
magick identify "$out"
