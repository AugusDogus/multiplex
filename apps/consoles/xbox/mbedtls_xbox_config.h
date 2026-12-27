#ifndef MPX_MBEDTLS_XBOX_CONFIG_H
#define MPX_MBEDTLS_XBOX_CONFIG_H

/*
 * Mbed TLS 3.6 client profile for the original Xbox: a Pentium III at 733 MHz
 * (SSE only; MBEDTLS_HAVE_SSE2 code would be an illegal instruction), 64 MiB
 * of RAM and nxdk's C library.
 */
#include "mbedtls/mbedtls_config.h"

#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT /* xbox_tls.c */
#define MBEDTLS_PLATFORM_MS_TIME_ALT /* xbox_tls.c */
#define MBEDTLS_PLATFORM_GMTIME_R_ALT /* xbox_tls.c */
#define MBEDTLS_CHECK_RETURN /* nxdk has no sal.h */
#define MBEDTLS_X509_TRUSTED_CERTIFICATE_CALLBACK

#undef MBEDTLS_AESNI_C
#undef MBEDTLS_FS_IO
#undef MBEDTLS_NET_C
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C
#undef MBEDTLS_PSA_ITS_FILE_C
#undef MBEDTLS_SELF_TEST
#undef MBEDTLS_SSL_PROTO_DTLS
#undef MBEDTLS_SSL_PROTO_TLS1_3
#undef MBEDTLS_SSL_SRV_C
#undef MBEDTLS_TIMING_C

#endif /* MPX_MBEDTLS_XBOX_CONFIG_H */
