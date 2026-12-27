#ifndef MPX_CONSOLE_CODEC_H
#define MPX_CONSOLE_CODEC_H

/*
 * FFmpeg H.264 / MPEG-2 / AAC-LC decoder for consoles that draw with
 * MpxFbRenderer. It is the Dreamcast's queued decoder with this console's
 * limits: segments wait compressed and are decoded just ahead of the playback
 * position. libavcodec allocates, so this lives outside packages/mpx-core/src
 * and *_hal.c, which the zero-malloc audit covers.
 *
 * Override the limits with -D for every file that includes this header.
 */

#ifndef MPX_CODEC_MAX_W
#define MPX_CODEC_MAX_W 1280
#endif
#ifndef MPX_CODEC_MAX_H
#define MPX_CODEC_MAX_H 720
#endif
/* Holds one segment and the end of the last: 10 s at 12 Mbps is 15 MB. */
#ifndef MPX_CODEC_VIDEO_FIFO_BYTES
#define MPX_CODEC_VIDEO_FIFO_BYTES (8 * 1024 * 1024)
#endif
#ifndef MPX_CODEC_AUDIO_FIFO_BYTES
#define MPX_CODEC_AUDIO_FIFO_BYTES (512 * 1024)
#endif
#ifndef MPX_CODEC_FIFO_UNITS
#define MPX_CODEC_FIFO_UNITS 2048
#endif
/* More than one needs an FFmpeg built with threads. */
#ifndef MPX_CODEC_THREADS
#define MPX_CODEC_THREADS 1
#endif
#ifndef MPX_CODEC_FAST
#define MPX_CODEC_FAST 0
#endif
/* The bitrate mpx_dc_media_cap_url() asks for, on consoles that need it. */
#ifndef MPX_CODEC_KBPS
#define MPX_CODEC_KBPS 4000
#endif

#define MPX_DC_VIDEO_MAX_W MPX_CODEC_MAX_W
#define MPX_DC_VIDEO_MAX_H MPX_CODEC_MAX_H
#define MPX_DC_VIDEO_KBPS MPX_CODEC_KBPS
#define MPX_DC_VIDEO_FIFO_BYTES MPX_CODEC_VIDEO_FIFO_BYTES
#define MPX_DC_AUDIO_FIFO_BYTES MPX_CODEC_AUDIO_FIFO_BYTES
#define MPX_DC_FIFO_UNITS MPX_CODEC_FIFO_UNITS
#define MPX_DC_VIDEO_THREADS MPX_CODEC_THREADS
#define MPX_DC_FAST_DECODE MPX_CODEC_FAST
#include "../dreamcast/dreamcast_media.h"

#include "mpx_fb_render.h"

typedef struct MpxConsoleCodec {
  MpxDcMedia media;
  MpxFbRenderer *fb;
} MpxConsoleCodec;

MpxStatus mpx_console_codec_init(MpxConsoleCodec *dec);
/* Call after mpx_player_init and before opening a stream. */
MpxStatus mpx_console_codec_attach(MpxConsoleCodec *dec, MpxMediaPlayer *player,
                                   MpxFbRenderer *fb_opt);
/* MpxConsoleHooks.decoder_status and .reset_decoder, with an MpxConsoleCodec
 * as ctx. Without the reset, a title starts with the last one's leftovers. */
MpxStatus mpx_console_codec_status(void *dec);
void mpx_console_codec_reset(void *dec);
/* Prints what was decoded, as MPX_CODEC key=value pairs. */
void mpx_console_codec_log(const MpxConsoleCodec *dec);
void mpx_console_codec_free(MpxConsoleCodec *dec);

#endif /* MPX_CONSOLE_CODEC_H */
