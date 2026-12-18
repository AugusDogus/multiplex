#ifndef MPX_MBEDTLS_XBOX_CONFIG_H
#define MPX_MBEDTLS_XBOX_CONFIG_H

/*
 * Mbed TLS 3.6.7 client profile for Original Xbox (Pentium III Coppermine 733MHz
 * with SSE, 64 MiB unified RAM, nxdk lwIP).
 */
#include "mbedtls/mbedtls_config.h"

#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_PLATFORM_MS_TIME_ALT
#define MBEDTLS_X509_TRUSTED_CERTIFICATE_CALLBACK
#define MBEDTLS_HAVE_SSE2

#undef MBEDTLS_FS_IO
#undef MBEDTLS_NET_C
#undef MBEDTLS_SSL_PROTO_DTLS
#undef MBEDTLS_SSL_SRV_C
#undef MBEDTLS_TIMING_C

#endif /* MPX_MBEDTLS_XBOX_CONFIG_H */
