/*
 * PlayStation 2 Direct GS DMA/GIF Quad HAL + Hardware IPU MPEG-2 Hook
 * Clean-room MIT C11 implementation (zero malloc).
 */
#include "ps2_hal.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <string.h>

/* Real EE hardware path. Host contract builds (MPX_HOST_CONTRACT_CHECK) keep
 * the portable GIF accounting + software raster and stay honest about input. */
#if defined(_EE) && !defined(MPX_HOST_CONTRACT_CHECK)
#define MPX_PS2_HW 1
#else
#define MPX_PS2_HW 0
#endif

#if defined(_EE)
#include <delaythread.h>
#include <iopcontrol.h>
#include <iopheap.h>
#include <kernel.h>
#include <netman.h>
#include <ps2ip.h>
#endif

#if MPX_PS2_HW
#include <audsrv.h>
#include <dmaKit.h>
#include <gsKit.h>
#include <libpad.h>
#include <loadfile.h>
#include <sbv_patches.h>
#include <sifrpc.h>

/* $(PS2SDK)/iop/irx drivers embedded by the Makefile (bin2c) */
extern unsigned char audsrv_irx[];
extern unsigned int size_audsrv_irx;
extern unsigned char ps2dev9_irx[];
extern unsigned int size_ps2dev9_irx;
extern unsigned char netman_irx[];
extern unsigned int size_netman_irx;
extern unsigned char smap_irx[];
extern unsigned int size_smap_irx;
#endif

/* GS register addresses & GIF A+D tag helpers (EE Hardware Manual) */
#define MPX_GS_REG_PRIM    UINT64_C(0x00)
#define MPX_GS_REG_RGBAQ   UINT64_C(0x01)
#define MPX_GS_REG_XYZ2    UINT64_C(0x05)
#define MPX_GS_REG_SCISSOR UINT64_C(0x40)
#define MPX_GS_PRIM_SPRITE UINT64_C(0x06)

static MpxPlayerBuffer g_ps2_media_buf;

_Static_assert(MPX_PS2_FB_WIDTH == MPX_TIER4_LOGICAL_W &&
                   MPX_PS2_FB_HEIGHT == MPX_TIER4_LOGICAL_H,
               "PS2 framebuffer must match the Tier 4 logical canvas");

/* GS PSMCT32 software raster target. 128-byte alignment matches the EE
 * D-cache line so FlushCache + GIF DMA texture upload never split a line. */
static _Alignas(128) uint32_t
    g_ps2_fb_pixels[(size_t)MPX_PS2_FB_WIDTH * MPX_PS2_FB_HEIGHT];
static _Alignas(128) uint8_t g_ps2_tex_pool[MPX_PS2_TEX_POOL_BYTES];

#if MPX_PS2_HW
enum { MPX_PS2_AUDIO_CHUNK_FRAMES = 1024 };

static GSGLOBAL *g_ps2_gs;
static GSTEXTURE g_ps2_fb_tex;
static _Alignas(256) char g_ps2_pad_buf[256];
static _Alignas(64) int16_t
    g_ps2_pcm_chunk[MPX_PS2_AUDIO_CHUNK_FRAMES * MPX_PS2_AUDIO_CHANNELS];
#endif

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

#if MPX_PS2_HW
/* Restarts the IOP without the drivers a launcher left there, and patches
 * LoadModuleBuffer, which retail BIOSes ship disabled. */
static bool ps2_iop_init(void) {
  SifInitRpc(0);
  while (!SifIopReset("", 0)) {
  }
  while (!SifIopSync()) {
  }
  SifInitRpc(0);
  return SifLoadFileInit() >= 0 && SifInitIopHeap() >= 0 &&
         sbv_patch_enable_lmb() == 0;
}

static bool ps2_load_driver(unsigned char *irx, unsigned int size) {
  int result = 0;
  return SifExecModuleBuffer(irx, size, 0, NULL, &result) >= 0 &&
         (result & 3) != 1 /* NO_RESIDENT_END */;
}

static bool ps2_link_up(void) {
  return NetManIoctl(NETMAN_NETIF_IOCTL_GET_LINK_STATUS, NULL, 0, NULL, 0) ==
         NETMAN_NETIF_ETH_LINK_STATE_UP;
}

static bool ps2_has_address(void) {
  t_ip_info info;
  return ps2ip_getconfig("sm0", &info) >= 0 &&
         info.dhcp_status == DHCP_STATE_BOUND;
}

