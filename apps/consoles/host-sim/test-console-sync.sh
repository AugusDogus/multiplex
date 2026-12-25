#!/usr/bin/env sh
# Runs one group of test-console-sync against @multiplex/emulate on an ephemeral loopback
# port, with a throwaway CA and 127.0.0.1 certificate for the TLS proxy.
# The binary's proxy also injects a 401 on one stopped /:/timeline report to
# cover PIN recovery while backing out of playback.
set -eu

BIN=$1
GROUP=$2
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/../../.." && pwd)
TMP=$(mktemp -d "${TMPDIR:-/tmp}/mpx-console-sync.XXXXXX")
EMU_PID=""

cleanup() {
  if [ -n "$EMU_PID" ]; then
    kill "$EMU_PID" 2>/dev/null || true
    wait "$EMU_PID" 2>/dev/null || true
  fi
  rm -rf "$TMP"
}
trap cleanup EXIT INT TERM

command -v bun >/dev/null || { echo "ERROR: bun is required to run @multiplex/emulate" >&2; exit 1; }
command -v openssl >/dev/null || { echo "ERROR: openssl is required for test certificates" >&2; exit 1; }

openssl req -new -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes \
  -days 1 -subj /CN=MultiplexTestCA -addext basicConstraints=critical,CA:TRUE \
  -keyout "$TMP/ca.key" -out "$TMP/ca.pem" 2>/dev/null
openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes \
  -subj /CN=loopback -keyout "$TMP/server.key" -out "$TMP/server.csr" 2>/dev/null
printf 'subjectAltName=IP:127.0.0.1\nextendedKeyUsage=serverAuth\n' > "$TMP/ext"
openssl x509 -req -in "$TMP/server.csr" -CA "$TMP/ca.pem" -CAkey "$TMP/ca.key" \
  -days 1 -extfile "$TMP/ext" -out "$TMP/server.pem" 2>/dev/null

# The loop below may read it before the emulator's shell has made it.
: > "$TMP/emulate.log"
(cd "$ROOT_DIR" && exec bun -e '
  import { startEmulator } from "./packages/emulate/src/index.ts";
  const server = startEmulator(0);
  console.log(`PORT ${server.port}`);
') > "$TMP/emulate.log" 2>&1 &
EMU_PID=$!

PORT=""
for _ in $(seq 1 100); do
  PORT=$(sed -n 's/^PORT \([0-9][0-9]*\)$/\1/p' "$TMP/emulate.log")
  [ -n "$PORT" ] && break
  kill -0 "$EMU_PID" 2>/dev/null || break
  sleep 0.1
done
if [ -z "$PORT" ]; then
  echo "ERROR: @multiplex/emulate did not start:" >&2
  cat "$TMP/emulate.log" >&2
  exit 1
fi
echo "@multiplex/emulate on http://127.0.0.1:$PORT"

"$BIN" "$PORT" "$TMP/ca.pem" "$TMP/server.pem" "$TMP/server.key" "$GROUP"
