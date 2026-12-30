#ifndef MPX_RUNNER_AWAY_H
#define MPX_RUNNER_AWAY_H

/* A server that went away while someone is signed in to it, and what waits for it
 * to come back. Part of ../console_app.h. */

#include "browse.h"

/* It answers again: what it could not send meanwhile is asked for anew. */
static inline void mpx_console_server_back(MpxConsoleAppState *s) {
  MpxApp *app = &s->app;
  printf("MPX_PLEX server_back=1\n");
  s->server_gone = false;
  s->next_place_ms = 0u;
  s->again_tries = 0u;
  s->loader.retry_ms = 0u;
  app->home_stale = true;
  app->home_refresh_ms = 0u;
  for (size_t i = 0u; i < mpx_app_art_slots(app->tier); ++i) {
    if (!app->art[i].ready) {
      app->art[i].hash = 0u;
    }
  }
}

/* A server that seems to be away is asked whether it is, and then again until it
 * answers. One that is well is never asked. What plays finds out by itself. */
static inline void mpx_console_look_for_server(MpxConsoleAppState *s) {
  const bool plays = s->playing_key[0] != '\0' && mpx_app_playing(&s->app);
  if (s->plex.server_away && !plays &&
      s->now_ms >= s->next_look_ms) {
    mpx_console_timeout(s, MPX_CONSOLE_LOOK_TIMEOUT_MS);
    mpx_console_wait(s, MPX_CONSOLE_WAIT_PAGE);
    const MpxStatus st = mpx_plex_confirm_server(&s->plex);
    mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
    mpx_console_timeout(s, 0u);
    if (st == MPX_ERR_CANCELLED) {
      return;
    }
    s->next_look_ms = s->app.now_ms + MPX_CONSOLE_LOOK_MS;
    if (st != MPX_OK && !s->server_gone) {
      printf("MPX_PLEX server_gone=%d\n", (int)st);
      s->server_gone = true;
    }
    /* Other pages say so when they ask for more. Home has it all. */
    if (st != MPX_OK && s->app.screen == MPX_SCREEN_HOME) {
      mpx_console_explain(s, st == MPX_ERR_NOT_FOUND ? MPX_ERR_IO : st, "",
                          MPX_ITSELF_TRIES);
    }
  }
  if (!s->plex.server_away && s->server_gone) {
    mpx_console_server_back(s);
  }
}

/* The film that stopped with the server, at its place, unless the viewer left. */
static inline void mpx_console_go_on(MpxConsoleAppState *s) {
  MpxApp *app = &s->app;
  if (!app->player_goes_on) {
    return;
  }
  if (s->now_ms >= s->again_until_ms) {
    app->player_goes_on = false;
  } else if (!s->plex.server_away && s->now_ms >= s->next_again_ms) {
    ++s->again_tries;
    printf("MPX_MEDIA goes_on=%u\n", s->again_tries);
    mpx_app_retry_player(app);
  }
}

/* Tells the server of one title that stopped while it was away, unless it has
 * been watched elsewhere since. True while there may be more, so that no page
 * loads what they are about to change. */
static inline bool mpx_console_tell_place(MpxConsoleAppState *s) {
  const uint64_t owner = mpx_console_owner(s);
  const MpxPlace *next = mpx_places_next(&s->places, owner, s->playing_key);
  if (next == NULL || s->plex.server_away || s->now_ms < s->next_place_ms ||
      s->app.libraries_load != MPX_LOAD_READY) {
    return false;
  }
  const MpxPlace place = *next;
  MpxPlexView view = {0};
  MpxPlaceNews news = MPX_PLACE_OLD;
  mpx_console_wait(s, MPX_CONSOLE_WAIT_FINISH);
  s->wait_plays = true;
  MpxStatus st = mpx_plex_load_view(&s->plex, place.key, &view);
  if (st == MPX_OK) {
    news = mpx_place_news(&place, &view);
    if (news == MPX_PLACE_COUNT) {
      st = mpx_plex_scrobble(&s->plex, place.key);
    } else if (news == MPX_PLACE_STOP) {
      st = mpx_plex_report_timeline(&s->plex, place.key, "stopped", place.at_ms,
                                    place.of_ms);
    }
  }
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
  printf("MPX_PLACES told=%d news=%d\n", (int)st, (int)news);
  if (st == MPX_ERR_UNAUTHORIZED) {
    mpx_console_media_failed(s, &s->hal->media, st);
    return true;
  }
  if (mpx_console_untold(s, st)) {
    s->next_place_ms = s->now_ms + MPX_CONSOLE_PLACE_RETRY_MS;
    return false;
  }
  mpx_console_forget_place(s, place.key);
  if (st == MPX_OK && news == MPX_PLACE_OLD) {
    mpx_console_show_place(s, place.key, view.at_ms,
                           view.count > 0u && view.at_ms == 0u, false);
  }
  s->app.home_stale = true;
  s->app.home_refresh_ms = 0u;
  return true;
}

#endif