static bool ps2_wait_for(bool (*ready)(void)) {
  enum { STEP_MS = 100, LIMIT_MS = 10000 };
  for (int waited = 0; waited < LIMIT_MS; waited += STEP_MS) {
    if (ready()) {
      return true;
    }
    (void)DelayThread(STEP_MS * 1000);
  }
  return ready();
}
#endif

/* EE-side lwIP (ps2ip) over NETMAN/SMAP with DHCP. Without a network adapter
 * SMAP does not stay loaded, and NetManInit would wait for it forever. */
static bool ps2_network_init(void) {
#if MPX_PS2_HW
  struct ip4_addr ip, mask, gw;
  t_ip_info info;
  if (!ps2_load_driver(ps2dev9_irx, size_ps2dev9_irx) ||
      !ps2_load_driver(netman_irx, size_netman_irx) ||
      !ps2_load_driver(smap_irx, size_smap_irx) || NetManInit() != 0) {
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
  return ps2_wait_for(ps2_link_up) && ps2_wait_for(ps2_has_address);
#else
  return true; /* host contract build: OS network stack */
#endif
}

#if MPX_PS2_HW
/* gsKit owns the GS: NTSC/PAL interlaced (ROM-detected), PSMCT32 display
 * buffers, plus one PSMCT32 texture in VRAM that mirrors g_ps2_fb_pixels.
 * gsKit_init_global allocates its draw queues inside libgskit; this file
 * itself performs no heap allocation. */
static bool ps2_gs_init(void) {
  GSGLOBAL *gs = gsKit_init_global();
  if (gs == NULL) {
    return false;
  }
  gs->PSM = GS_PSM_CT32;
  gs->PSMZ = GS_PSMZ_16S;
  gs->DoubleBuffering = GS_SETTING_ON;
  gs->ZBuffering = GS_SETTING_OFF;
  gs->PrimAlphaEnable = GS_SETTING_OFF;

  dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC,
              D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
  dmaKit_chan_init(DMA_CHANNEL_GIF);
  gsKit_init_screen(gs);

  memset(&g_ps2_fb_tex, 0, sizeof(g_ps2_fb_tex));
  g_ps2_fb_tex.Width = MPX_PS2_FB_WIDTH;
  g_ps2_fb_tex.Height = MPX_PS2_FB_HEIGHT;
  g_ps2_fb_tex.PSM = GS_PSM_CT32;
  /* SDK boundary: EE newlib uint32_t is unsigned long, gsKit u32 is unsigned
   * int (both 32-bit). gsKit only hands this address to GIF DMA. */
  _Static_assert(sizeof(u32) == sizeof(uint32_t), "GS texel word size");
  g_ps2_fb_tex.Mem = (u32 *)(void *)g_ps2_fb_pixels;
  g_ps2_fb_tex.Filter = GS_FILTER_LINEAR;
  g_ps2_fb_tex.Vram = gsKit_vram_alloc(
      gs, gsKit_texture_size(MPX_PS2_FB_WIDTH, MPX_PS2_FB_HEIGHT, GS_PSM_CT32),
      GSKIT_ALLOC_USERBUFFER);
  if (g_ps2_fb_tex.Vram == GSKIT_ALLOC_ERROR) {
    gsKit_deinit_global(gs);
    return false;
  }

  gsKit_mode_switch(gs, GS_ONESHOT);
  gsKit_set_test(gs, GS_ZTEST_OFF);
  gsKit_clear(gs, GS_SETREG_RGBAQ(0, 0, 0, 0, 0));
  g_ps2_gs = gs;
  return true;
}

/* SIO2MAN + PADMAN from boot ROM pair with libpad (ps2sdk samples/rpc/pad).
 * padInit spins on SifBindRpc, so it must only run once PADMAN loaded. */
static bool ps2_pad_init(void) {
  if (SifLoadModule("rom0:SIO2MAN", 0, NULL) < 0 ||
      SifLoadModule("rom0:PADMAN", 0, NULL) < 0) {
    return false;
  }
  if (padInit(0) != 1) {
    return false;
  }
  return padPortOpen(0, 0, g_ps2_pad_buf) != 0;
}

static bool ps2_audio_set_format(MpxPs2Context *ctx, uint32_t rate_hz,
                                 uint8_t channels) {
  struct audsrv_fmt_t fmt;
  fmt.freq = (int)rate_hz;
  fmt.bits = 16;
  fmt.channels = (int)channels;
  if (audsrv_set_format(&fmt) != 0) {
    return false;
  }
  ctx->audio_rate_hz = rate_hz;
  ctx->audio_channels = channels;
  return true;
}

/* rom0:LIBSD + embedded audsrv.irx, then a 48 kHz / 16-bit / stereo stream. */
static bool ps2_audio_init(MpxPs2Context *ctx) {
  if (SifLoadModule("rom0:LIBSD", 0, NULL) < 0 ||
      !ps2_load_driver(audsrv_irx, size_audsrv_irx)) {
    return false;
  }
  if (audsrv_init() != 0) {
    return false;
  }
  if (!ps2_audio_set_format(ctx, MPX_PS2_AUDIO_RATE_HZ,
                            MPX_PS2_AUDIO_CHANNELS)) {
    (void)audsrv_quit();
    return false;
  }
  (void)audsrv_set_volume(MAX_VOLUME);
  return true;
}

/* Moves queued PCM from the shared ring into the audsrv IOP ring without
 * overrunning it; frames that do not fit stay queued for the next frame. */
static void ps2_audio_drain(MpxPs2Context *ctx) {
  MpxPcmRingAudio *ring = &ctx->audio_ctx;
  if (!ctx->audio_ready || !ring->open || ring->channels == 0u) {
    return;
  }
  if ((ring->sample_rate_hz != ctx->audio_rate_hz ||
       ring->channels != ctx->audio_channels) &&
      !ps2_audio_set_format(ctx, ring->sample_rate_hz, ring->channels)) {
    return;
  }
  size_t frame_bytes = (size_t)ring->channels * sizeof(int16_t);
  for (;;) {
    int avail = audsrv_available();
    if (avail <= 0 || (size_t)avail < frame_bytes) {
      return;
    }
    size_t max_frames = (size_t)avail / frame_bytes;
    if (max_frames > MPX_PS2_AUDIO_CHUNK_FRAMES) {
      max_frames = MPX_PS2_AUDIO_CHUNK_FRAMES;
    }
    size_t frames = mpx_pcm_ring_pop(ring, g_ps2_pcm_chunk, max_frames);
    if (frames == 0u) {
      return;
    }
    (void)audsrv_play_audio((const char *)g_ps2_pcm_chunk,
                            (int)(frames * frame_bytes));
  }
}

/* DualShock analog axis 0..255 (128 = centre) -> signed full-scale int16 */
static int16_t ps2_axis_to_i16(int centred) {
  int32_t v = (int32_t)centred * 256;
  if (v > INT16_MAX) {
    v = INT16_MAX;
  } else if (v < INT16_MIN) {
    v = INT16_MIN;
  }
  return (int16_t)v;
}
#endif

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

  /* The GIF A+D ring stays the GS packet accounting record. Pixels come from
   * the full software raster below: gsKit owns the GIF DMA channel on EE and
   * scans g_ps2_fb_pixels out as one textured sprite in end_frame. */
  MpxFbTarget target = {ctx->fb_pixels,
                        ctx->fb_width,
                        ctx->fb_height,
                        ctx->fb_stride_px,
                        MPX_FB_PIX_PS2_ABGR8888,
                        true};
  return mpx_fb_render_drawlist(&ctx->fb_renderer, &target, list);
}

