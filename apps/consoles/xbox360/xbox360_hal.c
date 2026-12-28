/*
 * Xbox 360 libxenon + Xenos HAL
 * Clean-room MIT C11 implementation (zero malloc).
 *
 * Every frame renders through mpx_fb_render into a static linear ARGB8888
 * buffer. On __XENON__ end_frame swizzles it into the tiled Xenos scanout
 * surface (Xe_GetFramebufferSurface + Xe_Surface_LockRect/Unlock + Xe_Sync),
 * input comes from the USB/wireless 360 controller, and audio drains the PCM
 * ring into xenon_sound. MPX_HOST_CONTRACT_CHECK keeps the pure software path
 * (input reports MPX_ERR_UNSUPPORTED).
 */
#include "xbox360_hal.h"
#include "../shared/mpx_console_audio.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <string.h>

#if defined(__XENON__) && !defined(MPX_HOST_CONTRACT_CHECK)
#define MPX_X360_TARGET 1
#include <input/input.h>
#include <network/network.h>
#include <usb/usbmain.h>
#include <xenon_sound/sound.h>
#include <xenos/edram.h>
#include <xenos/xe.h>
#include <xenos/xenos.h>
#endif

static MpxPlayerBuffer g_xbox360_media_buf;
static uint32_t g_x360_fb[MPX_XBOX360_FB_MAX_W * MPX_XBOX360_FB_MAX_H];
static uint8_t g_x360_tex_pool[MPX_XBOX360_TEX_POOL_BYTES];

#if defined(__XENON__)
/* libxenon has no CSPRNG API: the Xenon PPU timebase seeds the state.
 * splitmix64 over a cycle counter. Only feeds WebSocket nonces and masks;
 * TLS draws from its own entropy source. */
