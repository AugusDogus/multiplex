#ifndef MPX_PS4_HAL_H
#define MPX_PS4_HAL_H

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
 * PlayStation 4 (OpenOrbis + libSceVideoOut BGRA8 + libScePad + libSceAudioOut)
 *  - Tier 2 (1920x1080@60) double-buffered linear BGRA8 direct-memory scanout
 *  - Pure-C11 zero-malloc MpxFbRenderer DrawList rasterizer
 *  - H.264/MPEG-2/AAC through FFmpeg (../shared/mpx_console_codec.h)
 *  - libSceNet + DualShock 4 libScePad + 48 kHz stereo libSceAudioOut
 * ============================================================================ */

#define MPX_PS4_RAM_BUDGET_BYTES (UINT64_C(2048) * 1024u * 1024u)

enum {
  MPX_PS4_MAX_QUADS = 1024,
  MPX_PS4_FB_COUNT = 2
};

typedef struct MpxPs4VideodecHook {
  void *ctx;
  MpxStatus (*decode_au)(void *ctx, const uint8_t *au, size_t len,
                         uint64_t pts_ms);
  MpxStatus (*bind_gl_nv12)(void *ctx, uint32_t y_tex, uint32_t uv_tex);
} MpxPs4VideodecHook;

typedef struct MpxPs4Quad {
  MpxRect rect;
  MpxColor color;
  uint32_t texture_id;
} MpxPs4Quad;

typedef struct MpxPs4Context {
  bool initialized;
  uint16_t fb_width;
  uint16_t fb_height;
  uint32_t submitted_quads;
  uint32_t submitted_video_planes;
  MpxPs4Quad quads[MPX_PS4_MAX_QUADS];
  MpxPs4VideodecHook videodec_hook;
  MpxFbRenderer fb_renderer;
  uint32_t *fb_pixels;
  uint32_t fb_stride_px;
  int32_t video_handle;
  uint64_t flip_queue;
  bool flip_queue_ready;
  void *dmem_addr;
  int64_t dmem_offset;
  size_t dmem_size;
  uint32_t *video_buffers[MPX_PS4_FB_COUNT];
  int32_t active_fb;
  int64_t flip_arg;
  bool buffers_registered;
  int32_t user_id;
  bool user_service_ready;
  int32_t pad_handle;
  uint32_t prev_buttons;
  int32_t audio_handle;
  bool audio_out_ready;
  MpxSockNetContext net_ctx;
  bool network_ready; /* target SDK network stack initialized */
  MpxPcmRingAudio audio_ctx;
  MpxKeyValueStorage storage_ctx;
  MpxMediaPlayer media_ctx;
  MpxMediaHal media_hal;
  MpxAudioHal audio_hal;
} MpxPs4Context;

MpxStatus mpx_ps4_hal_init(MpxPs4Context *ctx, MpxPlatformHal *out_hal);
MpxStatus mpx_ps4_hal_attach_videodec(MpxPs4Context *ctx,
                                      MpxPs4VideodecHook hook);
MpxStatus mpx_ps4_hal_shutdown(MpxPs4Context *ctx);

#ifdef __cplusplus
}
#endif

#endif /* MPX_PS4_HAL_H */
