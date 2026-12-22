#ifndef MPX_DREAMCAST_JITTER_H
#define MPX_DREAMCAST_JITTER_H

/*
 * Continuous health tests for the timing-jitter entropy source, after NIST SP
 * 800-90B section 4.4. Portable, so the host tests can feed it a stuck source.
 */

#include <stdbool.h>
#include <stdint.h>

enum {
  /* Samples behind each 256-bit seed: 8 for every bit claimed. */
  MPX_DC_JITTER_SAMPLES = 2048,
  /* At 1/8 bit per sample both cutoffs give a 2^-20 false alarm rate. */
  MPX_DC_JITTER_REPEATS = 161,
  MPX_DC_JITTER_WINDOW = 512,
  MPX_DC_JITTER_MATCHES = 501
};

typedef struct MpxDcJitter {
  uint32_t count, last, repeats;
  uint32_t reference, matches;
} MpxDcJitter;

/* Adds one raw sample to a zeroed state. False means the source looks stuck
 * and nothing gathered so far may be used. */
static inline bool mpx_dc_jitter_add(MpxDcJitter *j, uint32_t sample) {
  j->repeats = j->count > 0u && sample == j->last ? j->repeats + 1u : 1u;
  j->last = sample;
  if (j->count % MPX_DC_JITTER_WINDOW == 0u) {
    j->reference = sample;
    j->matches = 0u;
  }
  j->matches += sample == j->reference;
  j->count++;
  return j->repeats < MPX_DC_JITTER_REPEATS &&
         j->matches < MPX_DC_JITTER_MATCHES;
}

#endif /* MPX_DREAMCAST_JITTER_H */
