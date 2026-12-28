/* Walks the offline interface and checks that a frame drawn over the last one,
 * band by band, is exactly the frame drawn from nothing. */
#include "mpx_app.h"
#include "mpx_console_bands.h"

#include <assert.h>
#include <stdio.h>

enum { W = 640, H = 480 };

static MpxApp app;
static MpxDrawList list;
static MpxFbRenderer renderer;
static MpxBands bands;
static uint8_t pool[MPX_ART_POOL_SD];
static uint32_t whole[W * H], kept[W * H];
static uint64_t video_ms;
static uint16_t video_h = 16;
static uint8_t luma[16 * 16], chroma[8 * 8];

static MpxStatus pull(void *ctx, uint64_t position_ms, MpxFbVideoFrame *out) {
  (void)ctx, (void)position_ms;
  memset(luma, (int)(video_ms % 200u), sizeof(luma));
  *out = (MpxFbVideoFrame){.y_or_rgba = luma, .u_plane = chroma,
                           .v_plane = chroma, .width = 16, .height = video_h,
                           .y_stride = 16, .uv_stride = 8, .pts_ms = video_ms};
  return MPX_OK;
}

static unsigned frames, redrawn;

static void frame(uint32_t buttons, uint64_t now_ms) {
  const MpxInputState input = {.buttons_held = buttons,
                               .buttons_pressed = buttons};
  assert(mpx_app_tick(&app, &input, now_ms) == MPX_OK);
  assert(mpx_app_render(&app, &list, 16667u) == MPX_OK);
  MpxFbTarget target = {whole, W, H, W, MPX_FB_PIX_ARGB8888, true};
  assert(mpx_fb_render_drawlist(&renderer, &target, &list) == MPX_OK);
  target.pixels = kept;
  assert(mpx_bands_draw_alone(&bands, &renderer, &target, &list) == MPX_OK);
  assert(memcmp(whole, kept, sizeof(whole)) == 0);
  frames++;
  for (int i = 0; i < H / MPX_BANDS_ROWS; ++i)
    redrawn += bands.stale[i];
}

/* The controls as a picture of their own, laid over a film, look like drawing
 * them on every picture of it, and are drawn once. */
static void over_video(uint64_t now_ms) {
  static uint32_t film[W * H];
  static MpxBands over = {.video_elsewhere = true};
  static MpxDrawList bare;
  const MpxInputState none = {0};
  app.hud = MPX_HUD_BAR;
  app.hud_until_ms = now_ms + 5000u;
  assert(mpx_app_tick(&app, &none, now_ms) == MPX_OK);
  assert(mpx_app_render(&app, &list, 16667u) == MPX_OK);
  assert(mpx_drawlist_reset(&bare, MPX_TIER_4) == MPX_OK);
  for (size_t i = 0u; i < list.cmd_count; ++i)
    if (list.cmds[i].type == MPX_DRAW_VIDEO_PLANE)
      bare.cmds[bare.cmd_count++] = list.cmds[i];
  assert(bare.cmd_count == 1u);
  for (int shown = 0; shown < 5; ++shown) {
    video_ms += 40u;
    MpxFbTarget target = {whole, W, H, W, MPX_FB_PIX_ABGR8888, true};
    assert(mpx_fb_render_drawlist(&renderer, &target, &list) == MPX_OK);
    target.pixels = film;
    assert(mpx_fb_render_drawlist(&renderer, &target, &bare) == MPX_OK);
    target.pixels = kept;
    target.format = MPX_FB_PIX_ABGR8888_OVER_VIDEO;
    assert(mpx_bands_draw_alone(&over, &renderer, &target, &list) == MPX_OK);
    assert(over.any_stale == (shown == 0));
    unsigned through = 0u;
    for (size_t i = 0u; i < W * H; ++i) {
      const bool alone = over.only_video[i / W / MPX_BANDS_ROWS];
      const uint32_t top = alone ? 0u : kept[i], left = 255u - (top >> 24);
      through += left > 0u && left < 255u;
      for (int bit = 0; bit < 24; bit += 8) {
        const int32_t lit = (int32_t)((top >> bit & 0xFFu) +
                                      ((film[i] >> bit & 0xFFu) * left + 127u) /
                                          255u);
        const int32_t off = lit - (int32_t)(whole[i] >> bit & 0xFFu);
        assert(off >= -2 && off <= 2);
      }
    }
    assert(through > W * H / 20u);
  }
}

/* Nothing of a video shows through a page without one. */
static void over_nothing(uint64_t now_ms) {
  static const MpxScreen pages[] = {MPX_SCREEN_HOME, MPX_SCREEN_DETAIL};
  const MpxInputState none = {0};
  for (size_t page = 0u; page < sizeof(pages) / sizeof(pages[0]); ++page) {
    assert(mpx_app_set_screen(&app, pages[page]) == MPX_OK);
    assert(mpx_app_tick(&app, &none, now_ms) == MPX_OK);
    assert(mpx_app_render(&app, &list, 16667u) == MPX_OK);
    MpxFbTarget target = {whole, W, H, W, MPX_FB_PIX_ABGR8888, true};
    assert(mpx_fb_render_drawlist(&renderer, &target, &list) == MPX_OK);
    target.pixels = kept;
    target.format = MPX_FB_PIX_ABGR8888_OVER_VIDEO;
    assert(mpx_fb_render_drawlist(&renderer, &target, &list) == MPX_OK);
    assert(memcmp(whole, kept, sizeof(kept)) == 0);
  }
}

