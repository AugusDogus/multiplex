#ifndef MPX_SOCK_HAL_H
#define MPX_SOCK_HAL_H
#include "mpx_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MpxUrlParts {
  bool tls, websocket;
  char host[256], path[1024];
  uint16_t port;
} MpxUrlParts;
MpxStatus mpx_url_parse(const char *url, MpxUrlParts *out);
MpxStatus mpx_parse_ipv4(const char *host, uint8_t out_octets[4]);

/* The socket HAL owns the nonblocking descriptor. A zero timeout requests
 * an immediate probe (MPX_ERR_INCOMPLETE if it would block). */
typedef struct MpxTlsOps {
  void *ctx;
  MpxStatus (*connect)(void *ctx, intptr_t sock_fd, const char *host,
                       uint32_t timeout_ms, void **out_session);
  MpxStatus (*send)(void *ctx, void *session, const uint8_t *buf, size_t len,
                    uint32_t timeout_ms, size_t *out_sent);
  MpxStatus (*recv)(void *ctx, void *session, uint8_t *buf, size_t cap,
                    uint32_t timeout_ms, size_t *out_got);
  void (*close)(void *ctx, void *session);
  /* The library's own number for why the last connect failed. Optional. */
  int32_t (*why)(void *ctx);
} MpxTlsOps;

typedef struct MpxSockConnection {
  intptr_t fd;
  const MpxTlsOps *tls;
  void *session;
} MpxSockConnection;

/* The connection of the last request, for the next one to the same server. */
typedef struct MpxSockKept {
  MpxSockConnection conn;
  bool open;
  char host[256];
  uint16_t port;
  uint64_t until_ms; /* Servers close one that stays idle. */
} MpxSockKept;

enum { MPX_SOCK_MESSAGE_MAX = 8192 };
/* One WebSocket per context. Operations on a context must be serialized.
 * Attach tls_ops after init and keep the ops and backend alive until shutdown.
 * Platforms without OS entropy supply random_bytes for WS nonces and masks.
 * resolve_ipv4 can replace the OS resolver (required for names on libbba). */
typedef struct MpxSockNetContext {
  uint32_t timeout_ms, default_timeout_ms, ws_handle;
  const MpxTlsOps *tls_ops;
  MpxSockConnection ws;
  bool connected, fragmented;
  /* The system's or the TLS library's own number for why the last connection was
   * not made, or 0. */
  int32_t last_error;
  MpxSockKept kept;
  MpxStatus (*random_bytes)(uint8_t *out, size_t len);
  MpxStatus (*resolve_ipv4)(const char *host, uint8_t out[4]);
  size_t rx_len, message_len, pending_len;
  uint8_t rx[MPX_SOCK_MESSAGE_MAX + 14], tx[MPX_SOCK_MESSAGE_MAX + 14];
  uint8_t message[MPX_SOCK_MESSAGE_MAX];
} MpxSockNetContext;

MpxStatus mpx_sock_net_init(MpxSockNetContext *ctx, uint32_t timeout_ms,
                            MpxNetHal *out_net);
/* Called about every frame while a request waits, so the interface keeps
 * moving. It must not use the network. Anything but MPX_OK ends the request
 * with MPX_ERR_CANCELLED. NULL removes it. */
void mpx_sock_set_idle(MpxStatus (*hook)(void *ctx), void *ctx);
/* How long the server may say nothing before a GET is given up. One that was not
 * answered at all is asked again on a new connection, with twice the patience
 * each time, until the time for the request is over. Only for what may be asked
 * twice. 0 waits for all of that time. */
void mpx_sock_set_quiet(uint32_t ms);
void mpx_sock_net_shutdown(MpxSockNetContext *ctx);
/* Takes the TLS backend away, and closes the connection that was kept with it.
 * Call before freeing a backend while the context goes on. */
void mpx_sock_net_detach_tls(MpxSockNetContext *ctx);
#if defined(__GAMECUBE__) || defined(__WII__)
/* Call after mpx_sock_net_init. IP strings require 16 bytes each. out_code is what
 * libogc answered. */
MpxStatus mpx_sock_net_init_libogc(MpxSockNetContext *ctx, bool use_dhcp,
                                   int max_retries, char *out_ip_str,
                                   char *out_gw_str, int32_t *out_code);
#endif
#ifdef __cplusplus
}
#endif
#endif
