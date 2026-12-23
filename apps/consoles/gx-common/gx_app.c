#include "gx_app.h"
#include "gx_media_codec.h"
#include "gx_tls.h"

/* GX uploads take at most 128 KiB a picture, and a 240x136 backdrop is the
 * largest an SD tier asks for. TLS is attached here, with a console entropy
 * source, once the network is up. */
#define MPX_ART_RGBA_BYTES (240 * 136 * 4)
#define MPX_CONSOLE_EXTERNAL_TLS
#ifdef MPX_GX_TOGETHER_URL
#define MPX_PLEX_TOGETHER_URL MPX_GX_TOGETHER_URL
#endif
#ifdef MPX_GX_SYNCPLAY_URL
#define MPX_PLEX_SYNCPLAY_URL MPX_GX_SYNCPLAY_URL
#endif
#include "../console_app.h"

#if defined(__GAMECUBE__) || defined(__WII__)
#include <gccore.h>
#include <malloc.h>
#include <ogc/lwp_watchdog.h>
#endif

#include <stdio.h>
#include <string.h>

static MpxGxContext g_gx;
static MpxPlatformHal g_hal;
static MpxGxMediaCodec g_codec;
#ifdef MPX_GX_DEBUG_STATS
static unsigned aac_underruns;
#endif

_Static_assert(sizeof(MpxConsoleAppState) + sizeof(g_hal) + sizeof(g_codec) <=
                   4u * 1024u * 1024u,
               "GX app exceeds its 4 MiB MEM1 budget");

static void log_memory(void) {
#if defined(__GAMECUBE__) || defined(__WII__)
  static size_t peak;
  struct mallinfo info = mallinfo();
  if (info.arena > peak)
    peak = info.arena;
  printf("MPX_MEM heap_used=%lu heap_arena=%lu heap_high_water=%lu "
         "mem1_free=%lu app=%lu\n",
         (unsigned long)info.uordblks, (unsigned long)info.arena,
         (unsigned long)peak, (unsigned long)SYS_GetArena1Size(),
         (unsigned long)sizeof(MpxConsoleAppState));
#endif
}

/* Do not submit synthetic PCM or count it as decoded audio during priming
 * or when the AAC stream ends just before EXTINF. */
static MpxStatus step_without_pcm(uint32_t delta_ms) {
  MpxPcmReader reader = g_gx.media_ctx.read_pcm;
  g_gx.media_ctx.read_pcm = NULL;
  MpxStatus st = mpx_gx_hal_step_media(&g_gx, delta_ms);
  g_gx.media_ctx.read_pcm = reader;
  return st;
}

static MpxStatus step_media(void *ctx, uint32_t delta_ms) {
  (void)ctx;
  MpxMediaPlayer *player = &g_gx.media_ctx;
  if (g_codec.aac.have_time && player->position_ms < g_codec.aac.next_ms) {
    uint64_t delay = g_codec.aac.next_ms - player->position_ms;
    uint32_t prime = delay < delta_ms ? (uint32_t)delay : delta_ms;
    MpxStatus st = step_without_pcm(prime);
    if (st != MPX_OK || prime == delta_ms)
      return st;
    delta_ms -= prime;
  }
  uint64_t start = player->position_ms;
  g_codec.aac.underrun = false;
  MpxStatus st = mpx_gx_hal_step_media(&g_gx, delta_ms);
  if (st != MPX_ERR_INCOMPLETE || !g_codec.aac.underrun)
    return st;
#ifdef MPX_GX_DEBUG_STATS
  aac_underruns++;
#endif
  uint64_t advanced = player->position_ms - start;
  return step_without_pcm(advanced < delta_ms ? delta_ms - advanced : 0);
}

static MpxStatus decoder_status(void *ctx) {
  (void)ctx;
  return g_codec.status;
}

static void reset_decoder(void *ctx) {
  (void)ctx;
  mpx_gx_media_reset(&g_codec);
}

static uint64_t gx_now_us(void *ctx) {
  (void)ctx;
#if defined(__GAMECUBE__) || defined(__WII__)
  return ticks_to_microsecs(gettime());
#else
  return mpx_console_now_us();
#endif
}

/* The software decoders keep up with a small picture only. The player asks for
 * a transcode decision with this very URL, so both agree. */
static MpxStatus open_gx_stream(void *ctx, MpxMediaKind kind, const char *url,
                                uint64_t start) {
  const char *resolution = strstr(url, "&videoResolution=");
  const char *suffix = resolution ? strchr(resolution + 1, '&') : NULL;
  if (!suffix)
    return MPX_ERR_PROTOCOL;
  char bounded[MPX_HLS_URI_MAX];
  int n = snprintf(bounded, sizeof(bounded), "%.*s&videoResolution=%ux%u%s",
                   (int)(resolution - url), url, MPX_GX_VIDEO_WIDTH,
                   MPX_GX_VIDEO_HEIGHT, suffix);
  if (n < 0 || (size_t)n >= sizeof(bounded))
    return MPX_ERR_BUFFER_TOO_SMALL;
  return g_gx.media.open_stream(ctx, kind, bounded, start);
}

