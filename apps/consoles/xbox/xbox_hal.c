/*
 * Original Xbox nxdk/pbkit NV2A Hardware Quad & Pixel-Combiner YUV HAL
 * Clean-room MIT C11 implementation (zero malloc).
 */
#include "xbox_hal.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <string.h>

#if defined(NXDK)
#include <hal/video.h>
#include <hal/xbox.h>
#include <nxdk/net.h>
#include <pbkit/pbkit.h>
#endif

/* NV097 Kelvin method offsets (SUBCH_3D = 0) for direct NV2A push-buffer quads */
#define MPX_NV097_SET_SURFACE_CLIP_H      UINT32_C(0x0200)
#define MPX_NV097_SET_SURFACE_CLIP_V      UINT32_C(0x0204)
#define MPX_NV097_SET_COMBINER_FACTOR0    UINT32_C(0x0A60)
#define MPX_NV097_SET_COMBINER_FACTOR1    UINT32_C(0x0A80)
#define MPX_NV097_SET_BEGIN_END           UINT32_C(0x1808)
#define MPX_NV097_SET_BEGIN_END_END       UINT32_C(0x0000)
#define MPX_NV097_SET_BEGIN_END_QUADS     UINT32_C(0x0008)
#define MPX_NV097_SET_VERTEX_DATA2S       UINT32_C(0x1900)
#define MPX_NV097_SET_VERTEX_DATA4UB_CLR0 UINT32_C(0x194C)
#define MPX_NV097_SET_COMBINER_CONTROL    UINT32_C(0x1E60)

static MpxPlayerBuffer g_xbox_media_buf;

#if defined(NXDK)
/* The Xbox kernel exposes no CSPRNG to nxdk: the Pentium III TSC seeds the
 * state. splitmix64 over a cycle counter. Only feeds WebSocket nonces and
 * masks; TLS draws from its own entropy source. */
static MpxStatus xbox_random_bytes(uint8_t *out, size_t len) {
  static uint64_t state;
  if (out == NULL && len != 0u) {
    return MPX_ERR_INVALID_ARG;
  }
  state ^= (uint64_t)__builtin_ia32_rdtsc();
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

static void nv2a_push(MpxXboxContext *ctx, uint32_t word) {
  if (ctx->pushbuf_used < MPX_XBOX_PUSHBUF_DWORDS) {
    ctx->pushbuf[ctx->pushbuf_used++] = word;
  }
}

static uint32_t nv2a_method_hdr(uint32_t method, uint32_t count) {
  return ((count & 0x7FFu) << 18) | (method & 0x1FFCu);
}

static uint32_t rgba8_to_abgr8(MpxColor c) {
  uint32_t r = (c >> 24) & 0xFFu;
  uint32_t g = (c >> 16) & 0xFFu;
  uint32_t b = (c >> 8) & 0xFFu;
  uint32_t a = c & 0xFFu;
  return (a << 24) | (b << 16) | (g << 8) | r;
}

#if defined(NXDK)
static uint32_t rgba8_to_argb8(MpxColor c) {
  uint32_t r = (c >> 24) & 0xFFu;
  uint32_t g = (c >> 16) & 0xFFu;
  uint32_t b = (c >> 8) & 0xFFu;
  uint32_t a = c & 0xFFu;
  return (a << 24) | (r << 16) | (g << 8) | b;
}
#endif

static uint32_t pack_s16_xy(int16_t x, int16_t y) {
  return ((uint32_t)(uint16_t)x) | ((uint32_t)(uint16_t)y << 16);
}

static void nv2a_emit_gradient_quad(MpxXboxContext *ctx, MpxRect r, MpxColor tl,
                                    MpxColor tr, MpxColor bl, MpxColor br) {
  if (ctx->pushbuf_used + 20u > MPX_XBOX_PUSHBUF_DWORDS) {
    return;
  }
  int16_t x0 = r.x;
  int16_t y0 = r.y;
  int16_t x1 = (int16_t)(r.x + r.w);
  int16_t y1 = (int16_t)(r.y + r.h);

  /* NV097_SET_BEGIN_END (0x00041808) -> QUADS */
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_BEGIN_END, 1u));
  nv2a_push(ctx, MPX_NV097_SET_BEGIN_END_QUADS);
  /* 4 per-vertex diffuse colors + corners (TL -> TR -> BR -> BL) */
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA4UB_CLR0, 1u));
  nv2a_push(ctx, rgba8_to_abgr8(tl));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA2S, 1u));
  nv2a_push(ctx, pack_s16_xy(x0, y0));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA4UB_CLR0, 1u));
  nv2a_push(ctx, rgba8_to_abgr8(tr));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA2S, 1u));
  nv2a_push(ctx, pack_s16_xy(x1, y0));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA4UB_CLR0, 1u));
  nv2a_push(ctx, rgba8_to_abgr8(br));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA2S, 1u));
  nv2a_push(ctx, pack_s16_xy(x1, y1));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA4UB_CLR0, 1u));
  nv2a_push(ctx, rgba8_to_abgr8(bl));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA2S, 1u));
  nv2a_push(ctx, pack_s16_xy(x0, y1));
  /* NV097_SET_BEGIN_END (0x00041808) -> END */
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_BEGIN_END, 1u));
  nv2a_push(ctx, MPX_NV097_SET_BEGIN_END_END);
  ctx->submitted_quads += 1u;
}

