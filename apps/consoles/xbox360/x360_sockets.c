/*
 * TCP client sockets and DNS over libxenon's raw lwIP 1.4.1. Clean-room MIT
 * C11 implementation (zero malloc).
 */
#include "sockets/lwip/netdb.h"
#include "sockets/lwip/sockets.h"

#include <errno.h>
#include <lwip/tcp.h>
#include <lwip/udp.h>
#include <network/network.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>

enum {
  /* An HTTP request, the Watch Together socket, and one to spare for each. */
  X360_SOCKETS = 4,
  X360_WRITE_MAX = 0x7fff,
  DNS_PORT = 53,
  DNS_QUERY_MAX = 12 + 255 + 1 + 4,
  DNS_REPLY_MAX = 512,
  DNS_TRIES = 3,
  DNS_TIMEOUT_MS = 2000
};

typedef struct X360Socket {
  bool used, connected, finished; /* finished: the server sent its last byte */
  int error;                      /* errno value, once the connection failed */
  struct tcp_pcb *pcb;            /* NULL before connect and after a failure */
  struct pbuf *received;          /* not read yet, oldest first */
  uint16_t offset;                /* read already from the first pbuf */
} X360Socket;

static X360Socket g_sockets[X360_SOCKETS];

static uint64_t now_ms(void) {
  struct timespec t;
  return clock_gettime(CLOCK_MONOTONIC, &t) == 0
             ? (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u
             : 0u;
}

static X360Socket *socket_at(int fd) {
  return fd >= 0 && fd < X360_SOCKETS && g_sockets[fd].used ? &g_sockets[fd]
                                                            : NULL;
}

static int fail(int error) {
  errno = error;
  return -1;
}

static err_t on_connected(void *arg, struct tcp_pcb *pcb, err_t err) {
  X360Socket *s = arg;
  (void)pcb;
  s->connected = err == ERR_OK;
  return ERR_OK;
}

static err_t on_received(void *arg, struct tcp_pcb *pcb, struct pbuf *p,
                         err_t err) {
  X360Socket *s = arg;
  (void)pcb;
  if (p == NULL) {
    s->finished = true;
    return ERR_OK;
  }
  if (err != ERR_OK) {
    pbuf_free(p);
    return err;
  }
  if (s->received == NULL) {
    s->received = p;
  } else {
    pbuf_cat(s->received, p);
  }
  return ERR_OK;
}

/* lwIP has freed the pcb already. */
static void on_failed(void *arg, err_t err) {
  X360Socket *s = arg;
  s->pcb = NULL;
  s->error = err == ERR_RST && !s->connected ? ECONNREFUSED : ECONNRESET;
}

int lwip_socket(int domain, int type, int protocol) {
  if (domain != AF_INET || type != SOCK_STREAM || protocol != 0) {
    return fail(EINVAL);
  }
  for (int fd = 0; fd < X360_SOCKETS; ++fd) {
    X360Socket *s = &g_sockets[fd];
    if (s->used) {
      continue;
    }
    struct tcp_pcb *pcb = tcp_new();
    if (pcb == NULL) {
      return fail(ENOMEM);
    }
    *s = (X360Socket){.used = true, .pcb = pcb};
    tcp_arg(pcb, s);
    tcp_recv(pcb, on_received);
    tcp_err(pcb, on_failed);
    return fd;
  }
  return fail(EMFILE);
}

int lwip_connect(int fd, const struct sockaddr *addr, socklen_t len) {
  X360Socket *s = socket_at(fd);
  struct sockaddr_in to;
  if (s == NULL || s->pcb == NULL || addr == NULL || len != sizeof(to)) {
    return fail(EINVAL);
  }
  memcpy(&to, addr, sizeof(to));
  ip_addr_t ip = {to.sin_addr.s_addr};
  return tcp_connect(s->pcb, &ip, to.sin_port, on_connected) == ERR_OK
             ? fail(EINPROGRESS)
             : fail(ENOBUFS);
}

int lwip_send(int fd, const void *data, int len, int flags) {
  X360Socket *s = socket_at(fd);
  (void)flags;
  if (s == NULL || data == NULL || len < 0) {
    return fail(EINVAL);
  }
  if (s->pcb == NULL || !s->connected) {
    return fail(s->error != 0 ? s->error : ENOTCONN);
  }
  int room = tcp_sndbuf(s->pcb);
  int n = len < room ? len : room;
  n = n < X360_WRITE_MAX ? n : X360_WRITE_MAX;
  if (n == 0 && len > 0) {
    return fail(EWOULDBLOCK);
  }
  err_t err = tcp_write(s->pcb, data, (u16_t)n, TCP_WRITE_FLAG_COPY);
  if (err == ERR_MEM) {
    /* Acknowledgements free the queue. */
    (void)tcp_output(s->pcb);
    return fail(EWOULDBLOCK);
  }
  if (err != ERR_OK) {
    return fail(EIO);
  }
  (void)tcp_output(s->pcb);
  return n;
}

int lwip_recv(int fd, void *out, int cap, int flags) {
  X360Socket *s = socket_at(fd);
  (void)flags;
  if (s == NULL || out == NULL || cap < 0) {
    return fail(EINVAL);
  }
  int done = 0;
  while (s->received != NULL && done < cap) {
    struct pbuf *p = s->received;
    int left = p->len - s->offset;
    int n = left < cap - done ? left : cap - done;
    memcpy((uint8_t *)out + done, (const uint8_t *)p->payload + s->offset,
           (size_t)n);
    done += n;
    s->offset = (uint16_t)(s->offset + n);
    if (s->offset == p->len) {
      s->received = p->next;
      s->offset = 0u;
      if (p->next != NULL) {
        pbuf_ref(p->next);
      }
      pbuf_free(p);
    }
  }
  if (done > 0) {
    if (s->pcb != NULL) {
      tcp_recved(s->pcb, (u16_t)done);
    }
    return done;
  }
  if (cap == 0 || s->finished) {
    return 0;
  }
  return fail(s->error != 0 ? s->error : EWOULDBLOCK);
}

static bool can_read(const X360Socket *s) {
  return s->received != NULL || s->finished || s->error != 0;
}

/* A failed connect is writable; SO_ERROR then says why. */
static bool can_write(const X360Socket *s) {
  return s->error != 0 ||
         (s->connected && s->pcb != NULL && tcp_sndbuf(s->pcb) > 0);
}

int lwip_select(int nfds, fd_set *readable, fd_set *writable, fd_set *failed,
                struct timeval *timeout) {
  fd_set want_read, want_write;
  FD_ZERO(&want_read);
  FD_ZERO(&want_write);
  if (readable != NULL) {
    want_read = *readable;
  }
  if (writable != NULL) {
    want_write = *writable;
  }
  if (failed != NULL) {
    FD_ZERO(failed);
  }
  const uint64_t wait_ms = timeout == NULL
                               ? UINT64_MAX
                               : (uint64_t)timeout->tv_sec * 1000u +
                                     (uint64_t)timeout->tv_usec / 1000u;
  const uint64_t begin = now_ms();
  for (;;) {
    network_poll();
    int count = 0;
    for (int fd = 0; fd < nfds; ++fd) {
      const X360Socket *s = socket_at(fd);
      const bool read = FD_ISSET(fd, &want_read) && s != NULL && can_read(s);
      const bool write = FD_ISSET(fd, &want_write) && s != NULL && can_write(s);
      if (readable != NULL && !read) {
        FD_CLR(fd, readable);
      } else if (read) {
        FD_SET(fd, readable);
      }
      if (writable != NULL && !write) {
        FD_CLR(fd, writable);
      } else if (write) {
        FD_SET(fd, writable);
      }
      count += read + write;
    }
    if (count > 0 || now_ms() - begin >= wait_ms) {
      return count;
    }
  }
}

int lwip_getsockopt(int fd, int level, int name, void *value, socklen_t *len) {
  X360Socket *s = socket_at(fd);
  if (s == NULL || level != SOL_SOCKET || name != SO_ERROR || value == NULL ||
      len == NULL || *len < sizeof(int)) {
    return fail(EINVAL);
  }
  memcpy(value, &s->error, sizeof(int));
  *len = sizeof(int);
  return 0;
}

int lwip_ioctl(int fd, int request, int *value) {
  return socket_at(fd) != NULL && request == (int)FIONBIO && value != NULL &&
                 *value != 0
             ? 0
             : fail(EINVAL);
}

int lwip_close(int fd) {
  X360Socket *s = socket_at(fd);
  if (s == NULL) {
    return fail(EBADF);
  }
  if (s->received != NULL) {
    pbuf_free(s->received);
  }
  if (s->pcb != NULL) {
    tcp_arg(s->pcb, NULL);
    tcp_recv(s->pcb, NULL);
    tcp_err(s->pcb, NULL);
    /* An orderly close needs memory for the FIN. */
    if (tcp_close(s->pcb) != ERR_OK) {
      tcp_abort(s->pcb);
    }
  }
  *s = (X360Socket){0};
  return 0;
}

/* ---- DNS ---- */

typedef struct DnsReply {
  uint8_t data[DNS_REPLY_MAX];
  size_t len;
} DnsReply;

static void on_dns(void *arg, struct udp_pcb *pcb, struct pbuf *p,
                   ip_addr_t *from, u16_t port) {
  DnsReply *reply = arg;
  (void)pcb;
  (void)from;
  (void)port;
  if (reply->len == 0u) {
    reply->len = pbuf_copy_partial(p, reply->data, sizeof(reply->data), 0);
  }
  pbuf_free(p);
}

/* Returns the length of the query, or 0 for a name DNS cannot carry. */
static size_t dns_query(uint8_t out[DNS_QUERY_MAX], uint16_t id,
                        const char *name) {
  memset(out, 0, DNS_QUERY_MAX);
  out[0] = (uint8_t)(id >> 8);
  out[1] = (uint8_t)id;
  out[2] = 1u; /* recursion desired */
  out[5] = 1u; /* one question */
  size_t at = 12u;
  while (*name != '\0') {
    size_t n = strcspn(name, ".");
    if (n == 0u || n > 63u || at + n + 6u > DNS_QUERY_MAX) {
      return 0u;
    }
    out[at++] = (uint8_t)n;
    memcpy(out + at, name, n);
    at += n;
    name += n;
    name += *name == '.';
  }
  out[at + 2u] = out[at + 4u] = 1u; /* type A, class IN */
  return at + 5u;
}

static size_t skip_name(const DnsReply *r, size_t at) {
  while (at < r->len) {
    uint8_t n = r->data[at++];
    if (n == 0u) {
      return at;
    }
    if ((n & 0xc0u) == 0xc0u) {
      return at + 1u;
    }
    at += n;
  }
  return r->len;
}

/* The first address in a reply that answers exactly this query. */
static bool dns_address(const DnsReply *r, const uint8_t *query, size_t len,
                        uint8_t out[4]) {
  const uint8_t *d = r->data;
  if (r->len < len || memcmp(d, query, 2u) != 0 || (d[2] & 0xfau) != 0x80u ||
      (d[3] & 15u) != 0u || memcmp(d + 4, query + 4, 2u) != 0 ||
      memcmp(d + 12, query + 12, len - 12u) != 0) {
    return false;
  }
  size_t at = len;
  for (unsigned left = (unsigned)d[6] << 8 | d[7]; left > 0u; --left) {
    at = skip_name(r, at);
    if (at + 10u > r->len) {
      return false;
    }
    const uint8_t *rr = d + at;
    size_t size = (size_t)rr[8] << 8 | rr[9];
    at += 10u + size;
    if (at > r->len) {
      return false;
    }
    if (rr[0] == 0u && rr[1] == 1u && rr[2] == 0u && rr[3] == 1u &&
        size == 4u) {
      memcpy(out, rr + 10, 4u);
      return true;
    }
  }
  return false;
}

static bool dns_exchange(struct udp_pcb *pcb, const uint8_t *query, size_t len,
                         DnsReply *reply) {
  struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)len, PBUF_RAM);
  if (p == NULL) {
    return false;
  }
  err_t err = pbuf_take(p, query, (u16_t)len);
  if (err == ERR_OK) {
    err = udp_send(pcb, p);
  }
  pbuf_free(p);
  const uint64_t begin = now_ms();
  while (err == ERR_OK && reply->len == 0u &&
         now_ms() - begin < DNS_TIMEOUT_MS) {
    network_poll();
  }
  return reply->len > 0u;
}

struct hostent *lwip_gethostbyname(const char *name) {
  static uint8_t address[4];
  static char *addresses[2];
  static struct hostent host;
  static DnsReply reply;
  uint8_t query[DNS_QUERY_MAX];
  struct udp_pcb *pcb = udp_new();
  if (pcb == NULL) {
    return NULL;
  }
  bool found = false;
  udp_recv(pcb, on_dns, &reply);
  if (udp_connect(pcb, &netif.gw, DNS_PORT) == ERR_OK) {
    for (int i = 0; i < DNS_TRIES && !found; ++i) {
      size_t len = dns_query(query, (uint16_t)__builtin_ppc_get_timebase(), name);
      if (len == 0u) {
        break;
      }
      reply.len = 0u;
      found = dns_exchange(pcb, query, len, &reply) &&
              dns_address(&reply, query, len, address);
    }
  }
  udp_remove(pcb);
  if (!found) {
    return NULL;
  }
  addresses[0] = (char *)address;
  host = (struct hostent){(int)sizeof(address), addresses};
  return &host;
}
