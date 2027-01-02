# Shared by the console smoke tests; source it. The host half serves the local
# Plex emulator over HTTPS and WSS, and the container half reads the console's
# log and checks its picture.
#
# HOST_ALIAS is a documentation address (RFC 5737) that the container's network
# maps to the host's loopback, where the emulator listens.
#
# With PODMAN=docker the container shares the host's network instead. Give the
# host the address first: sudo ip addr add 192.0.2.2/32 dev lo
HOST_ALIAS=192.0.2.2
PORT=${MPX_SMOKE_PORT:-32426}
PODMAN=${PODMAN:-podman}
URL="https://$HOST_ALIAS:$PORT"

# ---- On the host ----------------------------------------------------------

# certificates <out>: a throwaway CA for this build to trust, and a certificate
# from it. Leaves tls/ca.pem and tls/ca.h, a C string literal, in <out>.
certificates() {
  tls="$1/tls"
  # A build stays valid as long as its CA does.
  ! openssl x509 -checkend 7200 -noout -in "$tls/server.pem" >/dev/null 2>&1 ||
    return 0
  mkdir -p "$tls"
  {
    openssl req -new -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes \
      -days 2 -subj '/CN=Multiplex console smoke CA' \
      -addext basicConstraints=critical,CA:TRUE \
      -keyout "$tls/ca.key" -out "$tls/ca.pem"
    openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes \
      -subj /CN=emulator -keyout "$tls/server.key" -out "$tls/server.csr"
    printf 'subjectAltName=IP:%s,IP:127.0.0.1\nextendedKeyUsage=serverAuth\n' \
      "$HOST_ALIAS" >"$tls/ext"
    openssl x509 -req -in "$tls/server.csr" -CA "$tls/ca.pem" \
      -CAkey "$tls/ca.key" -days 2 -extfile "$tls/ext" -out "$tls/server.pem"
  } 2>"$tls/openssl.log"
  sed 's/.*/"&\\n"/' "$tls/ca.pem" >"$tls/ca.h"
}

# emulated [options] <image> <command...>: runs a console emulator in a container of its
# own, without a display, for at most four minutes more than a long playback or
# leaving many times asks for. It sees the host at HOST_ALIAS, or at
# HOST_SEEN_AT when it needs that address itself.
emulated() {
  seconds=$((240 + ${MPX_LEAVE_TIMES:-0} * 30 + ${MPX_LONG_MINUTES:-0} * 60))
  case $PODMAN in
    *docker) set -- --network host "$@" ;;
    *) set -- --timeout "$seconds" \
      --network "pasta:--map-host-loopback,${HOST_SEEN_AT:-$HOST_ALIAS}" "$@" ;;
  esac
  # --init: as PID 1, xvfb-run would never see Xvfb's ready signal.
  # --shm-size: the emulators map the console's memory there.
  env -u DISPLAY -u WAYLAND_DISPLAY timeout -k 5 $((seconds + 10)) "$PODMAN" run --rm --init \
    --shm-size 512m -v "$ROOT_DIR:/workspace" -e MPX_SMOKE_PORT="$PORT" \
    -e TZ=UTC -e MPX_BARS_OFF -e MPX_LEAVE_TIMES -e MPX_LONG_MINUTES -e MPX_LONG_OF "$@"
}

# serve <out>: starts the emulator and stops it when the script ends.
serve() {
  listen=127.0.0.1
  case $PODMAN in *docker) listen=$HOST_ALIAS ;; esac
  local_url=https://$listen:$PORT
  tls="$1/tls"
  # Clips with known colors for the title: the emulator's own with a few patches
  # added, 0 and 1 in the colors of SD, 2 and 3 in those of HD.
  if [ -z "${MPX_LONG_MINUTES:-}" ]; then
    for clip in 0 1 2 3; do cp "$SMOKE_DIR/bars$clip.mpegts" "$1/clip$clip.ts"; done
  fi
  emulator=
  trap '[ -z "$emulator" ] || kill "$emulator" 2>/dev/null || true' EXIT
  trap 'exit 130' HUP INT TERM
  if curl -ks -o /dev/null "$local_url/identity" ||
    curl -s -o /dev/null "http://$listen:$PORT/identity"; then
    echo "Port $PORT is already in use. Stop what listens there, or choose" \
      "another port with MPX_SMOKE_PORT." >&2
    exit 1
  fi
  bun "$SMOKE_DIR/emulate-tls.ts" "$tls/server.pem" "$tls/server.key" "$1" \
    "$PORT" "$listen" >"$1/emulate.log" 2>&1 &
  emulator=$!
  n=0
  until curl -fsS --cacert "$tls/ca.pem" -o /dev/null "$local_url/identity" \
    2>/dev/null; do
    n=$((n + 1))
    if [ "$n" -ge 100 ] || ! kill -0 "$emulator" 2>/dev/null; then
      echo "The Plex emulator did not start ($1/emulate.log)." >&2
      exit 1
    fi
    sleep 0.1
  done
}

