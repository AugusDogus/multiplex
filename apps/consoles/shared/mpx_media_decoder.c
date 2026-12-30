#include "mpx_media_decoder.h"

#include <libavcodec/avcodec.h>
#include <libavutil/mem.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(MPX_DC_CODEC_PAD >= AV_INPUT_BUFFER_PADDING_SIZE,
               "FFmpeg reads past the end of its input");

enum {
  TS_AAC_ADTS = 0x0f,
  TS_H264 = 0x1b,
  PCM_RATE = 48000,
  PCM_PER_MS = PCM_RATE / 1000,
  /* A turn of the main loop shows one picture, the last it decodes, so after this
   * long it decodes no other. */
  TURN_US = 8 * 1000,
  /* Later than this it may, or a console that draws fewer than 24 times a second
   * would never catch up. The longest such turn: */
  BEHIND_MS = 80,
  CATCH_UP_US = 60 * 1000,
  /* So late, the next picture is all but due. Skip one no other needs. */
  SKIP_MS = 10,
  /* Behind by this much, skip deblocking as well. */
  LATE_MS = 100,
  /* Behind by this much, give up on the group of pictures. */
  LOST_MS = 2000,
  /* Look every so many decoded pictures at how many of them were seen. */
  THIN_PICTURES = 48,
  THIN_B = 2,
  /* A segment starting this far from its playlist time is a new timeline. */
  REBASE_MS = 1000,
  /* Streams of one segment start within this of each other. */
  SKEW_MS = 500,
  /* Audio timestamps jitter by less than this between units. */
  AUDIO_JITTER_MS = 60,
  AUDIO_CHUNK = 1024
};

/* ---- Compressed queue ---- */

static void fifo_reset(MpxDcFifo *f, uint8_t *bytes, size_t capacity) {
  memset(f, 0, sizeof(*f));
  f->bytes = bytes;
  f->capacity = capacity;
}

static MpxDcUnit *fifo_unit(MpxDcFifo *f, size_t index) {
  return &f->units[(f->unit_head + index) % MPX_DC_FIFO_UNITS];
}

/* A unit that does not fit is dropped whole: half an access unit is noise. */
static void fifo_push(MpxDcFifo *f, uint64_t pes_count, uint64_t segment_ms,
                      int64_t time_ms, const uint8_t *data, size_t len) {
  if (f->pes_count != pes_count) {
    f->pes_count = pes_count;
    f->open = f->unit_count < MPX_DC_FIFO_UNITS;
    if (!f->open) {
      f->dropped_units++;
      return;
    }
    *fifo_unit(f, f->unit_count++) = (MpxDcUnit){time_ms, segment_ms, 0u};
    f->new_units++;
  }
  if (!f->open)
    return;
  MpxDcUnit *unit = fifo_unit(f, f->unit_count - 1u);
  if (len > f->capacity - f->used) {
    f->used -= unit->bytes;
    f->unit_count--;
    f->new_bytes -= f->new_units > 0u ? unit->bytes : f->new_bytes;
    f->new_units -= f->new_units > 0u;
    f->open = false;
    f->dropped_units++;
    return;
  }
  size_t tail = (f->head + f->used) % f->capacity;
  size_t first = f->capacity - tail < len ? f->capacity - tail : len;
  memcpy(f->bytes + tail, data, first);
  memcpy(f->bytes, data + first, len - first);
  f->used += len;
  unit->bytes += len;
  f->new_bytes += len;
}

static void fifo_mark(MpxDcFifo *f) {
  f->new_bytes = f->new_units = 0u;
  f->old_pes_count = f->pes_count;
  f->old_open = f->open;
}

/* Takes back what came since the mark. None of its own units were read yet, but
 * some of what it added to the one before may have been. */
static void fifo_cut(MpxDcFifo *f) {
  for (; f->new_units > 0u; f->new_units--) {
    const size_t bytes = fifo_unit(f, --f->unit_count)->bytes;
    f->used -= bytes;
    f->new_bytes -= bytes;
  }
  if (f->unit_count > 0u) {
    MpxDcUnit *unit = fifo_unit(f, f->unit_count - 1u);
    const size_t bytes = f->new_bytes < unit->bytes ? f->new_bytes : unit->bytes;
    f->used -= bytes;
    unit->bytes -= bytes;
  }
  f->pes_count = f->old_pes_count;
  f->open = f->old_open && f->unit_count > 0u;
  fifo_mark(f);
}

