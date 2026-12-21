/*
 * PlayStation 3 PSL1GHT framebuffer, DualShock 3, and PCM output.
 * Clean-room MIT C11 implementation (zero malloc).
 */
#include "ps3_hal.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <string.h>

#if defined(MPX_PS3_SDK)
#include <audio/audio.h>
#include <errno.h>
#include <io/pad.h>
#include <net/net.h>
#include <rsx/rsx.h>
#include <sys/stat.h>
#include <sys/systime.h>
#include <sysutil/sysutil.h>
#include <sysutil/video.h>
#else
static uint32_t g_ps3_pixels[MPX_TIER2_LOGICAL_W * MPX_TIER2_LOGICAL_H];
#endif

static MpxPlayerBuffer g_ps3_media_buf;
static uint8_t g_ps3_textures[2u * 1024u * 1024u];

#if defined(MPX_PS3_SDK)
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
  ctx->fb_stride_px = pitch / (uint32_t)sizeof(uint32_t);
  ctx->tier = res.width >= MPX_TIER2_LOGICAL_W ? MPX_TIER_2 : MPX_TIER_3;
  ctx->cur_buf = 1;
  ctx->fb_pixels = ctx->buffers[ctx->cur_buf];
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

static void ps3_audio_drain(MpxPs3Context *ctx) {
  if (!ctx->audio_ready || !ctx->audio_read_index || !ctx->audio_samples) {
    return;
  }
  /* The 48 kHz port consumes 256 frames per block, usually 3-4 blocks
   * between flips. Keep partial blocks so 800-frame submissions join up. */
  const uint32_t read = (uint32_t)*ctx->audio_read_index % AUDIO_BLOCK_8;
  uint32_t elapsed =
      (read + AUDIO_BLOCK_8 - ctx->audio_last_block) % AUDIO_BLOCK_8;
  ctx->audio_last_block = read;
  uint32_t consumed = elapsed * AUDIO_BLOCK_SAMPLES;
  uint32_t queued = ctx->audio_queued_frames;
  queued = queued > consumed ? queued - consumed : 0;
  /* Never write into the block being played. */
  if (queued < AUDIO_BLOCK_SAMPLES) {
    queued = AUDIO_BLOCK_SAMPLES;
  }
  int16_t pcm[AUDIO_BLOCK_SAMPLES * AUDIO_PORT_2CH];
  while (queued < AUDIO_BLOCK_8 * AUDIO_BLOCK_SAMPLES) {
    uint32_t block = (read + queued / AUDIO_BLOCK_SAMPLES) % AUDIO_BLOCK_8;
    uint32_t start = queued % AUDIO_BLOCK_SAMPLES;
    size_t available = AUDIO_BLOCK_SAMPLES - start;
    size_t frames = mpx_pcm_ring_pop(&ctx->audio_ctx, pcm, available);
    if (!frames) {
      break;
    }
    float *dst = ctx->audio_samples + (block * AUDIO_BLOCK_SAMPLES + start) * 2;
    for (size_t i = 0; i < frames; ++i) {
      size_t src = i * ctx->audio_ctx.channels;
      dst[2 * i] = pcm[src] / 32768.0f;
      dst[2 * i + 1] = pcm[src + ctx->audio_ctx.channels - 1] / 32768.0f;
    }
    queued += frames;
    if (frames < available) {
      memset(dst + frames * 2, 0, (available - frames) * 2 * sizeof(float));
      break;
    }
  }
  ctx->audio_queued_frames = queued;
}

/* PSL1GHT exposes no stable CSPRNG wrapper: the Cell PPU timebase seeds the
 * state. splitmix64 over a cycle counter. Only feeds WebSocket nonces and
 * masks; TLS draws from its own entropy source. */
static MpxStatus ps3_random_bytes(uint8_t *out, size_t len) {
  static uint64_t state;
  if (out == NULL && len != 0u) {
    return MPX_ERR_INVALID_ARG;
  }
  state ^= (uint64_t)__builtin_ppc_get_timebase();
  while (len > 0u) {
    uint64_t z = (state += UINT64_C(0x9E3779B97F4A7C15));
    z = (z ^ (z >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94D049BB133111EB);
    z ^= z >> 31;
    size_t n = len < sizeof(z) ? len : sizeof(z);
    memcpy(out, &z, n);
    out += n;
    len -= n;
  }
  return MPX_OK;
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
#if defined(MPX_PS3_SDK)
  /* PPU stores bypass the RSX command queue and its wait-flip command. */
  MpxStatus wait = ps3_wait_flip(ctx);
  if (wait != MPX_OK) {
    return wait;
  }
#endif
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
  mpx_fb_renderer_set_video_position_ms(&ctx->fb_renderer,
                                        ctx->media_ctx.position_ms);
  return mpx_fb_render_drawlist(&ctx->fb_renderer, &target, list);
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
  gcmResetFlipStatus();
  if (gcmSetFlip(ctx->rsx_ctx, ctx->cur_buf) != 0) {
    return MPX_ERR_IO;
  }
  rsxFlushBuffer(ctx->rsx_ctx);
  gcmSetWaitFlip(ctx->rsx_ctx);
  ctx->flip_pending = true;
  ctx->cur_buf ^= 1u;
  ctx->fb_pixels = ctx->buffers[ctx->cur_buf];
  ps3_audio_drain(ctx);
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
      (data.BTN_START || data.BTN_TRIANGLE ? MPX_BTN_PLAY_PAUSE : 0u) |
      (data.BTN_SELECT || data.BTN_SQUARE ? MPX_BTN_MENU : 0u) |
      (data.BTN_L1 ? MPX_BTN_L1 : 0u) | (data.BTN_R1 ? MPX_BTN_R1 : 0u);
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
  ctx->audio_ready = (ps3_audio_init(ctx) == MPX_OK);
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
    if (ctx->audio_ready) {
      audioPortStop(ctx->audio_port);
      audioPortClose(ctx->audio_port);
      audioQuit();
      ctx->audio_ready = false;
    }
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
