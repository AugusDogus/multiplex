/*
 * PlayStation 5 ps5-payload-dev/sdk + FreeBSD POSIX + libSceVideodec2 HAL
 * Clean-room MIT C11 implementation (zero malloc).
 */
#include "ps5_hal.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <string.h>

#if defined(__PROSPERO__)
#include <ps5/kernel.h>
#include <sys/socket.h>
#endif

static void ps5_push_quad(MpxPs5Context *ctx, MpxRect r, MpxColor rgba,
                          uint32_t tex_id) {
  if (ctx->submitted_quads >= MPX_PS5_MAX_QUADS) {
    return;
  }
  ctx->quads[ctx->submitted_quads++] = (MpxPs5Quad){r, rgba, tex_id};
}

static MpxStatus ps5_begin_frame(void *vctx, MpxRect *out_vp) {
  MpxPs5Context *ctx = (MpxPs5Context *)vctx;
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

static MpxStatus ps5_submit_drawlist(void *vctx, const MpxDrawList *list) {
  MpxPs5Context *ctx = (MpxPs5Context *)vctx;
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
      ps5_push_quad(ctx, c->rect, c->color, 0u);
      break;
    case MPX_DRAW_TEXTURE_QUAD:
      ps5_push_quad(ctx, c->rect, c->color, c->data.texture_quad.texture_id);
      break;
    case MPX_DRAW_VIDEO_PLANE:
      if (ctx->videodec2_hook.present_hdr10_plane != NULL) {
        (void)ctx->videodec2_hook.present_hdr10_plane(ctx->videodec2_hook.ctx,
                                                      c->rect);
      }
      ps5_push_quad(ctx, c->rect, c->color, 0u);
      ctx->submitted_video_planes += 1u;
      break;
    case MPX_DRAW_CLIP_PUSH:
    case MPX_DRAW_CLIP_POP:
      break;
    }
  }
  return MPX_OK;
}

static MpxStatus ps5_end_frame(void *vctx) {
  return vctx != NULL ? MPX_OK : MPX_ERR_INVALID_ARG;
}

static MpxStatus ps5_upload_tex(void *vctx, uint32_t id, uint16_t w, uint16_t h,
                                const uint8_t *px, size_t n) {
  (void)vctx;
  (void)id;
  (void)w;
  (void)h;
  return (px != NULL && n > 0u) ? MPX_OK : MPX_ERR_INVALID_ARG;
}

static MpxStatus ps5_destroy_tex(void *vctx, uint32_t id) {
  (void)vctx;
  (void)id;
  return MPX_OK;
}

static MpxStatus ps5_unsupported(void *vctx) {
  (void)vctx;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps5_media_open(void *vctx, MpxMediaKind k, const char *u,
                                uint64_t ms) {
  (void)vctx;
  (void)k;
  (void)ms;
  if (u == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps5_media_seek(void *vctx, uint64_t ms) {
  (void)vctx;
  (void)ms;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps5_media_rate(void *vctx, int32_t r) {
  (void)vctx;
  (void)r;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps5_media_pos(void *vctx, uint64_t *ms) {
  (void)vctx;
  if (ms == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  *ms = 0u;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps5_audio_open(void *vctx, uint32_t rate, uint8_t ch) {
  (void)vctx;
  (void)rate;
  (void)ch;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps5_audio_pcm(void *vctx, const int16_t *s, size_t n) {
  (void)vctx;
  (void)s;
  (void)n;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps5_audio_vol(void *vctx, int32_t v) {
  (void)vctx;
  (void)v;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps5_net_http(void *vctx, const char *m, const char *u,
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

static MpxStatus ps5_ws_connect(void *vctx, const char *u, uint32_t *h) {
  (void)vctx;
  if (u == NULL || h == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  *h = 0u;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps5_ws_send(void *vctx, uint32_t h, const uint8_t *p,
                             size_t n) {
  (void)vctx;
  (void)h;
  (void)p;
  (void)n;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps5_ws_poll(void *vctx, uint32_t h, uint8_t *b, size_t cap,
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

static MpxStatus ps5_ws_close(void *vctx, uint32_t h) {
  (void)vctx;
  (void)h;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps5_input_poll(void *vctx, MpxInputState *out) {
  (void)vctx;
  if (out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(out, 0, sizeof(*out));
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps5_store_read(void *vctx, const char *k, uint8_t *b,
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

static MpxStatus ps5_store_write(void *vctx, const char *k, const uint8_t *d,
                                 size_t n) {
  (void)vctx;
  (void)k;
  (void)d;
  (void)n;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus ps5_store_del(void *vctx, const char *k) {
  (void)vctx;
  (void)k;
  return MPX_ERR_UNSUPPORTED;
}

MpxStatus mpx_ps5_hal_init(MpxPs5Context *ctx, bool hdr10_output,
                           MpxPlatformHal *out_hal) {
  if (ctx == NULL || out_hal == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(ctx, 0, sizeof(*ctx));
  memset(out_hal, 0, sizeof(*out_hal));
  ctx->hdr10_output = hdr10_output;
  ctx->fb_width = MPX_TIER2_LOGICAL_W;
  ctx->fb_height = MPX_TIER2_LOGICAL_H;

  out_hal->gfx.ctx = ctx;
  out_hal->gfx.begin_frame = ps5_begin_frame;
  out_hal->gfx.submit_drawlist = ps5_submit_drawlist;
  out_hal->gfx.end_frame = ps5_end_frame;
  out_hal->gfx.upload_texture = ps5_upload_tex;
  out_hal->gfx.destroy_texture = ps5_destroy_tex;

  out_hal->media.ctx = ctx;
  out_hal->media.open_stream = ps5_media_open;
  out_hal->media.play = ps5_unsupported;
  out_hal->media.pause = ps5_unsupported;
  out_hal->media.seek_ms = ps5_media_seek;
  out_hal->media.set_rate_milli = ps5_media_rate;
  out_hal->media.get_position_ms = ps5_media_pos;
  out_hal->media.close = ps5_unsupported;

  out_hal->audio.ctx = ctx;
  out_hal->audio.open_pcm = ps5_audio_open;
  out_hal->audio.submit_pcm16 = ps5_audio_pcm;
  out_hal->audio.set_volume_milli = ps5_audio_vol;
  out_hal->audio.close = ps5_unsupported;

  out_hal->net.ctx = ctx;
  out_hal->net.http_request = ps5_net_http;
  out_hal->net.ws_connect = ps5_ws_connect;
  out_hal->net.ws_send = ps5_ws_send;
  out_hal->net.ws_poll = ps5_ws_poll;
  out_hal->net.ws_close = ps5_ws_close;

  out_hal->input.ctx = ctx;
  out_hal->input.poll = ps5_input_poll;

  out_hal->storage.ctx = ctx;
  out_hal->storage.read_blob = ps5_store_read;
  out_hal->storage.write_blob = ps5_store_write;
  out_hal->storage.delete_blob = ps5_store_del;

  ctx->initialized = true;
  return MPX_OK;
}

MpxStatus mpx_ps5_hal_attach_videodec2(MpxPs5Context *ctx,
                                       MpxPs5Videodec2Hook hook) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->videodec2_hook = hook;
  return MPX_OK;
}

MpxStatus mpx_ps5_hal_shutdown(MpxPs5Context *ctx) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->initialized = false;
  return MPX_OK;
}
