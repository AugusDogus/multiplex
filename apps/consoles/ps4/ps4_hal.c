#define _POSIX_C_SOURCE 200809L
/*
 * PlayStation 4 OpenOrbis + piglet GLES Quad & libSceVideodec HAL
 * Clean-room MIT C11 implementation (zero malloc).
 */
#include "ps4_hal.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <string.h>

#if defined(__ORBIS__)
#include <GLES2/gl2.h>
#include <errno.h>
#include <orbis/Net.h>
#include <orbis/Pad.h>
#include <orbis/Pigletv2VSH.h>
#include <orbis/VideoOut.h>
#include <sys/stat.h>
#endif

static MpxPlayerBuffer g_ps4_media_buf;

#if defined(__ORBIS__)
/* Sandboxed titles cannot rely on /dev/urandom.
 * splitmix64 over the TSC. Only feeds WebSocket nonces and masks; TLS
 * draws from its own entropy source. */
static MpxStatus ps4_random_bytes(uint8_t *out, size_t len) {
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

#if defined(__ORBIS__)
#define MPX_PS4_STORAGE_DIR "/data/multiplex"
#endif

/* Writable /data directory storage for homebrew titles. Falls back to RAM
 * (tokens lost on exit) when unavailable. */
static MpxStatus ps4_storage_init(MpxPs4Context *ctx, MpxStorageHal *out) {
#if defined(__ORBIS__)
  if ((mkdir(MPX_PS4_STORAGE_DIR, 0700) == 0 || errno == EEXIST) &&
      mpx_kv_storage_init_posix(&ctx->storage_ctx, MPX_PS4_STORAGE_DIR, out) ==
          MPX_OK) {
    return MPX_OK;
  }
#endif
  return mpx_kv_storage_init_ram(&ctx->storage_ctx, out);
}

/* libSceNet bring-up: the stack plus a memory pool for BSD socket calls. */
static bool ps4_network_init(void) {
#if defined(__ORBIS__)
  return sceNetInit() >= 0 && sceNetPoolCreate("multiplex", 64 * 1024, 0) >= 0;
#else
  return true; /* host contract build: OS network stack */
#endif
}

static void ps4_push_quad(MpxPs4Context *ctx, MpxRect r, MpxColor rgba,
                          uint32_t tex_id) {
  if (ctx->submitted_quads >= MPX_PS4_MAX_QUADS) {
    return;
  }
  ctx->quads[ctx->submitted_quads++] = (MpxPs4Quad){r, rgba, tex_id};
}

static MpxStatus ps4_begin_frame(void *vctx, MpxRect *out_vp) {
  MpxPs4Context *ctx = (MpxPs4Context *)vctx;
  if (ctx == NULL || out_vp == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->submitted_quads = 0u;
  ctx->submitted_video_planes = 0u;
  out_vp->x = 0;
  out_vp->y = 0;
  out_vp->w = (int16_t)ctx->fb_width;
  out_vp->h = (int16_t)ctx->fb_height;
#if defined(__ORBIS__)
  glViewport(0, 0, ctx->fb_width, ctx->fb_height);
  glClearColor((float)((MPX_COLOR_CANVAS_RGBA8 >> 24) & 0xFFu) / 255.0f,
               (float)((MPX_COLOR_CANVAS_RGBA8 >> 16) & 0xFFu) / 255.0f,
               (float)((MPX_COLOR_CANVAS_RGBA8 >> 8) & 0xFFu) / 255.0f,
               (float)(MPX_COLOR_CANVAS_RGBA8 & 0xFFu) / 255.0f);
  glClear(GL_COLOR_BUFFER_BIT);
#endif
  return MPX_OK;
}

static MpxStatus ps4_submit_drawlist(void *vctx, const MpxDrawList *list) {
  MpxPs4Context *ctx = (MpxPs4Context *)vctx;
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
      ps4_push_quad(ctx, c->rect, c->color, 0u);
      break;
    case MPX_DRAW_TEXTURE_QUAD:
      ps4_push_quad(ctx, c->rect, c->color, c->data.texture_quad.texture_id);
      break;
    case MPX_DRAW_VIDEO_PLANE:
      if (ctx->videodec_hook.bind_gl_nv12 != NULL) {
        (void)ctx->videodec_hook.bind_gl_nv12(ctx->videodec_hook.ctx, 1u, 2u);
      }
      ps4_push_quad(ctx, c->rect, c->color, 0u);
      ctx->submitted_video_planes += 1u;
      break;
    case MPX_DRAW_CLIP_PUSH:
#if defined(__ORBIS__)
      glEnable(GL_SCISSOR_TEST);
      glScissor(c->rect.x, ctx->fb_height - (c->rect.y + c->rect.h), c->rect.w,
                c->rect.h);
#endif
      break;
    case MPX_DRAW_CLIP_POP:
#if defined(__ORBIS__)
      glDisable(GL_SCISSOR_TEST);
#endif
      break;
    }
  }
  return MPX_OK;
}

