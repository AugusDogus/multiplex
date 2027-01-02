#include "mpx_console_io.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

static unsigned waiting(const MpxPcmRingAudio *r) {
  return atomic_load_explicit(&r->write_pos, memory_order_acquire) -
         atomic_load_explicit(&r->read_pos, memory_order_acquire);
}

static MpxStatus pcm_open(void *ctx, uint32_t rate, uint8_t channels) {
  MpxPcmRingAudio *r = ctx;
  if (!r || !rate || !channels || channels > 2)
    return MPX_ERR_INVALID_ARG;
  r->sample_rate_hz = rate;
  r->channels = channels;
  r->frames_submitted = r->frames_dropped = 0;
  r->phase_q16 = r->chunk = 0;
  r->dry_at_open = r->times_dry;
  r->flowing = false;
  atomic_store_explicit(&r->ending, 0, memory_order_relaxed);
  atomic_store_explicit(&r->silent_chunks, 0, memory_order_relaxed);
  atomic_store_explicit(&r->read_pos, 0, memory_order_relaxed);
  atomic_store_explicit(&r->write_pos, 0, memory_order_relaxed);
  r->open = true;
  return MPX_OK;
}

static MpxStatus pcm_submit(void *ctx, const int16_t *samples, size_t frames) {
  MpxPcmRingAudio *r = ctx;
  if (!r || !r->open || (!samples && frames))
    return MPX_ERR_INVALID_ARG;
  unsigned pos = atomic_load_explicit(&r->write_pos, memory_order_relaxed);
  unsigned read = atomic_load_explicit(&r->read_pos, memory_order_acquire);
  unsigned avail = MPX_PCM_RING_FRAMES - (pos - read);
  size_t take = frames < avail ? frames : avail;
  for (size_t i = 0; i < take; i++) {
    size_t idx = (pos + i) % MPX_PCM_RING_FRAMES;
    memcpy(r->samples + idx * r->channels, samples + i * r->channels,
           r->channels * sizeof(int16_t));
  }
  if (take)
    atomic_store_explicit(&r->ending, 0, memory_order_relaxed);
  r->frames_submitted += take;
  r->frames_dropped += frames - take;
  atomic_store_explicit(&r->write_pos, pos + (unsigned)take,
                        memory_order_release);
  return MPX_OK;
}

size_t mpx_pcm_ring_pop(MpxPcmRingAudio *r, int16_t *samples,
                        size_t max_frames) {
  if (!r || !r->open || !samples)
    return 0;
  unsigned pos = atomic_load_explicit(&r->read_pos, memory_order_relaxed);
  unsigned avail =
      atomic_load_explicit(&r->write_pos, memory_order_acquire) - pos;
  size_t take = max_frames < avail ? max_frames : avail;
  int32_t gain =
      (int32_t)atomic_load_explicit(&r->volume_milli, memory_order_relaxed);
  for (size_t i = 0; i < take; i++) {
    size_t idx = (pos + i) % MPX_PCM_RING_FRAMES;
    for (unsigned c = 0; c < r->channels; c++)
      samples[i * r->channels + c] =
          (int16_t)(r->samples[idx * r->channels + c] * gain / 1000);
  }
  atomic_store_explicit(&r->read_pos, pos + (unsigned)take,
                        memory_order_release);
  return take;
}

/* What should be waiting when the hardware asks, 128 ms. Sound arrives with the
 * frames of the interface, and some of those take 100 ms. */
enum { RING_LEVEL = 6144 };
/* Of 65536: 4%, for Watch Together, which nudges a player by up to 3%, on a
 * chip that is a little fast or slow itself. */
enum { RING_BEND = 2621 };

uint32_t mpx_pcm_ring_delay_ms(const MpxPcmRingAudio *r) {
  if (!r || !r->sample_rate_hz)
    return 0;
  return ((uint32_t)RING_LEVEL - r->chunk / 2u) * 1000u / r->sample_rate_hz;
}

