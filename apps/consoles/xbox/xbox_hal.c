/*
 * Original Xbox nxdk HAL: NV2A quads, XID gamepads, AC97 XAudio PCM and FATX
 * storage. Clean-room MIT C11 implementation (zero malloc).
 */
#include "xbox_hal.h"
#include "../shared/mpx_console_audio.h"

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
#include <lwip/dhcp.h>
#include <lwip/netifapi.h>
#include <lwip/prot/dhcp.h>
#include <nvnetdrv.h>
#include <nxdk/net.h>
#include <xboxkrnl/xboxkrnl.h>
#include "xbox_gpu.h"
#else
#define MPX_XBOX_TARGET 0
#endif

enum { XBOX_FALLBACK_DIM = 64 };

static MpxPlayerBuffer g_xbox_media_buf;
static uint8_t g_xbox_sheet[MPX_DC_SHEET_W * MPX_DC_SHEET_H];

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

static MpxStatus xbox_store_texture(MpxXboxContext *ctx, uint8_t slot,
                                    uint32_t id, uint16_t w, uint16_t h,
                                    const uint8_t *rgba) {
#if MPX_XBOX_TARGET
  MpxStatus st = mpx_xbox_gpu_store(slot, w, h, rgba);
  if (st != MPX_OK) {
    return st;
  }
#else
  (void)rgba;
#endif
  ctx->quads.textures[slot] = (MpxDcTexture){true, id, w, h, w, h};
  return MPX_OK;
}

/* Bakes the placeholder art the software renderer paints for unknown ids. */
static MpxStatus xbox_bake_fallback_art(MpxXboxContext *ctx) {
  static MpxDrawList list;
  static uint32_t pixels[XBOX_FALLBACK_DIM * XBOX_FALLBACK_DIM];
  static MpxFbRenderer renderer;
  mpx_fb_renderer_init(&renderer, NULL, 0u);
  const MpxFbTarget target = {pixels,
                              XBOX_FALLBACK_DIM,
                              XBOX_FALLBACK_DIM,
                              XBOX_FALLBACK_DIM,
                              MPX_FB_PIX_ABGR8888,
                              true};
  const MpxRect full = {0, 0, XBOX_FALLBACK_DIM, XBOX_FALLBACK_DIM};
  for (uint8_t i = 0u; i < MPX_DC_FALLBACK_SLOTS; ++i) {
    memset(&list, 0, sizeof(list));
    list.layout.viewport = full;
    list.cmd_count = 1u;
    list.cmds[0].type = (uint8_t)MPX_DRAW_TEXTURE_QUAD;
    list.cmds[0].rect = full;
    list.cmds[0].color = UINT32_C(0xFFFFFFFF);
    list.cmds[0].data.texture_quad.texture_id = i < 8u ? i : 1000u + (i - 8u);
    MpxStatus st = mpx_fb_render_drawlist(&renderer, &target, &list);
    if (st == MPX_OK) {
      st = xbox_store_texture(ctx, (uint8_t)(MPX_DC_TEX_FALLBACK + i), 0u,
                              XBOX_FALLBACK_DIM, XBOX_FALLBACK_DIM,
                              (const uint8_t *)pixels);
    }
    if (st != MPX_OK) {
      return st;
    }
  }
  return MPX_OK;
}

