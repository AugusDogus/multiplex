#include "mpx_console_codec.h"

#include <libavcodec/avcodec.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
#include <libavutil/samplefmt.h>

#include <string.h>

enum {
  TS_STREAM_MPEG2 = 0x02,
  TS_STREAM_H264 = 0x1B,
  TS_STREAM_AAC_ADTS = 0x0F,
  OUT_RATE_HZ = 48000
};

_Static_assert(MPX_CODEC_STAGE_PAD >= AV_INPUT_BUFFER_PADDING_SIZE,
               "staging pad below libavcodec requirement");

static void close_stream(MpxConsoleCodecStream *s) {
  if (s->parser != NULL) {
    av_parser_close(s->parser);
    s->parser = NULL;
  }
  avcodec_free_context(&s->codec);
  s->codec_id = 0;
}

static MpxStatus open_stream(MpxConsoleCodecStream *s, enum AVCodecID id) {
  if (s->codec != NULL && s->codec_id == (int)id) {
    return MPX_OK;
  }
  close_stream(s);
  const AVCodec *codec = avcodec_find_decoder(id);
  if (codec == NULL) {
    return MPX_ERR_UNSUPPORTED;
  }
  s->codec = avcodec_alloc_context3(codec);
  s->parser = av_parser_init((int)id);
  if (s->codec == NULL || s->parser == NULL) {
    close_stream(s);
    return MPX_ERR_CAPACITY;
  }
  s->codec->thread_count = 1;
  s->codec->pkt_timebase = (AVRational){1, 1000};
  if (avcodec_open2(s->codec, codec, NULL) < 0) {
    close_stream(s);
    return MPX_ERR_PROTOCOL;
  }
  s->codec_id = (int)id;
  return MPX_OK;
}

static MpxStatus copy_video_yuv420p(MpxConsoleCodec *d, const AVFrame *f) {
  if (f->format != AV_PIX_FMT_YUV420P && f->format != AV_PIX_FMT_YUVJ420P) {
    return MPX_ERR_UNSUPPORTED;
  }
  if (f->width <= 0 || f->height <= 0) {
    return MPX_ERR_INVALID_ARG;
  }
  /* Downsample by 2x if stream exceeds this console's static YUV buffer */
  int shift = 0;
  while (((f->width >> shift) > MPX_CODEC_MAX_W ||
          (f->height >> shift) > MPX_CODEC_MAX_H) &&
         shift < 3) {
    shift++;
  }
  uint16_t dw = (uint16_t)(f->width >> shift);
  uint16_t dh = (uint16_t)(f->height >> shift);
  if (dw < 2u || dh < 2u || dw > MPX_CODEC_MAX_W || dh > MPX_CODEC_MAX_H) {
    return MPX_ERR_CAPACITY;
  }
  uint16_t cw = (uint16_t)((dw + 1u) >> 1);
  uint16_t ch = (uint16_t)((dh + 1u) >> 1);
  size_t y_bytes = (size_t)dw * dh;
  size_t uv_bytes = (size_t)cw * ch;
  uint8_t *dst_y = d->yuv;
  uint8_t *dst_u = d->yuv + y_bytes;
  uint8_t *dst_v = dst_u + uv_bytes;

  if (shift == 0) {
    for (uint16_t y = 0u; y < dh; ++y) {
      memcpy(dst_y + (size_t)y * dw,
             f->data[0] + (size_t)y * (size_t)f->linesize[0], dw);
    }
    for (uint16_t y = 0u; y < ch; ++y) {
      memcpy(dst_u + (size_t)y * cw,
             f->data[1] + (size_t)y * (size_t)f->linesize[1], cw);
      memcpy(dst_v + (size_t)y * cw,
             f->data[2] + (size_t)y * (size_t)f->linesize[2], cw);
    }
  } else {
    for (uint16_t y = 0u; y < dh; ++y) {
      const uint8_t *sy =
          f->data[0] + (size_t)((int)y << shift) * (size_t)f->linesize[0];
      uint8_t *dy = dst_y + (size_t)y * dw;
      for (uint16_t x = 0u; x < dw; ++x) {
        dy[x] = sy[(int)x << shift];
      }
    }
    for (uint16_t y = 0u; y < ch; ++y) {
      const uint8_t *su =
          f->data[1] + (size_t)((int)y << shift) * (size_t)f->linesize[1];
      const uint8_t *sv =
          f->data[2] + (size_t)((int)y << shift) * (size_t)f->linesize[2];
      uint8_t *du = dst_u + (size_t)y * cw;
      uint8_t *dv = dst_v + (size_t)y * cw;
      for (uint16_t x = 0u; x < cw; ++x) {
        du[x] = su[(int)x << shift];
        dv[x] = sv[(int)x << shift];
      }
    }
  }

  d->width = dw;
  d->height = dh;
  d->full_range =
      (f->format == AV_PIX_FMT_YUVJ420P || f->color_range == AVCOL_RANGE_JPEG);
  return MPX_OK;
}

