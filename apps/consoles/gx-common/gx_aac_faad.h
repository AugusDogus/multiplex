#ifndef MPX_GX_AAC_FAAD_H
#define MPX_GX_AAC_FAAD_H

#include "mpx_player.h"
#include <neaacdec.h>

enum { MPX_GX_PCM_FRAMES = 32768 };

typedef struct MpxGxAacDecoder {
  NeAACDecHandle handle;
  uint8_t adts[16 * 1024];
  size_t used;
  /* The player delivers a whole HLS segment before the first PCM read.
   * Keep complete access units beyond the PCM window compressed. */
  uint8_t pending[96 * 1024];
  size_t first, end;
  int16_t pcm[MPX_GX_PCM_FRAMES * 2];
  size_t head, count;
  uint64_t next_ms;
  uint64_t aac_frames_decoded, nonzero_pcm_samples;
  MpxStatus status;
  bool underrun;
} MpxGxAacDecoder;

void mpx_gx_aac_init(MpxGxAacDecoder *dec);
void mpx_gx_aac_reset(MpxGxAacDecoder *dec);
void mpx_gx_aac_shutdown(MpxGxAacDecoder *dec);
void mpx_gx_aac_attach(MpxGxAacDecoder *dec, MpxMediaPlayer *player);

#endif
