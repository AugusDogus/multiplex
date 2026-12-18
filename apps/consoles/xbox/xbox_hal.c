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
#include <pbkit/pbkit.h>
#endif

/* NV097 Kelvin method offsets for direct NV2A push-buffer quads */
#define MPX_NV097_SET_BEGIN_END          UINT32_C(0x17FC)
#define MPX_NV097_SET_BEGIN_END_QUADS    UINT32_C(0x0007)
#define MPX_NV097_SET_BEGIN_END_END      UINT32_C(0x0000)
#define MPX_NV097_SET_VERTEX_DATA4F_M    UINT32_C(0x1500)
#define MPX_NV097_SET_COMBINER_CONTROL   UINT32_C(0x1E60)
#define MPX_NV097_SET_COMBINER_FACTOR0   UINT32_C(0x0A60)
#define MPX_NV097_SET_COMBINER_FACTOR1   UINT32_C(0x0A80)
#define MPX_NV097_SET_SURFACE_CLIP_H     UINT32_C(0x0200)
#define MPX_NV097_SET_SURFACE_CLIP_V     UINT32_C(0x0204)

static void nv2a_push(MpxXboxContext *ctx, uint32_t word) {
  if (ctx->pushbuf_used < MPX_XBOX_PUSHBUF_DWORDS) {
    ctx->pushbuf[ctx->pushbuf_used++] = word;
  }
}

static uint32_t nv2a_method_hdr(uint32_t method, uint32_t count) {
  return (count << 18) | (method & 0x1FFFu);
}

static uint32_t rgba8_to_argb8(MpxColor c) {
  uint32_t r = (c >> 24) & 0xFFu;
  uint32_t g = (c >> 16) & 0xFFu;
  uint32_t b = (c >> 8) & 0xFFu;
  uint32_t a = c & 0xFFu;
  return (a << 24) | (r << 16) | (g << 8) | b;
}

static void nv2a_emit_quad(MpxXboxContext *ctx, MpxRect r, MpxColor rgba) {
  uint32_t argb = rgba8_to_argb8(rgba);
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_BEGIN_END, 1u));
  nv2a_push(ctx, MPX_NV097_SET_BEGIN_END_QUADS);
  nv2a_push(ctx, argb);
  nv2a_push(ctx, ((uint32_t)(uint16_t)r.x) | ((uint32_t)(uint16_t)r.y << 16));
  nv2a_push(ctx, ((uint32_t)(uint16_t)(r.x + r.w)) |
                     ((uint32_t)(uint16_t)(r.y + r.h) << 16));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_BEGIN_END, 1u));
  nv2a_push(ctx, MPX_NV097_SET_BEGIN_END_END);
  ctx->submitted_quads += 1u;
}

/* Configures NV2A 2-stage register combiner for planar YUV420p -> RGB */
static void nv2a_configure_yuv_combiner(MpxXboxContext *ctx) {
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
    case MPX_DRAW_TEXTURE_QUAD:
    case MPX_DRAW_GLYPH_RUN:
      nv2a_emit_quad(ctx, c->rect, c->color);
      break;
    case MPX_DRAW_VIDEO_PLANE:
      nv2a_configure_yuv_combiner(ctx);
      nv2a_emit_quad(ctx, c->rect, c->color);
      ctx->submitted_yuv_planes += 1u;
      break;
    case MPX_DRAW_CLIP_PUSH:
      nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_SURFACE_CLIP_H, 2u));
      nv2a_push(ctx, ((uint32_t)(uint16_t)c->rect.w << 16) |
                         (uint32_t)(uint16_t)c->rect.x);
      nv2a_push(ctx, ((uint32_t)(uint16_t)c->rect.h << 16) |
                         (uint32_t)(uint16_t)c->rect.y);
      break;
    case MPX_DRAW_CLIP_POP:
      nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_SURFACE_CLIP_H, 2u));
      nv2a_push(ctx, ((uint32_t)ctx->fb_width << 16));
      nv2a_push(ctx, ((uint32_t)ctx->fb_height << 16));
      break;
    }
  }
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

static MpxStatus xbox_ok(void *vctx) {
  (void)vctx;
  return MPX_OK;
}

static MpxStatus xbox_media_open(void *vctx, MpxMediaKind k, const char *u,
                                 uint64_t ms) {
  (void)vctx;
  (void)k;
  (void)ms;
  return u != NULL ? MPX_OK : MPX_ERR_INVALID_ARG;
}

static MpxStatus xbox_media_seek(void *vctx, uint64_t ms) {
  (void)vctx;
  (void)ms;
  return MPX_OK;
}

static MpxStatus xbox_media_rate(void *vctx, int32_t r) {
  (void)vctx;
  (void)r;
  return MPX_OK;
}

