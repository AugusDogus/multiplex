#!/usr/bin/env sh
# Boots the Dreamcast build in Flycast against the local Plex emulator over
# HTTPS and WSS, with real Maple input. Everything graphical runs on private
# Xvfb displays inside the container, never on the host display.
#
#   trusted    1. ELF, empty VMU: PIN -> discovery -> Home -> Detail -> Player
#                 -> Watch Together, saving credentials to the VMU.
#              2. CDI, same VMU: Home without a PIN, then a revoked token must
#                 delete the VMU file and ask for a new PIN.
#   untrusted  ELF without the test CA: the same server must be refused.
#
# MPX_DC_CABLE picks the emulated video cable: 3 composite 480i (default), 0
# VGA 480p.
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
APP_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
OUT="$APP_DIR/build/smoke"
# pasta maps this documentation address (RFC 5737) to the host's loopback,
# where the emulator listens. Flycast's Broadband Adapter dials it.
HOST_ALIAS=192.0.2.2
URL="https://$HOST_ALIAS:32401"

if [ "${1:-}" != --in-container ]; then
  ROOT_DIR=$(CDPATH= cd -- "$APP_DIR/../../.." && pwd)
  LOCAL=https://127.0.0.1:32401
  TLS="$OUT/tls"
  emulator=
  cleanup() {
    [ -z "$emulator" ] || kill "$emulator" 2>/dev/null || true
  }
  trap cleanup EXIT HUP INT TERM
  if curl -ks -o /dev/null "$LOCAL/identity" ||
    curl -s -o /dev/null http://127.0.0.1:32401/identity; then
    echo "Port 32401 is already in use; stop that emulator first so this" \
      "test cannot disturb its state." >&2
    exit 1
  fi
  mkdir -p "$TLS"
  {
    openssl req -new -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes \
      -days 2 -subj '/CN=Multiplex Dreamcast smoke CA' \
      -addext basicConstraints=critical,CA:TRUE \
      -keyout "$TLS/ca.key" -out "$TLS/ca.pem"
    openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes \
      -subj /CN=emulator -keyout "$TLS/server.key" -out "$TLS/server.csr"
    printf 'subjectAltName=IP:%s,IP:127.0.0.1\nextendedKeyUsage=serverAuth\n' \
      "$HOST_ALIAS" >"$TLS/ext"
    openssl x509 -req -in "$TLS/server.csr" -CA "$TLS/ca.pem" \
      -CAkey "$TLS/ca.key" -days 2 -extfile "$TLS/ext" -out "$TLS/server.pem"
  } 2>"$TLS/openssl.log"
  sed 's/.*/"&\\n"/' "$TLS/ca.pem" >"$TLS/ca.h"
  bun "$SCRIPT_DIR/emulate-tls.ts" "$TLS/server.pem" "$TLS/server.key" "$OUT" \
    >"$OUT/emulate.log" 2>&1 &
  emulator=$!
  n=0
  until curl -fsS --cacert "$TLS/ca.pem" -o /dev/null "$LOCAL/identity" \
    2>/dev/null; do
    n=$((n + 1))
    if [ "$n" -ge 100 ] || ! kill -0 "$emulator" 2>/dev/null; then
      echo "The Plex emulator did not start (build/smoke/emulate.log)." >&2
      exit 1
    fi
    sleep 0.1
  done
  # --init: as PID 1, xvfb-run would never see Xvfb's ready signal.
  # --shm-size: Flycast maps console memory there, and two run at once.
  env -u DISPLAY -u WAYLAND_DISPLAY podman run --rm --init --timeout 180 \
    --shm-size 512m \
    --network "pasta:--map-host-loopback,$HOST_ALIAS" -e MPX_DC_CABLE \
    -v "$ROOT_DIR:/workspace:Z" multiplex-kos sh -ec '
      dc=$PWD/apps/consoles/dreamcast
      smoke=$dc/scripts/smoke-flycast-headless.sh
      auth=$1
      build() {
        make -j"$(nproc)" -C "$dc" MPX_DC_LOG=1 PLEX_AUTH_URL="$auth" "$@" \
          >/dev/null
      }
      build BUILD_DIR="$dc/build/smoke" \
        MPX_DC_EXTRA_CA_HEADER="$dc/build/smoke/tls/ca.h" all cdi
      build BUILD_DIR="$dc/build/smoke/untrusted" all
      # Fixed display numbers: two xvfb-run -a calls can pick the same one.
      run() {
        xvfb-run -n "$2" -s "-screen 0 1280x1024x24" sh "$smoke" \
          --in-container "$1"
      }
      run untrusted 98 &
      untrusted=$!
      run trusted 99
      wait "$untrusted"
    ' sh "$URL"
  exit