# threads <app.elf> <memory.gz or log>: what the console was doing when a check
# failed, for threads.log and whoever reads the output.
threads() {
  bun "$SMOKE_DIR/threads.ts" "$1" "$2" | tee "${2%/*}/threads.log" >&2 || true
}

# ---- In the container -----------------------------------------------------
# The script sets OUT, NAME, LOG (the console's log) and guest (its process).

fail() {
  echo "$NAME smoke FAIL: $1" >&2
  capture failed 2>/dev/null || true
  trace 2>/dev/null || true
  grep -v MPX_PERF "$LOG" | tail -n 60 >&2
  exit 1
}

# mark: the next wait_log only looks at what is logged from here on.
mark() {
  seen=$(wc -l <"$LOG")
}

since_mark() {
  tail -n "+$((seen + 1))" "$LOG"
}

# wait_log <seconds> <pattern> <what>
wait_log() {
  tries=$(($1 * 10))
  until since_mark | grep -Eq "$2"; do
    kill -0 "$guest" 2>/dev/null || fail "the emulator exited before: $3"
    [ -n "${EXPECT_OFFLINE:-}" ] || ! grep -q 'MPX_PLEX offline_demo' "$LOG" ||
      fail "the app fell back to the offline demo before: $3"
    tries=$((tries - 1))
    [ "$tries" -gt 0 ] || fail "timed out waiting for: $3"
    sleep 0.1
  done
}

# artwork <directory>: a JPEG in every size an SD console asks for: backdrops,
# stills, posters and covers. The server names any other size in emulate.log.
artwork() {
  for size in 240x136 228x128 112x168 112x112 180x180; do
    $CONVERT -size "$size" plasma:tomato-steelblue -quality 85 \
      "$1/art-$size.jpg"
  done
}

# shot <name>: a blank or one-color picture is no picture.
shot() {
  capture "$1"
  colors=$($IDENTIFY -format %k "$OUT/$1.png")
  [ "$colors" -gt 64 ] || fail "$1.png is blank ($colors colors)"
}

# pixel <name> <x> <y> <r> <g> <b>: checks one color, give or take a tenth.
pixel() {
  near=$($CONVERT "$OUT/$1.png[1x1+$2+$3]" -format \
    "%[fx:abs(r-$4/255)<0.1&&abs(g-$5/255)<0.1&&abs(b-$6/255)<0.1]" info:)
  [ "$near" = 1 ] || fail "$1.png at $2,$3 is not rgb($4,$5,$6)"
}

