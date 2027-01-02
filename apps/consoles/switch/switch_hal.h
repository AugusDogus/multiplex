#ifndef MPX_SWITCH_HAL_H
#define MPX_SWITCH_HAL_H

#include "mpx_console_io.h"
#include "mpx_core.h"
#include "mpx_fb_render.h"
#include "mpx_hal.h"
#include "mpx_player.h"
#include "mpx_sock_hal.h"

#if defined(__SWITCH__) && !defined(MPX_HOST_CONTRACT_CHECK)
#define MPX_SWITCH_LIBNX
#include <switch.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* One 1280x720 picture, drawn by the CPU. It fills the handheld screen, and the
 * system scales it to the television in the dock. The interface is Tier 3 in
 * both, so text is drawn at its own size and the server is never asked for more
 * than the 720p the decoder takes. */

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
  uint16_t fb_width;
  uint16_t fb_height;
  uint32_t *fb_pixels;
  uint32_t fb_stride_px;
  MpxFbRenderer fb_renderer;
#ifdef MPX_SWITCH_LIBNX
  Framebuffer nwin_fb;
  PadState pad;
  bool audout_ready;
  uint64_t sound_sent;  /* frames handed to audout since it started */
  int32_t sound_lag_q4; /* sixteenths of a millisecond, smoothed */
  bool keeps_bright, keeps_awake; /* what the system was told */
#endif
  uint32_t submitted_quads;
  uint32_t submitted_nv12_planes;
  MpxSwitchVertex vbuf[MPX_SWITCH_MAX_QUADS * 4];
  MpxSwitchNvdecHook nvdec_hook;
  MpxSockNetContext net_ctx;
  bool network_ready; /* target SDK network stack initialized */
  int32_t network_code; /* and what it answered otherwise */
  MpxPcmRingAudio audio_ctx;
  MpxKeyValueStorage storage_ctx;
  MpxMediaPlayer media_ctx;
  MpxMediaHal media_hal;
  MpxAudioHal audio_hal;
} MpxSwitchContext;

MpxStatus mpx_switch_hal_init(MpxSwitchContext *ctx, MpxPlatformHal *out_hal);
/* Sockets may only be used once this has worked. */
bool mpx_switch_hal_start_network(MpxSwitchContext *ctx);
MpxStatus mpx_switch_hal_attach_nvdec(MpxSwitchContext *ctx,
                                      MpxSwitchNvdecHook hook);
void mpx_switch_hal_stop_network(MpxSwitchContext *ctx);
MpxStatus mpx_switch_hal_shutdown(MpxSwitchContext *ctx);

#ifdef __cplusplus
}
#endif

#endif /* MPX_SWITCH_HAL_H */
