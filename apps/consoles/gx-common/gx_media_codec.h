#ifndef MPX_GX_MEDIA_CODEC_H
#define MPX_GX_MEDIA_CODEC_H

#include "gx_aac_faad.h"
#include "gx_hal.h"

enum { MPX_GX_VIDEO_WIDTH = 320, MPX_GX_VIDEO_HEIGHT = 240 };

typedef struct MpxGxMediaCodec {
  MpxMediaPlayer *player;
  MpxGxAacDecoder aac;
  struct AVCodecContext *video;
  struct AVCodecParserContext *parser;
  struct AVFrame *frame;
  struct AVPacket *packet;
  uint8_t y[MPX_GX_VIDEO_WIDTH * MPX_GX_VIDEO_HEIGHT];
  uint8_t u[MPX_GX_VIDEO_WIDTH * MPX_GX_VIDEO_HEIGHT / 4];
  uint8_t v[MPX_GX_VIDEO_WIDTH * MPX_GX_VIDEO_HEIGHT / 4];
  uint16_t video_width, video_height;
  uint64_t last_video_pts_ms, non_uniform_y_samples;
  MpxStatus status;
} MpxGxMediaCodec;

MpxStatus mpx_gx_media_attach(MpxGxMediaCodec *codec, MpxGxContext *gx);
void mpx_gx_media_reset(MpxGxMediaCodec *codec);

#endif
