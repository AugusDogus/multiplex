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
  if (!info.samples)
    return MPX_OK; /* Decoder priming produces no PCM. */
  if (!pcm || info.samplerate != 48000 ||
      (info.channels != 1 && info.channels != 2) ||
      info.samples != AAC_LC_FRAMES * info.channels)
    return MPX_ERR_UNSUPPORTED;
  for (size_t i = 0; i < info.samples; i += info.channels) {
    size_t index = (dec->head + dec->count) % MPX_GX_PCM_FRAMES;
    int16_t left = pcm[i], right = pcm[i + info.channels - 1];
    dec->pcm[index * 2] = left;
    dec->pcm[index * 2 + 1] = right;
    dec->nonzero_pcm_samples += (left != 0) + (right != 0);
    dec->count++;
  }
  dec->aac_frames_decoded++;
  return MPX_OK;
}

static size_t frame_length(const uint8_t *p) {
  return ((p[3] & 3u) << 11) | (p[4] << 3) | (p[5] >> 5);
}

static void queue_frame(MpxGxAacDecoder *dec, uint8_t *p, size_t len) {
  if (dec->first == dec->end &&
      dec->count <= MPX_GX_PCM_FRAMES - AAC_LC_FRAMES) {
    dec->status = decode_frame(dec, p, len);
    return;
  }
  if (len > sizeof(dec->pending) - dec->end && dec->first) {
    dec->end -= dec->first;
    memmove(dec->pending, dec->pending + dec->first, dec->end);
    dec->first = 0;
  }
  if (len > sizeof(dec->pending) - dec->end) {
    dec->status = MPX_ERR_CAPACITY;
    return;
  }
  memcpy(dec->pending + dec->end, p, len);
  dec->end += len;
}

static void on_pes(void *ctx, uint16_t pid, bool is_video, uint64_t pts_ms,
                   const uint8_t *data, size_t len) {
  (void)pid;
  (void)pts_ms;
  MpxGxAacDecoder *dec = ctx;
  if (is_video || !len || dec->status != MPX_OK)
    return;
  if (len > sizeof(dec->adts) - dec->used) {
    dec->status = MPX_ERR_CAPACITY;
    return;
  }
  memcpy(dec->adts + dec->used, data, len);
  dec->used += len;
  size_t offset = 0;
  while (dec->used - offset >= 7 && dec->status == MPX_OK) {
    uint8_t *p = dec->adts + offset;
    size_t size = frame_length(p);
    if (p[0] != 0xff || (p[1] & 0xf6) != 0xf0 ||
        size <= ((p[1] & 1) ? 7u : 9u)) {
      offset++;
      continue;
    }
    if (size > dec->used - offset)
      break;
    /* AAC-LC, 48 kHz, one raw data block per ADTS frame. */
    unsigned channels = ((p[2] & 1u) << 2) | (p[3] >> 6);
    if ((p[2] >> 2) != ((1 << 4) | 3) || (p[6] & 3) ||
        (channels != 1 && channels != 2)) {
      dec->status = MPX_ERR_UNSUPPORTED;
      return;
    }
    queue_frame(dec, p, size);
    offset += size;
  }
  dec->used -= offset;
  if (offset && dec->used)
    memmove(dec->adts, dec->adts + offset, dec->used);
}

static MpxStatus read_pcm(void *ctx, uint64_t position_ms, int16_t *stereo,
                          size_t frames) {
  MpxGxAacDecoder *dec = ctx;
  dec->underrun = false;
  if (!stereo || frames > MPX_GX_PCM_FRAMES)
    return MPX_ERR_INVALID_ARG;
  while (dec->status == MPX_OK && dec->first < dec->end &&
         dec->count <= MPX_GX_PCM_FRAMES - AAC_LC_FRAMES) {
    uint8_t *p = dec->pending + dec->first;
    size_t size = frame_length(p);
    dec->status = decode_frame(dec, p, size);
    dec->first += size;
  }
  if (dec->status != MPX_OK)
    return dec->status;
  /* The player limits catch-up after blocking I/O. Drop the skipped part
   * of the PCM timeline so repeated stalls cannot grow the compressed queue. */
  if (dec->next_ms && position_ms > dec->next_ms) {
    uint64_t gap = position_ms - dec->next_ms;
    size_t skip = gap > dec->count / 48 ? dec->count : (size_t)gap * 48;
    dec->head = (dec->head + skip) % MPX_GX_PCM_FRAMES;
    dec->count -= skip;
  }
  if (frames > dec->count) {
    dec->next_ms = 0;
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

void mpx_gx_aac_attach(MpxGxAacDecoder *dec, MpxMediaPlayer *player) {
  player->ts.ctx = dec;
  player->ts.on_pes = on_pes;
  player->read_pcm = read_pcm;
}
