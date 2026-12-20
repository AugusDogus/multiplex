#ifndef MPX_TLS_MBEDTLS_H
#define MPX_TLS_MBEDTLS_H
#include "mpx_sock_hal.h"

#ifdef MPX_ENABLE_TLS
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MpxMbedTlsSession {
  mbedtls_ssl_context ssl;
  intptr_t fd;
  uint64_t deadline;
  bool active;
} MpxMbedTlsSession;

/* Caller-owned, serialized. One persistent WSS session and one HTTP request.
 * Mbed TLS manages its own internal allocations. */
typedef struct MpxMbedTlsContext {
  mbedtls_x509_crt ca;
  mbedtls_ssl_config config;
  MpxMbedTlsSession sessions[2];
} MpxMbedTlsContext;

/* Include the terminating NUL in ca_pem_len for a PEM bundle. NULL, 0 uses
 * the system CA file when available. Shut down the socket HAL before free. */
MpxStatus mpx_tls_mbedtls_init(MpxMbedTlsContext *ctx, const uint8_t *ca_pem,
                               size_t ca_pem_len, MpxTlsOps *out_ops);
void mpx_tls_mbedtls_free(MpxMbedTlsContext *ctx);

#ifdef __cplusplus
}
#endif
#endif
#endif
