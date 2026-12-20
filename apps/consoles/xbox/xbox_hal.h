#ifndef MPX_XBOX_HAL_H
#define MPX_XBOX_HAL_H

#include "mpx_console_io.h"
#include "mpx_core.h"
#include "mpx_hal.h"
#include "mpx_player.h"
#include "mpx_sock_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Original Xbox (NV2A / pbkit) Hardware Quad + Register Combiner YUV HAL
 *  - Direct NV2A Kelvin push-buffer quad submission (zero CPU rasterization)
 *  - NV2A register-combiner planar YUV420p -> RGB BT.601 hardware combiner
 *  - 64 MiB unified RAM budget + nxdk lwIP + Mbed TLS 3.6.7 SSE
 * ============================================================================ */

enum {
  MPX_XBOX_RAM_BUDGET_BYTES = 64 * 1024 * 1024,
  MPX_XBOX_PUSHBUF_DWORDS = 8192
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
} MpxXboxContext;

MpxStatus mpx_xbox_hal_init(MpxXboxContext *ctx, MpxPlatformHal *out_hal);
MpxStatus mpx_xbox_hal_shutdown(MpxXboxContext *ctx);

#ifdef __cplusplus
}
#endif

#endif /* MPX_XBOX_HAL_H */
