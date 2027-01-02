/*
 * PlayStation 2 HAL: the GS draws the shared quad list (ps2_gs.c)
 * Clean-room MIT C11 implementation (zero malloc).
 */
#include "ps2_hal.h"
#include "../dreamcast/dreamcast_jitter.h"
#include "../shared/mpx_console_audio.h"
#include "../shared/mpx_console_bands.h"
#include "../shared/mpx_console_tls.h"

#include <stdio.h>
#include <string.h>

/* Real EE hardware path. Host contract builds (MPX_HOST_CONTRACT_CHECK) keep
 * the packets, which nobody sends, and stay honest about input. */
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
#include <osd_config.h>
#include <ps2ip.h>
#include <timer.h>
#include <unistd.h>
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

static MpxPlayerBuffer g_ps2_media_buf;

/* What the GS is sent. DMA reads whole cache lines. */
enum { PS2_FALLBACK_DIM = 64 };
static _Alignas(64) uint8_t g_ps2_sheet[MPX_DC_SHEET_W * MPX_DC_SHEET_H];
static _Alignas(64) uint32_t
    g_ps2_fallback[MPX_DC_FALLBACK_SLOTS][PS2_FALLBACK_DIM * PS2_FALLBACK_DIM];
static _Alignas(64) uint8_t g_ps2_tex_pool[MPX_PS2_TEX_POOL_BYTES];
static _Alignas(64) uint32_t
    g_ps2_film[MPX_PS2_GS_FILM_W * MPX_PS2_GS_FILM_H];
static _Alignas(64) MpxPs2Qword g_ps2_words[MPX_PS2_GS_WORDS];
static MpxPs2GsImage g_ps2_images[MPX_DC_TEX_COUNT];
static MpxBands g_ps2_page;

#if MPX_PS2_HW
enum {
  MPX_PS2_AUDIO_CHUNK_FRAMES = 512,
  /* Lower numbers run first. Sound only wakes to refill the queue. */
  MPX_PS2_MAIN_PRIORITY = 0x40,
  MPX_PS2_AUDIO_PRIORITY = 0x30
};

static GSGLOBAL *g_ps2_gs;
static _Alignas(64) MpxPs2Qword g_ps2_chain[MPX_PS2_GS_SPANS + 3];
/* Sound has its own thread, so a slow frame or download is not heard. */
static _Alignas(16) uint8_t g_ps2_audio_stack[8192];
static int g_ps2_audio_lock = -1;
static MpxAudioHal g_ps2_ring; /* the ring's own functions */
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

void mpx_ps2_log_to_network(void) {
  static char line[512];
  const int on = 1;
  struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(18194)};
  to.sin_addr.s_addr = htonl(INADDR_BROADCAST);
  const int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0) {
    return;
  }
  if (setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on)) == 0 &&
      connect(fd, (const struct sockaddr *)&to, sizeof(to)) == 0) {
    (void)fflush(stdout);
    (void)dup2(fd, STDOUT_FILENO);
    (void)setvbuf(stdout, line, _IOLBF, sizeof(line));
    return; /* fd stays: closing it would close the socket of both. */
  }
  (void)close(fd);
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

static bool ps2_load_driver(unsigned char *irx, unsigned int size,
                            int32_t *answer) {
  int result = 0;
  *answer = SifExecModuleBuffer(irx, size, 0, NULL, &result);
  if (*answer >= 0 && (result & 3) != 1 /* NO_RESIDENT_END */) {
    return true;
  }
  *answer = *answer < 0 ? *answer : result;
  return false;
}

static bool ps2_link_up(void) {
  return NetManIoctl(NETMAN_NETIF_IOCTL_GET_LINK_STATUS, NULL, 0, NULL, 0) ==
         NETMAN_NETIF_ETH_LINK_STATE_UP;
}

/* DHCP_STATE_BOUND with an address. */
static int ps2_address_state(void) {
  t_ip_info info;
  return ps2ip_getconfig("sm0", &info) >= 0 ? (int)info.dhcp_status
                                            : DHCP_STATE_OFF;
}

/* Starts asking for an address, also anew. */
static void ps2_ask_address(void) {
  t_ip_info info;
  if (ps2ip_getconfig("sm0", &info) < 0) {
    return;
  }
  if (info.dhcp_enabled) {
    info.dhcp_enabled = 0;
    (void)ps2ip_setconfig(&info);
  }
  info.dhcp_enabled = 1;
  (void)ps2ip_setconfig(&info);
}

