#define _POSIX_C_SOURCE 200809L
#include "mpx_sock_hal.h"
#include "mpx_http.h"
#include "mpx_sock_internal.h"
#include "mpx_ws.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

#if defined(__GAMECUBE__) || defined(__WII__)
#include <network.h>
#define MPX_OGC
#define SOCK(name) net_##name
#elif defined(_EE) || defined(NXDK) || defined(__XENON__)
#ifdef _EE
#include <netdb.h>
#include <ps2ip.h>
#include <ps2sdkapi.h>
#include <sys/time.h>
#include <unistd.h>
#elif defined(NXDK)
#include <lwip/netdb.h>
#include <lwip/sockets.h>
#include <windows.h>
#else
#include <lwip/netdb.h>
#include <lwip/sockets.h>
#include <sys/time.h>
#include <time.h>
#endif
#define MPX_LWIP
#define SOCK(name) lwip_##name
#elif defined(__PS3__)
#include <arpa/inet.h>
#include <fcntl.h>
#include <net/net.h>
#include <net/poll.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#define SOCK(name) name
#elif defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>

#include <windows.h>

#include <bcrypt.h>
#define MPX_WINSOCK
#define SOCK(name) name
#elif defined(__DREAMCAST__)
/* KallistiOS select() returns the descriptor count even when it times out, so
 * readiness goes through poll(). */
#include <arpa/inet.h>
#include <fcntl.h>
#include <kos/net.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#define SOCK(name) name
#elif defined(__unix__) || defined(__APPLE__) || defined(__SWITCH__) ||        \
    defined(__ORBIS__) || defined(__PROSPERO__)
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#define SOCK(name) name
#ifdef __ORBIS__
/* The toolchain's headers number clocks as Linux does. The console's kernel is
 * FreeBSD, where 1 is the processor time this program has used. */
#undef CLOCK_MONOTONIC
#define CLOCK_MONOTONIC 4
#endif
#else
#error "mpx_sock_hal needs a socket backend for this target"
#endif

#ifdef MPX_WINSOCK
typedef SOCKET Socket;
#define sock_close closesocket
#else
typedef int Socket;
#define sock_close SOCK(close)
#endif

MpxStatus mpx_parse_ipv4(const char *p, uint8_t out[4]) {
  if (!p || !out)
    return MPX_ERR_INVALID_ARG;
  for (size_t i = 0; i < 4; i++) {
    if (*p < '0' || *p > '9')
      return MPX_ERR_PARSE;
    if (*p == '0' && p[1] >= '0' && p[1] <= '9')
      return MPX_ERR_PARSE;
    unsigned v = 0;
    while (*p >= '0' && *p <= '9') {
      v = v * 10 + (unsigned)(*p++ - '0');
      if (v > 255)
        return MPX_ERR_PARSE;
    }
    if (*p++ != (i == 3 ? '\0' : '.'))
      return MPX_ERR_PARSE;
    out[i] = (uint8_t)v;
  }
  return MPX_OK;
}

