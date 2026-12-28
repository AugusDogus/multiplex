#ifndef MPX_CONSOLE_LOG_H
#define MPX_CONSOLE_LOG_H

/*
 * What a viewer sees and hears, for the serial log and the smoke tests, on the
 * consoles that share the Dreamcast's decoder. Include after console_app.h.
 *
 *   MPX_SCREEN id=<MpxScreen> link=<MpxConsoleLink>   when the page changes
 *   MPX_START ms=<n>       from opening the player to its first picture
 *   MPX_PLAY pos=<ms> decoded= shown= heard= ...      every second of playback
 *
 * shown counts pictures, heard the samples that were not silence when the sound
 * hardware took them, and gap_ms is the longest wait for a new frame of the
 * interface in that second. late_ms is how long after its time the last picture
 * came, and queued_ms how much sound still waits for the hardware. dry counts
 * how often that ran out, and overrun the ms of sound that found it full. cut
 * is the ms of sound that was thrown away when a song or a film was closed. tls
 * counts connections to the server, and whole_tls those that could not pick up
 * an earlier session.
 */
#include "../dreamcast/dreamcast_media.h"

/* mpx_tls_mbedtls.h, whose build options main.c need not know. */
void mpx_tls_mbedtls_counts(uint32_t *connections, uint32_t *whole);

enum { MPX_CONSOLE_LOG_MS = 1000 };

typedef struct MpxConsoleLog {
  const MpxConsoleAppState *app;
  const MpxDcMedia *media;
  const MpxPcmRingAudio *sound;
  MpxStatus (*end_frame)(void *ctx);
  uint64_t (*now_us)(void);
  uint64_t frame_us, gap_us, opened_us;
  uint64_t next_ms;
  uint32_t frames;
  int screen;
  bool opening;
} MpxConsoleLog;

static MpxConsoleLog mpx_console_log_state;

/* Frames are also drawn while a request waits, so the display is what counts. */
static MpxStatus mpx_console_log_end_frame(void *ctx) {
  MpxConsoleLog *l = &mpx_console_log_state;
  MpxStatus st = l->end_frame(ctx);
  const uint64_t now = l->now_us(), gap = now - l->frame_us;
  if (l->frame_us != 0u && gap > l->gap_us)
    l->gap_us = gap;
  l->frame_us = now;
  l->frames++;
  if ((int)l->app->app.screen != l->screen) {
    l->screen = (int)l->app->app.screen;
    printf("MPX_SCREEN id=%d link=%d\n", l->screen, (int)l->app->link);
    l->opening = l->app->app.screen == MPX_SCREEN_PLAYER;
    l->opened_us = now;
  }
  if (l->opening && !l->app->app.player_waiting &&
      l->media->stats.video_shown > 0u) {
    l->opening = false;
    printf("MPX_START ms=%lu\n", (unsigned long)((now - l->opened_us) / 1000u));
  }
  return st;
}

static inline void mpx_console_log_init(MpxPlatformHal *hal,
                                        const MpxConsoleAppState *app,
                                        const MpxDcMedia *media,
                                        const MpxPcmRingAudio *sound,
                                        uint64_t (*now_us)(void)) {
  mpx_console_log_state = (MpxConsoleLog){
      .app = app,
      .media = media,
      .sound = sound,
      .end_frame = hal->gfx.end_frame,
      .now_us = now_us,
      .screen = -1};
  hal->gfx.end_frame = mpx_console_log_end_frame;
}

/* Call once per frame. True once a second while something plays. */
static inline bool mpx_console_log(uint32_t heard) {
  MpxConsoleLog *l = &mpx_console_log_state;
  const MpxConsoleAppState *s = l->app;
  const MpxDcMediaStats *m = &l->media->stats;
  if (s->playing_key[0] == '\0' || s->now_ms < l->next_ms)
    return false;
  l->next_ms = s->now_ms + MPX_CONSOLE_LOG_MS;
  uint32_t connections = 0u, whole = 0u;
#if defined(MPX_ENABLE_TLS) || defined(MPX_DC_TLS)
  mpx_tls_mbedtls_counts(&connections, &whole);
#endif
  const unsigned queued =
      atomic_load_explicit(&l->sound->write_pos, memory_order_relaxed) -
      atomic_load_explicit(&l->sound->read_pos, memory_order_relaxed);
  printf("MPX_PLAY pos=%lu decoded=%lu shown=%lu heard=%lu frames=%lu "
         "gap_ms=%lu video_ms=%lu errors=%lu dropped=%lu underruns=%lu "
         "behind_ms=%lu late_ms=%ld queued_ms=%lu dry=%lu overrun=%lu cut=%lu "
         "tls=%lu whole_tls=%lu\n",
         (unsigned long)s->player->position_ms, (unsigned long)m->video_decoded,
         (unsigned long)m->video_shown, (unsigned long)heard,
         (unsigned long)l->frames, (unsigned long)(l->gap_us / 1000u),
         (unsigned long)(m->video_us / 1000u),
         (unsigned long)(m->video_errors + m->audio_errors),
         (unsigned long)(l->media->video_fifo.dropped_units +
                         l->media->audio_fifo.dropped_units),
         (unsigned long)m->pcm_underruns, (unsigned long)s->app.live_behind_ms,
         (long)m->late_ms, (unsigned long)(queued / 48u),
         (unsigned long)l->sound->times_dry,
         (unsigned long)(l->sound->frames_dropped / 48u),
         (unsigned long)(l->sound->frames_cut / 48u),
         (unsigned long)connections, (unsigned long)whole);
  l->frames = 0u;
  l->gap_us = 0u;
  return true;
}

#endif