fi

MODE=$2
STATE=$(mktemp -d)
export XDG_CONFIG_HOME="$STATE/config" XDG_DATA_HOME="$STATE/data"
export LIBGL_ALWAYS_SOFTWARE=1 SDL_AUDIODRIVER=dummy
mkdir -p "$XDG_CONFIG_HOME/flycast" "$XDG_DATA_HOME/flycast"
flycast=
window=
LOG=
trap '[ -z "$flycast" ] || kill "$flycast" 2>/dev/null || true; rm -rf "$STATE"' EXIT

# boot <image> <log name>
boot() {
  LOG="$OUT/$2.log"
  flycast \
    -config "config:aica.Volume=0,config:Debug.SerialConsoleEnabled=yes,config:Dreamcast.Cable=${MPX_DC_CABLE:-3},network:Enable=yes,network:EmulateBBA=yes,config:rend.LinearInterpolation=no,window:width=1280,window:height=960" \
    "$1" >"$LOG" 2>&1 &
  flycast=$!
  # Seeding TLS takes a quarter second on a console and about ten here.
  wait_log 40 'MPX_NET ready=1 tls=1' 'DHCP lease and seeded TLS'
}

shutdown() {
  ! grep -Eiq 'unhandled exception|assertion|segmentation' "$LOG" ||
    fail 'guest or emulator fault'
  kill "$flycast" 2>/dev/null || true
  wait "$flycast" 2>/dev/null || true
  flycast=
}

fail() {
  echo "Dreamcast smoke FAIL ($MODE): $1" >&2
  grep -v MPX_PERF "$LOG" | tail -n 60 >&2
  exit 1
}

# wait_log <seconds> <pattern> <what>
wait_log() {
  tries=$(($1 * 10))
  until grep -Eq "$2" "$LOG"; do
    kill -0 "$flycast" 2>/dev/null || fail "Flycast exited before: $3"
    [ "$MODE" = untrusted ] || ! grep -q 'MPX_PLEX offline_demo' "$LOG" ||
      fail "the app fell back to the offline demo before: $3"
    tries=$((tries - 1))
    [ "$tries" -gt 0 ] || fail "timed out waiting for: $3"
    sleep 0.1
  done
}

find_window() {
  window=$(xdotool search --onlyvisible --name Flycast | tail -n 1)
  [ -n "$window" ] || fail 'no Flycast window'
}

shot() {
  import -window "$window" "$OUT/$1.png"
  colors=$(identify -format %k "$OUT/$1.png")
  [ "$colors" -gt 64 ] || fail "$1.png is blank ($colors colors)"
}

# pixel <image> <x> <y> <r> <g> <b>: checks one color, give or take a tenth.
pixel() {
  near=$(convert "$OUT/$1.png[1x1+$2+$3]" -format \
    "%[fx:abs(r-$4/255)<0.1&&abs(g-$5/255)<0.1&&abs(b-$6/255)<0.1]" info:)
  [ "$near" = 1 ] || fail "$1.png at $2,$3 is not rgb($4,$5,$6)"
}

press() {
  xdotool windowfocus "$window"
  xdotool keydown "$1"
  sleep 0.15
  xdotool keyup "$1"
  sleep 0.3
}

approve_pin() {
  curl -fsS --cacert "$OUT/tls/ca.pem" -X POST -o /dev/null \
    "$URL/emulate/pins/$1/approve" ||
    fail 'could not approve the PIN on the emulator'
}

