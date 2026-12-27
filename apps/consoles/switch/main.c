/* clock_gettime(CLOCK_MONOTONIC) for console_app.h frame timing. */
#define _POSIX_C_SOURCE 200809L
#include "switch_hal.h"

static MpxSwitchContext g_sw;
/* begin_frame re-detects docked (Tier 2) vs handheld (Tier 3) every frame. */
#define MPX_CONSOLE_APP_BEFORE_RENDER(app) ((app)->tier = g_sw.tier)

#include "../console_app.h"
#ifdef MPX_ENABLE_CODECS
#include "../shared/mpx_console_codec.h"
static MpxConsoleCodec g_codec;
#endif

#include <stdio.h>

static MpxPlatformHal g_hal;

#ifdef MPX_SWITCH_LIBNX
static int sw_run(const MpxAppConfig *cfg) {
  MpxConsoleAppState *s = &mpx_console_state;
  if (g_sw.network_ready) {
    if (mpx_console_app_start(s, &g_hal, &g_sw.media_ctx, &g_sw.net_ctx, cfg,
                              NULL) != MPX_OK) {
      return 1;
    }
  } else {
    /* libnx socket calls require a successful socketInitializeDefault. */
    if (mpx_app_init(&s->app, cfg, 0u) != MPX_OK) {
      return 1;
    }
    s->player = &g_sw.media_ctx;
    s->clock_origin_us = s->last_frame_us = mpx_console_now_us();
    mpx_console_go_offline(s, MPX_ERR_IO);
  }
  while (appletMainLoop()) {
    MpxInputState input = {0};
    (void)g_hal.input.poll(g_hal.input.ctx, &input);
    mpx_console_app_frame(s, &g_hal, cfg, input, mpx_console_now_us());
  }
  mpx_console_app_finish(s, &g_hal);
  return 0;
}
#endif

int main(void) {
  bool docked = true;
#ifdef MPX_SWITCH_LIBNX
  docked = appletGetOperationMode() == AppletOperationMode_Console;
#endif
  MpxStatus st = mpx_switch_hal_init(&g_sw, docked, &g_hal);
  if (st != MPX_OK) {
    printf("MPX_HAL init=%d\n", (int)st);
    return 1;
  }
  printf("MPX_NET ready=%d\n", (int)g_sw.network_ready);
  MpxAppConfig cfg = {"switch", "switch-deko3d-nvdec", g_sw.tier,
                      MPX_SWITCH_RAM_BUDGET_BYTES, MPX_PAD_SWITCH};
#ifdef MPX_ENABLE_CODECS
  st = mpx_console_codec_init(&g_codec);
  if (st == MPX_OK) {
    st = mpx_console_codec_attach(&g_codec, &g_sw.media_ctx, &g_sw.fb_renderer);
  }
  if (st != MPX_OK) {
    printf("MPX_CODEC init=%d\n", (int)st);
    mpx_console_codec_free(&g_codec);
    (void)mpx_switch_hal_shutdown(&g_sw);
    return 1;
  }
  mpx_console_state.hooks =
      (MpxConsoleHooks){.ctx = &g_codec,
                        .decoder_status = mpx_console_codec_status,
                        .reset_decoder = mpx_console_codec_reset};
#endif
#ifdef MPX_SWITCH_LIBNX
  int rc = sw_run(&cfg);
#else
  int rc =
      mpx_console_app_run(&g_hal, &g_sw.media_ctx, &g_sw.net_ctx, &cfg, NULL);
#endif
  (void)mpx_switch_hal_shutdown(&g_sw);
#ifdef MPX_ENABLE_CODECS
  mpx_console_codec_free(&g_codec);
#endif
  /* TLS outlives the HAL sockets, including the transcode stop on close. */
  mpx_console_app_release(&mpx_console_state);
  return rc;
}