static MpxStatus ps2_end_frame(void *vctx) {
  MpxPs2Context *ctx = (MpxPs2Context *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if MPX_PS2_HW
  if (ctx->gs_ready) {
    GSGLOBAL *gs = g_ps2_gs;
    FlushCache(0); /* write back EE D-cache before GIF DMA reads fb_pixels */
    gsKit_texture_upload(gs, &g_ps2_fb_tex);
    gsKit_prim_sprite_texture_3d(
        gs, &g_ps2_fb_tex, 0.0f, 0.0f, 0, 0.0f, 0.0f, (float)gs->Width,
        (float)gs->Height, 0, (float)MPX_PS2_FB_WIDTH,
        (float)MPX_PS2_FB_HEIGHT, GS_SETREG_RGBAQ(0x80, 0x80, 0x80, 0x80, 0));
    gsKit_queue_exec(gs);
    gsKit_sync_flip(gs);
  }
  ps2_audio_drain(ctx);
#endif
  ctx->fb_frames_presented += 1u;
  return MPX_OK;
}

static MpxStatus ps2_upload_tex(void *vctx, uint32_t id, uint16_t w, uint16_t h,
                                const uint8_t *px, size_t n) {
  MpxPs2Context *ctx = (MpxPs2Context *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  return mpx_fb_upload_texture(&ctx->fb_renderer, id, w, h, px, n);
}

static MpxStatus ps2_destroy_tex(void *vctx, uint32_t id) {
  MpxPs2Context *ctx = (MpxPs2Context *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  return mpx_fb_destroy_texture(&ctx->fb_renderer, id);
}

static MpxStatus ps2_input_poll(void *vctx, MpxInputState *out) {
  MpxPs2Context *ctx = (MpxPs2Context *)vctx;
  if (ctx == NULL || out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(out, 0, sizeof(*out));
#if MPX_PS2_HW
  if (!ctx->pad_ready) {
    /* SIO2MAN/PADMAN failed to load or padPortOpen was refused at init. */
    ctx->last_buttons_held = 0u;
    return MPX_ERR_IO;
  }
  int state = padGetState(0, 0);
  if (state != PAD_STATE_STABLE && state != PAD_STATE_FINDCTP1) {
    /* Unplugged or mid-handshake: no input, re-lock analog on reconnect. */
    if (state == PAD_STATE_DISCONN) {
      ctx->pad_analog_locked = false;
    }
    ctx->last_buttons_held = 0u;
    return MPX_OK;
  }
  if (!ctx->pad_analog_locked && state == PAD_STATE_STABLE) {
    /* Digital pads report no mode table; only DualShock gets the lock. */
    if (padInfoMode(0, 0, PAD_MODETABLE, -1) <= 0 ||
        padSetMainMode(0, 0, PAD_MMODE_DUALSHOCK, PAD_MMODE_LOCK) == 1) {
      ctx->pad_analog_locked = true;
    }
  }
  struct padButtonStatus pad;
  if (padRead(0, 0, &pad) == 0) {
    ctx->last_buttons_held = 0u;
    return MPX_OK;
  }
  uint32_t btns = 0xFFFFu ^ (uint32_t)pad.btns; /* active-low on the wire */
  int sx = 0;
  int sy = 0;
  if ((pad.mode >> 4) == 0x7) { /* DualShock analog report */
    sx = (int)pad.ljoy_h - 128;
    sy = 128 - (int)pad.ljoy_v; /* PS2 reports up as 0; MPX up is + */
  }
  uint32_t mapped = 0u;
  if ((btns & PAD_UP) || sy > 48) mapped |= MPX_BTN_UP;
  if ((btns & PAD_DOWN) || sy < -48) mapped |= MPX_BTN_DOWN;
  if ((btns & PAD_LEFT) || sx < -48) mapped |= MPX_BTN_LEFT;
  if ((btns & PAD_RIGHT) || sx > 48) mapped |= MPX_BTN_RIGHT;
  if (btns & PAD_CROSS) mapped |= MPX_BTN_ACCEPT;
  if (btns & PAD_CIRCLE) mapped |= MPX_BTN_BACK;
  if (btns & (PAD_TRIANGLE | PAD_START)) mapped |= MPX_BTN_PLAY_PAUSE;
  if (btns & PAD_SELECT) mapped |= MPX_BTN_MENU;
  if (btns & PAD_L1) mapped |= MPX_BTN_L1;
  if (btns & PAD_R1) mapped |= MPX_BTN_R1;
  out->buttons_held = mapped;
  out->buttons_pressed = mapped & ~ctx->last_buttons_held;
  ctx->last_buttons_held = mapped;
  out->stick_x = ps2_axis_to_i16(sx);
  out->stick_y = ps2_axis_to_i16(sy);
  return MPX_OK;
#else
  /* Host contract build has no DualShock 2 controller SDK. */
  return MPX_ERR_UNSUPPORTED;
#endif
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

#if MPX_PS2_HW
  /* IOP RPC for NETMAN, PADMAN, LIBSD and audsrv */
  ctx->network_ready = ps2_iop_init() && ps2_network_init();
#else
  ctx->network_ready = ps2_network_init();
#endif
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

  ctx->fb_pixels = g_ps2_fb_pixels;
  ctx->fb_stride_px = MPX_PS2_FB_WIDTH;
  mpx_fb_renderer_init(&ctx->fb_renderer, g_ps2_tex_pool,
                       sizeof(g_ps2_tex_pool));

#if MPX_PS2_HW
  ctx->gs_ready = ps2_gs_init();
  ctx->pad_ready = ps2_pad_init();
  ctx->audio_ready = ps2_audio_init(ctx);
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
#if MPX_PS2_HW
    if (ctx->audio_ready) {
      (void)audsrv_quit();
      ctx->audio_ready = false;
    }
    if (ctx->pad_ready) {
      (void)padPortClose(0, 0);
      (void)padEnd();
      ctx->pad_ready = false;
    }
    if (ctx->gs_ready) {
      gsKit_deinit_global(g_ps2_gs);
      g_ps2_gs = NULL;
      ctx->gs_ready = false;
    }
#endif
    ctx->initialized = false;
  }
  return MPX_OK;
}
