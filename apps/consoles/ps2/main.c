/* clock_gettime(CLOCK_MONOTONIC) for console_app.h frame timing. */
#define _POSIX_C_SOURCE 200809L
#include "ps2_hal.h"

/* The largest picture a 480i page asks for. */
#define MPX_ART_RGBA_BYTES (240 * 136 * 4)
#include "../console_app.h"
#include "../shared/mpx_console_language.h"
#ifdef MPX_ENABLE_CODECS
#include "../shared/mpx_console_codec.h"
static MpxConsoleCodec g_codec;
#endif

#include <stdio.h>
#ifdef _EE
#include <osd_config.h>
#endif

static MpxPs2Context g_ps2;
static MpxPlatformHal g_hal;

#ifdef _EE
/* The link and DHCP take seconds, and go on beside the interface. */
static bool network_up(void *ctx, MpxConsoleFault *fault) {
  (void)ctx;
  static bool ready;
  if (!ready && mpx_ps2_network_up(&g_ps2, &fault->why)) {
    ready = true;
#ifdef MPX_LOG
    mpx_ps2_log_to_network();
#endif
    printf("MPX_NET ready=1\n");
  }
  fault->status =
      fault->why == MPX_REACH_NO_ADDRESS ? MPX_ERR_TIMEOUT : MPX_ERR_IO;
  fault->code = g_ps2.network_code;
  return ready;
}
#endif

#if defined(MPX_ENABLE_CODECS) && defined(MPX_LOG_MEDIA)
#include "../smoke/console_log.h"
#include <malloc.h>
static MpxStatus step_and_log(void *ctx, uint32_t step_ms) {
  (void)ctx;
  const MpxStatus st = mpx_player_step(&g_ps2.media_ctx, step_ms);
  if (!mpx_console_log(0u)) {
    return st;
  }
  const struct mallinfo m = mallinfo();
  printf("MPX_MEMORY used_kb=%u heap_kb=%u\n", (unsigned)(m.uordblks / 1024),
         (unsigned)(m.arena / 1024));
  return st;
}
static uint64_t log_now_us(void) {
  return mpx_console_time_us(&mpx_console_state);
}
#endif

#ifdef MPX_ENABLE_CODECS
/* The software decoder keeps up with a small picture only. The menu offers no
 * larger one, and this makes sure. The player asks for a transcode decision with
 * this very URL, so both agree. */
static MpxStatus (*g_open_stream)(void *, MpxMediaKind, const char *, uint64_t);
static MpxStatus open_small_stream(void *ctx, MpxMediaKind kind,
                                   const char *url, uint64_t start) {
  char capped[MPX_HLS_URI_MAX];
  MpxStatus st = mpx_dc_media_cap_url(url, capped, sizeof(capped));
  return st == MPX_OK ? g_open_stream(ctx, kind, capped, start) : st;
}
#endif

int main(void) {
  MpxStatus st = mpx_ps2_hal_init(&g_ps2, &g_hal);
  if (st != MPX_OK) {
    printf("MPX_HAL init=%d\n", (int)st);
    return 1;
  }
  MpxAppConfig cfg = {"ps2", "ps2-ee-gs", MPX_TIER_4,
                      MPX_PS2_EE_RAM_BUDGET_BYTES, MPX_PAD_PLAYSTATION_START,
                      g_ps2.quads.wide};
#ifdef _EE
  mpx_console_state.hooks.now_us = mpx_ps2_now_us;
  mpx_console_state.hooks.network_up = network_up;
  mpx_console_state.hooks.language =
      mpx_console_language(MPX_LANGUAGES_PLAYSTATION, configGetLanguage());
#endif
#ifdef MPX_ENABLE_CODECS
  st = mpx_console_codec_init(&g_codec);
  if (st == MPX_OK) {
    st = mpx_console_codec_attach(&g_codec, &g_ps2.media_ctx,
                                  &g_ps2.artwork);
  }
  if (st != MPX_OK) {
    printf("MPX_CODEC init=%d\n", (int)st);
    (void)mpx_ps2_hal_shutdown(&g_ps2);
    return 1;
  }
  g_open_stream = g_hal.media.open_stream;
  g_hal.media.open_stream = open_small_stream;
  mpx_console_state.hooks.quality_count =
      mpx_dc_media_qualities(mpx_console_state.hooks.qualities);
  mpx_console_state.hooks.ctx = &g_codec;
#ifdef MPX_LOG_MEDIA
  mpx_console_state.hooks.step_media = step_and_log;
#endif
  mpx_console_state.hooks.decoder_status = mpx_console_codec_status;
  mpx_console_state.hooks.reset_decoder = mpx_console_codec_reset;
#endif
#if defined(MPX_ENABLE_CODECS) && defined(MPX_LOG_MEDIA)
  mpx_console_log_init(&g_hal, &mpx_console_state, &g_codec.media,
                       &g_ps2.audio_ctx, log_now_us);
#endif
  int rc =
      mpx_console_app_run(&g_hal, &g_ps2.media_ctx, &g_ps2.net_ctx, &cfg, NULL);
  (void)mpx_ps2_hal_shutdown(&g_ps2);
#ifdef MPX_ENABLE_CODECS
  mpx_console_codec_free(&g_codec);
#endif
  /* TLS outlives the HAL sockets, including the transcode stop on close. */
  mpx_console_app_release(&mpx_console_state);
  return rc;
}
