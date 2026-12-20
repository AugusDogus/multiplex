#define _POSIX_C_SOURCE 200809L
/*
 * Nintendo Switch devkitA64 + libnx + deko3d Hardware Quad & NVDEC HAL
 * Clean-room MIT C11 implementation (zero malloc).
 */
#include "switch_hal.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <string.h>

#if defined(__SWITCH__)
#include <deko3d.h>
#include <errno.h>
#include <switch.h>
#include <sys/stat.h>
#endif

static MpxPlayerBuffer g_switch_media_buf;

#if defined(__SWITCH__)
/* libnx randomGet draws from the Horizon kernel CSPRNG (svcGetInfo seeded). */
static MpxStatus sw_random_bytes(uint8_t *out, size_t len) {
  if (out == NULL && len != 0u) {
    return MPX_ERR_INVALID_ARG;
  }
  randomGet(out, len);
  return MPX_OK;
}
#endif

#if defined(__SWITCH__)
#define MPX_SWITCH_STORAGE_DIR "sdmc:/switch/multiplex"
#endif

/* SD card directory storage via libnx fsdev (sdmc: is mounted at startup).
 * Falls back to RAM (tokens lost on exit) when unavailable. */
static MpxStatus sw_storage_init(MpxSwitchContext *ctx, MpxStorageHal *out) {
#if defined(__SWITCH__)
  if ((mkdir(MPX_SWITCH_STORAGE_DIR, 0700) == 0 || errno == EEXIST) &&
      mpx_kv_storage_init_posix(&ctx->storage_ctx, MPX_SWITCH_STORAGE_DIR,
                                out) == MPX_OK) {
    return MPX_OK;
  }
#endif
  return mpx_kv_storage_init_ram(&ctx->storage_ctx, out);
}

static void sw_net_exit(MpxSwitchContext *ctx) {
  mpx_sock_net_shutdown(&ctx->net_ctx);
#if defined(__SWITCH__)
  if (ctx->network_ready) {
    socketExit();
    ctx->network_ready = false;
  }
#endif
}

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

static MpxStatus sw_input_poll(void *vctx, MpxInputState *out) {
  (void)vctx;
  if (out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(out, 0, sizeof(*out));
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
  ctx->network_ready = R_SUCCEEDED(socketInitializeDefault());
#else
  ctx->network_ready = true; /* host contract build: OS network stack */
#endif

  MpxStatus st = mpx_sock_net_init(&ctx->net_ctx, 5000u, &out_hal->net);
  if (st != MPX_OK) {
    sw_net_exit(ctx);
    return st;
  }
#if defined(__SWITCH__)
  ctx->net_ctx.random_bytes = sw_random_bytes;
#endif
  st = mpx_pcm_ring_init(&ctx->audio_ctx, &out_hal->audio);
  if (st == MPX_OK) {
    st = sw_storage_init(ctx, &out_hal->storage);
  }
  if (st == MPX_OK) {
    st = mpx_player_init(&ctx->media_ctx, out_hal->net, &out_hal->audio,
                         g_switch_media_buf.net_buf,
                         sizeof(g_switch_media_buf.net_buf), &out_hal->media);
  }
  if (st != MPX_OK) {
    sw_net_exit(ctx);
    return st;
  }
  ctx->media_hal = out_hal->media;
  ctx->audio_hal = out_hal->audio;

  out_hal->gfx.ctx = ctx;
  out_hal->gfx.begin_frame = sw_begin_frame;
  out_hal->gfx.submit_drawlist = sw_submit_drawlist;
  out_hal->gfx.end_frame = sw_end_frame;
  out_hal->gfx.upload_texture = sw_upload_tex;
  out_hal->gfx.destroy_texture = sw_destroy_tex;

  out_hal->input.ctx = ctx;
  out_hal->input.poll = sw_input_poll;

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
  if (ctx->initialized) {
    if (ctx->media_hal.close != NULL &&
        ctx->media_ctx.state != MPX_PLAYER_IDLE) {
      (void)ctx->media_hal.close(ctx->media_hal.ctx);
    }
    if (ctx->audio_hal.close != NULL && ctx->audio_ctx.open) {
      (void)ctx->audio_hal.close(ctx->audio_hal.ctx);
    }
    sw_net_exit(ctx);
    ctx->initialized = false;
  }
  return MPX_OK;
}