/* Whether so much more fits, and half as much again, if it is like the rest. */
static bool fifo_has_room(const MpxDcFifo *f, int64_t end_ms, uint32_t ms) {
  if (f->unit_count == 0u)
    return true;
  const int64_t held = end_ms - f->units[f->unit_head].time_ms;
  if (held <= 0)
    return true;
  const uint64_t then = (uint64_t)held + ms + ms / 2u;
  return f->used * then / (uint64_t)held <= f->capacity &&
         f->unit_count * then / (uint64_t)held <= MPX_DC_FIFO_UNITS;
}

static void fifo_skip(MpxDcFifo *f, size_t len) {
  MpxDcUnit *unit = fifo_unit(f, 0u);
  f->head = (f->head + len) % f->capacity;
  f->used -= len;
  unit->bytes -= len;
}

/* Oldest unit with unread bytes. A finished segment can end inside a unit, so
 * an empty one is kept while it may still grow. */
static MpxDcUnit *fifo_front(MpxDcFifo *f) {
  while (f->unit_count > 0u) {
    MpxDcUnit *unit = fifo_unit(f, 0u);
    if (unit->bytes > 0u)
      return unit;
    if (f->unit_count == 1u && f->open)
      return NULL;
    f->unit_head = (f->unit_head + 1u) % MPX_DC_FIFO_UNITS;
    f->unit_count--;
  }
  return NULL;
}

/* The oldest unit that may be decoded. A segment is only touched once all of
 * it is here: while it downloads, its times can still move, and running dry
 * would cut a picture in half. */
static MpxDcUnit *next_unit(MpxDcMedia *m, MpxDcFifo *f) {
  MpxDcUnit *unit = fifo_front(f);
  return unit != NULL && unit->segment_ms == m->player->segment_end_ms ? NULL
                                                                      : unit;
}

/* Reads from the front unit only, so its time covers every byte returned. */
static size_t fifo_read(MpxDcFifo *f, uint8_t *out, size_t cap) {
  size_t len = fifo_unit(f, 0u)->bytes;
  len = len < cap ? len : cap;
  size_t first = f->capacity - f->head < len ? f->capacity - f->head : len;
  memcpy(out, f->bytes + f->head, first);
  memcpy(out + first, f->bytes, len - first);
  fifo_skip(f, len);
  return len;
}

static void fifo_shift(MpxDcFifo *f, int64_t from_ms, int64_t by_ms) {
  for (size_t i = 0u; i < f->unit_count; ++i)
    if (fifo_unit(f, i)->time_ms >= from_ms)
      fifo_unit(f, i)->time_ms += by_ms;
}

/* ---- Demuxer hooks ---- */

static void on_pes(void *ctx, uint16_t pid, bool video, uint64_t pts_ms,
                   const uint8_t *data, size_t len) {
  (void)pid;
  MpxDcMedia *m = ctx;
  const MpxMediaPlayer *p = m->player;
  if (!video && p->ts.audio_stream_type != TS_AAC_ADTS)
    return;
  if (m->segment_ms != p->segment_end_ms) {
    fifo_mark(&m->video_fifo);
    fifo_mark(&m->audio_fifo);
  }
  /* While a segment downloads, segment_end_ms is still its start time. */
  int64_t start = (int64_t)p->segment_end_ms;
  int64_t drift = (int64_t)pts_ms + m->base_ms - start;
  if (p->by_stamps) {
    m->have_base = true;
    m->base_ms = -(int64_t)MPX_PLAYER_STAMPS_FROM_MS;
  } else if (!m->have_base || (m->segment_ms != p->segment_end_ms &&
                        (drift > REBASE_MS || drift < -REBASE_MS))) {
    m->have_base = true;
    m->base_ms = start - (int64_t)pts_ms;
    m->timeline_ms = p->segment_end_ms;
  } else if (m->timeline_ms == p->segment_end_ms && drift < 0 &&
             drift > -SKEW_MS) {
    /* Reordered video usually comes first with a later timestamp than the
     * audio. Start the segment at the earliest one, or audio would run out
     * that much before the next segment is requested. */
    m->base_ms -= drift;
    fifo_shift(&m->video_fifo, start, -drift);
    fifo_shift(&m->audio_fifo, start, -drift);
  }
  m->segment_ms = p->segment_end_ms;
  fifo_push(video ? &m->video_fifo : &m->audio_fifo,
            video ? p->ts.video_pes_count : p->ts.audio_pes_count,
            p->segment_end_ms, (int64_t)pts_ms + m->base_ms, data, len);
}

static void on_cut(void *ctx) {
  MpxDcMedia *m = ctx;
  fifo_cut(&m->video_fifo);
  fifo_cut(&m->audio_fifo);
}

