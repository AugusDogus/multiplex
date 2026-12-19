/*
 * Host Contract Verification Suite for All 11 Console Hardware HALs
 * Verifies every console HAL compiles under strict C11, binds all 6 HAL
 * interfaces, returns explicit MPX_ERR_UNSUPPORTED for every unimplemented
 * subsystem stub (net, media, audio, storage, host input), and performs real
 * GPU draw-list state transitions (GIF EOP framing, NV097 headers, quad rings).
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

static void verify_honest_unsupported_stubs(const char *name,
                                            MpxPlatformHal *hal) {
  /* Media stubs must return MPX_ERR_UNSUPPORTED (not fake MPX_OK) */
  uint64_t pos_ms = 999u;
  CHECK(hal->media.open_stream(hal->media.ctx, MPX_MEDIA_MOVIE,
                               "https://pms.local/start.m3u8", 0u) ==
            MPX_ERR_UNSUPPORTED,
        name);
  CHECK(hal->media.play(hal->media.ctx) == MPX_ERR_UNSUPPORTED, name);
  CHECK(hal->media.pause(hal->media.ctx) == MPX_ERR_UNSUPPORTED, name);
  CHECK(hal->media.seek_ms(hal->media.ctx, 1000u) == MPX_ERR_UNSUPPORTED, name);
  CHECK(hal->media.set_rate_milli(hal->media.ctx, 1000) == MPX_ERR_UNSUPPORTED,
        name);
  CHECK(hal->media.get_position_ms(hal->media.ctx, &pos_ms) ==
            MPX_ERR_UNSUPPORTED,
        name);
  CHECK(hal->media.close(hal->media.ctx) == MPX_ERR_UNSUPPORTED, name);

  /* Audio stubs must return MPX_ERR_UNSUPPORTED */
  int16_t pcm[4] = {0, 0, 0, 0};
  CHECK(hal->audio.open_pcm(hal->audio.ctx, 48000u, 2u) == MPX_ERR_UNSUPPORTED,
        name);
  CHECK(hal->audio.submit_pcm16(hal->audio.ctx, pcm, 2u) == MPX_ERR_UNSUPPORTED,
        name);
  CHECK(hal->audio.set_volume_milli(hal->audio.ctx, 1000) ==
            MPX_ERR_UNSUPPORTED,
        name);
  CHECK(hal->audio.close(hal->audio.ctx) == MPX_ERR_UNSUPPORTED, name);

  /* Network stubs must return MPX_ERR_UNSUPPORTED */
  uint8_t resp_buf[16];
  MpxHttpResponse http_resp = {999u, 999u};
  CHECK(hal->net.http_request(hal->net.ctx, "GET", "https://plex.tv/api/v2/pins",
                              NULL, NULL, 0u, resp_buf, sizeof(resp_buf),
                              &http_resp) == MPX_ERR_UNSUPPORTED,
        name);
  CHECK(http_resp.status_code == 0u && http_resp.body_len == 0u, name);
  uint32_t ws_handle = 999u;
  CHECK(hal->net.ws_connect(hal->net.ctx, "wss://together.plex.tv",
                            &ws_handle) == MPX_ERR_UNSUPPORTED,
        name);
  CHECK(ws_handle == 0u, name);
  CHECK(hal->net.ws_send(hal->net.ctx, 1u, resp_buf, 4u) == MPX_ERR_UNSUPPORTED,
        name);
  size_t ws_len = 999u;
  CHECK(hal->net.ws_poll(hal->net.ctx, 1u, resp_buf, sizeof(resp_buf),
                         &ws_len) == MPX_ERR_UNSUPPORTED,
        name);
  CHECK(hal->net.ws_close(hal->net.ctx, 1u) == MPX_ERR_UNSUPPORTED, name);

  /* Storage stubs must return MPX_ERR_UNSUPPORTED */
  size_t blob_len = 999u;
  CHECK(hal->storage.read_blob(hal->storage.ctx, "plex_token", resp_buf,
                               sizeof(resp_buf), &blob_len) ==
            MPX_ERR_UNSUPPORTED,
        name);
  CHECK(hal->storage.write_blob(hal->storage.ctx, "plex_token", resp_buf, 4u) ==
            MPX_ERR_UNSUPPORTED,
        name);
  CHECK(hal->storage.delete_blob(hal->storage.ctx, "plex_token") ==
            MPX_ERR_UNSUPPORTED,
        name);

  /* On host (no console SDK), input.poll stub must return MPX_ERR_UNSUPPORTED */
  MpxInputState inp;
  inp.buttons_held = 0xFFFFu;
  CHECK(hal->input.poll(hal->input.ctx, &inp) == MPX_ERR_UNSUPPORTED, name);
  CHECK(inp.buttons_held == 0u && inp.buttons_pressed == 0u, name);
}

