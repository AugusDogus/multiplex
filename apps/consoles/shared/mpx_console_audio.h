#ifndef MPX_CONSOLE_AUDIO_H
#define MPX_CONSOLE_AUDIO_H

/*
 * What a console plays next, whether a thread asks each time a piece was played
 * or the interface refills several buffers once a frame. Sound chips keep their
 * own time, and Watch Together nudges the player's, so mpx_pcm_ring_play goes a
 * little faster or slower to keep the queue level. Set
 * MpxMediaPlayer.stretches_sound with it. Draw the picture for
 * mpx_player_heard_ms() with mpx_audio_lead_ms(), to stay with the sound.
 */

#include "mpx_console_io.h"

/* Fills `frames` stereo frames, with silence where there is no sound yet.
 * Returns how many are sound. The caller keeps the ring from being opened or
 * closed meanwhile. */
static inline size_t mpx_audio_next_grain(MpxPcmRingAudio *ring,
                                          int16_t *stereo, size_t frames) {
  const size_t sound = mpx_pcm_ring_play(ring, stereo, frames);
  for (size_t i = frames; ring->channels == 1u && i > 0u; --i) {
    stereo[i * 2u - 1u] = stereo[i * 2u - 2u] = stereo[i - 1u];
  }
  return sound;
}

/* How long after it was submitted a sound is heard. queued_ms is what the
 * hardware holds after it left the ring. */
static inline uint32_t mpx_audio_lead_ms(const MpxPcmRingAudio *ring,
                                         uint32_t queued_ms) {
  return mpx_pcm_ring_delay_ms(ring) + queued_ms;
}

#endif /* MPX_CONSOLE_AUDIO_H */
