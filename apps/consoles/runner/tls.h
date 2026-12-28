#ifndef MPX_RUNNER_TLS_H
#define MPX_RUNNER_TLS_H

/* HTTPS for the runner: which certificates it trusts, and attaching Mbed TLS. Part of
 * ../console_app.h. */

#include "state.h"

#ifdef MPX_CONSOLE_TLS
/* MPX_ERR_NOT_FOUND means no override: mpx_tls_mbedtls_init(NULL, 0) uses
 * the system CA bundle on POSIX and the embedded mpx_ca_bundle.h roots
 * elsewhere. A broken override is an error rather than a silent fallback. */
static inline MpxStatus mpx_console_load_ca(MpxConsoleAppState *s,
                                            size_t *out_len) {
  *out_len = 0u;
#if defined(MPX_CONSOLE_POSIX)
  const char *pem = getenv("MPX_CONSOLE_CA_PEM");
  if (pem != NULL && pem[0] != '\0') {
    size_t n = strlen(pem);
    if (n >= sizeof(s->tls_ca_pem)) {
      return MPX_ERR_BUFFER_TOO_SMALL;
    }
    memcpy(s->tls_ca_pem, pem, n + 1u);
    *out_len = n + 1u;
    return MPX_OK;
  }
  const char *path = getenv("MPX_CONSOLE_CA_FILE");
  if (path != NULL && path[0] != '\0') {
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
      return MPX_ERR_IO;
    }
    size_t n = fread(s->tls_ca_pem, 1u, sizeof(s->tls_ca_pem) - 1u, file);
    bool complete = feof(file) != 0 && ferror(file) == 0;
    (void)fclose(file);
    if (!complete || n == 0u) {
      return n == 0u ? MPX_ERR_IO : MPX_ERR_BUFFER_TOO_SMALL;
    }
    s->tls_ca_pem[n] = '\0';
    *out_len = n + 1u;
    return MPX_OK;
  }
#elif defined(MPX_CONSOLE_CA_HEADER)
  /* A C string literal, for a test build's throwaway CA. */
  static const char pem[] =
#include MPX_CONSOLE_CA_HEADER
      ;
  _Static_assert(sizeof(pem) <= sizeof(s->tls_ca_pem), "the test CA is too big");
  memcpy(s->tls_ca_pem, pem, sizeof(pem));
  *out_len = sizeof(pem);
  return MPX_OK;
#else
  (void)s;
#endif
  return MPX_ERR_NOT_FOUND;
}

/* Attach before the first request so every request can use https/wss. */
static inline MpxStatus mpx_console_attach_tls(MpxConsoleAppState *s,
                                               MpxSockNetContext *net_ctx) {
  size_t len = 0u;
  MpxStatus st = mpx_console_load_ca(s, &len);
  bool override = st == MPX_OK;
  if (st == MPX_ERR_NOT_FOUND) {
    st = MPX_OK;
  }
  if (st == MPX_OK) {
    st = mpx_tls_mbedtls_init(&s->tls,
                              override ? (const uint8_t *)s->tls_ca_pem : NULL,
                              len, &s->tls_ops);
  }
  printf("MPX_TLS init=%d ca=%s\n", (int)st, override ? "override" : "default");
  if (st != MPX_OK) {
    printf("MPX_TLS https/wss unavailable; http/ws endpoints still work\n");
    return st;
  }
  s->tls_ready = true;
  net_ctx->tls_ops = &s->tls_ops;
  return MPX_OK;
}
#endif

#endif
