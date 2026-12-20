#include "gx_media_codec.h"
#include <libavcodec/avcodec.h>
#include <string.h>

static void close_video(MpxGxMediaCodec *c) {
  av_parser_close(c->parser);
  c->parser = NULL;
  avcodec_free_context(&c->video);
  av_frame_free(&c->frame);
  av_packet_free(&c->packet);
}

static void reset_queues(MpxGxMediaCodec *c) {
  mpx_gx_aac_reset(&c->aac);
  c->video_width = c->video_height = 0;
  c->last_video_pts_ms = c->non_uniform_y_samples = 0;
  c->status = MPX_OK;
}

void mpx_gx_media_reset(MpxGxMediaCodec *c) {
  close_video(c);
  reset_queues(c);
}

static void on_seek(void *ctx, uint64_t target_ms) {
  MpxGxMediaCodec *c = ctx;
  (void)target_ms;
  reset_queues(c);
  if (c->video) {
    /* Decoder flush does not discard the parser's access-unit lookahead. */
    avcodec_flush_buffers(c->video);
    av_parser_close(c->parser);
    c->parser = av_parser_init(c->video->codec_id);
    if (!c->parser)
      c->status = MPX_ERR_CAPACITY;
  }
}

static MpxStatus open_video(MpxGxMediaCodec *c, enum AVCodecID id) {
  const AVCodec *codec = avcodec_find_decoder(id);
  if (!codec)
    return MPX_ERR_UNSUPPORTED;
  close_video(c);
  c->video = avcodec_alloc_context3(codec);
  c->parser = av_parser_init(id);
  c->frame = av_frame_alloc();
  c->packet = av_packet_alloc();
  if (!c->video || !c->parser || !c->frame || !c->packet) {
    close_video(c);
    return MPX_ERR_CAPACITY;
  }
  c->video->thread_count = 1;
  c->video->pkt_timebase = (AVRational){1, 1000};
  c->video->max_pixels = MPX_GX_VIDEO_WIDTH * MPX_GX_VIDEO_HEIGHT;
  if (avcodec_open2(c->video, codec, NULL) < 0) {
    close_video(c);
    return MPX_ERR_UNSUPPORTED;
  }
  return MPX_OK;
}

static MpxStatus copy_frame(MpxGxMediaCodec *c, uint64_t pts_ms) {
  const AVFrame *f = c->frame;
  if (f->format != AV_PIX_FMT_YUV420P || f->width < 8 || f->height < 8 ||
      f->width > MPX_GX_VIDEO_WIDTH || f->height > MPX_GX_VIDEO_HEIGHT)
    return MPX_ERR_UNSUPPORTED;
  uint8_t *planes[] = {c->y, c->u, c->v};
  for (int i = 0; i < 3; i++) {
    int width = i ? (f->width + 1) / 2 : f->width;
    int height = i ? (f->height + 1) / 2 : f->height;
    for (int row = 0; row < height; row++)
      memcpy(planes[i] + row * width, f->data[i] + row * f->linesize[i], width);
  }
  c->video_width = f->width;
  c->video_height = f->height;
  c->last_video_pts_ms = f->pts >= 0 ? (uint64_t)f->pts : pts_ms;
  c->non_uniform_y_samples = 0;
  for (int i = 1; i < f->width * f->height; i++)
    c->non_uniform_y_samples += c->y[i] != c->y[0];
  c->player->video_frames_decoded++;
  return MPX_OK;
}

static MpxStatus feed_video(MpxGxMediaCodec *c, uint64_t pts_ms,
                            const uint8_t *data, size_t len) {
  uint8_t type = c->player->ts.video_stream_type;
  if (type != 0x1b && type != 2)
    return MPX_ERR_UNSUPPORTED;
  enum AVCodecID id = type == 0x1b ? AV_CODEC_ID_H264 : AV_CODEC_ID_MPEG2VIDEO;
  if (!c->video || c->video->codec_id != id) {
    MpxStatus st = open_video(c, id);
    if (st != MPX_OK)
      return st;
  }
  /* TS payloads are borrowed and have no FFmpeg bitreader padding. */
  uint8_t input[MPX_TS_PACKET_SIZE + AV_INPUT_BUFFER_PADDING_SIZE] = {0};
  if (len > MPX_TS_PACKET_SIZE)
    return MPX_ERR_INVALID_ARG;
  memcpy(input, data, len);
  size_t offset = 0;
  while (offset < len) {
    AVPacket *pkt = c->packet;
    int n = av_parser_parse2(c->parser, c->video, &pkt->data, &pkt->size,
                             input + offset, len - offset, pts_ms,
                             AV_NOPTS_VALUE, -1);
    if (n < 0 || (!n && !pkt->size))
      return MPX_ERR_PARSE;
    offset += n;
    if (!pkt->size)
      continue;
    pkt->pts = c->parser->pts;
    int rc = avcodec_send_packet(c->video, pkt);
    av_packet_unref(pkt);
    if (rc < 0)
      return MPX_ERR_PARSE;
    while ((rc = avcodec_receive_frame(c->video, c->frame)) == 0) {
      MpxStatus st = copy_frame(c, pts_ms);
      av_frame_unref(c->frame);
      if (st != MPX_OK)
        return st;
    }
    if (rc != AVERROR(EAGAIN))
      return MPX_ERR_PARSE;
  }
  return MPX_OK;
}

static void on_pes(void *ctx, uint16_t pid, bool video, uint64_t pts_ms,
                   const uint8_t *data, size_t len) {
  (void)pid;
  MpxGxMediaCodec *c = ctx;
  if (c->status != MPX_OK)
    return;
  if (video) {
    c->status = feed_video(c, pts_ms, data, len);
  } else if (c->player->ts.audio_stream_type == 0x0f) {
    if (!c->aac.have_time) {
      /* During fetch segment_end_ms is the incoming segment's start. */
      c->aac.next_ms = c->player->segment_end_ms;
      c->aac.have_time = true;
    }
    mpx_gx_aac_feed(&c->aac, data, len);
    c->status = c->aac.status;
  }
}

static MpxStatus read_pcm(void *ctx, uint64_t position_ms, int16_t *stereo,
                          size_t frames) {
  MpxGxMediaCodec *c = ctx;
  return c->status == MPX_OK
             ? mpx_gx_aac_read(&c->aac, position_ms, stereo, frames)
             : c->status;
}

static MpxStatus pull_frame(void *ctx, MpxGxYuv420Frame *out) {
  MpxGxMediaCodec *c = ctx;
  if (c->status != MPX_OK)
    return c->status;
  if (!c->video_width)
    return MPX_ERR_INCOMPLETE;
  *out = (MpxGxYuv420Frame){c->y,
                            c->u,
                            c->v,
                            c->video_width,
                            c->video_height,
                            c->video_width,
                            (c->video_width + 1) / 2,
                            c->last_video_pts_ms};
  return MPX_OK;
}

MpxStatus mpx_gx_media_attach(MpxGxMediaCodec *c, MpxGxContext *gx) {
  if (!c)
    return MPX_ERR_INVALID_ARG;
  MpxGxDecodeHook hook = {c, pull_frame};
  MpxStatus st = mpx_gx_hal_attach_decoder(gx, hook);
  if (st != MPX_OK)
    return st;
  memset(c, 0, sizeof(*c));
  c->player = &gx->media_ctx;
  c->player->ts.ctx = c;
  c->player->ts.on_pes = on_pes;
  c->player->read_pcm = read_pcm;
  c->player->on_seek = on_seek;
  c->player->on_seek_ctx = c;
  return MPX_OK;
}
