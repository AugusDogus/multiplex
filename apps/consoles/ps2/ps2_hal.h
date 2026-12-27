#ifndef MPX_PS2_HAL_H
#define MPX_PS2_HAL_H

#include "ps2_card.h"

#include "mpx_console_io.h"
#include "mpx_core.h"
#include "mpx_fb_render.h"
#include "mpx_hal.h"
#include "mpx_player.h"
#include "mpx_sock_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * PlayStation 2 EE + Graphics Synthesizer (GS) Direct DMA/GIF Quad HAL
 *  - Zero-malloc static GIF A+D packet ring (16-byte DMA aligned)
 *  - ps2ip (lwIP) + Mbed TLS 3.6.3 networking & DualShock 2 pad HAL
 *  - Software DrawList raster into a static 128-byte aligned GS PSMCT32
 *    framebuffer, scanned out through gsKit as one full-screen texture
 *  - H.264 decoded by FFmpeg on the EE (../shared/mpx_console_codec.h) and
 *    scaled by the GS. The IPU hook is not used yet.
 *  - audsrv 48 kHz stereo PCM, fed from the shared PCM ring by its own thread
 * ============================================================================ */

enum {
  MPX_PS2_GIF_QWORDS_MAX = 4096,
  MPX_PS2_FB_WIDTH = 640,
  MPX_PS2_FB_HEIGHT = 480,
  MPX_PS2_TEX_POOL_BYTES = MPX_ART_POOL_SD,
  MPX_PS2_AUDIO_RATE_HZ = 48000,
  MPX_PS2_AUDIO_CHANNELS = 2,
  MPX_PS2_VRAM_BUDGET_BYTES = 4 * 1024 * 1024,
  MPX_PS2_EE_RAM_BUDGET_BYTES = 32 * 1024 * 1024
};

/* Hardware IPU MPEG-2 decode boundary (EE IPU_CMD BDEC/CSC DMA) */
typedef struct MpxPs2IpuHook {
  void *ctx;
  MpxStatus (*submit_mpeg2_slice)(void *ctx, const uint8_t *es_bytes,
                                  size_t len, uint64_t pts_ms);
  MpxStatus (*present_csc_frame)(void *ctx, MpxRect dest_rect);
} MpxPs2IpuHook;

typedef struct MpxPs2GifQword {
  uint64_t lo;
  uint64_t hi;
} MpxPs2GifQword;

typedef struct MpxPs2Context {
  bool initialized;
  bool interlaced_480i;
  uint16_t fb_width;
  uint16_t fb_height;
  size_t gif_qword_count;
  size_t last_giftag_idx;
  bool has_giftag;
  uint32_t submitted_sprites;
  uint32_t ipu_frames_presented;
  MpxPs2GifQword gif_buf[MPX_PS2_GIF_QWORDS_MAX];
  MpxPs2IpuHook ipu_hook;
  MpxSockNetContext net_ctx;
  bool network_ready; /* target SDK network stack initialized */
  MpxPcmRingAudio audio_ctx;
  MpxDcVmuStorage storage_ctx; /* RAM, and a memory card if there is one */
  MpxMediaPlayer media_ctx;
  MpxMediaHal media_hal;
  MpxAudioHal audio_hal;
  /* Software raster target: points at a static 128-byte aligned PSMCT32
   * buffer (fb_stride_px * fb_height words) so the context stays small and
   * host tests can inspect rendered pixels. */
  MpxFbRenderer fb_renderer;
  uint32_t *fb_pixels;
  uint32_t fb_stride_px;
  uint32_t fb_frames_presented; /* frames scanned out by end_frame */
  /* Target SDK subsystems (always false in host contract builds) */
  bool gs_ready;          /* gsKit screen + framebuffer texture VRAM */
  bool pad_ready;         /* libpad port 0 slot 0 open */
  bool pad_analog_locked; /* DualShock analog mode requested */
  bool audio_ready;       /* audsrv RPC bound with a valid format */
  uint32_t audio_rate_hz; /* format currently programmed into audsrv */
  uint8_t audio_channels;
  uint32_t last_buttons_held;
} MpxPs2Context;

MpxStatus mpx_ps2_hal_init(MpxPs2Context *ctx, MpxPlatformHal *out_hal);
MpxStatus mpx_ps2_hal_attach_ipu(MpxPs2Context *ctx, MpxPs2IpuHook hook);
MpxStatus mpx_ps2_hal_shutdown(MpxPs2Context *ctx);
#if defined(_EE)
/* Microseconds since boot, for MpxConsoleHooks.now_us. */
uint64_t mpx_ps2_now_us(void *ctx);
#endif

#ifdef __cplusplus
}
#endif

#endif /* MPX_PS2_HAL_H */
