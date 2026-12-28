#ifndef MPX_CONSOLE_AUDIO_H
#define MPX_CONSOLE_AUDIO_H

/*
 * What a console's sound thread plays next. The player queues sound frame by
 * frame, so starting with nothing in hand would make every late frame a click:
 * a lead is collected first, and collected again after running dry. What came
 * in beyond the lead by then is late, and would leave the ring too full for
 * the next burst, so it is skipped. Draw the picture for
 * mpx_player_heard_ms() with MPX_AUDIO_LEAD_MS, to stay with the sound.
 */

#include "mpx_console_io.h"

#include <string.h>

enum {
  MPX_AUDIO_LEAD_FRAMES = 4096, /* half of the ring */
  MPX_AUDIO_LEAD_MS = MPX_AUDIO_LEAD_FRAMES / 48
};

/* Fills `frames` stereo frames from the ring, or with silence while the lead
 * is collected. The caller keeps the ring from being opened or closed
 * meanwhile, and keeps *started between calls, false at first. */
static inline void mpx_audio_next_grain(MpxPcmRingAudio *ring, int16_t *stereo,
                                        size_t frames, bool *started) {
  memset(stereo, 0, frames * 2u * sizeof(*stereo));
  unsigned written =
      atomic_load_explicit(&ring->write_pos, memory_order_acquire);
  unsigned queued =
      written - atomic_load_explicit(&ring->read_pos, memory_order_relaxed);
  if (!ring->open || queued < frames) {
    *started = false;
  } else if (!*started && queued >= MPX_AUDIO_LEAD_FRAMES) {
    *started = true;
    atomic_store_explicit(&ring->read_pos, written - MPX_AUDIO_LEAD_FRAMES,
                          memory_order_release);
  }
  if (!*started) {
    return;
  }
  (void)mpx_pcm_ring_pop(ring, stereo, frames);
  for (size_t i = frames; ring->channels == 1u && i > 0u; --i) {
    stereo[i * 2u - 1u] = stereo[i * 2u - 2u] = stereo[i - 1u];
  }
}

#endif /* MPX_CONSOLE_AUDIO_H */
