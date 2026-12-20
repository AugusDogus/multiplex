#ifndef MPX_GX_TLS_H
#define MPX_GX_TLS_H
#include "gx_hal.h"

/* One client, initialized after libogc brings up the network interface. */
MpxStatus mpx_gx_tls_init(MpxGxContext *gx);

#endif