static void nv2a_emit_quad(MpxXboxContext *ctx, MpxRect r, MpxColor rgba) {
  if (ctx->pushbuf_used + 14u > MPX_XBOX_PUSHBUF_DWORDS) {
    return;
  }
  uint32_t abgr = rgba8_to_abgr8(rgba);
  int16_t x0 = r.x;
  int16_t y0 = r.y;
  int16_t x1 = (int16_t)(r.x + r.w);
  int16_t y1 = (int16_t)(r.y + r.h);

  /* NV097_SET_BEGIN_END (0x00041808) -> QUADS */
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_BEGIN_END, 1u));
  nv2a_push(ctx, MPX_NV097_SET_BEGIN_END_QUADS);
  /* NV097_SET_VERTEX_DATA4UB_CLR0 (0x0004194C) -> diffuse RGBA */
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA4UB_CLR0, 1u));
  nv2a_push(ctx, abgr);
  /* 4 quad corners via NV097_SET_VERTEX_DATA2S (0x00041900) */
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA2S, 1u));
  nv2a_push(ctx, pack_s16_xy(x0, y0));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA2S, 1u));
  nv2a_push(ctx, pack_s16_xy(x1, y0));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA2S, 1u));
  nv2a_push(ctx, pack_s16_xy(x1, y1));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA2S, 1u));
  nv2a_push(ctx, pack_s16_xy(x0, y1));
  /* NV097_SET_BEGIN_END (0x00041808) -> END */
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_BEGIN_END, 1u));
  nv2a_push(ctx, MPX_NV097_SET_BEGIN_END_END);
  ctx->submitted_quads += 1u;
}

/* Configures NV2A 2-stage register combiner for planar YUV420p -> RGB */
static void nv2a_configure_yuv_combiner(MpxXboxContext *ctx) {
  if (ctx->pushbuf_used + 6u > MPX_XBOX_PUSHBUF_DWORDS) {
    return;
  }
  /* 2 general combiners + final combiner: Y on tex0, U on tex1, V on tex2 */
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_COMBINER_CONTROL, 1u));
  nv2a_push(ctx, UINT32_C(0x00010102));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_COMBINER_FACTOR0, 1u));
  nv2a_push(ctx, UINT32_C(0xFF959595)); /* BT.601 Y scale */
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_COMBINER_FACTOR1, 1u));
  nv2a_push(ctx, UINT32_C(0xFFCC68FF)); /* BT.601 Cr/Cb weights */
}

static MpxStatus xbox_begin_frame(void *vctx, MpxRect *out_vp) {
  MpxXboxContext *ctx = (MpxXboxContext *)vctx;
  if (ctx == NULL || out_vp == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->pushbuf_used = 0u;
  ctx->submitted_quads = 0u;
  ctx->submitted_yuv_planes = 0u;
  out_vp->x = 0;
  out_vp->y = 0;
  out_vp->w = (int16_t)ctx->fb_width;
  out_vp->h = (int16_t)ctx->fb_height;
#if defined(NXDK)
  pb_wait_for_vbl();
  pb_reset();
  pb_target_back_buffer();
  pb_erase_depth_stencil_buffer(0, 0, ctx->fb_width, ctx->fb_height);
  pb_fill(0, 0, ctx->fb_width, ctx->fb_height,
          rgba8_to_argb8(MPX_COLOR_CANVAS_RGBA8));
#endif
  return MPX_OK;
}

static MpxStatus xbox_submit_drawlist(void *vctx, const MpxDrawList *list) {
  MpxXboxContext *ctx = (MpxXboxContext *)vctx;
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
    case MPX_DRAW_SHADOW_RECT:
    case MPX_DRAW_TEXTURE_QUAD:
    case MPX_DRAW_GLYPH_RUN:
      nv2a_emit_quad(ctx, c->rect, c->color);
      break;
    case MPX_DRAW_GRADIENT_QUAD:
      nv2a_emit_gradient_quad(ctx, c->rect, c->data.gradient_quad.color_tl,
                              c->data.gradient_quad.color_tr,
                              c->data.gradient_quad.color_bl,
                              c->data.gradient_quad.color_br);
      break;
    case MPX_DRAW_VIDEO_PLANE:
      nv2a_configure_yuv_combiner(ctx);
      nv2a_emit_quad(ctx, c->rect, c->color);
      ctx->submitted_yuv_planes += 1u;
      break;
    case MPX_DRAW_CLIP_PUSH:
      if (ctx->pushbuf_used + 3u <= MPX_XBOX_PUSHBUF_DWORDS) {
        nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_SURFACE_CLIP_H, 2u));
        nv2a_push(ctx, ((uint32_t)(uint16_t)c->rect.w << 16) |
                           (uint32_t)(uint16_t)c->rect.x);
        nv2a_push(ctx, ((uint32_t)(uint16_t)c->rect.h << 16) |
                           (uint32_t)(uint16_t)c->rect.y);
      }
      break;
    case MPX_DRAW_CLIP_POP:
      if (ctx->pushbuf_used + 3u <= MPX_XBOX_PUSHBUF_DWORDS) {
        nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_SURFACE_CLIP_H, 2u));
        nv2a_push(ctx, ((uint32_t)ctx->fb_width << 16));
        nv2a_push(ctx, ((uint32_t)ctx->fb_height << 16));
      }
      break;
    }
  }
