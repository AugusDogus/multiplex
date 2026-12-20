#define _POSIX_C_SOURCE 200809L
/*
 * PlayStation 5 ps5-payload-dev/sdk + FreeBSD POSIX + libSceVideodec2 HAL
 * Clean-room MIT C11 implementation (zero malloc).
 */
#include "ps5_hal.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <string.h>

#if defined(__PROSPERO__)
#include <errno.h>
#include <ps5/kernel.h>
#include <sys/socket.h>
#include <sys/stat.h>
#endif

static MpxPlayerBuffer g_ps5_media_buf;

#if defined(__PROSPERO__)
/* Payload processes cannot rely on /dev/urandom.
 * splitmix64 over the TSC. Only feeds WebSocket nonces and masks; TLS
 * draws from its own entropy source. */
static MpxStatus ps5_random_bytes(uint8_t *out, size_t len) {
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

#if defined(__PROSPERO__)
#define MPX_PS5_STORAGE_DIR "/data/multiplex"
#endif

/* Writable /data directory storage for payloads. Falls back to RAM (tokens lost
 * on exit) when unavailable. */
static MpxStatus ps5_storage_init(MpxPs5Context *ctx, MpxStorageHal *out) {
#if defined(__PROSPERO__)
  if ((mkdir(MPX_PS5_STORAGE_DIR, 0700) == 0 || errno == EEXIST) &&
      mpx_kv_storage_init_posix(&ctx->storage_ctx, MPX_PS5_STORAGE_DIR, out) ==
          MPX_OK) {
    return MPX_OK;
  }
#endif
  return mpx_kv_storage_init_ram(&ctx->storage_ctx, out);
}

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

static MpxStatus ps5_input_poll(void *vctx, MpxInputState *out) {
  (void)vctx;
  if (out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(out, 0, sizeof(*out));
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

  /* Payloads run inside a process whose FreeBSD socket stack is already up,
   * so no libSceNet bring-up is required. */
  ctx->network_ready = true;
  MpxStatus st = mpx_sock_net_init(&ctx->net_ctx, 5000u, &out_hal->net);
  if (st != MPX_OK) {
    return st;
  }
#if defined(__PROSPERO__)
  ctx->net_ctx.random_bytes = ps5_random_bytes;
#endif
  st = mpx_pcm_ring_init(&ctx->audio_ctx, &out_hal->audio);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
  st = ps5_storage_init(ctx, &out_hal->storage);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
  st = mpx_player_init(&ctx->media_ctx, out_hal->net, &out_hal->audio,
                       g_ps5_media_buf.net_buf, sizeof(g_ps5_media_buf.net_buf),
                       &out_hal->media);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
  ctx->media_hal = out_hal->media;
  ctx->audio_hal = out_hal->audio;

  out_hal->gfx.ctx = ctx;
  out_hal->gfx.begin_frame = ps5_begin_frame;
  out_hal->gfx.submit_drawlist = ps5_submit_drawlist;
  out_hal->gfx.end_frame = ps5_end_frame;
  out_hal->gfx.upload_texture = ps5_upload_tex;
  out_hal->gfx.destroy_texture = ps5_destroy_tex;

  out_hal->input.ctx = ctx;
  out_hal->input.poll = ps5_input_poll;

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
