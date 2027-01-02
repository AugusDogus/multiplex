#include "mpx_tls_mbedtls.h"

#ifdef MPX_ENABLE_TLS
#include "mpx_ca_bundle.h"
#include "mpx_sock_internal.h"
#include <psa/crypto.h>
#include <string.h>

#ifdef MPX_TLS_GX_DRBG
#include <network.h>
#include <ogc/lwp_watchdog.h>

#ifdef MBEDTLS_PLATFORM_MS_TIME_ALT
mbedtls_ms_time_t mbedtls_ms_time(void) {
  return (mbedtls_ms_time_t)ticks_to_millisecs(gettime());
}
#endif

static MpxStatus seed_gx(MpxMbedTlsContext *ctx,
                         mbedtls_entropy_f_source_ptr source, void *data) {
  mbedtls_entropy_init(&ctx->entropy);
  mbedtls_ctr_drbg_init(&ctx->drbg);
  if (source && mbedtls_entropy_add_source(&ctx->entropy, source, data, 32,
                                           MBEDTLS_ENTROPY_SOURCE_STRONG))
    return MPX_ERR_IO;
  /* Clock samples and a device MAC personalize the DRBG. They are observable
   * and cannot be counted toward the strong entropy requirement. */
  uint8_t personal[18];
  uint64_t time = gettime();
  if (net_get_mac_address(personal) < 0)
    return MPX_ERR_IO;
  uint32_t tick = gettick();
  memcpy(personal + 6, &time, sizeof(time));
  memcpy(personal + 14, &tick, sizeof(tick));
  if (mbedtls_ctr_drbg_seed(&ctx->drbg, mbedtls_entropy_func, &ctx->entropy,
                            personal, sizeof(personal)))
    return MPX_ERR_IO;
  return MPX_OK;
}
#elif MBEDTLS_VERSION_MAJOR == 3
static int psa_rng(void *ctx, unsigned char *out, size_t len) {
  (void)ctx;
  return psa_generate_random(out, len) == PSA_SUCCESS
             ? 0
             : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}
#endif

static int bio_result(MpxMbedTlsSession *s, MpxStatus st, size_t n, int want) {
  switch (st) {
  case MPX_OK:
    return (int)n;
  case MPX_ERR_INCOMPLETE:
    return want;
  case MPX_ERR_TIMEOUT:
    return MBEDTLS_ERR_SSL_TIMEOUT;
  default:
    s->transport = st;
    return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
  }
}

static int bio_send(void *v, const unsigned char *buf, size_t len) {
  MpxMbedTlsSession *s = v;
  size_t n = 0;
  MpxStatus st = mpx_sock_write(s->fd, buf, len, s->deadline, &n);
  return bio_result(s, st, n, MBEDTLS_ERR_SSL_WANT_WRITE);
}

static int bio_recv(void *v, unsigned char *buf, size_t cap) {
  MpxMbedTlsSession *s = v;
  size_t n = 0;
  MpxStatus st = mpx_sock_read(s->fd, buf, cap, s->deadline, &n);
  return bio_result(s, st, n, MBEDTLS_ERR_SSL_WANT_READ);
}

static bool retry(int rc) {
  return rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE;
}

static MpxStatus tls_error(const MpxMbedTlsSession *s, int rc) {
  if (retry(rc))
    return MPX_ERR_INCOMPLETE;
  if (rc == MBEDTLS_ERR_SSL_INTERNAL_ERROR && s->transport != MPX_OK)
    return s->transport;
  return rc == MBEDTLS_ERR_SSL_TIMEOUT ? MPX_ERR_TIMEOUT : MPX_ERR_PROTOCOL;
}

static MpxMbedTlsResume *find_resume(MpxMbedTlsContext *ctx,
                                     const char *host) {
  for (size_t i = 0; i < MPX_MBEDTLS_RESUME_HOSTS; ++i)
    if (!strcmp(ctx->resume[i].host, host))
      return &ctx->resume[i];
  return NULL;
}

static void forget_resume(MpxMbedTlsResume *r) {
  if (r->host[0] != '\0')
    mbedtls_ssl_session_free(&r->session);
  memset(r, 0, sizeof(*r));
}

