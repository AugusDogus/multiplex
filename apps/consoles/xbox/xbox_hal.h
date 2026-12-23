#ifndef MPX_XBOX_HAL_H
#define MPX_XBOX_HAL_H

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
 * Original Xbox (NV2A / pbkit) Hardware Quad + Register Combiner YUV HAL
 *  - NV2A Kelvin push-buffer quad staging (BEGIN/END, diffuse, VERTEX_DATA2S)
 *  - NV2A register-combiner planar YUV420p -> RGB BT.601 combiner staging
 *  - Full DrawList scanout through the mpx_fb_render CPU rasterizer into a
 *    640x480 XRGB8888 backbuffer, copied to XVideoGetFB() after VBlank
 *  - XID gamepads over nxdk usbh, AC97 48 kHz stereo PCM via XAudio
 *  - 64 MiB unified RAM budget + nxdk lwIP + Mbed TLS 3.6.7 SSE
 * ============================================================================ */

enum {
  MPX_XBOX_RAM_BUDGET_BYTES = 64 * 1024 * 1024,
  MPX_XBOX_PUSHBUF_DWORDS = 8192,
  MPX_XBOX_TEX_POOL_BYTES = MPX_ART_POOL_SD
};

typedef struct MpxXboxContext {
  bool initialized;
  uint16_t fb_width;
  uint16_t fb_height;
  uint32_t submitted_quads;
  uint32_t submitted_yuv_planes;
  size_t pushbuf_used;
  uint32_t pushbuf[MPX_XBOX_PUSHBUF_DWORDS];
  MpxSockNetContext net_ctx;
  bool network_ready; /* target SDK network stack initialized */
  MpxPcmRingAudio audio_ctx;
  MpxKeyValueStorage storage_ctx;
  MpxMediaPlayer media_ctx;
  MpxMediaHal media_hal;
  MpxAudioHal audio_hal;
  /* CPU rasterizer output: fb_width x fb_height XRGB8888 (little-endian
   * B,G,R,X, the XVideo 32bpp layout), fb_stride_px pixels per row. */
  MpxFbRenderer fb_renderer;
  uint32_t *fb_pixels;
  uint32_t fb_stride_px;
  uint32_t input_last_held;
  /* true: E:\UDATA\4d50584d files; false: RAM key-value fallback. */
  bool storage_persistent;
  /* AC97 DMA buffers the XAudio DPC has handed back for refill. */
  MpxAtomicUInt audio_dma_free;
  uint32_t audio_dma_next;
} MpxXboxContext;

MpxStatus mpx_xbox_hal_init(MpxXboxContext *ctx, MpxPlatformHal *out_hal);
MpxStatus mpx_xbox_hal_shutdown(MpxXboxContext *ctx);

#ifdef __cplusplus
}
#endif

#endif /* MPX_XBOX_HAL_H */
