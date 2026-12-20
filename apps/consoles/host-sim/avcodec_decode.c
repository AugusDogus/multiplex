#include "avcodec_decode.h"

#include <libavcodec/avcodec.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
#include <libavutil/samplefmt.h>

#include <stdio.h>
#include <string.h>

enum { TS_STREAM_H264 = 0x1B, TS_STREAM_AAC_ADTS = 0x0F, OUT_RATE_HZ = 48000 };
_Static_assert(HOST_AV_STAGE_PAD >= AV_INPUT_BUFFER_PADDING_SIZE,
               "parser staging pad below libavcodec requirement");

static void fail(HostAvDecoder *d, MpxStatus st, const char *what, int av_err) {
  if (d->error != MPX_OK) {
    return;
  }
  d->error = st;
  char reason[64] = "";
  if (av_err < 0) {
    av_strerror(av_err, reason, sizeof(reason));
  }
  snprintf(d->error_detail, sizeof(d->error_detail), "%s%s%s", what,
           reason[0] ? ": " : "", reason);
}

static uint8_t clamp_u8(int v) {
  return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

/* BT.601 YUV420p to packed 0xRRGGBBAA, limited or full range. */
static MpxStatus convert_video(HostAvDecoder *d, const AVFrame *f) {
  bool full =
      f->format == AV_PIX_FMT_YUVJ420P || f->color_range == AVCOL_RANGE_JPEG;
  if (f->format != AV_PIX_FMT_YUV420P && f->format != AV_PIX_FMT_YUVJ420P) {
    return MPX_ERR_UNSUPPORTED;
  }
  if (f->width <= 0 || f->height <= 0 || f->width > HOST_AV_MAX_W ||
      f->height > HOST_AV_MAX_H) {
    return MPX_ERR_CAPACITY;
  }
  uint32_t w = (uint32_t)f->width, h = (uint32_t)f->height;
  for (uint32_t y = 0u; y < h; ++y) {
    const uint8_t *py = f->data[0] + (size_t)y * (size_t)f->linesize[0];
    const uint8_t *pu = f->data[1] + (size_t)(y / 2u) * (size_t)f->linesize[1];
    const uint8_t *pv = f->data[2] + (size_t)(y / 2u) * (size_t)f->linesize[2];
    uint32_t *out = d->rgba + (size_t)y * w;
    for (uint32_t x = 0u; x < w; ++x) {
      int u = (int)pu[x / 2u] - 128, v = (int)pv[x / 2u] - 128;
      int r, g, b;
      if (full) {
        int c = (int)py[x] * 256;
        r = (c + 359 * v + 128) / 256;
        g = (c - 88 * u - 183 * v + 128) / 256;
        b = (c + 454 * u + 128) / 256;
      } else {
        int c = ((int)py[x] - 16) * 298;
        r = (c + 409 * v + 128) / 256;
        g = (c - 100 * u - 208 * v + 128) / 256;
        b = (c + 516 * u + 128) / 256;
      }
      out[x] = ((uint32_t)clamp_u8(r) << 24) | ((uint32_t)clamp_u8(g) << 16) |
               ((uint32_t)clamp_u8(b) << 8) | 0xFFu;
    }
  }
  d->width = w;
  d->height = h;
  return MPX_OK;
}

static void push_pcm(HostAvDecoder *d, int16_t l, int16_t r) {
  if (d->pcm_count == HOST_AV_PCM_FRAMES) {
    d->pcm_dropped_frames++;
    return;
  }
  size_t at = (d->pcm_read + d->pcm_count) % HOST_AV_PCM_FRAMES;
  d->pcm[at * 2u] = l;
  d->pcm[at * 2u + 1u] = r;
  d->pcm_count++;
  d->pcm_frames_queued++;
  d->nonzero_pcm_samples += (uint64_t)(l != 0) + (uint64_t)(r != 0);
}

static int16_t float_to_s16(float v) {
  float s = v * 32767.0f;
  return (int16_t)(s > 32767.0f ? 32767 : s < -32768.0f ? -32768 : (int)s);
}

static int16_t sample_s16(const AVFrame *f, int channels, int ch, size_t i) {
  switch ((enum AVSampleFormat)f->format) {
  case AV_SAMPLE_FMT_FLTP:
    return float_to_s16(((const float *)f->extended_data[ch])[i]);
  case AV_SAMPLE_FMT_FLT:
    return float_to_s16(
        ((const float *)f->data[0])[i * (size_t)channels + (size_t)ch]);
  case AV_SAMPLE_FMT_S16P:
    return ((const int16_t *)f->extended_data[ch])[i];
  case AV_SAMPLE_FMT_S16:
    return ((const int16_t *)f->data[0])[i * (size_t)channels + (size_t)ch];
  default:
    return 0;
  }
}

/* Mono or stereo FLT(P)/S16(P) to 48 kHz stereo PCM16. Other rates use a
 * nearest-sample Q32 stepper, which is exact (identity) at 48 kHz. */
static MpxStatus convert_audio(HostAvDecoder *d, const AVFrame *f) {
  int channels = f->ch_layout.nb_channels;
  enum AVSampleFormat fmt = (enum AVSampleFormat)f->format;
  if (channels < 1 || channels > 8 || f->sample_rate <= 0 ||
      (fmt != AV_SAMPLE_FMT_FLTP && fmt != AV_SAMPLE_FMT_FLT &&
       fmt != AV_SAMPLE_FMT_S16P && fmt != AV_SAMPLE_FMT_S16)) {
    return MPX_ERR_UNSUPPORTED;
  }
  if ((uint32_t)f->sample_rate != d->audio_rate_hz) {
    d->audio_rate_hz = (uint32_t)f->sample_rate;
    d->resample_phase = 0u;
  }
  uint64_t step = ((uint64_t)d->audio_rate_hz << 32) / OUT_RATE_HZ;
  uint64_t samples = (uint64_t)f->nb_samples;
  while ((d->resample_phase >> 32) < samples) {
    size_t i = (size_t)(d->resample_phase >> 32);
    int16_t l = sample_s16(f, channels, 0, i);
    int16_t r = channels > 1 ? sample_s16(f, channels, 1, i) : l;
    push_pcm(d, l, r);
    d->resample_phase += step;
  }
  d->resample_phase -= samples << 32;
  return MPX_OK;
}

static void decode_packet(HostAvDecoder *d, bool is_video, uint8_t *data,
                          int len, int64_t pts) {
  HostAvStream *s = is_video ? &d->video : &d->audio;
  d->packet->data = data;
  d->packet->size = len;
  d->packet->pts = pts;
  int r = avcodec_send_packet(s->codec, d->packet);
  d->packet->data = NULL;
  d->packet->size = 0;
  if (r == AVERROR_INVALIDDATA) {
    d->corrupt_packets++;
    return;
  }
  if (r < 0 && r != AVERROR(EAGAIN)) {
    fail(d, MPX_ERR_PROTOCOL,
         is_video ? "avcodec_send_packet(h264)" : "avcodec_send_packet(aac)",
         r);
    return;
  }
  for (;;) {
    r = avcodec_receive_frame(s->codec, d->frame);
    if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) {
      return;
    }
    if (r == AVERROR_INVALIDDATA) {
      d->corrupt_packets++;
      return;
    }
    if (r < 0) {
      fail(d, MPX_ERR_PROTOCOL,
           is_video ? "avcodec_receive_frame(h264)"
                    : "avcodec_receive_frame(aac)",
           r);
      return;
    }
    MpxStatus st =
        is_video ? convert_video(d, d->frame) : convert_audio(d, d->frame);
    if (st != MPX_OK) {
      char what[96];
      snprintf(what, sizeof(what), "%s frame format %d (%dx%d, %d Hz)",
               is_video ? "video" : "audio", d->frame->format, d->frame->width,
               d->frame->height, d->frame->sample_rate);
      fail(d, st, what, 0);
      av_frame_unref(d->frame);
      return;
    }
    if (is_video) {
      d->video_frames_decoded++;
      d->player->video_frames_decoded++;
      if (d->frame->best_effort_timestamp != AV_NOPTS_VALUE &&
          d->frame->best_effort_timestamp >= 0) {
        d->last_video_pts_ms = (uint64_t)d->frame->best_effort_timestamp;
      }
    } else {
      d->audio_packets_decoded++;
    }
    av_frame_unref(d->frame);
  }
}

