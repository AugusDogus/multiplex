#!/usr/bin/env sh
set -eu
cd "$(dirname "$0")/.."
CC=$1
flags="-std=c11 -Wall -Wextra -Werror -pedantic -O2 -Iinclude"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/socket-check-XXXXXX")
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/lwip" "$tmp/net" "$tmp/kos"
cat > "$tmp/lwip/sockets.h" <<'HEADERS'
#include <arpa/inet.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#define lwip_socket socket
#define lwip_connect connect
#define lwip_close close
#define lwip_select select
#define lwip_send send
#define lwip_recv recv
#define lwip_ioctl ioctl
#define lwip_getsockopt getsockopt
HEADERS
printf '#include <netdb.h>\n#define lwip_gethostbyname gethostbyname\n' > "$tmp/lwip/netdb.h"
cat > "$tmp/net/net.h" <<'HEADERS'
#include <errno.h>
#define SO_NBIO 0x1100
#define NET_EAGAIN EAGAIN
#define NET_EWOULDBLOCK EWOULDBLOCK
#define NET_EINPROGRESS EINPROGRESS
#define net_errno errno
int netInitialize(void);
HEADERS
printf '#include <poll.h>\n' > "$tmp/net/poll.h"
cat > "$tmp/kos/net.h" <<'HEADERS'
#include <stdint.h>
typedef struct { uint8_t ip_addr[4]; } netif_t;
extern netif_t *net_default_dev;
HEADERS
# On the PS2, fcntl() reports success and leaves sockets blocking.
{
  cat "$tmp/lwip/sockets.h"
  printf 'int no_nonblocking;\n#define fcntl no_nonblocking\n'
} > "$tmp/ps2ip.h"
printf 'int _ps2sdk_ioctl(int fd, int request, void *data);\n' > "$tmp/ps2sdkapi.h"
for target in _EE __XENON__ __PS3__ __DREAMCAST__; do
  # The stub SDK headers must be used even when the host defines __unix__.
  "$CC" $flags -I"$tmp" -D"$target" -D_XBOX -MD -MF "$tmp/deps" \
    -c src/mpx_sock_hal.c -o "$tmp/socket.o"
  case "$target" in
    _EE) grep -q 'ps2ip.h' "$tmp/deps" ;;
    __XENON__) grep -q 'lwip/sockets.h' "$tmp/deps"; grep -q 'lwip/netdb.h' "$tmp/deps" ;;
    __PS3__) grep -q 'net/net.h' "$tmp/deps" ;;
    __DREAMCAST__) grep -q 'kos/net.h' "$tmp/deps"; grep -q '/poll.h' "$tmp/deps" ;;
  esac
  echo "PASS: $target socket headers (stub SDK)"
done

# The PS4 toolchain's CLOCK_MONOTONIC is Linux's 1. The console's kernel calls
# the time the program itself has run 1, and films played at half speed.
printf '#include "%s/src/mpx_sock_hal.c"\n_Static_assert(CLOCK_MONOTONIC == 4, "FreeBSD clock");\n' \
  "$PWD" > "$tmp/ps4.c"
"$CC" $flags -D__ORBIS__ -c "$tmp/ps4.c" -o "$tmp/ps4.o"
echo "PASS: __ORBIS__ clock"

image=docker.io/devkitpro/devkitppc:latest
if command -v podman >/dev/null && podman image exists "$image"; then
  # Stock devkitPPC lacks the GX Mbed TLS headers. Accept a local 3.6 include
  # tree to exercise the adapter without downloading dependencies in tests.
  set --
  if [ -n "${MPX_MBEDTLS_3_INCLUDE:-}" ]; then
    set -- -v "$MPX_MBEDTLS_3_INCLUDE:/mbedtls:ro" \
      -v "$PWD/../../apps/consoles/gx-common:/gx:ro"
  fi
  podman run --rm --pull=never --network=none "$@" -v "$PWD:/core:ro" -w /tmp "$image" sh -ec '
    for target in "-D__GAMECUBE__ -mogc" "-D__WII__ -mrvl"; do
      "$DEVKITPPC/bin/powerpc-eabi-gcc" -std=c11 -Wall -Wextra -Werror -pedantic \
        -O2 -DGEKKO $target -mcpu=750 -meabi -mhard-float -I/core/include \
        -isystem "$DEVKITPRO/libogc/include" -c /core/src/mpx_sock_hal.c \
        /core/src/mpx_player.c /core/src/mpx_stretch.c /core/src/mpx_plex.c \
          /core/src/mpx_jpeg.c
      echo "PASS: devkitPPC $target socket, player and Plex objects"
      if [ -d /mbedtls ]; then
        "$DEVKITPPC/bin/powerpc-eabi-gcc" -std=c11 -Wall -Wextra -Werror -pedantic \
          -O2 -DGEKKO $target -mcpu=750 -meabi -mhard-float -I/core/include \
          -isystem "$DEVKITPRO/libogc/include" -I/mbedtls -I/gx -DMPX_ENABLE_TLS \
          -DMBEDTLS_USER_CONFIG_FILE=\"mbedtls_gx_config.h\" -c /core/src/mpx_tls_mbedtls.c
        echo "PASS: devkitPPC $target Mbed TLS adapter"
      fi
    done'
else
  echo "SKIP: devkitPPC cross-compile requires Podman and local $image"
fi