static void push_pcm(MpxConsoleCodec *d, int16_t l, int16_t r) {
  if (d->pcm_count == MPX_CODEC_PCM_FRAMES) {
    d->pcm_dropped_frames++;
    return;
  }
  size_t at = (d->pcm_read + d->pcm_count) % MPX_CODEC_PCM_FRAMES;
  d->pcm[at * 2u] = l;
  d->pcm[at * 2u + 1u] = r;
  d->pcm_count++;
  d->pcm_frames_queued++;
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

static MpxStatus convert_audio(MpxConsoleCodec *d, const AVFrame *f) {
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

static void decode_packet(MpxConsoleCodec *d, bool is_video, uint8_t *data,
                          int len, int64_t pts) {
  MpxConsoleCodecStream *s = is_video ? &d->video : &d->audio;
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
    d->error = MPX_ERR_PROTOCOL;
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
      d->error = MPX_ERR_PROTOCOL;
      return;
    }
    MpxStatus st =
        is_video ? copy_video_yuv420p(d, d->frame) : convert_audio(d, d->frame);
    if (st != MPX_OK) {
      d->error = st;
      av_frame_unref(d->frame);
      return;
    }
    if (is_video) {
      d->video_frames_decoded++;
      if (d->player != NULL) {
        d->player->video_frames_decoded++;
      }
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
  MpxConsoleCodec *d = ctx;
  (void)pid;
  if (d == NULL || d->error != MPX_OK || d->player == NULL) {
    return;
  }
  MpxConsoleCodecStream *s = is_video ? &d->video : &d->audio;
  if (is_video) {
    uint8_t type = d->player->ts.video_stream_type;
    enum AVCodecID want = type == TS_STREAM_H264    ? AV_CODEC_ID_H264
                          : type == TS_STREAM_MPEG2 ? AV_CODEC_ID_MPEG2VIDEO
                                                    : AV_CODEC_ID_NONE;
    if (want == AV_CODEC_ID_NONE) {
      d->error = MPX_ERR_UNSUPPORTED;
      return;
    }
    MpxStatus st = open_stream(s, want);
    if (st != MPX_OK) {
      d->error = st;
      return;
    }
  } else {
    if (d->player->ts.audio_stream_type != TS_STREAM_AAC_ADTS) {
      return;
    }
    MpxStatus st = open_stream(s, AV_CODEC_ID_AAC);
    if (st != MPX_OK) {
      d->error = st;
      return;
    }
  }

  while (len > 0u && d->error == MPX_OK) {
    size_t chunk = len > MPX_CODEC_STAGE_BYTES ? MPX_CODEC_STAGE_BYTES : len;
    memcpy(d->stage, data, chunk);
    memset(d->stage + chunk, 0, MPX_CODEC_STAGE_PAD);
    uint8_t *in = d->stage;
    int left = (int)chunk;
    while (left > 0 && d->error == MPX_OK) {
      uint8_t *out = NULL;
      int out_len = 0;
      int used = av_parser_parse2(s->parser, s->codec, &out, &out_len, in, left,
                                  (int64_t)pts_ms, AV_NOPTS_VALUE, 0);
      if (used < 0) {
        d->error = MPX_ERR_PARSE;
        return;
      }
      in += used;
      left -= used;
      if (out_len > 0) {
        decode_packet(d, is_video, out, out_len, s->parser->pts);
      }
      if (used == 0 && out_len == 0) {
        d->error = MPX_ERR_PARSE;
        return;
      }
    }
    data += chunk;
    len -= chunk;
  }
}

static MpxStatus read_pcm(void *ctx, uint64_t position_ms, int16_t *stereo,
                          size_t frames) {
  MpxConsoleCodec *d = ctx;
  (void)position_ms;
  if (d == NULL || stereo == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  if (d->error != MPX_OK) {
    return d->error;
  }
  size_t n = frames < d->pcm_count ? frames : d->pcm_count;
  size_t first = MPX_CODEC_PCM_FRAMES - d->pcm_read;
  if (first > n) {
    first = n;
  }
  if (first > 0u) {
    memcpy(stereo, d->pcm + d->pcm_read * 2u, first * 2u * sizeof(int16_t));
  }
  if (n > first) {
    memcpy(stereo + first * 2u, d->pcm, (n - first) * 2u * sizeof(int16_t));
  }
  d->pcm_read = (d->pcm_read + n) % MPX_CODEC_PCM_FRAMES;
  d->pcm_count -= n;
  if (frames > n) {
    memset(stereo + n * 2u, 0, (frames - n) * 2u * sizeof(int16_t));
  }
  return MPX_OK;
}

static MpxStatus pull_video_frame(void *ctx, uint64_t position_ms,
                                  MpxFbVideoFrame *out) {
  MpxConsoleCodec *d = ctx;
  (void)position_ms;
  if (d == NULL || out == NULL || d->video_frames_decoded == 0u ||
      d->width == 0u || d->height == 0u) {
    return MPX_ERR_INCOMPLETE;
  }
  uint16_t cw = (uint16_t)((d->width + 1u) >> 1);
  uint16_t ch = (uint16_t)((d->height + 1u) >> 1);
  size_t y_bytes = (size_t)d->width * d->height;
  size_t uv_bytes = (size_t)cw * ch;
  out->format = MPX_FB_VIDEO_YUV420P;
  out->y_or_rgba = d->yuv;
  out->u_plane = d->yuv + y_bytes;
  out->v_plane = d->yuv + y_bytes + uv_bytes;
  out->width = d->width;
  out->height = d->height;
  out->y_stride = d->width;
  out->uv_stride = cw;
  out->full_range = d->full_range;
  out->pts_ms = d->last_video_pts_ms;
  return MPX_OK;
}

static void on_seek(void *ctx, uint64_t target_ms) {
  (void)target_ms;
  mpx_console_codec_reset(ctx);
}

MpxStatus mpx_console_codec_init(MpxConsoleCodec *dec) {
  if (dec == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(dec, 0, sizeof(*dec));
  dec->packet = av_packet_alloc();
  dec->frame = av_frame_alloc();
  if (dec->packet == NULL || dec->frame == NULL) {
    mpx_console_codec_free(dec);
    return MPX_ERR_CAPACITY;
  }
  return MPX_OK;
}

MpxStatus mpx_console_codec_attach(MpxConsoleCodec *dec, MpxMediaPlayer *player,
                                   MpxFbRenderer *fb_opt) {
  if (dec == NULL || player == NULL || dec->packet == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  dec->player = player;
  dec->fb = fb_opt;
  player->ts.on_pes = on_pes;
  player->ts.ctx = dec;
  player->read_pcm = read_pcm;
  player->on_seek = on_seek;
  player->on_seek_ctx = dec;
  if (fb_opt != NULL) {
    MpxFbVideoHook hook = {dec, pull_video_frame};
    mpx_fb_renderer_set_video_hook(fb_opt, hook);
  }
  return MPX_OK;
}

void mpx_console_codec_reset(MpxConsoleCodec *dec) {
  if (dec == NULL || dec->packet == NULL) {
    return;
  }
  if (dec->video.codec != NULL) {
    int id = dec->video.codec_id;
    avcodec_flush_buffers(dec->video.codec);
    av_parser_close(dec->video.parser);
    dec->video.parser = av_parser_init(id);
  }
  if (dec->audio.codec != NULL) {
    int id = dec->audio.codec_id;
    avcodec_flush_buffers(dec->audio.codec);
    av_parser_close(dec->audio.parser);
    dec->audio.parser = av_parser_init(id);
  }
  dec->pcm_read = 0u;
  dec->pcm_count = 0u;
  dec->resample_phase = 0u;
  dec->error = MPX_OK;
  dec->seek_resets++;
}

void mpx_console_codec_free(MpxConsoleCodec *dec) {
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
  if (dec->fb != NULL && dec->fb->video_hook.ctx == dec) {
    MpxFbVideoHook empty = {NULL, NULL};
    mpx_fb_renderer_set_video_hook(dec->fb, empty);
  }
  close_stream(&dec->video);
  close_stream(&dec->audio);
  av_packet_free(&dec->packet);
  av_frame_free(&dec->frame);
  dec->player = NULL;
  dec->fb = NULL;
}
