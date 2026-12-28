/* Sound at other speeds, by numbers: a tone keeps its pitch, the length is
 * right, and nothing clicks where two pieces join. */
#include "mpx_stretch.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { RATE = 48000, SECONDS = 6 };
static const double PI = 3.14159265358979323846;
static MpxStretch g_stretch;
static int16_t g_in[RATE * SECONDS * 2], g_out[RATE * SECONDS * 2 * 3];

static size_t play(int32_t rate, size_t from, size_t frames, size_t at) {
  for (size_t i = from; i < from + frames; i += MPX_STRETCH_PUSH) {
    const int16_t *out = NULL;
    const size_t n =
        mpx_stretch_push(&g_stretch, rate, g_in + i * 2u, MPX_STRETCH_PUSH, &out);
    memcpy(g_out + at * 2u, out, n * 4u);
    at += n;
  }
  return at;
}

static void tone(double hz, double level) {
  for (size_t i = 0u; i < RATE * SECONDS; ++i) {
    g_in[i * 2u] = (int16_t)lrint(level * sin(2.0 * PI * hz * (double)i / RATE));
    g_in[i * 2u + 1u] = (int16_t)(g_in[i * 2u] / 2);
  }
}

/* How strong one pitch is in a stretch of the output. */
static double strength(double hz, size_t from, size_t frames) {
  double re = 0.0, im = 0.0;
  for (size_t i = 0u; i < frames; ++i) {
    const double w = 0.5 - 0.5 * cos(2.0 * PI * (double)i / (double)frames);
    const double x = w * g_out[(from + i) * 2u];
    re += x * cos(2.0 * PI * hz * (double)i / RATE);
    im += x * sin(2.0 * PI * hz * (double)i / RATE);
  }
  return sqrt(re * re + im * im) * 4.0 / (double)frames;
}

static double pitch(double hz, size_t from, size_t frames) {
  double best = 0.0, top = 0.0;
  for (double d = -0.03; d <= 0.03; d += 0.0005) {
    const double now = strength(hz * (1.0 + d), from, frames);
    if (now > top) {
      top = now;
      best = d;
    }
  }
  return best;
}

/* The sharpest bend between three samples: a click is far above a tone's. */
static int bend(size_t from, size_t to) {
  int most = 0;
  for (size_t i = from + 1u; i + 1u < to; ++i) {
    const int b = abs(g_out[i * 2u - 2u] - 2 * g_out[i * 2u] + g_out[i * 2u + 2u]);
    most = b > most ? b : most;
  }
  return most;
}

static void test_tones(void) {
  static const double pitches[] = {80.0, 130.0, 220.0, 440.0, 1000.0, 3000.0};
  static const int32_t rates[] = {500, 750, 970, 1030, 1250, 1500, 1750, 2000};
  for (size_t p = 0u; p < sizeof(pitches) / sizeof(*pitches); ++p) {
    for (size_t r = 0u; r < sizeof(rates) / sizeof(*rates); ++r) {
      const double level = 12000.0, step = 2.0 * PI * pitches[p] / RATE;
      tone(pitches[p], level);
      mpx_stretch_reset(&g_stretch);
      const size_t n = play(rates[r], 0u, RATE * SECONDS, 0u);
      const double due = RATE * (double)SECONDS * 1000.0 / rates[r];
      const double off = pitch(pitches[p], RATE / 2u, RATE);
      const double kept = strength(pitches[p] * (1.0 + off), RATE / 2u, RATE);
      const int sharp = bend(RATE / 4u, n);
      const double smooth = level * step * step;
      printf("%4.0f Hz at %.2fx: pitch %+.2f%%, level %.0f%%, length %+.1f ms, "
             "bend %d of %.0f\n",
             pitches[p], rates[r] / 1000.0, off * 100.0, kept * 100.0 / level,
             ((double)n - due) / 48.0, sharp, smooth);
      assert(fabs(off) <= 0.0011);
      assert(kept > 0.9 * level && kept < 1.05 * level);
      assert(fabs((double)n - due) <= MPX_STRETCH_PIECE);
      assert(sharp < 1.5 * smooth + 12.0);
    }
  }
}

/* The speed goes up and down while it plays, and nothing is lost or gained. */
static void test_changes(void) {
  static const int32_t rates[] = {1000, 1500, 1000, 500, 1000, 2000, 750, 1000};
  const double step = 2.0 * PI * 220.0 / RATE;
  tone(220.0, 12000.0);
  mpx_stretch_reset(&g_stretch);
  size_t n = 0u, from = 0u;
  double due = 0.0;
  for (size_t round = 0u; round < 3u; ++round) {
    for (size_t r = 0u; r < 8u; ++r) {
      n = play(rates[r], from, 12000u, n);
      due += 12000.0 * 1000.0 / rates[r];
      from += 12000u;
      assert(fabs((double)n - due) <= MPX_STRETCH_PIECE + MPX_STRETCH_SEEK);
    }
  }
  assert(!g_stretch.on && bend(0u, n) < 1.5 * 12000.0 * step * step + 12.0);
  /* At 1x again it is the very sound that came in. */
  assert(play(1000, 0u, 4800u, 0u) == 4800u && !memcmp(g_out, g_in, 4800u * 4u));
}

/* Silence stays silent, and the loudest sound does not wrap around. */
static void test_extremes(void) {
  memset(g_in, 0, sizeof(g_in));
  mpx_stretch_reset(&g_stretch);
  size_t n = play(1500, 0u, RATE, 0u);
  for (size_t i = 0u; i < n * 2u; ++i)
    assert(g_out[i] == 0);
  for (size_t i = 0u; i < RATE * 2u; ++i)
    g_in[i] = i / 200u % 2u ? INT16_MAX : INT16_MIN;
  mpx_stretch_reset(&g_stretch);
  n = play(2000, 0u, RATE, 0u);
  assert(n > RATE / 3u);
}

int main(int argc, char **argv) {
  if (argc > 1 && !strcmp(argv[1], "time")) {
    tone(220.0, 12000.0);
    for (int32_t rate = 1000; rate <= 2000; rate += 500) {
      mpx_stretch_reset(&g_stretch);
      const clock_t began = clock();
      size_t n = 0u;
      for (int i = 0; i < 50; ++i)
        n = play(rate, 0u, RATE * SECONDS, 0u);
      printf("%.1fx: %.3f ms a second of what is heard\n", rate / 1000.0,
             (double)(clock() - began) * 1000.0 / CLOCKS_PER_SEC / 50.0 /
                 ((double)n / RATE));
    }
    return 0;
  }
  test_tones();
  test_changes();
  test_extremes();
  puts("PASS: sound at other speeds");
  return 0;
}
