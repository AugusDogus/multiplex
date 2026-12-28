#define _POSIX_C_SOURCE 200809L
/*
 * How long the CPU renderer takes on one core, per page and tier: a still page,
 * focus moving, artwork crossfading, new artwork arriving, and the player over
 * video with its controls shown and hidden.
 *
 * Frames advance 1/60 s. Only drawing is timed, not building the draw list.
 * estimate/ runs this for the consoles' own CPUs.
 */
#include "../shared/mpx_console_bands.h"
#include "fake_art.h"
#include "scenes.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef BENCH_ESTIMATE
/* Another CPU's time, from qemu_cost.c. */
#include <fcntl.h>
#include <unistd.h>
enum { FRAMES = 160, VIDEO_FRAMES = 3 };
#else
enum { FRAMES = 240, VIDEO_FRAMES = 60 };
#endif
enum { MAX_W = 1920, MAX_H = 1080, VIDEO_W = 1280, VIDEO_H = 720 };

static MpxApp app;
static MpxDrawList list;
static MpxFbRenderer renderer;
static MpxBands bands;
static uint8_t pool[MPX_ART_POOL_FHD];
static uint32_t screen[MAX_W * MAX_H];
static uint8_t luma[VIDEO_W * VIDEO_H], chroma[2][VIDEO_W * VIDEO_H / 4];
static uint64_t video_ms;
static uint16_t video_w, video_h;
static uint64_t took_ns[FRAMES];
static const char *only; /* Cases with this in their name. */

static uint64_t cpu_ns(bool start) {
#ifdef BENCH_ESTIMATE
  static int answer = -1;
  char text[21] = "";
  (void)syscall(0x7E57, (long)start);
  if (answer < 0)
    answer = open(getenv("BENCH_ANSWER"), O_RDONLY);
  if (pread(answer, text, sizeof(text) - 1u, 0) != (ssize_t)sizeof(text) - 1) {
    fprintf(stderr, "run this with estimate.sh\n");
    exit(1);
  }
  return strtoull(text, NULL, 10);
#else
  (void)start;
  struct timespec t;
  (void)clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
  return (uint64_t)t.tv_sec * UINT64_C(1000000000) + (uint64_t)t.tv_nsec;
#endif
}

static bool wanted(const char *what) {
  return only == NULL || strstr(what, only) != NULL;
}

static MpxStatus pull(void *ctx, uint64_t position_ms, MpxFbVideoFrame *out) {
  (void)ctx, (void)position_ms;
  *out = (MpxFbVideoFrame){.y_or_rgba = luma, .u_plane = chroma[0],
                           .v_plane = chroma[1], .width = video_w,
                           .height = video_h, .y_stride = VIDEO_W,
                           .uv_stride = VIDEO_W / 2, .pts_ms = video_ms};
  return MPX_OK;
}

static uint64_t draw(uint32_t buttons, uint32_t ms) {
  const MpxInputState input = {.buttons_pressed = buttons};
  (void)mpx_app_tick(&app, &input, app.now_ms + ms);
  if (mpx_app_render(&app, &list, 16667u) != MPX_OK) {
    fprintf(stderr, "page does not render\n");
    exit(1);
  }
  const MpxRect vp = list.layout.viewport;
  const MpxFbTarget target = {screen, (uint32_t)vp.w, (uint32_t)vp.h,
                              (uint32_t)vp.w, MPX_FB_PIX_ARGB8888,
                              app.tier == MPX_TIER_4};
  const uint64_t from = cpu_ns(true);
  (void)mpx_bands_draw_alone(&bands, &renderer, &target, &list);
  return cpu_ns(false) - from;
}

static int by_size(const void *a, const void *b) {
  const uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
  return x < y ? -1 : x > y;
}

/* Frames that drew nothing count only for a still page. */
static void report(const char *what, size_t n) {
  if (!wanted(what))
    return;
  uint64_t total = 0u;
  for (size_t i = 0u; i < n; ++i)
    total += took_ns[i];
  qsort(took_ns, n, sizeof(took_ns[0]), by_size);
  printf("tier%u %-22s mean %8.3f  p95 %8.3f  worst %8.3f ms\n",
         (unsigned)app.tier, what, (double)total / 1e6 / (double)n,
         (double)took_ns[n * 95u / 100u] / 1e6, (double)took_ns[n - 1u] / 1e6);
}

static void open_scene(MpxTier tier, const char *name, bool artwork) {
  const MpxAppConfig cfg = {"bench", "bench", tier, 0u, MPX_PAD_PLAYSTATION, false};
  mpx_fb_renderer_init(&renderer, pool, sizeof(pool));
  mpx_fb_renderer_set_video_hook(&renderer, (MpxFbVideoHook){NULL, pull});
  memset(&bands, 0, sizeof(bands));
  (void)mpx_app_init(&app, &cfg, 1000u);
  (void)mpx_app_seed_demo(&app);
  for (size_t i = 0u; i < scene_count; ++i)
    if (!strcmp(scenes[i].name, name)) {
      scenes[i].open(&app);
      fake_art_everywhere(&app);
      (void)draw(0u, 16u);
      while (artwork && fake_art_step(&app, &renderer))
        (void)draw(0u, 16u);
      for (int f = 0; f < 60; ++f) /* Every fade is over. */
        (void)draw(0u, 16u);
      return;
    }
  fprintf(stderr, "no scene %s\n", name);
  exit(1);
}

