#include "gx_aac_faad.h"
#include <string.h>

enum { AAC_LC_FRAMES = 1024 };

void mpx_gx_aac_init(MpxGxAacDecoder *dec) { memset(dec, 0, sizeof(*dec)); }

void mpx_gx_aac_reset(MpxGxAacDecoder *dec) {
  if (dec->handle)
    NeAACDecClose(dec->handle);
  mpx_gx_aac_init(dec);
}

void mpx_gx_aac_shutdown(MpxGxAacDecoder *dec) { mpx_gx_aac_reset(dec); }

static MpxStatus decode_frame(MpxGxAacDecoder *dec, uint8_t *data, size_t len) {
  if (!dec->handle) {
    dec->handle = NeAACDecOpen();
    if (!dec->handle)
      return MPX_ERR_CAPACITY;
    NeAACDecConfigurationPtr config =
        NeAACDecGetCurrentConfiguration(dec->handle);
    config->outputFormat = FAAD_FMT_16BIT;
    if (!NeAACDecSetConfiguration(dec->handle, config))
      return MPX_ERR_UNSUPPORTED;
    unsigned long rate;
    unsigned char channels;
    if (NeAACDecInit(dec->handle, data, len, &rate, &channels) < 0)
      return MPX_ERR_PARSE;
    if (rate != 48000 || (channels != 1 && channels != 2))
      return MPX_ERR_UNSUPPORTED;
  }

  NeAACDecFrameInfo info = {0};
  const int16_t *pcm = NeAACDecDecode(dec->handle, &info, data, len);
  if (info.error || info.bytesconsumed != len)
    return MPX_ERR_PARSE;
  if (!info.samples) {
    /* FAAD2 consumes the first access unit without returning PCM. Keep
     * that delay on the clock so the player cannot read a unit ahead. */
    if (dec->have_time && !dec->aac_frames_decoded)
      dec->next_ms += (AAC_LC_FRAMES + 47) / 48;
    return MPX_OK;
  }
  if (!pcm || info.samplerate != 48000 ||
      (info.channels != 1 && info.channels != 2) ||
      info.samples != AAC_LC_FRAMES * info.channels)
    return MPX_ERR_UNSUPPORTED;
  dec->aac_frames_decoded++;
  /* Preserve the queued timeline and decoder state on oversized segments. */
  if (dec->count > MPX_GX_PCM_FRAMES - AAC_LC_FRAMES) {
    dec->dropped_frames += AAC_LC_FRAMES;
    return MPX_OK;
  }
  for (size_t i = 0; i < info.samples; i += info.channels) {
    size_t index = (dec->head + dec->count) % MPX_GX_PCM_FRAMES;
    int16_t left = pcm[i], right = pcm[i + info.channels - 1];
    dec->pcm[index * 2] = left;
    dec->pcm[index * 2 + 1] = right;
    dec->nonzero_pcm_samples += (left != 0) + (right != 0);
    dec->count++;
  }
  return MPX_OK;
}

static size_t frame_length(const uint8_t *p) {
  return ((p[3] & 3u) << 11) | (p[4] << 3) | (p[5] >> 5);
}

void mpx_gx_aac_feed(MpxGxAacDecoder *dec, const uint8_t *data, size_t len) {
  uint8_t *p = dec->adts;
  while (len && dec->status == MPX_OK) {
    /* The 13-bit ADTS length includes the header. Stage just one unit. */
    size_t want = dec->used < 7 ? 7 : frame_length(p);
    size_t take = want - dec->used;
    if (take > len)
      take = len;
    memcpy(p + dec->used, data, take);
    dec->used += take;
    data += take;
    len -= take;
    if (dec->used < 7)
      return;
    size_t size = frame_length(p);
    if (p[0] != 0xff || (p[1] & 0xf6) != 0xf0 ||
        size <= ((p[1] & 1) ? 7u : 9u)) {
      memmove(p, p + 1, --dec->used);
      continue;
    }
    if (dec->used < size)
      continue;
    /* AAC-LC, 48 kHz, one raw data block per ADTS frame. */
    unsigned channels = ((p[2] & 1u) << 2) | (p[3] >> 6);
    if ((p[2] >> 2) != ((1 << 4) | 3) || (p[6] & 3) ||
        (channels != 1 && channels != 2)) {
      dec->status = MPX_ERR_UNSUPPORTED;
      return;
    }
    dec->status = decode_frame(dec, p, size);
    dec->used = 0;
  }
}

MpxStatus mpx_gx_aac_read(MpxGxAacDecoder *dec, uint64_t position_ms,
                          int16_t *stereo, size_t frames) {
  dec->underrun = false;
  if (!stereo || frames > MPX_GX_PCM_FRAMES)
    return MPX_ERR_INVALID_ARG;
  if (dec->status != MPX_OK)
    return dec->status;
  /* The player limits catch-up after blocking I/O. Drop the skipped part
   * of the PCM timeline, including the prefix on an intra-segment seek. */
  if (dec->have_time && position_ms > dec->next_ms) {
    uint64_t gap = position_ms - dec->next_ms;
    size_t skip = gap > dec->count / 48 ? dec->count : (size_t)gap * 48;
    dec->head = (dec->head + skip) % MPX_GX_PCM_FRAMES;
    dec->count -= skip;
  }
  if (frames > dec->count) {
    dec->have_time = false;
    dec->underrun = true;
    return MPX_ERR_INCOMPLETE;
  }
  size_t first = MPX_GX_PCM_FRAMES - dec->head;
  if (first > frames)
    first = frames;
  memcpy(stereo, dec->pcm + 2 * dec->head, first * 2 * sizeof(*stereo));
  memcpy(stereo + 2 * first, dec->pcm, (frames - first) * 2 * sizeof(*stereo));
  dec->head = (dec->head + frames) % MPX_GX_PCM_FRAMES;
  dec->count -= frames;
  dec->next_ms = position_ms + frames / 48;
  return MPX_OK;
}