MpxStatus mpx_url_parse(const char *url, MpxUrlParts *out) {
  if (!url || !out)
    return MPX_ERR_INVALID_ARG;
  memset(out, 0, sizeof(*out));
  const char *p = url;
  if (!strncmp(p, "http://", 7))
    p += 7;
  else if (!strncmp(p, "https://", 8)) {
    p += 8;
    out->tls = true;
  } else if (!strncmp(p, "ws://", 5)) {
    p += 5;
    out->websocket = true;
  } else if (!strncmp(p, "wss://", 6)) {
    p += 6;
    out->websocket = out->tls = true;
  } else
    return MPX_ERR_PARSE;
  size_t n = strspn(
      p, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_");
  if (!n || n >= sizeof(out->host))
    return MPX_ERR_PARSE;
  memcpy(out->host, p, n);
  uint8_t ip[4];
  if (strspn(out->host, "0123456789.") == n &&
      mpx_parse_ipv4(out->host, ip) != MPX_OK)
    return MPX_ERR_PARSE;
  p += n;
  out->port = out->tls ? 443 : 80;
  if (*p == ':') {
    unsigned port = 0;
    p++;
    while (*p >= '0' && *p <= '9') {
      port = port * 10 + (unsigned)(*p++ - '0');
      if (port > 65535)
        return MPX_ERR_PARSE;
    }
    if (!port)
      return MPX_ERR_PARSE;
    out->port = (uint16_t)port;
  }
  if (*p && *p != '/' && *p != '?')
    return MPX_ERR_PARSE;
  for (const char *q = p; *q; q++)
    if ((unsigned char)*q <= 32 || *q == 127 || *q == '#')
      return MPX_ERR_PARSE;
  int size =
      snprintf(out->path, sizeof(out->path), "%s%s", *p == '/' ? "" : "/", p);
  return size < 0 || (size_t)size >= sizeof(out->path)
             ? MPX_ERR_BUFFER_TOO_SMALL
             : MPX_OK;
}

#ifdef MPX_OGC
MpxStatus mpx_sock_net_init_libogc(MpxSockNetContext *ctx, bool dhcp,
                                   int retries, char *ip, char *gw,
                                   int32_t *code) {
  if (!ctx || !code)
    return MPX_ERR_INVALID_ARG;
#ifdef __GAMECUBE__
  char local[16] = {0}, gateway[16] = {0}, mask[16] = {0};
  *code = if_config(ip ? ip : local, mask, gw ? gw : gateway, dhcp, retries);
  return *code < 0 ? MPX_ERR_IO : MPX_OK;
#else
  (void)dhcp;
  (void)retries;
  *code = net_init();
  if (*code < 0)
    return MPX_ERR_IO;
  if (ip) {
    uint32_t addr = net_gethostip();
    const uint8_t *b = (const uint8_t *)&addr;
    snprintf(ip, 16, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
  }
  if (gw)
    gw[0] = 0;
  return MPX_OK;
#endif
}
#endif

/* Plex *.plex.direct hostnames encode their IPv4 address as a-b-c-d.<id>.plex.direct. */
static bool parse_plex_direct_ipv4(const char *host, uint8_t out[4]) {
  const char *dot = strchr(host, '.');
  if (!dot)
    return false;
  size_t suffix_len = strlen(".plex.direct");
  size_t host_len = strlen(host);
  if (host_len <= suffix_len ||
      strcmp(host + host_len - suffix_len, ".plex.direct") != 0)
    return false;
  char dotted[16];
  size_t prefix_len = (size_t)(dot - host);
  if (prefix_len < 7 || prefix_len >= sizeof(dotted))
    return false;
  for (size_t i = 0; i < prefix_len; ++i)
    dotted[i] = host[i] == '-' ? '.' : host[i];
  dotted[prefix_len] = '\0';
  return mpx_parse_ipv4(dotted, out) == MPX_OK;
}

static MpxStatus resolve(MpxSockNetContext *ctx, const char *host,
                         struct in_addr *addr) {
  uint8_t *ip = (uint8_t *)&addr->s_addr;
  if (mpx_parse_ipv4(host, ip) == MPX_OK)
    return MPX_OK;
  if (parse_plex_direct_ipv4(host, ip))
    return MPX_OK;
  if (ctx->resolve_ipv4)
    return ctx->resolve_ipv4(host, ip);
#if defined(__GAMECUBE__)
  /* libbba does not export the resolver declared by network.h. */
  return MPX_ERR_NOT_FOUND;
#elif defined(_EE) || defined(__PS3__)
  struct hostent *h = gethostbyname(host);
  if (!h || h->h_length != 4 || !h->h_addr_list || !h->h_addr_list[0])
    return MPX_ERR_NOT_FOUND;
  memcpy(ip, h->h_addr_list[0], 4);
#elif defined(MPX_OGC) || (defined(MPX_LWIP) && !defined(NXDK))
  struct hostent *h = SOCK(gethostbyname)(host);
  if (!h || h->h_length != 4 || !h->h_addr_list || !h->h_addr_list[0])
    return MPX_ERR_NOT_FOUND;
  memcpy(ip, h->h_addr_list[0], 4);
#else
  /* Also for the Xbox: with IPv6 built in, lwIP's gethostbyname gives a length
   * of more than 4 for an IPv4 address. */
  struct addrinfo hints = {0}, *list = NULL;
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  if (SOCK(getaddrinfo)(host, NULL, &hints, &list) || !list)
    return MPX_ERR_NOT_FOUND;
  *addr = ((struct sockaddr_in *)list->ai_addr)->sin_addr;
  SOCK(freeaddrinfo)(list);
#endif
  return MPX_OK;
}

static MpxStatus os_random(uint8_t *out, size_t n) {
#ifdef MPX_WINSOCK
  return BCryptGenRandom(NULL, out, (ULONG)n,
                         BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0
             ? MPX_OK
             : MPX_ERR_IO;
#elif defined(MPX_OGC) || defined(MPX_LWIP) || defined(__PS3__) ||             \
    defined(__SWITCH__) || defined(__ORBIS__) || defined(__PROSPERO__)
  (void)out;
  (void)n;
  return MPX_ERR_UNSUPPORTED;
#else
  FILE *f = fopen("/dev/urandom", "rb");
  if (!f)
    return MPX_ERR_IO;
  size_t got = fread(out, 1, n, f);
  fclose(f);
  return got == n ? MPX_OK : MPX_ERR_IO;
#endif
}

uint64_t mpx_sock_now_ms(void) {
#ifdef MPX_WINSOCK
  return GetTickCount64();
#elif defined(NXDK)
  return (uint64_t)GetTickCount();
#elif defined(MPX_OGC) || defined(_EE) || defined(__PS3__)
  struct timeval t;
  gettimeofday(&t, NULL);
  return (uint64_t)t.tv_sec * 1000 + t.tv_usec / 1000;
#else
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
#endif
}

static MpxStatus (*idle_hook)(void *ctx);
static void *idle_ctx;

void mpx_sock_set_idle(MpxStatus (*hook)(void *ctx), void *ctx) {
  idle_hook = hook;
  idle_ctx = ctx;
}

static uint32_t quiet_ms;

void mpx_sock_set_quiet(uint32_t ms) { quiet_ms = ms; }

/* MPX_ERR_INCOMPLETE when nothing happened within ms. */
static MpxStatus wait_once(Socket fd, bool writing, uint32_t ms) {
#if defined(__PS3__) || defined(__DREAMCAST__)
  struct pollfd pfd = {fd, (short)(writing ? POLLOUT : POLLIN), 0};
  int rc = poll(&pfd, 1, (int)(ms > 60000u ? 60000u : ms));
  if (rc < 0)
    return MPX_ERR_IO;
  if (rc == 0)
    return MPX_ERR_INCOMPLETE;
  if (pfd.revents & POLLNVAL)
    return MPX_ERR_IO;
#ifdef __DREAMCAST__
  /* KallistiOS has no SO_ERROR: a refused connect is only visible here. */
  if (writing && !(pfd.revents & POLLOUT))
    return MPX_ERR_IO;
#endif
  return MPX_OK;
#else
  struct timeval tv = {0};
  tv.tv_sec = ms / 1000;
  tv.tv_usec = (ms % 1000) * 1000;
  fd_set set;
#ifndef MPX_WINSOCK
  if (fd < 0 || fd >= FD_SETSIZE)
    return MPX_ERR_CAPACITY;
#endif
  FD_ZERO(&set);
  FD_SET(fd, &set);
#ifdef MPX_WINSOCK
  /* Winsock ignores nfds and returns failed connects in exceptfds. */
  fd_set errors = set;
  int rc =
      select(0, writing ? NULL : &set, writing ? &set : NULL, &errors, &tv);
  if (rc > 0 && FD_ISSET(fd, &errors))
    return MPX_ERR_IO;
#else
  int rc = SOCK(select)(fd + 1, writing ? NULL : &set, writing ? &set : NULL,
                        NULL, &tv);
#endif
  if (rc < 0)
    return MPX_ERR_IO;
  if (rc == 0)
    return MPX_ERR_INCOMPLETE;
  return MPX_OK;
#endif
}

/* Zero deadline is an immediate readiness probe for ws_poll. */
static MpxStatus ready(Socket fd, bool writing, uint64_t deadline) {
  enum { IDLE_MS = 16 };
  static uint64_t idled_ms;
  if (!deadline)
    return wait_once(fd, writing, 0);
  for (;;) {
    uint64_t now = mpx_sock_now_ms();
    /* Data that keeps coming leaves nothing to wait for, but a slow CPU needs a
     * while to take it in, and the interface must not stand still. */
    if (idle_hook && now - idled_ms >= IDLE_MS) {
      idled_ms = now;
      if (idle_hook(idle_ctx) != MPX_OK)
        return MPX_ERR_CANCELLED;
      now = mpx_sock_now_ms();
    }
    if (now >= deadline)
      return MPX_ERR_TIMEOUT;
    uint32_t ms = (uint32_t)(deadline - now);
    MpxStatus st =
        wait_once(fd, writing, idle_hook && ms > IDLE_MS ? IDLE_MS : ms);
    if (st != MPX_ERR_INCOMPLETE)
      return st;
  }
}

/* code is the system's own number for a connection that fails. */
static MpxStatus start_connect(Socket fd, struct sockaddr_in *addr,
                               uint64_t deadline, int32_t *code) {
#ifdef MPX_WINSOCK
  u_long flag = 1;
  if (ioctlsocket(fd, FIONBIO, &flag))
    return MPX_ERR_IO;
#elif defined(_EE)
  /* fcntl() reports success but looks for lwIP's O_NONBLOCK (1), not the C
   * library's, and the socket keeps blocking. */
  int flag = 1;
  if (_ps2sdk_ioctl(fd, FIONBIO, &flag) < 0)
    return MPX_ERR_IO;
#elif defined(__PS3__)
  int flag = 1;
  if (setsockopt(fd, SOL_SOCKET, SO_NBIO, &flag, sizeof(flag)) < 0)
    return MPX_ERR_IO;
#elif defined(MPX_OGC) || defined(MPX_LWIP)
  int flag = 1;
  if (SOCK(ioctl)(fd, FIONBIO, &flag) < 0)
    return MPX_ERR_IO;
#else
  if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0)
    return MPX_ERR_IO;
#ifdef SO_NOSIGPIPE
  int flag = 1;
  if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &flag, sizeof(flag)))
    return MPX_ERR_IO;
#endif
#endif
  int result = SOCK(connect)(fd, (struct sockaddr *)addr, sizeof(*addr));
  if (result == 0)
    return MPX_OK;
#ifdef MPX_WINSOCK
  *code = WSAGetLastError();
  if (*code != WSAEWOULDBLOCK)
    return MPX_ERR_IO;
  int size = sizeof(int);
#elif defined(__WII__)
  *code = result;
  /* Wii IOS /dev/net/ip/top returns -SO_EINPROGRESS (-26), -SO_EAGAIN (-6),
   * -SO_EALREADY (-7), or -SO_EISCONN (-30) directly rather than newlib errno.
   */
  if (result == -30 || result == -EISCONN)
    return MPX_OK;
  if (result != -26 && result != -6 && result != -7 && result != -EINPROGRESS &&
      result != -EWOULDBLOCK)
    return MPX_ERR_IO;
#elif defined(__GAMECUBE__)
  /* libbba lwIP returns -115 (EINPROGRESS), -114 (EALREADY), -11 (EWOULDBLOCK),
   * or -106 (EISCONN) rather than newlib EINPROGRESS (119). */
  if (result == -106)
    return MPX_OK;
  *code = result;
  if (result != -115 && result != -114 && result != -11 &&
      result != -EINPROGRESS && result != -EWOULDBLOCK &&
      errno != EINPROGRESS && errno != EWOULDBLOCK)
    return MPX_ERR_IO;
  socklen_t size = sizeof(int);
#elif defined(__PS3__)
  *code = net_errno;
  if (net_errno != NET_EINPROGRESS && net_errno != NET_EWOULDBLOCK &&
      errno != EINPROGRESS && errno != EWOULDBLOCK)
    return MPX_ERR_IO;
  socklen_t size = sizeof(int);
#else
  *code = errno;
  if (errno != EINPROGRESS && errno != EWOULDBLOCK && result != -EINPROGRESS &&
      result != -EWOULDBLOCK)
    return MPX_ERR_IO;
  socklen_t size = sizeof(int);
#endif
  *code = 0; /* It is under way. */
#if defined(__WII__)
  /* libogc's Wii net_getsockopt is stubbed to -EINVAL; probe completion by
   * polling writable and re-checking net_connect until 0 or -EISCONN. */
  for (;;) {
    MpxStatus st = ready(fd, true, deadline);
    if (st != MPX_OK)
      return st;
    int probe = SOCK(connect)(fd, (struct sockaddr *)addr, sizeof(*addr));
    if (probe == 0 || probe == -EISCONN || probe == -30)
      return MPX_OK;
    if (probe == -EINPROGRESS || probe == -EALREADY || probe == -EWOULDBLOCK ||
        probe == -26 || probe == -7 || probe == -6)
      continue;
    *code = probe;
    return MPX_ERR_IO;
  }
#else
  MpxStatus st = ready(fd, true, deadline);
  if (st != MPX_OK)
    return st;
  int error = 0;
  if (SOCK(getsockopt)(fd, SOL_SOCKET, SO_ERROR, (char *)&error, &size) < 0 ||
      error) {
    *code = error;
    return MPX_ERR_IO;
  }
  return MPX_OK;
#endif
}

