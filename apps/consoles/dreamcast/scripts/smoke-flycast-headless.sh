#!/usr/bin/env sh
# Boots the Dreamcast build in Flycast against the local Plex emulator over
# HTTPS and WSS, with real Maple input. Everything graphical runs on private
# Xvfb displays inside the container, never on the host display.
#
#   trusted    1. ELF, empty VMU: sign in, play a title, Watch Together, a
#                 channel (smoke.sh has the steps).
#              2. CDI, same VMU: Home without a code. Then a refused sign-in
#                 must delete the VMU file and ask for a new code.
#   untrusted  ELF without the test CA: the same server must be refused.
#
# Usage: smoke-flycast-headless.sh [build|run|gallery]
# MPX_LEAVE_TIMES=20 opens and leaves a title and a channel that often instead.
# MPX_LONG_MINUTES=20 plays a film that long instead, or with MPX_LONG_OF=channel
# a channel. gallery draws host-sim's reference scenes to build/gallery/scene-*.png.
# MPX_DC_CABLE picks the emulated video cable: 3 composite 480i (default), 0
# VGA 480p.
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
APP_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
SMOKE_DIR=$(CDPATH= cd -- "$APP_DIR/../smoke" && pwd)
OUT="$APP_DIR/build/smoke"
. "$SMOKE_DIR/smoke.sh"
STEP=${1:-all}

if [ -n "${MPX_LONG_MINUTES:-}" ]; then
  OUT="$APP_DIR/build/long"
elif [ "$STEP" = gallery ]; then
  OUT="$APP_DIR/build/gallery"
elif [ "$STEP" = --in-container ] && [ "$2" = gallery ]; then
  OUT="$APP_DIR/build/gallery"
fi

