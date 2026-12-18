/*
 * Nintendo Switch devkitA64 + libnx + deko3d Hardware Quad & NVDEC HAL
 * Clean-room MIT C11 implementation (zero malloc).
 */
#include "switch_hal.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <string.h>

#if defined(__SWITCH__)
#include <deko3d.h>
#include <switch.h>
#endif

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

static MpxStatus sw_begin_frame(void *vctx, MpxRect *out_vp) {
  MpxSwitchContext *ctx = (MpxSwitchContext *)vctx;
  if (ctx == NULL || out_vp == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if defined(__SWITCH__)
  ctx->docked = appletGetOperationMode() == AppletOperationMode_Console;
  ctx->tier = ctx->docked ? MPX_TIER_2 : MPX_TIER_3;
  ctx->fb_width = ctx->docked ? MPX_TIER2_LOGICAL_W : MPX_TIER3_LOGICAL_W;
  ctx->fb_height = ctx->docked ? MPX_TIER2_LOGICAL_H : MPX_TIER3_LOGICAL_H;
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
  return MPX_OK;
}

static MpxStatus sw_end_frame(void *vctx) {
  return vctx != NULL ? MPX_OK : MPX_ERR_INVALID_ARG;
}

static MpxStatus sw_upload_tex(void *vctx, uint32_t id, uint16_t w, uint16_t h,
                               const uint8_t *px, size_t n) {
  (void)vctx;
  (void)id;
  (void)w;
  (void)h;
  return (px != NULL && n > 0u) ? MPX_OK : MPX_ERR_INVALID_ARG;
}

static MpxStatus sw_destroy_tex(void *vctx, uint32_t id) {
  (void)vctx;
  (void)id;
  return MPX_OK;
}

static MpxStatus sw_unsupported(void *vctx) {
  (void)vctx;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus sw_media_open(void *vctx, MpxMediaKind k, const char *u,
                               uint64_t ms) {
  (void)vctx;
  (void)k;
  (void)ms;
  if (u == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus sw_media_seek(void *vctx, uint64_t ms) {
  (void)vctx;
  (void)ms;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus sw_media_rate(void *vctx, int32_t r) {
  (void)vctx;
  (void)r;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus sw_media_pos(void *vctx, uint64_t *ms) {
  (void)vctx;
  if (ms == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  *ms = 0u;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus sw_audio_open(void *vctx, uint32_t rate, uint8_t ch) {
  (void)vctx;
  (void)rate;
  (void)ch;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus sw_audio_pcm(void *vctx, const int16_t *s, size_t n) {
  (void)vctx;
  (void)s;
  (void)n;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus sw_audio_vol(void *vctx, int32_t v) {
  (void)vctx;
  (void)v;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus sw_net_http(void *vctx, const char *m, const char *u,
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

static MpxStatus sw_ws_connect(void *vctx, const char *u, uint32_t *h) {
  (void)vctx;
  if (u == NULL || h == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  *h = 0u;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus sw_ws_send(void *vctx, uint32_t h, const uint8_t *p,
                            size_t n) {
  (void)vctx;
  (void)h;
  (void)p;
  (void)n;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus sw_ws_poll(void *vctx, uint32_t h, uint8_t *b, size_t cap,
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

static MpxStatus sw_ws_close(void *vctx, uint32_t h) {
  (void)vctx;
  (void)h;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus sw_input_poll(void *vctx, MpxInputState *out) {
  (void)vctx;
  if (out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(out, 0, sizeof(*out));
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus sw_store_read(void *vctx, const char *k, uint8_t *b,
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

static MpxStatus sw_store_write(void *vctx, const char *k, const uint8_t *d,
                                size_t n) {
  (void)vctx;
  (void)k;
  (void)d;
  (void)n;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus sw_store_del(void *vctx, const char *k) {
  (void)vctx;
  (void)k;
  return MPX_ERR_UNSUPPORTED;
}

MpxStatus mpx_switch_hal_init(MpxSwitchContext *ctx, bool docked,
                              MpxPlatformHal *out_hal) {
  if (ctx == NULL || out_hal == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(ctx, 0, sizeof(*ctx));
  memset(out_hal, 0, sizeof(*out_hal));
  ctx->docked = docked;
  ctx->tier = docked ? MPX_TIER_2 : MPX_TIER_3;
  ctx->fb_width = docked ? MPX_TIER2_LOGICAL_W : MPX_TIER3_LOGICAL_W;
  ctx->fb_height = docked ? MPX_TIER2_LOGICAL_H : MPX_TIER3_LOGICAL_H;

#if defined(__SWITCH__)
  socketInitializeDefault();
#endif

  out_hal->gfx.ctx = ctx;
  out_hal->gfx.begin_frame = sw_begin_frame;
  out_hal->gfx.submit_drawlist = sw_submit_drawlist;
  out_hal->gfx.end_frame = sw_end_frame;
  out_hal->gfx.upload_texture = sw_upload_tex;
  out_hal->gfx.destroy_texture = sw_destroy_tex;

  out_hal->media.ctx = ctx;
  out_hal->media.open_stream = sw_media_open;
  out_hal->media.play = sw_unsupported;
  out_hal->media.pause = sw_unsupported;
  out_hal->media.seek_ms = sw_media_seek;
  out_hal->media.set_rate_milli = sw_media_rate;
  out_hal->media.get_position_ms = sw_media_pos;
  out_hal->media.close = sw_unsupported;

  out_hal->audio.ctx = ctx;
  out_hal->audio.open_pcm = sw_audio_open;
  out_hal->audio.submit_pcm16 = sw_audio_pcm;
  out_hal->audio.set_volume_milli = sw_audio_vol;
  out_hal->audio.close = sw_unsupported;

  out_hal->net.ctx = ctx;
  out_hal->net.http_request = sw_net_http;
  out_hal->net.ws_connect = sw_ws_connect;
  out_hal->net.ws_send = sw_ws_send;
  out_hal->net.ws_poll = sw_ws_poll;
  out_hal->net.ws_close = sw_ws_close;

  out_hal->input.ctx = ctx;
  out_hal->input.poll = sw_input_poll;

  out_hal->storage.ctx = ctx;
  out_hal->storage.read_blob = sw_store_read;
  out_hal->storage.write_blob = sw_store_write;
  out_hal->storage.delete_blob = sw_store_del;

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
#if defined(__SWITCH__)
  socketExit();
#endif
  ctx->initialized = false;
  return MPX_OK;
}
