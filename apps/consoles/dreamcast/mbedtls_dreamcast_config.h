#ifndef MPX_MBEDTLS_DREAMCAST_CONFIG_H
#define MPX_MBEDTLS_DREAMCAST_CONFIG_H

/*
 * Mbed TLS 3.6.3 client profile for the Dreamcast, like mbedtls_gx_config.h:
 * a TLS 1.2 client without host files, sockets, server or DTLS code.
 *
 * KallistiOS getentropy() only folds uninitialized RAM with the clock, so it
 * must never seed TLS. dreamcast_entropy.c implements mbedtls_hardware_poll().
 */
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT
#define MBEDTLS_PLATFORM_MS_TIME_ALT

#undef MBEDTLS_FS_IO
#undef MBEDTLS_NET_C
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C
#undef MBEDTLS_PSA_ITS_FILE_C
#undef MBEDTLS_SELF_TEST
#undef MBEDTLS_SSL_PROTO_DTLS
#undef MBEDTLS_SSL_PROTO_TLS1_3
#undef MBEDTLS_SSL_SRV_C
#undef MBEDTLS_TIMING_C

#endif /* MPX_MBEDTLS_DREAMCAST_CONFIG_H */
