#ifndef MPX_MBEDTLS_GX_CONFIG_H
#define MPX_MBEDTLS_GX_CONFIG_H

/*
 * Salvaged & hardened Mbed TLS 3.6.7 client profile for GameCube (DOL-015 BBA)
 * and Wii (IOS Wi-Fi / USB Ethernet).
 *
 * Keeps TLS 1.2 client, X.509 streaming CA callback (parses 1 PEM cert at a
 * time instead of retaining the full Mozilla bundle in MEM1), ECDH/ECC,
 * ChaCha20-Poly1305, AES-GCM/CBC, and RSA. Removes host FS, server, DTLS,
 * and TLS 1.3 code to keep binary footprint < 705 KiB.
 */
#include "mbedtls/mbedtls_config.h"

#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_PLATFORM_MS_TIME_ALT
#define MBEDTLS_X509_TRUSTED_CERTIFICATE_CALLBACK

#undef MBEDTLS_FS_IO
#undef MBEDTLS_NET_C
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C
#undef MBEDTLS_PSA_ITS_FILE_C
#undef MBEDTLS_SSL_PROTO_DTLS
#undef MBEDTLS_SSL_PROTO_TLS1_3
#undef MBEDTLS_SSL_SRV_C
#undef MBEDTLS_TIMING_C

#endif /* MPX_MBEDTLS_GX_CONFIG_H */
