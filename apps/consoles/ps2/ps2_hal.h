#ifndef MPX_PS2_HAL_H
#define MPX_PS2_HAL_H

#include "mpx_app.h"
#include "ps2_card.h"
#include "ps2_gs.h"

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
 * PlayStation 2
 *  - The Graphics Synthesizer draws the shared quad list (ps2_gs.h) in two
 *    frames of 640x480, and scales and blends the film
 *  - ps2ip (lwIP) + Mbed TLS 3.6.3 networking & DualShock 2 pad HAL
 *  - H.264 decoded by FFmpeg on the EE (../shared/mpx_console_codec.h)
 *  - audsrv 48 kHz stereo PCM, fed from the shared PCM ring by its own thread
 * ============================================================================ */

enum {
  MPX_PS2_TEX_POOL_BYTES = MPX_ART_POOL_SD,
  MPX_PS2_AUDIO_RATE_HZ = 48000,
  MPX_PS2_AUDIO_CHANNELS = 2,
  /* What audsrv has queued: ten chunks of 512 frames, less up to one that has gone. */
  MPX_PS2_AUDIO_QUEUED_MS = 101,
  MPX_PS2_EE_RAM_BUDGET_BYTES = 32 * 1024 * 1024
};

typedef struct MpxPs2Context {
  bool initialized;
  MpxDcQuadList quads;
  MpxPs2Gs packets;
  MpxFbRenderer artwork; /* Holds pictures, and the hook of the decoder. */
  uint32_t back;         /* Which of the two frames is drawn next. */
  bool changed;          /* That one differs from what is shown. */
  bool rebuild;          /* Its page has to be put together anew. */
  uint32_t frames_presented, pages_built;
  MpxSockNetContext net_ctx;
  MpxReachWhy network_fault; /* why the drivers did not start, or FIRST */
  int32_t network_code;      /* and what the one that failed answered */
  MpxPcmRingAudio audio_ctx;
  MpxDcVmuStorage storage_ctx; /* RAM, and a memory card if there is one */
  MpxMediaPlayer media_ctx;
  MpxMediaHal media_hal;
  MpxAudioHal audio_hal;
  /* Target SDK subsystems (always false in host contract builds) */
  bool gs_ready;          /* the display is on and has the letters */
  bool pad_ready;         /* libpad port 0 slot 0 open */
  bool pad_analog_locked; /* DualShock analog mode requested */
  bool audio_ready;       /* audsrv RPC bound with a valid format */
  uint32_t audio_rate_hz; /* format currently programmed into audsrv */
  uint8_t audio_channels;
  uint32_t last_buttons_held;
} MpxPs2Context;

MpxStatus mpx_ps2_hal_init(MpxPs2Context *ctx, MpxPlatformHal *out_hal);
MpxStatus mpx_ps2_hal_shutdown(MpxPs2Context *ctx);
#if defined(_EE)
/* Microseconds since boot, for MpxConsoleHooks.now_us. */
uint64_t mpx_ps2_now_us(void *ctx);
/* Whether the console has an address yet. Otherwise why says what it waits for, or
 * MPX_REACH_FIRST while that may still come. */
bool mpx_ps2_network_up(MpxPs2Context *ctx, MpxReachWhy *why);
/* Sends what is printed to UDP port 18194 of every computer on the local
 * network, since the console has nowhere to show it. */
void mpx_ps2_log_to_network(void);
#endif

#ifdef __cplusplus
}
#endif

#endif /* MPX_PS2_HAL_H */
