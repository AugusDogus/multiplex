/*
 * PlayStation 3 PSL1GHT framebuffer, DualShock 3, and PCM output.
 * Clean-room MIT C11 implementation (zero malloc).
 */
#include "ps3_hal.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"
#include "../shared/mpx_console_audio.h"
#include "../shared/mpx_console_bands.h"
#include "../shared/mpx_console_tls.h"

#include <string.h>

#if defined(MPX_PS3_SDK)
#include <audio/audio.h>
#include <errno.h>
#include <io/pad.h>
#include <net/net.h>
#include <ppu-lv2.h>
#include <rsx/rsx.h>
#include <sys/mutex.h>
#include <sys/stat.h>
#include <sys/systime.h>
#include <sys/thread.h>
#include <sysutil/sysutil.h>
#include <sysutil/video.h>
#endif
/* Blending reads the picture back, and the PPU reads video memory at a few
 * megabytes a second, so frames are drawn here and copied over. */
static uint32_t g_ps3_pixels[MPX_TIER2_LOGICAL_W * MPX_TIER2_LOGICAL_H];

static MpxPlayerBuffer g_ps3_media_buf;
static uint8_t g_ps3_textures[MPX_ART_POOL_FHD];

#if defined(MPX_PS3_SDK)
static MpxBands g_ps3_bands;
static int g_ps3_copies_due; /* display buffers behind g_ps3_pixels */
_Alignas(1048576) static uint8_t g_ps3_rsx_io[1048576];

static MpxStatus ps3_display_init(MpxPs3Context *ctx) {
  ctx->rsx_ctx = rsxInit(0x40000, sizeof(g_ps3_rsx_io), g_ps3_rsx_io);
  videoState state;
  videoResolution res;
  if (!ctx->rsx_ctx || videoGetState(VIDEO_PRIMARY, 0, &state) != 0 ||
      videoGetResolution(state.displayMode.resolution, &res) != 0 ||
      !res.width || !res.height) {
    return MPX_ERR_IO;
  }
  if ((size_t)res.width * res.height >
      sizeof(g_ps3_pixels) / sizeof(g_ps3_pixels[0])) {
    return MPX_ERR_CAPACITY;
  }
  uint32_t pitch = ((uint32_t)res.width * (uint32_t)sizeof(uint32_t) + 63u) & ~63u;
  videoConfiguration config;
  memset(&config, 0, sizeof(config));
  config.resolution = state.displayMode.resolution;
  config.format = VIDEO_BUFFER_FORMAT_XRGB;
  config.aspect = state.displayMode.aspect;
  config.pitch = pitch;
  if (videoConfigure(VIDEO_PRIMARY, &config, NULL, 1) != 0) {
    return MPX_ERR_IO;
  }
  gcmSetFlipMode(GCM_FLIP_VSYNC);
  for (uint32_t i = 0; i < 2; ++i) {
    uint32_t offset;
    ctx->buffers[i] = rsxMemalign(64, pitch * (uint32_t)res.height);
    if (!ctx->buffers[i]) {
      return MPX_ERR_CAPACITY;
    }
    if (rsxAddressToOffset(ctx->buffers[i], &offset) != 0 ||
        gcmSetDisplayBuffer(i, offset, pitch, res.width, res.height) != 0) {
      return MPX_ERR_IO;
    }
  }
  gcmResetFlipStatus();
  ctx->fb_width = res.width;
  ctx->fb_height = res.height;
  ctx->fb_stride_px = res.width;
  ctx->buffer_stride_px = pitch / (uint32_t)sizeof(uint32_t);
  ctx->tier = res.width >= MPX_TIER2_LOGICAL_W ? MPX_TIER_2 : MPX_TIER_3;
  ctx->cur_buf = 1;
  ctx->fb_pixels = g_ps3_pixels;
  return MPX_OK;
}

static MpxStatus ps3_wait_flip(MpxPs3Context *ctx) {
  /* Reset status alone does not schedule a flip. Never wait on frame one. */
  if (ctx->flip_pending) {
    for (unsigned retries = 0; gcmGetFlipStatus() != 0; ++retries) {
      if (retries >= 5000) {
        return MPX_ERR_TIMEOUT;
      }
      sysUsleep(200);
    }
    ctx->flip_pending = false;
  }
  return MPX_OK;
}