static bool has_room(void *ctx, uint32_t ms) {
  const MpxDcMedia *m = ctx;
  const int64_t end = (int64_t)m->player->segment_end_ms;
  return fifo_has_room(&m->video_fifo, end, ms) &&
         fifo_has_room(&m->audio_fifo, end, ms);
}

/* ---- Video ---- */

static void close_video(MpxDcMedia *m) {
  av_parser_close(m->parser);
  m->parser = NULL;
  avcodec_free_context(&m->video);
}

static void clear_queues(MpxDcMedia *m) {
  fifo_reset(&m->video_fifo, m->video_bytes, sizeof(m->video_bytes));
  fifo_reset(&m->audio_fifo, m->audio_bytes, sizeof(m->audio_bytes));
  for (size_t i = 0u; i < MPX_DC_VIDEO_FRAMES; ++i)
    if (m->frames[i] != NULL)
      av_frame_unref(m->frames[i]);
  m->frame_count = 0u;
  m->serial++;
  m->have_base = m->started = m->in_sync = m->settled = false;
  m->waiting_for_key = m->parser_holds = false;
  m->adts_used = m->pcm_head = m->pcm_count = 0u;
  m->unit_timed = m->adts_timed = m->have_pcm_time = false;
  m->resample_phase = 0u;
  m->resample_last[0] = m->resample_last[1] = 0.0f;
}

static void on_seek(void *ctx, uint64_t target_ms) {
  (void)target_ms;
  MpxDcMedia *m = ctx;
  clear_queues(m);
  if (m->audio != NULL)
    avcodec_flush_buffers(m->audio);
  if (m->video != NULL) {
    /* Flushing the decoder keeps the parser's partial access unit. */
    avcodec_flush_buffers(m->video);
    av_parser_close(m->parser);
    m->parser = av_parser_init(m->video->codec_id);
    if (m->parser == NULL)
      close_video(m);
  }
}

static MpxStatus open_codec(enum AVCodecID id, AVCodecContext **out) {
  const AVCodec *codec = avcodec_find_decoder(id);
  if (codec == NULL)
    return MPX_ERR_UNSUPPORTED;
  AVCodecContext *c = avcodec_alloc_context3(codec);
  if (c == NULL)
    return MPX_ERR_CAPACITY;
  c->thread_count = MPX_DC_VIDEO_THREADS;
  c->pkt_timebase = (AVRational){1, 1000};
  /* Coded pictures are whole macroblocks: 1080 lines are stored as 1088. */
  c->max_pixels =
      ((MPX_DC_VIDEO_MAX_W + 15) & ~15) * ((MPX_DC_VIDEO_MAX_H + 15) & ~15);
  if (MPX_DC_FAST_DECODE)
    c->flags2 |= AV_CODEC_FLAG2_FAST;
  if (avcodec_open2(c, codec, NULL) < 0) {
    avcodec_free_context(&c);
    return MPX_ERR_UNSUPPORTED;
  }
  *out = c;
  return MPX_OK;
}

static MpxStatus ensure_buffers(MpxDcMedia *m) {
  if (m->packet == NULL)
    m->packet = av_packet_alloc();
  if (m->scratch == NULL)
    m->scratch = av_frame_alloc();
  bool ok = m->packet != NULL && m->scratch != NULL;
  for (size_t i = 0u; i < MPX_DC_VIDEO_FRAMES; ++i) {
    if (m->frames[i] == NULL)
      m->frames[i] = av_frame_alloc();
    ok = ok && m->frames[i] != NULL;
  }
  return ok ? MPX_OK : MPX_ERR_CAPACITY;
}

static MpxStatus ensure_video(MpxDcMedia *m) {
  enum AVCodecID id = m->player->ts.video_stream_type == TS_H264
                          ? AV_CODEC_ID_H264
                          : AV_CODEC_ID_MPEG2VIDEO;
  if (m->video != NULL && m->video->codec_id == id)
    return MPX_OK;
  close_video(m);
  MpxStatus st = ensure_buffers(m);
  if (st == MPX_OK)
    st = open_codec(id, &m->video);
  if (st == MPX_OK && (m->parser = av_parser_init(id)) == NULL) {
    close_video(m);
    st = MPX_ERR_CAPACITY;
  }
  return st;
}

static void retire_frame(MpxDcMedia *m) {
  AVFrame *first = m->frames[0];
  av_frame_unref(first);
  m->frame_count--;
  memmove(&m->frames[0], &m->frames[1],
          (MPX_DC_VIDEO_FRAMES - 1u) * sizeof(m->frames[0]));
  m->frames[MPX_DC_VIDEO_FRAMES - 1] = first;
  m->serial++;
}

