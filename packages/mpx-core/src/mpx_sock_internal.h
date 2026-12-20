#ifndef MPX_SOCK_INTERNAL_H
#define MPX_SOCK_INTERNAL_H
#include "mpx_core.h"

/* Nonblocking socket I/O shared by plaintext and Mbed TLS BIO callbacks. */
uint64_t mpx_sock_now_ms(void);
MpxStatus mpx_sock_write(intptr_t fd, const uint8_t *buf, size_t len,
                         uint64_t deadline, size_t *sent);
MpxStatus mpx_sock_read(intptr_t fd, uint8_t *buf, size_t cap,
                        uint64_t deadline, size_t *got);
#endif
