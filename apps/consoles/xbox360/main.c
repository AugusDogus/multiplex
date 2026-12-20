#include "xbox360_hal.h"

#include "../console_app.h"

#include <stdio.h>

static MpxXbox360Context g_x360;
static MpxPlatformHal g_hal;

int main(void) {
  MpxStatus st = mpx_xbox360_hal_init(&g_x360, &g_hal);
  if (st != MPX_OK) {
    printf("MPX_HAL init=%d\n", (int)st);
    return 1;
  }
  printf("MPX_NET ready=%d\n", (int)g_x360.network_ready);
  MpxAppConfig cfg = {"xbox360", "xbox360-xenos", MPX_TIER_3,
                      MPX_XBOX360_RAM_BUDGET_BYTES};
  int rc = mpx_console_app_run(&g_hal, &g_x360.media_ctx, &cfg, NULL);
  (void)mpx_xbox360_hal_shutdown(&g_x360);
  return rc;
}
