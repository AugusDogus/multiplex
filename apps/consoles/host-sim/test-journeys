#!/usr/bin/env sh
# Runs one journey of test_journeys.c against its own journey-server.ts.
# MEASURE=1 prints how long presses take without failing on slow ones.
set -eu

BIN=$1
JOURNEY=$2
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
TMP=$(mktemp -d "${TMPDIR:-/tmp}/mpx-journey.XXXXXX")
SERVER_PID=""

cleanup() {
  if [ -n "$SERVER_PID" ]; then
    kill "$SERVER_PID" 2>/dev/null || true
    wait "$SERVER_PID" 2>/dev/null || true
  fi
  rm -rf "$TMP"
}
trap cleanup EXIT INT TERM

: > "$TMP/server.log"
bun "$SCRIPT_DIR/journey-server.ts" > "$TMP/server.log" 2>&1 &
SERVER_PID=$!
PORTS=""
for _ in $(seq 1 200); do
  PORTS=$(sed -n 's/^PORTS //p' "$TMP/server.log")
  [ -n "$PORTS" ] && break
  kill -0 "$SERVER_PID" 2>/dev/null || break
  sleep 0.1
done
if [ -z "$PORTS" ]; then
  echo "ERROR: the journey server did not start:" >&2
  cat "$TMP/server.log" >&2
  exit 1
fi

# shellcheck disable=SC2086
if "$BIN" $PORTS "$JOURNEY" > "$TMP/journey.log" 2>&1; then
  grep -v '^MPX_' "$TMP/journey.log"
else
  cat "$TMP/journey.log" >&2
  exit 1
fi
