#define _POSIX_C_SOURCE 200809L
#include "dreamcast_hal.h"
#include "dreamcast_vmu.h"

/* The largest picture a 480i page asks for. */
#define MPX_ART_RGBA_BYTES (240 * 136 * 4)
#include "../console_app.h"

#include <arch/arch.h>
#include <arch/timer.h>
#include <dc/fs_dcload.h>
#include <dc/pvr.h>
#include <kos/dbgio.h>
#include <kos/init.h>
#include <malloc.h>
#include <stdio.h>

KOS_INIT_FLAGS(INIT_DEFAULT | INIT_NET);

static MpxDreamcastContext g_dc;
static MpxPlatformHal g_hal;

enum { DC_STATS_MS = 1000, DC_STACK_PAINT = 0x5a5aa5a5 };

/* FFmpeg and Mbed TLS run on the 64 KiB main stack, below which the heap
 * grows, so its deepest use is worth measuring. */
static uint32_t *stack_floor(void) {
  return (uint32_t *)(_arch_mem_top - THD_KERNEL_STACK_SIZE);
}

static void paint_stack(void) {
  uintptr_t top = (uintptr_t)__builtin_frame_address(0) - 1024u;
  for (volatile uint32_t *p = stack_floor(); (uintptr_t)p < top; ++p)
    *p = DC_STACK_PAINT;
}

static unsigned stack_used(void) {
  const uint32_t *p = stack_floor();
  while (*p == DC_STACK_PAINT)
    ++p;
  return (unsigned)(_arch_mem_top - (uintptr_t)p);
}

static void log_media(void) {
  const MpxDcMediaStats *s = &g_dc.media->stats;
  printf("MPX_DC_MEDIA pos=%lu decoded=%lu shown=%lu uploads=%lu size=%ux%u "
         "video_us=%lu video_errors=%lu dropped=%lu pcm=%lu pcm_nonzero=%lu "
         "aica_nonzero=%lu audio_errors=%lu underruns=%lu status=%d\n",
         (unsigned long)g_dc.media_ctx.position_ms,
         (unsigned long)s->video_decoded, (unsigned long)s->video_shown,
         (unsigned long)g_dc.video_uploads,
         g_dc.quads.textures[MPX_DC_TEX_VIDEO].width,
         g_dc.quads.textures[MPX_DC_TEX_VIDEO].height,
         (unsigned long)s->video_us, (unsigned long)s->video_errors,
         (unsigned long)(g_dc.media->video_fifo.dropped_units +
                         g_dc.media->audio_fifo.dropped_units),
         (unsigned long)s->pcm_frames, (unsigned long)s->pcm_nonzero,
         (unsigned long)g_dc.aica_nonzero, (unsigned long)s->audio_errors,
         (unsigned long)s->pcm_underruns, (int)g_dc.media->status);
}

/* Heap growth is never returned to the system, so arena is its peak. */
static void log_memory(void) {
  extern char start, end; /* linker script: program image with .bss */
  unsigned long image = (unsigned long)(&end - &start);
  unsigned long heap = (unsigned long)mallinfo().arena;
  printf("MPX_DC_MEM image=%lu heap_peak=%lu stack_peak=%u ram_free=%lu "
         "vram_free=%lu\n",
         image, heap, stack_used(),
         (unsigned long)(_arch_mem_top - THD_KERNEL_STACK_SIZE) -
             (unsigned long)&end - heap,
         (unsigned long)pvr_mem_available());
}

/* A live build finds its server through plex.tv, and tokens are stored per
 * server. Trying the last server first lets the next boot skip the PIN. */
static MpxStatus start_app(MpxConsoleAppState *app, const MpxAppConfig *cfg) {
#ifndef MPX_PLEX_SERVER_URL
  static char last[256];
  size_t len = 0u;
  if (g_hal.storage.read_blob(g_hal.storage.ctx, MPX_DC_LAST_SERVER_KEY,
                              (uint8_t *)last, sizeof(last) - 1u,
                              &len) == MPX_OK &&
      len > 0u) {
    last[len] = '\0';
    MpxStatus st = mpx_console_app_start(app, &g_hal, &g_dc.media_ctx,
                                         &g_dc.net_ctx, cfg, last);
    if (st == MPX_OK && app->link != MPX_CONSOLE_LINK_OFFLINE) {
      /* From here on behave as if discovery had found it. */
      app->uses_discovery = true;
      app->discover_after_pin = app->link == MPX_CONSOLE_LINK_PIN;
      printf("MPX_VMU last_server=ok link=%d\n", (int)app->link);
      return st;
    }
    /* It moved or is off. Discovery can find its new address. */
    printf("MPX_VMU last_server=unreachable\n");
  }
#endif
  return mpx_console_app_start(app, &g_hal, &g_dc.media_ctx, &g_dc.net_ctx, cfg,
                               NULL);
}

