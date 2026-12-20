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

static MpxPlayerBuffer g_xbox_one_media_buf;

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

static MpxStatus x1_input_poll(void *vctx, MpxInputState *out) {
  (void)vctx;
  if (out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(out, 0, sizeof(*out));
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

  MpxStatus st = mpx_sock_net_init(&ctx->net_ctx, 5000u, &out_hal->net);
  if (st != MPX_OK) {
    return st;
  }
  /* Winsock: mpx_sock_net_init runs WSAStartup and seeds WebSocket nonces
   * from BCryptGenRandom, so no extra network or entropy wiring is needed. */
  ctx->network_ready = true;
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
                       g_xbox_one_media_buf.net_buf,
                       sizeof(g_xbox_one_media_buf.net_buf), &out_hal->media);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
  ctx->media_hal = out_hal->media;
  ctx->audio_hal = out_hal->audio;

  out_hal->gfx.ctx = ctx;
  out_hal->gfx.begin_frame = x1_begin_frame;
  out_hal->gfx.submit_drawlist = x1_submit_drawlist;
  out_hal->gfx.end_frame = x1_end_frame;
  out_hal->gfx.upload_texture = x1_upload_tex;
  out_hal->gfx.destroy_texture = x1_destroy_tex;

  out_hal->input.ctx = ctx;
  out_hal->input.poll = x1_input_poll;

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
