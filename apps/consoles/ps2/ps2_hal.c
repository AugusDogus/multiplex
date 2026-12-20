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
#include <netman.h>
#include <ps2ip.h>
#endif

/* GS register addresses & GIF A+D tag helpers (EE Hardware Manual) */
#define MPX_GS_REG_PRIM    UINT64_C(0x00)
#define MPX_GS_REG_RGBAQ   UINT64_C(0x01)
#define MPX_GS_REG_XYZ2    UINT64_C(0x05)
#define MPX_GS_REG_SCISSOR UINT64_C(0x40)
#define MPX_GS_PRIM_SPRITE UINT64_C(0x06)

static MpxPlayerBuffer g_ps2_media_buf;

#if defined(_EE)
/* EE has no OS entropy service: COP0 Count ($9) seeds the state.
 * splitmix64 over a cycle counter. Only feeds WebSocket nonces and masks;
 * TLS draws from its own entropy source. */
static MpxStatus ps2_random_bytes(uint8_t *out, size_t len) {
  static uint64_t state;
  if (out == NULL && len != 0u) {
    return MPX_ERR_INVALID_ARG;
  }
  uint32_t count;
  __asm__ volatile("mfc0 %0, $9" : "=r"(count));
  state ^= ((uint64_t)count << 32) | count;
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

/* EE-side lwIP (ps2ip) over NETMAN/SMAP with DHCP. The DEV9, NETMAN and SMAP
 * IOP modules must already be loaded by the boot path. */
static bool ps2_network_init(void) {
#if defined(_EE)
  struct ip4_addr ip, mask, gw;
  t_ip_info info;
  if (NetManInit() != 0) {
    return false;
  }
  ip4_addr_set_zero(&ip);
  ip4_addr_set_zero(&mask);
  ip4_addr_set_zero(&gw);
  ps2ipInit(&ip, &mask, &gw);
  if (ps2ip_getconfig("sm0", &info) < 0) {
    return false;
  }
  if (!info.dhcp_enabled) {
    info.dhcp_enabled = 1;
    if (ps2ip_setconfig(&info) < 0) {
      return false;
    }
  }
  return true;
#else
  return true; /* host contract build: OS network stack */
#endif
}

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

MpxStatus mpx_ps2_hal_init(MpxPs2Context *ctx, MpxPlatformHal *out_hal) {
  if (ctx == NULL || out_hal == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(ctx, 0, sizeof(*ctx));
  memset(out_hal, 0, sizeof(*out_hal));
  ctx->fb_width = MPX_TIER4_LOGICAL_W;
  ctx->fb_height = MPX_TIER4_LOGICAL_H;
  ctx->interlaced_480i = true;

  ctx->network_ready = ps2_network_init();
  MpxStatus st = mpx_sock_net_init(&ctx->net_ctx, 5000u, &out_hal->net);
  if (st != MPX_OK) {
    return st;
  }
#if defined(_EE)
  ctx->net_ctx.random_bytes = ps2_random_bytes;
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
                       g_ps2_media_buf.net_buf, sizeof(g_ps2_media_buf.net_buf),
                       &out_hal->media);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
  ctx->media_hal = out_hal->media;
  ctx->audio_hal = out_hal->audio;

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

  out_hal->input.ctx = ctx;
  out_hal->input.poll = ps2_input_poll;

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
