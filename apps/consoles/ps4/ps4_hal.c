#define _POSIX_C_SOURCE 200809L
/*
 * PlayStation 4 OpenOrbis HAL
 *  - Real libSceVideoOut double-buffered 1920x1080 linear BGRA8 direct-memory
 *    scanout rendered by the pure-C11 zero-malloc MpxFbRenderer
 *  - Real DualShock 4 input via libSceUserService + libScePad
 *  - Real 48 kHz stereo S16LE PCM audio via libSceAudioOut on its own thread
 *  - Persistent /data/multiplex storage with RAM fallback
 * Clean-room MIT C11 implementation (zero malloc).
 */
#include "ps4_hal.h"
#include "../shared/mpx_console_audio.h"
#include "../shared/mpx_console_bands.h"
#include "../shared/mpx_console_tls.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <stdio.h>
#include <string.h>

#if defined(__ORBIS__) && !defined(MPX_HOST_CONTRACT_CHECK)
#define MPX_PS4_TARGET 1
#endif

#if defined(MPX_PS4_TARGET)
#include <errno.h>
#include <orbis/AudioOut.h>
#include <orbis/Net.h>
#include <orbis/Pad.h>
#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <orbis/VideoOut.h>
#include <orbis/libkernel.h>
#include <sys/stat.h>
#endif

#define MPX_PS4_PIXEL_FORMAT_BGRA8_SRGB UINT32_C(0x80000000)

enum {
  MPX_PS4_TEX_POOL_BYTES = MPX_ART_POOL_FHD,
  MPX_PS4_AUDIO_GRAIN_FRAMES = 256u,
  MPX_PS4_AUDIO_QUEUED_MS = 8, /* a grain, and half of the one that plays */
  MPX_PS4_DMEM_ALIGN = 0x200000u,
  /* A title has six cores: this many help the main thread draw, and one is
   * left for sound and the network. */
  MPX_PS4_DRAW_HELPERS = 4
};

static MpxPlayerBuffer g_ps4_media_buf;
static uint8_t g_ps4_tex_pool[MPX_PS4_TEX_POOL_BYTES];

#if defined(MPX_PS4_TARGET)
static int16_t g_ps4_audio_chunk[MPX_PS4_AUDIO_GRAIN_FRAMES * 2u];
/* Sound has its own thread, so a slow frame or download is not heard. */
static OrbisPthread g_ps4_audio_thread;
static OrbisPthreadMutex g_ps4_audio_lock;
static MpxAtomicUInt g_ps4_audio_running;
static MpxAudioHal g_ps4_ring; /* the ring's own functions */
static OrbisNetId g_ps4_net_pool = -1;
static MpxBands g_ps4_bands;
static int g_ps4_copies_due; /* display buffers behind g_ps4_pixels */
static OrbisPthread g_ps4_draw_threads[MPX_PS4_DRAW_HELPERS];
static int g_ps4_draw_helpers;
static MpxAtomicUInt g_ps4_drawing;
static OrbisKernelSema g_ps4_draw_go, g_ps4_draw_done;
#endif
/* Blending reads the picture back, and reading write-combined video memory is
 * very slow on the console, so frames are drawn here and copied over. */
static uint32_t g_ps4_pixels[MPX_TIER2_LOGICAL_W * MPX_TIER2_LOGICAL_H];

#if defined(MPX_PS4_TARGET)
/* The toolchain header declares it without arguments or a result. */
int32_t sceRandomGetRandomNumber(void *out, size_t len);

/* The kernel's generator, at most 64 bytes a call. */
static MpxStatus ps4_random_bytes(uint8_t *out, size_t len) {
  enum { MAX_CALL = 64 };
  if (out == NULL && len != 0u) {
    return MPX_ERR_INVALID_ARG;
  }
  while (len > 0u) {
    size_t n = len < MAX_CALL ? len : MAX_CALL;
    if (sceRandomGetRandomNumber(out, n) != 0) {
      return MPX_ERR_IO;
    }
    out += n;
    len -= n;
  }
  return MPX_OK;
}

