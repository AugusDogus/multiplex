#ifndef MPX_DREAMCAST_VMU_H
#define MPX_DREAMCAST_VMU_H

/*
 * Credential storage backed by one VMU file, MULTIPLEX, holding every key. The
 * RAM copy is authoritative while the console runs; without a memory card it is
 * all there is.
 */

#include "mpx_console_io.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Every slot at its largest, plus the header. */
enum {
  MPX_DC_VMU_BYTES = 5 + MPX_KV_SLOTS * (3 + MPX_KV_KEY_MAX + MPX_KV_VALUE_MAX)
};

/* The last server signed in to, so the next boot can load its token. */
#define MPX_DC_LAST_SERVER_KEY "last_server"

typedef struct MpxDcVmuStorage {
  MpxKeyValueStorage ram;
  MpxStorageHal ram_hal;
  bool saved; /* a card holds this data, so forgetting it must reach a card */
} MpxDcVmuStorage;

/* Loads the file from the first card that has a valid one. A missing or damaged
 * file starts empty. */
MpxStatus mpx_dc_vmu_storage_init(MpxDcVmuStorage *s, MpxStorageHal *out);

/* File payload: "MPX1", slot count, then key and value of each used slot. */
size_t mpx_dc_vmu_encode(const MpxKeyValueStorage *kv,
                         uint8_t out[MPX_DC_VMU_BYTES]);
/* Leaves kv empty unless the whole payload is valid. */
MpxStatus mpx_dc_vmu_decode(MpxKeyValueStorage *kv, const uint8_t *data,
                            size_t len);

#ifdef __cplusplus
}
#endif

#endif /* MPX_DREAMCAST_VMU_H */
