/*
 * PlayStation 2 Direct GS DMA/GIF Quad HAL + Hardware IPU MPEG-2 Hook
 * Clean-room MIT C11 implementation (zero malloc).
 */
#include "ps2_hal.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <string.h>

#if defined(_EE)
#include <dma.h>
#include <graph.h>
#include <gs_gp.h>
#include <gs_psm.h>
#include <kernel.h>
#include <libpad.h>
#endif

/* GS register addresses & GIF A+D tag helpers (EE Hardware Manual) */
#define MPX_GS_REG_PRIM    UINT64_C(0x00)
#define MPX_GS_REG_RGBAQ   UINT64_C(0x01)
#define MPX_GS_REG_XYZ2    UINT64_C(0x05)
#define MPX_GS_REG_SCISSOR UINT64_C(0x40)
#define MPX_GS_PRIM_SPRITE UINT64_C(0x06)

static bool ps2_gif_push(MpxPs2Context *ctx, uint64_t lo, uint64_t hi) {
  if (ctx->gif_qword_count >= MPX_PS2_GIF_QWORDS_MAX) {
    return false;
  }
  ctx->gif_buf[ctx->gif_qword_count].lo = lo;
  ctx->gif_buf[ctx->gif_qword_count].hi = hi;
  ctx->gif_qword_count += 1u;
  return true;
}

/* Encodes a GS 12.4 fixed-point vertex coordinate with standard 2048 offset */
static uint64_t ps2_gs_xyz2(int16_t x, int16_t y, uint32_t z) {
  uint64_t fx = (uint64_t)((2048 + (int32_t)x) << 4) & UINT64_C(0xFFFF);
  uint64_t fy = (uint64_t)((2048 + (int32_t)y) << 4) & UINT64_C(0xFFFF);
  return fx | (fy << 16) | ((uint64_t)z << 32);
}

static uint64_t ps2_gs_rgbaq(MpxColor rgba) {
  uint64_t r = (uint64_t)((rgba >> 24) & 0xFFu);
  uint64_t g = (uint64_t)((rgba >> 16) & 0xFFu);
  uint64_t b = (uint64_t)((rgba >> 8) & 0xFFu);
  /* GS alpha range is 0x00..0x80 (128 == opaque) */
  uint64_t a = (uint64_t)(((rgba & 0xFFu) + 1u) >> 1);
  return r | (g << 8) | (b << 16) | (a << 24) | (UINT64_C(0x3F800000) << 32);
}

static void ps2_push_giftag_ad(MpxPs2Context *ctx, uint16_t nloop) {
  /* Clear any prior EOP bit so only the final flushed GIFtag terminates DMA */
  if (ctx->has_giftag && ctx->last_giftag_idx < ctx->gif_qword_count) {
    ctx->gif_buf[ctx->last_giftag_idx].lo &= ~(UINT64_C(1) << 15);
  }
  ctx->last_giftag_idx = ctx->gif_qword_count;
  ctx->has_giftag = true;
  /* GIFTag: NLOOP=nloop, EOP=0 (set at flush), PRE=0, FLG=PACKED, NREG=1 (A+D) */
  uint64_t tag_lo = (uint64_t)nloop | (UINT64_C(1) << 60);
  uint64_t tag_hi = UINT64_C(0x0E);
  (void)ps2_gif_push(ctx, tag_lo, tag_hi);
}

static void ps2_emit_gs_sprite(MpxPs2Context *ctx, MpxRect r, MpxColor rgba,
                               uint8_t layer) {
  if (ctx->gif_qword_count + 5u > MPX_PS2_GIF_QWORDS_MAX) {
    return;
  }
  ps2_push_giftag_ad(ctx, 4u);
  (void)ps2_gif_push(ctx, MPX_GS_PRIM_SPRITE | (UINT64_C(1) << 6),
                     MPX_GS_REG_PRIM);
  (void)ps2_gif_push(ctx, ps2_gs_rgbaq(rgba), MPX_GS_REG_RGBAQ);
  (void)ps2_gif_push(ctx, ps2_gs_xyz2(r.x, r.y, (uint32_t)layer),
                     MPX_GS_REG_XYZ2);
  (void)ps2_gif_push(
      ctx,
      ps2_gs_xyz2((int16_t)(r.x + r.w), (int16_t)(r.y + r.h), (uint32_t)layer),
      MPX_GS_REG_XYZ2);
  ctx->submitted_sprites += 1u;
}

