/* clock_gettime(CLOCK_MONOTONIC) for console_app.h frame timing. */
#define _POSIX_C_SOURCE 200809L
#include "ps3_hal.h"

#include "../console_app.h"
#ifdef MPX_ENABLE_CODECS
#include "../shared/mpx_console_codec.h"
static MpxConsoleCodec g_codec;
#endif

#include <stdio.h>
#ifdef MPX_PS3_SDK
#include <sys/process.h>
/* Decoding and a TLS handshake need more stack than the default. */
SYS_PROCESS_PARAM(1001, 0x100000)
#endif

static MpxPs3Context g_ps3;
static MpxPlatformHal g_hal;

#if defined(MPX_ENABLE_CODECS) && defined(MPX_LOG_MEDIA)
static MpxStatus step_and_log(void *ctx, uint32_t step_ms) {
  static uint32_t since_ms;
  MpxStatus st = mpx_player_step(&g_ps3.media_ctx, step_ms);
  since_ms += step_ms;
  if (since_ms >= 1000u) {
    since_ms = 0u;
    mpx_console_codec_log(ctx);
    printf("MPX_AUDIO played=%u dropped=%llu\n",
           atomic_load(&g_ps3.audio_ctx.read_pos),
           (unsigned long long)g_ps3.audio_ctx.frames_dropped);
  }
  return st;
}
#endif

int main(void) {
  MpxStatus st = mpx_ps3_hal_init(&g_ps3, MPX_TIER_3, &g_hal);
  if (st != MPX_OK) {
    printf("MPX_HAL init=%d\n", (int)st);
    return 1;
  }
  printf("MPX_NET ready=%d\n", (int)g_ps3.network_ready);
  MpxAppConfig cfg = {"ps3", "ps3-rsx-gcm", g_ps3.tier,
                      MPX_PS3_XDR_BUDGET_BYTES, MPX_PAD_PLAYSTATION_START};
#ifdef MPX_PS3_SDK
  mpx_console_state.hooks.now_us = mpx_ps3_now_us;
#endif
#ifdef MPX_ENABLE_CODECS
  st = mpx_console_codec_init(&g_codec);
  if (st == MPX_OK) {
    st = mpx_console_codec_attach(&g_codec, &g_ps3.media_ctx,
                                  &g_ps3.fb_renderer);
  }
  if (st != MPX_OK) {
    printf("MPX_CODEC init=%d\n", (int)st);
    (void)mpx_ps3_hal_shutdown(&g_ps3);
    return 1;
  }
  mpx_console_state.hooks.ctx = &g_codec;
#ifdef MPX_LOG_MEDIA
  mpx_console_state.hooks.step_media = step_and_log;
#endif
  mpx_console_state.hooks.decoder_status = mpx_console_codec_status;
  mpx_console_state.hooks.reset_decoder = mpx_console_codec_reset;
#endif
  int rc =
      mpx_console_app_run(&g_hal, &g_ps3.media_ctx, &g_ps3.net_ctx, &cfg, NULL);
  (void)mpx_ps3_hal_shutdown(&g_ps3);
#ifdef MPX_ENABLE_CODECS
  mpx_console_codec_free(&g_codec);
#endif
  /* TLS outlives the HAL sockets, including the transcode stop on close. */
  mpx_console_app_release(&mpx_console_state);
  return rc;
}
