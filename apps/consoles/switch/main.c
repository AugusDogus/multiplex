/* clock_gettime(CLOCK_MONOTONIC) for console_app.h frame timing. */
#define _POSIX_C_SOURCE 200809L
#include "switch_hal.h"

static MpxSwitchContext g_sw;

#include "../console_app.h"
#ifdef MPX_ENABLE_CODECS
#include "../shared/mpx_console_codec.h"
static MpxConsoleCodec g_codec;
#endif

#include <stdio.h>

static MpxPlatformHal g_hal;

#ifdef MPX_SWITCH_LIBNX
#include <sys/iosupport.h>

/* A .nro has no terminal. The system debug log shows up in emulators and
 * debuggers, so scripts/smoke-ryujinx.sh can read MPX_PERF from it. */
static ssize_t sw_log_write(struct _reent *r, void *fd, const char *text,
                            size_t len) {
  (void)r;
  (void)fd;
  svcOutputDebugString(text, len);
  return (ssize_t)len;
}

static void sw_log_init(void) {
  static const devoptab_t log = {.name = "log", .write_r = sw_log_write};
  static char line[512];
  devoptab_list[STD_OUT] = &log;
  setvbuf(stdout, line, _IOLBF, sizeof(line));
}

/* libnx socket calls require a successful socketInitializeDefault. */
static bool network_up(void *ctx, MpxConsoleFault *fault) {
  enum { AGAIN_US = 5000000 };
  (void)ctx;
  static uint64_t next_us;
  const uint64_t now = mpx_console_now_us();
  if (!g_sw.network_ready && now >= next_us) {
    next_us = now + AGAIN_US;
    (void)mpx_switch_hal_start_network(&g_sw);
  }
  *fault = (MpxConsoleFault){MPX_REACH_NO_NETWORK, MPX_ERR_IO, g_sw.network_code};
  return g_sw.network_ready;
}

static int sw_run(const MpxAppConfig *cfg) {
  MpxConsoleAppState *s = &mpx_console_state;
  s->hooks.network_up = network_up;
  if (mpx_console_app_start(s, &g_hal, &g_sw.media_ctx, &g_sw.net_ctx, cfg,
                            NULL) != MPX_OK) {
    return 1;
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
#ifdef MPX_SWITCH_LIBNX
  sw_log_init();
#endif
  MpxStatus st = mpx_switch_hal_init(&g_sw, &g_hal);
  if (st != MPX_OK) {
    printf("MPX_HAL init=%d\n", (int)st);
    return 1;
  }
#if defined(MPX_SWITCH_LIBNX) && defined(MPX_ENABLE_TLS)
  /* switch-mbedtls draws every key from this service, and when it is closed
   * reports success with a buffer it never filled. Without it, stay offline. */
  const bool random_ready = R_SUCCEEDED(csrngInitialize());
  if (!random_ready) {
    printf("MPX_TLS no random source: staying offline\n");
    mpx_switch_hal_stop_network(&g_sw);
  }
#endif
  printf("MPX_NET ready=%d\n", (int)g_sw.network_ready);
  MpxAppConfig cfg = {"switch", "switch-libnx", MPX_TIER_3,
                      MPX_SWITCH_RAM_BUDGET_BYTES, MPX_PAD_SWITCH, false};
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
  mpx_console_state.hooks.system_dims = true;
#ifdef MPX_SWITCH_LIBNX
  u64 language = 0u; /* Its letters, as "en-US". */
  if (R_SUCCEEDED(setInitialize())) {
    if (R_SUCCEEDED(setGetSystemLanguage(&language)))
      mpx_console_state.hooks.language = (const char *)&language;
    setExit();
  }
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
#if defined(MPX_SWITCH_LIBNX) && defined(MPX_ENABLE_TLS)
  if (random_ready) {
    csrngExit();
  }
#endif
  return rc;
}