#ifdef __DREAMCAST__
/* KallistiOS gives every outgoing connection local port 1024, so a second
 * request reuses an address pair the server still holds in TIME_WAIT and its
 * SYN is ignored. Walk the ephemeral range instead, from a boot-time offset. */
static bool bind_fresh_port(Socket fd) {
  static uint16_t next;
  if (!net_default_dev)
    return false;
  if (!next)
    next = (uint16_t)(49152u + mpx_sock_now_ms() % 16384u);
  struct sockaddr_in addr = {0};
  addr.sin_family = AF_INET;
  memcpy(&addr.sin_addr.s_addr, net_default_dev->ip_addr, 4);
  for (int i = 0; i < 16; i++) {
    addr.sin_port = htons(next);
    next = next == 65535u ? 49152u : (uint16_t)(next + 1u);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0)
      return true;
  }
  return false;
}
#endif

static uint32_t remaining(uint64_t deadline) {
  uint64_t now = mpx_sock_now_ms();
  return deadline > now ? (uint32_t)(deadline - now) : 0;
}

static void hangup(MpxSockConnection *conn) {
  if (conn->tls)
    (conn->tls->close)(conn->tls->ctx, conn->session);
  sock_close((Socket)conn->fd);
  *conn = (MpxSockConnection){0};
}

