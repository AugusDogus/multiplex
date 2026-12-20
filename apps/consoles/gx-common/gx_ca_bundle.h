#ifndef MPX_GX_CA_BUNDLE_H
#define MPX_GX_CA_BUNDLE_H

/* mpx_tls_mbedtls_init_gx(NULL, 0) loads the shared mpx_ca_bundle.h roots.
 * Verification builds may append a local CA without replacing them. */
#ifdef MPX_GX_EXTRA_CA_PEM_HEADER
static const unsigned char gx_extra_ca_pem[] =
#include MPX_GX_EXTRA_CA_PEM_HEADER
    ;
#endif
#endif
