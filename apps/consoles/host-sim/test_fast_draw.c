/*
 * The fast renderer against the plain one (tests/fb_reference.c), pixel for
 * pixel: every scene at every tier, with and without artwork and video, in every
 * pixel format, and then frames drawn over the last one while buttons are
 * pressed at random. A stale rectangle is worse than a slow frame.
 */
#include "../../../packages/mpx-core/src/mpx_fb_prims.h"
#include "../shared/mpx_console_bands.h"
#include "fake_art.h"
#include "scenes.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

MpxStatus reference_render_drawlist(MpxFbRenderer *r, const MpxFbTarget *target,
                                    const MpxDrawList *list);

enum { MAX_W = 1920, MAX_H = 1080, VIDEO_W = 854, VIDEO_H = 480 };

static MpxApp app;
static MpxDrawList list;
static MpxFbRenderer renderer;
static MpxBands bands;
static uint8_t pool[MPX_ART_POOL_FHD];
static uint32_t want[MAX_W * MAX_H], got[MAX_W * MAX_H];
static uint8_t luma[VIDEO_W * VIDEO_H], chroma[2][VIDEO_W * VIDEO_H / 4];
static uint64_t video_ms;
static int video_kind; /* 0 is none. */
static size_t compared;

static uint32_t random_next(void) {
  static uint32_t x = 2463534242u;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  return x;
}

static MpxStatus pull(void *ctx, uint64_t position_ms, MpxFbVideoFrame *out) {
  (void)ctx, (void)position_ms;
  if (video_kind == 0)
    return MPX_ERR_NOT_FOUND;
  /* The size of the screen, smaller, and a DVD's shape. */
  const uint16_t w = video_kind == 1 ? 640u : VIDEO_W;
  const uint16_t h = video_kind == 1 ? 360u : VIDEO_H;
  *out = (MpxFbVideoFrame){.y_or_rgba = luma + video_ms % 97u,
                           .u_plane = chroma[0], .v_plane = chroma[1],
                           .width = (uint16_t)(w - 100u), .height = h,
                           .y_stride = VIDEO_W, .uv_stride = VIDEO_W / 2,
                           .aspect_w = video_kind == 3 ? 4u : 0u,
                           .aspect_h = video_kind == 3 ? 3u : 0u,
                           .full_range = video_kind == 2,
                           .bt709 = video_ms / 40u % 2u != 0u,
                           .pts_ms = video_ms};
  if (video_kind == 1)
    out->width = w;
  return MPX_OK;
}

static MpxFbTarget target_of(uint32_t *pixels, MpxFbPixelFormat format) {
  const MpxRect vp = list.layout.viewport;
  return (MpxFbTarget){pixels, (uint32_t)vp.w, (uint32_t)vp.h, (uint32_t)vp.w,
                       format, app.tier == MPX_TIER_4};
}

static void compare(const char *what, const char *scene) {
  const MpxRect vp = list.layout.viewport;
  ++compared;
  for (int32_t y = 0; y < vp.h; ++y)
    for (int32_t x = 0; x < vp.w; ++x) {
      const size_t at = (size_t)y * (size_t)vp.w + (size_t)x;
      if (want[at] == got[at])
        continue;
      fprintf(stderr, "FAIL tier%u %s %s: (%d, %d) is %08x, not %08x\n",
              (unsigned)app.tier, scene, what, (int)x, (int)y,
              (unsigned)got[at], (unsigned)want[at]);
      exit(1);
    }
}

static void render(uint32_t buttons, uint32_t held, uint32_t ms) {
  const MpxInputState input = {.buttons_pressed = buttons,
                               .buttons_held = held};
  (void)mpx_app_tick(&app, &input, app.now_ms + ms);
  if (mpx_app_render(&app, &list, 16667u) != MPX_OK) {
    fprintf(stderr, "FAIL a page does not render\n");
    exit(1);
  }
}

static void reference(MpxFbPixelFormat format) {
  const MpxFbTarget target = target_of(want, format);
  if (reference_render_drawlist(&renderer, &target, &list) != MPX_OK)
    exit(1);
}

