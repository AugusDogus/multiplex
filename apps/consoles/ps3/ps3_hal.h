#ifndef MPX_PS3_HAL_H
#define MPX_PS3_HAL_H

#include "mpx_console_io.h"
#include "mpx_core.h"
#include "mpx_hal.h"
#include "mpx_player.h"
#include "mpx_sock_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * PlayStation 3 (PSL1GHT + RSX libgcm) Hardware Quad & YUV Fragment Shader HAL
 *  - Tier 3 (1280x720) / Tier 2 (1920x1080) auto-selected from videoOut
 *  - RSX vertex quad ring in mapped XDR + BT.709 YUV420p fragment program
 *  - sys_net + Mbed TLS 3.6.7 + DualShock 3 ioPad HAL
 * ============================================================================ */

enum {
  MPX_PS3_XDR_BUDGET_BYTES = 256 * 1024 * 1024,
  MPX_PS3_RSX_VRAM_BYTES = 256 * 1024 * 1024,
  MPX_PS3_MAX_QUADS = 512
};

typedef struct MpxPs3QuadVertex {
  float x;
  float y;
  uint32_t rgba;
  float u;
  float v;
} MpxPs3QuadVertex;

typedef struct MpxPs3Context {
  bool initialized;
  MpxTier tier;
  uint16_t fb_width;
  uint16_t fb_height;
  uint32_t submitted_quads;
  uint32_t submitted_video_planes;
  MpxPs3QuadVertex quad_ring[MPX_PS3_MAX_QUADS * 4];
  MpxSockNetContext net_ctx;
  bool network_ready; /* target SDK network stack initialized */
  MpxPcmRingAudio audio_ctx;
  MpxKeyValueStorage storage_ctx;
  MpxMediaPlayer media_ctx;
  MpxMediaHal media_hal;
  MpxAudioHal audio_hal;
} MpxPs3Context;

MpxStatus mpx_ps3_hal_init(MpxPs3Context *ctx, MpxTier tier,
                           MpxPlatformHal *out_hal);
MpxStatus mpx_ps3_hal_shutdown(MpxPs3Context *ctx);

#ifdef __cplusplus
}
#endif

#endif /* MPX_PS3_HAL_H */