static MpxStatus dial(MpxSockNetContext *ctx, const MpxUrlParts *url,
                      uint64_t deadline, MpxSockConnection *out) {
  const MpxTlsOps *tls = url->tls ? ctx->tls_ops : NULL;
  ctx->last_error = 0;
  if (url->tls &&
      (!tls || !tls->connect || !tls->send || !tls->recv || !tls->close))
    return MPX_ERR_UNSUPPORTED;
  struct sockaddr_in addr = {0};
#if defined(MPX_OGC) || defined(__APPLE__) || defined(__PSL1GHT__)
  addr.sin_len = sizeof(addr);
#endif
  addr.sin_family = AF_INET;
  addr.sin_port = htons(url->port);
  MpxStatus st = resolve(ctx, url->host, &addr.sin_addr);
  if (st != MPX_OK)
    return st;
  Socket fd = SOCK(socket)(AF_INET, SOCK_STREAM, 0);
#ifdef MPX_WINSOCK
  if (fd == INVALID_SOCKET)
    return MPX_ERR_IO;
#else
  if (fd < 0)
    return MPX_ERR_IO;
#endif
#ifdef __DREAMCAST__
  if (!bind_fresh_port(fd)) {
    sock_close(fd);
    return MPX_ERR_IO;
  }
#endif
  st = start_connect(fd, &addr, deadline, &ctx->last_error);
  void *session = NULL;
  if (st == MPX_OK && tls) {
    uint32_t ms = remaining(deadline);
    st = ms ? (tls->connect)(tls->ctx, (intptr_t)fd, url->host, ms, &session)
            : MPX_ERR_TIMEOUT;
    if (st != MPX_OK && ms && tls->why)
      ctx->last_error = (tls->why)(tls->ctx);
  }
  if (st != MPX_OK)
    sock_close(fd);
  else
    *out = (MpxSockConnection){(intptr_t)fd, tls, session};
  return st;
}

/* A readiness indication can be stale by the time send/recv runs. */
static bool would_block(int rc) {
#if defined(__WII__)
  return rc == -6;
#elif defined(__GAMECUBE__)
  return rc == -11;
#elif defined(MPX_WINSOCK)
  (void)rc;
  return WSAGetLastError() == WSAEWOULDBLOCK;
#elif defined(__PS3__)
  (void)rc;
  return net_errno == NET_EAGAIN || net_errno == NET_EWOULDBLOCK ||
         errno == EAGAIN || errno == EWOULDBLOCK;
#else
  (void)rc;
  return errno == EAGAIN || errno == EWOULDBLOCK;
#endif
}