static void whole(const char *scene, MpxFbPixelFormat format) {
  const MpxFbTarget target = target_of(got, format);
  reference(format);
  if (mpx_fb_render_drawlist(&renderer, &target, &list) != MPX_OK)
    exit(1);
  compare("whole", scene);
}

static void open_scene(MpxTier tier, const Scene *scene, bool artwork) {
  const MpxAppConfig cfg = {"fast", "fast", tier, 0u, MPX_PAD_PLAYSTATION, false};
  mpx_fb_renderer_init(&renderer, pool, sizeof(pool));
  mpx_fb_renderer_set_video_hook(&renderer, (MpxFbVideoHook){NULL, pull});
  (void)mpx_app_init(&app, &cfg, 1000u);
  (void)mpx_app_seed_demo(&app);
  scene->open(&app);
  if (artwork)
    fake_art_everywhere(&app);
  render(0u, 0u, 16u);
  while (artwork && fake_art_step(&app, &renderer))
    render(0u, 0u, 16u);
}

/* Every brightness with the strongest colors, in both kinds and ranges. */
static void every_color(void) {
  static uint8_t y[512 * 2], u[2][256], v[2][256];
  static const uint8_t strong[] = {0u, 1u, 16u, 127u, 128u, 240u, 254u, 255u};
  const MpxRect vp = {0, 0, 512, 2};
  (void)mpx_drawlist_reset(&list, MPX_TIER_2);
  list.layout.viewport = vp;
  for (int i = 0; i < 1024; ++i)
    y[i] = (uint8_t)i;
  const FbRectI32 all = {0, 0, 512, 2};
  const MpxDrawCmd cmd = {.type = MPX_DRAW_VIDEO_PLANE, .rect = vp};
  for (int kind = 0; kind < 4; ++kind)
    for (size_t c = 0u; c < 64u; ++c) {
      memset(u, strong[c % 8u], sizeof(u));
      memset(v, strong[c / 8u], sizeof(v));
      const MpxFbVideoFrame frame = {
          .y_or_rgba = y, .u_plane = u[0], .v_plane = v[0], .width = 512u,
          .height = 2u, .y_stride = 512u, .uv_stride = 256u,
          .full_range = kind % 2 != 0, .bt709 = kind / 2 != 0};
      const MpxFbTarget target = {got, 512u, 2u, 512u, MPX_FB_PIX_ARGB8888,
                                  false};
      mpx_fb_video(&target, all, all, &cmd, &frame, 0);
      const MpxYuvGains k = mpx_yuv_gains(frame.bt709, frame.full_range);
      for (int i = 0; i < 1024; ++i) {
        const int32_t l = (y[i] - (frame.full_range ? 0 : 16)) * k.y + 128;
        const int32_t cb = u[0][0] - 128, cr = v[0][0] - 128;
        const int32_t rgb[3] = {(l + k.rv * cr) >> 8,
                                (l - k.gu * cb - k.gv * cr) >> 8,
                                (l + k.bu * cb) >> 8};
        uint32_t word = 0xFFu;
        for (int j = 0; j < 3; ++j)
          word = word << 8 |
                 (uint32_t)(rgb[j] < 0 ? 0 : rgb[j] > 255 ? 255 : rgb[j]);
        want[i] = word;
      }
      compare("a color", frame.bt709 ? "BT.709" : "BT.601");
    }
}

static void every_scene(MpxTier tier) {
  static const MpxFbPixelFormat formats[] = {
      MPX_FB_PIX_ARGB8888, MPX_FB_PIX_ABGR8888, MPX_FB_PIX_PS2_ABGR8888,
      MPX_FB_PIX_RGBA8888};
  for (size_t i = 0u; i < scene_count; ++i)
    for (int artwork = 0; artwork < 2; ++artwork) {
      open_scene(tier, &scenes[i], artwork != 0);
      video_kind = (int)(i % 4u);
      /* The largest screens only ever use the first. */
      whole(scenes[i].name, tier == MPX_TIER_2 ? formats[0]
                                               : formats[(i + (size_t)artwork) % 4u]);
      render(0u, 0u, 70u); /* Whatever moves is somewhere else. */
      whole(scenes[i].name, formats[0]);
    }
}