static MpxStatus xbox_begin_frame(void *vctx, MpxRect *out_vp) {
  MpxXboxContext *ctx = (MpxXboxContext *)vctx;
  if (ctx == NULL || out_vp == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->quads.quad_count = 0u;
  ctx->quads.video_planes = 0u;
  mpx_cjk_sheet_next(&ctx->quads.cjk);
  *out_vp = (MpxRect){0, 0, MPX_DC_FB_WIDTH, MPX_DC_FB_HEIGHT};
  return MPX_OK;
}

#if MPX_XBOX_TARGET && defined(MPX_XBOX_CODECS)
static MpxDcMedia g_xbox_media;
static MpxDcVideoFrame g_xbox_picture;

static uint64_t xbox_now_us(void) {
  LARGE_INTEGER count, hz;
  if (!QueryPerformanceCounter(&count) || !QueryPerformanceFrequency(&hz)) {
    return 0u;
  }
  const uint64_t ticks = (uint64_t)count.QuadPart;
  const uint64_t rate = (uint64_t)hz.QuadPart;
  return ticks / rate * UINT64_C(1000000) +
         ticks % rate * UINT64_C(1000000) / rate;
}

/* Decodes up to the playback position and publishes the picture that is due. */
static const MpxDcVideoFrame *xbox_pull_video(MpxXboxContext *ctx) {
  MpxDcTexture *t = &ctx->quads.textures[MPX_DC_TEX_VIDEO];
  const uint32_t lag_ms = (uint32_t)ctx->sound_lag_q4 / 16u;
  *t = (MpxDcTexture){
      .in_use = ctx->media_ctx.state != MPX_PLAYER_IDLE &&
                mpx_dc_media_pull(&g_xbox_media,
                                  mpx_player_heard_ms(&ctx->media_ctx, lag_ms),
                                  &g_xbox_picture) == MPX_OK};
  if (!t->in_use) {
    return NULL;
  }
  t->width = t->tex_w = g_xbox_picture.width;
  t->height = t->tex_h = g_xbox_picture.height;
  ctx->quads.video_aspect_w = g_xbox_picture.aspect_w;
  ctx->quads.video_aspect_h = g_xbox_picture.aspect_h;
  return &g_xbox_picture;
}

static MpxStatus (*g_xbox_player_open)(void *, MpxMediaKind, const char *,
                                       uint64_t);
static MpxStatus (*g_xbox_player_close)(void *);

/* Asks the server for a transcode this console can decode in time. */
static MpxStatus xbox_media_open(void *player, MpxMediaKind kind,
                                 const char *url, uint64_t start_ms) {
  static char capped[MPX_HLS_URI_MAX];
  MpxStatus st = mpx_dc_media_cap_url(url, capped, sizeof(capped));
  mpx_dc_media_reset(&g_xbox_media);
  return st == MPX_OK ? g_xbox_player_open(player, kind, capped, start_ms) : st;
}

static MpxStatus xbox_media_close(void *player) {
  MpxStatus st = g_xbox_player_close(player);
  mpx_dc_media_reset(&g_xbox_media);
  return st;
}
#endif

static MpxStatus xbox_submit_drawlist(void *vctx, const MpxDrawList *list) {
  MpxXboxContext *ctx = (MpxXboxContext *)vctx;
  if (ctx == NULL || list == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxStatus st = mpx_drawlist_validate_safe_area(list);
  if (st != MPX_OK) {
    return st;
  }
#if MPX_XBOX_TARGET && defined(MPX_XBOX_CODECS)
  ctx->picture = xbox_pull_video(ctx);
#endif
  return mpx_dc_quads_append(&ctx->quads, list);
}

#if MPX_XBOX_TARGET
enum {
  /* 170 ms, for sound to go on while a frame takes longer than usual. What
   * waits in the ring instead is out of reach then. */
  XBOX_AUDIO_BUFFERS = 8,
  XBOX_AUDIO_DESCRIPTORS = 32, /* nxdk's ring, used in order */
  XBOX_AUDIO_FRAMES = 1024, /* 21.3 ms at 48 kHz */
  XBOX_AUDIO_BYTES = XBOX_AUDIO_FRAMES * 2 * (int)sizeof(int16_t)
};
_Static_assert(XBOX_AUDIO_BYTES <= 0xFFFF,
               "XAudioProvideSamples takes an unsigned short byte length");

/* Physically contiguous write-combined AC97 DMA buffers, allocated once from
 * the kernel (not the C heap) and reused across HAL re-inits. */
static int16_t *g_xbox_audio_dma[XBOX_AUDIO_BUFFERS];
static MpxAudioHal g_xbox_ring_audio;

/* Buffers the analog output has yet to finish. nxdk's callback also waits for
 * the S/PDIF copy, and xemu never plays that, so it would never come. */
static uint32_t xbox_audio_queued(const MpxXboxContext *ctx) {
  enum { PCM_OUT_CIV = 0x114, PCM_OUT_SR = 0x116, SR_HALTED = 1 };
  const volatile uint8_t *ac97 = (const volatile uint8_t *)0xFEC00000u;
  return (ac97[PCM_OUT_SR] & SR_HALTED) != 0
             ? 0u
             : (ctx->audio_submitted - ac97[PCM_OUT_CIV]) %
                   XBOX_AUDIO_DESCRIPTORS;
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
  ctx->audio_submitted += 1u;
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
  XAudioInit(16, 2, NULL, NULL);
  /* Prime all but one buffer with silence; end_frame fills the spare. */
  ctx->audio_submitted = 0u;
  for (size_t i = 0u; i + 1u < XBOX_AUDIO_BUFFERS; ++i) {
    memset(g_xbox_audio_dma[i], 0, XBOX_AUDIO_BYTES);
    xbox_audio_queue(ctx, g_xbox_audio_dma[i]);
  }
  XAudioPlay();
  return MPX_OK;
}

/* Frames of sound between the newest one decoded and the one being heard. */
static uint32_t xbox_audio_lag(const MpxXboxContext *ctx) {
  enum { PCM_OUT_PICB = 0x118 }; /* samples left of the current buffer */
  const volatile uint16_t *left =
      (const volatile uint16_t *)(0xFEC00000u + PCM_OUT_PICB);
  const MpxPcmRingAudio *ring = &ctx->audio_ctx;
  const uint32_t waiting =
      atomic_load_explicit(&ring->write_pos, memory_order_relaxed) -
      atomic_load_explicit(&ring->read_pos, memory_order_relaxed);
  const uint32_t queued = xbox_audio_queued(ctx);
  return waiting +
         (queued == 0u ? 0u : (queued - 1u) * XBOX_AUDIO_FRAMES + *left / 2u);
}

/* Refills every buffer that has played, with silence where there is no sound,
 * so that the DMA goes on. */
static void xbox_audio_pump(MpxXboxContext *ctx) {
  /* Counted: a halted device reports an empty queue however much it is given. */
  for (uint32_t fill = 0u; fill < XBOX_AUDIO_BUFFERS &&
                           xbox_audio_queued(ctx) < XBOX_AUDIO_BUFFERS;
       ++fill) {
    int16_t *buf =
        g_xbox_audio_dma[ctx->audio_submitted % XBOX_AUDIO_BUFFERS];
    const size_t frames =
        mpx_audio_next_grain(&ctx->audio_ctx, buf, (size_t)XBOX_AUDIO_FRAMES);
    if (ctx->media_ctx.state == MPX_PLAYER_PLAYING) {
      ctx->sound_padded += (uint32_t)(XBOX_AUDIO_FRAMES - frames);
    }
    for (size_t i = 0u; i < frames * 2u; ++i) {
      ctx->sound_heard += buf[i] != 0;
    }
    xbox_audio_queue(ctx, buf);
  }
  /* Smoothed, for the picture not to shake when a buffer changes hands. */
  const int32_t lag_q4 = (int32_t)(xbox_audio_lag(ctx) * 16u / 48u);
  ctx->sound_lag_q4 += (lag_q4 - ctx->sound_lag_q4) / 8;
}
#endif

static MpxStatus xbox_end_frame(void *vctx) {
  MpxXboxContext *ctx = (MpxXboxContext *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if MPX_XBOX_TARGET
  mpx_xbox_gpu_present(&ctx->quads, ctx->picture);
  xbox_audio_pump(ctx);
#endif
  ctx->frames_presented += 1u;
  return MPX_OK;
}

static MpxStatus xbox_upload_tex(void *vctx, uint32_t id, uint16_t w,
                                 uint16_t h, const uint8_t *px, size_t n) {
  MpxXboxContext *ctx = (MpxXboxContext *)vctx;
  if (ctx == NULL || id == 0u || px == NULL || w == 0u || h == 0u ||
      n / 4u / w < h) {
    return MPX_ERR_INVALID_ARG;
  }
  uint8_t slot = MPX_DC_TEX_FALLBACK;
  for (uint8_t i = MPX_DC_TEX_ART; i < MPX_DC_TEX_FALLBACK; ++i) {
    const MpxDcTexture *t = &ctx->quads.textures[i];
    if (t->in_use && t->texture_id == id) {
      slot = i;
      break;
    }
    if (!t->in_use && slot == MPX_DC_TEX_FALLBACK) {
      slot = i;
    }
  }
  return slot == MPX_DC_TEX_FALLBACK
             ? MPX_ERR_CAPACITY
             : xbox_store_texture(ctx, slot, id, w, h, px);
}

static MpxStatus xbox_destroy_tex(void *vctx, uint32_t id) {
  MpxXboxContext *ctx = (MpxXboxContext *)vctx;
  if (ctx == NULL || id == 0u) {
    return MPX_ERR_INVALID_ARG;
  }
  for (uint8_t i = MPX_DC_TEX_ART; i < MPX_DC_TEX_FALLBACK; ++i) {
    MpxDcTexture *t = &ctx->quads.textures[i];
    if (t->in_use && t->texture_id == id) {
      memset(t, 0, sizeof(*t));
      return MPX_OK;
    }
  }
  return MPX_ERR_NOT_FOUND;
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

#if MPX_XBOX_TARGET
extern struct netif *g_pnetif; /* nxdk's own */

/* nxNetInit(NULL) starts lwIP on the NIC and waits ten seconds for an address. lwIP
 * goes on asking after that, but after each request for longer, up to a minute. */
static DWORD WINAPI xbox_net_start(void *arg) {
  enum { STEP_MS = 250, AGAIN_MS = 5000, ASK_MS = 10000, ADDRESS_MS = 15000 };
  MpxXboxContext *ctx = (MpxXboxContext *)arg;
  int answer = nxNetInit(NULL);
  /* It may only be started again while lwIP has not been. */
  while (answer == -1 && g_pnetif == NULL) {
    ctx->network_code = answer;
    ctx->network_fault = MPX_REACH_NO_NETWORK;
    Sleep(AGAIN_MS);
    answer = nxNetInit(NULL);
  }
  ctx->network_code = answer;
  if (answer == -1) {
    ctx->network_fault = MPX_REACH_NO_ADAPTER;
    return 0;
  }
  uint32_t linked_ms = ASK_MS;
  while (answer != 0 && !dhcp_supplied_address(g_pnetif)) {
    if (!nvnetdrv_is_link_up()) {
      linked_ms = 0u;
      ctx->network_fault = MPX_REACH_NO_CABLE;
    } else {
      linked_ms += STEP_MS;
      if (linked_ms >= ADDRESS_MS) {
        ctx->network_fault = MPX_REACH_NO_ADDRESS;
      }
      if (linked_ms % ASK_MS == 0u &&
          netif_dhcp_data(g_pnetif)->state == DHCP_STATE_SELECTING) {
        (void)netifapi_dhcp_start(g_pnetif); /* Nobody has answered yet. */
      }
    }
    Sleep(STEP_MS);
  }
  ctx->network_ready = true;
  return 0;
}
#endif

MpxStatus mpx_xbox_hal_init(MpxXboxContext *ctx, MpxPlatformHal *out_hal) {
  if (ctx == NULL || out_hal == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(ctx, 0, sizeof(*ctx));
  memset(out_hal, 0, sizeof(*out_hal));
  MpxStatus st = mpx_dc_quads_init(&ctx->quads, g_xbox_sheet);
  if (st != MPX_OK) {
    return st;
  }
#if MPX_XBOX_TARGET
  if (!XVideoSetMode(MPX_DC_FB_WIDTH, MPX_DC_FB_HEIGHT, 32, REFRESH_DEFAULT)) {
    return MPX_ERR_UNSUPPORTED;
  }
  ctx->quads.wide = (XVideoGetEncoderSettings() & VIDEO_WIDESCREEN) != 0u;
  st = mpx_xbox_gpu_start(g_xbox_sheet);
  if (st != MPX_OK) {
    return st;
  }
  ctx->quads.store_cell = mpx_xbox_gpu_store_cell;
#endif
  st = xbox_bake_fallback_art(ctx);
  if (st != MPX_OK) {
    return st;
  }

#if MPX_XBOX_TARGET
  /* The link and DHCP take seconds. main.c draws meanwhile. */
  HANDLE starts = CreateThread(NULL, 0, xbox_net_start, ctx, 0, NULL);
  if (starts == NULL) {
    return MPX_ERR_CAPACITY;
  }
  (void)CloseHandle(starts);
#else
  ctx->network_ready = true; /* host contract build: OS network stack */
#endif
  st = mpx_sock_net_init(&ctx->net_ctx, 5000u, &out_hal->net);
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
                                       xbox_kv_delete, false, NULL};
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
  ctx->media_ctx.stretches_sound = true; /* xbox_audio_pump does. */
  ctx->media_hal = out_hal->media;
  ctx->audio_hal = out_hal->audio;

#if MPX_XBOX_TARGET
#ifdef MPX_XBOX_CODECS
  st = mpx_dc_media_attach(&g_xbox_media, &ctx->media_ctx, xbox_now_us);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
  g_xbox_player_open = out_hal->media.open_stream;
  g_xbox_player_close = out_hal->media.close;
  out_hal->media.open_stream = xbox_media_open;
  out_hal->media.close = xbox_media_close;
  ctx->media_hal = out_hal->media;
#endif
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

const MpxDcMedia *mpx_xbox_hal_media(void) {
#if MPX_XBOX_TARGET && defined(MPX_XBOX_CODECS)
  return &g_xbox_media;
#else
  return NULL;
#endif
}

MpxStatus mpx_xbox_hal_decoder_status(void) {
#if MPX_XBOX_TARGET && defined(MPX_XBOX_CODECS)
  return g_xbox_media.status;
#else
  return MPX_OK;
#endif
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
    /* Resets the AC97, leaving it paused. */
    XAudioInit(16, 2, NULL, NULL);
    usbh_install_xid_conn_callback(NULL, NULL);
    mpx_xbox_gpu_stop();
#endif
    ctx->initialized = false;
  }
  return MPX_OK;
}