MpxStatus mpx_sock_write(intptr_t socket_fd, const uint8_t *p, size_t n,
                         uint64_t deadline, size_t *sent) {
  Socket fd = (Socket)socket_fd;
  for (;;) {
    MpxStatus st = ready(fd, true, deadline);
    if (st != MPX_OK)
      return st;
    int flags = 0;
#ifdef MSG_NOSIGNAL
    flags = MSG_NOSIGNAL;
#endif
    int size = n > 16384 ? 16384 : (int)n;
    int rc = (int)SOCK(send)(fd, (const char *)p, size, flags);
    if (rc < 0) {
      if (!would_block(rc))
        return MPX_ERR_IO;
      if (!deadline)
        return MPX_ERR_INCOMPLETE;
      continue;
    }
    if (rc == 0)
      return MPX_ERR_IO;
    *sent = (size_t)rc;
    return MPX_OK;
  }
}

MpxStatus mpx_sock_read(intptr_t socket_fd, uint8_t *p, size_t cap,
                        uint64_t deadline, size_t *got) {
  Socket fd = (Socket)socket_fd;
  if (!cap)
    return MPX_ERR_CAPACITY;
  for (;;) {
    MpxStatus st = ready(fd, false, deadline);
    if (st != MPX_OK)
      return st;
    int n = (int)SOCK(recv)(fd, (char *)p, (int)cap, 0);
    if (n < 0) {
      if (!would_block(n))
        return MPX_ERR_IO;
      if (!deadline)
        return MPX_ERR_INCOMPLETE;
      continue;
    }
    *got = (size_t)n;
    return MPX_OK;
  }
}

static MpxStatus send_bytes(MpxSockConnection *conn, const uint8_t *p, size_t n,
                            uint64_t deadline, size_t *sent) {
  *sent = 0;
  while (*sent < n) {
    size_t count = 0;
    MpxStatus st;
    if (conn->tls) {
      uint32_t ms = remaining(deadline);
      if (deadline && !ms)
        return MPX_ERR_TIMEOUT;
      st = (conn->tls->send)(conn->tls->ctx, conn->session, p + *sent, n - *sent,
                           ms, &count);
    } else {
      st = mpx_sock_write(conn->fd, p + *sent, n - *sent, deadline, &count);
    }
    if (st != MPX_OK)
      return st;
    if (!count || count > n - *sent)
      return MPX_ERR_IO;
    *sent += count;
  }
  return MPX_OK;
}

static MpxStatus receive(MpxSockConnection *conn, uint8_t *p, size_t cap,
                         uint64_t deadline, size_t *got) {
  if (!cap)
    return MPX_ERR_CAPACITY;
  if (!conn->tls)
    return mpx_sock_read(conn->fd, p, cap, deadline, got);
  uint32_t ms = remaining(deadline);
  if (deadline && !ms)
    return MPX_ERR_TIMEOUT;
  MpxStatus st =
      (conn->tls->recv)(conn->tls->ctx, conn->session, p, cap, ms, got);
  return st == MPX_OK && *got > cap ? MPX_ERR_IO : st;
}

static void drop_kept(MpxSockNetContext *ctx) {
  if (ctx->kept.open)
    hangup(&ctx->kept.conn);
  ctx->kept.open = false;
}

/* The connection of the last request, if it was to this server and the server
 * is unlikely to have closed it. The caller owns it from here. */
static bool take_kept(MpxSockNetContext *ctx, const MpxUrlParts *url,
                      MpxSockConnection *out) {
  MpxSockKept *kept = &ctx->kept;
  uint8_t byte;
  size_t got;
  if (!kept->open)
    return false;
  if (kept->port != url->port || strcmp(kept->host, url->host) ||
      kept->conn.tls != (url->tls ? ctx->tls_ops : NULL) ||
      mpx_sock_now_ms() >= kept->until_ms ||
      /* Anything it says now is a goodbye, not the next answer. A TLS ticket is
       * not: the backend keeps those to itself. */
      receive(&kept->conn, &byte, 1, 0, &got) != MPX_ERR_INCOMPLETE) {
    drop_kept(ctx);
    return false;
  }
  *out = kept->conn;
  kept->open = false;
  return true;
}

static void keep(MpxSockNetContext *ctx, const MpxUrlParts *url,
                 const MpxSockConnection *conn) {
  /* A Plex server allows 20 seconds. */
  enum { IDLE_MS = 10000 };
  MpxSockKept *kept = &ctx->kept;
  kept->conn = *conn;
  kept->open = true;
  memcpy(kept->host, url->host, sizeof(kept->host));
  kept->port = url->port;
  kept->until_ms = mpx_sock_now_ms() + IDLE_MS;
}

typedef struct HttpAsk {
  const char *request;
  size_t request_len;
  const uint8_t *body;
  size_t body_len;
  bool head;
  uint8_t *buf;
  size_t cap;
  MpxHttpBodySink sink;
  void *sink_ctx;
} HttpAsk;

/* Sends a request and reads its answer, giving up when nothing comes for `quiet`
 * ms, unless that is 0. answered: some of it came. whole: all of it and nothing
 * more, and the server leaves the connection open. */