static void still(MpxTier tier, const char *scene) {
  char what[40], whole[40];
  snprintf(what, sizeof(what), "%s still", scene);
  snprintf(whole, sizeof(whole), "%s whole", scene);
  if (!wanted(what) && !wanted(whole))
    return;
  open_scene(tier, scene, true);
  for (size_t f = 0u; f < FRAMES; ++f)
    took_ns[f] = draw(0u, 16u);
  report(what, FRAMES);
  for (size_t f = 0u; f < 20u; ++f) {
    memset(&bands, 0, sizeof(bands));
    took_ns[f] = draw(0u, 16u);
  }
  report(whole, 20u);
}

/* A press every 20 frames, there and back, with each new backdrop fading in. */
static void moving(MpxTier tier, const char *scene) {
  char what[40];
  snprintf(what, sizeof(what), "%s focus moving", scene);
  if (!wanted(what))
    return;
  open_scene(tier, scene, true);
  for (int round = 0; round < 2; ++round) /* The first asks for the artwork. */
    for (size_t f = 0u; f < FRAMES; ++f) {
      const uint32_t button = f / 80u % 2u == 0u ? MPX_BTN_RIGHT : MPX_BTN_LEFT;
      took_ns[f] = draw(f % 20u == 0u ? button : 0u, 16u);
      (void)fake_art_step(&app, &renderer);
    }
  report(what, FRAMES);
}

static void crossfade(MpxTier tier, const char *scene) {
  char what[40];
  snprintf(what, sizeof(what), "%s crossfade", scene);
  if (!wanted(what))
    return;
  open_scene(tier, scene, true);
  (void)draw(MPX_BTN_RIGHT, 16u);
  for (int f = 0; f < 60; ++f) {
    (void)fake_art_step(&app, &renderer);
    (void)draw(0u, 16u);
  }
  (void)draw(MPX_BTN_LEFT, 16u);
  while (app.now_ms != app.ambient_ms) /* Until the next backdrop starts. */
    (void)draw(0u, 16u);
  size_t n = 0u;
  for (; n < 13u; ++n)
    took_ns[n] = draw(0u, 16u);
  report(what, n);
}

static void new_artwork(MpxTier tier, const char *scene) {
  char what[40];
  snprintf(what, sizeof(what), "%s new artwork", scene);
  if (!wanted(what))
    return;
  open_scene(tier, scene, false);
  size_t n = 0u;
  while (n < FRAMES && fake_art_step(&app, &renderer))
    took_ns[n++] = draw(0u, 16u);
  report(what, n);
}

/* Every frame has a new picture, which a 60 Hz film would. */
static void video(MpxTier tier, bool controls, uint16_t w, uint16_t h) {
  char what[40];
  snprintf(what, sizeof(what), "%ux%u video%s", (unsigned)w, (unsigned)h,
           controls ? " + controls" : "");
  if (!wanted(what))
    return;
  video_w = w;
  video_h = h;
  open_scene(tier, "player", true);
  app.player_paused = false;
  size_t n = 0u;
  for (; n < VIDEO_FRAMES; ++n) {
    app.hud = controls ? MPX_HUD_BAR : MPX_HUD_HIDDEN;
    app.hud_until_ms = app.now_ms + 5000u;
    app.player_pos_ms += 16u;
    video_ms += 16u;
    took_ns[n] = draw(0u, 16u);
  }
  report(what, n);
}

int main(int argc, char **argv) {
  static const MpxTier tiers[] = {MPX_TIER_4, MPX_TIER_3, MPX_TIER_2};
  for (size_t i = 0u; i < sizeof(luma); ++i)
    luma[i] = (uint8_t)(16u + (i * 31u + i / VIDEO_W * 7u) % 219u);
  for (size_t i = 0u; i < sizeof(chroma[0]); ++i) {
    chroma[0][i] = (uint8_t)(i * 5u);
    chroma[1][i] = (uint8_t)(i * 11u + 40u);
  }
  only = argc > 2 ? argv[2] : NULL;
  for (size_t t = 0u; t < 3u; ++t) {
    const MpxTier tier = tiers[t];
    if (argc > 1 && atoi(argv[1]) != (int)tier)
      continue;
    const bool sd = tier == MPX_TIER_4;
    still(tier, "home-down");
    still(tier, "library");
    moving(tier, "home-down");
    moving(tier, "library");
    if (tier == MPX_TIER_2) /* The others change backdrop at once. */
      crossfade(tier, "home-down");
    new_artwork(tier, "library");
    video(tier, false, sd ? 640u : 1280u, sd ? 360u : 720u);
    video(tier, true, sd ? 640u : 1280u, sd ? 360u : 720u);
  }
  return 0;
}
