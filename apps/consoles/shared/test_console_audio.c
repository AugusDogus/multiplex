/* Plays sound for minutes through each console's way of taking it, with a clock
 * that is a little off, at the rates Watch Together nudges a player to and at
 * the speeds a viewer can choose, and counts what is silent. Run
 * test-console-audio.sh. */
#include "mpx_console_audio.h"
#include "mpx_stretch.h"

#include <assert.h>
#include <stdio.h>

typedef struct Taker {
  const char *console;
  uint32_t chunk;   /* frames asked for at once */
  uint32_t buffers; /* 0: a thread takes one whenever one was played. Else the
                     * interface refills this many, once a frame. */
} Taker;

static const Taker takers[] = {
    {"PS2", 512u, 0u},      {"PS3", 256u, 0u},   {"PS4, PS5", 256u, 0u},
    {"Switch", 2048u, 4u},  {"Xbox", 1024u, 8u}, {"Xbox 360", 2048u, 3u},
    {"Xbox One", 1024u, 8u}};

/* Frames of the interface come every 16 ms. Every tenth one is late, and every
 * two seconds, as a piece of video arrives, none comes for 64 ms. */
static uint64_t silent_frames(const Taker *t, uint32_t hardware_hz,
                              uint32_t rate_milli, int32_t speed_milli,
                              uint32_t minutes) {
  static MpxPcmRingAudio ring;
  static int16_t in[MPX_PCM_RING_FRAMES * 2], out[4096 * 2];
  static uint32_t held[16]; /* sound in each buffer the hardware has */
  static MpxStretch stretch;
  MpxAudioHal hal;
  assert(mpx_pcm_ring_init(&ring, &hal) == MPX_OK &&
         hal.open_pcm(hal.ctx, 48000u, 2u) == MPX_OK);
  for (size_t i = 0u; i < MPX_PCM_RING_FRAMES * 2u; ++i)
    in[i] = 1000;
  mpx_stretch_reset(&stretch);
  uint64_t submitted = 0u, taken = 0u, silent = 0u;
  uint32_t queued = 0u, first = 0u;
  uint64_t played = 0u;
  for (uint64_t us = 0u; us < UINT64_C(60000000) * minutes; us += 1000u) {
    const bool frame = us % 16000u == 0u && us / 16000u % 10u != 0u &&
                       us % 2000000u >= 64000u;
    const uint64_t now = us * hardware_hz / 1000000u;
    const bool settled = us > 2000000u;
    if (frame) {
      /* As mpx_player.c hands it over: the title's sound, 5 ms at a time. */
      const uint64_t due = us * 48u / 1000u * rate_milli / 1000u *
                           (uint32_t)speed_milli / 1000u;
      while (submitted < due) {
        const size_t n = due - submitted < MPX_STRETCH_PUSH
                             ? (size_t)(due - submitted)
                             : MPX_STRETCH_PUSH;
        const int16_t *heard = NULL;
        const size_t out_n =
            mpx_stretch_push(&stretch, speed_milli, in, n, &heard);
        assert(out_n == 0u ||
               hal.submit_pcm16(hal.ctx, heard, out_n) == MPX_OK);
        submitted += n;
      }
    }
    if (t->buffers == 0u) {
      if (taken + t->chunk <= now) {
        const size_t sound = mpx_audio_next_grain(&ring, out, t->chunk);
        taken += t->chunk;
        silent += settled ? t->chunk - sound : 0u;
      }
      continue;
    }
    while (queued > 0u && played + t->chunk <= now) {
      silent += settled ? t->chunk - held[first] : 0u;
      first = (first + 1u) % t->buffers;
      played += t->chunk;
      --queued;
    }
    if (queued == 0u && played < now) { /* It ran out. */
      silent += settled ? now - played : 0u;
      played = now;
    }
    while (frame && queued < t->buffers) {
      const size_t sound = mpx_audio_next_grain(&ring, out, t->chunk);
      if (sound == 0u && queued == 0u)
        break; /* None of them starts with silence. */
      held[(first + queued++) % t->buffers] = (uint32_t)sound;
    }
  }
  return silent + ring.frames_dropped;
}

int main(void) {
  static const struct {
    const char *what;
    uint32_t hz, rate_milli;
    int32_t speed_milli;
  } cases[] = {{"exact clock", 48000u, 1000u, 1000},
               {"clock 0.6% fast", 48288u, 1000u, 1000},
               {"clock 0.6% slow", 47712u, 1000u, 1000},
               {"room 3% ahead", 48000u, 970u, 1000},
               {"room 3% behind", 48000u, 1030u, 1000},
               {"speed 0.5x", 48000u, 1000u, 500},
               {"speed 2x", 48000u, 1000u, 2000},
               {"2x, 3% behind", 48000u, 1030u, 2000}};
  uint64_t all = 0u;
  printf("silent or lost, in ms per minute\n%-10s", "");
  for (size_t c = 0u; c < sizeof(cases) / sizeof(cases[0]); ++c)
    printf(" %15s", cases[c].what);
  puts("");
  for (size_t i = 0u; i < sizeof(takers) / sizeof(takers[0]); ++i) {
    printf("%-10s", takers[i].console);
    for (size_t c = 0u; c < sizeof(cases) / sizeof(cases[0]); ++c) {
      const uint64_t n =
          silent_frames(&takers[i], cases[c].hz, cases[c].rate_milli,
                        cases[c].speed_milli, 3u);
      printf(" %15llu", (unsigned long long)(n / 48u / 3u));
      all += n;
    }
    puts("");
  }
  (void)fflush(stdout);
  assert(all == 0u);
  puts("console audio: PASS");
  return 0;
}
