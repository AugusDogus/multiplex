/* clock_gettime(CLOCK_MONOTONIC) for console_app.h frame timing. */
#define _POSIX_C_SOURCE 200809L
#include "xbox_one_hal.h"

#include "../console_app.h"

#include <stdio.h>

static MpxXboxOneContext g_x1;
static MpxPlatformHal g_hal;

int main(void) {
  MpxXboxOneModel model = mpx_xbox_one_detect_model();
  MpxStatus st = mpx_xbox_one_hal_init(&g_x1, model, &g_hal);
  if (st != MPX_OK) {
    printf("MPX_HAL init=%d\n", (int)st);
    return 1;
  }
  printf("MPX_NET ready=%d\n", (int)g_x1.network_ready);
  const char *plat = (model == MPX_XBOX_ONE_X) ? "xbox-one-x" : "xbox-one";
  const char *dev =
      (model == MPX_XBOX_ONE_X) ? "xbox-one-x-dx12-hdr10" : "xbox-one-dx12";
  MpxAppConfig cfg = {plat, dev, g_x1.tier, g_x1.app_mem_budget_bytes};
  int rc =
      mpx_console_app_run(&g_hal, &g_x1.media_ctx, &g_x1.net_ctx, &cfg, NULL);
  (void)mpx_xbox_one_hal_shutdown(&g_x1);
  /* TLS outlives the HAL sockets, including the transcode stop on close. */
  mpx_console_app_release(&mpx_console_state);
  return rc;
}
