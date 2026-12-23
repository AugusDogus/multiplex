/* clock_gettime(CLOCK_MONOTONIC) for console_app.h frame timing. */
#define _POSIX_C_SOURCE 200809L
#include "ps3_hal.h"

#include "../console_app.h"

#include <stdio.h>

static MpxPs3Context g_ps3;
static MpxPlatformHal g_hal;

int main(void) {
  MpxStatus st = mpx_ps3_hal_init(&g_ps3, MPX_TIER_3, &g_hal);
  if (st != MPX_OK) {
    printf("MPX_HAL init=%d\n", (int)st);
    return 1;
  }
  printf("MPX_NET ready=%d\n", (int)g_ps3.network_ready);
  MpxAppConfig cfg = {"ps3", "ps3-rsx-gcm", g_ps3.tier,
                      MPX_PS3_XDR_BUDGET_BYTES, MPX_PAD_PLAYSTATION};
  int rc =
      mpx_console_app_run(&g_hal, &g_ps3.media_ctx, &g_ps3.net_ctx, &cfg, NULL);
  (void)mpx_ps3_hal_shutdown(&g_ps3);
  /* TLS outlives the HAL sockets, including the transcode stop on close. */
  mpx_console_app_release(&mpx_console_state);
  return rc;
}