static void on_pes(void *ctx, uint16_t pid, bool is_video, uint64_t pts_ms,
                   const uint8_t *data, size_t len) {
  HostAvDecoder *d = ctx;
  (void)pid;
  if (d->error != MPX_OK) {
    return;
  }
  uint8_t type = is_video ? d->player->ts.video_stream_type
                          : d->player->ts.audio_stream_type;
  if (type != (is_video ? TS_STREAM_H264 : TS_STREAM_AAC_ADTS)) {
    char what[64];
    snprintf(what, sizeof(what), "%s stream type 0x%02X",
             is_video ? "video" : "audio", (unsigned)type);
    fail(d, MPX_ERR_UNSUPPORTED, what, 0);
    return;
  }
  HostAvStream *s = is_video ? &d->video : &d->audio;
  while (len > 0u && d->error == MPX_OK) {
    size_t chunk = len > HOST_AV_STAGE_BYTES ? HOST_AV_STAGE_BYTES : len;
    memcpy(d->stage, data, chunk);
    memset(d->stage + chunk, 0, HOST_AV_STAGE_PAD);
    uint8_t *in = d->stage;
    int left = (int)chunk;
    while (left > 0 && d->error == MPX_OK) {
      uint8_t *out = NULL;
      int out_len = 0;
      int used = av_parser_parse2(s->parser, s->codec, &out, &out_len, in, left,
                                  (int64_t)pts_ms, AV_NOPTS_VALUE, 0);
      if (used < 0) {
        fail(d, MPX_ERR_PARSE, "av_parser_parse2", used);
        return;
      }
      in += used;
      left -= used;
      if (out_len > 0) {
        decode_packet(d, is_video, out, out_len, s->parser->pts);
      }
      if (used == 0 && out_len == 0) {
        fail(d, MPX_ERR_PARSE, "av_parser_parse2 made no progress", 0);
        return;
      }
    }
    data += chunk;
    len -= chunk;
  }
}

