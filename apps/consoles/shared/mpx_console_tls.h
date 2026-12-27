#ifndef MPX_CONSOLE_TLS_H
#define MPX_CONSOLE_TLS_H

#include "mpx_core.h"

/* Each console's own source of unpredictable bytes, for TLS keys. It must fail
 * rather than return anything that could be guessed. */
MpxStatus mpx_console_entropy(uint8_t *out, size_t len);

#endif /* MPX_CONSOLE_TLS_H */
