#ifndef MPX_HOST_AVCODEC_DECODE_H
#define MPX_HOST_AVCODEC_DECODE_H

/* Host-only FFmpeg (libavcodec) H.264 + AAC decoder for MpxMediaPlayer.
 * Attaches to ts.on_pes / ts.ctx / read_pcm so the zero-malloc core feeds it
 * demuxed PES slices. libavcodec allocates internally; this module is never
 * linked into console builds. */
#include "mpx_player.h"

#include <stdbool.h>
#include <stdint.h>

enum {
  HOST_AV_MAX_W = 1920,
  HOST_AV_MAX_H = 1080,
  /* 4 s of 48 kHz stereo covers one 2 s HLS segment decoded ahead. */
  HOST_AV_PCM_FRAMES = 48000 * 4,
  HOST_AV_STAGE_BYTES = 65536,
  HOST_AV_STAGE_PAD = 64 /* >= AV_INPUT_BUFFER_PADDING_SIZE */
};

typedef struct AVCodecContext AVCodecContext;
typedef struct AVCodecParserContext AVCodecParserContext;
typedef struct AVPacket AVPacket;
typedef struct AVFrame AVFrame;

typedef struct HostAvStream {
  AVCodecContext *codec;
  AVCodecParserContext *parser;
} HostAvStream;

typedef struct HostAvDecoder {
  HostAvStream video, audio;
  AVPacket *packet;
  AVFrame *frame;
  MpxMediaPlayer *player;
  /* First decode failure. The PES callback cannot return a status. */
  MpxStatus error;
  char error_detail[128];
  /* Packets libavcodec rejected as corrupt (e.g. across a discontinuity). */
  uint64_t corrupt_packets;

  /* Latest decoded picture as packed 0xRRGGBBAA, row stride == width. */
  uint32_t width, height;
  uint64_t last_video_pts_ms;
  uint64_t video_frames_decoded;
  uint32_t rgba[HOST_AV_MAX_W * HOST_AV_MAX_H];

  /* 48 kHz stereo PCM16 ring drained by read_pcm. pcm_frames_queued counts
   * AAC output entering the ring. read_pcm splits what it hands the player
   * into decoded_pcm_frames (real audio) and underrun_silence_frames (zero
   * fill while the ring is empty), so silence never counts as decoded. */
  uint64_t audio_packets_decoded, nonzero_pcm_samples;
  uint64_t pcm_frames_queued, pcm_dropped_frames;
  uint64_t decoded_pcm_frames, underrun_silence_frames;
  /* HLS seeks that flushed both decoders and the PCM ring. */
  uint64_t seek_resets;
  uint32_t audio_rate_hz;
  uint64_t resample_phase; /* Q32 source-sample position */
  size_t pcm_read, pcm_count;
  int16_t pcm[HOST_AV_PCM_FRAMES * 2];

  /* Zero-padded copy of borrowed PES slices for the parser's overreads. */
  uint8_t stage[HOST_AV_STAGE_BYTES + HOST_AV_STAGE_PAD];
} HostAvDecoder;

/* Allocates codecs and parsers. On failure everything is released. */
MpxStatus host_av_decoder_init(HostAvDecoder *dec);
/* Call after mpx_player_init and before opening a stream. Also installs
 * host_av_decoder_reset as the player's on_seek hook. */
MpxStatus host_av_decoder_attach(HostAvDecoder *dec, MpxMediaPlayer *player);
/* Drops queued H.264/AAC state, partial parses and buffered PCM so data
 * after a seek never decodes against pre-seek references. */
void host_av_decoder_reset(HostAvDecoder *dec);
/* Distinct 24-bit RGB values in the latest decoded picture. */
uint32_t host_av_decoder_distinct_rgb(const HostAvDecoder *dec);
void host_av_decoder_free(HostAvDecoder *dec);

#endif