static void ps3_free_buffers(MpxPs3Context *ctx) {
  for (unsigned i = 0; i < 2; ++i) {
    if (ctx->buffers[i]) {
      rsxFree(ctx->buffers[i]);
      ctx->buffers[i] = NULL;
    }
  }
  ctx->fb_pixels = NULL;
}

static MpxStatus ps3_audio_init(MpxPs3Context *ctx) {
  audioPortParam params = {.numChannels = AUDIO_PORT_2CH,
                           .numBlocks = AUDIO_BLOCK_8};
  audioPortConfig config;
  if (audioInit() != 0) {
    return MPX_ERR_IO;
  }
  if (audioPortOpen(&params, &ctx->audio_port) != 0) {
    audioQuit();
    return MPX_ERR_IO;
  }
  if (audioGetPortConfig(ctx->audio_port, &config) != 0 || !config.readIndex ||
      !config.audioDataStart || config.channelCount != AUDIO_PORT_2CH ||
      config.numBlocks != AUDIO_BLOCK_8 ||
      audioPortStart(ctx->audio_port) != 0) {
    audioPortClose(ctx->audio_port);
    audioQuit();
    return MPX_ERR_IO;
  }
  /* Both SDK fields are 32-bit effective addresses, including readIndex. */
  ctx->audio_read_index =
      (const volatile uint64_t *)(uintptr_t)config.readIndex;
  ctx->audio_samples = (float *)(uintptr_t)config.audioDataStart;
  return MPX_OK;
}

/* Sound has its own thread, so a slow frame or download is not heard. The port
 * repeats its buffer for ever, so silence has to be written as well. */
static sys_ppu_thread_t g_ps3_audio_thread;
static sys_mutex_t g_ps3_audio_lock;
static MpxAtomicUInt g_ps3_audio_running;
static MpxAudioHal g_ps3_ring; /* the ring's own functions */

/* Blocks of 5 ms written ahead, for a thread that wakes late. */
enum { AHEAD_BLOCKS = 4, PS3_AUDIO_QUEUED_MS = 18 };
static void ps3_audio_main(void *arg) {
  MpxPs3Context *ctx = arg;
  uint32_t next = 0u;
  while (atomic_load_explicit(&g_ps3_audio_running, memory_order_acquire)) {
    const uint32_t playing = (uint32_t)*ctx->audio_read_index % AUDIO_BLOCK_8;
    uint32_t ahead = (next + AUDIO_BLOCK_8 - playing) % AUDIO_BLOCK_8;
    if (ahead == 0u || ahead > AHEAD_BLOCKS) {
      ahead = 1u; /* Fell behind: never write the block being played. */
      next = (playing + 1u) % AUDIO_BLOCK_8;
    }
    for (; ahead < AHEAD_BLOCKS; ++ahead) {
      int16_t pcm[AUDIO_BLOCK_SAMPLES * 2];
      (void)sysMutexLock(g_ps3_audio_lock, 0);
      mpx_audio_next_grain(&ctx->audio_ctx, pcm, AUDIO_BLOCK_SAMPLES);
      (void)sysMutexUnlock(g_ps3_audio_lock);
      float *out = ctx->audio_samples + (size_t)next * AUDIO_BLOCK_SAMPLES * 2u;
      for (size_t i = 0u; i < AUDIO_BLOCK_SAMPLES * 2u; ++i) {
        out[i] = pcm[i] / 32768.0f;
      }
      next = (next + 1u) % AUDIO_BLOCK_8;
    }
    (void)sysUsleep(2500);
  }
  sysThreadExit(0);
}

static MpxStatus ps3_open_pcm(void *ring, uint32_t rate, uint8_t channels) {
  (void)sysMutexLock(g_ps3_audio_lock, 0);
  MpxStatus st = g_ps3_ring.open_pcm(ring, rate, channels);
  (void)sysMutexUnlock(g_ps3_audio_lock);
  return st;
}

