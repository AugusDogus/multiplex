#ifndef MPX_XBOX360_HAL_H
#define MPX_XBOX360_HAL_H

#include "mpx_console_io.h"
#include "mpx_core.h"
#include "mpx_hal.h"
#include "mpx_player.h"
#include "mpx_sock_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Xbox 360 (libxenon + Xenos xe GPU) Hardware Quad & YUV Shader HAL
 *  - Tier 3 (1280x720) EDRAM + 512 MiB unified GDDR3
 *  - Xenos unified vertex/pixel shader quad submission + YUV420p shader
 *  - lwIP + Mbed TLS 3.6.7 + USB/Wireless 360 controller input
 * ============================================================================ */

enum {
  MPX_XBOX360_RAM_BUDGET_BYTES = 512 * 1024 * 1024,
  MPX_XBOX360_MAX_QUADS = 512
};

typedef struct MpxXbox360Vertex {
  float x;
  float y;
  uint32_t color;
  float u;
  float v;
} MpxXbox360Vertex;

typedef struct MpxXbox360Context {
  bool initialized;
  uint16_t fb_width;
  uint16_t fb_height;
  uint32_t submitted_quads;
  uint32_t submitted_video_planes;
  MpxXbox360Vertex vbuf[MPX_XBOX360_MAX_QUADS * 4];
  MpxSockNetContext net_ctx;
  bool network_ready; /* target SDK network stack initialized */
  MpxPcmRingAudio audio_ctx;
  MpxKeyValueStorage storage_ctx;
  MpxMediaPlayer media_ctx;
  MpxMediaHal media_hal;
  MpxAudioHal audio_hal;
} MpxXbox360Context;

MpxStatus mpx_xbox360_hal_init(MpxXbox360Context *ctx, MpxPlatformHal *out_hal);
MpxStatus mpx_xbox360_hal_shutdown(MpxXbox360Context *ctx);

#ifdef __cplusplus
}
#endif

#endif /* MPX_XBOX360_HAL_H */
