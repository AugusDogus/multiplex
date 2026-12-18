/*
 * Host Contract Verification Suite for All 11 Console Hardware HALs
 * Verifies every console HAL compiles under strict C11, binds all 6 HAL
 * interfaces without NULL pointers, and accepts validated MpxApp drawlists.
 */
#include "mpx_app.h"
#include "mpx_core.h"
#include "mpx_hal.h"

#include "gx_hal.h"
#include "ps2_hal.h"
#include "ps3_hal.h"
#include "ps4_hal.h"
#include "ps5_hal.h"
#include "switch_hal.h"
#include "xbox360_hal.h"
#include "xbox_hal.h"
#include "xbox_one_hal.h"

#include <stdio.h>
#include <string.h>

static int g_fail = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "HAL CONTRACT FAIL [%s:%d]: %s\n", __FILE__, __LINE__,   \
              (msg));                                                          \
      g_fail++;                                                                \
    }                                                                          \
  } while (0)

static void verify_hal_contract(const char *name, MpxPlatformHal *hal,
                                MpxTier tier) {
  static MpxApp app;
  static MpxDrawList list;
  CHECK(hal->gfx.begin_frame != NULL, name);
  CHECK(hal->gfx.submit_drawlist != NULL, name);
  CHECK(hal->gfx.end_frame != NULL, name);
  CHECK(hal->gfx.upload_texture != NULL, name);
  CHECK(hal->gfx.destroy_texture != NULL, name);
  CHECK(hal->media.open_stream != NULL && hal->media.play != NULL &&
            hal->media.pause != NULL && hal->media.seek_ms != NULL,
        name);
  CHECK(hal->audio.open_pcm != NULL && hal->audio.submit_pcm16 != NULL, name);
  CHECK(hal->net.http_request != NULL && hal->net.ws_connect != NULL, name);
  CHECK(hal->input.poll != NULL, name);
  CHECK(hal->storage.read_blob != NULL && hal->storage.write_blob != NULL, name);

  MpxAppConfig cfg = {name, name, tier, UINT64_C(64) * 1024u * 1024u};
  CHECK(mpx_app_init(&app, &cfg, 1000u) == MPX_OK, name);
  CHECK(mpx_app_render(&app, &list, 16667u) == MPX_OK, name);

  MpxRect vp;
  MpxInputState inp;
  CHECK(hal->input.poll(hal->input.ctx, &inp) == MPX_OK, name);
  CHECK(hal->gfx.begin_frame(hal->gfx.ctx, &vp) == MPX_OK, name);
  CHECK(vp.w > 0 && vp.h > 0, name);
  CHECK(hal->gfx.submit_drawlist(hal->gfx.ctx, &list) == MPX_OK, name);
  CHECK(hal->gfx.end_frame(hal->gfx.ctx) == MPX_OK, name);
}

