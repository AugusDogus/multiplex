#include "gx_hal.h"
#include "mpx_app.h"
#include "mpx_core.h"

#include <stdio.h>

static MpxApp g_app;
static MpxDrawList g_drawlist;
static MpxGxContext g_gx;
static MpxPlatformHal g_hal;

int main(void) {
  if (mpx_gx_hal_init(&g_gx, MPX_GX_MODEL_GAMECUBE, &g_hal) != MPX_OK) {
    return 1;
  }

  MpxAppConfig cfg = {"gamecube", "gc-dol001-bba", MPX_TIER_4,
                      UINT64_C(24) * 1024u * 1024u};
  if (mpx_app_init(&g_app, &cfg, 0u) != MPX_OK) {
    return 1;
  }

  /*
   * Network/BBA TLS HAL is intentionally MPX_ERR_UNSUPPORTED until hardware-
   * proven; seed the offline Multiplex showcase catalog so Dolphin and real
   * DOL-001 hardware immediately render Home, Room, Detail & Player with full
   * GameCube PAD D-pad/stick navigation over GX.
   */
  (void)mpx_app_seed_demo(&g_app);

  uint64_t frame_ms = 0u;
  char perf_buf[384];
  for (;;) {
    MpxInputState inp;
    (void)g_hal.input.poll(g_hal.input.ctx, &inp);
    (void)mpx_app_tick(&g_app, &inp, frame_ms);

    MpxRect vp;
    (void)g_hal.gfx.begin_frame(g_hal.gfx.ctx, &vp);
    if (mpx_app_render(&g_app, &g_drawlist, 16683u) == MPX_OK) {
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