# bars <name>: the test picture's colors, to within a few percent, at places in
# the film, which is 160x90. FILM_TOP and FILM_HEIGHT say which lines of the
# screen it takes: a widescreen console fills all 480 of them.
bars() {
  worst=0
  for bar in 30,30:0,255,255 53,30:255,0,255 71,30:0,0,255 89,30:255,255,0 \
    107,30:0,255,0 126,30:255,0,0 9,9:40,90,200 9,23:200,120,60 \
    9,37:90,160,90 9,51:128,128,128 9,65:160,60,140; do
    place=${bar%%:*}
    x=$((${place%,*} * 4))
    y=$((${FILM_TOP:-60} + ${place#*,} * ${FILM_HEIGHT:-360} / 90))
    got=$($CONVERT "$OUT/$1.png[1x1+$x+$y]" -depth 8 -format \
      '%[fx:round(255*r)],%[fx:round(255*g)],%[fx:round(255*b)]' info:)
    off=$(echo "${bar#*:},$got" | awk -F, '{ for (i = 1; i < 4; i++) {
      d = $i - $(i + 3); d = d < 0 ? -d : d; if (d > w) w = d } print w + 0 }')
    echo "$1: ${bar#*:} is shown as $got"
    [ "$off" -le "$worst" ] || worst=$off
  done
  [ "$worst" -le "${MPX_BARS_OFF:-12}" ] || fail "$1.png has wrong colors (off by $worst)"
}

# piece <from>: waits for the film to be that far, in ms, into its 8 seconds.
piece() {
  tries=120
  until into=$(($(position) % 8000)) && [ "$into" -ge $(($1 + 300)) ] &&
    [ "$into" -le $(($1 + 2300)) ]; do
    tries=$((tries - 1))
    [ "$tries" -gt 0 ] || fail 'the film does not go on'
    sleep 0.1
  done
}

# moved <name> <name> <geometry>: the picture there is not a still.
moved() {
  changed=$($COMPARE -metric AE -extract "$3" "$OUT/$1.png" "$OUT/$2.png" \
    null: 2>&1 || true)
  [ "${changed%%[!0-9]*}" -gt 1000 ] ||
    fail "the video is a still image ($changed pixels changed)"
}

# server <method> <path>
server() {
  curl -fsS --cacert "$OUT/tls/ca.pem" -X "$1" "$URL$2" ||
    fail "the Plex emulator refused $1 $2"
}

# ---- What a viewer does ----------------------------------------------------
# The same steps on every console. PLAY is the button that pauses. The script
# provides:
#   boot <name>, shutdown   start and stop the console, with <name>.log
#   capture <name>          a 640x480 picture in $OUT/<name>.png
#   press <button>          up down left right accept back menu play l r
#   hold <button> <seconds>  an arrow repeats: two seconds pass 15 rows

# Screen numbers are MpxScreen in mpx_app.h; link 1 is the PIN, 2 is online.
screen() {
  wait_log "$1" "MPX_SCREEN id=$2( |\$)" "$3"
}

# plays <seconds>: pictures and audible samples since the last mark.
plays() {
  wait_log "$1" 'MPX_PLAY .*shown=([5-9]|[1-9][0-9]+) .*heard=[1-9]' \
    "$2 with pictures and sound"
}

# position: where the player last said it was, in milliseconds. The space after it
# shows that the number has been written in full.
position() {
  grep -o 'MPX_PLAY pos=[0-9]* ' "$LOG" | tail -n 1 | tr -dc 0-9
}

# goes <back|on> <what>: the position jumps by more than playing explains.
goes() {
  tries=100
  until now=$(position) && { [ "$1" = back ] && [ "$now" -lt $((at - 3000)) ] ||
    { [ "$1" = on ] && [ "$now" -gt $((at + 6000)) ]; }; }; do
    tries=$((tries - 1))
    [ "$tries" -gt 0 ] || fail "$2 (was at $at ms, now at $now ms)"
    sleep 0.1
  done
}

# menu_to <home|live|all>: opens the menu and chooses a row, whichever one it has
# marked and however many libraries there are. It begins with the profile, Search
# and Home, and ends with Live TV and All Libraries while no song plays.
menu_to() {
  press left
  sleep 0.5
  case $1 in
    home)
      hold up 2
      press down
      press down
      ;;
    live)
      hold down 2
      press up
      ;;
    all) hold down 2 ;;
  esac
  press accept
}

journey_sign_in() {
  boot first
  wait_log 40 'MPX_PLEX pin_request=0' 'a sign-in code over HTTPS'
  sleep 1
  shot pin
  mark
  server POST /emulate/pins/1/approve >/dev/null
  wait_log 20 'MPX_PLEX discover=0' 'server discovery over HTTPS'
  wait_log 20 'MPX_PLEX approved credentials_save=0' 'the sign-in to be saved'
  screen 20 1 'Home after approval'
  wait_log 40 'MPX_ART loaded=[2-9] failed=0' 'artwork on Home'
  sleep 2
  shot home
  ! grep -Eq 'MPX_ART .*failed=[1-9]' "$LOG" || fail 'some artwork failed'
}