static MpxStatus exchange(MpxSockConnection *conn, const HttpAsk *ask,
                          uint64_t deadline, uint32_t quiet, MpxHttpResponse *resp,
                          bool *answered, bool *whole) {
  size_t sent, total = 0;
  *answered = *whole = false;
  MpxStatus st = send_bytes(conn, (const uint8_t *)ask->request,
                            ask->request_len, deadline, &sent);
  if (st == MPX_OK && ask->body_len)
    st = send_bytes(conn, ask->body, ask->body_len, deadline, &sent);
  MpxHttpParser parser;
  mpx_http_parser_init(&parser);
  bool rest = false;
  while (st == MPX_OK && !mpx_http_parser_is_complete(&parser)) {
    uint8_t chunk[4096];
    size_t got, used = 0, written = 0;
    const uint64_t silent = mpx_sock_now_ms() + quiet;
    st = receive(conn, chunk, sizeof(chunk),
                 quiet && silent < deadline ? silent : deadline, &got);
    if (st != MPX_OK)
      break;
    if (!got) {
      st = mpx_http_parser_finish_eof(&parser);
      parser.connection_close = true;
      break;
    }
    *answered = true;
    st = mpx_http_parser_feed(&parser, chunk, got, &used, chunk, got, &written);
    if (st != MPX_OK)
      break;
    rest = used < got;
    if (written > SIZE_MAX - total) {
      st = MPX_ERR_CAPACITY;
      break;
    }
    if (written && ask->sink && parser.status_code >= 200 &&
        parser.status_code < 300)
      st = ask->sink(ask->sink_ctx, chunk, written);
    if (ask->buf) {
      if (written > ask->cap - total) {
        st = MPX_ERR_BUFFER_TOO_SMALL;
        break;
      }
      memcpy(ask->buf + total, chunk, written);
    }
    total += written;
    if (parser.headers_complete && ask->head)
      break;
  }
  *whole = st == MPX_OK && mpx_http_parser_is_complete(&parser) && !rest &&
           !parser.connection_close && parser.http_major == 1 &&
           parser.http_minor >= 1;
  *resp = (MpxHttpResponse){parser.status_code, total, parser.date_unix_s};
  return st;
}

static MpxStatus http_transfer(void *v, const char *method, const char *url,
                               const char *headers, const uint8_t *body,
                               size_t n, uint8_t *buf, size_t cap,
                               MpxHttpBodySink sink, void *sink_ctx,
                               MpxHttpResponse *resp) {
  MpxSockNetContext *ctx = v;
  if (!ctx || !resp || !method || !*method ||
      method[strspn(method, "ABCDEFGHIJKLMNOPQRSTUVWXYZ")] || (!body && n) ||
      (!buf && cap))
    return MPX_ERR_INVALID_ARG;
  *resp = (MpxHttpResponse){0};
  MpxUrlParts parts;
  MpxStatus st = mpx_url_parse(url, &parts);
  if (st != MPX_OK)
    return st;
  if (parts.tls && !ctx->tls_ops)
    return MPX_ERR_UNSUPPORTED;
  if (parts.websocket)
    return MPX_ERR_INVALID_ARG;
  if (!headers)
    headers = "";
  size_t hlen = strlen(headers);
  bool add_crlf = hlen && (hlen < 2 || strcmp(headers + hlen - 2, "\r\n"));
  bool own = false; /* The caller wants a connection for this request alone. */
  for (const char *line = headers; *line;) {
    size_t length = strcspn(line, "\r\n");
    if (!length || !memchr(line, ':', length))
      return MPX_ERR_INVALID_ARG;
    own = own || (length == 17 && !memcmp(line, "Connection: close", 17));
    line += length;
    if (!*line)
      break;
    if (line[0] != '\r' || line[1] != '\n')
      return MPX_ERR_INVALID_ARG;
    line += 2;
  }
  /* What changes something is not sent twice, which a kept connection can call
   * for: the server may close it at the same moment. */
  const bool again = !strcmp(method, "GET") && !own;
  char request[3072];
  int len = snprintf(request, sizeof(request),
                     "%s %s HTTP/1.1\r\nHost: %s:%u\r\n%s"
                     "Content-Length: %lu\r\n%s%s\r\n",
                     method, parts.path, parts.host, (unsigned)parts.port,
                     again ? "Connection: keep-alive\r\n"
                     : own ? ""
                           : "Connection: close\r\n",
                     (unsigned long)n, headers, add_crlf ? "\r\n" : "");
  if (len < 0 || (size_t)len >= sizeof(request))
    return MPX_ERR_BUFFER_TOO_SMALL;
  uint64_t deadline = mpx_sock_now_ms() + ctx->timeout_ms;
  const HttpAsk ask = {.request = request,
                       .request_len = (size_t)len,
                       .body = body,
                       .body_len = n,
                       .head = !strcmp(method, "HEAD"),
                       .buf = buf,
                       .cap = cap,
                       .sink = sink,
                       .sink_ctx = sink_ctx};
  for (uint32_t quiet = again ? quiet_ms : 0u;;) {
    MpxSockConnection conn;
    const bool reused = again && take_kept(ctx, &parts, &conn);
    drop_kept(ctx);
    if (!reused) {
      st = dial(ctx, &parts, deadline, &conn);
      if (st != MPX_OK)
        return st;
    }
    bool answered, whole;
    st = exchange(&conn, &ask, deadline, quiet, resp, &answered, &whole);
    if (st == MPX_OK && whole && again) {
      keep(ctx, &parts, &conn);
      return st;
    }
    hangup(&conn);
    if (st == MPX_ERR_TIMEOUT && quiet && !answered &&
        mpx_sock_now_ms() < deadline) {
      quiet *= 2u;
      continue;
    }
    /* The server closed it just before. Nothing of this request was done. */
    if (reused && !answered && st != MPX_ERR_CANCELLED && st != MPX_ERR_TIMEOUT)
      continue;
    return st;
  }
}