static MpxStatus ps3_close_pcm(void *ring) {
  (void)sysMutexLock(g_ps3_audio_lock, 0);
  MpxStatus st = g_ps3_ring.close(ring);
  (void)sysMutexUnlock(g_ps3_audio_lock);
  return st;
}

static void ps3_audio_start(MpxPs3Context *ctx, MpxAudioHal *hal) {
  static char name[] = "mpx_audio";
  const sys_mutex_attr_t attr = {
      .attr_protocol = SYS_MUTEX_PROTOCOL_PRIO,
      .attr_recursive = SYS_MUTEX_ATTR_NOT_RECURSIVE,
      .attr_pshared = SYS_MUTEX_ATTR_PSHARED,
      .attr_adaptive = SYS_MUTEX_ATTR_NOT_ADAPTIVE,
  };
  if (sysMutexCreate(&g_ps3_audio_lock, &attr) == 0) {
    atomic_store_explicit(&g_ps3_audio_running, 1u, memory_order_release);
    /* Above the main thread's 1001: lower numbers run first. */
    if (sysThreadCreate(&g_ps3_audio_thread, ps3_audio_main, ctx, 500,
                        64 * 1024, THREAD_JOINABLE, name) == 0) {
      g_ps3_ring = *hal;
      hal->open_pcm = ps3_open_pcm;
      hal->close = ps3_close_pcm;
      ctx->audio_ready = true;
      return;
    }
    (void)sysMutexDestroy(g_ps3_audio_lock);
  }
  audioPortStop(ctx->audio_port);
  audioPortClose(ctx->audio_port);
  audioQuit();
}

static void ps3_audio_stop(MpxPs3Context *ctx) {
  if (!ctx->audio_ready) {
    return;
  }
  u64 result;
  atomic_store_explicit(&g_ps3_audio_running, 0u, memory_order_release);
  (void)sysThreadJoin(g_ps3_audio_thread, &result);
  (void)sysMutexDestroy(g_ps3_audio_lock);
  audioPortStop(ctx->audio_port);
  audioPortClose(ctx->audio_port);
  audioQuit();
  ctx->audio_ready = false;
}

uint64_t mpx_ps3_now_us(void *ctx) {
  static uint64_t per_second;
  (void)ctx;
  if (per_second == 0u) {
    per_second = sysGetTimebaseFrequency();
  }
  const uint64_t now = __builtin_ppc_get_timebase();
  return now / per_second * UINT64_C(1000000) +
         now % per_second * UINT64_C(1000000) / per_second;
}

/* The system software's generator. PSL1GHT has no wrapper for it. */
static MpxStatus ps3_random_bytes(uint8_t *out, size_t len) {
  enum { SYS_SS_RANDOM_NUMBER_GENERATOR = 865, FOR_APPLICATIONS = 2 };
  if (out == NULL && len != 0u) {
    return MPX_ERR_INVALID_ARG;
  }
  lv2syscall3(SYS_SS_RANDOM_NUMBER_GENERATOR, FOR_APPLICATIONS,
              (u64)(uintptr_t)out, len);
  return (s32)p1 == 0 ? MPX_OK : MPX_ERR_IO;
}

MpxStatus mpx_console_entropy(uint8_t *out, size_t len) {
  return ps3_random_bytes(out, len);
}
#endif

static void ps3_push_quad(MpxPs3Context *ctx, MpxRect r, MpxColor rgba) {
  if (ctx->submitted_quads >= MPX_PS3_MAX_QUADS) {
    return;
  }
  size_t base = (size_t)ctx->submitted_quads * 4u;
  float x0 = (float)r.x;
  float y0 = (float)r.y;
  float x1 = (float)(r.x + r.w);
  float y1 = (float)(r.y + r.h);

  ctx->quad_ring[base + 0u] = (MpxPs3QuadVertex){x0, y0, rgba, 0.0f, 0.0f};
  ctx->quad_ring[base + 1u] = (MpxPs3QuadVertex){x1, y0, rgba, 1.0f, 0.0f};
  ctx->quad_ring[base + 2u] = (MpxPs3QuadVertex){x1, y1, rgba, 1.0f, 1.0f};
  ctx->quad_ring[base + 3u] = (MpxPs3QuadVertex){x0, y1, rgba, 0.0f, 1.0f};
  ctx->submitted_quads += 1u;
}

