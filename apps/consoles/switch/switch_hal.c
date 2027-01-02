#define _POSIX_C_SOURCE 200809L
#include "switch_hal.h"
#include "../shared/mpx_console_audio.h"
#include "../shared/mpx_console_bands.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <string.h>

#ifdef MPX_SWITCH_LIBNX
#include <errno.h>
#include <sys/stat.h>
#endif

static MpxPlayerBuffer g_switch_media_buf;
static uint8_t g_switch_textures[MPX_ART_POOL_HD];
static MpxBands g_switch_bands;

#ifdef MPX_SWITCH_LIBNX
enum {
  SW_AUDIO_BUFFERS = 4,
  SW_AUDIO_FRAMES = 2048,
  SW_AUDIO_HZ = 48000
};
_Alignas(0x1000) static int16_t g_pcm[SW_AUDIO_BUFFERS][SW_AUDIO_FRAMES * 2];
static AudioOutBuffer g_buffers[SW_AUDIO_BUFFERS];

static bool sw_audout_init(void) {
  if (R_FAILED(audoutInitialize())) {
    return false;
  }
  if (audoutGetSampleRate() != SW_AUDIO_HZ || audoutGetChannelCount() != 2u ||
      audoutGetPcmFormat() != PcmFormat_Int16 ||
      R_FAILED(audoutStartAudioOut())) {
    audoutExit();
    return false;
  }
  for (size_t i = 0; i < SW_AUDIO_BUFFERS; ++i) {
    g_buffers[i] =
        (AudioOutBuffer){.buffer = g_pcm[i], .buffer_size = sizeof(g_pcm[i])};
  }
  return true;
}

/* Milliseconds of sound that were decoded and have not been heard: what waits in
 * the ring, and what audout still has to play. The picture is drawn for that much
 * earlier, to go with the sound. 0 without sound, so that the picture moves. */
static uint32_t sw_sound_lag_ms(MpxSwitchContext *ctx) {
  uint32_t frames = 0u;
  if (ctx->audout_ready && ctx->audio_ctx.open) {
    uint64_t left = 0u, played = 0u;
    for (size_t i = 0; i < SW_AUDIO_BUFFERS; ++i) {
      left += g_buffers[i].data_size / (2u * sizeof(int16_t));
    }
    /* System software before 4.0.0 does not count. Half a buffer is the best
     * guess for the one that plays. */
    if (R_FAILED(audoutGetAudioOutPlayedSampleCount(&played))) {
      left -= left < SW_AUDIO_FRAMES / 2 ? left : SW_AUDIO_FRAMES / 2;
    } else if (ctx->sound_sent - played < left) {
      left = ctx->sound_sent - played;
    }
    frames =
        (uint32_t)left +
        atomic_load_explicit(&ctx->audio_ctx.write_pos, memory_order_relaxed) -
        atomic_load_explicit(&ctx->audio_ctx.read_pos, memory_order_relaxed);
  }
  /* Smoothed, or the picture would shake with the pace that sound comes at. */
  const int32_t lag_q4 = (int32_t)(frames * 16u / (SW_AUDIO_HZ / 1000u));
  ctx->sound_lag_q4 += (lag_q4 - ctx->sound_lag_q4) / 8;
  return (uint32_t)ctx->sound_lag_q4 / 16u;
}

