/*
 * Original Xbox nxdk HAL: NV2A Kelvin push-buffer staging, mpx_fb_render
 * XVideo scanout, XID gamepads, AC97 XAudio PCM and FATX storage.
 * Clean-room MIT C11 implementation (zero malloc).
 */
#include "xbox_hal.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <string.h>

#if defined(NXDK) && !defined(MPX_HOST_CONTRACT_CHECK)
#define MPX_XBOX_TARGET 1
#include <stdio.h>
#include <usbh_lib.h>
#include <windows.h>
#include <xid_driver.h>
#include <hal/audio.h>
#include <hal/video.h>
#include <hal/xbox.h>
#include <nxdk/mount.h>
#include <nxdk/net.h>
#include <xboxkrnl/xboxkrnl.h>
#else
#define MPX_XBOX_TARGET 0
#endif

/* NV097 Kelvin method offsets (SUBCH_3D = 0) for direct NV2A push-buffer quads */
#define MPX_NV097_SET_SURFACE_CLIP_H      UINT32_C(0x0200)
#define MPX_NV097_SET_SURFACE_CLIP_V      UINT32_C(0x0204)
#define MPX_NV097_SET_COMBINER_FACTOR0    UINT32_C(0x0A60)
#define MPX_NV097_SET_COMBINER_FACTOR1    UINT32_C(0x0A80)
#define MPX_NV097_SET_BEGIN_END           UINT32_C(0x1808)
#define MPX_NV097_SET_BEGIN_END_END       UINT32_C(0x0000)
#define MPX_NV097_SET_BEGIN_END_QUADS     UINT32_C(0x0008)
#define MPX_NV097_SET_VERTEX_DATA2S       UINT32_C(0x1900)
#define MPX_NV097_SET_VERTEX_DATA4UB_CLR0 UINT32_C(0x194C)
#define MPX_NV097_SET_COMBINER_CONTROL    UINT32_C(0x1E60)

static MpxPlayerBuffer g_xbox_media_buf;
/* CPU backbuffer for mpx_fb_render; XVideo scans out a copy of it. */
static uint32_t g_xbox_backbuffer[MPX_TIER4_LOGICAL_W * MPX_TIER4_LOGICAL_H];
static uint8_t g_xbox_tex_pool[MPX_XBOX_TEX_POOL_BYTES];

#if MPX_XBOX_TARGET
/* The Xbox kernel exposes no CSPRNG to nxdk: the Pentium III TSC seeds the
 * state. splitmix64 over a cycle counter. Only feeds WebSocket nonces and
 * masks; TLS draws from its own entropy source. */