static MpxStatus read_pcm(void *ctx, uint64_t position_ms, int16_t *stereo,
                          size_t frames) {
  HostAvDecoder *d = ctx;
  (void)position_ms;
  if (d == NULL || stereo == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  if (d->error != MPX_OK) {
    return d->error;
  }
  size_t n = frames < d->pcm_count ? frames : d->pcm_count;
  size_t first = HOST_AV_PCM_FRAMES - d->pcm_read;
  if (first > n) {
    first = n;
  }
  memcpy(stereo, d->pcm + d->pcm_read * 2u, first * 2u * sizeof(int16_t));
  memcpy(stereo + first * 2u, d->pcm, (n - first) * 2u * sizeof(int16_t));
  d->pcm_read = (d->pcm_read + n) % HOST_AV_PCM_FRAMES;
  d->pcm_count -= n;
  d->decoded_pcm_frames += n;
  /* Underruns render silence so the transport clock keeps advancing. */
  memset(stereo + n * 2u, 0, (frames - n) * 2u * sizeof(int16_t));
  d->underrun_silence_frames += frames - n;
  return MPX_OK;
}

static MpxStatus open_stream(HostAvStream *s, enum AVCodecID id) {
  const AVCodec *codec = avcodec_find_decoder(id);
  if (codec == NULL) {
    return MPX_ERR_NOT_FOUND;
  }
  s->codec = avcodec_alloc_context3(codec);
  s->parser = av_parser_init((int)id);
  if (s->codec == NULL || s->parser == NULL) {
    return MPX_ERR_CAPACITY;
  }
  /* Frame threading adds latency. PES timestamps are milliseconds. */
  s->codec->thread_count = 1;
  s->codec->pkt_timebase = (AVRational){1, 1000};
  return avcodec_open2(s->codec, codec, NULL) < 0 ? MPX_ERR_PROTOCOL : MPX_OK;
}

MpxStatus host_av_decoder_init(HostAvDecoder *dec) {
  if (dec == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(dec, 0, sizeof(*dec));
  MpxStatus st = open_stream(&dec->video, AV_CODEC_ID_H264);
  if (st == MPX_OK) {
    st = open_stream(&dec->audio, AV_CODEC_ID_AAC);
  }
  if (st == MPX_OK) {
    dec->packet = av_packet_alloc();
    dec->frame = av_frame_alloc();
    if (dec->packet == NULL || dec->frame == NULL) {
      st = MPX_ERR_CAPACITY;
    }
  }
  if (st != MPX_OK) {
    host_av_decoder_free(dec);
  }
  return st;
}

static void reset_stream(HostAvDecoder *d, HostAvStream *s, enum AVCodecID id) {
  avcodec_flush_buffers(s->codec);
  /* Parsers have no flush; a fresh one drops any partial access unit. */
  av_parser_close(s->parser);
  s->parser = av_parser_init((int)id);
  if (s->parser == NULL) {
    fail(d, MPX_ERR_CAPACITY, "av_parser_init after seek", 0);
  }
}

void host_av_decoder_reset(HostAvDecoder *dec) {
  if (dec == NULL || dec->packet == NULL) {
    return;
  }
  reset_stream(dec, &dec->video, AV_CODEC_ID_H264);
  reset_stream(dec, &dec->audio, AV_CODEC_ID_AAC);
  dec->pcm_read = 0u;
  dec->pcm_count = 0u;
  dec->resample_phase = 0u;
  dec->seek_resets++;
}

static void on_seek(void *ctx, uint64_t target_ms) {
  (void)target_ms;
  host_av_decoder_reset(ctx);
}

MpxStatus host_av_decoder_attach(HostAvDecoder *dec, MpxMediaPlayer *player) {
  if (dec == NULL || player == NULL || dec->packet == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  dec->player = player;
  player->ts.on_pes = on_pes;
  player->ts.ctx = dec;
  player->read_pcm = read_pcm;
  player->on_seek = on_seek;
  player->on_seek_ctx = dec;
  return MPX_OK;
}

uint32_t host_av_decoder_distinct_rgb(const HostAvDecoder *dec) {
  static uint8_t seen[(1u << 24) / 8u];
  if (dec == NULL || dec->video_frames_decoded == 0u) {
    return 0u;
  }
  memset(seen, 0, sizeof(seen));
  uint32_t distinct = 0u;
  size_t total = (size_t)dec->width * dec->height;
  for (size_t i = 0u; i < total; ++i) {
    uint32_t rgb = dec->rgba[i] >> 8;
    uint8_t bit = (uint8_t)(1u << (rgb & 7u));
    if ((seen[rgb >> 3] & bit) == 0u) {
      seen[rgb >> 3] |= bit;
      distinct++;
    }
  }
  return distinct;
}

static void close_stream(HostAvStream *s) {
  if (s->parser != NULL) {
    av_parser_close(s->parser);
    s->parser = NULL;
  }
  avcodec_free_context(&s->codec);
}

void host_av_decoder_free(HostAvDecoder *dec) {
  if (dec == NULL) {
    return;
  }
  if (dec->player != NULL && dec->player->ts.ctx == dec) {
    dec->player->ts.on_pes = NULL;
    dec->player->ts.ctx = NULL;
    dec->player->read_pcm = NULL;
  }
  if (dec->player != NULL && dec->player->on_seek_ctx == dec) {
    dec->player->on_seek = NULL;
    dec->player->on_seek_ctx = NULL;
  }
  close_stream(&dec->video);
  close_stream(&dec->audio);
  av_packet_free(&dec->packet);
  av_frame_free(&dec->frame);
  dec->player = NULL;
}
