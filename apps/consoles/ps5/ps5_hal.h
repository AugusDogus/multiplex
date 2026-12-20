#ifndef MPX_PS5_HAL_H
#define MPX_PS5_HAL_H

#include "mpx_console_io.h"
#include "mpx_core.h"
#include "mpx_hal.h"
#include "mpx_player.h"
#include "mpx_sock_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * PlayStation 5 (ps5-payload-dev/sdk + FreeBSD POSIX + libSceVideodec2) HAL
 *  - Tier 2 (1920x1080 logical -> 4K60 HDR10 swapchain scanout)
 *  - libSceVideodec2 VCN 2.0 HEVC/VP9/AV1 hardware decode hook
 *  - Native FreeBSD POSIX sockets + DualSense input
 * ============================================================================ */

#define MPX_PS5_RAM_BUDGET_BYTES (UINT64_C(4096) * 1024u * 1024u)

enum {
  MPX_PS5_MAX_QUADS = 1024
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
