#ifndef MPX_TLS_MBEDTLS_H
#define MPX_TLS_MBEDTLS_H
#include "mpx_sock_hal.h"

#ifdef MPX_ENABLE_TLS
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#if MBEDTLS_VERSION_MAJOR == 3 && defined(MBEDTLS_NO_PLATFORM_ENTROPY) &&      \
    (defined(__GAMECUBE__) || defined(__WII__))
#define MPX_TLS_GX_DRBG
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MpxMbedTlsSession {
  mbedtls_ssl_context ssl;
  intptr_t fd;
  uint64_t deadline;
  MpxStatus transport; /* Why the socket failed. Mbed TLS cannot carry it. */
  bool active;
} MpxMbedTlsSession;

/* A finished TLS 1.2 handshake to pick up again. A full one costs a slow
 * console most of a second, and not every request finds a connection open. */
typedef struct MpxMbedTlsResume {
  char host[128]; /* Whose certificate was checked; empty while unused. */
  mbedtls_ssl_session session;
  uint32_t used;
} MpxMbedTlsResume;

enum { MPX_MBEDTLS_RESUME_HOSTS = 4 };

/* Caller-owned, serialized. One persistent WSS session and one HTTP request.
 * Mbed TLS manages its own internal allocations. */
typedef struct MpxMbedTlsContext {
  mbedtls_x509_crt ca;
  mbedtls_ssl_config config;
#ifdef MPX_TLS_GX_DRBG
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context drbg;
#endif
  MpxMbedTlsSession sessions[2];
  MpxMbedTlsResume resume[MPX_MBEDTLS_RESUME_HOSTS];
  uint32_t handshakes;
  int32_t why; /* What Mbed TLS said when the last connect failed. */
} MpxMbedTlsContext;

/* Include the terminating NUL in ca_pem_len for zero-copy PEM input.
 * Unterminated input is limited to 8192 bytes. NULL, 0 uses the system CA
 * file on POSIX and embedded roots elsewhere. Shut down the socket HAL
 * before free. */
MpxStatus mpx_tls_mbedtls_init(MpxMbedTlsContext *ctx, const uint8_t *ca_pem,
                               size_t ca_pem_len, MpxTlsOps *out_ops);
#ifdef MPX_TLS_GX_DRBG
/* Supply a strong entropy source when the library lacks hardware or NV
 * entropy. The callback and its data must remain valid through TLS shutdown. */
MpxStatus mpx_tls_mbedtls_init_gx(MpxMbedTlsContext *ctx, const uint8_t *ca_pem,
                                  size_t ca_pem_len, MpxTlsOps *out_ops,
                                  mbedtls_entropy_f_source_ptr source,
                                  void *data);
#endif
void mpx_tls_mbedtls_free(MpxMbedTlsContext *ctx);
/* Connections made since the start, and how many needed a whole handshake. */
void mpx_tls_mbedtls_counts(uint32_t *connections, uint32_t *whole);

#ifdef __cplusplus
}
#endif
#endif
#endif