#ifdef MPX_GX_AUTO_PLAY
/* Unattended emulator runs: play the first title Home shows, from its start. */
static void auto_play(MpxConsoleAppState *s) {
  static bool done;
  const MpxCatalogItem *item = mpx_app_focused_item(&s->app);
  if (done || s->link != MPX_CONSOLE_LINK_ONLINE || item == NULL ||
      (item->type != MPX_ITEM_MOVIE && item->type != MPX_ITEM_EPISODE))
    return;
  done = true;
  mpx_app_play(&s->app, item, 0u);
}
#endif

#ifdef MPX_GX_DEBUG_STATS
static void log_video(void) {
  static uint32_t last_quads;
  static uint64_t last_pts;
  if (g_gx.yuv_quads != last_quads &&
      (!last_quads || last_pts != g_codec.last_video_pts_ms)) {
    last_pts = g_codec.last_video_pts_ms;
    printf("MPX_VIDEO segments=%llu position=%llu pts=%llu yuv_quads=%lu "
           "non_uniform_y=%lu\n",
           (unsigned long long)g_gx.media_ctx.segments_fetched,
           (unsigned long long)g_gx.media_ctx.position_ms,
           (unsigned long long)last_pts, (unsigned long)g_gx.yuv_quads,
           (unsigned long)g_codec.non_uniform_y_samples);
  }
  last_quads = g_gx.yuv_quads;
}

static void log_media(void) {
  printf("MPX_MEDIA video=%ux%u stream_type=%u video_frames_decoded=%llu "
         "aac_frames=%llu nonzero_pcm=%llu audio_frames=%llu "
         "aac_dropped=%llu ring_dropped=%llu aac_underruns=%u\n",
         g_codec.video_width, g_codec.video_height,
         g_gx.media_ctx.ts.video_stream_type,
         (unsigned long long)g_gx.media_ctx.video_frames_decoded,
         (unsigned long long)g_codec.aac.aac_frames_decoded,
         (unsigned long long)g_codec.aac.nonzero_pcm_samples,
         (unsigned long long)g_gx.media_ctx.audio_frames_decoded,
         (unsigned long long)g_codec.aac.dropped_frames,
         (unsigned long long)g_gx.audio_ctx.frames_dropped, aac_underruns);
}
#endif

static MpxStatus start(MpxConsoleAppState *s, const MpxAppConfig *cfg) {
  MpxStatus st = mpx_gx_hal_init_network(&g_gx, true, 20);
  printf("MPX_NET status=%d ip=%s gateway=%s\n", st, g_gx.local_ip,
         g_gx.gateway_ip);
  if (g_gx.network_ready) {
    st = mpx_gx_tls_init(&g_gx);
    printf("MPX_TLS init=%d\n", st);
  }
  s->hooks = (MpxConsoleHooks){.step_media = step_media,
                               .decoder_status = decoder_status,
                               .reset_decoder = reset_decoder,
                               .now_us = gx_now_us};
  return mpx_console_app_start(s, &g_hal, &g_gx.media_ctx, &g_gx.net_ctx, cfg,
                               NULL);
}

int mpx_gx_run(MpxGxConsoleModel model, const MpxAppConfig *cfg) {
  MpxConsoleAppState *s = &mpx_console_state;
  if (mpx_gx_hal_init(&g_gx, model, &g_hal) != MPX_OK)
    return 1;
  if (mpx_gx_media_attach(&g_codec, &g_gx) != MPX_OK) {
    mpx_gx_hal_shutdown(&g_gx);
    return 1;
  }
  g_hal.media.open_stream = open_gx_stream;
  log_memory();
  if (start(s, cfg) != MPX_OK) {
    mpx_gx_hal_shutdown(&g_gx);
    return 1;
  }
  log_memory();
  for (;;) {
    MpxInputState input = {0};
    if (g_hal.input.poll(g_hal.input.ctx, &input) != MPX_OK)
      memset(&input, 0, sizeof(input));
#ifdef MPX_GX_AUTO_PLAY
    auto_play(s);
#endif
    mpx_console_app_frame(s, &g_hal, cfg, input, gx_now_us(NULL));
#ifdef MPX_GX_DEBUG_STATS
    log_video();
#endif
    if (s->app.perf.frame_index % 60u == 0u && s->playing_key[0] != '\0') {
      log_memory();
#ifdef MPX_GX_DEBUG_STATS
      log_media();
#endif
    }
  }
}
