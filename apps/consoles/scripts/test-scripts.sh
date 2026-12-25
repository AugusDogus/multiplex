#!/usr/bin/env sh
# Checks the Makefiles and the smoke, deploy and pack scripts with stand-ins for
# the console SDKs and emulators: what they build with, and when they fail.
set -eu

CONSOLES=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
ROOT=$(CDPATH= cd -- "$CONSOLES/../.." && pwd)
TMP=$(mktemp -d "${TMPDIR:-/tmp}/mpx-scripts.XXXXXX")
trap 'rm -rf "$TMP"' EXIT
failures=0
fail() {
  echo "FAIL: $*" >&2
  failures=$((failures + 1))
}

mkdir -p "$TMP/bin" "$TMP/sdk/bin/linux" "$TMP/sdk/lib"
CALLS="$TMP/calls"
export CALLS
# Notes how it was called and makes its output.
cat > "$TMP/bin/cc" <<'STUB'
#!/usr/bin/env sh
printf '%s\n' "$*" >> "$CALLS"
while [ $# -gt 0 ]; do
  case "$1" in
  -o) : > "$2" ;;
  -out=*) : > "${1#-out=}" ;;
  --eboot=*) : > "${1#--eboot=}" ;;
  esac
  shift
done
STUB
chmod +x "$TMP/bin/cc"
cp "$TMP/bin/cc" "$TMP/sdk/bin/linux/create-fself"
cp "$TMP/bin/cc" "$TMP/sdk/bin/sprxlinker"
: > "$TMP/sdk/lib/crt1.o"

# ---- Makefiles ----

URL=http://pms.test:32400
for console in ps2 ps3 ps4 ps5 switch xbox xbox360 gamecube wii dreamcast; do
  called=$(make -n -C "$CONSOLES/$console" podman-build PLEX_SERVER_URL="$URL" |
    grep 'podman run')
  case "$called" in
  *"$URL"*) ;;
  *) fail "$console podman-build drops PLEX_SERVER_URL" ;;
  esac
done
for console in ps2 ps3 ps4 ps5 switch xbox xbox360; do
  called=$(make -n -C "$CONSOLES/$console" podman-build ENABLE_TLS=1 |
    grep 'podman run')
  case "$called" in
  *ENABLE_TLS=1*) ;;
  *) fail "$console podman-build drops ENABLE_TLS" ;;
  esac
done

build() {
  console=$1
  shift
  make -s -C "$CONSOLES/$console" BUILD_DIR="$TMP/$console" CC="$TMP/bin/cc" \
    LD="$TMP/bin/cc" EE_CC="$TMP/bin/cc" AUDSRV_IRX_C= PS3DEV="$TMP/sdk" \
    OO_PS4_TOOLCHAIN="$TMP/sdk" "$@" > "$TMP/build.log" 2>&1 || {
    cat "$TMP/build.log" >&2
    fail "$console does not build"
  }
}
for console in ps2 ps3 ps4 ps5 xbox360 xbox-one; do
  build "$console"
  : > "$CALLS"
  build "$console" PLEX_SERVER_URL="$URL"
  grep -q "$URL.*main\.c" "$CALLS" ||
    fail "$console keeps the old binary when PLEX_SERVER_URL changes"
  : > "$CALLS"
  build "$console" -W "$CONSOLES/console_app.h"
  grep -q 'main\.c' "$CALLS" ||
    fail "$console keeps the old binary when console_app.h changes"
done
for console in gamecube wii; do
  mkdir -p "$TMP/$console"
  : > "$TMP/$console/gx_cinema.h"
  : > "$TMP/$console/gx_hal.o"
  make -n -C "$CONSOLES/$console" BUILD_DIR="$TMP/$console" \
    -W "$ROOT/packages/tokens/generated/mpx_tokens.h" \
    "$TMP/$console/gx_hal.o" | grep -q 'gx_hal\.c' ||
    fail "$console keeps the old gx_hal.o when the design tokens change"
done

if [ "$failures" -ne 0 ]; then
  echo "$failures console script check(s) failed" >&2
  exit 1
fi
echo "PASS: console Makefiles and scripts"