static MpxStatus x360_random_bytes(uint8_t *out, size_t len) {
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

/* ============================================================================
 * libxenon target layer: Xenos scanout, controller, xenon_sound.
 * ============================================================================ */
#if defined(MPX_X360_TARGET)

enum {
  X360_SOUND_LOW_WATER_BYTES = 16384,
  X360_SOUND_CHUNK_FRAMES = 2048,
  X360_SOUND_CHUNK_BYTES = X360_SOUND_CHUNK_FRAMES * 2 * (int)sizeof(int16_t),
  X360_TRIGGER_PRESSED = 128,
  X360_STICK_NAV = 16384
};

static struct XenosDevice g_x360_xe_dev;
static struct XenosDevice *g_x360_xe;
static struct XenosSurface *g_x360_scanout;
static int16_t g_x360_pcm[X360_SOUND_CHUNK_FRAMES * 2];

/* Xenos scanout is tiled in 32x32 pixel blocks; this is the libxenon
 * console.c addressing for a 32bpp front buffer. */
static inline uint32_t x360_tiled_index(uint32_t x, uint32_t y,
                                        uint32_t pitch_px) {
  return (((y >> 5) * 32u * pitch_px + ((x >> 5) << 10) + (x & 3u) +
           ((y & 1u) << 2) + (((x & 31u) >> 2) << 3) +
           (((y & 31u) >> 1) << 6)) ^
          ((y & 8u) << 2));
}

static void x360_target_init_video(MpxXbox360Context *ctx) {
  g_x360_xe = &g_x360_xe_dev;
  Xe_Init(g_x360_xe);
  g_x360_scanout = Xe_GetFramebufferSurface(g_x360_xe);
  if (g_x360_scanout == NULL) {
    return; /* keep the logical-size target; present becomes a no-op */
  }
  uint32_t w = (uint32_t)g_x360_scanout->width;
  uint32_t h = (uint32_t)g_x360_scanout->height;
  /* Render at scanout resolution (480p..1080p); the DrawList is scaled from
   * the Tier 3 logical viewport by mpx_fb_render. */
  ctx->fb_render_w = (w > 0u && w <= MPX_XBOX360_FB_MAX_W) ? w : ctx->fb_width;
  ctx->fb_render_h = (h > 0u && h <= MPX_XBOX360_FB_MAX_H) ? h : ctx->fb_height;
  ctx->fb_stride_px = ctx->fb_render_w;
}

/* Linear big-endian A,R,G,B words -> tiled scanout. The Xenos front buffer
 * stores little-endian 8888 (bytes B,G,R,X), so each word is byte-swapped. */
static void x360_target_present(const MpxXbox360Context *ctx) {
  if (g_x360_scanout == NULL) {
    return;
  }
  uint32_t *dst = (uint32_t *)Xe_Surface_LockRect(g_x360_xe, g_x360_scanout, 0,
                                                  0, 0, 0, XE_LOCK_WRITE);
  if (dst == NULL) {
    return;
  }
  uint32_t pitch_px = ((uint32_t)g_x360_scanout->width + 31u) & ~31u;
  uint32_t w = ctx->fb_render_w;
  uint32_t h = ctx->fb_render_h;
  for (uint32_t y = 0u; y < h; ++y) {
    const uint32_t *row = &ctx->fb_pixels[(size_t)y * ctx->fb_stride_px];
    for (uint32_t x = 0u; x < w; ++x) {
      dst[x360_tiled_index(x, y, pitch_px)] = __builtin_bswap32(row[x]);
    }
  }
  Xe_Surface_Unlock(g_x360_xe, g_x360_scanout);
  Xe_Sync(g_x360_xe);
}

/* The AC97-style audio DMA consumes little-endian S16 stereo at 48 kHz. */
static void x360_target_drain_audio(MpxXbox360Context *ctx) {
  if (!ctx->sound_ready || !ctx->audio_ctx.open ||
      ctx->audio_ctx.channels != 2u) {
    return;
  }
  /* Counted: a device that takes nothing never reaches the low-water mark. */
  for (int given = 0; given < X360_SOUND_LOW_WATER_BYTES &&
                      xenon_sound_get_unplayed() < X360_SOUND_LOW_WATER_BYTES;
       given += X360_SOUND_CHUNK_BYTES) {
    const size_t frames = X360_SOUND_CHUNK_FRAMES;
    if (mpx_audio_next_grain(&ctx->audio_ctx, g_x360_pcm, frames) == 0u &&
        xenon_sound_get_unplayed() == 0) {
      return; /* Do not start with silence, which would only add delay. */
    }
    for (size_t i = 0u; i < frames * 2u; ++i) {
      g_x360_pcm[i] = (int16_t)__builtin_bswap16((uint16_t)g_x360_pcm[i]);
    }
    xenon_sound_submit(g_x360_pcm, X360_SOUND_CHUNK_BYTES);
  }
}

static uint32_t x360_controller_buttons(const struct controller_data_s *c) {
  uint32_t out = 0u;
  out |= c->up ? MPX_BTN_UP : 0u;
  out |= c->down ? MPX_BTN_DOWN : 0u;
  out |= c->left ? MPX_BTN_LEFT : 0u;
  out |= c->right ? MPX_BTN_RIGHT : 0u;
  out |= c->a ? MPX_BTN_ACCEPT : 0u;
  out |= c->b ? MPX_BTN_BACK : 0u;
  out |= (c->start || c->x) ? MPX_BTN_PLAY_PAUSE : 0u;
  out |= (c->back || c->y) ? MPX_BTN_MENU : 0u;
  out |= c->lb ? MPX_BTN_L1 : 0u;
  out |= c->rb ? MPX_BTN_R1 : 0u;
  out |= c->lt > X360_TRIGGER_PRESSED ? MPX_BTN_L2 : 0u;
  out |= c->rt > X360_TRIGGER_PRESSED ? MPX_BTN_R2 : 0u;
  /* The app navigates by buttons only, so a deflected stick acts as a D-pad. */
  if (c->s1_y > X360_STICK_NAV) {
    out |= MPX_BTN_UP;
  } else if (c->s1_y < -X360_STICK_NAV) {
    out |= MPX_BTN_DOWN;
  }
  if (c->s1_x > X360_STICK_NAV) {
    out |= MPX_BTN_RIGHT;
  } else if (c->s1_x < -X360_STICK_NAV) {
    out |= MPX_BTN_LEFT;
  }
  return out;
}

#endif /* MPX_X360_TARGET */

/* ============================================================================
 * MpxGfxHal / MpxInputHal
 * ============================================================================ */

static void xe_push_quad(MpxXbox360Context *ctx, MpxRect r, MpxColor rgba) {
  if (ctx->submitted_quads >= MPX_XBOX360_MAX_QUADS) {
    return;
  }
  size_t base = (size_t)ctx->submitted_quads * 4u;
  float x0 = (float)r.x;
  float y0 = (float)r.y;
  float x1 = (float)(r.x + r.w);
  float y1 = (float)(r.y + r.h);

  ctx->vbuf[base + 0u] = (MpxXbox360Vertex){x0, y0, rgba, 0.0f, 0.0f};
  ctx->vbuf[base + 1u] = (MpxXbox360Vertex){x1, y0, rgba, 1.0f, 0.0f};
  ctx->vbuf[base + 2u] = (MpxXbox360Vertex){x1, y1, rgba, 1.0f, 1.0f};
  ctx->vbuf[base + 3u] = (MpxXbox360Vertex){x0, y1, rgba, 0.0f, 1.0f};
  ctx->submitted_quads += 1u;
}

static MpxStatus x360_begin_frame(void *vctx, MpxRect *out_vp) {
  MpxXbox360Context *ctx = (MpxXbox360Context *)vctx;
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

static MpxStatus x360_submit_drawlist(void *vctx, const MpxDrawList *list) {
  MpxXbox360Context *ctx = (MpxXbox360Context *)vctx;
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
      xe_push_quad(ctx, c->rect, c->color);
      break;
    case MPX_DRAW_VIDEO_PLANE:
      xe_push_quad(ctx, c->rect, c->color);
      ctx->submitted_video_planes += 1u;
      break;
    case MPX_DRAW_CLIP_PUSH:
    case MPX_DRAW_CLIP_POP:
      break;
    }
  }
  MpxFbTarget target = {ctx->fb_pixels,      ctx->fb_render_w,
                        ctx->fb_render_h,    ctx->fb_stride_px,
                        MPX_FB_PIX_ARGB8888, false};
  return mpx_bands_draw_alone(&ctx->bands, &ctx->fb_renderer, &target, list);
}