static MpxStatus xbox_random_bytes(uint8_t *out, size_t len) {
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

static void nv2a_push(MpxXboxContext *ctx, uint32_t word) {
  if (ctx->pushbuf_used < MPX_XBOX_PUSHBUF_DWORDS) {
    ctx->pushbuf[ctx->pushbuf_used++] = word;
  }
}

static uint32_t nv2a_method_hdr(uint32_t method, uint32_t count) {
  return ((count & 0x7FFu) << 18) | (method & 0x1FFCu);
}

static uint32_t rgba8_to_abgr8(MpxColor c) {
  uint32_t r = (c >> 24) & 0xFFu;
  uint32_t g = (c >> 16) & 0xFFu;
  uint32_t b = (c >> 8) & 0xFFu;
  uint32_t a = c & 0xFFu;
  return (a << 24) | (b << 16) | (g << 8) | r;
}

static uint32_t pack_s16_xy(int16_t x, int16_t y) {
  return ((uint32_t)(uint16_t)x) | ((uint32_t)(uint16_t)y << 16);
}

static void nv2a_emit_gradient_quad(MpxXboxContext *ctx, MpxRect r, MpxColor tl,
                                    MpxColor tr, MpxColor bl, MpxColor br) {
  if (ctx->pushbuf_used + 20u > MPX_XBOX_PUSHBUF_DWORDS) {
    return;
  }
  int16_t x0 = r.x;
  int16_t y0 = r.y;
  int16_t x1 = (int16_t)(r.x + r.w);
  int16_t y1 = (int16_t)(r.y + r.h);

  /* NV097_SET_BEGIN_END (0x00041808) -> QUADS */
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_BEGIN_END, 1u));
  nv2a_push(ctx, MPX_NV097_SET_BEGIN_END_QUADS);
  /* 4 per-vertex diffuse colors + corners (TL -> TR -> BR -> BL) */
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA4UB_CLR0, 1u));
  nv2a_push(ctx, rgba8_to_abgr8(tl));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA2S, 1u));
  nv2a_push(ctx, pack_s16_xy(x0, y0));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA4UB_CLR0, 1u));
  nv2a_push(ctx, rgba8_to_abgr8(tr));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA2S, 1u));
  nv2a_push(ctx, pack_s16_xy(x1, y0));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA4UB_CLR0, 1u));
  nv2a_push(ctx, rgba8_to_abgr8(br));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA2S, 1u));
  nv2a_push(ctx, pack_s16_xy(x1, y1));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA4UB_CLR0, 1u));
  nv2a_push(ctx, rgba8_to_abgr8(bl));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA2S, 1u));
  nv2a_push(ctx, pack_s16_xy(x0, y1));
  /* NV097_SET_BEGIN_END (0x00041808) -> END */
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_BEGIN_END, 1u));
  nv2a_push(ctx, MPX_NV097_SET_BEGIN_END_END);
  ctx->submitted_quads += 1u;
}

static void nv2a_emit_quad(MpxXboxContext *ctx, MpxRect r, MpxColor rgba) {
  if (ctx->pushbuf_used + 14u > MPX_XBOX_PUSHBUF_DWORDS) {
    return;
  }
  uint32_t abgr = rgba8_to_abgr8(rgba);
  int16_t x0 = r.x;
  int16_t y0 = r.y;
  int16_t x1 = (int16_t)(r.x + r.w);
  int16_t y1 = (int16_t)(r.y + r.h);

  /* NV097_SET_BEGIN_END (0x00041808) -> QUADS */
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_BEGIN_END, 1u));
  nv2a_push(ctx, MPX_NV097_SET_BEGIN_END_QUADS);
  /* NV097_SET_VERTEX_DATA4UB_CLR0 (0x0004194C) -> diffuse RGBA */
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA4UB_CLR0, 1u));
  nv2a_push(ctx, abgr);
  /* 4 quad corners via NV097_SET_VERTEX_DATA2S (0x00041900) */
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA2S, 1u));
  nv2a_push(ctx, pack_s16_xy(x0, y0));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA2S, 1u));
  nv2a_push(ctx, pack_s16_xy(x1, y0));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA2S, 1u));
  nv2a_push(ctx, pack_s16_xy(x1, y1));
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_VERTEX_DATA2S, 1u));
  nv2a_push(ctx, pack_s16_xy(x0, y1));
  /* NV097_SET_BEGIN_END (0x00041808) -> END */
  nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_BEGIN_END, 1u));
  nv2a_push(ctx, MPX_NV097_SET_BEGIN_END_END);
  ctx->submitted_quads += 1u;
}