journey_title() {
  mark
  press accept
  screen 20 2 'the title page'
  sleep 2
  shot title
  mark
  press accept
  screen 20 3 'the player'
  plays 30 'the title'
  # The controls hide by themselves.
  sleep 5
  shot player
  sleep 1
  shot player-later
  # The fixture is color bars with a moving gradient and clock. The idle
  # backdrop has none of these, and any plane or range mix-up shows here.
  pixel player 212 200 255 0 255
  pixel player 284 200 0 0 255
  pixel player 356 200 255 255 0
  pixel player 428 200 0 255 0
  moved player player-later 576x320+32+80
  piece 0
  shot colors-sd
  piece 4000
  shot colors-hd
  bars colors-sd
  bars colors-hd
  mark
  at=$(position)
  press r
  goes on 'R did not skip ahead'
  shot skipped
  leave_player
  screen 20 2 'the title page after Back'
}

# From Home. Four connections die without a word, each in the middle of a piece of
# the film. The console gives them up, asks again, and plays on.
journey_silence() {
  press accept
  screen 20 2 'the title page'
  sleep 1
  mark
  press accept
  screen 20 3 'the player'
  plays 30 'the title'
  mark
  server POST '/smoke/silence?pieces=4'
  tries=600
  until [ "$(since_mark | grep -c 'MPX_MEDIA gave_up=')" -ge 4 ]; do
    kill -0 "$guest" 2>/dev/null || fail 'the emulator exited while connections died'
    ! grep -q MPX_STUCK "$LOG" || fail 'the console froze after a connection died'
    tries=$((tries - 1))
    [ "$tries" -gt 0 ] || fail 'four silent connections were not given up'
    sleep 0.1
  done
  at=$(position)
  goes on 'playback did not go on after four connections died'
  leave_player
  screen 20 2 'the title page after Back'
  press back
  screen 20 1 'Home'
}

# Milliseconds of sound that were dropped so far.
sound_cut() { since_mark | grep -o ' cut=[0-9]* ' | tail -n 1 | tr -dc 0-9; }

# From Home, with nothing over it.
journey_music() {
  mark
  menu_to all
  screen 20 10 'every library'
  # Two across, and Music is the third.
  press down
  press accept
  screen 20 5 'the music library'
  sleep 1
  press r
  sleep 3
  press accept
  screen 20 2 'the artist'
  sleep 2
  press down
  press accept
  screen 20 11 'the album'
  sleep 2
  press down
  # The second track, which lasts longer than what follows.
  press down
  mark
  press accept
  wait_log 30 'MPX_PLAY .*shown=0 .*heard=[1-9]' 'a song, with no picture'
  sleep 1
  shot album
  menu_to home
  screen 20 1 'Home while the song plays'
  mark
  for _ in 1 2 3; do
    press right
    press down
  done
  wait_log 10 'MPX_PLAY .*heard=[1-9]' 'the song behind Home'
  shot home-music
  ! since_mark | grep -Eq 'MPX_PLAY .*(errors|dropped)=[1-9]' ||
    fail 'the song was damaged'
  # It ends, and the next one follows by itself. Leaving a film cut its sound off
  # before, and that counts too.
  before=$(sound_cut)
  mark
  wait_log 40 'MPX_MEDIA open=0' 'the next song'
  mark
  # To the end of the line, which may still be being written.
  wait_log 10 'MPX_PLAY .*heard=[1-9].* cut=[0-9]* ' 'the next song to be heard'
  cut=$(($(sound_cut) - before))
  echo "$cut ms of the song were cut off"
  [ "$cut" = 0 ] || fail "the end of the song was cut off by $cut ms"
  # Back to the first title, which the next step plays in the song's place.
  press back
  sleep 1
}

journey_together() {
  mark
  press right
  press accept
  screen 30 4 'the Watch Together lobby'
  wait_log 30 'MPX_SYNC connect=0' 'Watch Together over WSS'
  wait_log 30 'MPX_SYNC ready=1 st=0' 'the title to be ready in the lobby'
  sleep 1
  shot room
  mark
  press accept
  screen 20 3 'the player from the lobby'
  plays 30 'the title in the room'
  shot room-player
  mark
  press "$PLAY"
  wait_log 10 'MPX_SYNC send .*paused=1 .*st=0' 'Pause to reach the room'
  press "$PLAY"
  wait_log 10 'MPX_SYNC send .*paused=0 .*st=0' 'Play to reach the room'
  mark
  leave_player
  wait_log 20 'MPX_SYNC close=0' 'a clean goodbye to the room'
}

# Back hides the controls first, and a room goes back to its lobby.
leave_player() {
  for _ in 1 2 3 4; do
    press back
    sleep 0.7
    ! since_mark | grep -Eq 'MPX_SYNC close=|MPX_SCREEN id=[1259] ' || return 0
  done
}

