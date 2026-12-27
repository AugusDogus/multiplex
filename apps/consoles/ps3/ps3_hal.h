#ifndef MPX_PS3_HAL_H
#define MPX_PS3_HAL_H

#include "mpx_console_io.h"
#include "mpx_core.h"
#include "mpx_fb_render.h"
#include "mpx_hal.h"
#include "mpx_player.h"
#include "mpx_sock_hal.h"

#if (defined(__PS3__) || defined(__PSL1GHT__)) &&                              \
    !defined(MPX_HOST_CONTRACT_CHECK)
#define MPX_PS3_SDK 1
#include <rsx/gcm_sys.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* PPU software rendering, copied into RSX display buffers. */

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
  MpxFbRenderer fb_renderer;
  uint32_t *fb_pixels;
  uint32_t fb_stride_px;
#if defined(MPX_PS3_SDK)
  gcmContextData *rsx_ctx;
  uint32_t *buffers[2];
  uint32_t buffer_stride_px;
  uint32_t cur_buf;
  bool flip_pending;
  MpxInputState pad;
  uint32_t audio_port;
  const volatile uint64_t *audio_read_index;
  float *audio_samples;
  bool audio_ready;
#endif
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
#if defined(MPX_PS3_SDK)
/* Microseconds from an arbitrary origin, for MpxConsoleHooks.now_us. */
uint64_t mpx_ps3_now_us(void *ctx);
#endif

#ifdef __cplusplus
}
#endif

#endif /* MPX_PS3_HAL_H */
