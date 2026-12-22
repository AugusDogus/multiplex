#ifndef MPX_DREAMCAST_HAL_H
#define MPX_DREAMCAST_HAL_H

#include "dreamcast_pvr.h"
#include "mpx_console_io.h"
#include "mpx_core.h"
#include "mpx_hal.h"
#include "mpx_player.h"
#include "mpx_sock_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Sega Dreamcast SH-4 + PowerVR2 (KallistiOS) HAL
 *  - PVR2 draws every MpxDrawList quad (no CPU framebuffer), one presorted
 *    translucent list per frame
 *  - Maple controller input, KOS BSD sockets over the Broadband/LAN Adapter
 *  - AICA PCM stream fed from the shared ring by one KOS thread
 *  - Video decode is unsupported: a 200 MHz SH-4 has no H.264 hardware
 * ============================================================================ */

enum {
  MPX_DC_MAIN_RAM_BYTES = 16 * 1024 * 1024
};

typedef struct MpxDreamcastContext {
  bool initialized;
  bool progressive_480p; /* VGA cable; otherwise 480i */
  uint32_t frames_presented;
  MpxDcQuadList quads;
  MpxSockNetContext net_ctx;
  MpxPcmRingAudio audio_ctx;
  MpxAudioHal ring_audio; /* wrapped so AICA stops before open/close */
  MpxKeyValueStorage storage_ctx;
  MpxMediaPlayer media_ctx;
  MpxMediaHal media_hal;
  MpxAudioHal audio_hal;
  /* KOS subsystems (always false in host contract builds) */
  bool network_ready; /* adapter present with a DHCP lease */
  bool audio_ready;
  uint32_t last_buttons_held;
} MpxDreamcastContext;

MpxStatus mpx_dreamcast_hal_init(MpxDreamcastContext *ctx,
                                 MpxPlatformHal *out_hal);
/* Always MPX_ERR_UNSUPPORTED: no video decoder is proven on this console. */
MpxStatus mpx_dreamcast_hal_open_video_decoder(MpxDreamcastContext *ctx);
MpxStatus mpx_dreamcast_hal_shutdown(MpxDreamcastContext *ctx);

#ifdef __cplusplus
}
#endif

#endif /* MPX_DREAMCAST_HAL_H */
