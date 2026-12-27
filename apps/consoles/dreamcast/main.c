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
#include <kos/thread.h>
#include <malloc.h>
#include <stdio.h>

KOS_INIT_FLAGS(INIT_DEFAULT | INIT_NET);

static MpxDreamcastContext g_dc;
static MpxPlatformHal g_hal;

enum { DC_STATS_MS = 1000, DC_STACK_PAINT = 0x5a5aa5a5 };

/* KallistiOS gives main 64 KiB of stack, with the heap growing towards it. The
 * interface also draws and decodes while Mbed TLS waits for a server, and all
 * of that together nearly fills it, so the app runs on a stack of its own. */
static _Alignas(32) uint32_t g_stack[160 * 1024 / sizeof(uint32_t)];

static unsigned stack_used(void) {
  const uint32_t *p = g_stack;
  while (*p == DC_STACK_PAINT)
    ++p;
  return (unsigned)((uintptr_t)(&g_stack[sizeof(g_stack) / sizeof(*p)]) -
                    (uintptr_t)p);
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

/* The runner also looks at the clock while a request waits, so it must read the
 * same one as the frames below. */
static uint64_t now_us(void *ctx) {
  (void)ctx;
  return timer_us_gettime64();
}

/* A video this console cannot decode ends playback with a message. */
static MpxStatus decoder_status(void *ctx) {
  (void)ctx;
  return g_dc.media != NULL ? g_dc.media->status : MPX_OK;
}

static int run(void) {
#ifndef MPX_DC_LOG
  /* The serial port blocks at 115200 baud, a dropped frame per log line. */
  if (dcload_type == DCLOAD_TYPE_NONE)
    dbgio_disable();
#endif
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
  app->hooks = (MpxConsoleHooks){.decoder_status = decoder_status,
                                 .now_us = now_us};
  if (mpx_console_app_start(app, &g_hal, &g_dc.media_ctx, &g_dc.net_ctx, &cfg,
                            NULL) != MPX_OK) {
    (void)mpx_dreamcast_hal_shutdown(&g_dc);
    return 1;
  }
  int shown = -1;
  uint64_t next_stats_ms = 0u;
#ifdef MPX_CONSOLE_APP_MAX_FRAMES
  while (g_dc.frames_presented < (uint32_t)(MPX_CONSOLE_APP_MAX_FRAMES)) {
#else
  for (;;) {
#endif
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

static void *run_thread(void *arg) {
  (void)arg;
  return (void *)(intptr_t)run();
}

int main(void) {
  for (size_t i = 0u; i < sizeof(g_stack) / sizeof(g_stack[0]); ++i)
    g_stack[i] = DC_STACK_PAINT;
  const kthread_attr_t attr = {.stack_size = sizeof(g_stack),
                               .stack_ptr = g_stack,
                               .prio = PRIO_DEFAULT,
                               .label = "multiplex"};
  kthread_t *app = thd_create_ex(&attr, run_thread, NULL);
  void *result = NULL;
  if (app == NULL || thd_join(app, &result) < 0)
    return 1;
  return (int)(intptr_t)result;
}
