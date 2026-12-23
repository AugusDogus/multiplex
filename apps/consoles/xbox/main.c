/* clock_gettime(CLOCK_MONOTONIC) for console_app.h frame timing. */
#define _POSIX_C_SOURCE 200809L
#include "xbox_hal.h"

/* The largest picture a 480i page asks for. */
#define MPX_ART_RGBA_BYTES (240 * 136 * 4)
#include "../console_app.h"

#include <stdio.h>

static MpxXboxContext g_xbox;
static MpxPlatformHal g_hal;

int main(void) {
  MpxStatus st = mpx_xbox_hal_init(&g_xbox, &g_hal);
  if (st != MPX_OK) {
    printf("MPX_HAL init=%d\n", (int)st);
    return 1;
  }
  printf("MPX_NET ready=%d\n", (int)g_xbox.network_ready);
  MpxAppConfig cfg = {"xbox", "xbox-nv2a-pbkit", MPX_TIER_4,
                      MPX_XBOX_RAM_BUDGET_BYTES, MPX_PAD_XBOX};
  int rc = mpx_console_app_run(&g_hal, &g_xbox.media_ctx, &g_xbox.net_ctx, &cfg,
                               NULL);
  (void)mpx_xbox_hal_shutdown(&g_xbox);
  /* TLS outlives the HAL sockets, including the transcode stop on close. */
  mpx_console_app_release(&mpx_console_state);
  return rc;
}
