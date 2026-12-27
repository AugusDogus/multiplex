/* Mbed TLS 3.6 on a PS5 payload: a jailbroken process may have no
 * /dev/urandom, so ps5_hal.c supplies the console's own generator. */
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT
#undef MBEDTLS_NET_C
#undef MBEDTLS_TIMING_C
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C
#undef MBEDTLS_PSA_ITS_FILE_C
