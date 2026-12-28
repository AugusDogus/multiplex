#include "mpx_stretch.h"

#include <string.h>

enum {
  PIECE = MPX_STRETCH_PIECE,
  FADE = MPX_STRETCH_FADE,
  SEEK = MPX_STRETCH_SEEK,
  SPAN = MPX_STRETCH_SPAN,
  COARSE = 8 /* Frames between two looks of the first search. */
};

void mpx_stretch_reset(MpxStretch *s) {
  memset(s->in, 0, sizeof(s->in));
  s->end = SPAN;
  s->fresh = 0u;
  s->owed = 0;
  s->on = s->tailed = false;
}

/* Eight frames as one sample of 13 bits, so that a sum over a fade fits 32. */
static void thin(const int16_t *pcm, int16_t *out, size_t samples) {
  for (size_t i = 0u; i < samples; ++i, pcm += COARSE * 2) {
    int32_t sum = 0;
    for (size_t k = 0u; k < COARSE * 2u; ++k)
      sum += pcm[k];
    out[i] = (int16_t)(sum / 128);
  }
}

/* How much the sound goes on like the tail, whatever its loudness. */
static float likeness(float same, float power) {
  return same <= 0.0f ? 0.0f : same * (same / (power + 1.0f));
}

/* The same at every fourth frame, for the last few frames of the search. */
static float likeness_at(const MpxStretch *s, const int16_t *at) {
  int32_t same = 0, power = 0;
  for (size_t i = 0u; i < FADE * 2u; i += 8u) {
    const int32_t a = (s->tail[i] + s->tail[i + 1u]) / 16;
    const int32_t b = (at[i] + at[i + 1u]) / 16;
    same += a * b;
    power += b * b;
  }
  return likeness((float)same, (float)power);
}

/* Where in the SEEK frames from `from` the sound goes on best. In silence the
 * middle is as good as any. */
static size_t best_start(const MpxStretch *s, const int16_t *from) {
  enum { TAIL = FADE / COARSE, LOOKS = SEEK / COARSE };
  int16_t tail[TAIL], in[LOOKS + TAIL];
  thin(s->tail, tail, TAIL);
  thin(from, in, LOOKS + TAIL);
  int32_t power = 0;
  for (size_t i = 0u; i < TAIL; ++i)
    power += (int32_t)in[i] * in[i];
  size_t best = LOOKS / 2u;
  float top = 0.0f;
  for (size_t at = 0u; at < LOOKS; ++at) {
    int32_t same = 0;
    for (size_t i = 0u; i < TAIL; ++i)
      same += (int32_t)tail[i] * in[at + i];
    const float like = likeness((float)same, (float)power);
    if (like > top) {
      top = like;
      best = at;
    }
    power += (int32_t)in[at + TAIL] * in[at + TAIL] - (int32_t)in[at] * in[at];
  }
  best *= COARSE;
  const size_t first = best < COARSE ? 0u : best - COARSE + 1u;
  const size_t last = best + COARSE > SEEK ? SEEK : best + COARSE - 1u;
  top = likeness_at(s, from + best * 2u);
  for (size_t i = first; i <= last; ++i) {
    const float like = likeness_at(s, from + i * 2u);
    if (like > top) {
      top = like;
      best = i;
    }
  }
  return best;
}

/* Fades from the tail into `from`, and copies the rest. */
static void join(MpxStretch *s, const int16_t *from, size_t frames) {
  for (int32_t i = 0; i < FADE; ++i)
    for (int32_t c = i * 2; c < i * 2 + 2; ++c)
      s->out[c] = (int16_t)((s->tail[c] * (FADE - i) + from[c] * i) / FADE);
  memcpy(s->out + FADE * 2, from + FADE * 2,
         (frames - FADE) * 2u * sizeof(*from));
  s->owed -= (int64_t)frames * 1000;
}

size_t mpx_stretch_push(MpxStretch *s, int32_t rate_milli, const int16_t *pcm,
                        size_t frames, const int16_t **out) {
  if (frames > MPX_STRETCH_PUSH)
    frames = MPX_STRETCH_PUSH;
  if (s->end + frames > MPX_STRETCH_KEEP) {
    memmove(s->in, s->in + (s->end - SPAN) * 2u, SPAN * 2u * sizeof(*s->in));
    s->end = SPAN;
  }
  memcpy(s->in + s->end * 2u, pcm, frames * 2u * sizeof(*pcm));
  s->end += frames;
  *out = pcm;
  if (!s->on && rate_milli == 1000)
    return frames;
  if (!s->on) {
    s->on = true;
    s->tailed = false;
    s->fresh = 0u;
  }
  *out = s->out;
  s->fresh += frames;
  s->owed += (int64_t)frames * 1000 * 1000 / rate_milli;
  if (!s->tailed) {
    /* What follows the untouched sound is what came right after it. */
    if (s->fresh < FADE)
      return 0u;
    memcpy(s->tail, s->in + (s->end - s->fresh) * 2u, sizeof(s->tail));
    s->tailed = true;
  }
  if (rate_milli == 1000) {
    /* Back to the untouched sound, once as much is owed as a fade takes. */
    if (s->owed < FADE * 1000)
      return 0u;
    const int16_t *from = s->in + (s->end - FADE - SEEK) * 2u;
    const size_t start = best_start(s, from);
    join(s, from + start * 2u, FADE + SEEK - start);
    s->on = false;
    return FADE + SEEK - start;
  }
  if (s->owed < 0)
    return 0u;
  const int16_t *from = s->in + (s->end - SPAN) * 2u;
  from += best_start(s, from) * 2u;
  join(s, from, PIECE);
  memcpy(s->tail, from + PIECE * 2, sizeof(s->tail));
  return PIECE;
}
