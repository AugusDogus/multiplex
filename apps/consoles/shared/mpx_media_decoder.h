#ifndef MPX_MEDIA_DECODER_H
#define MPX_MEDIA_DECODER_H

/*
 * FFmpeg H.264 / MPEG-2 / AAC decoding, for every console that plays video. It
 * was written for the Dreamcast, hence MpxDc in its names, and its default limits
 * are that console's: a Makefile or mpx_console_codec.h gives it others. Nothing
 * here belongs to one console, so ../dreamcast/scripts/test-host.sh runs it on the
 * host.
 *
 * The player downloads a whole HLS segment at once. Decoding it on arrival
 * would need seconds of raw frames and stall the console, so this module queues
 * the compressed bytes and decodes just ahead of the playback position.
 */

#include "mpx_app.h"
#include "mpx_player.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The transcode the server is asked for, and the largest picture accepted. The
 * SH-4 showed 7 of 24 pictures a second at 320x180 and 500 kbps. Both 16:9 and
 * 4:3 come to about 36,000 pixels in this box. */
#ifndef MPX_DC_VIDEO_MAX_W
#define MPX_DC_VIDEO_MAX_W 256
#define MPX_DC_VIDEO_MAX_H 160
#define MPX_DC_VIDEO_KBPS 300
#endif
/* Over 10 s of video at 500 kbps, and 8 s of 256 kbps audio. */
#ifndef MPX_DC_VIDEO_FIFO_BYTES
#define MPX_DC_VIDEO_FIFO_BYTES (768 * 1024)
#define MPX_DC_AUDIO_FIFO_BYTES (256 * 1024)
#define MPX_DC_FIFO_UNITS 768
#endif
#ifndef MPX_DC_VIDEO_THREADS
#define MPX_DC_VIDEO_THREADS 1
#endif
/* 1 leaves out decoding work that is hard to see on a small picture. */
#ifndef MPX_DC_FAST_DECODE
#define MPX_DC_FAST_DECODE 1
#endif

enum {
  MPX_DC_VIDEO_CHUNK = 16 * 1024,
  /* Decoded frames held besides the decoder's own references. */
  MPX_DC_VIDEO_FRAMES = 3,
  /* Holds one HE-AAC unit (2048 frames) resampled from 8 kHz. */
  MPX_DC_PCM_FRAMES = 16384,
  MPX_DC_ADTS_MAX = 8191,
  MPX_DC_CODEC_PAD = 64,
  /* The player gets the next segment this long before it is due. Together with
   * a segment of 8 s it still fits the queue. */
  MPX_DC_AHEAD_MS = 4000
};

typedef struct MpxDcUnit {
  int64_t time_ms;     /* playback time, not the raw PTS */
  uint64_t segment_ms; /* start of the segment it came with */
  size_t bytes;        /* not read yet */
} MpxDcUnit;

/* Byte ring plus the PES units it holds, oldest first. */
typedef struct MpxDcFifo {
  uint8_t *bytes;
  size_t capacity, head, used;
  MpxDcUnit units[MPX_DC_FIFO_UNITS];
  size_t unit_head, unit_count;
  uint64_t pes_count; /* demuxer count when the newest unit started */
  bool open;          /* the newest unit still accepts slices */
  /* What the segment that is coming added, and the two above before it. */
  size_t new_bytes, new_units;
  uint64_t old_pes_count;
  bool old_open;
  uint32_t dropped_units;
} MpxDcFifo;

typedef struct MpxDcVideoFrame {
  const uint8_t *planes[3]; /* YUV 4:2:0 */
  int strides[3];
  uint16_t width, height;
  uint16_t aspect_w, aspect_h; /* display aspect, including sample aspect */
  bool full_range;
  bool bt709; /* else BT.601, by what the stream says or else its height */
  int64_t time_ms;
  uint32_t serial; /* changes with every new picture */
} MpxDcVideoFrame;