/* Keeps the decoder's own buffer: no pixels are copied. */
static MpxStatus queue_frame(MpxDcMedia *m, int64_t packet_ms) {
  AVFrame *f = m->scratch;
  bool planar =
      f->format == AV_PIX_FMT_YUV420P || f->format == AV_PIX_FMT_YUVJ420P;
  if (!planar || f->width < 8 || f->height < 8 ||
      f->width > MPX_DC_VIDEO_MAX_W || f->height > MPX_DC_VIDEO_MAX_H)
    return MPX_ERR_UNSUPPORTED;
  if ((f->flags & AV_FRAME_FLAG_KEY) != 0)
    m->waiting_for_key = false;
  m->stats.video_decoded++;
  m->player->video_frames_decoded++;
  if (f->pts == AV_NOPTS_VALUE)
    f->pts = packet_ms;
  /* Output is in display order; anything older is a broken timestamp. */
  if (m->frame_count > 0u && m->frames[m->frame_count - 1u]->pts > f->pts) {
    av_frame_unref(f);
    return MPX_OK;
  }
  if (m->frame_count == MPX_DC_VIDEO_FRAMES)
    retire_frame(m);
  av_frame_move_ref(m->frames[m->frame_count++], f);
  return MPX_OK;
}

static MpxStatus decode_picture(MpxDcMedia *m) {
  AVPacket *pkt = m->packet;
  /* A long access unit can outlive the parser's timestamp history. */
  int64_t time_ms = m->parser->pts != AV_NOPTS_VALUE ? m->parser->pts
                                                     : m->picture_ms;
  pkt->pts = time_ms;
  if (m->parser->width > MPX_DC_VIDEO_MAX_W ||
      m->parser->height > MPX_DC_VIDEO_MAX_H)
    return MPX_ERR_UNSUPPORTED;
  int rc = avcodec_send_packet(m->video, pkt);
  while (rc >= 0) {
    rc = avcodec_receive_frame(m->video, m->scratch);
    if (rc >= 0) {
      MpxStatus st = queue_frame(m, time_ms);
      if (st != MPX_OK) {
        av_frame_unref(m->scratch);
        return st;
      }
    }
  }
  if (rc == AVERROR(ENOMEM))
    return MPX_ERR_CAPACITY;
  /* Damaged pictures are concealed or skipped until the next keyframe. */
  if (rc != AVERROR(EAGAIN))
    m->stats.video_errors++;
  return MPX_OK;
}

/* Faster than normal there are more pictures than some consoles can decode or
 * draw. They would go by unseen, and the few that show would come at odd
 * moments. When a speed proves too much, leave the same ones out for as long as
 * it lasts: those no other depends on, and if that is not enough every B
 * picture. */
static void thin_out(MpxDcMedia *m) {
  const int32_t rate = m->player->speed_milli;
  const uint32_t decoded = m->stats.video_decoded - m->thin_decoded;
  const uint32_t shown = m->stats.video_shown - m->thin_shown;
  if (rate <= 1000 || rate < m->thin_rate)
    m->thin = 0u;
  else if (rate == m->thin_rate && m->settled && decoded < THIN_PICTURES)
    return;
  else if (rate == m->thin_rate && m->settled && m->thin < THIN_B &&
           shown * 4u < decoded * 3u)
    m->thin++;
  m->thin_rate = rate;
  m->thin_decoded = m->stats.video_decoded;
  m->thin_shown = m->stats.video_shown;
}

/* thin_out sees to the pictures then, and all of the sound would take longer to
 * decode than there is. */
static bool plays_fast(const MpxDcMedia *m) {
  return m->player->speed_milli > 1000;
}

/* late_ms is of what is read now, held_ms of the picture that it completes. */
static void choose_effort(MpxDcMedia *m, int64_t late_ms, int64_t held_ms) {
  if (late_ms <= LATE_MS)
    m->in_sync = m->settled = true;
  else if (late_ms > LOST_MS && m->in_sync) {
    m->waiting_for_key = true;
    m->in_sync = false;
    if (m->player->speed_milli > 1000)
      m->thin = THIN_B;
  }
  bool late = late_ms > LATE_MS;
  /* Deblocking costs a quarter of the decode. No other picture is predicted
   * from an unreferenced one, so leaving it out there cannot accumulate. */
  m->video->skip_loop_filter = late                 ? AVDISCARD_ALL
                               : MPX_DC_FAST_DECODE ? AVDISCARD_NONREF
                                                    : AVDISCARD_DEFAULT;
  thin_out(m);
  const bool unseen = plays_fast(m) ? late : held_ms > SKIP_MS;
  m->video->skip_frame = m->waiting_for_key        ? AVDISCARD_NONKEY
                         : m->thin == THIN_B       ? AVDISCARD_BIDIR
                         : unseen || m->thin != 0u ? AVDISCARD_NONREF
                                                   : AVDISCARD_DEFAULT;
}

