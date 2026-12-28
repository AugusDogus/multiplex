/* clock_gettime(CLOCK_MONOTONIC) for console_app.h frame timing. */
#define _POSIX_C_SOURCE 200809L
#include "xbox_one_hal.h"

#include "../console_app.h"
#ifdef MPX_ENABLE_CODECS
#include "../shared/mpx_console_codec.h"
#include "../smoke/console_log.h"
static MpxConsoleCodec g_codec;
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Usage: multiplex.exe [--server <url>] [--screen home|room|player|detail|pin]
 *                      [--max-frames N] [--dump-frame <path.ppm>]
 * MPX_DUMP_FRAME=<path.ppm> equals --dump-frame. With a dump path the app
 * writes the 1920x1080 framebuffer as a binary PPM after frame N (--max-frames,
 * default 5) and exits; otherwise it runs until the window closes or N frames.
 */

enum { X1_DEFAULT_DUMP_FRAME = 5 };

typedef struct X1Args {
  const char *server_url;
  const char *dump_path;
  uint64_t max_frames; /* 0 = unbounded */
  bool has_screen;
  MpxScreen screen;
} X1Args;

static MpxXboxOneContext g_x1;
static MpxPlatformHal g_hal;
static uint8_t g_ppm_row[MPX_XBOX_ONE_FB_W * 3];

static bool x1_parse_screen(const char *name, MpxScreen *out) {
  static const struct {
    const char *name;
    MpxScreen screen;
  } screens[] = {
      {"home", MPX_SCREEN_HOME},     {"room", MPX_SCREEN_ROOM},
      {"player", MPX_SCREEN_PLAYER}, {"detail", MPX_SCREEN_DETAIL},
      {"pin", MPX_SCREEN_PIN_AUTH},
  };
  for (size_t i = 0u; i < sizeof(screens) / sizeof(screens[0]); ++i) {
    if (strcmp(name, screens[i].name) == 0) {
      *out = screens[i].screen;
      return true;
    }
  }
  return false;
}

static bool x1_parse_args(int argc, char **argv, X1Args *out) {
  memset(out, 0, sizeof(*out));
#ifndef MPX_X1_PACKAGED /* An installed app has no environment. */
  const char *env_dump = getenv("MPX_DUMP_FRAME");
  if (env_dump != NULL && env_dump[0] != '\0') {
    out->dump_path = env_dump;
  }
#endif
  for (int i = 1; i < argc; ++i) {
    const char *arg = argv[i];
    const char *val = i + 1 < argc ? argv[i + 1] : NULL;
    if (val == NULL) {
      fprintf(stderr, "MPX_X1 argument %s needs a value\n", arg);
      return false;
    }
    if (strcmp(arg, "--server") == 0) {
      out->server_url = val;
    } else if (strcmp(arg, "--dump-frame") == 0) {
      out->dump_path = val;
    } else if (strcmp(arg, "--max-frames") == 0) {
      char *end = NULL;
      unsigned long long n = strtoull(val, &end, 10);
      if (end == val || *end != '\0' || n == 0u) {
        fprintf(stderr,
                "MPX_X1 --max-frames wants a positive integer, got "
                "'%s'\n",
                val);
        return false;
      }
      out->max_frames = (uint64_t)n;
    } else if (strcmp(arg, "--screen") == 0) {
      if (!x1_parse_screen(val, &out->screen)) {
        fprintf(stderr,
                "MPX_X1 --screen wants home|room|player|detail|pin, "
                "got '%s'\n",
                val);
        return false;
      }
      out->has_screen = true;
    } else {
      fprintf(stderr, "MPX_X1 unknown argument '%s'\n", arg);
      return false;
    }
    ++i;
  }
  if (out->dump_path != NULL && out->max_frames == 0u) {
    out->max_frames = X1_DEFAULT_DUMP_FRAME;
  }
  return true;
}

/* Binary P6 PPM from the ARGB8888 framebuffer words. */
static bool x1_dump_ppm(const MpxXboxOneContext *ctx, const char *path) {
  FILE *f = fopen(path, "wb");
  if (f == NULL) {
    fprintf(stderr, "MPX_X1 dump_frame open failed path=%s\n", path);
    return false;
  }
  bool ok = fprintf(f, "P6\n%u %u\n255\n", (unsigned)ctx->fb_width,
                    (unsigned)ctx->fb_height) > 0;
  for (uint32_t y = 0u; ok && y < ctx->fb_height; ++y) {
    const uint32_t *row = &ctx->fb_pixels[(size_t)y * ctx->fb_stride_px];
    for (uint32_t x = 0u; x < ctx->fb_width; ++x) {
      g_ppm_row[x * 3u + 0u] = (uint8_t)((row[x] >> 16) & 0xFFu);
      g_ppm_row[x * 3u + 1u] = (uint8_t)((row[x] >> 8) & 0xFFu);
      g_ppm_row[x * 3u + 2u] = (uint8_t)(row[x] & 0xFFu);
    }
    size_t len = (size_t)ctx->fb_width * 3u;
    ok = fwrite(g_ppm_row, 1u, len, f) == len;
  }
  if (fclose(f) != 0) {
    ok = false;
  }
  if (!ok) {
    fprintf(stderr, "MPX_X1 dump_frame write failed path=%s\n", path);
  }
  return ok;
}