bool mpx_ps2_network_up(MpxPs2Context *ctx, MpxReachWhy *why) {
  enum { LOOK_MS = 250, ASK_MS = 10000, LINK_MS = 10000, ADDRESS_MS = 15000 };
  static uint64_t began_ms, look_ms, linked_ms, asked_ms;
  static MpxReachWhy said;
  static bool up;
  const uint64_t now = mpx_ps2_now_us(NULL) / 1000u;
  if (up || ctx->network_fault != MPX_REACH_FIRST || now < look_ms) {
    *why = ctx->network_fault != MPX_REACH_FIRST ? ctx->network_fault : said;
    return up;
  }
  look_ms = now + LOOK_MS;
  began_ms = began_ms == 0u ? now : began_ms;
  const int state = ps2_address_state();
  if (!ps2_link_up()) {
    linked_ms = 0u;
    said = now - began_ms >= LINK_MS ? MPX_REACH_NO_CABLE : said;
  } else if (linked_ms == 0u) {
    linked_ms = asked_ms = now;
  } else if (state == DHCP_STATE_BOUND) {
    up = true;
  } else {
    said = now - linked_ms >= ADDRESS_MS ? MPX_REACH_NO_ADDRESS : said;
    /* Each request without an answer is followed by a longer wait, up to a minute.
     * One that was answered is left to finish. */
    if (state == DHCP_STATE_SELECTING && now - asked_ms >= ASK_MS) {
      asked_ms = now;
      ps2_ask_address();
    }
  }
  *why = said;
  return up;
}
#endif

/* EE-side lwIP (ps2ip) over NETMAN/SMAP with DHCP, which goes on beside the
 * interface. Without a network adapter DEV9 or SMAP does not stay loaded, and
 * NetManInit would wait for it forever. */
static void ps2_network_init(MpxPs2Context *ctx) {
#if MPX_PS2_HW
  struct ip4_addr ip, mask, gw;
  int32_t *answer = &ctx->network_code;
  ctx->network_fault = MPX_REACH_NO_ADAPTER;
  if (!ps2_iop_init() ||
      !ps2_load_driver(ps2dev9_irx, size_ps2dev9_irx, answer) ||
      !ps2_load_driver(netman_irx, size_netman_irx, answer) ||
      !ps2_load_driver(smap_irx, size_smap_irx, answer)) {
    return;
  }
  *answer = NetManInit();
  if (*answer != 0) {
    return;
  }
  ip4_addr_set_zero(&ip);
  ip4_addr_set_zero(&mask);
  ip4_addr_set_zero(&gw);
  ps2ipInit(&ip, &mask, &gw);
  ps2_ask_address();
  ctx->network_fault = MPX_REACH_FIRST;
#else
  (void)ctx; /* host contract build: OS network stack */
#endif
}

#if MPX_PS2_HW
/* Until DMA has read all of the last frame, its memory has to stay as it is. */
static void ps2_gs_wait_sent(void) { (void)dmaKit_wait(DMA_CHANNEL_GIF, 0); }

static void ps2_gs_send(const MpxPs2Gs *packets) {
  enum { TAG_REF = 3, TAG_END = 7 };
  size_t n = 0u;
  for (; n < packets->head_count + packets->span_count; ++n) {
    const MpxPs2GsSpan span = n < packets->head_count
                                  ? packets->head[n]
                                  : packets->spans[n - packets->head_count];
    g_ps2_chain[n].lo = span.qwords | (uint64_t)TAG_REF << 28 |
                        (uint64_t)(uint32_t)span.at << 32;
  }
  g_ps2_chain[n].lo = (uint64_t)TAG_END << 28;
  FlushCache(0); /* DMA reads memory, not the EE's data cache. */
  GS_SETREG_CSR_FINISH(1);
  (void)dmaKit_send_chain(DMA_CHANNEL_GIF, g_ps2_chain, (u32)(n + 1u));
}

/* gsKit sets up the display: 480 lines, interlaced, NTSC or PAL as the console
 * is. It puts the two frames at the start of video memory, where ps2_gs.h has
 * them, and allocates its unused draw queues. This file allocates nothing. */