# From the page of a title, or Home.
open_channel() {
  until grep 'MPX_SCREEN' "$LOG" | tail -n 1 | grep -q 'id=1 '; do
    mark
    press back
    wait_log 20 'MPX_SCREEN id=' 'the page before'
  done
  press left
  sleep 0.5
  shot menu
  press right
  menu_to live
  screen 20 9 'the guide'
  sleep 3
  shot guide
  mark
  press accept
  screen 30 3 'the channel'
  plays 30 'the channel'
}

journey_live() {
  open_channel
  sleep 6
  at=$(position)
  press l
  goes back 'L did not go back within the channel'
  shot live-behind
  sleep 2
  at=$(position)
  press r
  goes on 'R did not return to live'
  sleep 2
  plays 10 'the channel after returning to live'
  shot live
  mark
  leave_player
  screen 20 9 'the guide after Back'
  shutdown
}

# The console is off in between, and a sign-in the server forgot is refused.
journey_restart() {
  boot second
  screen 40 1 'Home'
  ! grep -q 'MPX_PLEX pin_request' "$LOG" ||
    fail 'the second start asked for a sign-in code'
  wait_log 40 'MPX_ART loaded=[1-9]' 'artwork on the second start'
  # A console with a disk shows that before it has reached the server.
  wait_log 40 'MPX_PLEX reached' 'the server on the second start'
  shot restart
  mark
  server POST /emulate/reset >/dev/null
  press accept
  press accept
  wait_log 40 'MPX_PLEX unauthorized' 'the refused sign-in to be noticed'
  wait_log 40 'MPX_PLEX pin_request=0' 'a new code'
  sleep 1
  shot refused
  shutdown
}

# leaves <screen>: leaves a video that was just opened, MPX_LEAVE_TIMES times
# over: at once, with a piece of video on its way, once it plays, or right after
# a skip. <screen> is the page underneath.
leaves() {
  turn=0
  while [ "$turn" -lt "$MPX_LEAVE_TIMES" ]; do
    mark
    press accept
    screen 20 3 "the player, turn $turn"
    case $((turn % 4)) in
      0) ;;
      1) sleep 1.$((turn % 10)) ;;
      2) plays 30 "the video, turn $turn" ;;
      3)
        plays 30 "the video, turn $turn"
        press l
        ;;
    esac
    mark
    leave_player
    screen 20 "$1" "the page after Back, turn $turn"
    turn=$((turn + 1))
  done
}

journey_leave() {
  journey_sign_in
  mark
  press accept
  screen 20 2 'the title page'
  sleep 1
  leaves 2
  open_channel
  mark
  leave_player
  screen 20 9 'the guide after Back'
  leaves 9
  shutdown
  echo "$NAME left a title and a channel $MPX_LEAVE_TIMES times each"
}

# Every reference scene on the console's own renderer: scene-<name>.png.
gallery() {
  boot gallery
  while :; do
    wait_log 20 'MPX_SCENE [a-z-]+' 'the next scene'
    scene=$(since_mark | grep -o 'MPX_SCENE [a-z-]*' | tail -n 1 | cut -d' ' -f2)
    [ "$scene" != end ] || break
    capture "scene-$scene"
    mark
    press accept
  done
  shutdown
}

# ---- Long playback ---------------------------------------------------------
# MPX_LONG_MINUTES of a film or a channel (MPX_LONG_OF=channel), to see what
# grows or drifts. The video is one continuous 24 fps encode, as from a real
# server, at the size and rate the console asks for. MPX_LONG_FILM names a real
# film to use. Without one it is moving bars under noise, which is easier to
# decode than a film of the same size and rate.