/* Parses the next queued chunk and decodes the pictures it completes. When the
 * queue runs dry, an empty chunk releases the picture the parser holds back:
 * HLS segments end on whole pictures, and the next one is not here yet. */
static MpxStatus decode_video(MpxDcMedia *m, int64_t position_ms) {
  const MpxDcUnit *unit = next_unit(m, &m->video_fifo);
  if (unit == NULL && !m->parser_holds)
    return MPX_ERR_INCOMPLETE;
  MpxStatus st = ensure_video(m);
  if (st != MPX_OK)
    return st;
  int64_t time_ms = unit != NULL ? unit->time_ms : m->picture_ms;
  choose_effort(m, position_ms - time_ms,
                position_ms - (m->parser_holds ? m->picture_ms : time_ms));
  size_t len = 0u;
  if (unit != NULL)
    len = fifo_read(&m->video_fifo, m->input, MPX_DC_VIDEO_CHUNK);
  memset(m->input + len, 0, MPX_DC_CODEC_PAD);
  size_t at = 0u;
  bool stalled = false;
  do {
    AVPacket *pkt = m->packet;
    int used = av_parser_parse2(m->parser, m->video, &pkt->data, &pkt->size,
                                m->input + at, (int)(len - at), time_ms,
                                AV_NOPTS_VALUE, 0);
    /* The first call after an empty chunk may only close that picture. */
    bool idle = used == 0 && pkt->size == 0 && len > 0u;
    if (used < 0 || (idle && stalled))
      return MPX_ERR_PARSE;
    stalled = idle;
    at += (size_t)used;
    if (pkt->size > 0) {
      st = decode_picture(m);
      av_packet_unref(pkt);
      if (st != MPX_OK)
        return st;
      m->picture_ms = time_ms;
    }
  } while (at < len);
  m->parser_holds = len > 0u;
  return MPX_OK;
}

/* A film keeps its colors when a server makes it smaller, and says so. Only a
 * stream that does not say leaves its size to go by. */
static bool is_bt709(const AVFrame *f) {
  switch (f->colorspace) {
  case AVCOL_SPC_BT709:
  case AVCOL_SPC_BT2020_NCL: /* Nearer to this than to BT.601. */
  case AVCOL_SPC_BT2020_CL:
    return true;
  case AVCOL_SPC_FCC:
  case AVCOL_SPC_BT470BG:
  case AVCOL_SPC_SMPTE170M:
  case AVCOL_SPC_SMPTE240M:
    return false;
  default:
    return f->height > 576;
  }
}

static bool turn_is_over(const MpxDcMedia *m, int64_t pos, uint64_t spent_us) {
  if (!m->in_sync || m->frame_count == 0u || plays_fast(m) ||
      pos - m->frames[m->frame_count - 1u]->pts > BEHIND_MS)
    return spent_us > CATCH_UP_US;
  return spent_us > TURN_US;
}

MpxStatus mpx_dc_media_pull(MpxDcMedia *m, uint64_t position_ms,
                            MpxDcVideoFrame *out) {
  if (m == NULL || out == NULL)
    return MPX_ERR_INVALID_ARG;
  int64_t pos = (int64_t)position_ms;
  const uint64_t begin = m->now_us();
  uint64_t spent_us = 0u;
  while (m->status == MPX_OK) {
    while (m->frame_count > 1u && m->frames[1]->pts <= pos)
      retire_frame(m);
    /* A second queued frame proves the first is still the one due. */
    if (m->frame_count > 1u ||
        (m->frame_count == 1u && m->frames[0]->pts > pos) ||
        turn_is_over(m, pos, spent_us))
      break;
    const uint64_t from = m->now_us();
    const int64_t passed_ms = plays_fast(m) ? 0 : (int64_t)(spent_us / 1000u);
    MpxStatus st = decode_video(m, pos + passed_ms);
    m->stats.video_us += m->now_us() - from;
    if (m->player->play_on != NULL && !plays_fast(m))
      m->player->play_on(m->player->play_on_ctx);
    spent_us = m->now_us() - begin;
    if (st == MPX_ERR_INCOMPLETE)
      break;
    m->status = st;
  }
  if (m->status != MPX_OK)
    return m->status;
  /* The first picture may trail the audio slightly. Show it at once. */
  if (m->frame_count == 0u ||
      (!m->started && m->frames[0]->pts > pos + SKEW_MS))
    return MPX_ERR_NOT_FOUND;
  m->started = true;
  const AVFrame *f = m->frames[0];
  AVRational sar = f->sample_aspect_ratio;
  if (sar.num <= 0 || sar.den <= 0)
    sar = (AVRational){1, 1};
  int aspect_w, aspect_h;
  av_reduce(&aspect_w, &aspect_h, (int64_t)f->width * sar.num,
            (int64_t)f->height * sar.den, UINT16_MAX);
  if (aspect_w <= 0 || aspect_h <= 0) {
    aspect_w = f->width;
    aspect_h = f->height;
  }
  *out = (MpxDcVideoFrame){
      .planes = {f->data[0], f->data[1], f->data[2]},
      .strides = {f->linesize[0], f->linesize[1], f->linesize[2]},
      .width = (uint16_t)f->width,
      .height = (uint16_t)f->height,
      .aspect_w = (uint16_t)aspect_w,
      .aspect_h = (uint16_t)aspect_h,
      .full_range = f->format == AV_PIX_FMT_YUVJ420P ||
                    f->color_range == AVCOL_RANGE_JPEG,
      .bt709 = is_bt709(f),
      .time_ms = f->pts,
      .serial = m->serial + 1u};
  if (out->serial != m->shown_serial) {
    m->shown_serial = out->serial;
    m->stats.video_shown++;
    m->stats.late_ms = (int32_t)(pos - f->pts);
  }
  return MPX_OK;
}

