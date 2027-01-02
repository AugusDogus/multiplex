/* clock_gettime(CLOCK_MONOTONIC) for console_app.h frame timing. */
#define _POSIX_C_SOURCE 200809L
#include "xbox_hal.h"

#include <stdio.h>
#if defined(NXDK) && !defined(MPX_HOST_CONTRACT_CHECK)
#define MPX_XBOX_TARGET 1
#include <assert.h>
#include <stdarg.h>
#include <hal/xbox.h>
#include <windows.h>

/* nxdk opens stdout on no device, so printf is lost. The kernel's debug port
 * reaches a debug BIOS's serial line, and xemu's with -device lpc47m157. */
static int xbox_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static int xbox_log(const char *fmt, ...) {
  char line[512];
  va_list args;
  va_start(args, fmt);
  int len = vsnprintf(line, sizeof(line), fmt, args);
  va_end(args);
  OutputDebugStringA(line);
  return len;
}
#define printf xbox_log

/* Replaces nxdk's, which writes where pbkit no longer shows it and freezes. */
void _xbox_assert(const char *const expression, const char *const file_name,
                  const char *const function_name, unsigned long line) {
  printf("MPX_ASSERT %s in %s, %s:%lu\n", expression, function_name, file_name,
         line);
  XReboot(); /* Back to the dashboard. */
}
#endif

/* Mbed TLS is attached here, with a console entropy source. */
#define MPX_CONSOLE_EXTERNAL_TLS
#ifdef MPX_ENABLE_TLS
#include "xbox_tls.h"
#endif

/* The largest picture a 480i page asks for. */
#define MPX_ART_RGBA_BYTES (240 * 136 * 4)
#include "../console_app.h"
#include "../shared/mpx_console_language.h"
#include "../smoke/console_log.h"

static MpxXboxContext g_xbox;
static MpxPlatformHal g_hal;

#ifdef MPX_XBOX_TARGET
static uint64_t now_us(void *ctx) {
  (void)ctx;
  LARGE_INTEGER count, hz;
  if (!QueryPerformanceCounter(&count) || !QueryPerformanceFrequency(&hz)) {
    return 0u;
  }
  const uint64_t ticks = (uint64_t)count.QuadPart;
  const uint64_t rate = (uint64_t)hz.QuadPart;
  return ticks / rate * UINT64_C(1000000) +
         ticks % rate * UINT64_C(1000000) / rate;
}
#else
static uint64_t now_us(void *ctx) {
  (void)ctx;
  return mpx_console_now_us();
}
#endif

static uint64_t log_now_us(void) { return now_us(NULL); }

static MpxStatus decoder_status(void *ctx) {
  (void)ctx;
  return mpx_xbox_hal_decoder_status();
}

static bool network_up(void *ctx, MpxConsoleFault *fault) {
  (void)ctx;
  static bool ready;
  if (!ready && g_xbox.network_ready) {
    ready = true;
    printf("MPX_NET ready=1\n");
#ifdef MPX_ENABLE_TLS
    printf("MPX_TLS init=%d\n", (int)mpx_xbox_tls_init(&g_xbox.net_ctx));
#endif
  }
  const MpxReachWhy why = g_xbox.network_fault;
  *fault = (MpxConsoleFault){
      why, why == MPX_REACH_NO_ADDRESS ? MPX_ERR_TIMEOUT : MPX_ERR_IO,
      g_xbox.network_code};
  return ready;
}

static void log_memory(void) {
#ifdef MPX_XBOX_TARGET
  MM_STATISTICS memory = {.Length = sizeof(memory)};
  if (NT_SUCCESS(MmQueryStatistics(&memory))) {
    printf("MPX_XBOX free_kb=%lu lag_ms=%ld padded=%lu dropped=%lu\n",
           (unsigned long)memory.AvailablePages * 4u,
           (long)(g_xbox.sound_lag_q4 / 16),
           (unsigned long)g_xbox.sound_padded,
           (unsigned long)g_xbox.audio_ctx.frames_dropped);
  }
#endif
}

static void go_to_dashboard(void) {
#ifdef MPX_XBOX_TARGET
  XLaunchXBE(NULL);
#endif
}

enum { LEAVE_US = 500 * 1000 };

/* mpx_console_app_run() with a log of what is played, and a way out. */
static int run(const MpxAppConfig *cfg) {
  MpxConsoleAppState *s = &mpx_console_state;
  const MpxDcMedia *media = mpx_xbox_hal_media();
  if (media == NULL) {
    return mpx_console_app_run(&g_hal, &g_xbox.media_ctx, &g_xbox.net_ctx, cfg,
                               NULL);
  }
  mpx_console_log_init(&g_hal, s, media, &g_xbox.audio_ctx, log_now_us);
  if (mpx_console_app_start(s, &g_hal, &g_xbox.media_ctx, &g_xbox.net_ctx, cfg,
                            NULL) != MPX_OK) {
    return 1;
  }
  uint64_t leave_us = 0u;
  for (;;) {
    MpxInputState input = {0};
    if (g_hal.input.poll(g_hal.input.ctx, &input) != MPX_OK) {
      memset(&input, 0, sizeof(input));
    }
    const uint64_t now = now_us(NULL);
    /* Both triggers, Back and Start, as Xbox homebrew has it. */
    const uint32_t leave =
        MPX_BTN_L1 | MPX_BTN_R1 | MPX_BTN_MENU | MPX_BTN_PLAY_PAUSE;
    if ((input.buttons_held & leave) != leave) {
      leave_us = now + LEAVE_US;
    } else if (now >= leave_us) {
      mpx_console_app_finish(s, &g_hal);
      go_to_dashboard();
      return 0;
    }
    mpx_console_app_frame(s, &g_hal, cfg, input, now);
    if (mpx_console_log(g_xbox.sound_heard)) {
      log_memory();
    }
  }
}

int main(void) {
  printf("MPX_BOOT xbox\n");
  MpxStatus st = mpx_xbox_hal_init(&g_xbox, &g_hal);
  if (st != MPX_OK) {
    printf("MPX_HAL init=%d\n", (int)st);
    return 1;
  }
  MpxAppConfig cfg = {"xbox", "xbox-nv2a-pbkit", MPX_TIER_4,
                      MPX_XBOX_RAM_BUDGET_BYTES, MPX_PAD_XBOX_ORIGINAL,
                      g_xbox.quads.wide};
  mpx_console_state.hooks.decoder_status = decoder_status;
  mpx_console_state.hooks.now_us = now_us;
  mpx_console_state.hooks.network_up = network_up;
  ULONG type, language = 0u;
  if (NT_SUCCESS(ExQueryNonVolatileSetting(XC_LANGUAGE, &type, &language,
                                           sizeof(language), NULL)))
    mpx_console_state.hooks.language =
        mpx_console_language(MPX_LANGUAGES_XBOX, (int)language);
#ifdef MPX_XBOX_CODECS
  mpx_console_state.hooks.quality_count =
      mpx_dc_media_qualities(mpx_console_state.hooks.qualities);
#endif
  int rc = run(&cfg);
  (void)mpx_xbox_hal_shutdown(&g_xbox);
#ifdef MPX_ENABLE_TLS
  /* TLS outlives the HAL sockets, including the transcode stop on close. */
  mpx_xbox_tls_shutdown();
#endif
  return rc;
}
