#ifndef MPX_MBEDTLS_XBOX_ONE_CONFIG_H
#define MPX_MBEDTLS_XBOX_ONE_CONFIG_H

/*
 * On top of Mbed TLS 3.6's own configuration: a client that brings its own
 * sockets (mpx_sock_hal.c) and roots (mpx_ca_bundle.h). Entropy comes from
 * BCryptGenRandom.
 */
#undef MBEDTLS_FS_IO
#undef MBEDTLS_NET_C
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C
#undef MBEDTLS_PSA_ITS_FILE_C
#undef MBEDTLS_SELF_TEST
#undef MBEDTLS_SSL_PROTO_DTLS
#undef MBEDTLS_SSL_SRV_C
#undef MBEDTLS_TIMING_C

#endif /* MPX_MBEDTLS_XBOX_ONE_CONFIG_H */
