#include "ps5_hal.h"

#include "../console_app.h"

#include <stdio.h>

static MpxPs5Context g_ps5;
static MpxPlatformHal g_hal;

int main(void) {
  MpxStatus st = mpx_ps5_hal_init(&g_ps5, true, &g_hal);
  if (st != MPX_OK) {
    printf("MPX_HAL init=%d\n", (int)st);
    return 1;
  }
  printf("MPX_NET ready=%d\n", (int)g_ps5.network_ready);
  MpxAppConfig cfg = {"ps5", "ps5-prospero-vdec2", MPX_TIER_2,
                      MPX_PS5_RAM_BUDGET_BYTES};
  int rc = mpx_console_app_run(&g_hal, &g_ps5.media_ctx, &cfg, NULL);
  (void)mpx_ps5_hal_shutdown(&g_ps5);
  return rc;
}
