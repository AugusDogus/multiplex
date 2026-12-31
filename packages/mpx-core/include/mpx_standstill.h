#ifndef MPX_STANDSTILL_H
#define MPX_STANDSTILL_H

#include "mpx_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A room in which nobody has a picture. Its clock runs on all the same, so that
 * everybody would miss what it passes. The rule is standstill in
 * spec/conformance/README.md. */
enum {
  /* Shorter than this, everybody is only loading after a jump. */
  MPX_STANDS_MS = 5000,
  /* Between two looks at the room, more than this means that somebody moved it. */
  MPX_STANDS_MOVED_MS = 2000
};

typedef struct MpxStandstill {
  bool nobody;
  /* When the last one lost the picture, and where the room was then. */
  uint64_t since_ms, position_ms;
  uint64_t seen_ms, seen_position_ms; /* The room as it was seen last. */
} MpxStandstill;

/* To be called with all that has been heard of the room. nobody: every seat, this
 * one included, has said that it is not ready. The room's place goes no further
 * than end_ms, if that is not 0. */
void mpx_standstill_look(MpxStandstill *still, bool nobody,
                         const MpxSyncState *room, uint64_t end_ms,
                         uint64_t now_ms);
/* Where a client takes the room back to when its own server was gone and its
 * picture is there again. False when somebody may have watched on: it joins them
 * where the room is. */
bool mpx_standstill_back(const MpxStandstill *still, uint64_t now_ms,
                         uint64_t *out_position_ms);

#ifdef __cplusplus
}
#endif
#endif