static MpxStatus http_request(void *v, const char *method, const char *url,
                              const char *headers, const uint8_t *body,
                              size_t n, uint8_t *buf, size_t cap,
                              MpxHttpResponse *resp) {
  return http_transfer(v, method, url, headers, body, n, buf, cap, NULL, NULL,
                       resp);
}

static MpxStatus http_stream(void *v, const char *method, const char *url,
                             const char *headers, const uint8_t *body, size_t n,
                             MpxHttpBodySink sink, void *sink_ctx,
                             MpxHttpResponse *resp) {
  if (!sink)
    return MPX_ERR_INVALID_ARG;
  return http_transfer(v, method, url, headers, body, n, NULL, 0, sink,
                       sink_ctx, resp);
}

static bool valid_handle(MpxSockNetContext *ctx, uint32_t h) {
  return ctx && ctx->connected && ctx->ws_handle == h;
}

static void ws_disconnect(MpxSockNetContext *ctx) {
  if (ctx->connected)
    hangup(&ctx->ws);
  ctx->connected = ctx->fragmented = false;
  ctx->rx_len = ctx->message_len = ctx->pending_len = 0;
}

static MpxStatus ws_connect(void *v, const char *url, uint32_t *handle) {
  MpxSockNetContext *ctx = v;
  if (!ctx || !handle)
    return MPX_ERR_INVALID_ARG;
  MpxUrlParts parts;
  MpxStatus st = mpx_url_parse(url, &parts);
  if (st != MPX_OK)
    return st;
  if (parts.tls && !ctx->tls_ops)
    return MPX_ERR_UNSUPPORTED;
  if (!parts.websocket)
    return MPX_ERR_INVALID_ARG;
  if (ctx->connected)
    return MPX_ERR_CAPACITY;
  if (!ctx->random_bytes)
    return MPX_ERR_UNSUPPORTED;
  uint8_t nonce[16];
  char key[25];
  st = ctx->random_bytes(nonce, sizeof(nonce));
  if (st != MPX_OK)
    return st;
  mpx_ws_client_key(nonce, key);
  size_t n;
  st = mpx_ws_build_handshake(parts.host, parts.port, parts.path, key,
                              (char *)ctx->tx, sizeof(ctx->tx), &n);
  if (st != MPX_OK)
    return st;
  MpxSockConnection conn;
  uint64_t deadline = mpx_sock_now_ms() + ctx->timeout_ms;
  st = dial(ctx, &parts, deadline, &conn);
  if (st != MPX_OK)
    return st;
  size_t sent, used = 0, have = 0;
  st = send_bytes(&conn, ctx->tx, n, deadline, &sent);
  while (st == MPX_OK) {
    size_t got;
    st = receive(&conn, ctx->rx + have, sizeof(ctx->rx) - have, deadline, &got);
    if (st != MPX_OK)
      break;
    if (!got) {
      st = MPX_ERR_INCOMPLETE;
      break;
    }
    have += got;
    st = mpx_ws_verify_handshake(ctx->rx, have, key, &used);
    if (st != MPX_ERR_INCOMPLETE)
      break;
    st = MPX_OK;
  }
  if (st != MPX_OK) {
    hangup(&conn);
    return st;
  }
  ctx->rx_len = have - used;
  memmove(ctx->rx, ctx->rx + used, ctx->rx_len);
  ctx->connected = true;
  ctx->ws = conn;
  if (!++ctx->ws_handle)
    ctx->ws_handle = 1;
  *handle = ctx->ws_handle;
  return MPX_OK;
}

/* Keep a partial Pong queued if the TCP send buffer is full. */
static MpxStatus flush(MpxSockNetContext *ctx, uint64_t deadline) {
  size_t sent;
  MpxStatus st =
      send_bytes(&ctx->ws, ctx->tx, ctx->pending_len, deadline, &sent);
  ctx->pending_len -= sent;
  if (ctx->pending_len)
    memmove(ctx->tx, ctx->tx + sent, ctx->pending_len);
  return st;
}

static MpxStatus send_frame(MpxSockNetContext *ctx, uint8_t opcode,
                            const uint8_t *data, size_t n, uint64_t deadline) {
  MpxStatus st = flush(ctx, deadline);
  if (st != MPX_OK)
    return st;
  if (!ctx->random_bytes)
    return MPX_ERR_UNSUPPORTED;
  uint32_t mask;
  st = ctx->random_bytes((uint8_t *)&mask, sizeof(mask));
  if (st != MPX_OK)
    return st;
  st = mpx_ws_encode_frame(opcode, true, mask, data, n, ctx->tx,
                           sizeof(ctx->tx), &ctx->pending_len);
  return st == MPX_OK ? flush(ctx, deadline) : st;
}