int main(void) {
  static const uint32_t presses[] = {
      MPX_BTN_DOWN,  MPX_BTN_RIGHT, MPX_BTN_RIGHT, MPX_BTN_DOWN,
      MPX_BTN_LEFT,  MPX_BTN_ACCEPT, MPX_BTN_DOWN, MPX_BTN_MENU,
      MPX_BTN_DOWN,  MPX_BTN_BACK,  MPX_BTN_BACK,  MPX_BTN_LEFT,
      MPX_BTN_LEFT,  MPX_BTN_DOWN,  MPX_BTN_ACCEPT, MPX_BTN_R1,
      MPX_BTN_DOWN,  MPX_BTN_ACCEPT, MPX_BTN_UP,   MPX_BTN_BACK};
  const MpxAppConfig cfg = {"bands", "bands", MPX_TIER_4, 1u << 25,
                            MPX_PAD_PLAYSTATION, false};
  mpx_fb_renderer_init(&renderer, pool, sizeof(pool));
  mpx_fb_renderer_set_video_hook(&renderer, (MpxFbVideoHook){NULL, pull});
  assert(mpx_app_init(&app, &cfg, 0u) == MPX_OK);
  assert(mpx_app_seed_demo(&app) == MPX_OK);
  uint64_t now = 0u;
  for (size_t i = 0u; i < sizeof(presses) / sizeof(presses[0]); ++i) {
    frame(presses[i], now += 16u);
    for (int settle = 0; settle < 8; ++settle)
      frame(0u, now += 100u);
  }
  printf("bands: %u frames, %u of %u bands drawn\n", frames, redrawn,
         frames * (H / MPX_BANDS_ROWS));
  assert(redrawn < frames * (H / MPX_BANDS_ROWS) / 2u);

  /* An idle screen costs nothing, and new artwork under an old id shows. */
  assert(mpx_app_set_screen(&app, MPX_SCREEN_HOME) == MPX_OK);
  for (int i = 0; i < 30; ++i)
    frame(0u, now += 100u);
  frame(0u, now += 16u);
  assert(!bands.any_stale);
  uint8_t art[4 * 4 * 4];
  for (uint32_t id = 0u, i = 0u; i < list.cmd_count; ++i) {
    if (list.cmds[i].type != MPX_DRAW_TEXTURE_QUAD)
      continue;
    id = list.cmds[i].data.texture_quad.texture_id;
    for (int shade = 80; shade < 240; shade += 80) {
      memset(art, shade, sizeof(art));
      assert(mpx_fb_upload_texture(&renderer, id, 4u, 4u, art, sizeof(art)) ==
             MPX_OK);
      frame(0u, now += 16u);
      assert(bands.any_stale);
    }
    break;
  }

  /* A new picture redraws the player. The same one does not. */
  assert(mpx_app_set_screen(&app, MPX_SCREEN_PLAYER) == MPX_OK);
  for (video_ms = 40u; video_ms < 400u; video_ms += 40u) {
    frame(0u, now += 16u);
    assert(bands.any_stale);
  }

  /* Another quality can bring another shape at the same time and address. */
  frame(0u, now += 16u);
  video_h = 8;
  frame(0u, now += 16u);
  assert(bands.any_stale);

  /* Left to the graphics chip, a film costs nothing here until the controls
   * are drawn over it, and then only where they are. */
  static MpxBands gpu = {.video_elsewhere = true};
  MpxFbTarget target = {kept, W, H, W, MPX_FB_PIX_ARGB8888, true};
  unsigned mixed = 0u, alone = 0u;
  assert(mpx_bands_draw_alone(&gpu, &renderer, &target, &list) == MPX_OK);
  for (int i = 0; i < H / MPX_BANDS_ROWS; ++i) {
    mixed += gpu.stale[i];
    alone += gpu.only_video[i];
    assert(gpu.stale[i] != gpu.only_video[i]);
  }
  assert(mixed > 0u && alone > 0u);
  assert(mpx_drawlist_reset(&list, MPX_TIER_4) == MPX_OK &&
         mpx_draw_video_plane_full_bleed(&list, 1u, 16u, 9u, 0xffu, 0u) ==
             MPX_OK);
  assert(mpx_bands_draw_alone(&gpu, &renderer, &target, &list) == MPX_OK);
  assert(!gpu.any_stale && gpu.only_video[0] && gpu.only_video[11]);
  over_video(now);
  over_nothing(now);
  puts("console bands: PASS");
  return 0;
}
