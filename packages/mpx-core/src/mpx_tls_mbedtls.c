#include "mpx_tls_mbedtls.h"

#ifdef MPX_ENABLE_TLS
#include "mpx_sock_internal.h"
#include <psa/crypto.h>
#include <string.h>

#if MBEDTLS_VERSION_MAJOR == 3
static int psa_rng(void *ctx, unsigned char *out, size_t len) {
  (void)ctx;
  return psa_generate_random(out, len) == PSA_SUCCESS
             ? 0
             : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}
#endif

static int bio_result(MpxStatus st, size_t n, int want) {
  switch (st) {
  case MPX_OK:
    return (int)n;
  case MPX_ERR_INCOMPLETE:
    return want;
  case MPX_ERR_TIMEOUT:
    return MBEDTLS_ERR_SSL_TIMEOUT;
  default:
    return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
  }
}

static int bio_send(void *v, const unsigned char *buf, size_t len) {
  MpxMbedTlsSession *s = v;
  size_t n = 0;
  MpxStatus st = mpx_sock_write(s->fd, buf, len, s->deadline, &n);
  return bio_result(st, n, MBEDTLS_ERR_SSL_WANT_WRITE);
}

static int bio_recv(void *v, unsigned char *buf, size_t cap) {
  MpxMbedTlsSession *s = v;
  size_t n = 0;
  MpxStatus st = mpx_sock_read(s->fd, buf, cap, s->deadline, &n);
  return bio_result(st, n, MBEDTLS_ERR_SSL_WANT_READ);
}

static bool retry(int rc) {
  return rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE;
}

static MpxStatus tls_error(int rc) {
  if (retry(rc))
    return MPX_ERR_INCOMPLETE;
  return rc == MBEDTLS_ERR_SSL_TIMEOUT ? MPX_ERR_TIMEOUT : MPX_ERR_PROTOCOL;
}

static MpxStatus tls_connect(void *v, intptr_t fd, const char *host,
                             uint32_t ms, void **out) {
  MpxMbedTlsContext *ctx = v;
  MpxMbedTlsSession *s = &ctx->sessions[0];
  if (s->active)
    s = &ctx->sessions[1];
  if (s->active)
    return MPX_ERR_CAPACITY;
  *out = NULL;
  s->deadline = mpx_sock_now_ms() + ms;
  s->fd = fd;
  mbedtls_ssl_init(&s->ssl);
  int rc = mbedtls_ssl_setup(&s->ssl, &ctx->config);
  if (!rc)
    rc = mbedtls_ssl_set_hostname(&s->ssl, host);
  if (!rc) {
    mbedtls_ssl_set_bio(&s->ssl, s, bio_send, bio_recv, NULL);
    do {
      rc = mbedtls_ssl_handshake(&s->ssl);
    } while (retry(rc));
  }
  if (rc || mbedtls_ssl_get_verify_result(&s->ssl) != 0) {
    mbedtls_ssl_free(&s->ssl);
    return tls_error(rc);
  }
  s->active = true;
  *out = s;
  return MPX_OK;
}

static MpxStatus tls_send(void *ctx, void *session, const uint8_t *buf,
                          size_t len, uint32_t ms, size_t *sent) {
  (void)ctx;
  MpxMbedTlsSession *s = session;
  s->deadline = ms ? mpx_sock_now_ms() + ms : 0;
  int rc;
  do {
    rc = mbedtls_ssl_write(&s->ssl, buf, len);
  } while (ms && retry(rc));
  if (rc <= 0)
    return tls_error(rc);
  *sent = (size_t)rc;
  return MPX_OK;
}

