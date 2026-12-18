/*
 * Xbox One (1080p60) & Xbox One X (4K60 HDR10) DX12 + MediaFoundation D3D11VA HAL
 * Clean-room MIT C11 implementation (zero malloc).
 */
#include "xbox_one_hal.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <string.h>

#if defined(_WIN32) && defined(_XBOX_ONE)
#include <d3d12.h>
#include <dxgi1_6.h>
#endif

MpxXboxOneModel mpx_xbox_one_detect_model(void) {
#if defined(_XBOX_ONE_X)
  return MPX_XBOX_ONE_X;
#else
  return MPX_XBOX_ONE_ORIGINAL;
#endif
}

static void x1_push_quad(MpxXboxOneContext *ctx, MpxRect r, MpxColor rgba,
                         uint32_t tex_id) {
  if (ctx->submitted_quads >= MPX_XBOX_ONE_MAX_QUADS) {
    return;
  }
  ctx->quads[ctx->submitted_quads++] = (MpxXboxOneQuad){r, rgba, tex_id};
}

static MpxStatus x1_begin_frame(void *vctx, MpxRect *out_vp) {
  MpxXboxOneContext *ctx = (MpxXboxOneContext *)vctx;
  if (ctx == NULL || out_vp == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->submitted_quads = 0u;
  ctx->submitted_video_planes = 0u;
  out_vp->x = 0;
  out_vp->y = 0;
  out_vp->w = (int16_t)MPX_TIER2_LOGICAL_W;
  out_vp->h = (int16_t)MPX_TIER2_LOGICAL_H;
  return MPX_OK;
}

static MpxStatus x1_submit_drawlist(void *vctx, const MpxDrawList *list) {
  MpxXboxOneContext *ctx = (MpxXboxOneContext *)vctx;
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
      x1_push_quad(ctx, c->rect, c->color, 0u);
      break;
    case MPX_DRAW_TEXTURE_QUAD:
      x1_push_quad(ctx, c->rect, c->color, c->data.texture_quad.texture_id);
      break;
    case MPX_DRAW_VIDEO_PLANE:
      if (ctx->mf_hook.copy_nv12_to_dx12_srv != NULL) {
        (void)ctx->mf_hook.copy_nv12_to_dx12_srv(ctx->mf_hook.ctx, 0u);
      }
      x1_push_quad(ctx, c->rect, c->color, 0u);
      ctx->submitted_video_planes += 1u;
      break;
    case MPX_DRAW_CLIP_PUSH:
    case MPX_DRAW_CLIP_POP:
      break;
    }
  }
  return MPX_OK;
}

static MpxStatus x1_end_frame(void *vctx) {
  return vctx != NULL ? MPX_OK : MPX_ERR_INVALID_ARG;
}

static MpxStatus x1_upload_tex(void *vctx, uint32_t id, uint16_t w, uint16_t h,
                               const uint8_t *px, size_t n) {
  (void)vctx;
  (void)id;
  (void)w;
  (void)h;
  return (px != NULL && n > 0u) ? MPX_OK : MPX_ERR_INVALID_ARG;
}

static MpxStatus x1_destroy_tex(void *vctx, uint32_t id) {
  (void)vctx;
  (void)id;
  return MPX_OK;
}