if [ "$STEP" != --in-container ]; then
  ROOT_DIR=$(CDPATH= cd -- "$APP_DIR/../../.." && pwd)
  IMAGE=${KOS_IMAGE:-multiplex-kos}
  if [ "$STEP" = gallery ]; then
    mkdir -p "$OUT"
    "$PODMAN" run --rm -v "$ROOT_DIR:/workspace" "$IMAGE" make -j4 \
      -C apps/consoles/dreamcast MPX_DC_LOG=1 GALLERY=1 \
      BUILD_DIR=/workspace/apps/consoles/dreamcast/build/gallery all \
      >"$OUT/build.log" 2>&1 || {
      tail -n 40 "$OUT/build.log" >&2
      exit 1
    }
    emulated "$IMAGE" xvfb-run -n 99 -s "-screen 0 1280x1024x24" \
      sh /workspace/apps/consoles/dreamcast/scripts/smoke-flycast-headless.sh \
      --in-container gallery
    exit
  fi
  if [ "$STEP" != run ]; then
    mkdir -p "$OUT/untrusted"
    certificates "$OUT"
    "$PODMAN" run --rm -v "$ROOT_DIR:/workspace" "$IMAGE" sh -ec '
      dc=$PWD/apps/consoles/dreamcast
      out=/workspace$2
      make -j4 -C "$dc" MPX_DC_LOG=1 PLEX_AUTH_URL="$1" \
        BUILD_DIR="$out" \
        MPX_DC_EXTRA_CA_HEADER="$out/tls/ca.h" all cdi
      # Only the trust roots differ.
      cp -p "$out"/*.o "$out"/*.d "$out/untrusted/"
      rm -f "$out/untrusted/dreamcast_tls.o"
      make -j4 -C "$dc" MPX_DC_LOG=1 PLEX_AUTH_URL="$1" \
        BUILD_DIR="$out/untrusted" all
    ' sh "$URL" "${OUT#"$ROOT_DIR"}" >"$OUT/build.log" 2>&1 || {
      tail -n 40 "$OUT/build.log" >&2
      exit 1
    }
    [ "$STEP" != build ] || exit 0
  fi
  [ -z "${MPX_LONG_MINUTES:-}" ] || film "$OUT" 256x144 300
  serve "$OUT"
  emulated -e MPX_DC_CABLE "$IMAGE" sh -ec '
      smoke=$PWD/apps/consoles/dreamcast/scripts/smoke-flycast-headless.sh
      # Fixed display numbers: two xvfb-run -a calls can pick the same one.
      run() {
        xvfb-run -n "$2" -s "-screen 0 1280x1024x24" sh "$smoke" \
          --in-container "$1"
      }
      [ -n "$MPX_LONG_MINUTES" ] || run untrusted 98 &
      untrusted=$!
      run trusted 99
      wait "$untrusted"
    ' || {
    status=$?
    threads "$OUT/multiplex.elf" "$OUT/first.log"
    exit "$status"
  }
  exit
fi

MODE=$2
NAME="Dreamcast ($MODE)" CONVERT=convert IDENTIFY=identify COMPARE=compare PLAY=play
STATE=$(mktemp -d)
export XDG_CONFIG_HOME="$STATE/config" XDG_DATA_HOME="$STATE/data"
export LIBGL_ALWAYS_SOFTWARE=1 SDL_AUDIODRIVER=dummy
mkdir -p "$XDG_CONFIG_HOME/flycast" "$XDG_DATA_HOME/flycast"
guest=
window=
trap '[ -z "$guest" ] || kill "$guest" 2>/dev/null || true; rm -rf "$STATE"' EXIT

# The first start is the ELF, the second the disc.
boot() {
  LOG="$OUT/$1.log"
  case $1 in
    second) image=$OUT/multiplex.cdi ;;
    untrusted) image=$OUT/untrusted/multiplex.elf ;;
    *) image=$OUT/multiplex.elf ;;
  esac
  : >"$LOG"
  seen=0
  flycast \
    -config "config:aica.Volume=0,config:Debug.SerialConsoleEnabled=yes,config:Dreamcast.Cable=${MPX_DC_CABLE:-3},network:Enable=yes,network:EmulateBBA=yes,config:rend.LinearInterpolation=no,window:width=1280,window:height=960" \
    "$image" >"$LOG" 2>&1 &
  guest=$!
  # Seeding TLS takes a quarter second on a console and about ten here.
  wait_log 40 'MPX_NET ready=[01] tls=1' 'DHCP lease and seeded TLS'
  window=$(xdotool search --onlyvisible --name Flycast | tail -n 1)
  [ -n "$window" ] || fail 'no Flycast window'
}

shutdown() {
  ! grep -Eiq 'unhandled exception|assertion|segmentation' "$LOG" ||
    fail 'guest or emulator fault'
  kill "$guest" 2>/dev/null || true
  wait "$guest" 2>/dev/null || true
  guest=
}

# Twice the console's 640x480, without filtering.
capture() {
  import -window "$window" png:- | convert - -sample 50% "$OUT/$1.png"
}

# The console's own watchdog has logged it by now, if it is stuck.
trace() {
  :
}

# Flycast's default keys.
hold() {
  case $1 in
    up) key=Up ;;
    down) key=Down ;;
    left) key=Left ;;
    right) key=Right ;;
    accept) key=x ;;
    back) key=c ;;
    menu) key=d ;;
    play) key=Return ;;
    l) key=f ;;
    r) key=v ;;
  esac
  xdotool windowfocus "$window"
  xdotool keydown "$key"
  sleep "$2"
  xdotool keyup "$key"
  sleep 0.3
}

press() {
  hold "$1" 0.15
}

if [ "$MODE" = untrusted ]; then
  EXPECT_OFFLINE=1
  boot untrusted
  wait_log 40 'MPX_PLEX offline_demo' 'the certificate to be judged'
  # 13 is MPX_ERR_PROTOCOL, from a handshake that failed verification.
  grep -q 'MPX_PLEX pin_request=13' "$LOG" ||
    fail 'a server with an unknown CA was not refused'
  shutdown
  echo "$NAME smoke PASS: unknown CA refused"
  exit
fi

if [ "$MODE" = gallery ]; then
  gallery
  echo "Dreamcast gallery: $OUT/scene-*.png"
  exit
fi

rm -f "$OUT"/*.png
artwork "$OUT"
if [ -n "${MPX_LEAVE_TIMES:-}" ]; then
  journey_leave
  exit
fi
if [ -n "${MPX_LONG_MINUTES:-}" ]; then
  journey_long
  echo "$NAME long playback PASS"
  exit
fi
journey_sign_in
journey_silence
journey_music
journey_title
journey_together
journey_live
journey_restart
! grep MPX_DC_QUADS "$OUT/first.log" || fail 'a page has too many quads'
grep -q 'MPX_VMU load=0' "$OUT/second.log" ||
  fail 'the sign-in did not come from the VMU'
grep -q 'MPX_VMU delete=0' "$OUT/second.log" ||
  fail 'the refused sign-in stayed on the VMU'
echo "$NAME smoke PASS: pictures and logs in $OUT"
