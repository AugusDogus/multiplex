/* Preincluded only for the shared TLS adapter on devkitA64. */
#include <mbedtls/version.h>

#if MBEDTLS_VERSION_MAJOR == 2
#include <limits.h>
#include <mbedtls/psa_util.h>
#include <mbedtls/ssl.h>

/* The Switch port ships 2.28. TLS 1.2 handles tickets internally, so
 * ssl_read cannot return the TLS 1.3 notification used by the adapter. */
#define MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET INT_MIN

/* The adapter initializes PSA before configuring the client. Like 3.x,
 * 2.28 still needs the PSA random source registered explicitly. */
static int sw_tls_defaults(mbedtls_ssl_config *config, int endpoint,
                           int transport, int preset) {
  int rc = mbedtls_ssl_config_defaults(config, endpoint, transport, preset);
  if (rc == 0) {
    mbedtls_ssl_conf_rng(config, mbedtls_psa_get_random,
                         MBEDTLS_PSA_RANDOM_STATE);
    mbedtls_ssl_conf_min_version(config, MBEDTLS_SSL_MAJOR_VERSION_3,
                                 MBEDTLS_SSL_MINOR_VERSION_3);
  }
  return rc;
}
#define mbedtls_ssl_config_defaults sw_tls_defaults
#endif
