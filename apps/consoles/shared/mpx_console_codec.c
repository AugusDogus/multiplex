#include "mpx_console_codec.h"

#include "../../../packages/mpx-core/src/mpx_sock_internal.h"

/* Compiled here, so that it sees the limits above. */
#include "../dreamcast/dreamcast_media.c"

static uint64_t codec_now_us(void) { return mpx_sock_now_ms() * 1000u; }

static MpxStatus pull_video_frame(void *ctx, uint64_t position_ms,
                                  MpxFbVideoFrame *out) {
  MpxConsoleCodec *dec = ctx;
  MpxDcVideoFrame f;
  if (dec == NULL || out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxStatus st = mpx_dc_media_pull(&dec->media, position_ms, &f);
  if (st != MPX_OK) {
    return st;
  }
  if (f.strides[0] <= 0 || f.strides[0] > UINT16_MAX || f.strides[1] <= 0 ||
      f.strides[1] != f.strides[2]) {
    return MPX_ERR_UNSUPPORTED;
  }
  *out = (MpxFbVideoFrame){.format = MPX_FB_VIDEO_YUV420P,
                           .y_or_rgba = f.planes[0],
                           .u_plane = f.planes[1],
                           .v_plane = f.planes[2],
                           .width = f.width,
                           .height = f.height,
                           .y_stride = (uint16_t)f.strides[0],
                           .uv_stride = (uint16_t)f.strides[1],
                           .aspect_w = f.aspect_w,
                           .aspect_h = f.aspect_h,
                           .full_range = f.full_range,
                           .bt709 = f.bt709,
                           .pts_ms = (uint64_t)(f.time_ms > 0 ? f.time_ms : 0)};
  return MPX_OK;
}

MpxStatus mpx_console_codec_init(MpxConsoleCodec *dec) {
  if (dec == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(dec, 0, sizeof(*dec));
  return MPX_OK;
}

MpxStatus mpx_console_codec_attach(MpxConsoleCodec *dec, MpxMediaPlayer *player,
                                   MpxFbRenderer *fb_opt) {
  if (dec == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxStatus st = mpx_dc_media_attach(&dec->media, player, codec_now_us);
  if (st == MPX_OK) {
    dec->fb = fb_opt;
    mpx_fb_renderer_set_video_hook(fb_opt,
                                   (MpxFbVideoHook){dec, pull_video_frame});
  }
  return st;
}

MpxStatus mpx_console_codec_status(void *dec) {
  const MpxConsoleCodec *d = dec;
  return d != NULL ? d->media.status : MPX_ERR_INVALID_ARG;
}

void mpx_console_codec_reset(void *dec) {
  MpxConsoleCodec *d = dec;
  if (d != NULL) {
    mpx_dc_media_reset(&d->media);
  }
}

void mpx_console_codec_log(const MpxConsoleCodec *dec) {
  const MpxDcMedia *m = &dec->media;
  const MpxDcMediaStats *s = &m->stats;
  const struct AVCodecContext *v = m->video;
  printf("MPX_CODEC position=%llu video=%dx%d type=0x%02x decoded=%u shown=%u "
         "video_errors=%u video_ms=%llu queued_bytes=%lu dropped=%u "
         "audio_units=%u audio_errors=%u pcm_frames=%llu pcm_nonzero=%llu "
         "underruns=%u status=%d\n",
         (unsigned long long)m->player->position_ms, v != NULL ? v->width : 0,
         v != NULL ? v->height : 0, (unsigned)m->player->ts.video_stream_type,
         (unsigned)s->video_decoded, (unsigned)s->video_shown,
         (unsigned)s->video_errors, (unsigned long long)(s->video_us / 1000u),
         (unsigned long)m->video_fifo.used,
         (unsigned)(m->video_fifo.dropped_units + m->audio_fifo.dropped_units),
         (unsigned)s->audio_units, (unsigned)s->audio_errors,
         (unsigned long long)s->pcm_frames, (unsigned long long)s->pcm_nonzero,
         (unsigned)s->pcm_underruns, (int)m->status);
}

void mpx_console_codec_free(MpxConsoleCodec *dec) {
  if (dec == NULL) {
    return;
  }
  MpxMediaPlayer *player = dec->media.player;
  mpx_console_codec_reset(dec);
  if (player != NULL && player->ts.ctx == &dec->media) {
    player->ts.on_pes = NULL;
    player->ts.ctx = NULL;
    player->read_pcm = NULL;
    player->on_seek = NULL;
    player->on_cut = NULL;
    player->has_room = NULL;
    player->on_seek_ctx = NULL;
  }
  if (dec->fb != NULL && dec->fb->video_hook.ctx == dec) {
    mpx_fb_renderer_set_video_hook(dec->fb, (MpxFbVideoHook){NULL, NULL});
  }
  dec->fb = NULL;
}