static bool ps2_gs_init(MpxPs2Gs *packets) {
  GSGLOBAL *gs = gsKit_init_global();
  if (gs == NULL) {
    return false;
  }
  gs->PSM = GS_PSM_CT32;
  gs->Width = MPX_DC_FB_WIDTH;
  gs->Height = MPX_DC_FB_HEIGHT;
  gs->DoubleBuffering = GS_SETTING_ON;
  gs->ZBuffering = GS_SETTING_OFF;

  dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC,
              D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
  dmaKit_chan_init(DMA_CHANNEL_GIF);
  gsKit_init_screen(gs);
  g_ps2_gs = gs;

  ps2_gs_wait_sent();
  mpx_ps2_gs_begin(packets, g_ps2_words);
  mpx_ps2_gs_send_sheet(packets, g_ps2_sheet);
  if (mpx_ps2_gs_end(packets) != MPX_OK) {
    return false;
  }
  ps2_gs_send(packets);
  return true;
}

/* Shows the frame before this one once it is drawn, and draws this one, if it is
 * different, while the next is put together. */
static void ps2_gs_present(MpxPs2Context *ctx) {
  gsKit_finish();
  gsKit_vsync_wait();
  if (ctx->pages_built > 0u) {
    GS_SET_DISPFB2((ctx->back ^ 1u) * MPX_PS2_GS_FRAME_PAGES,
                   MPX_DC_FB_WIDTH / 64, GS_PSM_CT32, 0, 0);
  }
  if (ctx->changed) {
    ps2_gs_send(&ctx->packets);
  }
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
  int32_t answer;
  if (SifLoadModule("rom0:LIBSD", 0, NULL) < 0 ||
      !ps2_load_driver(audsrv_irx, size_audsrv_irx, &answer)) {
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
  for (;;) {
    (void)WaitSema(g_ps2_audio_lock);
    const bool open = ctx->audio_ctx.open;
    mpx_audio_next_grain(&ctx->audio_ctx, g_ps2_pcm_chunk,
                         MPX_PS2_AUDIO_CHUNK_FRAMES);
    (void)SignalSema(g_ps2_audio_lock);
    if (!open) {
      (void)DelayThread(20 * 1000);
      continue;
    }
    /* Returns when the driver has room, which paces this thread. */
    (void)audsrv_wait_audio(sizeof(g_ps2_pcm_chunk));
    if (audsrv_play_audio((const char *)g_ps2_pcm_chunk,
                          sizeof(g_ps2_pcm_chunk)) <= 0) {
      /* Refused at once: without a pause this thread would starve the app. */
      (void)DelayThread(20 * 1000);
    }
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

/* To the GS's 32-bit format, at the picture's own size. */
static void ps2_convert_film(const MpxFbVideoFrame *f) {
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
    uint32_t *out = g_ps2_film + (size_t)y * f->width;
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

/* Has the picture that is due sent, if it is a new one. */
static const MpxPs2GsImage *ps2_next_picture(MpxPs2Context *ctx) {
  static uint64_t shown_ms;
  static const uint8_t *shown;
  MpxDcTexture *t = &ctx->quads.textures[MPX_DC_TEX_VIDEO];
  MpxPs2GsImage *image = &g_ps2_images[MPX_DC_TEX_VIDEO];
  const MpxFbVideoFrame *f = &g_ps2_page.video;
  if (g_ps2_page.video_status != MPX_OK || f->format != MPX_FB_VIDEO_YUV420P ||
      f->width > MPX_PS2_GS_FILM_W || f->height > MPX_PS2_GS_FILM_H ||
      f->aspect_w == 0u || f->aspect_h == 0u) {
    ctx->rebuild = ctx->rebuild || t->in_use;
    *t = (MpxDcTexture){0};
    return NULL;
  }
  if (!t->in_use || t->width != f->width || t->height != f->height ||
      ctx->quads.video_aspect_w != f->aspect_w ||
      ctx->quads.video_aspect_h != f->aspect_h) {
    *t = (MpxDcTexture){true, 0u, f->width, f->height, f->width, f->height};
    ctx->quads.video_aspect_w = f->aspect_w;
    ctx->quads.video_aspect_h = f->aspect_h;
    ctx->rebuild = true;
  } else if (f->pts_ms == shown_ms && f->y_or_rgba == shown) {
    return NULL;
  }
  shown_ms = f->pts_ms;
  shown = f->y_or_rgba;
  ps2_convert_film(f);
  *image = (MpxPs2GsImage){g_ps2_film, f->width, f->height, 1u};
  return image;
}

/* Bakes the placeholder art the software renderer paints for unknown ids. */
static MpxStatus ps2_bake_fallback_art(MpxPs2Context *ctx) {
  static MpxDrawList list;
  static MpxFbRenderer renderer;
  mpx_fb_renderer_init(&renderer, NULL, 0u);
  const MpxRect full = {0, 0, PS2_FALLBACK_DIM, PS2_FALLBACK_DIM};
  for (uint8_t i = 0u; i < MPX_DC_FALLBACK_SLOTS; ++i) {
    const MpxFbTarget target = {g_ps2_fallback[i],
                                PS2_FALLBACK_DIM,
                                PS2_FALLBACK_DIM,
                                PS2_FALLBACK_DIM,
                                MPX_FB_PIX_ABGR8888,
                                true};
    memset(&list, 0, sizeof(list));
    list.layout.viewport = full;
    list.cmd_count = 1u;
    list.cmds[0].type = (uint8_t)MPX_DRAW_TEXTURE_QUAD;
    list.cmds[0].rect = full;
    list.cmds[0].color = UINT32_C(0xFFFFFFFF);
    list.cmds[0].data.texture_quad.texture_id = i < 8u ? i : 1000u + (i - 8u);
    MpxStatus st = mpx_fb_render_drawlist(&renderer, &target, &list);
    if (st != MPX_OK) {
      return st;
    }
    const uint8_t slot = (uint8_t)(MPX_DC_TEX_FALLBACK + i);
    ctx->quads.textures[slot] =
        (MpxDcTexture){true,           0u, full.w, full.h, PS2_FALLBACK_DIM,
                       PS2_FALLBACK_DIM};
    g_ps2_images[slot] = (MpxPs2GsImage){g_ps2_fallback[i], PS2_FALLBACK_DIM,
                                         PS2_FALLBACK_DIM, 1u};
  }
  return MPX_OK;
}

static MpxStatus ps2_begin_frame(void *vctx, MpxRect *out_vp) {
  MpxPs2Context *ctx = (MpxPs2Context *)vctx;
  if (ctx == NULL || out_vp == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  *out_vp = (MpxRect){0, 0, MPX_DC_FB_WIDTH, MPX_DC_FB_HEIGHT};
  return MPX_OK;
}

static MpxStatus ps2_submit_drawlist(void *vctx, const MpxDrawList *list) {
  MpxPs2Context *ctx = (MpxPs2Context *)vctx;
  if (ctx == NULL || list == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxStatus st = mpx_drawlist_validate_safe_area(list);
  if (st != MPX_OK) {
    return st;
  }
#if MPX_PS2_HW
  ps2_gs_wait_sent();
#endif
  /* The bands say whether the page changed, and hold the picture that is due.
   * That a picture changed is no reason to build the page again. */
  mpx_fb_renderer_set_video_position_ms(
      &ctx->artwork,
      mpx_player_heard_ms(&ctx->media_ctx,
                          ctx->audio_ready
                              ? mpx_audio_lead_ms(&ctx->audio_ctx,
                                                  MPX_PS2_AUDIO_QUEUED_MS)
                              : 0u));
  const MpxFbTarget page = {
      NULL, MPX_DC_FB_WIDTH, MPX_DC_FB_HEIGHT, MPX_DC_FB_WIDTH,
      MPX_FB_PIX_ABGR8888_OVER_VIDEO, true};
  st = mpx_bands_begin(&g_ps2_page, &ctx->artwork, &page, list);
  if (st != MPX_OK) {
    return st;
  }
  const MpxPs2GsImage *picture = ps2_next_picture(ctx);
  ctx->changed = picture != NULL;
  if (g_ps2_page.any_stale || ctx->rebuild) {
    for (size_t i = 0u; i < MPX_DC_ART_SLOTS; ++i) {
      const MpxFbTexSlot *from = &ctx->artwork.textures[i];
      ctx->quads.textures[MPX_DC_TEX_ART + i] =
          (MpxDcTexture){from->in_use, from->texture_id, from->width,
                         from->height, from->width,      from->height};
      g_ps2_images[MPX_DC_TEX_ART + i] =
          (MpxPs2GsImage){g_ps2_tex_pool + from->pool_offset, from->width,
                          from->height, from->version};
    }
    ctx->quads.quad_count = 0u;
    ctx->quads.video_planes = 0u;
    mpx_cjk_sheet_next(&ctx->quads.cjk);
    mpx_ps2_gs_begin(&ctx->packets, g_ps2_words);
    st = mpx_dc_quads_append(&ctx->quads, list);
    mpx_ps2_gs_draw(&ctx->packets, &ctx->quads, g_ps2_images);
    const MpxStatus built = mpx_ps2_gs_end(&ctx->packets);
    st = st != MPX_OK ? st : built;
    if (st != MPX_OK) { /* What was drawn last, and so on top, is missing. */
      printf("MPX_GS page=too_full quads=%u words=%u\n",
             (unsigned)ctx->quads.quad_count, (unsigned)ctx->packets.used);
    }
    /* Letters outside the sheet arrive a few a frame. */
    ctx->rebuild = ctx->quads.cjk.now > 0u || ctx->packets.once;
    ctx->changed = true;
    ctx->pages_built += 1u;
  }
  if (ctx->changed) {
    mpx_ps2_gs_aim(&ctx->packets, ctx->back, picture);
  }
  return st;
}

static MpxStatus ps2_end_frame(void *vctx) {
  MpxPs2Context *ctx = (MpxPs2Context *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if MPX_PS2_HW
  if (ctx->gs_ready) {
    ps2_gs_present(ctx);
  }
#endif
  if (ctx->changed) {
    ctx->back ^= 1u;
  }
  ctx->frames_presented += 1u;
  return MPX_OK;
}

static MpxStatus ps2_upload_tex(void *vctx, uint32_t id, uint16_t w, uint16_t h,
                                const uint8_t *px, size_t n) {
  MpxPs2Context *ctx = (MpxPs2Context *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if MPX_PS2_HW
  ps2_gs_wait_sent();
#endif
  ctx->rebuild = true; /* The pool may move together. */
  return mpx_fb_upload_texture(&ctx->artwork, id, w, h, px, n);
}

static MpxStatus ps2_destroy_tex(void *vctx, uint32_t id) {
  MpxPs2Context *ctx = (MpxPs2Context *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if MPX_PS2_HW
  ps2_gs_wait_sent();
#endif
  ctx->rebuild = true;
  return mpx_fb_destroy_texture(&ctx->artwork, id);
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
  MpxStatus st = mpx_dc_quads_init(&ctx->quads, g_ps2_sheet);
  if (st == MPX_OK) {
    st = ps2_bake_fallback_art(ctx);
  }
  if (st != MPX_OK) {
    return st;
  }
  mpx_ps2_gs_init(&ctx->packets);
  ctx->quads.store_cell = mpx_ps2_gs_store_cell;
  ctx->quads.store_ctx = &ctx->packets;
  mpx_fb_renderer_init(&ctx->artwork, g_ps2_tex_pool, sizeof(g_ps2_tex_pool));
  ctx->artwork.tex_pool_align = sizeof(MpxPs2Qword);

#if MPX_PS2_HW
  (void)ChangeThreadPriority(GetThreadId(), MPX_PS2_MAIN_PRIORITY);
#endif
  /* IOP RPC for NETMAN, PADMAN, LIBSD and audsrv */
  ps2_network_init(ctx);
  st = mpx_sock_net_init(&ctx->net_ctx, 5000u, &out_hal->net);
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

#if MPX_PS2_HW
  ctx->quads.wide = configGetTvScreenType() == TV_SCREEN_169;
  ctx->gs_ready = ps2_gs_init(&ctx->packets);
  ctx->pad_ready = ps2_pad_init();
  const MpxPs2CardIo *card = mpx_ps2_card_io();
  ctx->audio_ready =
      ps2_audio_init(ctx) && ps2_audio_start(ctx, &out_hal->audio);
  /* The player took a copy before the lock was put around these. */
  ctx->audio_hal = ctx->media_ctx.audio = out_hal->audio;
  ctx->media_ctx.stretches_sound = true; /* ps2_audio_main does. */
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
      ps2_gs_wait_sent();
      gsKit_deinit_global(g_ps2_gs);
      g_ps2_gs = NULL;
      ctx->gs_ready = false;
    }
#endif
    ctx->initialized = false;
  }
  return MPX_OK;
}
