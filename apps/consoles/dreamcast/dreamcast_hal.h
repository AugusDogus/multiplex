#ifndef MPX_DREAMCAST_HAL_H
#define MPX_DREAMCAST_HAL_H

#include "mpx_media_decoder.h"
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
 *  - Mbed TLS for https/wss (MPX_DC_TLS builds)
 *  - AICA PCM stream fed from the shared ring by one KOS thread
 *  - Software H.264 / MPEG-2 / AAC decode, shown as a YUV422 texture
 *  - Credentials in a VMU file, or in RAM without a memory card
 * ============================================================================ */

enum {
  MPX_DC_MAIN_RAM_BYTES = 16 * 1024 * 1024,
  /* Covers DNS, a software TLS handshake and one whole HLS segment. */
  MPX_DC_NET_TIMEOUT_MS = 15000
};

typedef struct MpxDreamcastContext {
  bool initialized;
  bool progressive_480p; /* VGA cable; otherwise 480i */
  uint32_t frames_presented;
  MpxDcQuadList quads;
  MpxSockNetContext net_ctx;
  MpxPcmRingAudio audio_ctx;
  MpxAudioHal ring_audio; /* wrapped so AICA stops before open/close */
  MpxKeyValueStorage storage_ctx; /* host contract builds; else the VMU */
  MpxMediaPlayer media_ctx;
  MpxMediaHal media_hal;
  MpxAudioHal audio_hal;
  /* KOS subsystems (always false in host contract builds) */
  bool audio_ready;
  bool tls_ready;
  uint32_t last_buttons_held;
  MpxDcMedia *media; /* NULL until a decoder is open */
  uint32_t video_uploads;
  volatile uint32_t aica_nonzero; /* audible samples handed to the AICA */
} MpxDreamcastContext;

MpxStatus mpx_dreamcast_hal_init(MpxDreamcastContext *ctx,
                                 MpxPlatformHal *out_hal);
/* Brings the network and TLS up beside the interface, for as long as it takes. */
bool mpx_dreamcast_hal_start_network(MpxDreamcastContext *ctx);
/* Whether the console has an address and TLS is ready. Otherwise why says what is
 * missing, or MPX_REACH_FIRST while it may still come. */
bool mpx_dreamcast_hal_network_up(MpxReachWhy *why, int32_t *code);
/* Attaches the FFmpeg decoders to the player. MPX_ERR_UNSUPPORTED in host
 * contract builds, which do not link them. */
MpxStatus mpx_dreamcast_hal_open_video_decoder(MpxDreamcastContext *ctx);
MpxStatus mpx_dreamcast_hal_shutdown(MpxDreamcastContext *ctx);

#ifdef __cplusplus
}
#endif

#endif /* MPX_DREAMCAST_HAL_H */
