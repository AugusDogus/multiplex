#!/usr/bin/env sh
# Boots the GameCube or Wii build in Dolphin against the local Plex emulator
# over HTTPS and WSS, with a scripted controller. Dolphin runs on a private
# Xvfb display inside the container, with its sound switched off.
#
# Usage: smoke-dolphin.sh gamecube|wii [build|run|gallery]
# MPX_LEAVE_TIMES=20 opens and leaves a title and a channel that often instead.
# MPX_LONG_MINUTES=20 plays a film that long instead, or with MPX_LONG_OF=channel
# a channel. gallery draws host-sim's reference scenes to build/gallery/scene-*.png.
set -eu

SELF=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)/$(basename -- "$0")
SMOKE_DIR=$(CDPATH= cd -- "$(dirname -- "$SELF")/../smoke" && pwd)
ROOT_DIR=$(CDPATH= cd -- "$SMOKE_DIR/../../.." && pwd)
. "$SMOKE_DIR/smoke.sh"

TARGET=${1:?gamecube or wii}
OUT="$ROOT_DIR/apps/consoles/$TARGET/build/smoke"

STEP=${2:-all} GALLERY=
if [ "$STEP" = gallery ] || [ "${3:-}" = gallery ]; then
  GALLERY=1 OUT="$ROOT_DIR/apps/consoles/$TARGET/build/gallery"
fi
[ -z "${MPX_LONG_MINUTES:-}" ] ||
  OUT="$ROOT_DIR/apps/consoles/$TARGET/build/long"

if [ "$STEP" != run ] && [ "$STEP" != in-container ]; then
  mkdir -p "$OUT"
  certificates "$OUT"
  build=/workspace${OUT#"$ROOT_DIR"}
  "$PODMAN" run --rm -v "$ROOT_DIR:/workspace" -w /workspace \
    "${DEVKITPPC_IMAGE:-multiplex-devkitppc}" make -j4 \
    -C "apps/consoles/$TARGET" BUILD_DIR="$build" PLEX_AUTH_URL="$URL" GALLERY="$GALLERY" \
    MPX_GX_EXTRA_CA_PEM_HEADER="$build/tls/ca.h" \
    >"$OUT/build.log" 2>&1 || {
    tail -n 40 "$OUT/build.log" >&2
    exit 1
  }
  [ "$STEP" != build ] || exit 0
fi

if [ "$STEP" != in-container ]; then
  [ -z "${MPX_LONG_MINUTES:-}" ] || film "$OUT" 320x180 500
  serve "$OUT"
  set --
  if [ "$TARGET" = gamecube ]; then
    # Its own network needs the address: see lan.
    HOST_SEEN_AT=198.51.100.2
    set -- --device /dev/net/tun --cap-add NET_ADMIN --cap-add NET_RAW
    case $PODMAN in
      *docker) ;;
      *) set -- "$@" -e HOST_SEEN_AT="$HOST_SEEN_AT" ;;
    esac
  fi
  rm -f "$OUT/memory.gz"
  status=0
  emulated "$@" "${DOLPHIN_IMAGE:-multiplex-dolphin}" \
    xvfb-run -n 99 -s "-screen 0 640x480x24" \
    sh "/workspace/apps/consoles/gx-common/smoke-dolphin.sh" "$TARGET" \
    in-container ${GALLERY:+gallery} || status=$?
  [ ! -f "$OUT/memory.gz" ] || threads "$OUT/multiplex.elf" "$OUT/memory.gz"
  exit "$status"
fi

# The Wii's widescreen picture fills the screen.
[ "$TARGET" != wii ] || FILM_TOP=0 FILM_HEIGHT=480
NAME=$TARGET CONVERT=magick IDENTIFY="magick identify" COMPARE="magick compare"
STATE=$(mktemp -d)
USER_DIR="$STATE/dolphin"
export HOME="$STATE" XDG_RUNTIME_DIR="$STATE"
export LIBGL_ALWAYS_SOFTWARE=1 QT_QPA_PLATFORM=xcb SDL_AUDIODRIVER=dummy
guest=
trap '[ -z "$guest" ] || kill -9 "$guest" 2>/dev/null || true; rm -rf "$STATE"' EXIT
mkdir -p "$HOME/.config" "$USER_DIR/Config" "$USER_DIR/Pipes" "$USER_DIR/Logs"
# Held open for writing, or Dolphin would see the controller unplugged.
mkfifo "$USER_DIR/Pipes/pad"
exec 3<>"$USER_DIR/Pipes/pad"