size_t mpx_pcm_ring_play(MpxPcmRingAudio *r, int16_t *samples, size_t frames) {
  if (!r || !samples || !frames)
    return 0;
  const unsigned channels = r->channels ? r->channels : 2u;
  size_t done = 0;
  if (r->open) {
    if (frames > r->chunk)
      r->chunk = (uint32_t)frames;
    unsigned pos = atomic_load_explicit(&r->read_pos, memory_order_relaxed);
    unsigned avail =
        atomic_load_explicit(&r->write_pos, memory_order_acquire) - pos;
    /* At the end nothing more gathers, and the queue may run low. */
    const bool ending =
        atomic_load_explicit(&r->ending, memory_order_relaxed) != 0u;
    if (!r->flowing && (avail >= RING_LEVEL || (ending && avail > 1u))) {
      /* After a gap, what has gathered beyond that is late. A frame or two of
       * the interface more is only how sound comes in. */
      if (r->times_dry != r->dry_at_open && avail > RING_LEVEL + 2048u) {
        pos += avail - RING_LEVEL;
        avail = RING_LEVEL;
      }
      r->flowing = true;
      r->phase_q16 = 0;
      r->fill_q4 = RING_LEVEL * 16;
    }
    if (r->flowing) {
      const int32_t gain = (int32_t)atomic_load_explicit(&r->volume_milli,
                                                         memory_order_relaxed);
      /* Over a third of a second, however little is asked for at once, or the
       * pitch would be heard to dip after every pause of the interface. */
      const int32_t weight = frames < 1024u ? (int32_t)frames : 1024;
      r->fill_q4 += ((int32_t)avail * 16 - r->fill_q4) * weight / 16384;
      /* 3% takes it 983 frames off its level, a third of a second to settle. */
      int32_t bend = 2 * (r->fill_q4 / 16 - RING_LEVEL);
      bend = ending ? 0
             : bend > RING_BEND  ? RING_BEND
             : bend < -RING_BEND ? -RING_BEND
                                 : bend;
      const uint32_t step = (uint32_t)(65536 + bend);
      unsigned at = 0;
      uint32_t phase = r->phase_q16;
      for (; done < frames && at + 1u < avail; ++done) {
        const size_t a = (pos + at) % MPX_PCM_RING_FRAMES;
        const size_t b = (a + 1u) % MPX_PCM_RING_FRAMES;
        for (unsigned c = 0; c < channels; c++) {
          const int32_t from = r->samples[a * channels + c];
          const int32_t to = r->samples[b * channels + c];
          const int32_t v = from + (int32_t)((int64_t)(to - from) * phase >> 16);
          samples[done * channels + c] = (int16_t)(v * gain / 1000);
        }
        phase += step;
        at += phase >> 16;
        phase &= 0xFFFFu;
      }
      if (done < frames) {
        r->flowing = false;
        r->times_dry += !ending;
        at = avail;
      }
      r->phase_q16 = phase;
      atomic_store_explicit(&r->read_pos, pos + (at < avail ? at : avail),
                            memory_order_release);
    }
  }
  memset(samples + done * channels, 0,
         (frames - done) * channels * sizeof(*samples));
  if (done)
    atomic_store_explicit(&r->silent_chunks, 0, memory_order_relaxed);
  else
    atomic_fetch_add_explicit(&r->silent_chunks, 1, memory_order_relaxed);
  return done;
}

static MpxStatus pcm_volume(void *ctx, int32_t gain) {
  MpxPcmRingAudio *r = ctx;
  if (!r || gain < 0 || gain > 1000)
    return MPX_ERR_INVALID_ARG;
  atomic_store_explicit(&r->volume_milli, (unsigned)gain, memory_order_relaxed);
  return MPX_OK;
}

static MpxStatus pcm_close(void *ctx) {
  MpxPcmRingAudio *r = ctx;
  if (!r)
    return MPX_ERR_INVALID_ARG;
  if (r->open)
    r->frames_cut += waiting(r);
  r->open = false;
  return MPX_OK;
}

static bool pcm_drain(void *ctx) {
  MpxPcmRingAudio *r = ctx;
  if (!r || !r->open)
    return false;
  if (!r->chunk) /* Taken by mpx_pcm_ring_pop. */
    return waiting(r) > 0u;
  atomic_store_explicit(&r->ending, 1, memory_order_relaxed);
  /* One frame stays, for want of a next one to go towards. The hardware still
   * plays a chunk when it asks for the one after. */
  return waiting(r) > 1u ||
         atomic_load_explicit(&r->silent_chunks, memory_order_relaxed) < 2u;
}

MpxStatus mpx_pcm_ring_init(MpxPcmRingAudio *r, MpxAudioHal *out) {
  if (!r || !out)
    return MPX_ERR_INVALID_ARG;
  memset(r, 0, sizeof(*r));
  atomic_init(&r->read_pos, 0);
  atomic_init(&r->write_pos, 0);
  atomic_init(&r->volume_milli, 1000);
  *out = (MpxAudioHal){r, pcm_open, pcm_submit, pcm_volume, pcm_close,
                       pcm_drain};
  return MPX_OK;
}