static void verify_hal_contract(const char *name, MpxPlatformHal *hal,
                                MpxTier tier) {
  static MpxApp app;
  static MpxDrawList home_list;
  static MpxDrawList room_list;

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
  CHECK(hal->storage.read_blob != NULL && hal->storage.write_blob != NULL,
        name);

  verify_honest_unsupported_stubs(name, hal);

  MpxAppConfig cfg = {name, name, tier, UINT64_C(64) * 1024u * 1024u};
  CHECK(mpx_app_init(&app, &cfg, 1000u) == MPX_OK, name);
  CHECK(mpx_app_seed_demo(&app) == MPX_OK, name);
  CHECK(mpx_app_render(&app, &home_list, 16667u) == MPX_OK, name);
  CHECK(mpx_app_set_screen(&app, MPX_SCREEN_ROOM) == MPX_OK, name);
  CHECK(mpx_app_render(&app, &room_list, 16667u) == MPX_OK, name);

  /* Frame 1: Home (exercises clip push/pop + shelf quads + textures) */
  MpxRect vp;
  CHECK(hal->gfx.begin_frame(hal->gfx.ctx, &vp) == MPX_OK, name);
  CHECK(vp.w > 0 && vp.h > 0, name);
  CHECK(hal->gfx.submit_drawlist(hal->gfx.ctx, &home_list) == MPX_OK, name);
  CHECK(hal->gfx.end_frame(hal->gfx.ctx) == MPX_OK, name);

  /* Frame 2: Room (exercises video plane + frame counter reset on begin_frame) */
  CHECK(hal->gfx.begin_frame(hal->gfx.ctx, &vp) == MPX_OK, name);
  CHECK(hal->gfx.submit_drawlist(hal->gfx.ctx, &room_list) == MPX_OK, name);
  CHECK(hal->gfx.end_frame(hal->gfx.ctx) == MPX_OK, name);
}

static void verify_ps2_gif_invariants(MpxPs2Context *ps2_ctx,
                                      MpxPlatformHal *hal) {
  /* Walk every GIFtag in gif_buf: EOP=1 MUST ONLY appear on the final GIFtag */
  size_t pos = 0u;
  size_t tag_count = 0u;
  size_t eop_count = 0u;
  bool last_tag_had_eop = false;

  while (pos < ps2_ctx->gif_qword_count) {
    uint64_t lo = ps2_ctx->gif_buf[pos].lo;
    uint64_t hi = ps2_ctx->gif_buf[pos].hi;
    uint16_t nloop = (uint16_t)(lo & 0x7FFFu);
    bool eop = ((lo >> 15) & 1u) != 0u;
    CHECK(hi == UINT64_C(0x0E), "ps2 giftag A+D descriptor");
    CHECK(pos + 1u + (size_t)nloop <= ps2_ctx->gif_qword_count,
          "ps2 giftag nloop fits inside gif_buf");
    tag_count++;
    if (eop) {
      eop_count++;
      CHECK(pos + 1u + (size_t)nloop == ps2_ctx->gif_qword_count,
            "ps2 EOP=1 MUST NOT be set mid-buffer");
      last_tag_had_eop = true;
    } else {
      last_tag_had_eop = false;
    }
    pos += 1u + (size_t)nloop;
  }
  CHECK(tag_count > 1u, "ps2 emitted multiple GIFtags");
  CHECK(eop_count == 1u && last_tag_had_eop,
        "ps2 exactly one EOP=1 on final GIFtag");

  /* Scissor 2-qword bounds check: must not write dangling 1-qword tag */
  static MpxDrawList clip_list;
  CHECK(mpx_drawlist_reset(&clip_list, MPX_TIER_4) == MPX_OK, "ps2 clip reset");
  MpxRect r = {40, 40, 100, 100};
  CHECK(mpx_draw_clip_push(&clip_list, r, 0u) == MPX_OK, "ps2 clip push");
  CHECK(mpx_draw_clip_pop(&clip_list, 0u) == MPX_OK, "ps2 clip pop");
  ps2_ctx->gif_qword_count = MPX_PS2_GIF_QWORDS_MAX - 1u;
  ps2_ctx->has_giftag = false;
  CHECK(hal->gfx.submit_drawlist(hal->gfx.ctx, &clip_list) == MPX_OK,
        "ps2 scissor near full");
  CHECK(ps2_ctx->gif_qword_count == MPX_PS2_GIF_QWORDS_MAX - 1u,
        "ps2 scissor bounds-checked 2-qword capacity without partial write");
}

