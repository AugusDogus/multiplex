#ifndef MPX_GX_HAL_H
#define MPX_GX_HAL_H

#include "mpx_media_decoder.h"
#include "mpx_app.h"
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
 *  - Video from the Dreamcast's FFmpeg decoder, whose limits fit these too
 * ============================================================================ */

typedef enum MpxGxConsoleModel {
  MPX_GX_MODEL_GAMECUBE = 0,
  MPX_GX_MODEL_WII = 1
} MpxGxConsoleModel;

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
  bool wide; /* The Wii is set to a 16:9 TV. */
  uint16_t fb_width;
  uint16_t fb_height;
  uint32_t submitted_quads;
  uint32_t submitted_video_planes;
  uint32_t yuv_quads, yuv_uploads;
  uint32_t yuv_serial; /* The picture in the video textures. */
  uint32_t last_buttons_held;
  MpxPad pad; /* The controller last used. */
  MpxGxTexSlot textures[MPX_GX_MAX_TEXTURES];
  MpxDcMedia *decoder; /* NULL shows the idle backdrop. */
  MpxSockNetContext net_ctx;
  bool network_ready;
  int32_t network_code; /* libogc's answer to the last try. */
  char local_ip[16], gateway_ip[16];
  MpxPcmRingAudio audio_ctx;
  volatile uint32_t heard; /* Samples played that were not silence. */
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

MpxStatus mpx_gx_hal_shutdown(MpxGxContext *ctx);

#ifdef __cplusplus
}
#endif

#endif /* MPX_GX_HAL_H */