/* ---- Audio ---- */

static int16_t to_s16(float v) {
  v *= 32768.0f;
  return (int16_t)(v >= 32767.0f ? 32767 : v <= -32768.0f ? -32768 : lrintf(v));
}

/* Stereo fold-down in FFmpeg's native order: L R C [LFE] surrounds. */
static void mix_stereo(const AVFrame *f, int i, float out[2]) {
  int channels = f->ch_layout.nb_channels;
  const float *const *in = (const float *const *)f->extended_data;
  out[0] = in[0][i];
  out[1] = in[channels > 1 ? 1 : 0][i];
  if (channels < 3)
    return;
  const float k = 0.70710678f;
  float center = in[2][i] * k;
  int back = channels >= 6 ? 4 : 3; /* 5.1 and up carry an LFE channel */
  out[0] += center;
  out[1] += center;
  if (channels > back) {
    out[0] += in[back][i] * k;
    out[1] += in[channels > back + 1 ? back + 1 : back][i] * k;
  }
}

/* Appends one decoded frame as 48 kHz stereo, linearly interpolated. What does
 * not fit is dropped, and the phase still moves past it. */
static void queue_pcm(MpxDcMedia *m, const AVFrame *f) {
  for (int i = 0; i < f->nb_samples; ++i) {
    float now[2];
    mix_stereo(f, i, now);
    for (; m->resample_phase < PCM_RATE;
         m->resample_phase += (uint32_t)f->sample_rate) {
      if (m->pcm_count == MPX_DC_PCM_FRAMES)
        continue;
      float t = (float)m->resample_phase / (float)PCM_RATE;
      size_t at = (m->pcm_head + m->pcm_count++) % MPX_DC_PCM_FRAMES;
      for (int c = 0; c < 2; ++c) {
        float last = m->resample_last[c];
        m->pcm[at * 2u + (size_t)c] = to_s16(last + (now[c] - last) * t);
        m->stats.pcm_nonzero += m->pcm[at * 2u + (size_t)c] != 0;
      }
      m->stats.pcm_frames++;
    }
    m->resample_phase -= PCM_RATE;
    m->resample_last[0] = now[0];
    m->resample_last[1] = now[1];
  }
}

static MpxStatus decode_adts(MpxDcMedia *m, size_t size) {
  memset(m->adts + size, 0, MPX_DC_CODEC_PAD);
  m->packet->data = m->adts;
  m->packet->size = (int)size;
  m->packet->pts = AV_NOPTS_VALUE;
  int rc = avcodec_send_packet(m->audio, m->packet);
  av_packet_unref(m->packet);
  while (rc >= 0) {
    rc = avcodec_receive_frame(m->audio, m->scratch);
    if (rc < 0)
      break;
    const AVFrame *f = m->scratch;
    if (f->format != AV_SAMPLE_FMT_FLTP || f->sample_rate < 8000 ||
        f->sample_rate > 96000 || f->ch_layout.nb_channels < 1) {
      av_frame_unref(m->scratch);
      return MPX_ERR_UNSUPPORTED;
    }
    int64_t running = m->pcm_time + (int64_t)m->pcm_count;
    int64_t due = m->adts_ms * PCM_PER_MS;
    int64_t jump = due - running;
    if (m->adts_timed &&
        (!m->have_pcm_time || jump > AUDIO_JITTER_MS * PCM_PER_MS ||
         jump < -AUDIO_JITTER_MS * PCM_PER_MS)) {
      m->have_pcm_time = true;
      m->pcm_time = due;
      m->pcm_count = 0u;
    }
    m->adts_timed = false;
    queue_pcm(m, f);
    m->stats.audio_units++;
    av_frame_unref(m->scratch);
  }
  if (rc == AVERROR(ENOMEM))
    return MPX_ERR_CAPACITY;
  if (rc != AVERROR(EAGAIN))
    m->stats.audio_errors++;
  return MPX_OK;
}