static MpxStatus x360_end_frame(void *vctx) {
  MpxXbox360Context *ctx = (MpxXbox360Context *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if defined(MPX_X360_TARGET)
  x360_target_present(ctx);
  x360_target_drain_audio(ctx);
  /* lwIP only runs when polled, and waiting for a socket polls it too. */
  network_poll();
#endif
  return MPX_OK;
}

static MpxStatus x360_upload_tex(void *vctx, uint32_t id, uint16_t w,
                                 uint16_t h, const uint8_t *px, size_t n) {
  MpxXbox360Context *ctx = (MpxXbox360Context *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  return mpx_fb_upload_texture(&ctx->fb_renderer, id, w, h, px, n);
}

static MpxStatus x360_destroy_tex(void *vctx, uint32_t id) {
  MpxXbox360Context *ctx = (MpxXbox360Context *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  return mpx_fb_destroy_texture(&ctx->fb_renderer, id);
}

static MpxStatus x360_input_poll(void *vctx, MpxInputState *out) {
  MpxXbox360Context *ctx = (MpxXbox360Context *)vctx;
  if (ctx == NULL || out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(out, 0, sizeof(*out));
#if defined(MPX_X360_TARGET)
  struct controller_data_s pad;
  memset(&pad, 0, sizeof(pad));
  usb_do_poll();
  (void)get_controller_data(&pad, 0);
  uint32_t held = x360_controller_buttons(&pad);
  out->stick_x = pad.s1_x;
  out->stick_y = pad.s1_y; /* positive = up */
  out->buttons_held = held;
  out->buttons_pressed = held & ~ctx->input_prev_buttons;
  ctx->input_prev_buttons = held;
  return MPX_OK;
#else
  return MPX_ERR_UNSUPPORTED;
#endif
}

MpxStatus mpx_xbox360_hal_init(MpxXbox360Context *ctx, MpxPlatformHal *out_hal) {
  if (ctx == NULL || out_hal == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(ctx, 0, sizeof(*ctx));
  memset(out_hal, 0, sizeof(*out_hal));
  ctx->fb_width = MPX_TIER3_LOGICAL_W;
  ctx->fb_height = MPX_TIER3_LOGICAL_H;
  mpx_fb_renderer_init(&ctx->fb_renderer, g_x360_tex_pool,
                       sizeof(g_x360_tex_pool));
  ctx->fb_pixels = g_x360_fb;
  ctx->fb_render_w = ctx->fb_width;
  ctx->fb_render_h = ctx->fb_height;
  ctx->fb_stride_px = ctx->fb_width;

#if defined(__XENON__)
  xenos_init(VIDEO_MODE_AUTO);
#if defined(MPX_X360_TARGET)
  x360_target_init_video(ctx);
  usb_init();
  usb_do_poll();
  xenon_sound_init();
  ctx->sound_ready = true;
#endif
  /* Waits up to 15 s for DHCP, then settles for a made-up address. */
  ctx->network_ready = network_init() == NETWORK_INIT_SUCCESS;
#else
  ctx->network_ready = true; /* host contract build: OS network stack */
#endif

  MpxStatus st = mpx_sock_net_init(&ctx->net_ctx, 5000u, &out_hal->net);
  if (st != MPX_OK) {
    return st;
  }
#if defined(__XENON__)
  ctx->net_ctx.random_bytes = x360_random_bytes;
#endif
  st = mpx_pcm_ring_init(&ctx->audio_ctx, &out_hal->audio);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
  st = mpx_kv_storage_init_ram(&ctx->storage_ctx, &out_hal->storage);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
  st = mpx_player_init(&ctx->media_ctx, out_hal->net, &out_hal->audio,
                       g_xbox360_media_buf.net_buf,
                       sizeof(g_xbox360_media_buf.net_buf), &out_hal->media);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
  ctx->media_ctx.stretches_sound = true; /* x360_target_drain_audio does. */
  ctx->media_hal = out_hal->media;
  ctx->audio_hal = out_hal->audio;

  out_hal->gfx.ctx = ctx;
  out_hal->gfx.begin_frame = x360_begin_frame;
  out_hal->gfx.submit_drawlist = x360_submit_drawlist;
  out_hal->gfx.end_frame = x360_end_frame;
  out_hal->gfx.upload_texture = x360_upload_tex;
  out_hal->gfx.destroy_texture = x360_destroy_tex;

  out_hal->input.ctx = ctx;
  out_hal->input.poll = x360_input_poll;

  ctx->initialized = true;
  return MPX_OK;
}

MpxStatus mpx_xbox360_hal_shutdown(MpxXbox360Context *ctx) {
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
    ctx->initialized = false;
  }
  return MPX_OK;
}
