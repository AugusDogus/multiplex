#ifndef MPX_XBOX_HAL_H
#define MPX_XBOX_HAL_H

#include "../dreamcast/dreamcast_media.h"
#include "../dreamcast/dreamcast_pvr.h"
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
 * Original Xbox (nxdk, NV2A over pbkit)
 *  - Draw lists become the quads of ../dreamcast/dreamcast_pvr.c, which the
 *    NV2A blends (xbox_gpu.c). Video is a YUY2 texture under the interface.
 *  - XID gamepads over nxdk usbh, AC97 48 kHz stereo PCM via XAudio
 *  - 64 MiB unified RAM, nxdk lwIP, Mbed TLS 3.6
 *  - MPX_XBOX_CODECS: FFmpeg decoding through ../dreamcast/dreamcast_media.c
 * ============================================================================ */

enum { MPX_XBOX_RAM_BUDGET_BYTES = 64 * 1024 * 1024 };

typedef struct MpxXboxContext {
  bool initialized;
  uint32_t frames_presented;
  MpxDcQuadList quads;
  const MpxDcVideoFrame *picture; /* due this frame, or NULL */
  MpxSockNetContext net_ctx;
  bool network_ready; /* target SDK network stack initialized */
  MpxPcmRingAudio audio_ctx;
  MpxKeyValueStorage storage_ctx;
  MpxMediaPlayer media_ctx;
  MpxMediaHal media_hal;
  MpxAudioHal audio_hal;
  uint32_t input_last_held;
  /* true: E:\UDATA\4d50584d files; false: RAM key-value fallback. */
  bool storage_persistent;
  /* The dashboard's setting. The TV makes the picture wider by a third. */
  bool widescreen;
  uint32_t audio_submitted; /* AC97 DMA buffers handed over since the start */
  uint32_t sound_heard;     /* samples handed over that were not silence */
  uint32_t sound_padded;    /* frames of silence added for lack of sound */
  /* Decoded sound is heard this much later, in 1/16 ms, and so must be shown
   * the picture that goes with it. */
  int32_t sound_lag_q4;
} MpxXboxContext;

MpxStatus mpx_xbox_hal_init(MpxXboxContext *ctx, MpxPlatformHal *out_hal);
/* The network comes up beside the interface. network_ready is final, and
 * requests are allowed, once this returns true. */
bool mpx_xbox_hal_network_settled(void);
/* The decoder's first unrecoverable error, which ends playback. */
MpxStatus mpx_xbox_hal_decoder_status(void);
/* The decoder, for its counters. NULL without one. */
const struct MpxDcMedia *mpx_xbox_hal_media(void);
MpxStatus mpx_xbox_hal_shutdown(MpxXboxContext *ctx);

#ifdef __cplusplus
}
#endif

#endif /* MPX_XBOX_HAL_H */