static size_t adts_size(const uint8_t *p) {
  return ((size_t)(p[3] & 3u) << 11) | ((size_t)p[4] << 3) | (p[5] >> 5);
}

/* Stages one ADTS frame at a time: PES units may split them anywhere. */
static MpxStatus feed_adts(MpxDcMedia *m, const uint8_t *data, size_t len) {
  uint8_t *p = m->adts;
  while (len > 0u) {
    if (m->adts_used == 0u) {
      m->adts_timed = m->unit_timed;
      m->adts_ms = m->unit_ms;
      m->unit_timed = false;
    }
    size_t want = (m->adts_used < 7u ? 7u : adts_size(p)) - m->adts_used;
    size_t take = want < len ? want : len;
    memcpy(p + m->adts_used, data, take);
    m->adts_used += take;
    data += take;
    len -= take;
    if (m->adts_used < 7u)
      return MPX_OK;
    size_t size = adts_size(p);
    if (p[0] != 0xff || (p[1] & 0xf6) != 0xf0 ||
        size <= ((p[1] & 1u) != 0u ? 7u : 9u)) {
      memmove(p, p + 1, --m->adts_used);
      continue;
    }
    if (m->adts_used < size)
      continue;
    MpxStatus st = decode_adts(m, size);
    m->adts_used = 0u;
    if (st != MPX_OK)
      return st;
  }
  return MPX_OK;
}

static MpxStatus decode_audio(MpxDcMedia *m, int64_t position_ms) {
  /* After a seek, skip units that end well before the target undecoded. */
  while (next_unit(m, &m->audio_fifo) != NULL && m->audio_fifo.unit_count > 1u &&
         fifo_unit(&m->audio_fifo, 1u)->time_ms + AUDIO_JITTER_MS <
             position_ms) {
    fifo_skip(&m->audio_fifo, fifo_unit(&m->audio_fifo, 0u)->bytes);
    m->adts_used = 0u;
    m->unit_timed = false;
  }
  const MpxDcUnit *unit = next_unit(m, &m->audio_fifo);
  if (unit == NULL)
    return MPX_ERR_INCOMPLETE;
  MpxStatus st = ensure_buffers(m);
  if (st == MPX_OK && m->audio == NULL)
    st = open_codec(AV_CODEC_ID_AAC, &m->audio);
  if (st != MPX_OK)
    return st;
  uint8_t chunk[AUDIO_CHUNK];
  if (m->unit_ms != unit->time_ms || !m->have_pcm_time) {
    m->unit_timed = true;
    m->unit_ms = unit->time_ms;
  }
  return feed_adts(m, chunk,
                   fifo_read(&m->audio_fifo, chunk, sizeof(chunk)));
}

/* Always fills the request once playback works: an early or missing sample is
 * silence, never a failed player step. */
static MpxStatus read_pcm(void *ctx, uint64_t position_ms, int16_t *stereo,
                          size_t frames) {
  MpxDcMedia *m = ctx;
  if (stereo == NULL)
    return MPX_ERR_INVALID_ARG;
  memset(stereo, 0, frames * 2u * sizeof(*stereo));
  int64_t start = (int64_t)position_ms * PCM_PER_MS;
  size_t done = 0u;
  while (done < frames && m->status == MPX_OK) {
    int64_t at = start + (int64_t)done;
    if (m->pcm_count == 0u) {
      MpxStatus st = decode_audio(m, (int64_t)position_ms);
      if (st == MPX_ERR_INCOMPLETE) {
        m->stats.pcm_underruns += m->have_pcm_time;
        break;
      }
      m->status = st;
      continue;
    }
    size_t n = frames - done;
    if (m->pcm_time > at) {
      int64_t gap = m->pcm_time - at;
      done += gap < (int64_t)n ? (size_t)gap : n;
      continue;
    }
    int64_t behind = at - m->pcm_time;
    if (behind > 0) {
      n = behind < (int64_t)m->pcm_count ? (size_t)behind : m->pcm_count;
    } else {
      size_t run = MPX_DC_PCM_FRAMES - m->pcm_head;
      run = run < m->pcm_count ? run : m->pcm_count;
      n = n < run ? n : run;
      memcpy(stereo + done * 2u, m->pcm + m->pcm_head * 2u,
             n * 2u * sizeof(*stereo));
      done += n;
    }
    m->pcm_head = (m->pcm_head + n) % MPX_DC_PCM_FRAMES;
    m->pcm_count -= n;
    m->pcm_time += (int64_t)n;
  }
  return m->status;
}