MpxStatus mpx_console_entropy(uint8_t *out, size_t len) {
  return ps4_random_bytes(out, len);
}

#define MPX_PS4_STORAGE_DIR "/data/multiplex"

static bool ps4_ensure_dir(const char *path) {
  struct stat info;
  return mkdir(path, 0700) == 0 ||
         (errno == EEXIST && stat(path, &info) == 0 && S_ISDIR(info.st_mode));
}

static void ps4_video_shutdown(MpxPs4Context *ctx) {
  if (ctx->buffers_registered && ctx->video_handle >= 0) {
    (void)sceVideoOutUnregisterBuffers(ctx->video_handle, 0);
    ctx->buffers_registered = false;
  }
  if (ctx->flip_queue_ready) {
    (void)sceKernelDeleteEqueue((OrbisKernelEqueue)ctx->flip_queue);
    ctx->flip_queue = 0u;
    ctx->flip_queue_ready = false;
  }
  if (ctx->video_handle >= 0) {
    (void)sceVideoOutClose(ctx->video_handle);
    ctx->video_handle = -1;
  }
  if (ctx->dmem_addr != NULL && ctx->dmem_size > 0u) {
    (void)sceKernelMunmap(ctx->dmem_addr, ctx->dmem_size);
    ctx->dmem_addr = NULL;
  }
  if (ctx->dmem_size > 0u) {
    (void)sceKernelReleaseDirectMemory((off_t)ctx->dmem_offset, ctx->dmem_size);
    ctx->dmem_offset = 0;
    ctx->dmem_size = 0u;
  }
  ctx->video_buffers[0] = NULL;
  ctx->video_buffers[1] = NULL;
  ctx->fb_pixels = NULL;
}

static MpxStatus ps4_video_init(MpxPs4Context *ctx) {
  const size_t fb_bytes =
      (size_t)ctx->fb_width * (size_t)ctx->fb_height * sizeof(uint32_t);
  const size_t total_bytes = fb_bytes * (size_t)MPX_PS4_FB_COUNT;
  const size_t alloc_size = ((total_bytes + MPX_PS4_DMEM_ALIGN - 1u) /
                             MPX_PS4_DMEM_ALIGN) *
                            MPX_PS4_DMEM_ALIGN;

  ctx->video_handle =
      sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN, ORBIS_VIDEO_OUT_BUS_MAIN, 0, NULL);
  if (ctx->video_handle < 0) {
    return MPX_ERR_IO;
  }

  OrbisKernelEqueue eq = 0u;
  if (sceKernelCreateEqueue(&eq, "mpx_ps4_flip") >= 0) {
    ctx->flip_queue = (uint64_t)eq;
    ctx->flip_queue_ready = true;
    (void)sceVideoOutAddFlipEvent(eq, ctx->video_handle, NULL);
  }

  off_t dmem_off = 0;
  size_t max_dmem = sceKernelGetDirectMemorySize();
  if (sceKernelAllocateDirectMemory(0, (off_t)max_dmem, alloc_size,
                                    MPX_PS4_DMEM_ALIGN, ORBIS_KERNEL_WC_GARLIC,
                                    &dmem_off) < 0) {
    ps4_video_shutdown(ctx);
    return MPX_ERR_IO;
  }
  ctx->dmem_offset = (int64_t)dmem_off;
  ctx->dmem_size = alloc_size;

  void *mapped = NULL;
  if (sceKernelMapDirectMemory(
          &mapped, alloc_size,
          ORBIS_KERNEL_PROT_CPU_RW | ORBIS_KERNEL_PROT_GPU_ALL, 0, dmem_off,
          MPX_PS4_DMEM_ALIGN) < 0 ||
      mapped == NULL) {
    ps4_video_shutdown(ctx);
    return MPX_ERR_IO;
  }
  ctx->dmem_addr = mapped;

  uint8_t *base = (uint8_t *)mapped;
  ctx->video_buffers[0] = (uint32_t *)(void *)base;
  ctx->video_buffers[1] = (uint32_t *)(void *)(base + fb_bytes);

  OrbisVideoOutBufferAttribute attr;
  memset(&attr, 0, sizeof(attr));
  sceVideoOutSetBufferAttribute(&attr, MPX_PS4_PIXEL_FORMAT_BGRA8_SRGB,
                                ORBIS_VIDEO_OUT_TILING_MODE_LINEAR,
                                ORBIS_VIDEO_OUT_ASPECT_RATIO_16_9,
                                ctx->fb_width, ctx->fb_height, ctx->fb_width);

  void *buf_ptrs[MPX_PS4_FB_COUNT] = {ctx->video_buffers[0],
                                      ctx->video_buffers[1]};
  if (sceVideoOutRegisterBuffers(ctx->video_handle, 0, buf_ptrs,
                                 MPX_PS4_FB_COUNT, &attr) < 0) {
    ps4_video_shutdown(ctx);
    return MPX_ERR_IO;
  }
  ctx->buffers_registered = true;
  (void)sceVideoOutSetFlipRate(ctx->video_handle, ORBIS_VIDEO_OUT_FLIP_60HZ);

  ctx->active_fb = 0;
  ctx->flip_arg = 0;
  ctx->fb_pixels = g_ps4_pixels;
  ctx->fb_stride_px = ctx->fb_width;
  return MPX_OK;
}

