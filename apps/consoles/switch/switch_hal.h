#ifndef MPX_SWITCH_HAL_H
#define MPX_SWITCH_HAL_H

#include "mpx_console_io.h"
#include "mpx_core.h"
#include "mpx_hal.h"
#include "mpx_player.h"
#include "mpx_sock_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Nintendo Switch (devkitA64 + libnx + deko3d) Hardware Quad & NVDEC HAL
 *  - Dynamic Tier 3 (1280x720 handheld) / Tier 2 (1920x1080 docked) switching
 *  - deko3d native Maxwell GPU command-buffer quad submission
 *  - Optional NVDEC / ffmpeg-nvtegra decode hook behind clean MIT boundary
 * ============================================================================ */

enum {
  MPX_SWITCH_RAM_BUDGET_BYTES = 1024 * 1024 * 1024,
  MPX_SWITCH_MAX_QUADS = 1024
};

typedef struct MpxSwitchNvdecHook {
  void *ctx;
  MpxStatus (*decode_nalu)(void *ctx, const uint8_t *nalu, size_t len,
                           uint64_t pts_ms);
  MpxStatus (*bind_nv12_plane)(void *ctx, uint32_t descriptor_slot);
} MpxSwitchNvdecHook;

typedef struct MpxSwitchVertex {
  float x;
  float y;
  uint32_t rgba;
  float u;
  float v;
} MpxSwitchVertex;

typedef struct MpxSwitchContext {
  bool initialized;
  bool docked;
  MpxTier tier;
  uint16_t fb_width;
  uint16_t fb_height;
  uint32_t submitted_quads;
  uint32_t submitted_nv12_planes;
  MpxSwitchVertex vbuf[MPX_SWITCH_MAX_QUADS * 4];
  MpxSwitchNvdecHook nvdec_hook;
  MpxSockNetContext net_ctx;
  bool network_ready; /* target SDK network stack initialized */
  MpxPcmRingAudio audio_ctx;
  MpxKeyValueStorage storage_ctx;
  MpxMediaPlayer media_ctx;
  MpxMediaHal media_hal;
  MpxAudioHal audio_hal;
} MpxSwitchContext;

MpxStatus mpx_switch_hal_init(MpxSwitchContext *ctx, bool docked,
                              MpxPlatformHal *out_hal);
MpxStatus mpx_switch_hal_attach_nvdec(MpxSwitchContext *ctx,
                                      MpxSwitchNvdecHook hook);
MpxStatus mpx_switch_hal_shutdown(MpxSwitchContext *ctx);

#ifdef __cplusplus
}
#endif

#endif /* MPX_SWITCH_HAL_H */