/* Presses at random from a scene on, each frame drawn over the last. */
static void walk(MpxTier tier, const Scene *scene, int frames) {
  static const uint32_t buttons[] = {
      MPX_BTN_UP,    MPX_BTN_DOWN,       MPX_BTN_LEFT,   MPX_BTN_RIGHT,
      MPX_BTN_RIGHT, MPX_BTN_DOWN,       MPX_BTN_ACCEPT, MPX_BTN_BACK,
      MPX_BTN_MENU,  MPX_BTN_PLAY_PAUSE, MPX_BTN_L1,     MPX_BTN_R1};
  open_scene(tier, scene, true);
  memset(&bands, 0, sizeof(bands));
  memset(got, 0x5A, sizeof(got));
  for (int i = 0; i < frames; ++i) {
    const uint32_t r = random_next();
    const uint32_t press = r % 5u == 0u ? buttons[(r >> 8) % 12u] : 0u;
    render(press, r % 7u == 0u ? buttons[(r >> 12) % 4u] : 0u,
           r % 3u == 0u ? 16u : r % 90u);
    if (r % 4u == 0u) {
      fake_art_everywhere(&app);
      (void)fake_art_step(&app, &renderer);
    }
    if (r % 6u == 0u)
      video_ms += 40u;
    if (r % 40u == 0u)
      video_kind = (int)((r >> 16) % 4u);
    reference(MPX_FB_PIX_ARGB8888);
    const MpxFbTarget target = target_of(got, MPX_FB_PIX_ARGB8888);
    if (mpx_bands_draw_alone(&bands, &renderer, &target, &list) != MPX_OK)
      exit(1);
    compare("after a press", scene->name);
  }
}

/* The glow keeps one distance from a rounded box, around its corners too. */
static void round_glow(void) {
  enum { W = 200, H = 140, SPREAD = 18, RADIUS = 21, ALPHA = 0x59 };
  const FbRectI32 all = {0, 0, W, H};
  const MpxFbTarget target = {got, W, H, W, MPX_FB_PIX_ARGB8888, false};
  memset(got, 0, W * H * sizeof(*got));
  mpx_fb_shadow(&target, all, all, 0xFFFFFF00u | ALPHA, RADIUS, SPREAD);
  for (int y = 0; y < H; ++y)
    for (int x = 0; x < W; ++x) {
      const double qx = fabs(x + 0.5 - W / 2.0) - (W / 2.0 - SPREAD - RADIUS);
      const double qy = fabs(y + 0.5 - H / 2.0) - (H / 2.0 - SPREAD - RADIUS);
      const double far = hypot(fmax(qx, 0.0), fmax(qy, 0.0)) +
                         fmin(fmax(qx, qy), 0.0) - RADIUS;
      const double t = 1.0 - fmin(fmax(far / SPREAD, 0.0), 1.0);
      const double level = ALPHA * t * t * (3.0 - 2.0 * t);
      const int shown = (int)(got[y * W + x] & 0xFFu);
      if (fabs(shown - level) > 3.0) {
        printf("FAIL glow at %d,%d: %d instead of %.0f\n", x, y, shown, level);
        exit(1);
      }
    }
}

int main(int argc, char **argv) {
  const int tier = argc > 1 ? atoi(argv[1]) : 4;
  const int frames = argc > 2 ? atoi(argv[2]) : 40;
  for (size_t i = 0u; i < sizeof(luma); ++i)
    luma[i] = (uint8_t)(i * 31u + i / VIDEO_W * 7u);
  for (size_t i = 0u; i < sizeof(chroma[0]); ++i) {
    chroma[0][i] = (uint8_t)(i * 5u);
    chroma[1][i] = (uint8_t)(i * 11u + 40u);
  }
  every_color();
  round_glow();
  every_scene((MpxTier)tier);
  for (size_t i = 0u; i < scene_count; ++i)
    walk((MpxTier)tier, &scenes[i], frames);
  printf("fast drawing: tier %d, %zu frames match\n", tier, compared);
  return 0;
}
