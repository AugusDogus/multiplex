#ifndef MPX_XBOX_TLS_H
#define MPX_XBOX_TLS_H

#include "mpx_sock_hal.h"

/* Attaches Mbed TLS with the embedded roots (mpx_ca_bundle.h) and a seeded
 * random source to net. On failure net keeps no TLS and https/wss requests are
 * refused; they never fall back to cleartext. */
MpxStatus mpx_xbox_tls_init(MpxSockNetContext *net);

/* Call after the socket HAL has shut down. */
void mpx_xbox_tls_shutdown(void);

#endif /* MPX_XBOX_TLS_H */
