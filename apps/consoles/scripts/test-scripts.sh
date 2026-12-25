#!/usr/bin/env sh
# Checks the console Makefiles without their SDKs.
set -eu

CONSOLES=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
failures=0
fail() {
  echo "FAIL: $*" >&2
  failures=$((failures + 1))
}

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

if [ "$failures" -ne 0 ]; then
  echo "$failures console script check(s) failed" >&2
  exit 1
fi
echo "PASS: console Makefiles"
