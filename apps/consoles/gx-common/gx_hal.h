#ifndef MPX_GX_HAL_H
#define MPX_GX_HAL_H

#include "mpx_console_io.h"
#include "mpx_player.h"
#include "mpx_sock_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Native Flipper / Hollywood GX Hardware GPU-Quad HAL (GameCube & Wii)
 * Clean-room MIT implementation:
 *  - Direct GX FIFO hardware quad submission (zero CPU 640x480 RGBA rasterizer)
 *  - Clean-room 8-stage TEV YUV420p -> RGB BT.601 hardware planar combiner
 *  - Optional external media decode hook keeps GPL decoders out of core
 * ============================================================================ */

typedef enum MpxGxConsoleModel {
  MPX_GX_MODEL_GAMECUBE = 0,
  MPX_GX_MODEL_WII = 1
} MpxGxConsoleModel;

/* Optional boundary for pluggable MPEG-2/H.264 decoder (keeps core MIT). */
typedef struct MpxGxYuv420Frame {
  const uint8_t *y_plane;
  const uint8_t *u_plane;
  const uint8_t *v_plane;
  uint16_t width;
  uint16_t height;
  uint16_t y_stride;
  uint16_t uv_stride;
  uint64_t pts_ms;
} MpxGxYuv420Frame;

typedef struct MpxGxDecodeHook {
  void *ctx;
  MpxStatus (*pull_frame)(void *ctx, uint64_t position_ms,
                          MpxGxYuv420Frame *out_frame);
} MpxGxDecodeHook;

enum {
  MPX_GX_MAX_TEXTURES = 32,
  MPX_GX_FIFO_SIZE_BYTES = 256 * 1024
};

typedef struct MpxGxTexSlot {
  bool in_use;
  uint32_t texture_id;
  uint16_t width;
  uint16_t height;
  void *tex_data_32b; /* 32-byte aligned tiled GX_TF_RGB565 / GX_TF_RGBA8 */
} MpxGxTexSlot;

typedef struct MpxGxContext {
  MpxGxConsoleModel model;
  bool initialized;
  bool progressive_480p;
  uint16_t fb_width;
  uint16_t fb_height;
  uint32_t submitted_quads;
  uint32_t submitted_video_planes;
  uint32_t yuv_quads;
  uint32_t last_buttons_held;
  MpxGxTexSlot textures[MPX_GX_MAX_TEXTURES];
  MpxGxDecodeHook decode_hook;
  MpxSockNetContext net_ctx;
  bool network_ready;
  char local_ip[16], gateway_ip[16];
  MpxPcmRingAudio audio_ctx;
  MpxMediaPlayer media_ctx;
  MpxMediaHal media;
  MpxKeyValueStorage storage_ctx;
  MpxStorageHal ram_storage;
  bool card_mounted;
  bool isfs_mounted;
} MpxGxContext;

MpxStatus mpx_gx_hal_init(MpxGxContext *ctx, MpxGxConsoleModel model,
                          MpxPlatformHal *out_hal);

MpxStatus mpx_gx_hal_init_network(MpxGxContext *ctx, bool use_dhcp,
                                  int max_retries);
MpxStatus mpx_gx_hal_step_media(MpxGxContext *ctx, uint32_t delta_ms);

MpxStatus mpx_gx_hal_attach_decoder(MpxGxContext *ctx, MpxGxDecodeHook hook);

MpxStatus mpx_gx_hal_shutdown(MpxGxContext *ctx);

#ifdef __cplusplus
}
#endif

#endif /* MPX_GX_HAL_H */