/* Configures NV2A 2-stage register combiner for planar YUV420p -> RGB */
static void nv2a_configure_yuv_combiner(MpxXboxContext *ctx) {
  if (ctx->pushbuf_used + 6u > MPX_XBOX_PUSHBUF_DWORDS) {
    return;
  }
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
    case MPX_DRAW_SHADOW_RECT:
    case MPX_DRAW_TEXTURE_QUAD:
    case MPX_DRAW_GLYPH_RUN:
      nv2a_emit_quad(ctx, c->rect, c->color);
      break;
    case MPX_DRAW_GRADIENT_QUAD:
      nv2a_emit_gradient_quad(ctx, c->rect, c->data.gradient_quad.color_tl,
                              c->data.gradient_quad.color_tr,
                              c->data.gradient_quad.color_bl,
                              c->data.gradient_quad.color_br);
      break;
    case MPX_DRAW_VIDEO_PLANE:
      nv2a_configure_yuv_combiner(ctx);
      nv2a_emit_quad(ctx, c->rect, c->color);
      ctx->submitted_yuv_planes += 1u;
      break;
    case MPX_DRAW_CLIP_PUSH:
      if (ctx->pushbuf_used + 3u <= MPX_XBOX_PUSHBUF_DWORDS) {
        nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_SURFACE_CLIP_H, 2u));
        nv2a_push(ctx, ((uint32_t)(uint16_t)c->rect.w << 16) |
                           (uint32_t)(uint16_t)c->rect.x);
        nv2a_push(ctx, ((uint32_t)(uint16_t)c->rect.h << 16) |
                           (uint32_t)(uint16_t)c->rect.y);
      }
      break;
    case MPX_DRAW_CLIP_POP:
      if (ctx->pushbuf_used + 3u <= MPX_XBOX_PUSHBUF_DWORDS) {
        nv2a_push(ctx, nv2a_method_hdr(MPX_NV097_SET_SURFACE_CLIP_H, 2u));
        nv2a_push(ctx, ((uint32_t)ctx->fb_width << 16));
        nv2a_push(ctx, ((uint32_t)ctx->fb_height << 16));
      }
      break;
    }
  }
  /* The staged NV097 words above are accounting for the Kelvin path; the
   * pixels the TV shows come from the CPU rasterizer. XVideo owns scanout,
   * so pbkit (which reprograms the CRTC to its own surfaces) stays off. */
  const MpxFbTarget target = {ctx->fb_pixels,    ctx->fb_width,
                              ctx->fb_height,    ctx->fb_stride_px,
                              MPX_FB_PIX_ARGB8888, true};
  return mpx_fb_render_drawlist(&ctx->fb_renderer, &target, list);
}

#if MPX_XBOX_TARGET
enum {
  XBOX_AUDIO_BUFFERS = 4,
  XBOX_AUDIO_FRAMES = 1024, /* 21.3 ms at 48 kHz */
  XBOX_AUDIO_BYTES = XBOX_AUDIO_FRAMES * 2 * (int)sizeof(int16_t)
};
_Static_assert(XBOX_AUDIO_BYTES <= 0xFFFF,
               "XAudioProvideSamples takes an unsigned short byte length");

/* Physically contiguous write-combined AC97 DMA buffers, allocated once from
 * the kernel (not the C heap) and reused across HAL re-inits. */
static int16_t *g_xbox_audio_dma[XBOX_AUDIO_BUFFERS];
static MpxAudioHal g_xbox_ring_audio;

/* XAudio DPC: one call per completed descriptor. No FPU, no ring access. */
static void xbox_audio_callback(void *ac97_device, void *data) {
  (void)ac97_device;
  MpxXboxContext *ctx = (MpxXboxContext *)data;
  if (ctx == NULL) {
    return;
  }
  unsigned free_bufs = atomic_load(&ctx->audio_dma_free);
  while (free_bufs < XBOX_AUDIO_BUFFERS &&
         !atomic_compare_exchange_weak(&ctx->audio_dma_free, &free_bufs,
                                       free_bufs + 1u)) {
  }
}

/* AC97 runs at a fixed 48 kHz stereo s16; reject anything else up front. */
static MpxStatus xbox_audio_open(void *vctx, uint32_t rate,
                                 uint8_t channels) {
  if (rate != 48000u || channels != 2u) {
    return MPX_ERR_INVALID_ARG;
  }
  return g_xbox_ring_audio.open_pcm(vctx, rate, channels);
}

