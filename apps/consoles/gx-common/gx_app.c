#include "gx_app.h"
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
#include "../smoke/console_log.h"
#ifdef MPX_GALLERY
#include "../smoke/gallery.h"
#endif

#if defined(__GAMECUBE__) || defined(__WII__)
#include <gccore.h>
#include <malloc.h>
#include <ogc/lwp_watchdog.h>
#endif

#include <stdio.h>
#include <string.h>

static MpxGxContext g_gx;
static MpxPlatformHal g_hal;
static MpxDcMedia g_decoder;
static MpxStatus (*g_gx_poll)(void *ctx, MpxInputState *out);

_Static_assert(sizeof(MpxConsoleAppState) + sizeof(g_hal) + sizeof(g_decoder) <=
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

static MpxStatus decoder_status(void *ctx) {
  (void)ctx;
  return g_decoder.status;
}

static void reset_decoder(void *ctx) {
  (void)ctx;
  mpx_dc_media_reset(&g_decoder);
}

static uint64_t gx_now_us(void *ctx) {
  (void)ctx;
#if defined(__GAMECUBE__) || defined(__WII__)
  return ticks_to_microsecs(gettime());
#else
  return mpx_console_now_us();
#endif
}

static uint64_t decoder_now_us(void) { return gx_now_us(NULL); }

/* Asks the server for a transcode the software decoder keeps up with. The
 * player asks for a transcode decision with this very URL, so both agree. */
static MpxStatus open_gx_stream(void *ctx, MpxMediaKind kind, const char *url,
                                uint64_t start) {
  static char capped[MPX_HLS_URI_MAX];
  MpxStatus st = mpx_dc_media_cap_url(url, capped, sizeof(capped));
  return st == MPX_OK ? g_gx.media.open_stream(ctx, kind, capped, start) : st;
}

/* The hints show the buttons of the controller in use. */
static MpxStatus poll_input(void *ctx, MpxInputState *out) {
  MpxStatus st = g_gx_poll(ctx, out);
  mpx_console_state.app.pad = g_gx.pad;
  return st;
}

static MpxStatus start(MpxConsoleAppState *s, const MpxAppConfig *cfg) {
  MpxStatus st = mpx_gx_hal_init_network(&g_gx, true, 20);
  printf("MPX_NET status=%d ip=%s gateway=%s\n", st, g_gx.local_ip,
         g_gx.gateway_ip);
  if (g_gx.network_ready) {
    st = mpx_gx_tls_init(&g_gx);
    printf("MPX_TLS init=%d\n", st);
  }
  s->hooks = (MpxConsoleHooks){.decoder_status = decoder_status,
                               .reset_decoder = reset_decoder,
                               .now_us = gx_now_us};
  s->hooks.quality_count = mpx_dc_media_qualities(s->hooks.qualities);
  return mpx_console_app_start(s, &g_hal, &g_gx.media_ctx, &g_gx.net_ctx, cfg,
                               NULL);
}

int mpx_gx_run(MpxGxConsoleModel model, const MpxAppConfig *cfg) {
  MpxConsoleAppState *s = &mpx_console_state;
  if (mpx_gx_hal_init(&g_gx, model, &g_hal) != MPX_OK)
    return 1;
#ifdef MPX_GALLERY
  mpx_gallery(&g_hal, cfg);
#endif
  if (mpx_dc_media_attach(&g_decoder, &g_gx.media_ctx, decoder_now_us) !=
      MPX_OK) {
    mpx_gx_hal_shutdown(&g_gx);
    return 1;
  }
  g_gx.decoder = &g_decoder;
  g_gx_poll = g_hal.input.poll;
  g_hal.input.poll = poll_input;
  mpx_console_log_init(&g_hal, s, &g_decoder, &g_gx.audio_ctx, decoder_now_us);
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
    mpx_console_app_frame(s, &g_hal, cfg, input, gx_now_us(NULL));
    if (mpx_console_log(g_gx.heard))
      log_memory();
  }
}