typedef struct MpxDcMediaStats {
  uint32_t video_decoded, video_shown, video_errors;
  int32_t late_ms; /* The last picture came on screen this long after its time. */
  uint64_t video_us; /* spent decoding video */
  uint32_t audio_units, audio_errors;
  uint32_t pcm_underruns;           /* reads padded for lack of data */
  uint64_t pcm_frames, pcm_nonzero; /* decoded frames, nonzero samples */
} MpxDcMediaStats;

typedef struct MpxDcMedia {
  MpxMediaPlayer *player;
  uint64_t (*now_us)(void);
  MpxStatus status; /* first unrecoverable error; ends playback */

  MpxDcFifo video_fifo, audio_fifo;
  uint8_t video_bytes[MPX_DC_VIDEO_FIFO_BYTES];
  uint8_t audio_bytes[MPX_DC_AUDIO_FIFO_BYTES];

  /* PTS to playback time. Rebased when a segment starts elsewhere. */
  bool have_base;
  int64_t base_ms;      /* playback time minus PTS */
  uint64_t segment_ms;  /* start of the segment being received */
  uint64_t timeline_ms; /* start of the segment that set base_ms */

  struct AVCodecContext *video, *audio;
  struct AVCodecParserContext *parser;
  struct AVPacket *packet;
  struct AVFrame *scratch, *frames[MPX_DC_VIDEO_FRAMES];
  size_t frame_count;
  uint32_t serial, shown_serial;
  int64_t picture_ms;   /* when the access unit being parsed started */
  bool parser_holds;    /* the parser is waiting for the next access unit */
  bool started;         /* a picture was shown since the last seek */
  bool in_sync;         /* caught up, and has not lost it by much since */
  bool settled;         /* caught up at least once since the last seek */
  bool waiting_for_key; /* fell too far behind; skipping to a keyframe */
  uint8_t thin;         /* faster than normal: the kinds of picture left out */
  int32_t thin_rate;    /* the speed that is for */
  uint32_t thin_decoded, thin_shown; /* counted up to the last look */
  uint8_t input[MPX_DC_VIDEO_CHUNK + MPX_DC_CODEC_PAD];

  uint8_t adts[MPX_DC_ADTS_MAX + MPX_DC_CODEC_PAD];
  size_t adts_used;
  bool unit_timed; /* unit_ms applies to the next ADTS frame that starts */
  bool adts_timed; /* adts_ms applies to the ADTS frame being staged */
  int64_t unit_ms, adts_ms;

  /* 48 kHz stereo. pcm_time counts 48 kHz frames from playback time zero. */
  int16_t pcm[MPX_DC_PCM_FRAMES * 2];
  size_t pcm_head, pcm_count;
  int64_t pcm_time;
  bool have_pcm_time;
  uint32_t resample_phase;
  float resample_last[2];

  MpxDcMediaStats stats;
} MpxDcMedia;

/* Installs the decoder on the player's demuxer, seek and PCM hooks. now_us
 * bounds how long one mpx_dc_media_pull() may decode. */
MpxStatus mpx_dc_media_attach(MpxDcMedia *m, MpxMediaPlayer *player,
                              uint64_t (*now_us)(void));

/* Drops queued data and frees the decoders. Call around open and close. */
void mpx_dc_media_reset(MpxDcMedia *m);

/* The picture due at position_ms, valid until the next call on m.
 * MPX_ERR_NOT_FOUND means nothing is due yet. */
MpxStatus mpx_dc_media_pull(MpxDcMedia *m, uint64_t position_ms,
                            MpxDcVideoFrame *out);

/* What this console can play, best first: the limits above, then smaller ones
 * for a slow network. Returns how many. Give them to MpxConsoleHooks. */
size_t mpx_dc_media_qualities(MpxQuality out[MPX_APP_QUALITIES]);

/* Copies a Plex transcode URL, with a size and bitrate above this console's
 * limits lowered to them. */
MpxStatus mpx_dc_media_cap_url(const char *url, char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* MPX_MEDIA_DECODER_H */