static void xbox_audio_queue(MpxXboxContext *ctx, int16_t *buf) {
  /* Drain the write-combining buffers before the AC97 reads the memory. */
  atomic_thread_fence(memory_order_seq_cst);
  XAudioProvideSamples((unsigned char *)buf, (unsigned short)XBOX_AUDIO_BYTES,
                       0);
  ctx->audio_dma_next = (ctx->audio_dma_next + 1u) % XBOX_AUDIO_BUFFERS;
}

static MpxStatus xbox_audio_start(MpxXboxContext *ctx) {
  for (size_t i = 0u; i < XBOX_AUDIO_BUFFERS; ++i) {
    if (g_xbox_audio_dma[i] == NULL) {
      g_xbox_audio_dma[i] = (int16_t *)MmAllocateContiguousMemoryEx(
          XBOX_AUDIO_BYTES, 0, 0xFFFFFFFFu, 0,
          PAGE_READWRITE | PAGE_WRITECOMBINE);
      if (g_xbox_audio_dma[i] == NULL) {
        return MPX_ERR_CAPACITY;
      }
    }
  }
  XAudioInit(16, 2, xbox_audio_callback, ctx);
  /* Prime all but one buffer with silence; end_frame fills the spare. */
  ctx->audio_dma_next = 1u;
  for (size_t i = 1u; i < XBOX_AUDIO_BUFFERS; ++i) {
    memset(g_xbox_audio_dma[i], 0, XBOX_AUDIO_BYTES);
    xbox_audio_queue(ctx, g_xbox_audio_dma[i]);
  }
  atomic_store(&ctx->audio_dma_free, 1u);
  XAudioPlay();
  return MPX_OK;
}

/* Refills every descriptor the DPC returned with ring PCM, padding with
 * silence so the DMA keeps a steady 48 kHz cadence through underruns. */
static void xbox_audio_pump(MpxXboxContext *ctx) {
  while (atomic_load(&ctx->audio_dma_free) > 0u) {
    int16_t *buf = g_xbox_audio_dma[ctx->audio_dma_next];
    size_t frames =
        mpx_pcm_ring_pop(&ctx->audio_ctx, buf, (size_t)XBOX_AUDIO_FRAMES);
    memset(buf + frames * 2u, 0,
           ((size_t)XBOX_AUDIO_FRAMES - frames) * 2u * sizeof(*buf));
    xbox_audio_queue(ctx, buf);
    atomic_fetch_sub(&ctx->audio_dma_free, 1u);
  }
}
#endif

