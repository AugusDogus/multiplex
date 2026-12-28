#ifndef MPX_STRETCH_H
#define MPX_STRETCH_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Plays 48 kHz stereo sound faster or slower at its own pitch (WSOLA). It puts
 * 20 ms pieces of what came in last after each other. Each begins where it looks
 * most like what would have followed the piece before, and fades in from that.
 * What comes out always lasts as long as what came in takes at that speed, so
 * changing the speed never moves the sound against the picture. */
enum {
  MPX_STRETCH_PUSH = 240,  /* The most frames at a time: 5 ms. */
  MPX_STRETCH_PIECE = 960, /* 20 ms */
  MPX_STRETCH_FADE = 480,  /* 10 ms */
  MPX_STRETCH_SEEK = 720,  /* 15 ms, a whole wave from 67 Hz up */
  MPX_STRETCH_SPAN = MPX_STRETCH_SEEK + MPX_STRETCH_PIECE + MPX_STRETCH_FADE,
  MPX_STRETCH_KEEP = 2 * MPX_STRETCH_SPAN,
  /* How far what is heard trails what came in, beside what a console has
   * waiting: half a piece of sound, and some of the title. */
  MPX_STRETCH_OUT_LAG_MS = MPX_STRETCH_PIECE / 2 / 48,
  MPX_STRETCH_IN_LAG_MS = (MPX_STRETCH_FADE + MPX_STRETCH_SEEK / 2) / 48
};

typedef struct MpxStretch {
  int16_t in[MPX_STRETCH_KEEP * 2]; /* The last SPAN frames before end. */
  int16_t tail[MPX_STRETCH_FADE * 2]; /* What would have followed. */
  int16_t out[(MPX_STRETCH_FADE + MPX_STRETCH_SEEK) * 2];
  size_t end, fresh; /* Frames; fresh ones came since the sound left 1x. */
  int64_t owed;      /* Thousandths of a frame, still to come out. */
  bool on, tailed;
} MpxStretch;

/* Before the first sound and after a jump. */
void mpx_stretch_reset(MpxStretch *s);
/* Takes up to MPX_STRETCH_PUSH frames and points *out at the ones to play next,
 * whose number it returns. They last until the next call. At a rate of 1000 what
 * comes in goes out untouched. */
size_t mpx_stretch_push(MpxStretch *s, int32_t rate_milli, const int16_t *pcm,
                        size_t frames, const int16_t **out);

#ifdef __cplusplus
}
#endif
#endif