static MpxStatus ps3_begin_frame(void *vctx, MpxRect *out_vp) {
  MpxPs3Context *ctx = (MpxPs3Context *)vctx;
  if (ctx == NULL || out_vp == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->submitted_quads = 0u;
  ctx->submitted_video_planes = 0u;
  out_vp->x = 0;
  out_vp->y = 0;
  out_vp->w = (int16_t)ctx->fb_width;
  out_vp->h = (int16_t)ctx->fb_height;
  return MPX_OK;
}

static MpxStatus ps3_submit_drawlist(void *vctx, const MpxDrawList *list) {
  MpxPs3Context *ctx = (MpxPs3Context *)vctx;
  if (ctx == NULL || list == NULL) {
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
      ps3_push_quad(ctx, c->rect, c->color);
      break;
    case MPX_DRAW_VIDEO_PLANE:
      ps3_push_quad(ctx, c->rect, c->color);
      ctx->submitted_video_planes += 1u;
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
                              .format = MPX_FB_PIX_ARGB8888,
                              .even_scanlines = false};
  uint32_t lead_ms = 0u;
#if defined(MPX_PS3_SDK)
  if (ctx->audio_ready) {
    lead_ms = mpx_audio_lead_ms(&ctx->audio_ctx, PS3_AUDIO_QUEUED_MS);
  }
#endif
  mpx_fb_renderer_set_video_position_ms(
      &ctx->fb_renderer, mpx_player_heard_ms(&ctx->media_ctx, lead_ms));
#if defined(MPX_PS3_SDK)
  MpxStatus st =
      mpx_bands_draw_alone(&g_ps3_bands, &ctx->fb_renderer, &target, list);
  if (g_ps3_bands.any_stale) {
    g_ps3_copies_due = 2;
  }
  return st;
#else
  return mpx_fb_render_drawlist(&ctx->fb_renderer, &target, list);
#endif
}

static MpxStatus ps3_end_frame(void *vctx) {
  if (!vctx) {
    return MPX_ERR_INVALID_ARG;
  }
#if defined(MPX_PS3_SDK)
  MpxPs3Context *ctx = vctx;
  MpxStatus wait = ps3_wait_flip(ctx);
  if (wait != MPX_OK) {
    return wait;
  }
  for (uint32_t y = 0u; g_ps3_copies_due > 0 && y < ctx->fb_height; ++y) {
    memcpy(ctx->buffers[ctx->cur_buf] + (size_t)y * ctx->buffer_stride_px,
           ctx->fb_pixels + (size_t)y * ctx->fb_stride_px,
           ctx->fb_width * sizeof(uint32_t));
  }
  g_ps3_copies_due -= g_ps3_copies_due > 0;
  gcmResetFlipStatus();
  if (gcmSetFlip(ctx->rsx_ctx, ctx->cur_buf) != 0) {
    return MPX_ERR_IO;
  }
  rsxFlushBuffer(ctx->rsx_ctx);
  gcmSetWaitFlip(ctx->rsx_ctx);
  ctx->flip_pending = true;
  ctx->cur_buf ^= 1u;
  return sysUtilCheckCallback() == 0 ? MPX_OK : MPX_ERR_IO;
#else
  return MPX_OK;
#endif
}

static MpxStatus ps3_upload_tex(void *vctx, uint32_t id, uint16_t w, uint16_t h,
                                const uint8_t *px, size_t n) {
  MpxPs3Context *ctx = vctx;
  return ctx ? mpx_fb_upload_texture(&ctx->fb_renderer, id, w, h, px, n)
             : MPX_ERR_INVALID_ARG;
}

static MpxStatus ps3_destroy_tex(void *vctx, uint32_t id) {
  MpxPs3Context *ctx = vctx;
  return ctx ? mpx_fb_destroy_texture(&ctx->fb_renderer, id)
             : MPX_ERR_INVALID_ARG;
}

static MpxStatus ps3_input_poll(void *vctx, MpxInputState *out) {
  if (out == NULL || vctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(out, 0, sizeof(*out));
#if defined(MPX_PS3_SDK)
  MpxPs3Context *ctx = vctx;
  padInfo info;
  padData data = {0};
  if (ioPadGetInfo(&info) != 0) {
    return MPX_ERR_IO;
  }
  if (!(info.status[0] & 1u)) {
    ctx->pad = *out;
    return MPX_OK;
  }
  if (ioPadGetData(0, &data) != 0) {
    return MPX_ERR_IO;
  }
  /* No new report means unchanged buttons and axes. */
  if (data.len == 0) {
    *out = ctx->pad;
    return MPX_OK;
  }
  /* Match GX's positive-up axes and its directional navigation threshold. */
  int sx = (int)data.ANA_L_H - 128;
  int sy = 128 - (int)data.ANA_L_V;
  out->buttons_held =
      (data.BTN_UP || sy > 48 ? MPX_BTN_UP : 0u) |
      (data.BTN_DOWN || sy < -48 ? MPX_BTN_DOWN : 0u) |
      (data.BTN_LEFT || sx < -48 ? MPX_BTN_LEFT : 0u) |
      (data.BTN_RIGHT || sx > 48 ? MPX_BTN_RIGHT : 0u) |
      (data.BTN_CROSS ? MPX_BTN_ACCEPT : 0u) |
      (data.BTN_CIRCLE ? MPX_BTN_BACK : 0u) |
      (data.BTN_SQUARE || data.BTN_TRIANGLE ? MPX_BTN_PLAY_PAUSE : 0u) |
      (data.BTN_START || data.BTN_SELECT ? MPX_BTN_MENU : 0u) |
      (data.BTN_L1 ? MPX_BTN_L1 : 0u) | (data.BTN_R1 ? MPX_BTN_R1 : 0u) |
      (data.BTN_L2 ? MPX_BTN_L2 : 0u) | (data.BTN_R2 ? MPX_BTN_R2 : 0u);
  out->stick_x = (int16_t)(sx * 256);
  out->stick_y = sy == 128 ? INT16_MAX : (int16_t)(sy * 256);
  uint32_t previous = ctx->pad.buttons_held;
  ctx->pad = *out;
  out->buttons_pressed = out->buttons_held & ~previous;
  return MPX_OK;
#else
  return MPX_ERR_UNSUPPORTED;
#endif
}

static MpxStatus ps3_storage_init(MpxKeyValueStorage *storage,
                                  MpxStorageHal *hal) {
#if defined(MPX_PS3_SDK)
  static const char *const k_dirs[] = {"/dev_hdd0/data/multiplex",
                                       "/dev_hdd0/tmp/multiplex"};
  for (size_t i = 0u; i < sizeof(k_dirs) / sizeof(k_dirs[0]); ++i) {
    struct stat info;
    if ((mkdir(k_dirs[i], 0700) == 0 ||
         (errno == EEXIST && stat(k_dirs[i], &info) == 0 &&
          S_ISDIR(info.st_mode))) &&
        mpx_kv_storage_init_posix(storage, k_dirs[i], hal) == MPX_OK) {
      return MPX_OK;
    }
  }
#endif
  return mpx_kv_storage_init_ram(storage, hal);
}

MpxStatus mpx_ps3_hal_init(MpxPs3Context *ctx, MpxTier tier,
                           MpxPlatformHal *out_hal) {
  if (ctx == NULL || out_hal == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(ctx, 0, sizeof(*ctx));
  memset(out_hal, 0, sizeof(*out_hal));
#if defined(MPX_PS3_SDK)
  (void)tier;
  ctx->network_ready = netInitialize() >= 0;
#else
  ctx->tier = (tier == MPX_TIER_2) ? MPX_TIER_2 : MPX_TIER_3;
  ctx->fb_width =
      (ctx->tier == MPX_TIER_2) ? MPX_TIER2_LOGICAL_W : MPX_TIER3_LOGICAL_W;
  ctx->fb_height =
      (ctx->tier == MPX_TIER_2) ? MPX_TIER2_LOGICAL_H : MPX_TIER3_LOGICAL_H;
  ctx->fb_pixels = g_ps3_pixels;
  ctx->network_ready = true; /* host contract build: OS network stack */
#endif

  MpxStatus st = mpx_sock_net_init(&ctx->net_ctx, 5000u, &out_hal->net);
  if (st != MPX_OK) {
    goto fail_net;
  }
#if defined(MPX_PS3_SDK)
  ctx->net_ctx.random_bytes = ps3_random_bytes;
#endif
  st = mpx_pcm_ring_init(&ctx->audio_ctx, &out_hal->audio);
  if (st != MPX_OK) {
    goto fail_sockets;
  }
  st = ps3_storage_init(&ctx->storage_ctx, &out_hal->storage);
  if (st != MPX_OK) {
    goto fail_sockets;
  }
  st = mpx_player_init(&ctx->media_ctx, out_hal->net, &out_hal->audio,
                       g_ps3_media_buf.net_buf, sizeof(g_ps3_media_buf.net_buf),
                       &out_hal->media);
  if (st != MPX_OK) {
    goto fail_sockets;
  }
#if defined(MPX_PS3_SDK)
  if (ioPadInit(7) != 0) {
    st = MPX_ERR_IO;
    goto fail_sockets;
  }
  st = ps3_display_init(ctx);
  if (st != MPX_OK) {
    ps3_free_buffers(ctx);
    ioPadEnd();
    goto fail_sockets;
  }
  if (ps3_audio_init(ctx) == MPX_OK) {
    ps3_audio_start(ctx, &out_hal->audio);
    /* The player took a copy before the lock was put around these. */
    ctx->media_ctx.audio = out_hal->audio;
    ctx->media_ctx.stretches_sound = ctx->audio_ready; /* ps3_audio_main does. */
  }
#else
  ctx->fb_stride_px = ctx->fb_width;
#endif
  if (ctx->fb_stride_px == 0u) {
    ctx->fb_stride_px = ctx->fb_width;
  }
  mpx_fb_renderer_init(&ctx->fb_renderer, g_ps3_textures,
                       sizeof(g_ps3_textures));
  ctx->media_hal = out_hal->media;
  ctx->audio_hal = out_hal->audio;

  out_hal->gfx.ctx = ctx;
  out_hal->gfx.begin_frame = ps3_begin_frame;
  out_hal->gfx.submit_drawlist = ps3_submit_drawlist;
  out_hal->gfx.end_frame = ps3_end_frame;
  out_hal->gfx.upload_texture = ps3_upload_tex;
  out_hal->gfx.destroy_texture = ps3_destroy_tex;

  out_hal->input.ctx = ctx;
  out_hal->input.poll = ps3_input_poll;

  ctx->initialized = true;
  return MPX_OK;

fail_sockets:
  mpx_sock_net_shutdown(&ctx->net_ctx);
fail_net:
#if defined(MPX_PS3_SDK)
  if (ctx->network_ready) {
    netDeinitialize();
  }
#endif
  return st;
}

MpxStatus mpx_ps3_hal_shutdown(MpxPs3Context *ctx) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxStatus st = MPX_OK;
  if (ctx->initialized) {
    if (ctx->media_hal.close != NULL &&
        ctx->media_ctx.state != MPX_PLAYER_IDLE) {
      (void)ctx->media_hal.close(ctx->media_hal.ctx);
    }
    if (ctx->audio_hal.close != NULL && ctx->audio_ctx.open) {
      (void)ctx->audio_hal.close(ctx->audio_hal.ctx);
    }
    mpx_sock_net_shutdown(&ctx->net_ctx);
#if defined(MPX_PS3_SDK)
    ps3_audio_stop(ctx);
    ioPadEnd();
    if (ctx->network_ready) {
      netDeinitialize();
    }
    st = ps3_wait_flip(ctx);
    if (st == MPX_OK) {
      ps3_free_buffers(ctx);
    }
#endif
    ctx->initialized = false;
  }
  return st;
}
