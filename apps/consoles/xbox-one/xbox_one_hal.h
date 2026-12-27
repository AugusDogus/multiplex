#ifndef MPX_XBOX_ONE_HAL_H
#define MPX_XBOX_ONE_HAL_H

#include "../shared/mpx_console_bands.h"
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
 * Xbox One, One S and One X in retail Developer Mode
 *  - One package for all three. The interface is 1080p on each.
 *  - Console build (UWP): several cores draw the interface, Direct3D 11 lays
 *    it over the video (xbox_one_screen.cpp), Windows.Gaming.Input, XAudio2 and
 *    the app's LocalState folder (xbox_one_uwp.cpp).
 *  - Desktop build (Win32): every DrawList renders through mpx_fb_render into
 *    a 1920x1080 top-down BGRA8 DIB presented with StretchDIBits, XInput +
 *    keyboard input, waveOut 48 kHz stereo S16LE audio, and %LOCALAPPDATA%
 *    persistent storage. One live context per process (the framebuffer,
 *    texture pool and window are static).
 * ============================================================================ */

typedef enum MpxXboxOneModel {
  MPX_XBOX_ONE_ORIGINAL = 0, /* Durango: 1080p60 SDR, Tier 2, 5 GiB app budget */
  MPX_XBOX_ONE_S = 1,        /* Edmonton: 1080p60 UI / 4K HDR10 video, Tier 2 */
  MPX_XBOX_ONE_X = 2         /* Scorpio: 4K60 HDR10, Tier 2/1, 9 GiB app budget */
} MpxXboxOneModel;

enum {
  MPX_XBOX_ONE_MAX_QUADS = 1024,
  MPX_XBOX_ONE_FB_W = 1920,
  MPX_XBOX_ONE_FB_H = 1080,
  MPX_XBOX_ONE_TEX_POOL_BYTES = MPX_ART_POOL_FHD
};

typedef struct MpxXboxOneQuad {
  MpxRect rect;
  MpxColor color;
  uint32_t texture_id;
} MpxXboxOneQuad;

typedef struct MpxXboxOneContext {
  bool initialized;
  MpxXboxOneModel model;
  MpxTier tier;
  bool hdr10_enabled;
  uint16_t output_width;
  uint16_t output_height;
  uint64_t app_mem_budget_bytes;
  uint32_t submitted_quads;
  uint32_t submitted_video_planes;
  MpxXboxOneQuad quads[MPX_XBOX_ONE_MAX_QUADS];
  MpxSockNetContext net_ctx;
  bool network_ready; /* target SDK network stack initialized */
  MpxPcmRingAudio audio_ctx;
  MpxKeyValueStorage storage_ctx;
  MpxMediaPlayer media_ctx;
  MpxMediaHal media_hal;
  MpxAudioHal audio_hal;
  /* Software framebuffer: MPX_FB_PIX_ARGB8888 words, i.e. top-down BI_RGB
   * BGRA8 DIB bytes on x86-64. fb_pixels stays valid until shutdown. */
  MpxFbRenderer fb_renderer;
  MpxBands bands; /* redraws only what changed */
  uint32_t *fb_pixels;
  uint32_t fb_width;
  uint32_t fb_height;
  uint32_t fb_stride_px;
  /* Console build: where the picture goes, and what is around it. */
  int32_t video_at[4];
  MpxColor video_behind;
  /* The sound lags what was decoded by this, in 1/16 ms, and so must the
   * picture. */
  int32_t sound_lag_q4;
  uint32_t sound_heard; /* samples played that were not silence */
  uint32_t sound_gaps;  /* times it ran dry */
  uint32_t draw_threads;
  uint32_t input_prev_buttons;
  bool window_open;        /* Win32 window created (false when headless) */
  bool audio_open;         /* sound device opened */
  bool storage_persistent; /* %LOCALAPPDATA%\Multiplex, else RAM */
  bool quit_requested;     /* WM_CLOSE / WM_QUIT observed */
} MpxXboxOneContext;

/* Detects Xbox One vs Xbox One S vs Xbox One X at runtime (or uses override). */
MpxXboxOneModel mpx_xbox_one_detect_model(void);

MpxStatus mpx_xbox_one_hal_init(MpxXboxOneContext *ctx, MpxXboxOneModel model,
                                MpxPlatformHal *out_hal);
MpxStatus mpx_xbox_one_hal_shutdown(MpxXboxOneContext *ctx);

#ifdef __cplusplus
}
#endif

#endif /* MPX_XBOX_ONE_HAL_H */
