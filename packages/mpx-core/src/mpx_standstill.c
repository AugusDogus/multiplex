#include "mpx_standstill.h"

static uint64_t up_to(uint64_t position_ms, uint64_t end_ms) {
  return end_ms != 0u && position_ms > end_ms ? end_ms : position_ms;
}

void mpx_standstill_look(MpxStandstill *still, bool nobody,
                         const MpxSyncState *room, uint64_t end_ms,
                         uint64_t now_ms) {
  /* A paused room waits by itself. */
  if (!nobody || room->paused) {
    *still = (MpxStandstill){0};
    return;
  }
  const uint64_t at =
      up_to(mpx_sync_projected_position_ms(room, now_ms), end_ms);
  const uint64_t passed =
      now_ms > still->seen_ms ? now_ms - still->seen_ms : 0u;
  const uint64_t due = up_to(still->seen_position_ms + passed, end_ms);
  const uint64_t off = at > due ? at - due : due - at;
  if (!still->nobody || off > MPX_STANDS_MOVED_MS)
    *still = (MpxStandstill){
        .nobody = true, .since_ms = now_ms, .position_ms = at};
  still->seen_ms = now_ms;
  still->seen_position_ms = at;
}

bool mpx_standstill_back(const MpxStandstill *still, uint64_t now_ms,
                         uint64_t *out_position_ms) {
  if (!still->nobody || now_ms < still->since_ms ||
      now_ms - still->since_ms < MPX_STANDS_MS)
    return false;
  *out_position_ms = still->position_ms;
  return true;
}
