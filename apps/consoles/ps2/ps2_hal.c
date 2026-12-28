/*
 * PlayStation 2 Direct GS DMA/GIF Quad HAL + Hardware IPU MPEG-2 Hook
 * Clean-room MIT C11 implementation (zero malloc).
 */
#include "ps2_hal.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"
#include "../dreamcast/dreamcast_jitter.h"
#include "../shared/mpx_console_audio.h"
#include "../shared/mpx_console_bands.h"
#include "../shared/mpx_console_tls.h"

#include <stdio.h>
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
#include <timer.h>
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
enum {
  MPX_PS2_AUDIO_CHUNK_FRAMES = 512,
  /* Lower numbers run first. Sound only wakes to refill the queue. */
  MPX_PS2_MAIN_PRIORITY = 0x40,
  MPX_PS2_AUDIO_PRIORITY = 0x30,
  /* The largest picture the decoder accepts (MPX_CODEC_MAX_W and _H). */
  MPX_PS2_VIDEO_W = 256,
  MPX_PS2_VIDEO_H = 192
};

static GSGLOBAL *g_ps2_gs;
/* The GS scales video, which would take the EE most of a frame. */
static MpxBands g_ps2_bands;
static bool g_ps2_gs_video = true; /* The GS shows the film, not the EE. */
static GSTEXTURE g_ps2_video_tex;
static _Alignas(128) uint32_t
    g_ps2_video_pixels[(size_t)MPX_PS2_VIDEO_W * MPX_PS2_VIDEO_H];
static uint64_t g_ps2_video_pts = UINT64_MAX;
/* Sound has its own thread, so a slow frame or download is not heard. */
static _Alignas(16) uint8_t g_ps2_audio_stack[8192];
static int g_ps2_audio_lock = -1;
static MpxAudioHal g_ps2_ring; /* the ring's own functions */
static GSTEXTURE g_ps2_fb_tex;
static _Alignas(256) char g_ps2_pad_buf[256];
static _Alignas(64) int16_t
    g_ps2_pcm_chunk[MPX_PS2_AUDIO_CHUNK_FRAMES * MPX_PS2_AUDIO_CHANNELS];
#endif

#if defined(_EE)
uint64_t mpx_ps2_now_us(void *ctx) {
  (void)ctx;
  const uint64_t now = GetTimerSystemTime();
  return now / kBUSCLK * UINT64_C(1000000) +
         now % kBUSCLK * UINT64_C(1000000) / kBUSCLK;
}

static uint32_t ps2_cycles(void) {
  uint32_t count;
  __asm__ volatile("mfc0 %0, $9" : "=r"(count));
  return count;
}

/* splitmix64 over a cycle counter. Only feeds WebSocket nonces and masks; TLS
 * draws from mpx_console_entropy(). */