int main(int argc, char **argv) {
  X1Args args;
  if (!x1_parse_args(argc, argv, &args)) {
    return 2;
  }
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
  MpxAppConfig cfg = {plat, dev, g_x1.tier, g_x1.app_mem_budget_bytes, MPX_PAD_XBOX, false};

  MpxConsoleAppState *s = &mpx_console_state;
#ifdef MPX_ENABLE_CODECS
  st = mpx_console_codec_init(&g_codec);
  if (st == MPX_OK) {
    st = mpx_console_codec_attach(&g_codec, &g_x1.media_ctx, &g_x1.fb_renderer);
  }
  if (st != MPX_OK) {
    printf("MPX_CODEC init=%d\n", (int)st);
    (void)mpx_xbox_one_hal_shutdown(&g_x1);
    return 1;
  }
  s->hooks = (MpxConsoleHooks){.ctx = &g_codec,
                               .decoder_status = mpx_console_codec_status,
                               .reset_decoder = mpx_console_codec_reset};
  mpx_console_log_init(&g_hal, s, &g_codec.media, &g_x1.audio_ctx,
                       mpx_console_now_us);
#endif
  s->hooks.system_dims = true;
#ifdef _WIN32
  WCHAR locale[LOCALE_NAME_MAX_LENGTH];
  char language[LOCALE_NAME_MAX_LENGTH] = "";
  if (GetUserDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH) > 0)
    for (int i = 0; locale[i] != 0 && locale[i] < 0x80; ++i) {
      language[i] = (char)locale[i];
      language[i + 1] = '\0';
    }
  s->hooks.language = language;
#endif
  st = mpx_console_app_start(s, &g_hal, &g_x1.media_ctx, &g_x1.net_ctx, &cfg,
                             args.server_url);
  if (st != MPX_OK) {
    printf("MPX_CONSOLE start=%d\n", (int)st);
    (void)mpx_xbox_one_hal_shutdown(&g_x1);
    mpx_console_app_release(s);
    return 1;
  }
  if (args.has_screen) {
    st = mpx_app_set_screen(&s->app, args.screen);
    printf("MPX_X1 screen=%d set=%d\n", (int)args.screen, (int)st);
  }

  int rc = 0;
  uint64_t frame = 0u;
  while (!g_x1.quit_requested &&
         (args.max_frames == 0u || frame < args.max_frames)) {
    MpxInputState input = {0};
    if (g_hal.input.poll(g_hal.input.ctx, &input) != MPX_OK) {
      memset(&input, 0, sizeof(input));
    }
    mpx_console_app_frame(s, &g_hal, &cfg, input, mpx_console_now_us());
#ifdef MPX_ENABLE_CODECS
    if (mpx_console_log(g_x1.sound_heard)) {
      printf("MPX_X1 sound device=%d lag_ms=%d gaps=%u\n",
             (int)g_x1.audio_open, (int)(g_x1.sound_lag_q4 / 16),
             (unsigned)g_x1.sound_gaps);
    }
#endif
    ++frame;
  }
  if (args.dump_path != NULL) {
    if (frame != args.max_frames) {
      fprintf(stderr,
              "MPX_X1 dump_frame skipped: window closed after %llu of %llu "
              "frames\n",
              (unsigned long long)frame, (unsigned long long)args.max_frames);
      rc = 1;
    } else if (x1_dump_ppm(&g_x1, args.dump_path)) {
      printf("MPX_X1 dump_frame=%s frame=%llu size=%ux%u\n", args.dump_path,
             (unsigned long long)frame, (unsigned)g_x1.fb_width,
             (unsigned)g_x1.fb_height);
    } else {
      rc = 1;
    }
  }
  mpx_console_app_finish(s, &g_hal);
  (void)mpx_xbox_one_hal_shutdown(&g_x1);
#ifdef MPX_ENABLE_CODECS
  mpx_console_codec_free(&g_codec);
#endif
  /* TLS outlives the HAL sockets, including the transcode stop on close. */
  mpx_console_app_release(s);
  fflush(stdout);
  return rc;
}