static void remember_server(const MpxConsoleAppState *app) {
  if (!app->uses_discovery || app->plex.token[0] == '\0')
    return;
  const char *url = app->plex.server_base_url;
  MpxStatus st =
      g_hal.storage.write_blob(g_hal.storage.ctx, MPX_DC_LAST_SERVER_KEY,
                               (const uint8_t *)url, strlen(url));
  if (st != MPX_OK)
    printf("MPX_VMU last_server_save=%d: the next boot will ask for a PIN\n",
           (int)st);
}

/* console_app.h only advances a nominal frame on targets it does not know to
 * have a monotonic clock, so this loop drives it with the SH-4 timer. */
int main(void) {
#ifndef MPX_DC_LOG
  /* The serial port blocks at 115200 baud, a dropped frame per log line. */
  if (dcload_type == DCLOAD_TYPE_NONE)
    dbgio_disable();
#endif
  paint_stack();
  MpxStatus st = mpx_dreamcast_hal_init(&g_dc, &g_hal);
  if (st != MPX_OK) {
    printf("MPX_HAL init=%d\n", (int)st);
    return 1;
  }
  printf("MPX_NET ready=%d tls=%d\n", (int)g_dc.network_ready,
         (int)g_dc.tls_ready);
  printf("MPX_DREAMCAST video=%s audio=%d video_decode=%d\n",
         g_dc.progressive_480p ? "480p" : "480i", (int)g_dc.audio_ready,
         (int)mpx_dreamcast_hal_open_video_decoder(&g_dc));
  log_memory();

  const MpxAppConfig cfg = {"dreamcast", "dreamcast-pvr2", MPX_TIER_4,
                            MPX_DC_MAIN_RAM_BYTES, MPX_PAD_DREAMCAST};
  MpxConsoleAppState *app = &mpx_console_state;
  if (start_app(app, &cfg) != MPX_OK) {
    (void)mpx_dreamcast_hal_shutdown(&g_dc);
    return 1;
  }
  app->clock_origin_us = app->last_frame_us = timer_us_gettime64();
  int shown = -1;
  MpxConsoleLink link = MPX_CONSOLE_LINK_OFFLINE;
  uint64_t next_stats_ms = 0u;
#ifdef MPX_CONSOLE_APP_MAX_FRAMES
  while (g_dc.frames_presented < (uint32_t)(MPX_CONSOLE_APP_MAX_FRAMES)) {
#else
  for (;;) {
#endif
    if (app->link != link) {
      link = app->link;
      if (link == MPX_CONSOLE_LINK_ONLINE)
        remember_server(app);
    }
    MpxInputState input = {0};
    if (g_hal.input.poll(g_hal.input.ctx, &input) != MPX_OK) {
      memset(&input, 0, sizeof(input));
    }
    mpx_console_app_frame(app, &g_hal, &cfg, input, timer_us_gettime64());
    if (g_dc.media_ctx.state != MPX_PLAYER_IDLE &&
        app->now_ms >= next_stats_ms) {
      next_stats_ms = app->now_ms + DC_STATS_MS;
      log_media();
    }
    if ((int)app->app.screen != shown) {
      shown = (int)app->app.screen;
      printf("MPX_SCREEN id=%d link=%d quads=%lu dropped=%lu\n", shown,
             (int)app->link, (unsigned long)g_dc.quads.quad_count,
             (unsigned long)g_dc.quads.quads_dropped);
      log_memory();
    }
  }
#ifdef MPX_CONSOLE_APP_MAX_FRAMES
  mpx_console_app_finish(app, &g_hal);
  (void)mpx_dreamcast_hal_shutdown(&g_dc);
  return 0;
#endif
}
