#!/usr/bin/env sh
# Boots the Dreamcast ELF in Flycast against the local Plex emulator and walks
# PIN -> Home -> Detail -> Player with real Maple input. Everything graphical
# runs on a private Xvfb inside the container, never on the host display.
#
# MPX_DC_CABLE picks the emulated video cable: 3 composite 480i (default), 0
# VGA 480p.
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
APP_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)

if [ "${1:-}" != --in-container ]; then
  ROOT_DIR=$(CDPATH= cd -- "$APP_DIR/../../.." && pwd)
  # pasta maps this documentation address (RFC 5737) to the host's loopback,
  # where the emulator listens. Flycast's Broadband Adapter dials it.
  HOST_ALIAS=192.0.2.2
  URL="http://$HOST_ALIAS:32401"
  LOCAL=http://127.0.0.1:32401
  emulator=
  cleanup() {
    [ -z "$emulator" ] || kill "$emulator" 2>/dev/null || true
  }
  trap cleanup EXIT HUP INT TERM
  mkdir -p "$APP_DIR/build/smoke"
  if curl -fsS -o /dev/null "$LOCAL/identity" 2>/dev/null; then
    echo "Port 32401 is already in use; stop that emulator first so this" \
      "test cannot disturb its state." >&2
    exit 1
  fi
  bun "$ROOT_DIR/packages/emulate/src/main.ts" \
    >"$APP_DIR/build/smoke/emulate.log" 2>&1 &
  emulator=$!
  n=0
  until curl -fsS -o /dev/null "$LOCAL/identity" 2>/dev/null; do
    n=$((n + 1))
    if [ "$n" -ge 100 ] || ! kill -0 "$emulator" 2>/dev/null; then
      echo "The Plex emulator did not start (build/smoke/emulate.log)." >&2
      exit 1
    fi
    sleep 0.1
  done
  # --init: as PID 1, xvfb-run would never see Xvfb's ready signal.
  env -u DISPLAY -u WAYLAND_DISPLAY podman run --rm --init --timeout 300 \
    --network "pasta:--map-host-loopback,$HOST_ALIAS" -e MPX_DC_CABLE \
    -v "$ROOT_DIR:/workspace:Z" multiplex-kos sh -ec '
      make -j"$(nproc)" -C apps/consoles/dreamcast BUILD_DIR="$PWD/apps/consoles/dreamcast/build/smoke" \
        PLEX_SERVER_URL="$1" PLEX_AUTH_URL="$1" >/dev/null
      exec xvfb-run -a -s "-screen 0 1280x1024x24" \
        sh apps/consoles/dreamcast/scripts/smoke-flycast-headless.sh --in-container "$1"
    ' sh "$URL"
  exit
fi

URL=$2
OUT="$APP_DIR/build/smoke"
LOG="$OUT/flycast.log"
export XDG_CONFIG_HOME=/tmp/flycast/config XDG_DATA_HOME=/tmp/flycast/data
export LIBGL_ALWAYS_SOFTWARE=1 SDL_AUDIODRIVER=dummy
mkdir -p "$XDG_CONFIG_HOME/flycast" "$XDG_DATA_HOME/flycast"
rm -f "$OUT"/*.png

/opt/flycast/AppRun \
  -config "config:aica.Volume=0,config:Debug.SerialConsoleEnabled=yes,config:Dreamcast.Cable=${MPX_DC_CABLE:-3},network:Enable=yes,network:EmulateBBA=yes,config:rend.LinearInterpolation=no,window:width=1280,window:height=960" \
  "$OUT/multiplex.elf" >"$LOG" 2>&1 &
flycast=$!
trap 'kill "$flycast" 2>/dev/null || true' EXIT

fail() {
  echo "Dreamcast smoke FAIL: $1" >&2
  grep -v MPX_PERF "$LOG" | tail -n 60 >&2
  exit 1
}

# wait_log <seconds> <pattern> <what>
wait_log() {
  tries=$(($1 * 10))
  until grep -Eq "$2" "$LOG"; do
    kill -0 "$flycast" 2>/dev/null || fail "Flycast exited before: $3"
    ! grep -q 'MPX_PLEX offline_demo' "$LOG" ||
      fail "the app fell back to the offline demo before: $3"
    tries=$((tries - 1))
    [ "$tries" -gt 0 ] || fail "timed out waiting for: $3"
    sleep 0.1
  done
}

shot() {
  import -window "$window" "$OUT/$1.png"
  colors=$(identify -format %k "$OUT/$1.png")
  [ "$colors" -gt 64 ] || fail "$1.png is blank ($colors colors)"
}

press() {
  xdotool windowfocus "$window"
  xdotool keydown "$1"
  sleep 0.15
  xdotool keyup "$1"
  sleep 0.3
}

wait_log 40 'MPX_NET ready=1' 'DHCP lease on the Broadband Adapter'
wait_log 40 'MPX_PLEX pin_request=0' 'PIN request over HTTP'
wait_log 40 'MPX_SCREEN id=0 link=1' 'PIN screen'
window=$(xdotool search --onlyvisible --name Flycast | tail -n 1)
[ -n "$window" ] || fail 'no Flycast window'
sleep 1
shot pin

curl -fsS -X POST -o /dev/null "$URL/emulate/pins/1/approve" ||
  fail 'could not approve the PIN on the emulator'
wait_log 40 'MPX_SCREEN id=1 link=2' 'live Home after PIN approval'
# The emulator serves SVG artwork, so every tile keeps its placeholder.
wait_log 30 'MPX_ART loaded=' 'finished artwork pass'
sleep 1
shot home

# Flycast keyboard defaults: X is Dreamcast A, C is B.
press Right
press x
wait_log 20 'MPX_SCREEN id=2' 'Detail after pressing A'
sleep 1
shot detail
press x
wait_log 40 'MPX_MEDIA open=0' 'HLS open and MPEG-TS demux'
wait_log 20 'MPX_SCREEN id=3' 'Player screen'
sleep 2
shot player
press c
wait_log 20 'MPX_MEDIA stop=0 timeline=0 close=0' 'clean transcode stop'

! grep -Eiq 'unhandled exception|assertion|segmentation' "$LOG" ||
  fail 'guest or emulator fault'
grep -E 'MPX_(NET|DREAMCAST|SCREEN|ART|MEDIA)|MPX_PERF' "$LOG" | tail -n 25
echo "Dreamcast smoke PASS: screenshots in $OUT"