if [ "$MODE" = untrusted ]; then
  boot "$OUT/untrusted/multiplex.elf" untrusted
  wait_log 40 'MPX_PLEX offline_demo' 'the certificate to be judged'
  # 13 is MPX_ERR_PROTOCOL, from a handshake that failed verification.
  grep -q 'MPX_PLEX pin_request=13' "$LOG" ||
    fail 'a server with an unknown CA was not refused'
  shutdown
  echo "Dreamcast smoke PASS (untrusted): unknown CA refused"
  exit
fi

rm -f "$OUT"/*.png "$OUT"/art-*.jpg
for size in 240x136 96x144; do
  convert -size "$size" plasma:tomato-steelblue -quality 85 "$OUT/art-$size.jpg"
done

boot "$OUT/multiplex.elf" flycast
wait_log 40 'MPX_PLEX pin_request=0' 'PIN request over HTTPS'
wait_log 40 'MPX_SCREEN id=0 link=1' 'PIN screen'
find_window
sleep 1
shot pin

approve_pin 1
wait_log 40 'MPX_PLEX discover=0' 'server discovery over HTTPS'
wait_log 40 'MPX_SCREEN id=1 link=2' 'live Home after PIN approval'
wait_log 10 'MPX_VMU save=0' 'credentials written to the VMU'
wait_log 60 'MPX_ART loaded=[1-9][0-9]* failed=0' 'JPEG artwork over HTTPS'
sleep 1
shot home

# Flycast keyboard defaults: X is Dreamcast A, C is B, D is Y.
press Right
press x
wait_log 20 'MPX_SCREEN id=2' 'Detail after pressing A'
sleep 1
shot detail
press x
wait_log 40 'MPX_MEDIA open=0' 'HLS open and MPEG-TS demux'
wait_log 20 'MPX_SCREEN id=3' 'Player screen'
wait_log 20 'MPX_DC_MEDIA .*decoded=[0-9]{2,} .*uploads=[0-9]{2,} size=160x90 .*aica_nonzero=[1-9]' \
  'decoded video on the PVR and audible PCM on the AICA'
shot player
sleep 1
shot player-later
# The fixture is a test pattern of color bars with a moving gradient and clock.
# The idle backdrop has none of these, and any plane or range mix-up shows here.
pixel player 424 400 255 0 255
pixel player 568 400 0 0 255
pixel player 712 400 255 255 0
pixel player 856 400 0 255 0
moved=$(compare -metric AE -extract 1152x640+64+160 "$OUT/player.png" \
  "$OUT/player-later.png" null: 2>&1 || true)
[ "${moved%%[!0-9]*}" -gt 1000 ] || fail "the video is a still image ($moved)"
grep -v 'video_errors=0 dropped=0 .*audio_errors=0 .*status=0' "$LOG" |
  grep MPX_DC_MEDIA && fail 'decoder errors on clean streams'

press d
wait_log 40 'MPX_SYNC connect=0' 'Watch Together over WSS'
wait_log 20 'MPX_SCREEN id=4' 'Watch Together room'
sleep 2
shot room
press c
wait_log 20 'MPX_SYNC close=0' 'clean SyncPlay close'
shutdown

boot "$OUT/multiplex.cdi" flycast-cdi
wait_log 20 'MPX_VMU load=0' 'credentials read back from the VMU'
wait_log 40 'MPX_SCREEN id=1 link=2' 'live Home without a PIN'
! grep -q 'MPX_PLEX pin_request' "$LOG" || fail 'the second boot asked for a PIN'
find_window
sleep 1
shot cdi

# Artwork requests block input, so let them finish.
wait_log 40 'MPX_ART loaded=[1-9]' 'artwork after the CDI boot'
curl -fsS --cacert "$OUT/tls/ca.pem" -X POST -o /dev/null "$URL/emulate/reset"
press x
press x
wait_log 40 'MPX_VMU delete=0' 'credentials removed after a 401'
wait_log 40 'MPX_PLEX pin_request=0' 'a new PIN'
shutdown

grep -hE 'MPX_(NET|DREAMCAST|DC_MEM|VMU|ART|MEDIA|SYNC)' "$OUT/flycast.log" \
  "$OUT/flycast-cdi.log" | tail -n 40
grep MPX_DC_MEDIA "$OUT/flycast.log" | tail -n 1
echo "Dreamcast smoke PASS (trusted): screenshots in $OUT"
