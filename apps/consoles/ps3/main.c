/* clock_gettime(CLOCK_MONOTONIC) for console_app.h frame timing. */
#define _POSIX_C_SOURCE 200809L
#include "ps3_hal.h"

/* The PPU decodes and draws. By the estimate in ../README.md a 720p film takes
 * it longer than its pictures last. */
#define MPX_CONSOLE_STEADY_HEIGHT 480
#include "../console_app.h"
#include "../shared/mpx_console_language.h"
#ifdef MPX_ENABLE_CODECS
#include "../shared/mpx_console_codec.h"
static MpxConsoleCodec g_codec;
#endif

#include <stdio.h>
#ifdef MPX_PS3_SDK
#include <sys/process.h>
#include <sysutil/sysutil.h>
/* Decoding and a TLS handshake need more stack than the default. */
SYS_PROCESS_PARAM(1001, 0x100000)
#endif

static MpxPs3Context g_ps3;
static MpxPlatformHal g_hal;

#if defined(MPX_ENABLE_CODECS) && defined(MPX_LOG_MEDIA)
#include "../smoke/console_log.h"
#include <malloc.h>
static MpxStatus step_and_log(void *ctx, uint32_t step_ms) {
  (void)ctx;
  const MpxStatus st = mpx_player_step(&g_ps3.media_ctx, step_ms);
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

int main(void) {
  MpxStatus st = mpx_ps3_hal_init(&g_ps3, MPX_TIER_3, &g_hal);
  if (st != MPX_OK) {
    printf("MPX_HAL init=%d\n", (int)st);
    return 1;
  }
#ifdef MPX_LOG
  if (freopen("/dev_hdd0/data/multiplex/log.txt", "w", stdout) != NULL) {
    (void)setvbuf(stdout, NULL, _IOLBF, 0);
  }
#endif
  printf("MPX_NET ready=%d\n", (int)g_ps3.network_ready);
  MpxAppConfig cfg = {"ps3", "ps3-rsx-gcm", g_ps3.tier,
                      MPX_PS3_XDR_BUDGET_BYTES, MPX_PAD_PLAYSTATION_START, false};
#ifdef MPX_PS3_SDK
  mpx_console_state.hooks.now_us = mpx_ps3_now_us;
  s32 language = -1;
  if (sysUtilGetSystemParamInt(SYSUTIL_SYSTEMPARAM_ID_LANG, &language) == 0)
    mpx_console_state.hooks.language =
        mpx_console_language(MPX_LANGUAGES_PLAYSTATION, language);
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
#if defined(MPX_ENABLE_CODECS) && defined(MPX_LOG_MEDIA)
  mpx_console_log_init(&g_hal, &mpx_console_state, &g_codec.media,
                       &g_ps3.audio_ctx, log_now_us);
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