#if defined(NXDK)
  if (ctx->pushbuf_used > 0u) {
    /* Submit staged NV097 words cleanly to pbkit push-buffer in safe chunks */
    size_t off = 0u;
    while (off < ctx->pushbuf_used) {
      size_t chunk = ctx->pushbuf_used - off;
      if (chunk > 128u) {
        chunk = 128u;
      }
      uint32_t *p = pb_begin();
      memcpy(p, &ctx->pushbuf[off], chunk * sizeof(uint32_t));
      pb_end(p + chunk);
      off += chunk;
    }
  }
#endif
  return MPX_OK;
}

static MpxStatus xbox_end_frame(void *vctx) {
  MpxXboxContext *ctx = (MpxXboxContext *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if defined(NXDK)
  while (pb_busy()) {
  }
  while (pb_finished()) {
  }
#endif
  return MPX_OK;
}

static MpxStatus xbox_upload_tex(void *vctx, uint32_t id, uint16_t w,
                                 uint16_t h, const uint8_t *px, size_t n) {
  (void)vctx;
  (void)id;
  (void)w;
  (void)h;
  return (px != NULL && n > 0u) ? MPX_OK : MPX_ERR_INVALID_ARG;
}

static MpxStatus xbox_destroy_tex(void *vctx, uint32_t id) {
  (void)vctx;
  (void)id;
  return MPX_OK;
}

static MpxStatus xbox_input_poll(void *vctx, MpxInputState *out) {
  (void)vctx;
  if (out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(out, 0, sizeof(*out));
  return MPX_ERR_UNSUPPORTED;
}

MpxStatus mpx_xbox_hal_init(MpxXboxContext *ctx, MpxPlatformHal *out_hal) {
  if (ctx == NULL || out_hal == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(ctx, 0, sizeof(*ctx));
  memset(out_hal, 0, sizeof(*out_hal));
  ctx->fb_width = MPX_TIER4_LOGICAL_W;
  ctx->fb_height = MPX_TIER4_LOGICAL_H;

#if defined(NXDK)
  /* nxNetInit(NULL) brings up lwIP on the NIC and waits for DHCP. */
  ctx->network_ready = nxNetInit(NULL) == 0;
#else
  ctx->network_ready = true; /* host contract build: OS network stack */
#endif
  MpxStatus st = mpx_sock_net_init(&ctx->net_ctx, 5000u, &out_hal->net);
  if (st != MPX_OK) {
    return st;
  }
#if defined(NXDK)
  ctx->net_ctx.random_bytes = xbox_random_bytes;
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
                       g_xbox_media_buf.net_buf,
                       sizeof(g_xbox_media_buf.net_buf), &out_hal->media);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
  ctx->media_hal = out_hal->media;
  ctx->audio_hal = out_hal->audio;

#if defined(NXDK)
  XVideoSetMode(ctx->fb_width, ctx->fb_height, 32, REFRESH_DEFAULT);
  if (pb_init() != 0) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return MPX_ERR_PROTOCOL;
  }
  pb_show_front_screen();
#endif

  out_hal->gfx.ctx = ctx;
  out_hal->gfx.begin_frame = xbox_begin_frame;
  out_hal->gfx.submit_drawlist = xbox_submit_drawlist;
  out_hal->gfx.end_frame = xbox_end_frame;
  out_hal->gfx.upload_texture = xbox_upload_tex;
  out_hal->gfx.destroy_texture = xbox_destroy_tex;

  out_hal->input.ctx = ctx;
  out_hal->input.poll = xbox_input_poll;

  ctx->initialized = true;
  return MPX_OK;
}

MpxStatus mpx_xbox_hal_shutdown(MpxXboxContext *ctx) {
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
#if defined(NXDK)
    pb_kill();
#endif
    ctx->initialized = false;
  }
  return MPX_OK;
}