static bool valid_key(const char *key) {
  if (!key || !*key)
    return false;
  size_t n = strspn(
      key, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-");
  return !key[n] && n < MPX_KV_KEY_MAX;
}

static MpxKeyValueSlot *find_slot(MpxKeyValueStorage *kv, const char *key,
                                  bool create) {
  MpxKeyValueSlot *empty = NULL;
  for (size_t i = 0; i < MPX_KV_SLOTS; i++) {
    MpxKeyValueSlot *slot = kv->slots + i;
    if (!strcmp(slot->key, key))
      return slot;
    if (!slot->key[0])
      empty = slot;
  }
  return create ? empty : NULL;
}

enum { PATH_CAP = sizeof(((MpxKeyValueStorage *)0)->dir) + MPX_KV_KEY_MAX + 5 };
static void file_path(char out[PATH_CAP], const MpxKeyValueStorage *kv,
                      const char *key, const char *end) {
  snprintf(out, PATH_CAP, "%s/%s%s", kv->dir, key, end);
}

/* A PS3 and a Switch do not put one file in the place of another. The one before
 * steps aside there, and kv_read finds it if the power goes in between. */
static bool put_in_place(const char *tmp, const char *path, const char *old) {
  if (!rename(tmp, path))
    return true;
  FILE *there = fopen(path, "rb");
  if (!there) /* Then old may be all there is. */
    return false;
  fclose(there);
  remove(old);
  if (rename(path, old))
    return false;
  if (rename(tmp, path)) {
    (void)rename(old, path);
    return false;
  }
  remove(old);
  return true;
}

static MpxStatus kv_read(void *ctx, const char *key, uint8_t *out, size_t cap,
                         size_t *len) {
  MpxKeyValueStorage *kv = ctx;
  if (!kv || !valid_key(key) || !out || !len)
    return MPX_ERR_INVALID_ARG;
  *len = 0;
  if (kv->dir[0]) {
    char path[PATH_CAP];
    file_path(path, kv, key, "");
    FILE *f = fopen(path, "rb");
    if (!f && errno == ENOENT) {
      file_path(path, kv, key, ".old");
      f = fopen(path, "rb");
    }
    if (!f)
      return errno == ENOENT ? MPX_ERR_NOT_FOUND : MPX_ERR_IO;
    size_t n = fread(out, 1, cap, f);
    bool overflow = fgetc(f) != EOF;
    bool failed = ferror(f) != 0;
    if (fclose(f) || failed)
      return MPX_ERR_IO;
    if (overflow)
      return MPX_ERR_BUFFER_TOO_SMALL;
    *len = n;
  } else {
    MpxKeyValueSlot *slot = find_slot(kv, key, false);
    if (!slot)
      return MPX_ERR_NOT_FOUND;
    if (slot->len > cap)
      return MPX_ERR_BUFFER_TOO_SMALL;
    memcpy(out, slot->data, slot->len);
    *len = slot->len;
  }
  return MPX_OK;
}

static MpxStatus kv_write(void *ctx, const char *key, const uint8_t *data,
                          size_t len) {
  MpxKeyValueStorage *kv = ctx;
  if (!kv || !valid_key(key) || (!data && len))
    return MPX_ERR_INVALID_ARG;
  if (kv->dir[0]) {
    char path[PATH_CAP], tmp[PATH_CAP], old[PATH_CAP];
    file_path(path, kv, key, "");
    file_path(tmp, kv, key, ".tmp");
    file_path(old, kv, key, ".old");
    FILE *f = fopen(tmp, "wb");
    if (!f)
      return MPX_ERR_IO;
    bool failed = len && fwrite(data, 1, len, f) != len;
    if (fclose(f) || failed || !put_in_place(tmp, path, old)) {
      remove(tmp);
      return MPX_ERR_IO;
    }
  } else {
    if (len > MPX_KV_VALUE_MAX)
      return MPX_ERR_CAPACITY;
    MpxKeyValueSlot *slot = find_slot(kv, key, true);
    if (!slot)
      return MPX_ERR_CAPACITY;
    memcpy(slot->key, key, strlen(key) + 1);
    if (len)
      memcpy(slot->data, data, len);
    slot->len = len;
  }
  return MPX_OK;
}

static MpxStatus kv_delete(void *ctx, const char *key) {
  MpxKeyValueStorage *kv = ctx;
  if (!kv || !valid_key(key))
    return MPX_ERR_INVALID_ARG;
  if (kv->dir[0]) {
    char path[PATH_CAP];
    file_path(path, kv, key, ".old");
    const bool had = remove(path) == 0;
    if (!had && errno != ENOENT)
      return MPX_ERR_IO;
    file_path(path, kv, key, "");
    if (remove(path))
      return errno != ENOENT ? MPX_ERR_IO : had ? MPX_OK : MPX_ERR_NOT_FOUND;
  } else {
    MpxKeyValueSlot *slot = find_slot(kv, key, false);
    if (!slot)
      return MPX_ERR_NOT_FOUND;
    memset(slot, 0, sizeof(*slot));
  }
  return MPX_OK;
}

MpxStatus mpx_kv_storage_init_ram(MpxKeyValueStorage *kv, MpxStorageHal *out) {
  if (!kv || !out)
    return MPX_ERR_INVALID_ARG;
  memset(kv, 0, sizeof(*kv));
  *out = (MpxStorageHal){kv, kv_read, kv_write, kv_delete, false, NULL};
  return MPX_OK;
}

MpxStatus mpx_kv_storage_init_posix(MpxKeyValueStorage *kv, const char *dir,
                                    MpxStorageHal *out) {
  if (!dir || !*dir)
    return MPX_ERR_INVALID_ARG;
  if (strlen(dir) >= sizeof(kv->dir))
    return MPX_ERR_BUFFER_TOO_SMALL;
  MpxStatus st = mpx_kv_storage_init_ram(kv, out);
  if (st == MPX_OK) {
    memcpy(kv->dir, dir, strlen(dir) + 1);
    out->roomy = true;
  }
  return st;
}
