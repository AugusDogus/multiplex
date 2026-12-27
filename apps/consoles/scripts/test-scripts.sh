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
    LD="$TMP/bin/cc" EE_CC="$TMP/bin/cc" OBJCOPY="$TMP/bin/cc" \
    STRIP="$TMP/bin/cc" IRX_C= PS3DEV="$TMP/sdk" \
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

# ---- Emulator smoke tests ----

# An emulator that starts, says nothing and exits.
printf '#!/usr/bin/env sh\nexit 0\n' > "$TMP/bin/silent"
# One where the app runs: it prints, and logs where it is told to.
cat > "$TMP/bin/works" <<'STUB'
#!/usr/bin/env sh
printf '%s\n' "$*" >> "$CALLS"
echo 'MPX_PERF {}'
while [ $# -gt 0 ]; do
  case "$1" in
  -logfile) echo 'MPX_PERF {}' > "$2" ;;
  -serial) echo 'MPX_PERF {}' > "${2#file:}" ;;
  -config_path) cat "$2" >> "$CALLS" ;;
  esac
  shift
done
STUB
# Both take one argument before the command. macOS has neither.
printf '#!/usr/bin/env sh\nshift\nexec "$@"\n' > "$TMP/bin/xvfb-run"
cp "$TMP/bin/xvfb-run" "$TMP/bin/timeout"
chmod +x "$TMP/bin/silent" "$TMP/bin/works" "$TMP/bin/xvfb-run" \
  "$TMP/bin/timeout"
echo app > "$TMP/app"
smoke() {
  PATH="$TMP/bin:$PATH" PCSX2_BIN=$2 XEMU_BIN=$2 RPCS3_BIN=$2 \
    SHADPS4_BIN=$2 RYUJINX_BIN=$2 \
    XEMU_MCPX_PATH=/dumps/mcpx.bin XEMU_BIOS_PATH=/dumps/bios.bin \
    XEMU_HDD_PATH=/dumps/hdd.qcow2 \
    sh "$CONSOLES/$1" "$TMP/app" "$TMP/smoke.log" > "$TMP/smoke.out" 2>&1
}
for script in ps2/scripts/smoke-pcsx2-headless.sh \
  xbox/scripts/smoke-xemu-headless.sh ps3/scripts/smoke-rpcs3.sh \
  ps4/scripts/smoke-shadps4.sh switch/scripts/smoke-ryujinx.sh; do
  rm -f "$TMP/smoke.log"
  : > "$CALLS"
  smoke "$script" works || {
    cat "$TMP/smoke.out" >&2
    fail "$script fails although the app ran"
  }
  # The log of that run is still there.
  if smoke "$script" silent; then
    fail "$script passes although the app did not run"
  fi
done
smoke xbox/scripts/smoke-xemu-headless.sh works || true
for path in mcpx.bin bios.bin hdd.qcow2; do
  grep -q "/dumps/$path" "$CALLS" || fail "xemu is not told about $path"
done

# ---- Deploy ----

# Answers like curl does when the server refuses a sign-in.
cat > "$TMP/bin/curl" <<'STUB'
#!/usr/bin/env sh
case " $* " in
*' --fail'*) exit 22 ;;
esac
STUB
chmod +x "$TMP/bin/curl"
if PATH="$TMP/bin:$PATH" XBOX_IP=192.0.2.1 XBOX_USER=u XBOX_PASS=p \
  sh "$CONSOLES/xbox-one/scripts/deploy-xbox-device-portal.sh" "$TMP/app" \
  > "$TMP/deploy.out" 2>&1; then
  fail "a refused Xbox One upload is reported as uploaded"
fi

# ---- Audit packers ----

# With no picture to pack, Pillow is only imported.
mkdir -p "$TMP/python/PIL" "$TMP/audit" "$TMP/empty"
for module in __init__ Image ImageDraw ImageFont; do
  : > "$TMP/python/PIL/$module.py"
done
echo '{"id":"01-home","group":"home","tNs":1}' > "$TMP/audit/manifest.jsonl"
if PYTHONPATH="$TMP/python" python3 "$ROOT/scripts/pack-ui-audit.py" \
  "$TMP/audit" > "$TMP/pack.out" 2>&1; then
  fail "pack-ui-audit.py succeeds although a frame is missing"
fi
if PYTHONPATH="$TMP/python" python3 "$ROOT/scripts/pack-platform-audit.py" \
  "$TMP/empty" "$TMP/empty" > "$TMP/pack.out" 2>&1; then
  fail "pack-platform-audit.py succeeds although it packed nothing"
fi

if [ "$failures" -ne 0 ]; then
  echo "$failures console script check(s) failed" >&2
  exit 1
fi
echo "PASS: console Makefiles and scripts"
