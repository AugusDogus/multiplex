#ifndef MPX_PS2_HAL_H
#define MPX_PS2_HAL_H

#include "mpx_console_io.h"
#include "mpx_core.h"
#include "mpx_hal.h"
#include "mpx_player.h"
#include "mpx_sock_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * PlayStation 2 EE + Graphics Synthesizer (GS) Direct DMA/GIF Quad HAL
 *  - Zero-malloc static GIF A+D packet ring (16-byte DMA aligned)
 *  - Hardware IPU (Image Processing Unit) MPEG-2 macroblock CSC hook
 *  - ps2ip (lwIP) + Mbed TLS 3.6.7 networking & DualShock 2 pad HAL
 * ============================================================================ */

enum {
  MPX_PS2_GIF_QWORDS_MAX = 4096,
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
  MpxKeyValueStorage storage_ctx;
  MpxMediaPlayer media_ctx;
  MpxMediaHal media_hal;
  MpxAudioHal audio_hal;
} MpxPs2Context;

MpxStatus mpx_ps2_hal_init(MpxPs2Context *ctx, MpxPlatformHal *out_hal);
MpxStatus mpx_ps2_hal_attach_ipu(MpxPs2Context *ctx, MpxPs2IpuHook hook);
MpxStatus mpx_ps2_hal_shutdown(MpxPs2Context *ctx);

#ifdef __cplusplus
}
#endif

#endif /* MPX_PS2_HAL_H */
