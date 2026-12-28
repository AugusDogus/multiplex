/* clock_gettime(CLOCK_MONOTONIC) for console_app.h frame timing. */
#define _POSIX_C_SOURCE 200809L
#include "ps4_hal.h"

/* One core decodes. 1080p leaves it no time to spare, and pictures are lost as
 * soon as anything else runs. */
#define MPX_CONSOLE_STEADY_HEIGHT 720
#include "../console_app.h"
#include "../shared/mpx_console_language.h"
#ifdef MPX_ENABLE_CODECS
#include "../shared/mpx_console_codec.h"
static MpxConsoleCodec g_codec;
#endif

#include <stdio.h>
#ifdef __ORBIS__
#include <orbis/SystemService.h>
#endif

static MpxPs4Context g_ps4;
static MpxPlatformHal g_hal;

#if defined(MPX_ENABLE_CODECS) && defined(MPX_LOG_MEDIA)
#include "../smoke/console_log.h"
#ifdef __ORBIS__
#include <orbis/libkernel.h>
#endif
static MpxStatus step_and_log(void *ctx, uint32_t step_ms) {
  (void)ctx;
  const MpxStatus st = mpx_player_step(&g_ps4.media_ctx, step_ms);
  if (!mpx_console_log(0u)) {
    return st;
  }
#ifdef __ORBIS__
  size_t left = 0u;
  /* The toolchain declares the pointer as a number. */
  if (sceKernelAvailableFlexibleMemorySize((size_t)&left) == 0) {
    printf("MPX_MEMORY free_kb=%u\n", (unsigned)(left / 1024u));
  }
#endif
  return st;
}
static uint64_t log_now_us(void) {
  return mpx_console_time_us(&mpx_console_state);
}
#endif

#ifdef MPX_LOG
/* The linker brings everything that is printed here (--wrap in the Makefile), as
 * the toolchain cannot reopen stdout. It goes to the system's log as well. */
#include <stdarg.h>
static FILE *g_log;
int __real_printf(const char *format, ...);
int __wrap_printf(const char *format, ...);
int __wrap_puts(const char *line);
int __wrap_putchar(int c);
int __wrap_printf(const char *format, ...) {
  char text[1024];
  va_list args;
  va_start(args, format);
  const int n = vsnprintf(text, sizeof(text), format, args);
  va_end(args);
  if (g_log != NULL) {
    (void)fputs(text, g_log);
    (void)fflush(g_log);
  }
  (void)__real_printf("%s", text);
  return n;
}
int __wrap_puts(const char *line) { return __wrap_printf("%s\n", line); }
int __wrap_putchar(int c) { return __wrap_printf("%c", c); }
#endif

int main(void) {
  MpxStatus st = mpx_ps4_hal_init(&g_ps4, &g_hal);
  if (st != MPX_OK) {
    printf("MPX_HAL init=%d\n", (int)st);
    return 1;
  }
#ifdef MPX_LOG
  g_log = fopen("/data/multiplex/log.txt", "w");
#endif
  printf("MPX_NET ready=%d\n", (int)g_ps4.network_ready);
  MpxAppConfig cfg = {"ps4", "ps4-orbis-videoout", MPX_TIER_2,
                      MPX_PS4_RAM_BUDGET_BYTES, MPX_PAD_PLAYSTATION, false};
#ifdef MPX_ENABLE_CODECS
  st = mpx_console_codec_init(&g_codec);
  if (st == MPX_OK) {
    st = mpx_console_codec_attach(&g_codec, &g_ps4.media_ctx,
                                  &g_ps4.fb_renderer);
  }
  if (st != MPX_OK) {
    printf("MPX_CODEC init=%d\n", (int)st);
    (void)mpx_ps4_hal_shutdown(&g_ps4);
    return 1;
  }
  mpx_console_state.hooks =
      (MpxConsoleHooks){.ctx = &g_codec,
#ifdef MPX_LOG_MEDIA
                        .step_media = step_and_log,
#endif
                        .decoder_status = mpx_console_codec_status,
                        .reset_decoder = mpx_console_codec_reset};
#endif
#if defined(MPX_ENABLE_CODECS) && defined(MPX_LOG_MEDIA)
  mpx_console_log_init(&g_hal, &mpx_console_state, &g_codec.media,
                       &g_ps4.audio_ctx, log_now_us);
#endif
  mpx_console_state.hooks.system_dims = true;
#ifdef __ORBIS__
  int32_t language = -1;
  if (sceSystemServiceParamGetInt(ORBIS_SYSTEM_SERVICE_PARAM_ID_LANG,
                                  &language) == 0)
    mpx_console_state.hooks.language =
        mpx_console_language(MPX_LANGUAGES_PLAYSTATION, language);
#endif
  int rc =
      mpx_console_app_run(&g_hal, &g_ps4.media_ctx, &g_ps4.net_ctx, &cfg, NULL);
  (void)mpx_ps4_hal_shutdown(&g_ps4);
#ifdef MPX_ENABLE_CODECS
  mpx_console_codec_free(&g_codec);
#endif
  /* TLS outlives the HAL sockets, including the transcode stop on close. */
  mpx_console_app_release(&mpx_console_state);
  return rc;
}