static MpxStatus ps4_end_frame(void *vctx) {
  return vctx != NULL ? MPX_OK : MPX_ERR_INVALID_ARG;
}

static MpxStatus ps4_upload_tex(void *vctx, uint32_t id, uint16_t w, uint16_t h,
                                const uint8_t *px, size_t n) {
  (void)vctx;
  (void)id;
  (void)w;
  (void)h;
  return (px != NULL && n > 0u) ? MPX_OK : MPX_ERR_INVALID_ARG;
}

static MpxStatus ps4_destroy_tex(void *vctx, uint32_t id) {
  (void)vctx;
  (void)id;
  return MPX_OK;
}

static MpxStatus ps4_input_poll(void *vctx, MpxInputState *out) {
  (void)vctx;
  if (out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(out, 0, sizeof(*out));
  return MPX_ERR_UNSUPPORTED;
}

MpxStatus mpx_ps4_hal_init(MpxPs4Context *ctx, MpxPlatformHal *out_hal) {
  if (ctx == NULL || out_hal == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(ctx, 0, sizeof(*ctx));
  memset(out_hal, 0, sizeof(*out_hal));
  ctx->fb_width = MPX_TIER2_LOGICAL_W;
  ctx->fb_height = MPX_TIER2_LOGICAL_H;

  ctx->network_ready = ps4_network_init();
  MpxStatus st = mpx_sock_net_init(&ctx->net_ctx, 5000u, &out_hal->net);
  if (st != MPX_OK) {
    return st;
  }
#if defined(__ORBIS__)
  ctx->net_ctx.random_bytes = ps4_random_bytes;
#endif
  st = mpx_pcm_ring_init(&ctx->audio_ctx, &out_hal->audio);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
  st = ps4_storage_init(ctx, &out_hal->storage);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
  st = mpx_player_init(&ctx->media_ctx, out_hal->net, &out_hal->audio,
                       g_ps4_media_buf.net_buf, sizeof(g_ps4_media_buf.net_buf),
                       &out_hal->media);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
  ctx->media_hal = out_hal->media;
  ctx->audio_hal = out_hal->audio;

  out_hal->gfx.ctx = ctx;
  out_hal->gfx.begin_frame = ps4_begin_frame;
  out_hal->gfx.submit_drawlist = ps4_submit_drawlist;
  out_hal->gfx.end_frame = ps4_end_frame;
  out_hal->gfx.upload_texture = ps4_upload_tex;
  out_hal->gfx.destroy_texture = ps4_destroy_tex;

  out_hal->input.ctx = ctx;
  out_hal->input.poll = ps4_input_poll;

  ctx->initialized = true;
  return MPX_OK;
}

MpxStatus mpx_ps4_hal_attach_videodec(MpxPs4Context *ctx,
                                      MpxPs4VideodecHook hook) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->videodec_hook = hook;
  return MPX_OK;
}

MpxStatus mpx_ps4_hal_shutdown(MpxPs4Context *ctx) {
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
