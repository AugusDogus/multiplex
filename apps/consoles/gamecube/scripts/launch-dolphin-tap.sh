#!/usr/bin/env sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
APP_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
DOL="$APP_DIR/build/multiplex-gc.dol"
BBA_MODE=${GAMECUBE_BBA_MODE:-auto}
case ${1:-} in
  --builtin) BBA_MODE=builtin; shift ;;
  --tap) BBA_MODE=tap; shift ;;
esac
case ${1:-} in
  ""|-*) ;;
  *) DOL=$1; shift ;;
esac
USER_DIR="$APP_DIR/build/dolphin-user"

if [ ! -s "$DOL" ]; then
  echo "GameCube DOL missing: $DOL (build first with: make -C apps/consoles/gamecube podman-build)" >&2
  exit 1
fi

if [ -z "${DOLPHIN_BIN:-}" ]; then
  DOLPHIN_BIN=dolphin-emu-nogui
  if ! command -v "$DOLPHIN_BIN" >/dev/null 2>&1; then
    DOLPHIN_BIN=dolphin-emu
  fi
fi
if ! command -v "$DOLPHIN_BIN" >/dev/null 2>&1; then
  echo "Missing $DOLPHIN_BIN. Install Dolphin to launch the GameCube DOL." >&2
  exit 1
fi

if [ "$BBA_MODE" = "builtin" ]; then
  mkdir -p "$USER_DIR/Config"
  cp "$APP_DIR/dolphin/Dolphin.builtin.ini" "$USER_DIR/Config/Dolphin.ini"
  cp "$APP_DIR/dolphin/GFX.ini" "$USER_DIR/Config/GFX.ini"
  exec "$DOLPHIN_BIN" -u "$USER_DIR" -e "$DOL" "$@"
fi

pasta_bin=${GAMECUBE_PASTA_BIN:-pasta}
tap_ready=1
for tool in "$pasta_bin" ip pgrep tc; do
  if ! command -v "$tool" >/dev/null 2>&1; then
    tap_ready=0
    break
  fi
done
if [ "$BBA_MODE" = "auto" ] && [ "$tap_ready" -eq 1 ]; then
  if ! "$pasta_bin" --quiet --foreground --config-net --ipv4-only --mtu 1500 \
      --ns-mac-addr 02:00:00:00:00:01 --ns-ifname multiplex0 -- \
      sh -eu -c 'tc qdisc add dev multiplex0 clsact && ip link add multiplex-br0 type bridge' >/dev/null 2>&1; then
    echo "Kernel lacks sch_ingress/bridge for TAP; falling back to Dolphin Built-In BBA (SerialPort1=12)." >&2
    mkdir -p "$USER_DIR/Config"
    cp "$APP_DIR/dolphin/Dolphin.builtin.ini" "$USER_DIR/Config/Dolphin.ini"
    cp "$APP_DIR/dolphin/GFX.ini" "$USER_DIR/Config/GFX.ini"
    exec "$DOLPHIN_BIN" -u "$USER_DIR" -e "$DOL" "$@"
  fi
fi
for tool in "$pasta_bin" ip pgrep tc; do
  if ! command -v "$tool" >/dev/null 2>&1; then
    echo "Missing $tool. Install it to use the rootless Dolphin TAP network (or pass --builtin)." >&2
    exit 1
  fi
done

mkdir -p "$USER_DIR/Config"
cp "$APP_DIR/dolphin/Dolphin.tap.ini" "$USER_DIR/Config/Dolphin.ini"
cp "$APP_DIR/dolphin/GFX.ini" "$USER_DIR/Config/GFX.ini"

pasta_pid=
stop_namespace() {
  if [ -z "$pasta_pid" ]; then
    return
  fi
  child_pids=$(pgrep -P "$pasta_pid" 2>/dev/null || true)
  for child_pid in $child_pids; do
    kill -TERM "$child_pid" 2>/dev/null || true
  done
  attempt=0
  while [ -n "$child_pids" ] && [ "$attempt" -lt 10 ]; do
    running_children=
    for child_pid in $child_pids; do
      if kill -0 "$child_pid" 2>/dev/null; then
        running_children="$running_children $child_pid"
      fi
    done
    child_pids=$running_children
    [ -z "$child_pids" ] || sleep 0.1
    attempt=$((attempt + 1))
  done
  for child_pid in $child_pids; do
    kill -KILL "$child_pid" 2>/dev/null || true
  done
  kill -TERM "$pasta_pid" 2>/dev/null || true
  wait "$pasta_pid" 2>/dev/null || true
}
trap stop_namespace HUP INT TERM

"$pasta_bin" --quiet --foreground --config-net --ipv4-only \
  --mtu 1500 \
  --ns-mac-addr 02:00:00:00:00:01 \
  --ns-ifname multiplex0 -- \
  sh -eu -c '
    bridge=multiplex-br0
    uplink=multiplex0
    bba_mac=00:09:bf:00:00:01
    proxy_mac=02:00:00:00:00:01

    # The BBA owns the lease. Avoid answering its duplicate-address probe.
    ip -4 addr flush dev "$uplink"
    ip -4 route flush dev "$uplink"
    # Only rewrite Ethernet headers at the uplink. Keep ARP/IP payloads intact.
    if ! tc qdisc add dev "$uplink" clsact; then
      echo "Cannot attach clsact. Check sch_ingress support for kernel $(uname -r)." >&2
      exit 1
    fi
    tc filter add dev "$uplink" egress protocol all flower \
      src_mac "$bba_mac" \
      action pedit ex munge eth src set "$proxy_mac"
    tc filter add dev "$uplink" ingress protocol all flower \
      dst_mac "$proxy_mac" \
      action pedit ex munge eth dst set "$bba_mac"
    ip link add "$bridge" type bridge
    ip link set "$bridge" up
    ip link set "$uplink" master "$bridge"
    ip link set "$uplink" up

    (
      attempt=0
      while [ "$attempt" -lt 3000 ]; do
        kill -0 "$$" 2>/dev/null || exit 0
        for tap in Dolphin0 Dolphin1 Dolphin2 Dolphin3; do
          if ip link show "$tap" >/dev/null 2>&1; then
            ip link set "$tap" master "$bridge"
            ip link set "$tap" up
            exit 0
          fi
        done
        attempt=$((attempt + 1))
        sleep 0.01
      done
      echo "Timed out waiting for Dolphin to create its TAP interface." >&2
      exit 1
    ) &

    exec "$@"
  ' sh "$DOLPHIN_BIN" -u "$USER_DIR" -e "$DOL" "$@" &
pasta_pid=$!

set +e
wait "$pasta_pid"
status=$?
set -e
trap - HUP INT TERM
exit "$status"