case $TARGET in
  gamecube) dol=$OUT/multiplex.dol PLAY=play ;;
  *) dol=$OUT/boot.dol PLAY=accept ;;
esac

# Dolphin can pretend to be the Broadband Adapter's network itself, but then it
# sends a console with a window of one packet only 4 KB a second. The GameCube
# has that window for the sake of the real adapter, so it gets a real network:
# a TAP interface with this container at the other end, passing on to the host.
lan() {
  until ip link set Dolphin0 up 2>/dev/null; do
    kill -0 "$guest" 2>/dev/null || return 0
    sleep 0.05
  done
  ip addr add "$HOST_ALIAS/24" dev Dolphin0
  # Dolphin notes "packet sent" and "packet arrived" in one byte, from two
  # threads and without a lock. One can undo the other, and then the console
  # waits for that packet for ever. Each is a single instruction, so threads
  # that share a core cannot get in between.
  core=$(($(nproc) - 1))
  for thread in /proc/"$guest"/task/*; do
    case $(cat "$thread/comm" 2>/dev/null) in
      '' | llvmpipe*) ;;
      *)
        taskset -cp "$core" "${thread##*/}" >/dev/null 2>&1 ||
          [ ! -d "$thread" ] || fail 'cannot keep Dolphin on one core'
        ;;
    esac
  done
  [ -z "$lan_up" ] || return 0
  lan_up=1
  dnsmasq --port=0 --bind-dynamic --interface=Dolphin0 --no-ping \
    --dhcp-range=192.0.2.10,192.0.2.20 --dhcp-leasefile="$STATE/leases" \
    --log-facility="$STATE/lan.log" --user=root
  # With Docker the host's network is this one, and its server answers.
  [ -z "${HOST_SEEN_AT:-}" ] ||
    socat "TCP-LISTEN:$PORT,fork,reuseaddr" "TCP:$HOST_SEEN_AT:$PORT" &
}
lan_up=

# boot <log name>
boot() {
  : >"$USER_DIR/Logs/dolphin.log"
  # Dolphin rewrites these, and may be stopped halfway through.
  cp "$ROOT_DIR/apps/consoles/$TARGET/dolphin/smoke/"*.ini "$USER_DIR/Config/"
  LOG="$USER_DIR/Logs/dolphin.log"
  seen=0
  dolphin-emu -b -v OGL -u "$USER_DIR" -e "$dol" >"$OUT/dolphin.err" 2>&1 &
  guest=$!
  boot_name=$1
  [ "$TARGET" != gamecube ] || lan
  [ "$1" = gallery ] || wait_log 40 'MPX_NET status=0' 'a network address'
}

# Dolphin writes the memory card and NAND out within a second or two, and does
# not always end when asked.
shutdown() {
  cp "$LOG" "$OUT/$boot_name.log"
  LOG="$OUT/$boot_name.log"
  ! grep -Eiq 'exception|DSI|assertion' "$LOG" || fail 'guest fault'
  sleep 2
  kill "$guest" 2>/dev/null || true
  for _ in 1 2 3 4 5 6 7 8 9 10; do
    kill -0 "$guest" 2>/dev/null || break
    sleep 0.2
  done
  kill -9 "$guest" 2>/dev/null || true
  wait "$guest" 2>/dev/null || true
  guest=
}

capture() {
  import -window root "$OUT/$1.png"
}

# All of the console's memory, which Dolphin shares with itself.
trace() {
  for fd in /proc/"$guest"/fd/*; do
    case $(readlink "$fd") in
      /dev/shm/*) gzip -1 <"$fd" >"$OUT/memory.gz" && return ;;
    esac
  done
}

# Pipe names of the GameCube pad; Dolphin maps the Wii's controllers to them.
button() {
  case $1 in
    up | down | left | right) echo "D_$1" | tr a-z A-Z ;;
    accept) echo A ;;
    back) echo B ;;
    menu) echo Y ;;
    play) echo START ;;
    l | r) echo "$1" | tr a-z A-Z ;;
  esac
}

hold() {
  name=$(button "$1")
  printf 'PRESS %s\n' "$name" >&3
  sleep "$2"
  printf 'RELEASE %s\n' "$name" >&3
  sleep 0.3
}

press() {
  hold "$1" 0.12
}

if [ -n "$GALLERY" ]; then
  gallery
  echo "$NAME gallery: $OUT/scene-*.png"
  exit
fi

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
echo "$NAME smoke PASS: pictures and logs in $OUT"
