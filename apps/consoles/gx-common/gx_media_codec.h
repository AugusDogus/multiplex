#ifndef MPX_GX_MEDIA_CODEC_H
#define MPX_GX_MEDIA_CODEC_H

#include "gx_aac_faad.h"
#include "gx_hal.h"

enum {
  MPX_GX_VIDEO_WIDTH = 320,
  MPX_GX_VIDEO_HEIGHT = 240,
  MPX_GX_VIDEO_SLOTS = 32,
  MPX_GX_VIDEO_BYTES = 2 * 1024 * 1024
};

typedef struct MpxGxVideoSlot {
  uint8_t *pixels;
  uint64_t pts_ms;
#ifdef MPX_GX_DEBUG_STATS
  uint32_t non_uniform_y_samples;
#endif
} MpxGxVideoSlot;

typedef struct MpxGxMediaCodec {
  MpxMediaPlayer *player;
  MpxGxAacDecoder aac;
  struct AVCodecContext *video;
  struct AVCodecParserContext *parser;
  struct AVFrame *frame;
  struct AVPacket *packet;
  uint8_t pool[MPX_GX_VIDEO_BYTES];
  MpxGxVideoSlot queue[MPX_GX_VIDEO_SLOTS];
  unsigned count, capacity;
  uint64_t segment_ms, first_pts_ms, access_unit_ms;
  uint16_t video_width, video_height;
  uint64_t last_video_pts_ms;
#ifdef MPX_GX_DEBUG_STATS
  uint32_t non_uniform_y_samples;
#endif
  MpxStatus status;
} MpxGxMediaCodec;

MpxStatus mpx_gx_media_attach(MpxGxMediaCodec *codec, MpxGxContext *gx);
void mpx_gx_media_reset(MpxGxMediaCodec *codec);

#endif