/* ---- Lifecycle ---- */

MpxStatus mpx_dc_media_attach(MpxDcMedia *m, MpxMediaPlayer *player,
                              uint64_t (*now_us)(void)) {
  if (m == NULL || player == NULL || now_us == NULL)
    return MPX_ERR_INVALID_ARG;
  memset(m, 0, sizeof(*m));
  m->player = player;
  m->now_us = now_us;
  clear_queues(m);
  player->ts.ctx = m;
  player->ts.on_pes = on_pes;
  player->read_pcm = read_pcm;
  player->on_seek = on_seek;
  player->on_cut = on_cut;
  player->has_room = has_room;
  player->on_seek_ctx = m;
  player->ahead_ms = MPX_DC_AHEAD_MS;
  av_log_set_level(AV_LOG_QUIET);
  return MPX_OK;
}

void mpx_dc_media_reset(MpxDcMedia *m) {
  if (m == NULL)
    return;
  clear_queues(m);
  close_video(m);
  avcodec_free_context(&m->audio);
  av_packet_free(&m->packet);
  av_frame_free(&m->scratch);
  for (size_t i = 0u; i < MPX_DC_VIDEO_FRAMES; ++i)
    av_frame_free(&m->frames[i]);
  memset(&m->stats, 0, sizeof(m->stats));
  m->status = MPX_OK;
}

size_t mpx_dc_media_qualities(MpxQuality out[MPX_APP_QUALITIES]) {
  static const MpxQuality lower[] = {
      {500u, 320u, 240u}, {300u, 256u, 192u}, {200u, 192u, 144u}};
  const MpxQuality best = {MPX_DC_VIDEO_KBPS, MPX_DC_VIDEO_MAX_W,
                           MPX_DC_VIDEO_MAX_H};
  size_t n = 0u;
  out[n++] = best;
  for (size_t i = 0u; i < sizeof(lower) / sizeof(lower[0]) && n < 3u; ++i)
    if (lower[i].kbps < best.kbps && lower[i].w <= best.w &&
        lower[i].h <= best.h)
      out[n++] = lower[i];
  return n;
}

/* Puts value in place of the len characters at at. */
static MpxStatus replace(char *url, size_t cap, char *at, size_t len,
                         const char *value) {
  const size_t with = strlen(value);
  if (strlen(url) - len + with >= cap)
    return MPX_ERR_BUFFER_TOO_SMALL;
  memmove(at + with, at + len, strlen(at + len) + 1u);
  memcpy(at, value, with);
  return MPX_OK;
}

/* The number at text, or the limit if there is none or it is larger. */
static unsigned at_most(unsigned limit, const char *text, char **end) {
  const unsigned long n = strtoul(text, end, 10);
  return n == 0u || n > limit ? limit : (unsigned)n;
}

MpxStatus mpx_dc_media_cap_url(const char *url, char *out, size_t cap) {
  static const char size_name[] = "&videoResolution=";
  static const char rate_name[] = "&maxVideoBitrate=";
  if (url == NULL || out == NULL)
    return MPX_ERR_INVALID_ARG;
  size_t len = strlen(url);
  if (len >= cap)
    return MPX_ERR_BUFFER_TOO_SMALL;
  memcpy(out, url, len + 1u);
  char value[24];
  char *at = strstr(out, size_name);
  if (at != NULL) {
    at += sizeof(size_name) - 1u;
    char *end;
    const unsigned w = at_most(MPX_DC_VIDEO_MAX_W, at, &end);
    const unsigned h =
        at_most(MPX_DC_VIDEO_MAX_H, *end == 'x' ? end + 1 : end, &end);
    (void)snprintf(value, sizeof(value), "%ux%u", w, h);
    MpxStatus st = replace(out, cap, at, strcspn(at, "&"), value);
    if (st != MPX_OK)
      return st;
  }
  at = strstr(out, rate_name);
  if (at != NULL) {
    at += sizeof(rate_name) - 1u;
    char *end;
    (void)snprintf(value, sizeof(value), "%u",
                   at_most(MPX_DC_VIDEO_KBPS, at, &end));
    return replace(out, cap, at, strcspn(at, "&"), value);
  }
  return MPX_OK;
}
