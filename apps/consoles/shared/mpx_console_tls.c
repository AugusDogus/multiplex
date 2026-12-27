/*
 * What Mbed TLS needs from a console whose profile turns off its own clock and
 * entropy (mbedtls_ps4_config.h, for example).
 */
#include "mpx_console_tls.h"

#include "../../../packages/mpx-core/src/mpx_sock_internal.h"

#include <mbedtls/entropy.h>
#include <mbedtls/platform_time.h>

mbedtls_ms_time_t mbedtls_ms_time(void) {
  return (mbedtls_ms_time_t)mpx_sock_now_ms();
}

int mbedtls_hardware_poll(void *data, unsigned char *out, size_t len,
                          size_t *out_len) {
  (void)data;
  *out_len = 0u;
  if (mpx_console_entropy(out, len) != MPX_OK) {
    return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
  }
  *out_len = len;
  return 0;
}