static void ps4_user_pad_audio_init(MpxPs4Context *ctx) {
  OrbisUserServiceInitializeParams user_params = {
      ORBIS_KERNEL_PRIO_FIFO_NORMAL};
  if (sceUserServiceInitialize(&user_params) >= 0) {
    ctx->user_service_ready = true;
  }

  ctx->user_id = ORBIS_USER_SERVICE_USER_ID_INVALID;
  if (sceUserServiceGetInitialUser(&ctx->user_id) < 0) {
    ctx->user_id = ORBIS_USER_SERVICE_USER_ID_SYSTEM;
  }

  ctx->pad_handle = -1;
  if (scePadInit() >= 0 && ctx->user_id != ORBIS_USER_SERVICE_USER_ID_INVALID) {
    ctx->pad_handle =
        scePadOpen(ctx->user_id, ORBIS_PAD_PORT_TYPE_STANDARD, 0, NULL);
  }

  ctx->audio_handle = -1;
  if (sceAudioOutInit() >= 0) {
    int32_t handle = sceAudioOutOpen(
        ctx->user_id, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN, 0,
        MPX_PS4_AUDIO_GRAIN_FRAMES, 48000u,
        ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
    if (handle >= 0) {
      ctx->audio_handle = handle;
    }
  }
}

static void *ps4_draw_main(void *arg) {
  (void)arg;
  while (sceKernelWaitSema(g_ps4_draw_go, 1, NULL) == 0 &&
         atomic_load_explicit(&g_ps4_drawing, memory_order_acquire)) {
    /* The main thread draws the same list and reports what is wrong. */
    (void)mpx_bands_draw(&g_ps4_bands);
    (void)sceKernelSignalSema(g_ps4_draw_done, 1);
  }
  return NULL;
}

/* With no helpers the main thread draws every band itself. */
static void ps4_draw_start(void) {
  if (sceKernelCreateSema(&g_ps4_draw_go, "mpx_draw_go", 0, 0,
                          MPX_PS4_DRAW_HELPERS, NULL) != 0) {
    return;
  }
  if (sceKernelCreateSema(&g_ps4_draw_done, "mpx_draw_done", 0, 0,
                          MPX_PS4_DRAW_HELPERS, NULL) != 0) {
    (void)sceKernelDeleteSema(g_ps4_draw_go);
    return;
  }
  atomic_store_explicit(&g_ps4_drawing, 1u, memory_order_release);
  while (g_ps4_draw_helpers < MPX_PS4_DRAW_HELPERS &&
         scePthreadCreate(&g_ps4_draw_threads[g_ps4_draw_helpers], NULL,
                          ps4_draw_main, NULL, "mpx_draw") == 0) {
    g_ps4_draw_helpers++;
  }
}

static void ps4_draw_stop(void) {
  if (!atomic_exchange(&g_ps4_drawing, 0u)) {
    return;
  }
  if (g_ps4_draw_helpers > 0) {
    (void)sceKernelSignalSema(g_ps4_draw_go, g_ps4_draw_helpers);
  }
  while (g_ps4_draw_helpers > 0) {
    (void)scePthreadJoin(g_ps4_draw_threads[--g_ps4_draw_helpers], NULL);
  }
  (void)sceKernelDeleteSema(g_ps4_draw_go);
  (void)sceKernelDeleteSema(g_ps4_draw_done);
}

static MpxStatus ps4_draw(MpxFbRenderer *renderer, const MpxFbTarget *target,
                          const MpxDrawList *list) {
  MpxStatus st = mpx_bands_begin(&g_ps4_bands, renderer, target, list);
  if (st != MPX_OK || !g_ps4_bands.any_stale) {
    return st;
  }
  g_ps4_copies_due = MPX_PS4_FB_COUNT;
  if (g_ps4_draw_helpers > 0) {
    (void)sceKernelSignalSema(g_ps4_draw_go, g_ps4_draw_helpers);
  }
  st = mpx_bands_draw(&g_ps4_bands);
  if (g_ps4_draw_helpers > 0) {
    (void)sceKernelWaitSema(g_ps4_draw_done, g_ps4_draw_helpers, NULL);
  }
  return st;
}

static void ps4_audio_stop(MpxPs4Context *ctx);

static void ps4_user_pad_audio_shutdown(MpxPs4Context *ctx) {
  ps4_audio_stop(ctx);
  ps4_draw_stop();
  if (ctx->audio_handle >= 0) {
    (void)sceAudioOutClose(ctx->audio_handle);
    ctx->audio_handle = -1;
  }
  if (ctx->pad_handle >= 0) {
    (void)scePadClose(ctx->pad_handle);
    ctx->pad_handle = -1;
  }
  if (ctx->user_service_ready) {
    (void)sceUserServiceTerminate();
    ctx->user_service_ready = false;
  }
}

static void *ps4_audio_main(void *arg) {
  MpxPs4Context *ctx = arg;
  while (atomic_load_explicit(&g_ps4_audio_running, memory_order_acquire)) {
    (void)scePthreadMutexLock(&g_ps4_audio_lock);
    mpx_audio_next_grain(&ctx->audio_ctx, g_ps4_audio_chunk,
                         MPX_PS4_AUDIO_GRAIN_FRAMES);
    (void)scePthreadMutexUnlock(&g_ps4_audio_lock);
    /* Returns once the grain before this one has been played. */
    if (sceAudioOutOutput(ctx->audio_handle, g_ps4_audio_chunk) < 0) {
      (void)sceKernelUsleep(5000u);
    }
  }
  return NULL;
}

static MpxStatus ps4_open_pcm(void *ring, uint32_t rate, uint8_t channels) {
  (void)scePthreadMutexLock(&g_ps4_audio_lock);
  MpxStatus st = g_ps4_ring.open_pcm(ring, rate, channels);
  (void)scePthreadMutexUnlock(&g_ps4_audio_lock);
  return st;
}

static MpxStatus ps4_close_pcm(void *ring) {
  (void)scePthreadMutexLock(&g_ps4_audio_lock);
  MpxStatus st = g_ps4_ring.close(ring);
  (void)scePthreadMutexUnlock(&g_ps4_audio_lock);
  return st;
}

static void ps4_audio_start(MpxPs4Context *ctx, MpxAudioHal *hal) {
  if (ctx->audio_handle < 0 ||
      scePthreadMutexInit(&g_ps4_audio_lock, NULL, "mpx_audio") != 0) {
    return;
  }
  atomic_store_explicit(&g_ps4_audio_running, 1u, memory_order_release);
  if (scePthreadCreate(&g_ps4_audio_thread, NULL, ps4_audio_main, ctx,
                       "mpx_audio") != 0) {
    (void)scePthreadMutexDestroy(&g_ps4_audio_lock);
    return;
  }
  g_ps4_ring = *hal;
  hal->open_pcm = ps4_open_pcm;
  hal->close = ps4_close_pcm;
  ctx->audio_out_ready = true;
}

static void ps4_audio_stop(MpxPs4Context *ctx) {
  if (ctx->audio_out_ready) {
    atomic_store_explicit(&g_ps4_audio_running, 0u, memory_order_release);
    (void)scePthreadJoin(g_ps4_audio_thread, NULL);
    (void)scePthreadMutexDestroy(&g_ps4_audio_lock);
    ctx->audio_out_ready = false;
  }
}

static uint32_t ps4_map_buttons(const OrbisPadData *data) {
  uint32_t mapped = 0u;
  uint32_t b = data->buttons;

  if ((b & ORBIS_PAD_BUTTON_UP) != 0u || data->leftStick.y < 64u) {
    mapped |= MPX_BTN_UP;
  }
  if ((b & ORBIS_PAD_BUTTON_DOWN) != 0u || data->leftStick.y > 192u) {
    mapped |= MPX_BTN_DOWN;
  }
  if ((b & ORBIS_PAD_BUTTON_LEFT) != 0u || data->leftStick.x < 64u) {
    mapped |= MPX_BTN_LEFT;
  }
  if ((b & ORBIS_PAD_BUTTON_RIGHT) != 0u || data->leftStick.x > 192u) {
    mapped |= MPX_BTN_RIGHT;
  }
  if ((b & ORBIS_PAD_BUTTON_CROSS) != 0u) {
    mapped |= MPX_BTN_ACCEPT;
  }
  if ((b & ORBIS_PAD_BUTTON_CIRCLE) != 0u) {
    mapped |= MPX_BTN_BACK;
  }
  if ((b & (ORBIS_PAD_BUTTON_SQUARE | ORBIS_PAD_BUTTON_TRIANGLE)) != 0u) {
    mapped |= MPX_BTN_PLAY_PAUSE;
  }
  if ((b & (ORBIS_PAD_BUTTON_OPTIONS | ORBIS_PAD_BUTTON_TOUCH_PAD)) != 0u) {
    mapped |= MPX_BTN_MENU;
  }
  if ((b & ORBIS_PAD_BUTTON_L1) != 0u) {
    mapped |= MPX_BTN_L1;
  }
  if ((b & ORBIS_PAD_BUTTON_R1) != 0u) {
    mapped |= MPX_BTN_R1;
  }
  if ((b & ORBIS_PAD_BUTTON_L2) != 0u) {
    mapped |= MPX_BTN_L2;
  }
  if ((b & ORBIS_PAD_BUTTON_R2) != 0u) {
    mapped |= MPX_BTN_R2;
  }
  return mapped;
}
#endif

#if defined(MPX_PS4_TARGET)
/* getaddrinfo() reads /etc/resolv.conf, which a title does not have. */
static MpxStatus ps4_resolve(const char *host, uint8_t out[4]) {
  OrbisNetId resolver =
      sceNetResolverCreate("multiplex", g_ps4_net_pool, 0);
  if (resolver < 0) {
    return MPX_ERR_IO;
  }
  OrbisNetInAddr addr = {0};
  int32_t result = sceNetResolverStartNtoa(resolver, host, &addr, 0, 0, 0);
  (void)sceNetResolverDestroy(resolver);
  if (result < 0) {
    printf("MPX_NET resolve=%s result=0x%08x\n", host, (unsigned)result);
    return MPX_ERR_NOT_FOUND;
  }
  memcpy(out, &addr, 4u);
  return MPX_OK;
}
#endif

/* Writable /data directory storage for homebrew titles. Falls back to RAM
 * (tokens lost on exit) when unavailable. */
static MpxStatus ps4_storage_init(MpxPs4Context *ctx, MpxStorageHal *out) {
#if defined(MPX_PS4_TARGET)
  if (ps4_ensure_dir(MPX_PS4_STORAGE_DIR) &&
      mpx_kv_storage_init_posix(&ctx->storage_ctx, MPX_PS4_STORAGE_DIR, out) ==
          MPX_OK) {
    return MPX_OK;
  }
#endif
  return mpx_kv_storage_init_ram(&ctx->storage_ctx, out);
}

/* libSceNet bring-up: the stack plus a memory pool for BSD socket calls. */
static bool ps4_network_init(void) {
#if defined(MPX_PS4_TARGET)
  if (sceNetInit() < 0) {
    return false;
  }
  g_ps4_net_pool = sceNetPoolCreate("multiplex", 64 * 1024, 0);
  return g_ps4_net_pool >= 0;
#else
  return true; /* host contract build: OS network stack */
#endif
}

static void ps4_push_quad(MpxPs4Context *ctx, MpxRect r, MpxColor rgba,
                          uint32_t tex_id) {
  if (ctx->submitted_quads >= MPX_PS4_MAX_QUADS) {
    return;
  }
  ctx->quads[ctx->submitted_quads++] = (MpxPs4Quad){r, rgba, tex_id};
}

static MpxStatus ps4_begin_frame(void *vctx, MpxRect *out_vp) {
  MpxPs4Context *ctx = (MpxPs4Context *)vctx;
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

static MpxStatus ps4_submit_drawlist(void *vctx, const MpxDrawList *list) {
  MpxPs4Context *ctx = (MpxPs4Context *)vctx;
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
    case MPX_DRAW_GLYPH_RUN:
      ps4_push_quad(ctx, c->rect, c->color, 0u);
      break;
    case MPX_DRAW_TEXTURE_QUAD:
      ps4_push_quad(ctx, c->rect, c->color, c->data.texture_quad.texture_id);
      break;
    case MPX_DRAW_VIDEO_PLANE:
      if (ctx->videodec_hook.bind_gl_nv12 != NULL) {
        (void)ctx->videodec_hook.bind_gl_nv12(ctx->videodec_hook.ctx, 1u, 2u);
      }
      ps4_push_quad(ctx, c->rect, c->color, 0u);
      ctx->submitted_video_planes += 1u;
      break;
    case MPX_DRAW_CLIP_PUSH:
    case MPX_DRAW_CLIP_POP:
      break;
    }
  }
  if (ctx->fb_pixels != NULL) {
    MpxFbTarget target = {.pixels = ctx->fb_pixels,
                          .width = ctx->fb_width,
                          .height = ctx->fb_height,
                          .stride_px = ctx->fb_stride_px != 0u
                                           ? ctx->fb_stride_px
                                           : ctx->fb_width,
                          .format = MPX_FB_PIX_ARGB8888};
    mpx_fb_renderer_set_video_position_ms(
        &ctx->fb_renderer,
        mpx_player_heard_ms(&ctx->media_ctx,
                            ctx->audio_out_ready
                                ? mpx_audio_lead_ms(&ctx->audio_ctx,
                                                    MPX_PS4_AUDIO_QUEUED_MS)
                                : 0u));
#if defined(MPX_PS4_TARGET)
    return ps4_draw(&ctx->fb_renderer, &target, list);
#else
    return mpx_fb_render_drawlist(&ctx->fb_renderer, &target, list);
#endif
  }
  return MPX_OK;
}

