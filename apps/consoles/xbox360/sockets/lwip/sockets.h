#ifndef MPX_X360_LWIP_SOCKETS_H
#define MPX_X360_LWIP_SOCKETS_H

/*
 * The BSD calls mpx_sock_hal.c makes, over raw lwIP. libxenon builds lwIP
 * without its socket layer, so this directory comes before libxenon's in the
 * include path. x360_sockets.c implements it: TCP clients only, always
 * nonblocking, for the one thread that also runs lwIP.
 */
#include <stdint.h>
#include <sys/select.h>
#include <sys/time.h>

typedef uint32_t socklen_t;
struct in_addr {
  uint32_t s_addr;
};
struct sockaddr {
  uint16_t sa_family;
  char sa_data[14];
};
struct sockaddr_in {
  uint16_t sin_family;
  uint16_t sin_port;
  struct in_addr sin_addr;
  char sin_zero[8];
};

enum {
  AF_INET = 2,
  SOCK_STREAM = 1,
  SOL_SOCKET = 0xfff,
  SO_ERROR = 0x1007,
  FIONBIO = 0x667e
};

/* The Xenon is big-endian, like the network. */
static inline uint16_t htons(uint16_t v) { return v; }

int lwip_socket(int domain, int type, int protocol);
int lwip_connect(int fd, const struct sockaddr *addr, socklen_t len);
int lwip_send(int fd, const void *data, int len, int flags);
int lwip_recv(int fd, void *out, int cap, int flags);
int lwip_select(int nfds, fd_set *readable, fd_set *writable, fd_set *failed,
                struct timeval *timeout);
int lwip_getsockopt(int fd, int level, int name, void *value, socklen_t *len);
int lwip_ioctl(int fd, int request, int *value);
int lwip_close(int fd);

#endif /* MPX_X360_LWIP_SOCKETS_H */