# film <directory> <width>x<height> <kbps>: on the host, needs ffmpeg.
film() {
  film_seconds=$((MPX_LONG_MINUTES * 60 + 120))
  film_is="$film_seconds $2 $3 ${MPX_LONG_FILM:-noise}"
  [ "$(cat "$1/film.txt" 2>/dev/null)" != "$film_is" ] || return 0
  rm -f "$1"/clip*.ts "$1/film.txt"
  if [ -n "${MPX_LONG_FILM:-}" ]; then
    set -- "$1" "$2" "$3" -stream_loop -1 -i "$MPX_LONG_FILM" -vf \
      "scale=${2%x*}:${2#*x}:force_original_aspect_ratio=decrease:force_divisible_by=2,format=yuv420p" -r 24
  else
    set -- "$1" "$2" "$3" \
      -f lavfi -i "testsrc2=s=${2}:r=24,noise=alls=12:allf=t,format=yuv420p" \
      -f lavfi -i "aevalsrc='0.3*sin(2*PI*220*t)*(0.6+0.4*sin(PI*t))':s=48000"
  fi
  out=$1 rate=$3
  shift 3
  ffmpeg -nostdin -v error "$@" \
    -t "$film_seconds" -c:v libx264 -preset veryfast -profile:v high \
    -b:v "${rate}k" -maxrate "$((rate * 6 / 5))k" -bufsize "$((rate * 2))k" \
    -g 48 -keyint_min 48 -sc_threshold 0 -bf 2 \
    -c:a aac -b:a 128k -ac 2 -muxdelay 0 -f hls -hls_time 2 -hls_list_size 0 \
    -hls_segment_filename "$out/clip%05d.ts" "$out/film.m3u8"
  echo "$film_is" >"$out/film.txt"
}

journey_long() {
  journey_sign_in
  if [ "${MPX_LONG_OF:-film}" = channel ]; then
    open_channel
  else
    press accept
    screen 20 2 'the title page'
    sleep 2
    mark
    press accept
    screen 20 3 'the player'
    plays 60 'the film'
  fi
  long_until=$(($(date +%s) + MPX_LONG_MINUTES * 60))
  while [ "$(date +%s)" -lt "$long_until" ]; do
    at=$(position)
    sleep 20
    now=$(position)
    [ "$now" -gt "$at" ] || {
      long_report "$LOG" || true
      fail "playback stands still at $now ms"
    }
  done
  shot long
  shutdown
  long_report "$LOG" || fail 'the picture is behind the sound for too long'
}

# long_report <log>: a line for every two minutes of playback, and one for all of
# it. Fails if the picture is more than 100 ms behind the sound for over a tenth
# of the time. A decoder can show more pictures only by letting that happen, so
# never look at one number without the other.
long_report() {
  awk '
    function v(name,  at, rest) {
      at = index($0, " " name "=")
      if (!at) return ""
      rest = substr($0, at + length(name) + 2)
      sub(/ .*/, "", rest)
      return rest + 0
    }
    / heap_used=/ { heap = v("heap_used"); free = v("ram_free"); if (free == "") free = v("mem1_free") }
    /MPX_PLAY / {
      pos = v("pos")
      if (!started++) { from = first = pos; shown = v("shown")
        print "minute pictures/s frames/s gap_ms late_ms late_max over100 queued_ms dry overrun_ms lost underruns errors tls whole heap free" }
      frames += v("frames"); if (v("gap_ms") > gap) gap = v("gap_ms")
      behind = v("late_ms"); late += behind; if (behind > late_max) late_max = behind
      over += behind > 100
      at_ms[++n] = pos; shown_at[n] = v("shown"); all_over += behind > 100
      if (behind > worst) worst = behind
      while (pos - at_ms[old + 1] >= 30000) {
        old++
        rate = (shown_at[n] - shown_at[old]) * 1000 / (pos - at_ms[old])
        if (slowest == "" || rate < slowest) slowest = rate
      }
      dry = v("dry"); queued += v("queued_ms"); seen++
      if (pos - from >= 120000) {
        s = (pos - from) / 1000
        printf "%6d %10.1f %8.1f %6d %7d %8d %6d%% %9d %3d %10d %4d %9d %6d %3d %5d %d %d\n", (pos - first) / 60000, (v("shown") - shown) / s, frames / s, gap, late / seen, late_max, 100 * over / seen, queued / seen, v("dry"), v("overrun"), v("dropped"), v("underruns"), v("errors"), v("tls"), v("whole_tls"), heap, free
        from = pos; shown = v("shown"); frames = gap = late = late_max = over = queued = seen = 0
      }
    }
    END {
      if (n < 2) exit
      printf "in all: %.1f pictures a second, %.1f in the worst half minute, %d gaps in the sound, %d%% of the time over 100 ms behind it, at worst %d ms\n", (shown_at[n] - shown_at[1]) * 1000 / (at_ms[n] - at_ms[1]), slowest, dry, 100 * all_over / n, worst
      exit all_over * 10 > n
    }' "$1"
}