static MpxStatus ps2_random_bytes(uint8_t *out, size_t len) {
  static uint64_t state;
  if (out == NULL && len != 0u) {
    return MPX_ERR_INVALID_ARG;
  }
  const uint32_t count = ps2_cycles();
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

#if MPX_PS2_HW && defined(MPX_ENABLE_TLS)
#include <mbedtls/sha256.h>

/* Cycles until the next scanline starts. The picture and the processor run
 * from clocks of their own, so this varies from line to line. */
static bool ps2_scanline_cycles(uint32_t *out) {
  enum { HSYNC = 1u << 2, TIMEOUT_CYCLES = 294912 /* 1 ms; a line is 64 us */ };
  volatile uint64_t *const csr = (volatile uint64_t *)0x12001000u; /* GS */
  const uint32_t begin = ps2_cycles();
  *csr = HSYNC; /* Writing the bit clears it. */
  while ((*csr & HSYNC) == 0u) {
    if (ps2_cycles() - begin > TIMEOUT_CYCLES) {
      return false;
    }
  }
  *out = ps2_cycles() - begin;
  return true;
}

/* The console has no random generator: hash timing jitter, and fail when the
 * scanlines look stuck. The other processor's timing is mixed in on top and
 * counts for nothing. */
MpxStatus mpx_console_entropy(uint8_t *out, size_t len) {
  /* The other processor's memory, uncached. A read waits for its bus. */
  const volatile uint32_t *const iop = (const volatile uint32_t *)0xbc000000u;
  uint8_t digest[32];
  mbedtls_sha256_context hash;
  mbedtls_sha256_init(&hash);
  bool ok = mbedtls_sha256_starts(&hash, 0) == 0;
  MpxDcJitter health = {0};
  for (int i = 0; ok && i < MPX_DC_JITTER_SAMPLES; ++i) {
    uint32_t raw[3];
    ok = ps2_scanline_cycles(&raw[0]);
    const uint32_t begin = ps2_cycles();
    raw[1] = *iop;
    raw[2] = ps2_cycles() - begin;
    ok = ok && mpx_dc_jitter_add(&health, raw[0]) &&
         mbedtls_sha256_update(&hash, (const uint8_t *)raw, sizeof(raw)) == 0;
  }
  ok = ok && mbedtls_sha256_finish(&hash, digest) == 0;
  mbedtls_sha256_free(&hash);
  for (size_t i = 0u; ok && i < len; i += sizeof(digest)) {
    /* Mbed TLS asks for up to 128 bytes at once: stretch, but claim no more. */
    memcpy(out + i, digest, len - i < sizeof(digest) ? len - i : sizeof(digest));
    ok = mbedtls_sha256(digest, sizeof(digest), digest, 0) == 0;
  }
  memset(digest, 0, sizeof(digest));
  return ok ? MPX_OK : MPX_ERR_IO;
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

  g_ps2_video_tex = g_ps2_fb_tex;
  g_ps2_video_tex.Width = MPX_PS2_VIDEO_W;
  g_ps2_video_tex.Height = MPX_PS2_VIDEO_H;
  g_ps2_video_tex.Mem = (u32 *)(void *)g_ps2_video_pixels;
  g_ps2_video_tex.Vram = gsKit_vram_alloc(
      gs, gsKit_texture_size(MPX_PS2_VIDEO_W, MPX_PS2_VIDEO_H, GS_PSM_CT32),
      GSKIT_ALLOC_USERBUFFER);
  if (g_ps2_video_tex.Vram == GSKIT_ALLOC_ERROR) {
    g_ps2_gs_video = false; /* The EE scales it after all. */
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

static void ps2_audio_main(void *arg) {
  MpxPs2Context *ctx = arg;
  bool started = false;
  for (;;) {
    (void)WaitSema(g_ps2_audio_lock);
    const bool open = ctx->audio_ctx.open;
    mpx_audio_next_grain(&ctx->audio_ctx, g_ps2_pcm_chunk,
                         MPX_PS2_AUDIO_CHUNK_FRAMES, &started);
    (void)SignalSema(g_ps2_audio_lock);
    if (!open) {
      (void)DelayThread(20 * 1000);
      continue;
    }
    /* Returns when the driver has room, which paces this thread. */
    (void)audsrv_wait_audio(sizeof(g_ps2_pcm_chunk));
    (void)audsrv_play_audio((const char *)g_ps2_pcm_chunk,
                            sizeof(g_ps2_pcm_chunk));
  }
}

static MpxStatus ps2_open_pcm(void *ring, uint32_t rate, uint8_t channels) {
  (void)WaitSema(g_ps2_audio_lock);
  MpxStatus st = g_ps2_ring.open_pcm(ring, rate, channels);
  (void)SignalSema(g_ps2_audio_lock);
  return st;
}

static MpxStatus ps2_close_pcm(void *ring) {
  (void)WaitSema(g_ps2_audio_lock);
  MpxStatus st = g_ps2_ring.close(ring);
  (void)SignalSema(g_ps2_audio_lock);
  return st;
}

/* The console is switched off to leave, so the thread never ends. */
static bool ps2_audio_start(MpxPs2Context *ctx, MpxAudioHal *hal) {
  ee_sema_t sema = {.init_count = 1, .max_count = 1};
  ee_thread_t thread = {.func = __extension__(void *) ps2_audio_main,
                        .stack = g_ps2_audio_stack,
                        .stack_size = sizeof(g_ps2_audio_stack),
                        .gp_reg = &_gp,
                        .initial_priority = MPX_PS2_AUDIO_PRIORITY};
  g_ps2_audio_lock = CreateSema(&sema);
  const int id = g_ps2_audio_lock >= 0 ? CreateThread(&thread) : -1;
  if (id < 0 || StartThread(id, ctx) < 0) {
    return false;
  }
  g_ps2_ring = *hal;
  hal->open_pcm = ps2_open_pcm;
  hal->close = ps2_close_pcm;
  return true;
}

/* To the GS's 32-bit format, at the picture's own size. */
static void ps2_convert_video(const MpxFbVideoFrame *f) {
  static int32_t luma[256];
  /* The strongest blue reaches 19 + 271 below 0. */
  enum { BELOW = 320 };
  static uint8_t clamped[BELOW + 768]; /* clamped[BELOW + v] */
  if (clamped[BELOW + 767] == 0u) {
    for (int i = 0; i < 256; ++i) {
      luma[i] = ((i - 16) * 298 + 128) >> 8;
    }
    for (int i = 0; i < BELOW + 768; ++i) {
      const int v = i - BELOW;
      clamped[i] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
  }
  const MpxYuvGains k = mpx_yuv_gains(f->bt709, false);
  for (uint32_t y = 0u; y < f->height; ++y) {
    const uint8_t *row = f->y_or_rgba + (size_t)y * f->y_stride;
    const uint8_t *u = f->u_plane + (size_t)(y >> 1) * f->uv_stride;
    const uint8_t *v = f->v_plane + (size_t)(y >> 1) * f->uv_stride;
    uint32_t *out = g_ps2_video_pixels + (size_t)y * MPX_PS2_VIDEO_W;
    for (uint32_t x = 0u; x < f->width; x += 2u) {
      const int32_t d = u[x >> 1] - 128, e = v[x >> 1] - 128;
      const uint8_t *r = clamped + BELOW + ((k.rv * e) >> 8);
      const uint8_t *g = clamped + BELOW - ((k.gu * d + k.gv * e) >> 8);
      const uint8_t *b = clamped + BELOW + ((k.bu * d) >> 8);
      for (uint32_t i = x; i < x + 2u && i < f->width; ++i) {
        const int32_t c = luma[row[i]];
        out[i] = UINT32_C(0x80000000) | (uint32_t)b[c] << 16 |
                 (uint32_t)g[c] << 8 | r[c];
      }
    }
  }
}

/* The film, scaled by the GS, with black around it. */
static void ps2_draw_video(GSGLOBAL *gs) {
  const MpxFbVideoFrame *f = &g_ps2_bands.video;
  gsKit_prim_sprite(gs, 0.0f, 0.0f, (float)gs->Width, (float)gs->Height, 0,
                    GS_SETREG_RGBAQ(0, 0, 0, 0x80, 0));
  if (g_ps2_bands.video_status != MPX_OK || f->format != MPX_FB_VIDEO_YUV420P ||
      f->width > MPX_PS2_VIDEO_W || f->height > MPX_PS2_VIDEO_H ||
      f->aspect_w == 0u || f->aspect_h == 0u) {
    return;
  }
  if (f->pts_ms != g_ps2_video_pts) {
    g_ps2_video_pts = f->pts_ms;
    ps2_convert_video(f);
    SyncDCache(g_ps2_video_pixels,
               g_ps2_video_pixels + (size_t)f->height * MPX_PS2_VIDEO_W);
    gsKit_texture_upload(gs, &g_ps2_video_tex);
  }
  float w = (float)MPX_PS2_FB_WIDTH;
  float h = w * (float)f->aspect_h / (float)f->aspect_w;
  if (h > (float)MPX_PS2_FB_HEIGHT) {
    h = (float)MPX_PS2_FB_HEIGHT;
    w = h * (float)f->aspect_w / (float)f->aspect_h;
  }
  const float scale = (float)gs->Height / (float)MPX_PS2_FB_HEIGHT;
  const float x0 = ((float)MPX_PS2_FB_WIDTH - w) / 2.0f;
  const float y0 = ((float)MPX_PS2_FB_HEIGHT - h) / 2.0f;
  gsKit_prim_sprite_texture_3d(gs, &g_ps2_video_tex, x0, y0 * scale, 0, 0.0f,
                               0.0f, x0 + w, (y0 + h) * scale, 0,
                               (float)f->width, (float)f->height,
                               GS_SETREG_RGBAQ(0x80, 0x80, 0x80, 0x80, 0));
}

/* Lays what the renderer drew over the video, in two passes, as one can not use
 * the picture's alpha to dim the video and add the picture whole. */
static void ps2_draw_frame(GSGLOBAL *gs) {
  /* To the GS 0x80 is one, so 0xff has to be about halved, and rounded up for
   * nothing to be left of the video. */
  static const struct {
    uint64_t blend, tint;
  } passes[] = {
      /* screen - screen * alpha */
      {GS_SETREG_ALPHA(2, 1, 0, 1, 0),
       GS_SETREG_RGBAQ(0x80, 0x80, 0x80, 0x41, 0)},
      /* screen + picture */
      {GS_SETREG_ALPHA(0, 2, 2, 1, 0x80),
       GS_SETREG_RGBAQ(0x80, 0x80, 0x80, 0x80, 0)},
  };
  gs->PrimAlphaEnable = GS_SETTING_ON;
  for (size_t pass = 0u; pass < sizeof(passes) / sizeof(passes[0]); ++pass) {
    gsKit_set_primalpha(gs, passes[pass].blend, 0);
    gsKit_prim_sprite_texture_3d(gs, &g_ps2_fb_tex, 0.0f, 0.0f, 0, 0.0f, 0.0f,
                                 (float)gs->Width, (float)gs->Height, 0,
                                 (float)MPX_PS2_FB_WIDTH,
                                 (float)MPX_PS2_FB_HEIGHT, passes[pass].tint);
  }
  gs->PrimAlphaEnable = GS_SETTING_OFF;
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
#if MPX_PS2_HW
                        g_ps2_gs_video
                            ? MPX_FB_PIX_ABGR8888_OVER_VIDEO
                            : MPX_FB_PIX_ABGR8888,
#else
                        MPX_FB_PIX_PS2_ABGR8888,
#endif
                        true};
  uint64_t position = ctx->media_ctx.position_ms;
  mpx_fb_renderer_set_video_position_ms(
      &ctx->fb_renderer,
      ctx->audio_ready ? mpx_audio_heard_ms(position) : position);
#if MPX_PS2_HW
  return mpx_bands_draw_alone(&g_ps2_bands, &ctx->fb_renderer, &target, list);
#else
  return mpx_fb_render_drawlist(&ctx->fb_renderer, &target, list);
#endif
}

static MpxStatus ps2_end_frame(void *vctx) {
  MpxPs2Context *ctx = (MpxPs2Context *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if MPX_PS2_HW
  if (ctx->gs_ready) {
    GSGLOBAL *gs = g_ps2_gs;
    if (g_ps2_bands.any_stale) {
      FlushCache(0); /* write back EE D-cache before GIF DMA reads fb_pixels */
      gsKit_texture_upload(gs, &g_ps2_fb_tex);
    }
    if (g_ps2_gs_video) {
      ps2_draw_video(gs);
    }
    ps2_draw_frame(gs);
    gsKit_queue_exec(gs);
    gsKit_sync_flip(gs);
  }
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
  if (btns & (PAD_SQUARE | PAD_TRIANGLE)) mapped |= MPX_BTN_PLAY_PAUSE;
  if (btns & (PAD_START | PAD_SELECT)) mapped |= MPX_BTN_MENU;
  if (btns & PAD_L1) mapped |= MPX_BTN_L1;
  if (btns & PAD_R1) mapped |= MPX_BTN_R1;
  if (btns & PAD_L2) mapped |= MPX_BTN_L2;
  if (btns & PAD_R2) mapped |= MPX_BTN_R2;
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
  (void)ChangeThreadPriority(GetThreadId(), MPX_PS2_MAIN_PRIORITY);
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
  const MpxPs2CardIo *card = mpx_ps2_card_io();
  ctx->audio_ready =
      ps2_audio_init(ctx) && ps2_audio_start(ctx, &out_hal->audio);
  /* The player took a copy before the lock was put around these. */
  ctx->audio_hal = ctx->media_ctx.audio = out_hal->audio;
#endif

#if !MPX_PS2_HW
  const MpxPs2CardIo *card = NULL;
#endif
  st = mpx_ps2_card_init(&ctx->storage_ctx, card, &out_hal->storage);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
#if MPX_PS2_HW
  printf("MPX_CARD signed_in=%d\n", (int)ctx->storage_ctx.saved);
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