static MpxStatus xbox_end_frame(void *vctx) {
  MpxXboxContext *ctx = (MpxXboxContext *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if MPX_XBOX_TARGET
  /* Copy after VBlank: the copy outruns the beam, so no tear line shows. */
  XVideoWaitForVBlank();
  memcpy(XVideoGetFB(), ctx->fb_pixels,
         (size_t)ctx->fb_stride_px * ctx->fb_height * sizeof(uint32_t));
  XVideoFlushFB();
  xbox_audio_pump(ctx);
#endif
  return MPX_OK;
}

static MpxStatus xbox_upload_tex(void *vctx, uint32_t id, uint16_t w,
                                 uint16_t h, const uint8_t *px, size_t n) {
  MpxXboxContext *ctx = (MpxXboxContext *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  return mpx_fb_upload_texture(&ctx->fb_renderer, id, w, h, px, n);
}

static MpxStatus xbox_destroy_tex(void *vctx, uint32_t id) {
  MpxXboxContext *ctx = (MpxXboxContext *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  return mpx_fb_destroy_texture(&ctx->fb_renderer, id);
}

#if MPX_XBOX_TARGET
enum {
  XBOX_PAD_SLOTS = CONFIG_XID_MAX_DEV,
  XBOX_PAD_REPORT_BYTES = 20,     /* xid_gamepad_in */
  XBOX_PAD_ANALOG_PRESSED = 0x20, /* analog face button threshold */
  XBOX_PAD_TRIGGER_PRESSED = 0x40,
  XBOX_PAD_STICK_DPAD = 0x4000
};

/* One connected XID gamepad. The USB DPC writes report under a sequence
 * lock (odd seq: write in progress); input_poll copies it out. */
typedef struct XboxPadSlot {
  xid_dev_t *dev; /* NULL: free */
  MpxAtomicUInt seq;
  uint8_t report[XBOX_PAD_REPORT_BYTES];
} XboxPadSlot;

static XboxPadSlot g_xbox_pads[XBOX_PAD_SLOTS];
static bool g_xbox_usb_started;

static void xbox_pad_report(UTR_T *utr) {
  xid_dev_t *dev = (xid_dev_t *)utr->context;
  if (utr->status < 0 || dev == NULL || dev->user_data == NULL) {
    return;
  }
  XboxPadSlot *slot = (XboxPadSlot *)dev->user_data;
  size_t n = utr->xfer_len < sizeof(slot->report) ? utr->xfer_len
                                                  : sizeof(slot->report);
  atomic_fetch_add(&slot->seq, 1u);
  memcpy(slot->report, utr->buff, n);
  atomic_fetch_add(&slot->seq, 1u);
  /* Re-arm the interrupt-in pipe for the next report. */
  utr->xfer_len = 0u;
  utr->bIsTransferDone = 0u;
  (void)usbh_int_xfer(utr);
}

static void xbox_pad_connected(xid_dev_t *dev, int status) {
  (void)status;
  if (dev == NULL || dev->xid_desc.bType != XID_TYPE_GAMECONTROLLER) {
    return;
  }
  for (size_t i = 0u; i < XBOX_PAD_SLOTS; ++i) {
    XboxPadSlot *slot = &g_xbox_pads[i];
    if (slot->dev == NULL) {
      memset(slot->report, 0, sizeof(slot->report));
      slot->dev = dev;
      dev->user_data = slot;
      /* usbh_xid_read takes the completion callback as void *. */
      union {
        void (*fn)(UTR_T *);
        void *ptr;
      } cb = {xbox_pad_report};
      if (usbh_xid_read(dev, 0, cb.ptr) != USBH_OK) {
        dev->user_data = NULL;
        slot->dev = NULL;
      }
      return;
    }
  }
}

static void xbox_pad_disconnected(xid_dev_t *dev, int status) {
  (void)status;
  if (dev == NULL || dev->user_data == NULL) {
    return;
  }
  XboxPadSlot *slot = (XboxPadSlot *)dev->user_data;
  dev->user_data = NULL;
  slot->dev = NULL;
}

static int16_t xbox_le_s16(const uint8_t *p) {
  int32_t v = (int32_t)p[0] | ((int32_t)p[1] << 8);
  return (int16_t)(v >= 32768 ? v - 65536 : v);
}

/* Maps one xid_gamepad_in report; returns MPX_BTN_* bits. */
static uint32_t xbox_pad_map(const uint8_t r[XBOX_PAD_REPORT_BYTES],
                             int16_t *sx, int16_t *sy) {
  uint32_t digital = (uint32_t)r[2] | ((uint32_t)r[3] << 8);
  *sx = xbox_le_s16(&r[12]);
  *sy = xbox_le_s16(&r[14]); /* up is positive */
  uint32_t held = 0u;
  if ((digital & 0x01u) || *sy > XBOX_PAD_STICK_DPAD) held |= MPX_BTN_UP;
  if ((digital & 0x02u) || *sy < -XBOX_PAD_STICK_DPAD) held |= MPX_BTN_DOWN;
  if ((digital & 0x04u) || *sx < -XBOX_PAD_STICK_DPAD) held |= MPX_BTN_LEFT;
  if ((digital & 0x08u) || *sx > XBOX_PAD_STICK_DPAD) held |= MPX_BTN_RIGHT;
  if ((digital & 0x10u) || r[6] > XBOX_PAD_ANALOG_PRESSED) {
    held |= MPX_BTN_PLAY_PAUSE; /* Start or X */
  }
  if ((digital & 0x20u) || r[7] > XBOX_PAD_ANALOG_PRESSED) {
    held |= MPX_BTN_MENU; /* Back or Y */
  }
  if (r[4] > XBOX_PAD_ANALOG_PRESSED) held |= MPX_BTN_ACCEPT;
  if (r[5] > XBOX_PAD_ANALOG_PRESSED) held |= MPX_BTN_BACK;
  if (r[10] > XBOX_PAD_TRIGGER_PRESSED) held |= MPX_BTN_L1;
  if (r[11] > XBOX_PAD_TRIGGER_PRESSED) held |= MPX_BTN_R1;
  return held;
}

static void xbox_input_start(void) {
  if (!g_xbox_usb_started) {
    usbh_core_init();
    usbh_xid_init();
    g_xbox_usb_started = true;
  }
  usbh_install_xid_conn_callback(xbox_pad_connected, xbox_pad_disconnected);
}
#endif

static MpxStatus xbox_input_poll(void *vctx, MpxInputState *out) {
  MpxXboxContext *ctx = (MpxXboxContext *)vctx;
  if (ctx == NULL || out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(out, 0, sizeof(*out));
#if MPX_XBOX_TARGET
  /* Enumerates hot-plugged pads; connection callbacks run from here. */
  (void)usbh_pooling_hubs();
  uint32_t held = 0u;
  int32_t best_mag = 0;
  for (size_t i = 0u; i < XBOX_PAD_SLOTS; ++i) {
    XboxPadSlot *slot = &g_xbox_pads[i];
    if (slot->dev == NULL) {
      continue;
    }
    uint8_t report[XBOX_PAD_REPORT_BYTES];
    unsigned before;
    do {
      before = atomic_load(&slot->seq);
      memcpy(report, slot->report, sizeof(report));
    } while ((before & 1u) != 0u || atomic_load(&slot->seq) != before);
    int16_t sx = 0;
    int16_t sy = 0;
    held |= xbox_pad_map(report, &sx, &sy);
    /* The most deflected stick across pads drives stick_x/stick_y. */
    int32_t mag = (sx < 0 ? -(int32_t)sx : sx) + (sy < 0 ? -(int32_t)sy : sy);
    if (mag > best_mag) {
      best_mag = mag;
      out->stick_x = sx;
      out->stick_y = sy;
    }
  }
  out->buttons_held = held;
  out->buttons_pressed = held & ~ctx->input_last_held;
  ctx->input_last_held = held;
  return MPX_OK;
#else
  return MPX_ERR_UNSUPPORTED; /* host contract build: no controller SDK */
#endif
}

#if MPX_XBOX_TARGET
/* Title-scoped save directory: E:\UDATA\<title id "MPXM" in hex>. */
#define XBOX_UDATA_DIR "E:\\UDATA"
#define XBOX_TITLE_DIR XBOX_UDATA_DIR "\\4d50584d"
/* FATX names are at most 42 bytes; keys also carry a ".tmp" suffix. */
enum { XBOX_KEY_MAX = 42 - 4, XBOX_PATH_CAP = 64 };

static bool xbox_storage_mount(void) {
  if (!nxIsDriveMounted('E') &&
      !nxMountDrive('E', "\\Device\\Harddisk0\\Partition1\\")) {
    return false;
  }
  if (!CreateDirectoryA(XBOX_UDATA_DIR, NULL) &&
      GetLastError() != ERROR_ALREADY_EXISTS) {
    return false;
  }
  return CreateDirectoryA(XBOX_TITLE_DIR, NULL) ||
         GetLastError() == ERROR_ALREADY_EXISTS;
}

/* Same key alphabet as mpx_console_io, capped to fit a FATX name. */
static bool xbox_key_path(const char *key, const char *suffix,
                          char out[XBOX_PATH_CAP]) {
  if (key == NULL || *key == 0) {
    return false;
  }
  size_t n = strspn(
      key, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-");
  if (key[n] != 0 || n > XBOX_KEY_MAX) {
    return false;
  }
  int len = snprintf(out, XBOX_PATH_CAP, "%s\\%s%s", XBOX_TITLE_DIR, key,
                     suffix);
  return len > 0 && len < XBOX_PATH_CAP;
}

static bool xbox_missing(DWORD err) {
  return err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
}

static MpxStatus xbox_kv_read(void *vctx, const char *key, uint8_t *out,
                              size_t cap, size_t *out_len) {
  char path[XBOX_PATH_CAP];
  if (vctx == NULL || out == NULL || out_len == NULL ||
      !xbox_key_path(key, "", path)) {
    return MPX_ERR_INVALID_ARG;
  }
  *out_len = 0u;
  HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
  if (h == INVALID_HANDLE_VALUE) {
    return xbox_missing(GetLastError()) ? MPX_ERR_NOT_FOUND : MPX_ERR_IO;
  }
  DWORD got = 0;
  DWORD extra = 0;
  uint8_t probe = 0;
  DWORD want = cap > 0xFFFFFFFFu ? 0xFFFFFFFFu : (DWORD)cap;
  bool ok = ReadFile(h, out, want, &got, NULL) &&
            ReadFile(h, &probe, 1u, &extra, NULL);
  bool closed = CloseHandle(h);
  if (!ok || !closed) {
    return MPX_ERR_IO;
  }
  if (extra != 0u) {
    return MPX_ERR_BUFFER_TOO_SMALL;
  }
  *out_len = got;
  return MPX_OK;
}

/* Writes key.tmp, then swaps it in. FATX rename never replaces, so the old
 * file is deleted first; a crash in between loses only that one key. */
static MpxStatus xbox_kv_write(void *vctx, const char *key,
                               const uint8_t *data, size_t len) {
  char path[XBOX_PATH_CAP];
  char tmp[XBOX_PATH_CAP];
  if (vctx == NULL || (data == NULL && len != 0u) || len > 0xFFFFFFFFu ||
      !xbox_key_path(key, "", path) || !xbox_key_path(key, ".tmp", tmp)) {
    return MPX_ERR_INVALID_ARG;
  }
  HANDLE h = CreateFileA(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, NULL);
  if (h == INVALID_HANDLE_VALUE) {
    return MPX_ERR_IO;
  }
  DWORD put = 0;
  bool ok = len == 0u || (WriteFile(h, data, (DWORD)len, &put, NULL) &&
                          put == (DWORD)len);
  ok = CloseHandle(h) && ok;
  if (ok && !DeleteFileA(path) && !xbox_missing(GetLastError())) {
    ok = false;
  }
  if (!ok || !MoveFileA(tmp, path)) {
    (void)DeleteFileA(tmp);
    return MPX_ERR_IO;
  }
  return MPX_OK;
}

static MpxStatus xbox_kv_delete(void *vctx, const char *key) {
  char path[XBOX_PATH_CAP];
  if (vctx == NULL || !xbox_key_path(key, "", path)) {
    return MPX_ERR_INVALID_ARG;
  }
  if (!DeleteFileA(path)) {
    return xbox_missing(GetLastError()) ? MPX_ERR_NOT_FOUND : MPX_ERR_IO;
  }
  return MPX_OK;
}
#endif

MpxStatus mpx_xbox_hal_init(MpxXboxContext *ctx, MpxPlatformHal *out_hal) {
  if (ctx == NULL || out_hal == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(ctx, 0, sizeof(*ctx));
  memset(out_hal, 0, sizeof(*out_hal));
  ctx->fb_width = MPX_TIER4_LOGICAL_W;
  ctx->fb_height = MPX_TIER4_LOGICAL_H;
  ctx->fb_pixels = g_xbox_backbuffer;
  ctx->fb_stride_px = MPX_TIER4_LOGICAL_W;
  mpx_fb_renderer_init(&ctx->fb_renderer, g_xbox_tex_pool,
                       sizeof(g_xbox_tex_pool));

#if MPX_XBOX_TARGET
  /* nxNetInit(NULL) brings up lwIP on the NIC and waits for DHCP. */
  ctx->network_ready = nxNetInit(NULL) == 0;
#else
  ctx->network_ready = true; /* host contract build: OS network stack */
#endif
  MpxStatus st = mpx_sock_net_init(&ctx->net_ctx, 5000u, &out_hal->net);
  if (st != MPX_OK) {
    return st;
  }
#if MPX_XBOX_TARGET
  ctx->net_ctx.random_bytes = xbox_random_bytes;
#endif
  st = mpx_pcm_ring_init(&ctx->audio_ctx, &out_hal->audio);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
#if MPX_XBOX_TARGET
  /* Before mpx_player_init, which copies the audio vtable. */
  g_xbox_ring_audio = out_hal->audio;
  out_hal->audio.open_pcm = xbox_audio_open;
  ctx->storage_persistent = xbox_storage_mount();
  if (ctx->storage_persistent) {
    out_hal->storage = (MpxStorageHal){ctx, xbox_kv_read, xbox_kv_write,
                                       xbox_kv_delete};
  } else {
    /* No FATX E: partition (or it is full or read-only): tokens last until
     * power-off, and sign-in works the same way. */
    st = mpx_kv_storage_init_ram(&ctx->storage_ctx, &out_hal->storage);
  }
#else
  st = mpx_kv_storage_init_ram(&ctx->storage_ctx, &out_hal->storage);
#endif
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
  st = mpx_player_init(&ctx->media_ctx, out_hal->net, &out_hal->audio,
                       g_xbox_media_buf.net_buf,
                       sizeof(g_xbox_media_buf.net_buf), &out_hal->media);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
  ctx->media_hal = out_hal->media;
  ctx->audio_hal = out_hal->audio;

#if MPX_XBOX_TARGET
  if (!XVideoSetMode(ctx->fb_width, ctx->fb_height, 32, REFRESH_DEFAULT)) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return MPX_ERR_UNSUPPORTED;
  }
  VIDEO_MODE vm = XVideoGetMode();
  if (XVideoGetFB() == NULL || vm.width != (int)ctx->fb_width ||
      vm.height != (int)ctx->fb_height || vm.bpp != 32) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return MPX_ERR_UNSUPPORTED;
  }
  st = xbox_audio_start(ctx);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
  xbox_input_start();
#endif

  out_hal->gfx.ctx = ctx;
  out_hal->gfx.begin_frame = xbox_begin_frame;
  out_hal->gfx.submit_drawlist = xbox_submit_drawlist;
  out_hal->gfx.end_frame = xbox_end_frame;
  out_hal->gfx.upload_texture = xbox_upload_tex;
  out_hal->gfx.destroy_texture = xbox_destroy_tex;

  out_hal->input.ctx = ctx;
  out_hal->input.poll = xbox_input_poll;

  ctx->initialized = true;
  return MPX_OK;
}

MpxStatus mpx_xbox_hal_shutdown(MpxXboxContext *ctx) {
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
#if MPX_XBOX_TARGET
    /* Resets the AC97 (leaving it paused) and drops the DPC callback. */
    XAudioInit(16, 2, NULL, NULL);
    usbh_install_xid_conn_callback(NULL, NULL);
#endif
    ctx->initialized = false;
  }
  return MPX_OK;
}
