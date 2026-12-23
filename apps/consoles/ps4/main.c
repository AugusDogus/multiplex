/* clock_gettime(CLOCK_MONOTONIC) for console_app.h frame timing. */
#define _POSIX_C_SOURCE 200809L
#include "ps4_hal.h"

#include "../console_app.h"

#include <stdio.h>

static MpxPs4Context g_ps4;
static MpxPlatformHal g_hal;

int main(void) {
  MpxStatus st = mpx_ps4_hal_init(&g_ps4, &g_hal);
  if (st != MPX_OK) {
    printf("MPX_HAL init=%d\n", (int)st);
    return 1;
  }
  printf("MPX_NET ready=%d\n", (int)g_ps4.network_ready);
  MpxAppConfig cfg = {"ps4", "ps4-orbis-piglet", MPX_TIER_2,
                      MPX_PS4_RAM_BUDGET_BYTES, MPX_PAD_PLAYSTATION};
  int rc =
      mpx_console_app_run(&g_hal, &g_ps4.media_ctx, &g_ps4.net_ctx, &cfg, NULL);
  (void)mpx_ps4_hal_shutdown(&g_ps4);
  /* TLS outlives the HAL sockets, including the transcode stop on close. */
  mpx_console_app_release(&mpx_console_state);
  return rc;
}