static MpxStatus sw_drain_audio(MpxSwitchContext *ctx) {
  if (!ctx->audio_ctx.open) {
    return MPX_OK;
  }
  if (!ctx->audout_ready) {
    return MPX_ERR_IO;
  }
  if (ctx->audio_ctx.sample_rate_hz != SW_AUDIO_HZ ||
      ctx->audio_ctx.channels != 2u) {
    return MPX_ERR_INVALID_ARG;
  }
  /* A nonzero data_size marks a buffer owned by audout until released.
   * Each libnx call retrieves at most one tag. Never wait on the renderer. */
  for (size_t i = 0; i < SW_AUDIO_BUFFERS; ++i) {
    AudioOutBuffer *released = NULL;
    u32 count = 0;
    if (R_FAILED(audoutGetReleasedAudioOutBuffer(&released, &count))) {
      return MPX_ERR_IO;
    }
    if (count == 0u) {
      break;
    }
    if (released < g_buffers || released >= g_buffers + SW_AUDIO_BUFFERS) {
      return MPX_ERR_IO;
    }
    released->data_size = 0u;
  }
  bool playing = false;
  for (size_t i = 0; i < SW_AUDIO_BUFFERS; ++i) {
    playing = playing || g_buffers[i].data_size != 0u;
  }
  for (size_t i = 0; i < SW_AUDIO_BUFFERS; ++i) {
    AudioOutBuffer *buffer = &g_buffers[i];
    if (buffer->data_size != 0u) {
      continue;
    }
    const size_t sound =
        mpx_audio_next_grain(&ctx->audio_ctx, g_pcm[i], SW_AUDIO_FRAMES);
    if (sound == 0u && !playing) {
      break; /* Do not start with silence, which would only add delay. */
    }
    playing = true;
    buffer->data_size = sizeof(g_pcm[i]);
    if (R_FAILED(audoutAppendAudioOutBuffer(buffer))) {
      buffer->data_size = 0u;
      return MPX_ERR_IO;
    }
    ctx->sound_sent += SW_AUDIO_FRAMES;
  }
  return MPX_OK;
}

static void sw_audout_exit(void) {
  /* Allow at most one buffer duration per outstanding tag on exit only. */
  const u64 timeout_ns = UINT64_C(1000000000) * SW_AUDIO_FRAMES / SW_AUDIO_HZ;
  for (size_t i = 0; i < SW_AUDIO_BUFFERS; ++i) {
    AudioOutBuffer *released = NULL;
    u32 count = 0;
    if (g_buffers[i].data_size != 0u &&
        R_FAILED(audoutWaitPlayFinish(&released, &count, timeout_ns))) {
      break;
    }
  }
  (void)audoutStopAudioOut();
  audoutExit();
}

/* libnx randomGet draws from the Horizon kernel CSPRNG (svcGetInfo seeded). */
static MpxStatus sw_random_bytes(uint8_t *out, size_t len) {
  if (out == NULL && len != 0u) {
    return MPX_ERR_INVALID_ARG;
  }
  randomGet(out, len);
  return MPX_OK;
}

#define MPX_SWITCH_STORAGE_DIR "sdmc:/switch/multiplex"

static bool sw_ensure_dir(const char *path) {
  struct stat info;
  return mkdir(path, 0700) == 0 ||
         (errno == EEXIST && stat(path, &info) == 0 && S_ISDIR(info.st_mode));
}
#else
static uint32_t g_host_pixels[MPX_TIER3_LOGICAL_W * MPX_TIER3_LOGICAL_H];
#endif

/* SD card directory storage via libnx fsdev (sdmc: is mounted at startup).
 * Falls back to RAM (tokens lost on exit) when unavailable. */
static MpxStatus sw_storage_init(MpxSwitchContext *ctx, MpxStorageHal *out) {
#ifdef MPX_SWITCH_LIBNX
  if (sw_ensure_dir("sdmc:/switch") && sw_ensure_dir(MPX_SWITCH_STORAGE_DIR) &&
      mpx_kv_storage_init_posix(&ctx->storage_ctx, MPX_SWITCH_STORAGE_DIR,
                                out) == MPX_OK) {
    return MPX_OK;
  }
#endif
  return mpx_kv_storage_init_ram(&ctx->storage_ctx, out);
}

void mpx_switch_hal_stop_network(MpxSwitchContext *ctx) {
  mpx_sock_net_shutdown(&ctx->net_ctx);
#ifdef MPX_SWITCH_LIBNX
  if (ctx->network_ready) {
    socketExit();
    ctx->network_ready = false;
  }
#endif
}

static void sw_push_quad(MpxSwitchContext *ctx, MpxRect r, MpxColor rgba) {
  if (ctx->submitted_quads >= MPX_SWITCH_MAX_QUADS) {
    return;
  }
  size_t base = (size_t)ctx->submitted_quads * 4u;
  float x0 = (float)r.x;
  float y0 = (float)r.y;
  float x1 = (float)(r.x + r.w);
  float y1 = (float)(r.y + r.h);

  ctx->vbuf[base + 0u] = (MpxSwitchVertex){x0, y0, rgba, 0.0f, 0.0f};
  ctx->vbuf[base + 1u] = (MpxSwitchVertex){x1, y0, rgba, 1.0f, 0.0f};
  ctx->vbuf[base + 2u] = (MpxSwitchVertex){x1, y1, rgba, 1.0f, 1.0f};
  ctx->vbuf[base + 3u] = (MpxSwitchVertex){x0, y1, rgba, 0.0f, 1.0f};
  ctx->submitted_quads += 1u;
}

