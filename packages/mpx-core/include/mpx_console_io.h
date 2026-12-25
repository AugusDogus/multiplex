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
  MPX_PCM_RING_FRAMES = 8192,
  MPX_KV_SLOTS = 8,
  MPX_KV_KEY_MAX = 48,
  MPX_KV_VALUE_MAX = 1024
};

/* The URL of the server used last, so the next boot can load its token. */
#define MPX_KV_LAST_SERVER_KEY "last_server"
typedef struct MpxPcmRingAudio {
  uint32_t sample_rate_hz;
  uint8_t channels;
  MpxAtomicUInt volume_milli, read_pos, write_pos;
  uint64_t frames_submitted, frames_dropped;
  bool open;
  int16_t samples[MPX_PCM_RING_FRAMES * 2];
} MpxPcmRingAudio;

/* Single producer and single DMA consumer. Stop DMA before open/close.
 * On overflow the newest excess frames are dropped and counted. */
MpxStatus mpx_pcm_ring_init(MpxPcmRingAudio *ctx, MpxAudioHal *out_audio);
size_t mpx_pcm_ring_pop(MpxPcmRingAudio *ctx, int16_t *samples,
                        size_t max_frames);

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
