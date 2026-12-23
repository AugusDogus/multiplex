/* clock_gettime(CLOCK_MONOTONIC) for console_app.h frame timing. */
#define _POSIX_C_SOURCE 200809L
#include "ps2_hal.h"

/* The largest picture a 480i page asks for. */
#define MPX_ART_RGBA_BYTES (240 * 136 * 4)
#include "../console_app.h"

#include <stdio.h>

static MpxPs2Context g_ps2;
static MpxPlatformHal g_hal;

int main(void) {
  MpxStatus st = mpx_ps2_hal_init(&g_ps2, &g_hal);
  if (st != MPX_OK) {
    printf("MPX_HAL init=%d\n", (int)st);
    return 1;
  }
  printf("MPX_NET ready=%d\n", (int)g_ps2.network_ready);
  MpxAppConfig cfg = {"ps2", "ps2-ee-gs", MPX_TIER_4,
                      MPX_PS2_EE_RAM_BUDGET_BYTES, MPX_PAD_PLAYSTATION};
  int rc =
      mpx_console_app_run(&g_hal, &g_ps2.media_ctx, &g_ps2.net_ctx, &cfg, NULL);
  (void)mpx_ps2_hal_shutdown(&g_ps2);
  /* TLS outlives the HAL sockets, including the transcode stop on close. */
  mpx_console_app_release(&mpx_console_state);
  return rc;
}
