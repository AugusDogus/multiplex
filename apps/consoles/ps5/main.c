/* clock_gettime(CLOCK_MONOTONIC) for console_app.h frame timing. */
#define _POSIX_C_SOURCE 200809L
#include "ps5_hal.h"

#include "../console_app.h"
#include "../shared/mpx_console_language.h"
#ifdef MPX_ENABLE_CODECS
#include "../shared/mpx_console_codec.h"
static MpxConsoleCodec g_codec;
#endif

#include <stdio.h>
#ifdef __PROSPERO__
/* The toolchain has no header for it. 1 is the language, as on the PS4. */
int32_t sceSystemServiceParamGetInt(int32_t id, int32_t *value);
#endif

static MpxPs5Context g_ps5;
static MpxPlatformHal g_hal;

int main(void) {
  /* Each line goes to whoever sent the payload as it is written, or the last
   * ones before a crash would be missing. */
  static char line[512];
  (void)setvbuf(stdout, line, _IOLBF, sizeof(line));
  MpxStatus st = mpx_ps5_hal_init(&g_ps5, true, &g_hal);
  if (st != MPX_OK) {
    printf("MPX_HAL init=%d\n", (int)st);
    return 1;
  }
  printf("MPX_NET ready=%d\n", (int)g_ps5.network_ready);
  MpxAppConfig cfg = {"ps5", "ps5-prospero", MPX_TIER_2,
                      MPX_PS5_RAM_BUDGET_BYTES, MPX_PAD_PLAYSTATION, false};
#ifdef MPX_ENABLE_CODECS
  st = mpx_console_codec_init(&g_codec);
  if (st == MPX_OK) {
    st = mpx_console_codec_attach(&g_codec, &g_ps5.media_ctx,
                                  &g_ps5.fb_renderer);
  }
  if (st != MPX_OK) {
    printf("MPX_CODEC init=%d\n", (int)st);
    (void)mpx_ps5_hal_shutdown(&g_ps5);
    return 1;
  }
  mpx_console_state.hooks =
      (MpxConsoleHooks){.ctx = &g_codec,
                        .decoder_status = mpx_console_codec_status,
                        .reset_decoder = mpx_console_codec_reset};
#endif
  mpx_console_state.hooks.system_dims = true;
#ifdef __PROSPERO__
  int32_t language = -1;
  if (sceSystemServiceParamGetInt(1, &language) == 0)
    mpx_console_state.hooks.language =
        mpx_console_language(MPX_LANGUAGES_PLAYSTATION, language);
#endif
  int rc =
      mpx_console_app_run(&g_hal, &g_ps5.media_ctx, &g_ps5.net_ctx, &cfg, NULL);
  (void)mpx_ps5_hal_shutdown(&g_ps5);
#ifdef MPX_ENABLE_CODECS
  mpx_console_codec_free(&g_codec);
#endif
  /* TLS outlives the HAL sockets, including the transcode stop on close. */
  mpx_console_app_release(&mpx_console_state);
  return rc;
}