static MpxStatus tls_recv(void *ctx, void *session, uint8_t *buf, size_t cap,
                          uint32_t ms, size_t *got) {
  (void)ctx;
  MpxMbedTlsSession *s = session;
  s->deadline = ms ? mpx_sock_now_ms() + ms : 0;
  int rc;
  do {
    rc = mbedtls_ssl_read(&s->ssl, buf, cap);
  } while ((ms && retry(rc)) ||
           rc == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET);
  if (rc == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
    *got = 0;
    return MPX_OK;
  }
  /* A bare TCP EOF is not an authenticated end of a close-delimited body. */
  if (rc <= 0)
    return tls_error(rc);
  *got = (size_t)rc;
  return MPX_OK;
}

static void tls_close(void *ctx, void *session) {
  (void)ctx;
  MpxMbedTlsSession *s = session;
  s->deadline = 0;
  (void)mbedtls_ssl_close_notify(&s->ssl);
  mbedtls_ssl_free(&s->ssl);
  s->active = false;
}

void mpx_tls_mbedtls_free(MpxMbedTlsContext *ctx) {
  if (!ctx)
    return;
  for (size_t i = 0; i < 2; ++i)
    if (ctx->sessions[i].active)
      tls_close(ctx, &ctx->sessions[i]);
  mbedtls_ssl_config_free(&ctx->config);
  mbedtls_x509_crt_free(&ctx->ca);
}

static MpxStatus load_ca(mbedtls_x509_crt *ca, const uint8_t *pem, size_t len) {
  if (pem) {
    if (pem[len - 1] == 0)
      return mbedtls_x509_crt_parse(ca, pem, len) == 0 ? MPX_OK : MPX_ERR_PARSE;
    /* Also accept a single PEM read as raw bytes without a trailing NUL. */
    unsigned char cert[8192];
    if (len >= sizeof(cert))
      return MPX_ERR_BUFFER_TOO_SMALL;
    memcpy(cert, pem, len);
    cert[len] = 0;
    return mbedtls_x509_crt_parse(ca, cert, len + 1) == 0 ? MPX_OK
                                                          : MPX_ERR_PARSE;
  }
#if defined(MBEDTLS_FS_IO) && (defined(__unix__) || defined(__APPLE__))
  return mbedtls_x509_crt_parse_file(ca,
                                     "/etc/ssl/certs/ca-certificates.crt") >= 0
             ? MPX_OK
             : MPX_ERR_IO;
#else
  return MPX_ERR_UNSUPPORTED;
#endif
}

MpxStatus mpx_tls_mbedtls_init(MpxMbedTlsContext *ctx, const uint8_t *pem,
                               size_t len, MpxTlsOps *ops) {
  if (!ctx || !ops || (!pem && len) || (pem && !len))
    return MPX_ERR_INVALID_ARG;
  *ops = (MpxTlsOps){0};
  memset(ctx, 0, sizeof(*ctx));
  if (psa_crypto_init() != PSA_SUCCESS)
    return MPX_ERR_IO;
  mbedtls_x509_crt_init(&ctx->ca);
  mbedtls_ssl_config_init(&ctx->config);
  MpxStatus st = load_ca(&ctx->ca, pem, len);
  if (st == MPX_OK &&
      mbedtls_ssl_config_defaults(&ctx->config, MBEDTLS_SSL_IS_CLIENT,
                                  MBEDTLS_SSL_TRANSPORT_STREAM,
                                  MBEDTLS_SSL_PRESET_DEFAULT))
    st = MPX_ERR_IO;
  if (st != MPX_OK) {
    mpx_tls_mbedtls_free(ctx);
    return st;
  }
#if MBEDTLS_VERSION_MAJOR == 3
  mbedtls_ssl_conf_rng(&ctx->config, psa_rng, NULL);
#endif
  mbedtls_ssl_conf_authmode(&ctx->config, MBEDTLS_SSL_VERIFY_REQUIRED);
  mbedtls_ssl_conf_ca_chain(&ctx->config, &ctx->ca, NULL);
  *ops = (MpxTlsOps){ctx, tls_connect, tls_send, tls_recv, tls_close};
  return MPX_OK;
}
#endif