static void ps2_emit_gs_scissor(MpxPs2Context *ctx, uint64_t sc) {
  if (ctx->gif_qword_count + 2u > MPX_PS2_GIF_QWORDS_MAX) {
    return;
  }
  ps2_push_giftag_ad(ctx, 1u);
  (void)ps2_gif_push(ctx, sc, MPX_GS_REG_SCISSOR);
}

static MpxStatus ps2_begin_frame(void *vctx, MpxRect *out_vp) {
  MpxPs2Context *ctx = (MpxPs2Context *)vctx;
  if (ctx == NULL || out_vp == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->gif_qword_count = 0u;
  ctx->last_giftag_idx = 0u;
  ctx->has_giftag = false;
  ctx->submitted_sprites = 0u;
  out_vp->x = 0;
  out_vp->y = 0;
  out_vp->w = (int16_t)ctx->fb_width;
  out_vp->h = (int16_t)ctx->fb_height;
  return MPX_OK;
}

static MpxStatus ps2_submit_drawlist(void *vctx, const MpxDrawList *list) {
  MpxPs2Context *ctx = (MpxPs2Context *)vctx;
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
      ps2_emit_gs_sprite(ctx, c->rect, c->color, c->layer);
      break;
    case MPX_DRAW_VIDEO_PLANE:
      if (ctx->ipu_hook.present_csc_frame != NULL) {
        (void)ctx->ipu_hook.present_csc_frame(ctx->ipu_hook.ctx, c->rect);
      } else {
        ps2_emit_gs_sprite(ctx, c->rect, c->color, c->layer);
      }
      ctx->ipu_frames_presented += 1u;
      break;
    case MPX_DRAW_CLIP_PUSH: {
      uint64_t sc = (uint64_t)c->rect.x |
                    ((uint64_t)(c->rect.x + c->rect.w - 1) << 16) |
                    ((uint64_t)c->rect.y << 32) |
                    ((uint64_t)(c->rect.y + c->rect.h - 1) << 48);
      ps2_emit_gs_scissor(ctx, sc);
      break;
    }
    case MPX_DRAW_CLIP_POP: {
      uint64_t sc = ((uint64_t)(ctx->fb_width - 1u) << 16) |
                    ((uint64_t)(ctx->fb_height - 1u) << 48);
      ps2_emit_gs_scissor(ctx, sc);
      break;
    }
    }
  }

  /* Mark EOP=1 ONLY on the final GIFtag at flush time */
  if (ctx->has_giftag && ctx->last_giftag_idx < ctx->gif_qword_count) {
    ctx->gif_buf[ctx->last_giftag_idx].lo |= (UINT64_C(1) << 15);
  }

#if defined(_EE)
  if (ctx->gif_qword_count > 0u) {
    FlushCache(0);
    dma_channel_send_normal(DMA_CHANNEL_GIF, ctx->gif_buf,
                            (int)ctx->gif_qword_count, 0, 0);
    dma_wait_fast();
  }
#endif
  return MPX_OK;
}

