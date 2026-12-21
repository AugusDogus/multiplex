#ifndef MPX_CONSOLE_CODEC_H
#define MPX_CONSOLE_CODEC_H

/*
 * Portable FFmpeg (libavcodec) H.264 + MPEG-2 + AAC-LC Media Decoder for
 * Console Targets. Lives outside packages/mpx-core/src/ and *_hal.c so the
 * core zero-malloc nm -u audit remains strict while every console target
 * linking libavcodec gets real decoded video frames (YUV420p -> MpxFbRenderer)
 * and 48 kHz stereo S16LE PCM audio (-> MpxMediaPlayer -> hardware audio HAL).
 */

#include "mpx_fb_render.h"
#include "mpx_player.h"

#include <stdbool.h>
#include <stdint.h>

#ifndef MPX_CODEC_MAX_W
#define MPX_CODEC_MAX_W 1280
#endif
#ifndef MPX_CODEC_MAX_H
#define MPX_CODEC_MAX_H 720
#endif
#ifndef MPX_CODEC_PCM_FRAMES
#define MPX_CODEC_PCM_FRAMES (48000 * 2)
#endif

enum {
  MPX_CODEC_STAGE_BYTES = 16384,
  MPX_CODEC_STAGE_PAD = 64,
  MPX_CODEC_YUV_BYTES =
      (MPX_CODEC_MAX_W * MPX_CODEC_MAX_H) +
      2 * (((MPX_CODEC_MAX_W + 1) / 2) * ((MPX_CODEC_MAX_H + 1) / 2))
};

typedef struct AVCodecContext AVCodecContext;
typedef struct AVCodecParserContext AVCodecParserContext;
typedef struct AVPacket AVPacket;
typedef struct AVFrame AVFrame;

typedef struct MpxConsoleCodecStream {
  AVCodecContext *codec;
  AVCodecParserContext *parser;
  int codec_id;
} MpxConsoleCodecStream;

typedef struct MpxConsoleCodec {
  MpxConsoleCodecStream video;
  MpxConsoleCodecStream audio;
  AVPacket *packet;
  AVFrame *frame;
  MpxMediaPlayer *player;
  MpxFbRenderer *fb;

  MpxStatus error;
  uint64_t corrupt_packets;

  /* Latest decoded YUV420p frame for MpxFbRenderer MPX_DRAW_VIDEO_PLANE */
  uint16_t width;
  uint16_t height;
  bool full_range;
  uint64_t last_video_pts_ms;
  uint64_t video_frames_decoded;
  uint8_t yuv[MPX_CODEC_YUV_BYTES];

  /* 48 kHz stereo PCM16 ring drained by MpxMediaPlayer::read_pcm */
  uint64_t audio_packets_decoded;
  uint64_t pcm_frames_queued;
  uint64_t pcm_dropped_frames;
  uint64_t seek_resets;
  uint32_t audio_rate_hz;
  uint64_t resample_phase;
  size_t pcm_read;
  size_t pcm_count;
  int16_t pcm[MPX_CODEC_PCM_FRAMES * 2];

  uint8_t stage[MPX_CODEC_STAGE_BYTES + MPX_CODEC_STAGE_PAD];
} MpxConsoleCodec;

MpxStatus mpx_console_codec_init(MpxConsoleCodec *dec);
MpxStatus mpx_console_codec_attach(MpxConsoleCodec *dec, MpxMediaPlayer *player,
                                   MpxFbRenderer *fb_opt);
void mpx_console_codec_reset(MpxConsoleCodec *dec);
void mpx_console_codec_free(MpxConsoleCodec *dec);

#endif /* MPX_CONSOLE_CODEC_H */
