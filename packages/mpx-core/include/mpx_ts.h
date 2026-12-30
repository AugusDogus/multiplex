#ifndef MPX_TS_H
#define MPX_TS_H
#include "mpx_core.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { MPX_TS_PACKET_SIZE = 188, MPX_TS_PID_NONE = 0x1fff };
typedef void (*MpxPesCallback)(void *ctx, uint16_t pid, bool is_video,
                               uint64_t pts_ms, const uint8_t *data,
                               size_t len);
typedef struct MpxTsSection {
  uint8_t data[1024];
  size_t used;
} MpxTsSection;
typedef struct MpxTsPes {
  uint8_t header[264];
  size_t used, remaining;
  bool active;
} MpxTsPes;
typedef struct MpxTsDemuxer {
  uint16_t pmt_pid, video_pid, audio_pid;
  uint8_t video_stream_type, audio_stream_type;
  uint64_t last_video_pts_ms, last_audio_pts_ms, first_pts_ms;
  bool has_first_pts;
  uint64_t packets_parsed, sync_losses, video_pes_count, audio_pes_count,
      video_bytes, audio_bytes;
  MpxPesCallback on_pes;
  void *ctx;
  /* May be NULL. Called with the first time stamp, before on_pes gets its data. */
  void (*on_first_pts)(void *ctx, uint64_t pts_ms);
  void *first_pts_ctx;
  uint8_t packet[MPX_TS_PACKET_SIZE];
  size_t used;
  MpxTsSection pat, pmt;
  MpxTsPes video, audio;
} MpxTsDemuxer;

/* Callback slices are borrowed only until the callback returns. */
MpxStatus mpx_ts_demuxer_init(MpxTsDemuxer *ts, MpxPesCallback on_pes,
                              void *ctx);
MpxStatus mpx_ts_demuxer_feed(MpxTsDemuxer *ts, const uint8_t *data,
                              size_t len);

#ifdef __cplusplus
}
#endif
#endif
