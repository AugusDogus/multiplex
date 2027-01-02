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
#include "../shared/mpx_console_language.h"
#include "../smoke/console_log.h"
#ifdef MPX_GALLERY
#include "../smoke/gallery.h"
#endif

#if defined(__GAMECUBE__) || defined(__WII__)
#include <gccore.h>
#include <malloc.h>
#include <ogc/lwp_watchdog.h>
#include <ogc/exi.h>
#include <unistd.h>
#endif

#include <limits.h>
#include <stdatomic.h>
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

/* The link and DHCP may take longer than anyone waits at a black screen, so
 * they go on beside the interface until there is an address. */
enum { PATIENCE_MS = 15000 };
static atomic_bool g_net_up;
/* What the last try said, and since when the present one goes on, or 0. */
static atomic_int g_net_fault;
static atomic_uint g_net_tried_ms;

#if defined(__GAMECUBE__) || defined(__WII__)
static lwp_t g_net_thread;
static uint8_t g_net_stack[16 * 1024] __attribute__((aligned(32)));

static unsigned now_ms(void) { return (unsigned)(gx_now_us(NULL) / 1000u) | 1u; }

/* Whether the adapter is there. The memory card shares its channel, and may be in
 * use. */
static MpxReachWhy failed_try(void) {
#if defined(__GAMECUBE__)
  enum { ADAPTER = 0x04020200, TRIES = 50 };
  u32 id = 0u;
  for (int i = 0; i < TRIES; ++i) {
    if (EXI_GetID(EXI_CHANNEL_0, EXI_DEVICE_2, &id) != 0)
      return id == ADAPTER ? MPX_REACH_NO_CABLE : MPX_REACH_NO_ADAPTER;
    VIDEO_WaitVSync();
  }
#endif
  return MPX_REACH_NO_NETWORK;
}

static void *bring_up_network(void *arg) {
  (void)arg;
  /* libogc takes only one call that waits for DHCP on a GameCube, so that one
   * waits for as long as it takes. A failure is a missing cable or adapter, or a
   * Wii that has not joined its wireless network yet. */
  const unsigned began = now_ms();
  for (;;) {
    atomic_store(&g_net_tried_ms, now_ms());
    if (mpx_gx_hal_init_network(&g_gx, true, INT_MAX) == MPX_OK)
      break;
    atomic_store(&g_net_tried_ms, 0u);
    const MpxReachWhy why = failed_try();
    if (why != MPX_REACH_NO_NETWORK || now_ms() - began >= PATIENCE_MS)
      atomic_store(&g_net_fault, (int)why);
    sleep(5);
  }
  atomic_store(&g_net_up, true);
  return NULL;
}

/* On a GameCube a try without a link is over within ten seconds, so one that goes
 * on waits for an address. */
static void say_fault(MpxConsoleFault *fault) {
#if defined(__GAMECUBE__)
  const MpxReachWhy no_answer = MPX_REACH_NO_ADDRESS;
#else
  const MpxReachWhy no_answer = MPX_REACH_NO_NETWORK;
#endif
  const unsigned since = atomic_load(&g_net_tried_ms);
  if (since != 0u && now_ms() - since >= PATIENCE_MS)
    *fault = (MpxConsoleFault){.why = no_answer, .status = MPX_ERR_TIMEOUT};
  else if (atomic_load(&g_net_fault) != 0)
    *fault = (MpxConsoleFault){.why = (MpxReachWhy)atomic_load(&g_net_fault),
                               .status = MPX_ERR_IO,
                               .code = g_gx.network_code};
}
#endif

/* TLS wants the gateway, which answers names on a GameCube. */
static bool network_up(void *ctx, MpxConsoleFault *fault) {
  (void)ctx;
  static bool ready;
  if (!ready && atomic_load(&g_net_up)) {
    ready = true;
    printf("MPX_NET status=0 ip=%s gateway=%s\n", g_gx.local_ip,
           g_gx.gateway_ip);
    const MpxStatus st = mpx_gx_tls_init(&g_gx);
    printf("MPX_TLS init=%d\n", st);
  }
#if defined(__GAMECUBE__) || defined(__WII__)
  if (!ready)
    say_fault(fault);
#else
  (void)fault;
#endif
  return ready;
}

static MpxStatus start(MpxConsoleAppState *s, const MpxAppConfig *cfg) {
#if !defined(__GAMECUBE__) && !defined(__WII__)
  atomic_store(&g_net_up, mpx_gx_hal_init_network(&g_gx, true, 1) == MPX_OK);
#endif
  s->hooks = (MpxConsoleHooks){.decoder_status = decoder_status,
                               .reset_decoder = reset_decoder,
                               .now_us = gx_now_us,
                               .network_up = network_up};
  s->hooks.quality_count = mpx_dc_media_qualities(s->hooks.qualities);
#if defined(__WII__)
  s->hooks.language = mpx_console_language(MPX_LANGUAGES_WII, CONF_GetLanguage());
#elif defined(__GAMECUBE__)
  s->hooks.language =
      mpx_console_language(MPX_LANGUAGES_GAMECUBE, SYS_GetLanguage());
#endif
  const MpxStatus st = mpx_console_app_start(s, &g_hal, &g_gx.media_ctx,
                                             &g_gx.net_ctx, cfg, NULL);
#if defined(__GAMECUBE__) || defined(__WII__)
  /* After what is stored has been read: the adapter and the memory card in slot A
   * share a channel. */
  if (st == MPX_OK && LWP_CreateThread(&g_net_thread, bring_up_network, NULL,
                                       g_net_stack, sizeof(g_net_stack), 64) < 0)
    return MPX_ERR_CAPACITY;
#endif
  return st;
}

int mpx_gx_run(MpxGxConsoleModel model, const MpxAppConfig *console) {
  MpxConsoleAppState *s = &mpx_console_state;
  if (mpx_gx_hal_init(&g_gx, model, &g_hal) != MPX_OK)
    return 1;
  MpxAppConfig wide_or_not = *console;
  wide_or_not.wide = g_gx.wide;
  const MpxAppConfig *cfg = &wide_or_not;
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