static void verify_xbox_nv097_invariants(const MpxXboxContext *xb_ctx) {
  size_t begin_quads = 0u;
  size_t end_quads = 0u;
  size_t diffuse_cmds = 0u;
  size_t vtx2s_cmds = 0u;

  size_t i = 0u;
  while (i < xb_ctx->pushbuf_used) {
    uint32_t hdr = xb_ctx->pushbuf[i++];
    uint32_t count = (hdr >> 18) & 0x7FFu;
    uint32_t method = hdr & 0x1FFCu;
    CHECK(count > 0u && i + count <= xb_ctx->pushbuf_used,
          "xbox nv097 method header count in bounds");
    if (hdr == UINT32_C(0x00041808)) {
      if (xb_ctx->pushbuf[i] == UINT32_C(0x0008)) {
        begin_quads++;
      } else if (xb_ctx->pushbuf[i] == UINT32_C(0x0000)) {
        end_quads++;
      }
    } else if (method == UINT32_C(0x194C)) {
      diffuse_cmds++;
    } else if (method == UINT32_C(0x1900)) {
      vtx2s_cmds++;
    }
    i += count;
  }

  CHECK(begin_quads == xb_ctx->submitted_quads && begin_quads == end_quads,
        "xbox NV097 0x00041808 BEGIN/END balanced with submitted_quads");
  CHECK(diffuse_cmds >= xb_ctx->submitted_quads &&
            diffuse_cmds <= xb_ctx->submitted_quads * 4u,
        "xbox NV097 diffuse header emitted per solid or gradient quad");
  CHECK(vtx2s_cmds == xb_ctx->submitted_quads * 4u,
        "xbox NV097 4 vertex headers emitted per quad");
}