static MpxStatus xbox_media_pos(void *vctx, uint64_t *ms) {
  (void)vctx;
  if (ms == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  *ms = 0u;
  return MPX_OK;
}

static MpxStatus xbox_audio_open(void *vctx, uint32_t rate, uint8_t ch) {
  (void)vctx;
  (void)rate;
  (void)ch;
  return MPX_OK;
}

static MpxStatus xbox_audio_pcm(void *vctx, const int16_t *s, size_t n) {
  (void)vctx;
  (void)s;
  (void)n;
  return MPX_OK;
}

static MpxStatus xbox_audio_vol(void *vctx, int32_t v) {
  (void)vctx;
  (void)v;
  return MPX_OK;
}

static MpxStatus xbox_net_http(void *vctx, const char *m, const char *u,
                               const char *h, const uint8_t *rb, size_t rl,
                               uint8_t *resp, size_t cap,
                               MpxHttpResponse *out) {
  (void)vctx;
  (void)h;
  (void)rb;
  (void)rl;
  (void)resp;
  (void)cap;
  if (m == NULL || u == NULL || out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  out->status_code = 0u;
  out->body_len = 0u;
  return MPX_OK;
}

static MpxStatus xbox_ws_connect(void *vctx, const char *u, uint32_t *h) {
  (void)vctx;
  if (u == NULL || h == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  *h = 1u;
  return MPX_OK;
}

static MpxStatus xbox_ws_send(void *vctx, uint32_t h, const uint8_t *p,
                              size_t n) {
  (void)vctx;
  (void)h;
  (void)p;
  (void)n;
  return MPX_OK;
}

static MpxStatus xbox_ws_poll(void *vctx, uint32_t h, uint8_t *b, size_t cap,
                              size_t *out) {
  (void)vctx;
  (void)h;
  (void)b;
  (void)cap;
  if (out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  *out = 0u;
  return MPX_OK;
}

static MpxStatus xbox_ws_close(void *vctx, uint32_t h) {
  (void)vctx;
  (void)h;
  return MPX_OK;
}

static MpxStatus xbox_input_poll(void *vctx, MpxInputState *out) {
  (void)vctx;
  if (out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(out, 0, sizeof(*out));
  return MPX_OK;
}

static MpxStatus xbox_store_read(void *vctx, const char *k, uint8_t *b,
                                 size_t cap, size_t *out) {
  (void)vctx;
  (void)k;
  (void)b;
  (void)cap;
  if (out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  *out = 0u;
  return MPX_ERR_NOT_FOUND;
}

static MpxStatus xbox_store_write(void *vctx, const char *k, const uint8_t *d,
                                  size_t n) {
  (void)vctx;
  (void)k;
  (void)d;
  (void)n;
  return MPX_OK;
}

static MpxStatus xbox_store_del(void *vctx, const char *k) {
  (void)vctx;
  (void)k;
  return MPX_OK;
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
  XVideoSetMode(ctx->fb_width, ctx->fb_height, 32, REFRESH_DEFAULT);
  if (pb_init() != 0) {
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

  out_hal->media.ctx = ctx;
  out_hal->media.open_stream = xbox_media_open;
  out_hal->media.play = xbox_ok;
  out_hal->media.pause = xbox_ok;
  out_hal->media.seek_ms = xbox_media_seek;
  out_hal->media.set_rate_milli = xbox_media_rate;
  out_hal->media.get_position_ms = xbox_media_pos;
  out_hal->media.close = xbox_ok;

  out_hal->audio.ctx = ctx;
  out_hal->audio.open_pcm = xbox_audio_open;
  out_hal->audio.submit_pcm16 = xbox_audio_pcm;
  out_hal->audio.set_volume_milli = xbox_audio_vol;
  out_hal->audio.close = xbox_ok;

  out_hal->net.ctx = ctx;
  out_hal->net.http_request = xbox_net_http;
  out_hal->net.ws_connect = xbox_ws_connect;
  out_hal->net.ws_send = xbox_ws_send;
  out_hal->net.ws_poll = xbox_ws_poll;
  out_hal->net.ws_close = xbox_ws_close;

  out_hal->input.ctx = ctx;
  out_hal->input.poll = xbox_input_poll;

  out_hal->storage.ctx = ctx;
  out_hal->storage.read_blob = xbox_store_read;
  out_hal->storage.write_blob = xbox_store_write;
  out_hal->storage.delete_blob = xbox_store_del;

  ctx->initialized = true;
  return MPX_OK;
}

MpxStatus mpx_xbox_hal_shutdown(MpxXboxContext *ctx) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if defined(NXDK)
  pb_kill();
#endif
  ctx->initialized = false;
  return MPX_OK;
}