static MpxStatus ps4_end_frame(void *vctx) {
  MpxPs4Context *ctx = (MpxPs4Context *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if defined(MPX_PS4_TARGET)
  if (ctx->flip_arg % 64 == 0 && mpx_player_shows_film(&ctx->media_ctx)) {
    /* As a press would, once a second. The system darkens the picture without
     * one. */
    sceSystemServicePowerTick();
  }
  if (ctx->video_handle >= 0 && ctx->buffers_registered) {
    if (g_ps4_copies_due > 0) {
      memcpy(ctx->video_buffers[ctx->active_fb], g_ps4_pixels,
             sizeof(g_ps4_pixels));
      g_ps4_copies_due--;
    }
    ctx->flip_arg += 1;
    int64_t expected_arg = ctx->flip_arg;
    if (sceVideoOutSubmitFlip(ctx->video_handle, ctx->active_fb,
                              ORBIS_VIDEO_OUT_FLIP_VSYNC, expected_arg) < 0) {
      return MPX_ERR_IO;
    }
    for (int tries = 0; tries < 60; ++tries) {
      OrbisVideoOutFlipStatus status;
      memset(&status, 0, sizeof(status));
      if (sceVideoOutGetFlipStatus(ctx->video_handle, &status) < 0) {
        break;
      }
      if (status.flipArg >= expected_arg) {
        break;
      }
      if (ctx->flip_queue_ready) {
        OrbisKernelEvent ev;
        int32_t count = 0;
        OrbisKernelUseconds timeout = 50000u;
        if (sceKernelWaitEqueue((OrbisKernelEqueue)ctx->flip_queue, &ev, 1,
                                &count, &timeout) < 0) {
          break;
        }
      } else {
        (void)sceKernelUsleep(1000u);
      }
    }
    ctx->active_fb = (ctx->active_fb + 1) % MPX_PS4_FB_COUNT;
  }
#endif
  return MPX_OK;
}

static MpxStatus ps4_upload_tex(void *vctx, uint32_t id, uint16_t w, uint16_t h,
                                const uint8_t *px, size_t n) {
  MpxPs4Context *ctx = (MpxPs4Context *)vctx;
  return ctx != NULL ? mpx_fb_upload_texture(&ctx->fb_renderer, id, w, h, px, n)
                     : MPX_ERR_INVALID_ARG;
}

static MpxStatus ps4_destroy_tex(void *vctx, uint32_t id) {
  MpxPs4Context *ctx = (MpxPs4Context *)vctx;
  return ctx != NULL ? mpx_fb_destroy_texture(&ctx->fb_renderer, id)
                     : MPX_ERR_INVALID_ARG;
}

static MpxStatus ps4_input_poll(void *vctx, MpxInputState *out) {
  MpxPs4Context *ctx = (MpxPs4Context *)vctx;
  if (ctx == NULL || out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(out, 0, sizeof(*out));
#if defined(MPX_PS4_TARGET)
  if (ctx->pad_handle < 0 &&
      ctx->user_id != ORBIS_USER_SERVICE_USER_ID_INVALID) {
    ctx->pad_handle =
        scePadOpen(ctx->user_id, ORBIS_PAD_PORT_TYPE_STANDARD, 0, NULL);
  }
  if (ctx->pad_handle < 0) {
    ctx->prev_buttons = 0u;
    return MPX_OK;
  }
  OrbisPadData data;
  memset(&data, 0, sizeof(data));
  if (scePadReadState(ctx->pad_handle, &data) < 0 || !data.connected) {
    ctx->prev_buttons = 0u;
    return MPX_OK;
  }
  uint32_t held = ps4_map_buttons(&data);
  out->buttons_held = held;
  out->buttons_pressed = held & ~ctx->prev_buttons;
  out->stick_x = (int16_t)(((int)data.leftStick.x - 128) * 256);
  out->stick_y = (int16_t)(((int)data.leftStick.y - 128) * 256);
  ctx->prev_buttons = held;
  return MPX_OK;
#else
  return MPX_ERR_UNSUPPORTED;
#endif
}

MpxStatus mpx_ps4_hal_init(MpxPs4Context *ctx, MpxPlatformHal *out_hal) {
  if (ctx == NULL || out_hal == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(ctx, 0, sizeof(*ctx));
  memset(out_hal, 0, sizeof(*out_hal));
  ctx->fb_width = MPX_TIER2_LOGICAL_W;
  ctx->fb_height = MPX_TIER2_LOGICAL_H;
  ctx->video_handle = -1;
  ctx->user_id = -1;
  ctx->pad_handle = -1;
  ctx->audio_handle = -1;

  mpx_fb_renderer_init(&ctx->fb_renderer, g_ps4_tex_pool,
                       sizeof(g_ps4_tex_pool));

#if defined(MPX_PS4_TARGET)
  ps4_user_pad_audio_init(ctx);
  MpxStatus vst = ps4_video_init(ctx);
  if (vst != MPX_OK) {
    ps4_user_pad_audio_shutdown(ctx);
    return vst;
  }
#else
  ctx->fb_pixels = g_ps4_pixels;
  ctx->fb_stride_px = ctx->fb_width;
#endif

  ctx->network_ready = ps4_network_init();
  MpxStatus st = mpx_sock_net_init(&ctx->net_ctx, 5000u, &out_hal->net);
  if (st != MPX_OK) {
#if defined(MPX_PS4_TARGET)
    ps4_video_shutdown(ctx);
    ps4_user_pad_audio_shutdown(ctx);
#endif
    return st;
  }
#if defined(MPX_PS4_TARGET)
  ctx->net_ctx.random_bytes = ps4_random_bytes;
  ctx->net_ctx.resolve_ipv4 = ps4_resolve;
#endif
  st = mpx_pcm_ring_init(&ctx->audio_ctx, &out_hal->audio);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
#if defined(MPX_PS4_TARGET)
    ps4_video_shutdown(ctx);
    ps4_user_pad_audio_shutdown(ctx);
#endif
    return st;
  }
#if defined(MPX_PS4_TARGET)
  ps4_audio_start(ctx, &out_hal->audio);
  ps4_draw_start();
#endif
  st = ps4_storage_init(ctx, &out_hal->storage);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
#if defined(MPX_PS4_TARGET)
    ps4_video_shutdown(ctx);
    ps4_user_pad_audio_shutdown(ctx);
#endif
    return st;
  }
  st = mpx_player_init(&ctx->media_ctx, out_hal->net, &out_hal->audio,
                       g_ps4_media_buf.net_buf, sizeof(g_ps4_media_buf.net_buf),
                       &out_hal->media);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
#if defined(MPX_PS4_TARGET)
    ps4_video_shutdown(ctx);
    ps4_user_pad_audio_shutdown(ctx);
#endif
    return st;
  }
  ctx->media_ctx.stretches_sound = true; /* ps4_audio_main does. */
  ctx->media_hal = out_hal->media;
  ctx->audio_hal = out_hal->audio;

  out_hal->gfx.ctx = ctx;
  out_hal->gfx.begin_frame = ps4_begin_frame;
  out_hal->gfx.submit_drawlist = ps4_submit_drawlist;
  out_hal->gfx.end_frame = ps4_end_frame;
  out_hal->gfx.upload_texture = ps4_upload_tex;
  out_hal->gfx.destroy_texture = ps4_destroy_tex;

  out_hal->input.ctx = ctx;
  out_hal->input.poll = ps4_input_poll;

  ctx->initialized = true;
  return MPX_OK;
}

MpxStatus mpx_ps4_hal_attach_videodec(MpxPs4Context *ctx,
                                      MpxPs4VideodecHook hook) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->videodec_hook = hook;
  return MPX_OK;
}

MpxStatus mpx_ps4_hal_shutdown(MpxPs4Context *ctx) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  if (ctx->initialized) {
    if (ctx->media_hal.close != NULL &&
        ctx->media_ctx.state != MPX_PLAYER_IDLE) {
      (void)ctx->media_hal.close(ctx->media_hal.ctx);
    }
    if (ctx->audio_hal.close != NULL && ctx->audio_ctx.open) {
      (void)ctx->audio_hal.close(ctx->audio_hal.ctx);
    }
    mpx_sock_net_shutdown(&ctx->net_ctx);
#if defined(MPX_PS4_TARGET)
    ps4_video_shutdown(ctx);
    ps4_user_pad_audio_shutdown(ctx);
#endif
    ctx->initialized = false;
  }
  return MPX_OK;
}