static MpxStatus ws_send(void *v, uint32_t h, const uint8_t *data, size_t n) {
  MpxSockNetContext *ctx = v;
  if (!valid_handle(ctx, h) || (!data && n))
    return MPX_ERR_INVALID_ARG;
  if (n > MPX_SOCK_MESSAGE_MAX)
    return MPX_ERR_CAPACITY;
  MpxStatus st = send_frame(ctx, MPX_WS_TEXT, data, n,
                            mpx_sock_now_ms() + ctx->timeout_ms);
  if (st != MPX_OK)
    ws_disconnect(ctx);
  return st;
}

static MpxStatus poll_message(MpxSockNetContext *ctx, uint8_t *buf, size_t cap,
                              size_t *len) {
  MpxStatus st = flush(ctx, 0);
  if (st != MPX_OK)
    return st;
  bool read_once = false;
  while (ctx->fragmented || !ctx->message_len) {
    MpxWsFrame f;
    uint8_t control[125];
    bool ctl = ctx->rx_len && (ctx->rx[0] & 8);
    size_t used;
    st = mpx_ws_decode_frame(
        ctx->rx, ctx->rx_len, &f,
        ctl ? control : ctx->message + ctx->message_len,
        ctl ? sizeof(control) : sizeof(ctx->message) - ctx->message_len, &used);
    if (st == MPX_ERR_INCOMPLETE) {
      if (read_once)
        return st;
      read_once = true;
      size_t got;
      st = receive(&ctx->ws, ctx->rx + ctx->rx_len,
                   sizeof(ctx->rx) - ctx->rx_len, 0, &got);
      if (st != MPX_OK)
        return st;
      if (!got)
        return MPX_ERR_IO;
      ctx->rx_len += got;
      continue;
    }
    if (st == MPX_ERR_BUFFER_TOO_SMALL)
      return MPX_ERR_CAPACITY;
    if (st != MPX_OK || f.masked)
      return MPX_ERR_PROTOCOL;
    ctx->rx_len -= used;
    memmove(ctx->rx, ctx->rx + used, ctx->rx_len);
    if (ctl) {
      if (f.opcode == MPX_WS_CLOSE) {
        send_frame(ctx, MPX_WS_CLOSE, control, f.payload_len, 0);
        return MPX_ERR_NOT_FOUND;
      }
      if (f.opcode == MPX_WS_PING) {
        st = send_frame(ctx, MPX_WS_PONG, control, f.payload_len, 0);
        if (st != MPX_OK)
          return st;
      }
      continue;
    }
    if ((f.opcode == MPX_WS_CONTINUATION) != ctx->fragmented)
      return MPX_ERR_PROTOCOL;
    ctx->message_len += f.payload_len;
    ctx->fragmented = !f.fin;
    if (f.fin)
      break;
  }
  if (ctx->message_len > cap)
    return MPX_ERR_BUFFER_TOO_SMALL;
  memcpy(buf, ctx->message, ctx->message_len);
  *len = ctx->message_len;
  ctx->message_len = 0;
  return MPX_OK;
}

static MpxStatus ws_poll(void *v, uint32_t h, uint8_t *buf, size_t cap,
                         size_t *len) {
  MpxSockNetContext *ctx = v;
  if (!valid_handle(ctx, h) || !buf || !len)
    return MPX_ERR_INVALID_ARG;
  *len = 0;
  MpxStatus st = poll_message(ctx, buf, cap, len);
  if (st != MPX_OK && st != MPX_ERR_INCOMPLETE &&
      st != MPX_ERR_BUFFER_TOO_SMALL)
    ws_disconnect(ctx);
  return st;
}

static MpxStatus ws_close(void *v, uint32_t h) {
  MpxSockNetContext *ctx = v;
  if (!valid_handle(ctx, h))
    return MPX_ERR_INVALID_ARG;
  MpxStatus st = send_frame(ctx, MPX_WS_CLOSE, NULL, 0,
                            mpx_sock_now_ms() + ctx->timeout_ms);
  ws_disconnect(ctx);
  return st;
}

static void set_timeout(void *v, uint32_t ms) {
  MpxSockNetContext *ctx = v;
  if (ctx)
    ctx->timeout_ms = ms ? ms : ctx->default_timeout_ms;
}

MpxStatus mpx_sock_net_init(MpxSockNetContext *ctx, uint32_t ms,
                            MpxNetHal *out) {
  if (!ctx || !out)
    return MPX_ERR_INVALID_ARG;
#ifdef MPX_WINSOCK
  WSADATA data;
  if (WSAStartup(MAKEWORD(2, 2), &data))
    return MPX_ERR_IO;
#endif
  memset(ctx, 0, sizeof(*ctx));
  ctx->timeout_ms = ms ? ms : 5000;
  ctx->random_bytes = os_random;
  ctx->default_timeout_ms = ctx->timeout_ms;
  *out = (MpxNetHal){ctx,     http_request, ws_connect,  ws_send,
                     ws_poll, ws_close,     http_stream, set_timeout};
  return MPX_OK;
}

void mpx_sock_net_detach_tls(MpxSockNetContext *ctx) {
  drop_kept(ctx);
  ctx->tls_ops = NULL;
}

void mpx_sock_net_shutdown(MpxSockNetContext *ctx) {
  if (!ctx)
    return;
  ws_disconnect(ctx);
  drop_kept(ctx);
#ifdef MPX_WINSOCK
  WSACleanup();
#endif
}