#ifdef MPX_SWITCH_LIBNX
/* An application has cores 0 to 2, and the main thread is on 0. */
enum { SW_DRAW_HELPERS = 2, SW_DRAW_STACK = 0x10000, SW_DRAW_PRIORITY = 0x2C };
_Alignas(0x1000) static uint8_t g_draw_stacks[SW_DRAW_HELPERS][SW_DRAW_STACK];
static Thread g_draw_threads[SW_DRAW_HELPERS];
static int g_draw_helpers;
static MpxAtomicUInt g_drawing;
static Semaphore g_draw_go, g_draw_done;

static void sw_draw_main(void *arg) {
  (void)arg;
  for (;;) {
    semaphoreWait(&g_draw_go);
    if (!atomic_load_explicit(&g_drawing, memory_order_acquire)) {
      return;
    }
    /* The main thread draws the same list and reports what is wrong. */
    (void)mpx_bands_draw(&g_switch_bands);
    semaphoreSignal(&g_draw_done);
  }
}

#ifdef MPX_ENABLE_CODECS
/* A thread that names no core comes from FFmpeg, through pthread_create(). They
 * get a core each, and the priority that yields to everything else, so a slow
 * picture delays neither the interface nor its drawing. */
Result __real_threadCreate(Thread *thread, ThreadFunc entry, void *arg,
                           void *stack, size_t stack_size, int priority,
                           int core);
Result __wrap_threadCreate(Thread *thread, ThreadFunc entry, void *arg,
                           void *stack, size_t stack_size, int priority,
                           int core);
Result __wrap_threadCreate(Thread *thread, ThreadFunc entry, void *arg,
                           void *stack, size_t stack_size, int priority,
                           int core) {
  enum { ANY_CORE = -2, CORES = 3, LAST_PRIORITY = 0x3B };
  static MpxAtomicUInt next;
  if (core == ANY_CORE) {
    /* From core 1 on: the main thread is on 0. */
    const int own = (int)((atomic_fetch_add(&next, 1u) + 1u) % CORES);
    const Result made = __real_threadCreate(thread, entry, arg, stack,
                                            stack_size, LAST_PRIORITY, own);
    if (R_SUCCEEDED(made)) {
      return made;
    }
    /* The album applet, where the Homebrew Menu may run, can have fewer. */
  }
  return __real_threadCreate(thread, entry, arg, stack, stack_size, priority,
                             core);
}
#endif

/* With no helpers the main thread draws every band itself. */
static void sw_draw_start(void) {
  semaphoreInit(&g_draw_go, 0u);
  semaphoreInit(&g_draw_done, 0u);
  atomic_store_explicit(&g_drawing, 1u, memory_order_release);
  while (g_draw_helpers < SW_DRAW_HELPERS) {
    Thread *thread = &g_draw_threads[g_draw_helpers];
    if (R_FAILED(threadCreate(thread, sw_draw_main, NULL,
                              g_draw_stacks[g_draw_helpers], SW_DRAW_STACK,
                              SW_DRAW_PRIORITY, g_draw_helpers + 1))) {
      return;
    }
    if (R_FAILED(threadStart(thread))) {
      (void)threadClose(thread);
      return;
    }
    g_draw_helpers++;
  }
}

static void sw_draw_stop(void) {
  atomic_store_explicit(&g_drawing, 0u, memory_order_release);
  for (int i = 0; i < g_draw_helpers; ++i) {
    semaphoreSignal(&g_draw_go);
  }
  while (g_draw_helpers > 0) {
    Thread *thread = &g_draw_threads[--g_draw_helpers];
    (void)threadWaitForExit(thread);
    (void)threadClose(thread);
  }
}
#endif

static MpxStatus sw_draw(MpxFbRenderer *renderer, const MpxFbTarget *target,
                         const MpxDrawList *list) {
  MpxStatus st = mpx_bands_begin(&g_switch_bands, renderer, target, list);
  if (st != MPX_OK || !g_switch_bands.any_stale) {
    return st;
  }
#ifdef MPX_SWITCH_LIBNX
  for (int i = 0; i < g_draw_helpers; ++i) {
    semaphoreSignal(&g_draw_go);
  }
  st = mpx_bands_draw(&g_switch_bands);
  for (int i = 0; i < g_draw_helpers; ++i) {
    semaphoreWait(&g_draw_done);
  }
  return st;
#else
  return mpx_bands_draw(&g_switch_bands);
#endif
}

