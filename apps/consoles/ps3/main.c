#include "mpx_app.h"
#include "ps3_hal.h"

#include <stdio.h>

static MpxApp g_app;
static MpxDrawList g_drawlist;
static MpxPs3Context g_ps3;
static MpxPlatformHal g_hal;

int main(void) {
  if (mpx_ps3_hal_init(&g_ps3, MPX_TIER_3, &g_hal) != MPX_OK) {
    return 1;
  }
  MpxAppConfig cfg = {"ps3", "ps3-rsx-gcm", MPX_TIER_3,
                      MPX_PS3_XDR_BUDGET_BYTES};
  if (mpx_app_init(&g_app, &cfg, 0u) != MPX_OK) {
    return 1;
  }

  uint64_t frame_ms = 0u;
  char perf_buf[384];
  for (;;) {
    MpxInputState inp;
    (void)g_hal.input.poll(g_hal.input.ctx, &inp);
    (void)mpx_app_tick(&g_app, &inp, frame_ms);

    MpxRect vp;
    (void)g_hal.gfx.begin_frame(g_hal.gfx.ctx, &vp);
    if (mpx_app_render(&g_app, &g_drawlist, 16667u) == MPX_OK) {
      (void)g_hal.gfx.submit_drawlist(g_hal.gfx.ctx, &g_drawlist);
    }
    (void)g_hal.gfx.end_frame(g_hal.gfx.ctx);

    if ((g_app.perf.frame_index % 60u) == 0u &&
        mpx_app_format_perf_json(&g_app, perf_buf, sizeof(perf_buf), NULL) ==
            MPX_OK) {
      printf("%s\n", perf_buf);
    }
    frame_ms += 17u;
  }
}