int main(void) {
  MpxPlatformHal hal;

  /* 1. GameCube (GX) */
  static MpxGxContext gc_ctx;
  CHECK(mpx_gx_hal_init(&gc_ctx, MPX_GX_MODEL_GAMECUBE, &hal) == MPX_OK, "gc");
  verify_hal_contract("gamecube", &hal, MPX_TIER_4);
  CHECK(gc_ctx.submitted_quads > 0u && gc_ctx.submitted_video_planes == 1u,
        "gc quads + video plane");
  uint8_t dummy_px[16] = {0};
  uint8_t rgba[5 * 5 * 4] = {0};
  memcpy(&rgba[4 * (4 * 5 + 4)], (uint8_t[]){11, 22, 33, 44}, 4);
  CHECK(hal.gfx.upload_texture(hal.gfx.ctx, 42u, 5u, 5u, rgba,
                               sizeof(rgba) - 1u) == MPX_ERR_INVALID_ARG,
        "gc rejects truncated RGBA");
  CHECK(hal.gfx.upload_texture(hal.gfx.ctx, 42u, 5u, 5u, rgba,
                               sizeof(rgba)) == MPX_OK,
        "gc pads partial tiles");
  const uint8_t *tiled = gc_ctx.textures[0].tex_data_32b;
  CHECK(tiled != NULL && (uintptr_t)tiled % 32 == 0 &&
            tiled[192] == 44 && tiled[193] == 11 &&
            tiled[224] == 22 && tiled[225] == 33 && tiled[226] == 0,
        "gc fourth tile uses aligned AR and GB planes with zero padding");
  static uint8_t oversized[256 * 129 * 4];
  CHECK(hal.gfx.upload_texture(hal.gfx.ctx, 42u, 256u, 129u, oversized,
                               sizeof(oversized)) == MPX_ERR_CAPACITY &&
            gc_ctx.textures[0].width == 5u,
        "gc oversized replacement preserves the prior texture");
  CHECK(hal.gfx.upload_texture(hal.gfx.ctx, 42u, 2u, 2u, dummy_px,
                               sizeof(dummy_px)) == MPX_OK,
        "gc texture upload");
  CHECK(hal.gfx.destroy_texture(hal.gfx.ctx, 42u) == MPX_OK,
        "gc texture destroy");
  CHECK(hal.gfx.destroy_texture(hal.gfx.ctx, 42u) == MPX_ERR_NOT_FOUND,
        "gc double destroy returns NOT_FOUND");
  CHECK(mpx_gx_hal_shutdown(&gc_ctx) == MPX_OK, "gc shutdown");

  /* 2. Wii (GX) */
  static MpxGxContext wii_ctx;
  CHECK(mpx_gx_hal_init(&wii_ctx, MPX_GX_MODEL_WII, &hal) == MPX_OK, "wii");
  verify_hal_contract("wii", &hal, MPX_TIER_4);
  CHECK(wii_ctx.submitted_quads > 0u && wii_ctx.submitted_video_planes == 1u,
        "wii quads + video plane");
  CHECK(mpx_gx_hal_shutdown(&wii_ctx) == MPX_OK, "wii shutdown");

  /* 3. PlayStation 2 (GS DMA/GIF + IPU) */
  static MpxPs2Context ps2_ctx;
  CHECK(mpx_ps2_hal_init(&ps2_ctx, &hal) == MPX_OK, "ps2");
  verify_hal_contract("ps2", &hal, MPX_TIER_4);
  CHECK(ps2_ctx.submitted_sprites > 0u && ps2_ctx.gif_qword_count > 0u &&
            ps2_ctx.ipu_frames_presented == 1u,
        "ps2 gif packets + ipu plane");
  verify_ps2_gif_invariants(&ps2_ctx, &hal);
  CHECK(mpx_ps2_hal_shutdown(&ps2_ctx) == MPX_OK, "ps2 shutdown");

  /* 4. Original Xbox (NV2A pbkit) */
  static MpxXboxContext xb_ctx;
  CHECK(mpx_xbox_hal_init(&xb_ctx, &hal) == MPX_OK, "xbox");
  verify_hal_contract("xbox", &hal, MPX_TIER_4);
  CHECK(xb_ctx.submitted_quads > 0u && xb_ctx.pushbuf_used > 0u &&
            xb_ctx.submitted_yuv_planes == 1u,
        "xbox nv2a pushbuf + yuv plane");
  verify_xbox_nv097_invariants(&xb_ctx);
  CHECK(mpx_xbox_hal_shutdown(&xb_ctx) == MPX_OK, "xbox shutdown");

  /* 5. PlayStation 3 (RSX libgcm) */
  static MpxPs3Context ps3_ctx;
  CHECK(mpx_ps3_hal_init(&ps3_ctx, MPX_TIER_3, &hal) == MPX_OK, "ps3");
  verify_hal_contract("ps3", &hal, MPX_TIER_3);
  CHECK(ps3_ctx.submitted_quads > 0u && ps3_ctx.submitted_video_planes == 1u,
        "ps3 quads + video plane");
  CHECK(mpx_ps3_hal_shutdown(&ps3_ctx) == MPX_OK, "ps3 shutdown");

  /* 6. Xbox 360 (Xenos xe) */
  static MpxXbox360Context x360_ctx;
  CHECK(mpx_xbox360_hal_init(&x360_ctx, &hal) == MPX_OK, "xbox360");
  verify_hal_contract("xbox360", &hal, MPX_TIER_3);
  CHECK(x360_ctx.submitted_quads > 0u && x360_ctx.submitted_video_planes == 1u,
        "xbox360 quads + video plane");
  CHECK(mpx_xbox360_hal_shutdown(&x360_ctx) == MPX_OK, "xbox360 shutdown");

  /* 7. Nintendo Switch (deko3d) */
  static MpxSwitchContext sw_ctx;
  CHECK(mpx_switch_hal_init(&sw_ctx, true, &hal) == MPX_OK, "switch");
  verify_hal_contract("switch", &hal, MPX_TIER_2);
  CHECK(sw_ctx.submitted_quads > 0u && sw_ctx.submitted_nv12_planes == 1u,
        "switch quads + nv12 plane");
  CHECK(mpx_switch_hal_shutdown(&sw_ctx) == MPX_OK, "switch shutdown");

  /* 8. PlayStation 4 (OpenOrbis piglet) */
  static MpxPs4Context ps4_ctx;
  CHECK(mpx_ps4_hal_init(&ps4_ctx, &hal) == MPX_OK, "ps4");
  verify_hal_contract("ps4", &hal, MPX_TIER_2);
  CHECK(ps4_ctx.submitted_quads > 0u && ps4_ctx.submitted_video_planes == 1u,
        "ps4 quads + video plane");
  CHECK(mpx_ps4_hal_shutdown(&ps4_ctx) == MPX_OK, "ps4 shutdown");

  /* 9. PlayStation 5 (ps5-payload-dev + libSceVideodec2) */
  static MpxPs5Context ps5_ctx;
  CHECK(mpx_ps5_hal_init(&ps5_ctx, true, &hal) == MPX_OK, "ps5");
  verify_hal_contract("ps5", &hal, MPX_TIER_2);
  CHECK(ps5_ctx.submitted_quads > 0u && ps5_ctx.submitted_video_planes == 1u,
        "ps5 quads + video plane");
  CHECK(mpx_ps5_hal_shutdown(&ps5_ctx) == MPX_OK, "ps5 shutdown");

  /* 10. Xbox One (1080p60 DX12) */
  static MpxXboxOneContext x1_ctx;
  CHECK(mpx_xbox_one_hal_init(&x1_ctx, MPX_XBOX_ONE_ORIGINAL, &hal) == MPX_OK,
        "xbox-one");
  verify_hal_contract("xbox-one", &hal, MPX_TIER_2);
  CHECK(!x1_ctx.hdr10_enabled && x1_ctx.output_width == 1920u &&
            x1_ctx.submitted_quads > 0u && x1_ctx.submitted_video_planes == 1u,
        "xbox-one 1080p SDR");
  CHECK(mpx_xbox_one_hal_shutdown(&x1_ctx) == MPX_OK, "xbox-one shutdown");

  /* 11. Xbox One X (4K60 HDR10 DX12) */
  static MpxXboxOneContext x1x_ctx;
  CHECK(mpx_xbox_one_hal_init(&x1x_ctx, MPX_XBOX_ONE_X, &hal) == MPX_OK,
        "xbox-one-x");
  verify_hal_contract("xbox-one-x", &hal, MPX_TIER_2);
  CHECK(x1x_ctx.hdr10_enabled && x1x_ctx.output_width == 3840u &&
            x1x_ctx.submitted_quads > 0u && x1x_ctx.submitted_video_planes == 1u,
        "xbox-one-x 4K60 HDR10");
  CHECK(mpx_xbox_one_hal_shutdown(&x1x_ctx) == MPX_OK, "xbox-one-x shutdown");

  if (g_fail != 0) {
    fprintf(stderr, "FAILED %d console HAL contract check(s).\n", g_fail);
    return 1;
  }
  printf("  [PASS] All 11 console HAL contracts verified (honest MPX_ERR_UNSUPPORTED "
         "stubs + GPU draw-list state + PS2 GIF EOP + Xbox NV097 headers)\n");
  return 0;
}
