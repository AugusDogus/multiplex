#!/usr/bin/env bash
# Installs the console app on this Windows PC and uses it as a viewer would,
# against the local Plex emulator over HTTPS and WSS: sign-in, a title, another
# quality, Watch Together, Live TV and a second start. Run it in Git Bash, from
# a build of ffmpeg.sh. The PC needs no sound device; then nothing is heard.
#
# Usage: smoke-uwp.sh [build|run]
set -eu

SELF_DIR=$(cygpath -m "$(cd "$(dirname "$0")" && pwd)")
ROOT_DIR=$(cygpath -m "$(cd "$SELF_DIR/../../../.." && pwd)")
SMOKE_DIR=$ROOT_DIR/apps/consoles/smoke
OUT=$ROOT_DIR/build/xbox-one-smoke
. "$SMOKE_DIR/smoke.sh"
# No container here, so the emulator is on this PC's own address. HOST_ALIAS is
# also in the certificate.
URL=https://127.0.0.1:$PORT
# Not a path, though it starts like one.
export MSYS2_ARG_CONV_EXCL='/CN='

# Windows would ask who revoked a certificate that is an hour old.
curl() {
  command curl --ssl-no-revoke "$@"
}

STEP=${1:-all}
mkdir -p "$OUT"
if [ "$STEP" != run ]; then
  certificates "$OUT"
  cmake -S "$ROOT_DIR/apps/consoles/xbox-one" -B "$OUT/app" -A x64 \
    -DMPX_XBOX_UWP=ON -DPLEX_AUTH_URL="$URL" -DMPX_CA_HEADER="$OUT/tls/ca.h"
  cmake --build "$OUT/app" --config Release
  sh "$ROOT_DIR/apps/consoles/scripts/licenses.sh" xbox-one "$OUT/licenses"
  pwsh -NoProfile -File "$SELF_DIR/../package.ps1" -Trust \
    -Licenses "$OUT/licenses" -Exe "$OUT/app/Release/multiplex.exe" -Out "$OUT/Multiplex.msix"
  [ "$STEP" != build ] || exit 0
fi

NAME=xbox-one CONVERT=magick IDENTIFY="magick identify" COMPARE="magick compare"
PLAY=play LOG=$OUT/none.log guest=
: >"$LOG"
serve "$OUT"
coproc DRIVER { pwsh -NoProfile -File "$SELF_DIR/drive.ps1"; }
# DRIVER is gone as soon as the driver is.
exec 3>&"${DRIVER[1]}" 4<&"${DRIVER[0]}"

# ask <step>: leaves the driver's answer in $answer.
ask() {
  printf '%s\n' "$*" >&3
  IFS= read -r answer <&4
  answer=${answer%$'\r'}
  case $answer in
    ok*) answer=${answer#ok }; answer=${answer#ok} ;;
    *) echo "$NAME smoke FAIL: $1: $answer" >&2; exit 1 ;;
  esac
}

# boot <log name>
boot() {
  boot_name=$1 seen=0
  ask start
  pwsh -NoProfile -Command 'Wait-Process multiplex' &
  guest=$!
  LOG=$app_log
  until [ -e "$LOG" ]; do sleep 0.1; done
  # The pictures are of the whole screen. The log says how often it took asking.
  wait_log 20 'MPX_X1 full_screen=1' 'the app to fill the screen'
}

# What fail() leaves with the pictures.
trace() {
  [ ! -e "$app_log" ] || cp "$app_log" "$OUT/app.log"
}

shutdown() {
  ask stop
  wait "$guest" || true
  mv "$app_log" "$OUT/$boot_name.log"
  LOG=$OUT/$boot_name.log
}

# As a 4:3 console would show it, which is what the journey's checks expect.
capture() {
  ask shot "$OUT/$1-screen.png"
  magick "$OUT/$1-screen.png" -resize '640x360!' -background black \
    -gravity center -extent 640x480 "$OUT/$1.png"
}

key() {
  case $1 in
    up) echo 38 ;; down) echo 40 ;; left) echo 37 ;; right) echo 39 ;;
    accept) echo 13 ;; back) echo 27 ;; menu) echo 77 ;; play) echo 32 ;;
    l) echo 81 ;; r) echo 69 ;;
  esac
}

press() {
  ask tap "$(key "$1")"
}

# Windows has no key that stays down here, so as many taps as a menu has rows.
# The app takes one event a frame and lets 32 wait. More at once would be lost,
# and the presses after them too.
hold() {
  for _ in $(seq 24); do
    press "$1"
    sleep 0.1
  done
}

# While a video plays, Back may only hide the controls, and those also go by
# themselves. From a paused one it leaves at once. A room has its lobby next.
leave_player() {
  mark
  press play
  press back
  wait_log 20 'MPX_SCREEN id=' 'the player to be left'
  ! since_mark | grep -q 'MPX_SCREEN id=4 ' || press back
}

# The second quality in the list, from where the title is.
journey_quality() {
  mark
  press accept
  screen 20 3 'the player again'
  plays 30 'the title again'
  at=$(position)
  mark
  press menu
  press accept
  sleep 0.5
  shot quality
  press down
  press accept
  wait_log 20 'MPX_MEDIA open=0 .*kbps=8000' 'the stream in the chosen quality'
  plays 30 'the title in the chosen quality'
  now=$(position)
  [ "$now" -ge $((at - 1000)) ] ||
    fail "the chosen quality started at $now ms instead of $at ms"
  leave_player
  screen 20 2 'the title page after the player'
}

ask install "$(cygpath -w "$OUT/Multiplex.msix")"
app_log=$(cygpath -u "$answer")
rm -f "$app_log"
journey_sign_in
journey_title
journey_quality
journey_together
journey_live
journey_restart
ask remove
! grep -Eh 'MPX_PLAY .*(errors|dropped)=[1-9]' "$OUT/first.log" ||
  fail 'some of the video or sound could not be decoded'
# Windows keeps the screen on for a film, and is asked to only then.
bright=$(grep -oh 'MPX_X1 keeps_bright=.*' "$OUT/first.log" | tr -d '\r' | uniq)
case $(printf '%s' "$bright" | tr '\n' ' ') in
  'MPX_X1 keeps_bright=1 MPX_X1 keeps_bright=0'*) ;;
  *) fail "the screen was not kept on for the film alone: ${bright:-never}" ;;
esac
echo "$NAME smoke PASS: pictures and logs in $OUT"
