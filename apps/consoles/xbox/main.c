#include "xbox_hal.h"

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
                      MPX_XBOX_RAM_BUDGET_BYTES};
  int rc = mpx_console_app_run(&g_hal, &g_xbox.media_ctx, &cfg, NULL);
  (void)mpx_xbox_hal_shutdown(&g_xbox);
  return rc;
}
