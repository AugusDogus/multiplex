#define _POSIX_C_SOURCE 200809L
#include "dreamcast_hal.h"

#include "../console_app.h"

#include <arch/timer.h>
#include <dc/pvr.h>
#include <kos/init.h>
#include <malloc.h>
#include <stdio.h>

KOS_INIT_FLAGS(INIT_DEFAULT | INIT_NET);

static MpxDreamcastContext g_dc;
static MpxPlatformHal g_hal;

/* console_app.h only advances a nominal frame on targets it does not know to
 * have a monotonic clock, so this loop drives it with the SH-4 timer. */
int main(void) {
  MpxStatus st = mpx_dreamcast_hal_init(&g_dc, &g_hal);
  if (st != MPX_OK) {
    printf("MPX_HAL init=%d\n", (int)st);
    return 1;
  }
  printf("MPX_NET ready=%d\n", (int)g_dc.network_ready);
  printf("MPX_DREAMCAST video=%s audio=%d video_decode=%d heap_used=%lu "
         "vram_free=%lu\n",
         g_dc.progressive_480p ? "480p" : "480i", (int)g_dc.audio_ready,
         (int)mpx_dreamcast_hal_open_video_decoder(&g_dc),
         (unsigned long)mallinfo().uordblks,
         (unsigned long)pvr_mem_available());

  const MpxAppConfig cfg = {"dreamcast", "dreamcast-pvr2", MPX_TIER_4,
                            MPX_DC_MAIN_RAM_BYTES};
  MpxConsoleAppState *app = &mpx_console_state;
  if (mpx_console_app_start(app, &g_hal, &g_dc.media_ctx, &g_dc.net_ctx, &cfg,
                            NULL) != MPX_OK) {
    (void)mpx_dreamcast_hal_shutdown(&g_dc);
    return 1;
  }
  app->clock_origin_us = app->last_frame_us = timer_us_gettime64();
  int shown = -1;
#ifdef MPX_CONSOLE_APP_MAX_FRAMES
  while (g_dc.frames_presented < (uint32_t)(MPX_CONSOLE_APP_MAX_FRAMES)) {
#else
  for (;;) {
#endif
    MpxInputState input = {0};
    if (g_hal.input.poll(g_hal.input.ctx, &input) != MPX_OK) {
      memset(&input, 0, sizeof(input));
    }
    mpx_console_app_frame(app, &g_hal, &cfg, input, timer_us_gettime64());
    if ((int)app->app.screen != shown) {
      shown = (int)app->app.screen;
      printf("MPX_SCREEN id=%d link=%d quads=%lu dropped=%lu\n", shown,
             (int)app->link, (unsigned long)g_dc.quads.quad_count,
             (unsigned long)g_dc.quads.quads_dropped);
    }
  }
#ifdef MPX_CONSOLE_APP_MAX_FRAMES
  mpx_console_app_finish(app, &g_hal);
  (void)mpx_dreamcast_hal_shutdown(&g_dc);
  /* TLS outlives the HAL sockets, including the transcode stop on close. */
  mpx_console_app_release(app);
  return 0;
#endif
}
