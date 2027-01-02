#define _POSIX_C_SOURCE 200809L
#include "dreamcast_hal.h"
#include "dreamcast_vmu.h"

/* The largest picture a 480i page asks for. */
#define MPX_ART_RGBA_BYTES (240 * 136 * 4)
#include "../console_app.h"
#include "../shared/mpx_console_language.h"
#include "../smoke/console_log.h"
#ifdef MPX_GALLERY
#include "../smoke/gallery.h"
#endif

#include <arch/arch.h>
#include <arch/timer.h>
#include <dc/flashrom.h>
#include <dc/fs_dcload.h>
#include <dc/pvr.h>
#include <kos/dbgio.h>
#include <kos/init.h>
#include <kos/thread.h>
#include <malloc.h>
#include <stdio.h>

KOS_INIT_FLAGS(INIT_DEFAULT);

static MpxDreamcastContext g_dc;
static MpxPlatformHal g_hal;

enum { DC_STACK_PAINT = 0x5a5aa5a5 };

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

/* Heap growth is never returned to the system, so arena is its peak. */
static void log_memory(void) {
  extern char start, end; /* linker script: program image with .bss */
  unsigned long image = (unsigned long)(&end - &start);
  unsigned long heap = (unsigned long)mallinfo().arena;
  printf("MPX_DC_MEM image=%lu heap_used=%lu heap_peak=%lu stack_peak=%u "
         "ram_free=%lu "
         "vram_free=%lu\n",
         image, (unsigned long)mallinfo().uordblks, heap, stack_used(),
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

static bool network_up(void *ctx, MpxConsoleFault *fault) {
  (void)ctx;
  static bool ready;
  if (!ready && mpx_dreamcast_hal_network_up(&fault->why, &fault->code)) {
    ready = true;
    printf("MPX_NET ready=1 tls=%d\n", (int)g_dc.tls_ready);
  }
  fault->status =
      fault->why == MPX_REACH_NO_ADDRESS ? MPX_ERR_TIMEOUT : MPX_ERR_IO;
  return ready;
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
  printf("MPX_DREAMCAST video=%s audio=%d video_decode=%d\n",
         g_dc.progressive_480p ? "480p" : "480i", (int)g_dc.audio_ready,
         (int)mpx_dreamcast_hal_open_video_decoder(&g_dc));
  log_memory();
  mpx_console_log_init(&g_hal, &mpx_console_state, g_dc.media, &g_dc.audio_ctx,
                       timer_us_gettime64);

  const MpxAppConfig cfg = {"dreamcast", "dreamcast-pvr2", MPX_TIER_4,
                            MPX_DC_MAIN_RAM_BYTES, MPX_PAD_DREAMCAST, false};
#ifdef MPX_GALLERY
  mpx_gallery(&g_hal, &cfg);
#endif
  MpxConsoleAppState *app = &mpx_console_state;
  app->hooks = (MpxConsoleHooks){.decoder_status = decoder_status,
                                 .now_us = now_us,
                                 .network_up = network_up};
  app->hooks.quality_count = mpx_dc_media_qualities(app->hooks.qualities);
  flashrom_syscfg_t set;
  if (flashrom_get_syscfg(&set) == FLASHROM_ERR_NONE)
    app->hooks.language =
        mpx_console_language(MPX_LANGUAGES_DREAMCAST, set.language);
  if (!mpx_dreamcast_hal_start_network(&g_dc) ||
      mpx_console_app_start(app, &g_hal, &g_dc.media_ctx, &g_dc.net_ctx, &cfg,
                            NULL) != MPX_OK) {
    (void)mpx_dreamcast_hal_shutdown(&g_dc);
    return 1;
  }
  uint32_t dropped = 0u;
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
    if (mpx_console_log(g_dc.aica_nonzero))
      log_memory();
    if (g_dc.quads.quads_dropped != dropped) {
      dropped = g_dc.quads.quads_dropped;
      printf("MPX_DC_QUADS dropped=%lu\n", (unsigned long)dropped);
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

#ifdef MPX_DC_LOG
/* Logs what a thread is doing: where it is, and what on its stack may have
 * called it. smoke/threads.ts puts names to the addresses. */
static int log_thread(kthread_t *t, void *arg) {
  extern char start, etext;
  (void)arg;
  printf("MPX_STUCK thread=%s state=%d waits_for=%s at %08lx %08lx from",
         t->label, (int)t->state, t->wait_msg != NULL ? t->wait_msg : "nothing",
         (unsigned long)t->context.pc, (unsigned long)t->context.pr);
  const uintptr_t end = (uintptr_t)t->stack + t->stack_size;
  int found = 0;
  for (uintptr_t p = t->context.r[15]; p + 4u <= end && found < 40; p += 4u) {
    const uintptr_t at = *(const uint32_t *)p;
    if (at >= (uintptr_t)&start && at < (uintptr_t)&etext) {
      printf(" %08lx", (unsigned long)at);
      ++found;
    }
  }
  printf("\n");
  return 0;
}

/* The app draws all the time, also while it waits for the server. */
static void watch(const kthread_t *app) {
  enum { STUCK_S = 8 };
  uint32_t drawn = 0u;
  for (int still = 0; app->state != STATE_FINISHED; thd_sleep(1000)) {
    still = g_dc.frames_presented != drawn || drawn == 0u ? 0 : still + 1;
    drawn = g_dc.frames_presented;
    if (still == STUCK_S)
      thd_each(log_thread, NULL);
  }
}
#endif

int main(void) {
  for (size_t i = 0u; i < sizeof(g_stack) / sizeof(g_stack[0]); ++i)
    g_stack[i] = DC_STACK_PAINT;
  const kthread_attr_t attr = {.stack_size = sizeof(g_stack),
                               .stack_ptr = g_stack,
                               .prio = PRIO_DEFAULT,
                               .label = "multiplex"};
  kthread_t *app = thd_create_ex(&attr, run_thread, NULL);
  void *result = NULL;
#ifdef MPX_DC_LOG
  if (app != NULL)
    watch(app);
#endif
  if (app == NULL || thd_join(app, &result) < 0)
    return 1;
  return (int)(intptr_t)result;
}
