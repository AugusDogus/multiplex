/* clock_gettime(CLOCK_MONOTONIC) for console_app.h frame timing. */
#define _POSIX_C_SOURCE 200809L
#include "switch_hal.h"

static MpxSwitchContext g_sw;
/* begin_frame re-detects docked (Tier 2) vs handheld (Tier 3) every frame. */
#define MPX_CONSOLE_APP_BEFORE_RENDER(app) ((app)->tier = g_sw.tier)

#include "../console_app.h"

#include <stdio.h>

static MpxPlatformHal g_hal;

int main(void) {
  MpxStatus st = mpx_switch_hal_init(&g_sw, true, &g_hal);
  if (st != MPX_OK) {
    printf("MPX_HAL init=%d\n", (int)st);
    return 1;
  }
  printf("MPX_NET ready=%d\n", (int)g_sw.network_ready);
  MpxAppConfig cfg = {"switch", "switch-deko3d-nvdec", g_sw.tier,
                      MPX_SWITCH_RAM_BUDGET_BYTES};
  int rc =
      mpx_console_app_run(&g_hal, &g_sw.media_ctx, &g_sw.net_ctx, &cfg, NULL);
  (void)mpx_switch_hal_shutdown(&g_sw);
  /* TLS outlives the HAL sockets, including the transcode stop on close. */
  mpx_console_app_release(&mpx_console_state);
  return rc;
}
