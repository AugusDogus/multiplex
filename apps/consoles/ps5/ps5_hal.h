#ifndef MPX_PS5_HAL_H
#define MPX_PS5_HAL_H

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
 * PlayStation 5 (ps5-payload-dev/sdk + libSceVideoOut + libScePad + AudioOut)
 *  - Tier 2 (1920x1080@60) double-buffered linear BGRA8 direct-memory scanout
 *  - Pure-C11 zero-malloc MpxFbRenderer DrawList rasterizer
 *  - libSceVideodec2 VCN 2.0 HEVC/VP9/AV1 hardware decode hook
 *  - Native FreeBSD POSIX sockets + DualSense libScePad + 48 kHz libSceAudioOut
 * ============================================================================ */

#define MPX_PS5_RAM_BUDGET_BYTES (UINT64_C(4096) * 1024u * 1024u)

enum {
  MPX_PS5_MAX_QUADS = 1024,
  MPX_PS5_FB_COUNT = 2
};

typedef struct MpxPs5Videodec2Hook {
  void *ctx;
  MpxStatus (*decode_au)(void *ctx, const uint8_t *au, size_t len,
                         uint64_t pts_ms);
  MpxStatus (*present_hdr10_plane)(void *ctx, MpxRect dest_rect);
} MpxPs5Videodec2Hook;

typedef struct MpxPs5Quad {
  MpxRect rect;
  MpxColor color;
  uint32_t texture_id;
} MpxPs5Quad;

typedef struct MpxPs5Context {
  bool initialized;
  bool hdr10_output;
  uint16_t fb_width;
  uint16_t fb_height;
  uint32_t submitted_quads;
  uint32_t submitted_video_planes;
  MpxPs5Quad quads[MPX_PS5_MAX_QUADS];
  MpxPs5Videodec2Hook videodec2_hook;
  MpxFbRenderer fb_renderer;
  uint32_t *fb_pixels;
  uint32_t fb_stride_px;
  int32_t video_handle;
  uint64_t flip_queue;
  bool flip_queue_ready;
  void *dmem_addr;
  int64_t dmem_offset;
  size_t dmem_size;
  uint32_t *video_buffers[MPX_PS5_FB_COUNT];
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
} MpxPs5Context;

MpxStatus mpx_ps5_hal_init(MpxPs5Context *ctx, bool hdr10_output,
                           MpxPlatformHal *out_hal);
MpxStatus mpx_ps5_hal_attach_videodec2(MpxPs5Context *ctx,
                                       MpxPs5Videodec2Hook hook);
MpxStatus mpx_ps5_hal_shutdown(MpxPs5Context *ctx);

#ifdef __cplusplus
}
#endif

#endif /* MPX_PS5_HAL_H */