/* Keeps the session of a host whose certificate has been checked, under that
 * host's name only: picking it up again does not check the name. */
static void save_resume(MpxMbedTlsContext *ctx, const char *host,
                        const mbedtls_ssl_context *ssl) {
  const size_t len = strlen(host);
  if (strcmp(mbedtls_ssl_get_version(ssl), "TLSv1.2") != 0 ||
      len == 0 || len >= sizeof(ctx->resume[0].host))
    return;
  MpxMbedTlsResume *r = find_resume(ctx, host);
  if (r == NULL) {
    r = &ctx->resume[0]; /* An unused one, or the one unused for longest. */
    for (size_t i = 1; i < MPX_MBEDTLS_RESUME_HOSTS; ++i)
      if (ctx->resume[i].used < r->used)
        r = &ctx->resume[i];
  }
  forget_resume(r);
  mbedtls_ssl_session_init(&r->session);
  if (mbedtls_ssl_get_session(ssl, &r->session) != 0) {
    mbedtls_ssl_session_free(&r->session);
    return;
  }
  memcpy(r->host, host, len + 1);
  r->used = ++ctx->handshakes;
}

static uint32_t connections, whole_handshakes;

void mpx_tls_mbedtls_counts(uint32_t *made, uint32_t *whole) {
  *made = connections;
  *whole = whole_handshakes;
}

/* Certificates are only checked in a whole handshake. This looks on. */
static int count_check(void *ctx, mbedtls_x509_crt *cert, int depth,
                       uint32_t *flags) {
  (void)ctx, (void)cert, (void)flags;
  whole_handshakes += depth == 0;
  return 0;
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
  s->transport = MPX_OK;
  MpxMbedTlsResume *saved = find_resume(ctx, host);
  mbedtls_ssl_init(&s->ssl);
  int rc = mbedtls_ssl_setup(&s->ssl, &ctx->config);
  if (!rc)
    rc = mbedtls_ssl_set_hostname(&s->ssl, host);
  if (!rc) {
    mbedtls_ssl_set_bio(&s->ssl, s, bio_send, bio_recv, NULL);
    /* The server may still ask for a full handshake. */
    if (saved != NULL && mbedtls_ssl_set_session(&s->ssl, &saved->session) != 0)
      rc = MBEDTLS_ERR_SSL_INTERNAL_ERROR;
  }
  if (!rc) {
    do {
      rc = mbedtls_ssl_handshake(&s->ssl);
    } while (retry(rc));
  }
  if (rc || mbedtls_ssl_get_verify_result(&s->ssl) != 0) {
    mbedtls_ssl_free(&s->ssl);
    if (saved != NULL)
      forget_resume(saved);
    ctx->why = rc;
    return tls_error(s, rc);
  }
  save_resume(ctx, host, &s->ssl);
  connections++;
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
    /* It first finishes with a ticket that an earlier look has come across. */
  } while ((ms && retry(rc)) ||
           rc == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET);
  if (rc <= 0)
    return tls_error(s, rc);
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
    return tls_error(s, rc);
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

static int32_t tls_why(void *ctx) { return ((MpxMbedTlsContext *)ctx)->why; }

void mpx_tls_mbedtls_free(MpxMbedTlsContext *ctx) {
  if (!ctx)
    return;
  for (size_t i = 0; i < 2; ++i)
    if (ctx->sessions[i].active)
      tls_close(ctx, &ctx->sessions[i]);
  for (size_t i = 0; i < MPX_MBEDTLS_RESUME_HOSTS; ++i)
    forget_resume(&ctx->resume[i]);
  mbedtls_ssl_config_free(&ctx->config);
  mbedtls_x509_crt_free(&ctx->ca);
#ifdef MPX_TLS_GX_DRBG
  mbedtls_ctr_drbg_free(&ctx->drbg);
  mbedtls_entropy_free(&ctx->entropy);
#endif
}

