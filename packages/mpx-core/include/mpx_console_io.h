#ifndef MPX_CONSOLE_IO_H
#define MPX_CONSOLE_IO_H
#include "mpx_hal.h"
#ifdef __cplusplus
#include <atomic>
typedef std::atomic<unsigned> MpxAtomicUInt;
extern "C" {
#else
#include <stdatomic.h>
typedef atomic_uint MpxAtomicUInt;
#endif

enum {
  /* 341 ms at 48 kHz. mpx_pcm_ring_play aims for 128 ms. The rest is for what
   * comes at once after a slow picture, and for a player that is nudged. */
  MPX_PCM_RING_FRAMES = 16384,
  /* The seven below, and two for each of three servers. */
  MPX_KV_SLOTS = 13,
  MPX_KV_KEY_MAX = 48,
  MPX_KV_VALUE_MAX = 1024
};

/* The URL of the server used last, so the next boot can load its token. */
#define MPX_KV_LAST_SERVER_KEY "last_server"
/* What titles start with (mpx_settings.h). Signing out keeps it. */
#define MPX_KV_SETTINGS_KEY "playback"
/* Where titles stopped that the server does not know of yet (mpx_places.h). */
#define MPX_KV_PLACES_KEY "places"
/* What was searched for, and the menu (mpx_recall.h). */
#define MPX_KV_RECENTS_KEY "recents"
#define MPX_KV_MENU_KEY "menu"
/* The top of Home, a shelf under each. */
#define MPX_KV_HOME_KEY "home"
#define MPX_KV_HOME_NEXT_KEY "home_next"
typedef struct MpxPcmRingAudio {
  uint32_t sample_rate_hz;
  uint8_t channels;
  MpxAtomicUInt volume_milli, read_pos, write_pos;
  uint64_t frames_submitted, frames_dropped;
  /* Of mpx_pcm_ring_play: where it is between two frames, what the hardware asks
   * for at once, how full the queue has been, and how often it ran dry. */
  uint32_t phase_q16, chunk, times_dry, dry_at_open;
  int32_t fill_q4;
  bool flowing;
  MpxAtomicUInt ending;        /* drain was asked: nothing more comes. */
  MpxAtomicUInt silent_chunks; /* In a row. */
  uint64_t frames_cut;         /* Still waiting when it was closed, in all. */
  bool open;
  int16_t samples[MPX_PCM_RING_FRAMES * 2];
} MpxPcmRingAudio;

/* Single producer and single DMA consumer. Stop DMA before open/close.
 * On overflow the newest excess frames are dropped and counted. */
MpxStatus mpx_pcm_ring_init(MpxPcmRingAudio *ctx, MpxAudioHal *out_audio);
size_t mpx_pcm_ring_pop(MpxPcmRingAudio *ctx, int16_t *samples,
                        size_t max_frames);
/* Always fills samples, for hardware that keeps its own time. A sound chip is
 * never exactly at 48 kHz (a GameCube's runs at 48,043), so the queue would
 * slowly run dry, or over. This plays a little faster or slower, as much as it
 * takes to keep it level. Once dry it waits for some sound to gather, since a
 * gap in every buffer would crackle, and skips what is late by then. Returns the frames that are sound. */
size_t mpx_pcm_ring_play(MpxPcmRingAudio *ctx, int16_t *samples, size_t frames);
/* How long after it was submitted a sound leaves the queue, on average. */
uint32_t mpx_pcm_ring_delay_ms(const MpxPcmRingAudio *ctx);

typedef struct MpxKeyValueSlot {
  char key[MPX_KV_KEY_MAX];
  uint8_t data[MPX_KV_VALUE_MAX];
  size_t len;
} MpxKeyValueSlot;
typedef struct MpxKeyValueStorage {
  char dir[256];
  MpxKeyValueSlot slots[MPX_KV_SLOTS];
} MpxKeyValueStorage;

MpxStatus mpx_kv_storage_init_ram(MpxKeyValueStorage *ctx,
                                  MpxStorageHal *out_storage);
/* Caller supplies an existing private directory, with one writer per key. */
MpxStatus mpx_kv_storage_init_posix(MpxKeyValueStorage *ctx,
                                    const char *dir_path,
                                    MpxStorageHal *out_storage);
#ifdef __cplusplus
}
#endif
#endif