static MpxStatus sw_begin_frame(void *vctx, MpxRect *out_vp) {
  MpxSwitchContext *ctx = (MpxSwitchContext *)vctx;
  if (ctx == NULL || !ctx->initialized || out_vp == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#ifdef MPX_SWITCH_LIBNX
  if (ctx->fb_pixels != NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  u32 stride_bytes = 0;
  /* A linear framebuffer is the same memory each time, with the last picture
   * still in it. framebufferEnd() copies it to the one shown. */
  ctx->fb_pixels = framebufferBegin(&ctx->nwin_fb, &stride_bytes);
  ctx->fb_stride_px = stride_bytes / sizeof(*ctx->fb_pixels);
  if (ctx->fb_pixels == NULL) {
    return MPX_ERR_IO;
  }
#else
  ctx->fb_pixels = g_host_pixels;
  ctx->fb_stride_px = ctx->fb_width;
#endif
  ctx->submitted_quads = 0u;
  ctx->submitted_nv12_planes = 0u;
  out_vp->x = 0;
  out_vp->y = 0;
  out_vp->w = (int16_t)ctx->fb_width;
  out_vp->h = (int16_t)ctx->fb_height;
  return MPX_OK;
}

static MpxStatus sw_submit_drawlist(void *vctx, const MpxDrawList *list) {
  MpxSwitchContext *ctx = (MpxSwitchContext *)vctx;
  if (ctx == NULL || ctx->fb_pixels == NULL || list == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxStatus vst = mpx_drawlist_validate_safe_area(list);
  if (vst != MPX_OK) {
    return vst;
  }
  for (size_t i = 0u; i < list->cmd_count; ++i) {
    const MpxDrawCmd *c = &list->cmds[i];
    switch ((MpxDrawCmdType)c->type) {
    case MPX_DRAW_FILL_RECT:
    case MPX_DRAW_ROUND_RECT_9SLICE:
    case MPX_DRAW_GRADIENT_QUAD:
    case MPX_DRAW_SHADOW_RECT:
    case MPX_DRAW_TEXTURE_QUAD:
    case MPX_DRAW_GLYPH_RUN:
      sw_push_quad(ctx, c->rect, c->color);
      break;
    case MPX_DRAW_VIDEO_PLANE:
      if (ctx->nvdec_hook.bind_nv12_plane != NULL) {
        (void)ctx->nvdec_hook.bind_nv12_plane(ctx->nvdec_hook.ctx, 0u);
      }
      sw_push_quad(ctx, c->rect, c->color);
      ctx->submitted_nv12_planes += 1u;
      break;
    case MPX_DRAW_CLIP_PUSH:
    case MPX_DRAW_CLIP_POP:
      break;
    }
  }
  const MpxFbTarget target = {.pixels = ctx->fb_pixels,
                              .width = ctx->fb_width,
                              .height = ctx->fb_height,
                              .stride_px = ctx->fb_stride_px,
                              .format = MPX_FB_PIX_ABGR8888,
                              .even_scanlines = false};
  uint32_t lag_ms = 0u;
#ifdef MPX_SWITCH_LIBNX
  lag_ms = sw_sound_lag_ms(ctx);
#endif
  mpx_fb_renderer_set_video_position_ms(
      &ctx->fb_renderer, mpx_player_heard_ms(&ctx->media_ctx, lag_ms));
  return sw_draw(&ctx->fb_renderer, &target, list);
}

static MpxStatus sw_end_frame(void *vctx) {
  MpxSwitchContext *ctx = vctx;
  if (ctx == NULL || ctx->fb_pixels == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#ifdef MPX_SWITCH_LIBNX
  framebufferEnd(&ctx->nwin_fb);
  ctx->fb_pixels = NULL;
  /* The screen neither dims nor sleeps during a film. Music only keeps the
   * console from going to sleep, which would end it. */
  const bool film = mpx_player_shows_film(&ctx->media_ctx);
  if (film != ctx->keeps_bright &&
      R_SUCCEEDED(appletSetMediaPlaybackState(film))) {
    ctx->keeps_bright = film;
  }
  const bool playing = ctx->media_ctx.state == MPX_PLAYER_PLAYING;
  if (playing != ctx->keeps_awake &&
      R_SUCCEEDED(appletSetAutoSleepDisabled(playing))) {
    ctx->keeps_awake = playing;
  }
  return sw_drain_audio(ctx);
#else
  return MPX_OK;
#endif
}

static MpxStatus sw_upload_tex(void *vctx, uint32_t id, uint16_t w, uint16_t h,
                               const uint8_t *px, size_t n) {
  MpxSwitchContext *ctx = vctx;
  return ctx != NULL ? mpx_fb_upload_texture(&ctx->fb_renderer, id, w, h, px, n)
                     : MPX_ERR_INVALID_ARG;
}

static MpxStatus sw_destroy_tex(void *vctx, uint32_t id) {
  MpxSwitchContext *ctx = vctx;
  return ctx != NULL ? mpx_fb_destroy_texture(&ctx->fb_renderer, id)
                     : MPX_ERR_INVALID_ARG;
}

#ifdef MPX_SWITCH_LIBNX
static uint32_t sw_buttons(u64 buttons) {
  static const struct {
    u64 mask;
    uint32_t button;
  } bindings[] = {
      {HidNpadButton_Up | HidNpadButton_StickLUp, MPX_BTN_UP},
      {HidNpadButton_Down | HidNpadButton_StickLDown, MPX_BTN_DOWN},
      {HidNpadButton_Left | HidNpadButton_StickLLeft, MPX_BTN_LEFT},
      {HidNpadButton_Right | HidNpadButton_StickLRight, MPX_BTN_RIGHT},
      {HidNpadButton_A, MPX_BTN_ACCEPT},
      {HidNpadButton_B, MPX_BTN_BACK},
      {HidNpadButton_Plus | HidNpadButton_X, MPX_BTN_PLAY_PAUSE},
      {HidNpadButton_Minus | HidNpadButton_Y, MPX_BTN_MENU},
      {HidNpadButton_L, MPX_BTN_L1},
      {HidNpadButton_R, MPX_BTN_R1},
      {HidNpadButton_ZL, MPX_BTN_L2},
      {HidNpadButton_ZR, MPX_BTN_R2},
  };
  uint32_t mapped = 0;
  for (size_t i = 0; i < sizeof(bindings) / sizeof(bindings[0]); ++i) {
    if (buttons & bindings[i].mask) {
      mapped |= bindings[i].button;
    }
  }
  return mapped;
}
#endif

static MpxStatus sw_input_poll(void *vctx, MpxInputState *out) {
  if (vctx == NULL || out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#ifdef MPX_SWITCH_LIBNX
  MpxSwitchContext *ctx = vctx;
  padUpdate(&ctx->pad);
  HidAnalogStickState stick = padGetStickPos(&ctx->pad, 0);
  out->buttons_held = sw_buttons(padGetButtons(&ctx->pad));
  out->buttons_pressed = sw_buttons(padGetButtonsDown(&ctx->pad));
  out->stick_x = (int16_t)stick.x;
  out->stick_y = (int16_t)stick.y;
  /* The touch screen counts in the same 1280x720 as the picture. It is behind
   * the dock when docked, and then reports nothing. */
  HidTouchScreenState touch = {0};
  out->touching = hidGetTouchScreenStates(&touch, 1) > 0u && touch.count > 0;
  out->touch_x = (int16_t)touch.touches[0].x;
  out->touch_y = (int16_t)touch.touches[0].y;
  return MPX_OK;
#else
  memset(out, 0, sizeof(*out));
  return MPX_ERR_UNSUPPORTED;
#endif
}

bool mpx_switch_hal_start_network(MpxSwitchContext *ctx) {
#ifdef MPX_SWITCH_LIBNX
  if (!ctx->network_ready) {
    const Result result = socketInitializeDefault();
    ctx->network_ready = R_SUCCEEDED(result);
    ctx->network_code = (int32_t)result;
  }
#else
  ctx->network_ready = true; /* host contract build: OS network stack */
#endif
  return ctx->network_ready;
}

MpxStatus mpx_switch_hal_init(MpxSwitchContext *ctx, MpxPlatformHal *out_hal) {
  if (ctx == NULL || out_hal == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(ctx, 0, sizeof(*ctx));
  memset(out_hal, 0, sizeof(*out_hal));
  memset(&g_switch_bands, 0, sizeof(g_switch_bands));
  mpx_fb_renderer_init(&ctx->fb_renderer, g_switch_textures,
                       sizeof(g_switch_textures));
  ctx->fb_width = MPX_TIER3_LOGICAL_W;
  ctx->fb_height = MPX_TIER3_LOGICAL_H;
  (void)mpx_switch_hal_start_network(ctx);

  MpxStatus st = mpx_sock_net_init(&ctx->net_ctx, 5000u, &out_hal->net);
  if (st != MPX_OK) {
    mpx_switch_hal_stop_network(ctx);
    return st;
  }
#ifdef MPX_SWITCH_LIBNX
  ctx->net_ctx.random_bytes = sw_random_bytes;
#endif
  st = mpx_pcm_ring_init(&ctx->audio_ctx, &out_hal->audio);
  if (st == MPX_OK) {
    st = sw_storage_init(ctx, &out_hal->storage);
  }
  if (st == MPX_OK) {
    st = mpx_player_init(&ctx->media_ctx, out_hal->net, &out_hal->audio,
                         g_switch_media_buf.net_buf,
                         sizeof(g_switch_media_buf.net_buf), &out_hal->media);
  }
  if (st != MPX_OK) {
    mpx_switch_hal_stop_network(ctx);
    return st;
  }
  ctx->media_ctx.stretches_sound = true; /* sw_drain_audio does. */
  ctx->media_hal = out_hal->media;
  ctx->audio_hal = out_hal->audio;

#ifdef MPX_SWITCH_LIBNX
  NWindow *window = nwindowGetDefault();
  if (window == NULL ||
      R_FAILED(framebufferCreate(&ctx->nwin_fb, window, ctx->fb_width,
                                 ctx->fb_height, PIXEL_FORMAT_RGBA_8888, 2))) {
    mpx_switch_hal_stop_network(ctx);
    return MPX_ERR_IO;
  }
  if (R_FAILED(framebufferMakeLinear(&ctx->nwin_fb))) {
    framebufferClose(&ctx->nwin_fb);
    mpx_switch_hal_stop_network(ctx);
    return MPX_ERR_IO;
  }
  padConfigureInput(1, HidNpadStyleSet_NpadStandard);
  padInitializeDefault(&ctx->pad);
  hidInitializeTouchScreen();
  ctx->audout_ready = sw_audout_init();
  sw_draw_start();
#endif

  out_hal->gfx.ctx = ctx;
  out_hal->gfx.begin_frame = sw_begin_frame;
  out_hal->gfx.submit_drawlist = sw_submit_drawlist;
  out_hal->gfx.end_frame = sw_end_frame;
  out_hal->gfx.upload_texture = sw_upload_tex;
  out_hal->gfx.destroy_texture = sw_destroy_tex;

  out_hal->input.ctx = ctx;
  out_hal->input.poll = sw_input_poll;

  ctx->initialized = true;
  return MPX_OK;
}

MpxStatus mpx_switch_hal_attach_nvdec(MpxSwitchContext *ctx,
                                      MpxSwitchNvdecHook hook) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->nvdec_hook = hook;
  return MPX_OK;
}

MpxStatus mpx_switch_hal_shutdown(MpxSwitchContext *ctx) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  if (ctx->initialized) {
#ifdef MPX_SWITCH_LIBNX
    sw_draw_stop();
    if (ctx->fb_pixels != NULL) {
      framebufferEnd(&ctx->nwin_fb);
    }
    framebufferClose(&ctx->nwin_fb);
    if (ctx->audout_ready) {
      sw_audout_exit();
      ctx->audout_ready = false;
    }
#endif
    ctx->fb_pixels = NULL;
    if (ctx->media_hal.close != NULL &&
        ctx->media_ctx.state != MPX_PLAYER_IDLE) {
      (void)ctx->media_hal.close(ctx->media_hal.ctx);
    }
    if (ctx->audio_hal.close != NULL && ctx->audio_ctx.open) {
      (void)ctx->audio_hal.close(ctx->audio_hal.ctx);
    }
    mpx_switch_hal_stop_network(ctx);
    ctx->initialized = false;
  }
  return MPX_OK;
}
