#ifndef MPX_RUNNER_PLACES_H
#define MPX_RUNNER_PLACES_H

/* Where a title stopped while its server could not be told. Part of
 * ../console_app.h. */

#include "connect.h"

static inline uint64_t mpx_console_owner(const MpxConsoleAppState *s) {
  return mpx_place_owner(s->plex.machine_id, s->app.profile_name);
}

/* The server did not take what it was told, and may another time. */
static inline bool mpx_console_untold(const MpxConsoleAppState *s,
                                      MpxStatus st) {
  return st == MPX_ERR_IO || st == MPX_ERR_TIMEOUT || st == MPX_ERR_INCOMPLETE ||
         st == MPX_ERR_CANCELLED || st == MPX_ERR_UNAUTHORIZED ||
         (st == MPX_ERR_PROTOCOL && s->plex.last_status >= 500u);
}

/* Until the server can be told. The place on screen is right already. */
static inline void mpx_console_keep_place(MpxConsoleAppState *s, uint64_t at_ms,
                                          bool finished) {
  const uint32_t unix_s = mpx_app_unix_s(&s->app);
  /* While the picture stood still, somebody may have gone on elsewhere. */
  const uint64_t still_ms =
      s->stall_end_ms != 0u && s->now_ms + MPX_CONSOLE_STALL_MAX_MS > s->stall_end_ms
          ? s->now_ms + MPX_CONSOLE_STALL_MAX_MS - s->stall_end_ms
          : 0u;
  if (at_ms > UINT32_MAX || s->playing_dur_ms > UINT32_MAX) {
    return;
  }
  MpxPlace place = {.owner = mpx_console_owner(s),
                    .at_ms = (uint32_t)at_ms,
                    .of_ms = (uint32_t)s->playing_dur_ms,
                    .left_s = unix_s > still_ms / 1000u
                                  ? unix_s - (uint32_t)(still_ms / 1000u)
                                  : 0u,
                    .finished = finished};
  snprintf(place.key, sizeof(place.key), "%.*s", (int)sizeof(place.key) - 1,
           s->playing_key);
  mpx_places_keep(&s->places, &place);
  s->places_changed = true;
  printf("MPX_PLACES kept=%u\n", (unsigned)s->places.count);
}

/* The server has a later place of this title now. */
static inline void mpx_console_forget_place(MpxConsoleAppState *s,
                                            const char *key) {
  s->places_changed |= mpx_places_forget(&s->places, mpx_console_owner(s), key);
}

/* What the pages show of a title, without asking for it. */
static inline void mpx_console_show_place(MpxConsoleAppState *s, const char *key,
                                          uint64_t at_ms, bool finished,
                                          bool music) {
  if (!finished) {
    mpx_app_apply_progress(&s->app, key, at_ms);
  } else {
    /* Nothing marks a track as played. */
    mpx_app_apply_history(&s->app, key,
                          music ? MPX_HISTORY_UNWATCHED : MPX_HISTORY_WATCHED);
  }
}

/* A film is on screen and moves, which writing to a memory card would show. */
static inline bool mpx_console_film_moves(const MpxApp *app) {
  return app->screen == MPX_SCREEN_PLAYER && !app->player_paused &&
         !app->player_waiting && !app->player_reopen &&
         app->player_failed == MPX_FAILURE_NONE;
}

static inline void mpx_console_read_places(MpxConsoleAppState *s) {
  const MpxStorageHal *storage = &s->hal->storage;
  char text[MPX_KV_VALUE_MAX + 1];
  size_t len = 0u;
  if (storage->read_blob != NULL &&
      storage->read_blob(storage->ctx, MPX_KV_PLACES_KEY, (uint8_t *)text,
                         sizeof(text) - 1u, &len) == MPX_OK) {
    text[len] = '\0';
    mpx_places_read(&s->places, text);
  }
}

/* Only when a title stopped untold, or was told of since: never because time
 * passed. A failed write is not retried. The places last until the console is
 * switched off then. */
static inline void mpx_console_remember_places(MpxConsoleAppState *s) {
  const MpxStorageHal *storage = &s->hal->storage;
  if (!s->places_changed || mpx_console_film_moves(&s->app) ||
      storage->write_blob == NULL || storage->delete_blob == NULL) {
    return;
  }
  s->places_changed = false;
  char text[MPX_PLACES_TEXT];
  const size_t len = mpx_places_write(&s->places, text);
  const MpxStatus st =
      len == 0u ? storage->delete_blob(storage->ctx, MPX_KV_PLACES_KEY)
                : storage->write_blob(storage->ctx, MPX_KV_PLACES_KEY,
                                      (const uint8_t *)text, len);
  printf("MPX_PLACES save=%d count=%u\n", (int)st, (unsigned)s->places.count);
}

#endif