static MpxStatus x1_unsupported(void *vctx) {
  (void)vctx;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus x1_media_open(void *vctx, MpxMediaKind k, const char *u,
                               uint64_t ms) {
  MpxXboxOneContext *ctx = (MpxXboxOneContext *)vctx;
  (void)k;
  (void)ms;
  if (ctx == NULL || u == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  if (ctx->mf_hook.open_mf_d3d11va != NULL) {
    return ctx->mf_hook.open_mf_d3d11va(ctx->mf_hook.ctx, u,
                                        ctx->hdr10_enabled);
  }
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus x1_media_seek(void *vctx, uint64_t ms) {
  (void)vctx;
  (void)ms;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus x1_media_rate(void *vctx, int32_t r) {
  (void)vctx;
  (void)r;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus x1_media_pos(void *vctx, uint64_t *ms) {
  (void)vctx;
  if (ms == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  *ms = 0u;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus x1_audio_open(void *vctx, uint32_t rate, uint8_t ch) {
  (void)vctx;
  (void)rate;
  (void)ch;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus x1_audio_pcm(void *vctx, const int16_t *s, size_t n) {
  (void)vctx;
  (void)s;
  (void)n;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus x1_audio_vol(void *vctx, int32_t v) {
  (void)vctx;
  (void)v;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus x1_net_http(void *vctx, const char *m, const char *u,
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

static MpxStatus x1_ws_connect(void *vctx, const char *u, uint32_t *h) {
  (void)vctx;
  if (u == NULL || h == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  *h = 0u;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus x1_ws_send(void *vctx, uint32_t h, const uint8_t *p,
                            size_t n) {
  (void)vctx;
  (void)h;
  (void)p;
  (void)n;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus x1_ws_poll(void *vctx, uint32_t h, uint8_t *b, size_t cap,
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

static MpxStatus x1_ws_close(void *vctx, uint32_t h) {
  (void)vctx;
  (void)h;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus x1_input_poll(void *vctx, MpxInputState *out) {
  (void)vctx;
  if (out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(out, 0, sizeof(*out));
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus x1_store_read(void *vctx, const char *k, uint8_t *b,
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

static MpxStatus x1_store_write(void *vctx, const char *k, const uint8_t *d,
                                size_t n) {
  (void)vctx;
  (void)k;
  (void)d;
  (void)n;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus x1_store_del(void *vctx, const char *k) {
  (void)vctx;
  (void)k;
  return MPX_ERR_UNSUPPORTED;
}

MpxStatus mpx_xbox_one_hal_init(MpxXboxOneContext *ctx, MpxXboxOneModel model,
                                MpxPlatformHal *out_hal) {
  if (ctx == NULL || out_hal == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(ctx, 0, sizeof(*ctx));
  memset(out_hal, 0, sizeof(*out_hal));

  ctx->model = model;
  ctx->tier = MPX_TIER_2;
  if (model == MPX_XBOX_ONE_X) {
    ctx->hdr10_enabled = true;
    ctx->output_width = 3840u;
    ctx->output_height = 2160u;
    ctx->app_mem_budget_bytes = UINT64_C(9) * 1024u * 1024u * 1024u;
  } else if (model == MPX_XBOX_ONE_S) {
    ctx->hdr10_enabled = true;
    ctx->output_width = 1920u;
    ctx->output_height = 1080u;
    ctx->app_mem_budget_bytes = UINT64_C(5) * 1024u * 1024u * 1024u;
  } else {
    ctx->hdr10_enabled = false;
    ctx->output_width = 1920u;
    ctx->output_height = 1080u;
    ctx->app_mem_budget_bytes = UINT64_C(5) * 1024u * 1024u * 1024u;
  }

  out_hal->gfx.ctx = ctx;
  out_hal->gfx.begin_frame = x1_begin_frame;
  out_hal->gfx.submit_drawlist = x1_submit_drawlist;
  out_hal->gfx.end_frame = x1_end_frame;
  out_hal->gfx.upload_texture = x1_upload_tex;
  out_hal->gfx.destroy_texture = x1_destroy_tex;

  out_hal->media.ctx = ctx;
  out_hal->media.open_stream = x1_media_open;
  out_hal->media.play = x1_unsupported;
  out_hal->media.pause = x1_unsupported;
  out_hal->media.seek_ms = x1_media_seek;
  out_hal->media.set_rate_milli = x1_media_rate;
  out_hal->media.get_position_ms = x1_media_pos;
  out_hal->media.close = x1_unsupported;

  out_hal->audio.ctx = ctx;
  out_hal->audio.open_pcm = x1_audio_open;
  out_hal->audio.submit_pcm16 = x1_audio_pcm;
  out_hal->audio.set_volume_milli = x1_audio_vol;
  out_hal->audio.close = x1_unsupported;

  out_hal->net.ctx = ctx;
  out_hal->net.http_request = x1_net_http;
  out_hal->net.ws_connect = x1_ws_connect;
  out_hal->net.ws_send = x1_ws_send;
  out_hal->net.ws_poll = x1_ws_poll;
  out_hal->net.ws_close = x1_ws_close;

  out_hal->input.ctx = ctx;
  out_hal->input.poll = x1_input_poll;

  out_hal->storage.ctx = ctx;
  out_hal->storage.read_blob = x1_store_read;
  out_hal->storage.write_blob = x1_store_write;
  out_hal->storage.delete_blob = x1_store_del;

  ctx->initialized = true;
  return MPX_OK;
}

MpxStatus mpx_xbox_one_hal_attach_mf(MpxXboxOneContext *ctx,
                                     MpxXboxOneMediaFoundationHook hook) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->mf_hook = hook;
  return MPX_OK;
}

MpxStatus mpx_xbox_one_hal_shutdown(MpxXboxOneContext *ctx) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->initialized = false;
  return MPX_OK;
}