/* Keep the scratch array off the zero-copy path on small console stacks. */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
static MpxStatus parse_unterminated(mbedtls_x509_crt *ca, const uint8_t *pem,
                                    size_t len) {
  unsigned char cert[8193];
  if (len >= sizeof(cert))
    return MPX_ERR_INVALID_ARG;
  memcpy(cert, pem, len);
  cert[len] = 0;
  return mbedtls_x509_crt_parse(ca, cert, len + 1) == 0 ? MPX_OK
                                                        : MPX_ERR_PARSE;
}

static MpxStatus load_ca(mbedtls_x509_crt *ca, const uint8_t *pem, size_t len) {
  if (pem) {
    if (pem[len - 1] == 0)
      return mbedtls_x509_crt_parse(ca, pem, len) == 0 ? MPX_OK : MPX_ERR_PARSE;
    return parse_unterminated(ca, pem, len);
  }
#if defined(MBEDTLS_FS_IO) && (defined(__unix__) || defined(__APPLE__))
  static const char *const paths[] = {"/etc/ssl/certs/ca-certificates.crt",
                                      "/etc/pki/tls/certs/ca-bundle.crt",
                                      "/etc/ssl/cert.pem"};
  for (size_t i = 0; i < sizeof(paths) / sizeof(*paths); ++i)
    if (mbedtls_x509_crt_parse_file(ca, paths[i]) >= 0)
      return MPX_OK;
#endif
  return mbedtls_x509_crt_parse(ca, mpx_default_ca_bundle_pem(),
                                sizeof(MPX_DEFAULT_CA_BUNDLE_PEM)) == 0
             ? MPX_OK
             : MPX_ERR_PARSE;
}

#ifdef MPX_TLS_GX_DRBG
MpxStatus mpx_tls_mbedtls_init(MpxMbedTlsContext *ctx, const uint8_t *pem,
                               size_t len, MpxTlsOps *ops) {
  return mpx_tls_mbedtls_init_gx(ctx, pem, len, ops, NULL, NULL);
}

MpxStatus mpx_tls_mbedtls_init_gx(MpxMbedTlsContext *ctx, const uint8_t *pem,
                                  size_t len, MpxTlsOps *ops,
                                  mbedtls_entropy_f_source_ptr source,
                                  void *data)
#else
MpxStatus mpx_tls_mbedtls_init(MpxMbedTlsContext *ctx, const uint8_t *pem,
                               size_t len, MpxTlsOps *ops)
#endif
{
  if (!ctx || !ops || (!pem && len) || (pem && !len))
    return MPX_ERR_INVALID_ARG;
  *ops = (MpxTlsOps){0};
  memset(ctx, 0, sizeof(*ctx));
  mbedtls_x509_crt_init(&ctx->ca);
  mbedtls_ssl_config_init(&ctx->config);
#ifdef MPX_TLS_GX_DRBG
  MpxStatus st = seed_gx(ctx, source, data);
#else
  MpxStatus st = psa_crypto_init() == PSA_SUCCESS ? MPX_OK : MPX_ERR_IO;
#endif
  if (st == MPX_OK)
    st = load_ca(&ctx->ca, pem, len);
  if (st == MPX_OK &&
      mbedtls_ssl_config_defaults(&ctx->config, MBEDTLS_SSL_IS_CLIENT,
                                  MBEDTLS_SSL_TRANSPORT_STREAM,
                                  MBEDTLS_SSL_PRESET_DEFAULT))
    st = MPX_ERR_IO;
  if (st != MPX_OK) {
    mpx_tls_mbedtls_free(ctx);
    return st;
  }
#ifdef MPX_TLS_GX_DRBG
  mbedtls_ssl_conf_rng(&ctx->config, mbedtls_ctr_drbg_random, &ctx->drbg);
#elif MBEDTLS_VERSION_MAJOR == 3
  mbedtls_ssl_conf_rng(&ctx->config, psa_rng, NULL);
#endif
  mbedtls_ssl_conf_authmode(&ctx->config, MBEDTLS_SSL_VERIFY_REQUIRED);
  mbedtls_ssl_conf_ca_chain(&ctx->config, &ctx->ca, NULL);
  mbedtls_ssl_conf_verify(&ctx->config, count_check, NULL);
  *ops = (MpxTlsOps){ctx, tls_connect, tls_send, tls_recv, tls_close,
                     tls_why};
  return MPX_OK;
}
#endif