static MpxStatus ps2_end_frame(void *vctx) {
  MpxPs2Context *ctx = (MpxPs2Context *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if defined(_EE)
  graph_wait_vsync();
#endif
  return MPX_OK;
}

static MpxStatus ps2_upload_tex(void *vctx, uint32_t id, uint16_t w, uint16_t h,
                                const uint8_t *px, size_t n) {
  (void)vctx;
  (void)id;
  (void)w;
  (void)h;
  return (px != NULL && n > 0u) ? MPX_OK : MPX_ERR_INVALID_ARG;
}

static MpxStatus ps2_destroy_tex(void *vctx, uint32_t id) {
  (void)vctx;
  (void)id;
  return MPX_OK;
}

static MpxStatus ps2_input_poll(void *vctx, MpxInputState *out) {
  (void)vctx;
  if (out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(out, 0, sizeof(*out));
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps2_unsupported(void *vctx) {
  (void)vctx;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps2_media_open(void *vctx, MpxMediaKind k, const char *url,
                                uint64_t ms) {
  (void)vctx;
  (void)k;
  (void)ms;
  if (url == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps2_media_seek(void *vctx, uint64_t ms) {
  (void)vctx;
  (void)ms;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps2_media_rate(void *vctx, int32_t r) {
  (void)vctx;
  (void)r;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps2_media_pos(void *vctx, uint64_t *ms) {
  (void)vctx;
  if (ms == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  *ms = 0u;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps2_audio_open(void *vctx, uint32_t rate, uint8_t ch) {
  (void)vctx;
  (void)rate;
  (void)ch;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps2_audio_pcm(void *vctx, const int16_t *s, size_t n) {
  (void)vctx;
  (void)s;
  (void)n;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps2_audio_vol(void *vctx, int32_t vol) {
  (void)vctx;
  (void)vol;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps2_net_http(void *vctx, const char *m, const char *u,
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
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps2_ws_connect(void *vctx, const char *u, uint32_t *h) {
  (void)vctx;
  if (u == NULL || h == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  *h = 0u;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps2_ws_send(void *vctx, uint32_t h, const uint8_t *p,
                             size_t n) {
  (void)vctx;
  (void)h;
  (void)p;
  (void)n;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps2_ws_poll(void *vctx, uint32_t h, uint8_t *b, size_t cap,
                             size_t *out) {
  (void)vctx;
  (void)h;
  (void)b;
  (void)cap;
  if (out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  *out = 0u;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps2_ws_close(void *vctx, uint32_t h) {
  (void)vctx;
  (void)h;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps2_store_read(void *vctx, const char *k, uint8_t *b,
                                size_t cap, size_t *out) {
  (void)vctx;
  (void)k;
  (void)b;
  (void)cap;
  if (out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  *out = 0u;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps2_store_write(void *vctx, const char *k, const uint8_t *d,
                                 size_t n) {
  (void)vctx;
  (void)k;
  (void)d;
  (void)n;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps2_store_del(void *vctx, const char *k) {
  (void)vctx;
  (void)k;
  return MPX_ERR_UNSUPPORTED;
}

MpxStatus mpx_ps2_hal_init(MpxPs2Context *ctx, MpxPlatformHal *out_hal) {
  if (ctx == NULL || out_hal == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(ctx, 0, sizeof(*ctx));
  memset(out_hal, 0, sizeof(*out_hal));
  ctx->fb_width = MPX_TIER4_LOGICAL_W;
  ctx->fb_height = MPX_TIER4_LOGICAL_H;
  ctx->interlaced_480i = true;

#if defined(_EE)
  dma_channel_initialize(DMA_CHANNEL_GIF, NULL, 0);
  dma_channel_fast_waits(DMA_CHANNEL_GIF);
  graph_initialize(0, ctx->fb_width, ctx->fb_height, GS_PSM_32, 0, 0);
#endif

  out_hal->gfx.ctx = ctx;
  out_hal->gfx.begin_frame = ps2_begin_frame;
  out_hal->gfx.submit_drawlist = ps2_submit_drawlist;
  out_hal->gfx.end_frame = ps2_end_frame;
  out_hal->gfx.upload_texture = ps2_upload_tex;
  out_hal->gfx.destroy_texture = ps2_destroy_tex;

  out_hal->media.ctx = ctx;
  out_hal->media.open_stream = ps2_media_open;
  out_hal->media.play = ps2_unsupported;
  out_hal->media.pause = ps2_unsupported;
  out_hal->media.seek_ms = ps2_media_seek;
  out_hal->media.set_rate_milli = ps2_media_rate;
  out_hal->media.get_position_ms = ps2_media_pos;
  out_hal->media.close = ps2_unsupported;

  out_hal->audio.ctx = ctx;
  out_hal->audio.open_pcm = ps2_audio_open;
  out_hal->audio.submit_pcm16 = ps2_audio_pcm;
  out_hal->audio.set_volume_milli = ps2_audio_vol;
  out_hal->audio.close = ps2_unsupported;

  out_hal->net.ctx = ctx;
  out_hal->net.http_request = ps2_net_http;
  out_hal->net.ws_connect = ps2_ws_connect;
  out_hal->net.ws_send = ps2_ws_send;
  out_hal->net.ws_poll = ps2_ws_poll;
  out_hal->net.ws_close = ps2_ws_close;

  out_hal->input.ctx = ctx;
  out_hal->input.poll = ps2_input_poll;

  out_hal->storage.ctx = ctx;
  out_hal->storage.read_blob = ps2_store_read;
  out_hal->storage.write_blob = ps2_store_write;
  out_hal->storage.delete_blob = ps2_store_del;

  ctx->initialized = true;
  return MPX_OK;
}

MpxStatus mpx_ps2_hal_attach_ipu(MpxPs2Context *ctx, MpxPs2IpuHook hook) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->ipu_hook = hook;
  return MPX_OK;
}

MpxStatus mpx_ps2_hal_shutdown(MpxPs2Context *ctx) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->initialized = false;
  return MPX_OK;
}
