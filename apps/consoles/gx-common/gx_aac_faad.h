#ifndef MPX_GX_AAC_FAAD_H
#define MPX_GX_AAC_FAAD_H

#include "mpx_player.h"
#include <neaacdec.h>

/* A whole six-second HLS segment arrives before the first PCM read.
 * Leave room for AAC priming and access units straddling EXTINF. */
enum { MPX_GX_PCM_FRAMES = 288 * 1024 };

typedef struct MpxGxAacDecoder {
  NeAACDecHandle handle;
  uint8_t adts[8 * 1024];
  size_t used;
  int16_t pcm[MPX_GX_PCM_FRAMES * 2];
  size_t head, count;
  uint64_t next_ms, dropped_frames;
  bool have_time;
  uint64_t aac_frames_decoded, nonzero_pcm_samples;
  MpxStatus status;
  bool underrun;
} MpxGxAacDecoder;

void mpx_gx_aac_init(MpxGxAacDecoder *dec);
void mpx_gx_aac_reset(MpxGxAacDecoder *dec);
void mpx_gx_aac_shutdown(MpxGxAacDecoder *dec);
void mpx_gx_aac_feed(MpxGxAacDecoder *dec, const uint8_t *data, size_t len);
MpxStatus mpx_gx_aac_read(MpxGxAacDecoder *dec, uint64_t position_ms,
                          int16_t *stereo, size_t frames);

#endif