int main(void) {
  MpxPlatformHal hal;

  /* 1. GameCube (GX) */
  static MpxGxContext gc_ctx;
  CHECK(mpx_gx_hal_init(&gc_ctx, MPX_GX_MODEL_GAMECUBE, &hal) == MPX_OK, "gc");
  verify_hal_contract("gamecube", &hal, MPX_TIER_4);
  CHECK(gc_ctx.submitted_quads > 0u, "gc quads");
  CHECK(mpx_gx_hal_shutdown(&gc_ctx) == MPX_OK, "gc shutdown");

  /* 2. Wii (GX) */
  static MpxGxContext wii_ctx;
  CHECK(mpx_gx_hal_init(&wii_ctx, MPX_GX_MODEL_WII, &hal) == MPX_OK, "wii");
  verify_hal_contract("wii", &hal, MPX_TIER_4);
  CHECK(wii_ctx.submitted_quads > 0u, "wii quads");
  CHECK(mpx_gx_hal_shutdown(&wii_ctx) == MPX_OK, "wii shutdown");

  /* 3. PlayStation 2 (GS DMA/GIF + IPU) */
  static MpxPs2Context ps2_ctx;
  CHECK(mpx_ps2_hal_init(&ps2_ctx, &hal) == MPX_OK, "ps2");
  verify_hal_contract("ps2", &hal, MPX_TIER_4);
  CHECK(ps2_ctx.submitted_sprites > 0u && ps2_ctx.gif_qword_count > 0u,
        "ps2 gif packets");
  CHECK(mpx_ps2_hal_shutdown(&ps2_ctx) == MPX_OK, "ps2 shutdown");

  /* 4. Original Xbox (NV2A pbkit) */
  static MpxXboxContext xb_ctx;
  CHECK(mpx_xbox_hal_init(&xb_ctx, &hal) == MPX_OK, "xbox");
  verify_hal_contract("xbox", &hal, MPX_TIER_4);
  CHECK(xb_ctx.submitted_quads > 0u && xb_ctx.pushbuf_used > 0u,
        "xbox nv2a pushbuf");
  CHECK(mpx_xbox_hal_shutdown(&xb_ctx) == MPX_OK, "xbox shutdown");

  /* 5. PlayStation 3 (RSX libgcm) */
  static MpxPs3Context ps3_ctx;
  CHECK(mpx_ps3_hal_init(&ps3_ctx, MPX_TIER_3, &hal) == MPX_OK, "ps3");
  verify_hal_contract("ps3", &hal, MPX_TIER_3);
  CHECK(ps3_ctx.submitted_quads > 0u, "ps3 quads");
  CHECK(mpx_ps3_hal_shutdown(&ps3_ctx) == MPX_OK, "ps3 shutdown");

  /* 6. Xbox 360 (Xenos xe) */
  static MpxXbox360Context x360_ctx;
  CHECK(mpx_xbox360_hal_init(&x360_ctx, &hal) == MPX_OK, "xbox360");
  verify_hal_contract("xbox360", &hal, MPX_TIER_3);
  CHECK(x360_ctx.submitted_quads > 0u, "xbox360 quads");
  CHECK(mpx_xbox360_hal_shutdown(&x360_ctx) == MPX_OK, "xbox360 shutdown");

  /* 7. Nintendo Switch (deko3d) */
  static MpxSwitchContext sw_ctx;
  CHECK(mpx_switch_hal_init(&sw_ctx, true, &hal) == MPX_OK, "switch");
  verify_hal_contract("switch", &hal, MPX_TIER_2);
  CHECK(sw_ctx.submitted_quads > 0u, "switch quads");
  CHECK(mpx_switch_hal_shutdown(&sw_ctx) == MPX_OK, "switch shutdown");

  /* 8. PlayStation 4 (OpenOrbis piglet) */
  static MpxPs4Context ps4_ctx;
  CHECK(mpx_ps4_hal_init(&ps4_ctx, &hal) == MPX_OK, "ps4");
  verify_hal_contract("ps4", &hal, MPX_TIER_2);
  CHECK(ps4_ctx.submitted_quads > 0u, "ps4 quads");
  CHECK(mpx_ps4_hal_shutdown(&ps4_ctx) == MPX_OK, "ps4 shutdown");

  /* 9. PlayStation 5 (ps5-payload-dev + libSceVideodec2) */
  static MpxPs5Context ps5_ctx;
  CHECK(mpx_ps5_hal_init(&ps5_ctx, true, &hal) == MPX_OK, "ps5");
  verify_hal_contract("ps5", &hal, MPX_TIER_2);
  CHECK(ps5_ctx.submitted_quads > 0u, "ps5 quads");
  CHECK(mpx_ps5_hal_shutdown(&ps5_ctx) == MPX_OK, "ps5 shutdown");

  /* 10. Xbox One (1080p60 DX12) */
  static MpxXboxOneContext x1_ctx;
  CHECK(mpx_xbox_one_hal_init(&x1_ctx, MPX_XBOX_ONE_ORIGINAL, &hal) == MPX_OK,
        "xbox-one");
  verify_hal_contract("xbox-one", &hal, MPX_TIER_2);
  CHECK(!x1_ctx.hdr10_enabled && x1_ctx.output_width == 1920u &&
            x1_ctx.submitted_quads > 0u,
        "xbox-one 1080p SDR");
  CHECK(mpx_xbox_one_hal_shutdown(&x1_ctx) == MPX_OK, "xbox-one shutdown");

  /* 11. Xbox One X (4K60 HDR10 DX12) */
  static MpxXboxOneContext x1x_ctx;
  CHECK(mpx_xbox_one_hal_init(&x1x_ctx, MPX_XBOX_ONE_X, &hal) == MPX_OK,
        "xbox-one-x");
  verify_hal_contract("xbox-one-x", &hal, MPX_TIER_2);
  CHECK(x1x_ctx.hdr10_enabled && x1x_ctx.output_width == 3840u &&
            x1x_ctx.submitted_quads > 0u,
        "xbox-one-x 4K60 HDR10");
  CHECK(mpx_xbox_one_hal_shutdown(&x1x_ctx) == MPX_OK, "xbox-one-x shutdown");

  if (g_fail != 0) {
    fprintf(stderr, "FAILED %d console HAL contract check(s).\n", g_fail);
    return 1;
  }
  printf("  [PASS] All 11 console HAL contracts verified (GameCube, Wii, PS2, "
         "Xbox, PS3, Xbox 360, Switch, PS4, PS5, Xbox One, Xbox One X)\n");
  return 0;
}
