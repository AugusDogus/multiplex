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
  c->count = 0;
  c->segment_ms = UINT64_MAX;
  c->access_unit_ms = UINT64_MAX;
  c->last_video_pts_ms = 0;
#ifdef MPX_GX_DEBUG_STATS
  c->non_uniform_y_samples = 0;
#endif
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

/* Rotate descriptors only. The tail becomes the next free slot. */
static void retire(MpxGxMediaCodec *c, unsigned index) {
  MpxGxVideoSlot spare = c->queue[index];
  --c->count;
  memmove(c->queue + index, c->queue + index + 1,
          (c->count - index) * sizeof(spare));
  c->queue[c->count] = spare;
}

static MpxStatus copy_frame(MpxGxMediaCodec *c, uint64_t pts_ms) {
  const AVFrame *f = c->frame;
  if (f->format != AV_PIX_FMT_YUV420P || f->width < 8 || f->height < 8 ||
      f->width > MPX_GX_VIDEO_WIDTH || f->height > MPX_GX_VIDEO_HEIGHT)
    return MPX_ERR_UNSUPPORTED;
  size_t y = f->width * f->height;
  size_t uv = ((f->width + 1) / 2) * ((f->height + 1) / 2);
  if (c->video_width != f->width || c->video_height != f->height) {
    c->video_width = f->width;
    c->video_height = f->height;
    c->count = 0;
    size_t bytes = y + 2 * uv;
    c->capacity = sizeof(c->pool) / bytes;
    if (c->capacity > MPX_GX_VIDEO_SLOTS)
      c->capacity = MPX_GX_VIDEO_SLOTS;
    for (unsigned i = 0; i < c->capacity; ++i)
      c->queue[i].pixels = c->pool + i * bytes;
  }
  c->player->video_frames_decoded++;
  if (f->pts >= 0)
    pts_ms = (uint64_t)f->pts;
  /* FFmpeg emits in display order. Discard stale decoder output. */
  if (c->count && c->queue[c->count - 1].pts_ms > pts_ms)
    return MPX_OK;
  if (c->count == c->capacity) {
    /* A whole segment arrives synchronously. Thin the densest interval
     * when it cannot fit, preserving both ends of the presentation window. */
    unsigned drop = 1;
    uint64_t gap = UINT64_MAX;
    for (unsigned i = 1; i + 1 < c->count; ++i) {
      uint64_t span = c->queue[i + 1].pts_ms - c->queue[i - 1].pts_ms;
      if (span < gap) {
        gap = span;
        drop = i;
      }
    }
    retire(c, drop);
  }
  MpxGxVideoSlot *slot = &c->queue[c->count++];
  slot->pts_ms = pts_ms;
  uint8_t *planes[] = {slot->pixels, slot->pixels + y, slot->pixels + y + uv};
  for (int i = 0; i < 3; i++) {
    int width = i ? (f->width + 1) / 2 : f->width;
    int height = i ? (f->height + 1) / 2 : f->height;
    for (int row = 0; row < height; row++)
      memcpy(planes[i] + row * width, f->data[i] + row * f->linesize[i], width);
  }
#ifdef MPX_GX_DEBUG_STATS
  slot->non_uniform_y_samples = 0;
  for (size_t i = 1; i < y; i++)
    slot->non_uniform_y_samples += slot->pixels[i] != slot->pixels[0];
#endif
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
  /* Normalize before parsing: the parser can release the previous
   * segment's last access unit while reading the next segment. */
  if (c->segment_ms != c->player->segment_end_ms) {
    c->segment_ms = c->player->segment_end_ms;
    c->first_pts_ms = pts_ms;
  }
  uint64_t offset_ms = pts_ms >= c->first_pts_ms ? pts_ms - c->first_pts_ms : 0;
  if (c->segment_ms > INT64_MAX - offset_ms)
    return MPX_ERR_CAPACITY;
  pts_ms = c->segment_ms + offset_ms;
  if (c->access_unit_ms == UINT64_MAX)
    c->access_unit_ms = pts_ms;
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
    /* A long access unit can outlive the parser's PTS history. */
    pkt->pts = c->parser->pts == AV_NOPTS_VALUE ? (int64_t)c->access_unit_ms
                                                : c->parser->pts;
    c->access_unit_ms = pts_ms;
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

static MpxStatus pull_frame(void *ctx, uint64_t pos, MpxGxYuv420Frame *out) {
  MpxGxMediaCodec *c = ctx;
  if (c->status != MPX_OK)
    return c->status;
  if (!c->count || c->queue[0].pts_ms > pos)
    return MPX_ERR_INCOMPLETE;
  while (c->count > 1 && c->queue[1].pts_ms <= pos)
    retire(c, 0);
  const MpxGxVideoSlot *slot = &c->queue[0];
  uint16_t w = c->video_width, h = c->video_height, cw = (w + 1) / 2;
  const uint8_t *u = slot->pixels + w * h;
  *out = (MpxGxYuv420Frame){
      slot->pixels, u, u + cw * ((h + 1) / 2), w, h, w, cw, slot->pts_ms};
  c->last_video_pts_ms = slot->pts_ms;
#ifdef MPX_GX_DEBUG_STATS
  c->non_uniform_y_samples = slot->non_uniform_y_samples;
#endif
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
  c->segment_ms = UINT64_MAX;
  c->access_unit_ms = UINT64_MAX;
  c->player = &gx->media_ctx;
  c->player->ts.ctx = c;
  c->player->ts.on_pes = on_pes;
  c->player->read_pcm = read_pcm;
  c->player->on_seek = on_seek;
  c->player->on_seek_ctx = c;
  return MPX_OK;
}
