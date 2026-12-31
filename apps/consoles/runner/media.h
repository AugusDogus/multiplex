#ifndef MPX_RUNNER_MEDIA_H
#define MPX_RUNNER_MEDIA_H

/* Playing: opening, stopping, seeking, segments ahead, and what the server is told. Part of
 * ../console_app.h. */

#include "places.h"

/* What should be open now: the title in the player, or in the lobby of a room
 * so it plays at once when anyone starts. */
static inline const char *mpx_console_wanted_media(const MpxApp *app) {
  if (app->is_demo_mode || app->playing.rating_key[0] == '\0' ||
      app->player_failed != MPX_FAILURE_NONE || app->next.ended) {
    return NULL;
  }
  /* The others wait for this seat, so it comes before its picture does. */
  if (app->in_room && app->next.arriving && !app->next.linked) {
    return NULL;
  }
  bool lobby = app->screen == MPX_SCREEN_ROOM && app->room_linked;
  if (!mpx_app_playing(app) && !lobby) {
    return NULL;
  }
  return app->stream_path[0] != '\0' ? app->stream_path
                                     : app->playing.rating_key;
}

static inline bool mpx_console_stop_pending(const MpxMediaPlayer *player) {
  for (size_t i = 0u; i < MPX_PLAYER_MAX_PENDING_STOPS; ++i) {
    if (player->pending_stops[i].url[0] != '\0') {
      return true;
    }
  }
  return false;
}

/* Reports stopped, then closes the player (which sends transcode stop). A
 * failed stop stays queued in the player and is retried every
 * MPX_CONSOLE_STOP_RETRY_MS. Returns the stopped report's status so callers
 * can recover from a 401. */
static inline MpxStatus mpx_console_stop_media(MpxConsoleAppState *s,
                                               MpxMediaHal *media,
                                               MpxStatus reason) {
  uint64_t pos = s->app.player_pos_ms;
  /* A player that failed has closed and forgotten where it was. */
  if (s->player->state != MPX_PLAYER_IDLE) {
    (void)media->get_position_ms(media->ctx, &pos);
  }
  if (s->playing_dur_ms != 0u && pos > s->playing_dur_ms) {
    pos = s->playing_dur_ms; /* The last part can run over. */
  }
  if (s->player->state == MPX_PLAYER_ENDED && s->hal->audio.drain != NULL) {
    /* Nothing more comes, so the queue need not be kept level. */
    (void)s->hal->audio.drain(s->hal->audio.ctx);
  }
  mpx_console_wait(s, MPX_CONSOLE_WAIT_FINISH);
  /* Live sessions and titles that only waited in a lobby have no position to
   * remember. */
  bool watched = s->playing_dur_ms != 0u && s->playing_key[0] != '/';
  const bool music = s->playing_music;
  const bool finished = watched && mpx_app_finished(
      music ? MPX_MEDIA_MUSIC : MPX_MEDIA_MOVIE, pos, s->playing_dur_ms);
  /* Of music, only a long track keeps its place. */
  const bool placed =
      watched && (!music || s->playing_dur_ms >= MPX_APP_LONG_TRACK_MS);
  MpxStatus tl = MPX_OK;
  if (watched && s->plex.token[0] != '\0') {
    /* One that is away would only keep the viewer waiting. */
    tl = s->plex.server_away
             ? MPX_ERR_IO
             : mpx_plex_report_timeline(&s->plex, s->playing_key, "stopped", pos,
                                        s->playing_dur_ms);
  }
  if (placed && (s->plex.token[0] == '\0' || mpx_console_untold(s, tl))) {
    mpx_console_keep_place(s, pos, finished);
  } else if (placed) {
    mpx_console_forget_place(s, s->playing_key);
  }
  MpxStatus closed = media->close(media->ctx);
  if (s->playing_key[0] == '/' && s->plex.token[0] != '\0') {
    tl = mpx_plex_end_live(&s->plex, s->playing_key);
  }
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
  if (s->hooks.reset_decoder != NULL) {
    s->hooks.reset_decoder(s->hooks.ctx);
  }
  printf("MPX_MEDIA stop=%d timeline=%d close=%d stop_pending=%d\n",
         (int)reason, (int)tl, (int)closed,
         mpx_console_stop_pending(s->player));
  if (closed == MPX_ERR_CAPACITY) {
    printf("MPX_MEDIA stop_queue_full slots=%d: a transcode stop could not be "
           "queued; the PMS must reap that session on its idle timeout\n",
           (int)MPX_PLAYER_MAX_PENDING_STOPS);
  }
  /* The server counts it and keeps the place, from the report above. The
   * interface shows the same without asking. */
  if (placed) {
    mpx_console_show_place(s, s->playing_key, pos, finished, music);
  }
  s->playing_key[0] = '\0';
  s->next_stop_retry_ms = s->now_ms + MPX_CONSOLE_STOP_RETRY_MS;
  return tl;
}

static inline void mpx_console_retry_stop(MpxConsoleAppState *s, bool force) {
  if (!mpx_console_stop_pending(s->player) ||
      (!force &&
       (s->now_ms < s->next_stop_retry_ms || s->plex.server_away))) {
    return;
  }
  mpx_console_wait(s, MPX_CONSOLE_WAIT_FINISH);
  s->wait_plays = true;
  MpxStatus st = mpx_player_retry_stop(s->player);
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
  printf("MPX_MEDIA stop_retry=%d\n", (int)st);
  s->next_stop_retry_ms = s->now_ms + MPX_CONSOLE_STOP_RETRY_MS;
}

/* Discards the rejected token, leaves the room and returns to PIN auth. A
 * server found through /api/v2/resources is rediscovered after the PIN so a
 * shared PMS's resource accessToken is refreshed. */
static inline void mpx_console_handle_unauthorized(MpxConsoleAppState *s) {
  printf("MPX_PLEX unauthorized -> PIN recovery\n");
  (void)mpx_plex_clear_token(&s->plex);
  if (s->plex.ws_connected) {
    (void)mpx_plex_ws_close(&s->plex);
  }
  s->app.in_room = false;
  s->app.request.kind = MPX_REQUEST_NONE;
  s->room_sync_code[0] = '\0';
  s->ws_last_ready_sent = false;
  s->ws_ready_announced = false;
  if (s->uses_discovery) {
    s->discover_after_pin = true;
  }
  MpxStatus st = mpx_console_request_pin(s);
  if (st != MPX_OK) {
    mpx_console_go_offline(s, st);
    return;
  }
  mpx_app_say(&s->app, "Plex no longer accepts this console's sign-in. Sign in "
                       "again to go on; your places are saved.");
}

/* Ends playback normally. Returns true when the final stopped report got a
 * 401 and the runner moved to PIN auth. */
static inline bool mpx_console_end_media(MpxConsoleAppState *s,
                                         MpxMediaHal *media) {
  if (mpx_console_stop_media(s, media, MPX_OK) != MPX_ERR_UNAUTHORIZED) {
    return false;
  }
  mpx_console_handle_unauthorized(s);
  return true;
}

/* Whatever else a title needs would only wait as long again. */
static inline bool mpx_console_no_answer(MpxStatus st) {
  return st == MPX_ERR_IO || st == MPX_ERR_TIMEOUT;
}

/* The player could not reach the server, or found it still starting. */
static inline bool mpx_console_lost_server(const MpxConsoleAppState *s,
                                           MpxStatus st) {
  return mpx_console_no_answer(st) ||
         (st == MPX_ERR_PROTOCOL && s->player->last_status >= 500u);
}

/* A film whose server went away plays on once it is back. A channel has no place
 * to go on from, and music would start behind any page. */
static inline void mpx_console_will_go_on(MpxConsoleAppState *s) {
  MpxApp *app = &s->app;
  if (app->screen != MPX_SCREEN_PLAYER || app->player_kind == MPX_MEDIA_LIVE_TV) {
    return;
  }
  if (s->again_until_ms == 0u ||
      strcmp(s->again_key, app->playing.rating_key) != 0) {
    memcpy(s->again_key, app->playing.rating_key, sizeof(s->again_key));
    s->again_until_ms = s->now_ms + MPX_CONSOLE_AGAIN_MAX_MS;
    s->again_tries = 0u;
  }
  s->next_again_ms =
      s->now_ms + ((uint64_t)MPX_CONSOLE_AGAIN_MS << s->again_tries);
  app->player_goes_on = s->again_tries < MPX_CONSOLE_AGAIN_TRIES &&
                        s->now_ms < s->again_until_ms;
}

/* Closes media after a failure. A 401 (from playback or the stopped report)
 * returns to PIN auth; the pending transcode stop picks up the new token on
 * the next open of the same server. */
static inline void mpx_console_media_failed(MpxConsoleAppState *s,
                                            MpxMediaHal *media,
                                            MpxStatus reason) {
  if (reason == MPX_ERR_UNAUTHORIZED) {
    /* Never send the rejected token with the stopped report. */
    (void)mpx_plex_clear_token(&s->plex);
  }
  const bool lost = mpx_console_lost_server(s, reason);
  /* A server says 503 of itself. Other errors can be about the title. */
  const bool away = lost && (reason != MPX_ERR_PROTOCOL ||
                             s->player->last_status == 503u);
  if (lost) {
    s->plex.server_away = true;
  }
  MpxStatus tl = MPX_OK;
  bool left = false;
  if (s->playing_key[0] != '\0') {
    char key[sizeof(s->playing_key)];
    memcpy(key, s->playing_key, sizeof(key));
    tl = mpx_console_stop_media(s, media, reason);
    const char *wanted = mpx_console_wanted_media(&s->app);
    left = wanted == NULL || strcmp(wanted, key) != 0;
  }
  if (reason == MPX_ERR_UNAUTHORIZED || tl == MPX_ERR_UNAUTHORIZED) {
    mpx_console_handle_unauthorized(s);
    return;
  }
  if (left) {
    return; /* The viewer went on while it was being stopped. */
  }
  if (reason == MPX_ERR_CANCELLED) {
    mpx_app_stop_player(&s->app);
    return;
  }
  /* Whoever paused it goes on when they like. */
  const bool goes_on = lost && (s->app.in_room || !s->app.player_paused);
  mpx_app_fail_player(&s->app,
                      away ? MPX_FAILURE_LINK
                      : reason == MPX_ERR_UNSUPPORTED || reason == MPX_ERR_PARSE
                          ? MPX_FAILURE_PICTURE
                          : MPX_FAILURE_SERVER);
  if (goes_on) {
    mpx_console_will_go_on(s);
  }
}

static inline MpxStatus mpx_console_decoder_status(const MpxConsoleAppState *s) {
  return s->hooks.decoder_status != NULL
             ? s->hooks.decoder_status(s->hooks.ctx)
             : MPX_OK;
}

/* Opens what the interface chose at its position, quality and tracks. */
static inline MpxStatus mpx_console_open_media(MpxConsoleAppState *s,
                                               MpxMediaHal *media,
                                               const char *key, bool reopen) {
  MpxApp *app = &s->app;
  const bool live = key[0] == '/';
  const bool music = app->music_on;
  const uint64_t from = app->player_pos_ms;
  if (!live && !reopen && !music) {
    MpxStatus st = mpx_plex_prepare_playback(&s->plex, app);
    if (st != MPX_OK) {
      printf("MPX_PLEX markers=%d\n", (int)st);
    }
    if (st == MPX_ERR_UNAUTHORIZED || mpx_console_no_answer(st)) {
      return st;
    }
  }
  if (music && !reopen && app->player_dur_ms >= MPX_APP_LONG_TRACK_MS) {
    /* Its chapters, which it can do without. */
    MpxStatus st = mpx_plex_load_detail(&s->plex, key, NULL, NULL, NULL, app);
    if (st == MPX_ERR_UNAUTHORIZED || st == MPX_ERR_CANCELLED ||
        mpx_console_no_answer(st)) {
      return st;
    }
  }
  char path[128];
  snprintf(path, sizeof(path), "%s%s", live ? "" : "/library/metadata/", key);
  const MpxQuality quality = mpx_app_quality(app);
  const MpxPlexStream stream = {.path = path,
                                .kind = app->player_kind,
                                .start_ms = live ? 0u : from,
                                .kbps = quality.kbps,
                                .w = quality.w,
                                .h = quality.h,
                                .burn_subtitles =
                                    !live && !music && app->burn_subtitles};
  if (s->hooks.reset_decoder != NULL) {
    s->hooks.reset_decoder(s->hooks.ctx);
  }
  MpxStatus st = mpx_plex_open_stream(&s->plex, media, &stream);
  if (st == MPX_OK) {
    st = mpx_console_decoder_status(s);
    if (st != MPX_OK) {
      /* The stream opened, and nobody else knows of it yet. */
      (void)media->close(media->ctx);
    }
  }
  printf("MPX_MEDIA open=%d key=%s kbps=%u\n", (int)st, live ? "live" : key,
         (unsigned)quality.kbps);
  if (st == MPX_OK) {
    snprintf(s->playing_key, sizeof(s->playing_key), "%s", key);
    s->playing_music = music;
    s->playing_dur_ms = 0u;
    s->next_timeline_ms = s->now_ms;
    s->stall_end_ms = 0u;
    s->again_until_ms = 0u;
  }
  return st;
}

/* Before the player's own request for key. It ends when the viewer no longer
 * wants key. */
static inline void mpx_console_wait_media(MpxConsoleAppState *s,
                                          const char *key) {
  snprintf(s->wait_media, sizeof(s->wait_media), "%s", key);
  mpx_console_wait(s, MPX_CONSOLE_WAIT_MEDIA);
}

/* Opening and seeking wait for a new picture, so the spinner shows at once. */
static inline void mpx_console_begin_picture(MpxConsoleAppState *s,
                                             const char *key) {
  s->app.player_waiting = mpx_app_playing(&s->app);
  mpx_console_wait_media(s, key);
  mpx_console_timeout(s, MPX_CONSOLE_OPEN_TIMEOUT_MS);
}

static inline void mpx_console_end_picture(MpxConsoleAppState *s) {
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
  mpx_console_timeout(s, 0u);
  s->app.player_waiting = s->app.player_late = false;
}

/* The viewer wants something else of the film that plays: another quality, other
 * subtitles or sound, or another place. Its next segment is no use then. */
static inline bool mpx_console_wants_change(const MpxConsoleAppState *s) {
  const MpxApp *app = &s->app;
  return s->playing_key[0] != '\0' && mpx_app_playing(app) &&
         (app->player_reopen || s->late_seek ||
          app->request.kind == MPX_REQUEST_STREAM);
}

/* Plays on by step_ms. At the live edge there may be nothing new yet, and any
 * segment can be late: hold the position and ask again for a while. */
static inline MpxStatus mpx_console_step_media(MpxConsoleAppState *s,
                                               const char *key,
                                               uint32_t step_ms) {
  const bool stalled = s->stall_end_ms != 0u;
  if (stalled && s->now_ms < s->next_stall_retry_ms) {
    return MPX_OK;
  }
  if (stalled) {
    mpx_console_begin_picture(s, key);
  } else {
    mpx_console_wait_media(s, key);
    mpx_console_timeout(s, s->app.in_room ? MPX_CONSOLE_ROOM_LATE_MS : 0u);
  }
  s->wait_segment = true;
  MpxStatus st = s->hooks.step_media != NULL
                     ? s->hooks.step_media(s->hooks.ctx, step_ms)
                     : mpx_player_step(s->player, step_ms);
  mpx_console_end_picture(s);
  if (st != MPX_ERR_INCOMPLETE && !mpx_console_lost_server(s, st)) {
    if (stalled && st == MPX_OK) {
      s->plex.server_away = false;
    }
    s->stall_end_ms = 0u;
    return st;
  }
  s->plex.server_away |= st != MPX_ERR_INCOMPLETE;
  /* The request itself may have used up what patience there was. */
  const uint64_t now_ms = mpx_console_fresh_ms(s);
  if (!stalled) {
    s->stall_end_ms = s->now_ms + MPX_CONSOLE_STALL_MAX_MS;
  }
  if (now_ms >= s->stall_end_ms) {
    return st;
  }
  printf("MPX_MEDIA waiting=%d\n", (int)st);
  s->next_stall_retry_ms = s->now_ms + MPX_CONSOLE_STALL_RETRY_MS;
  return MPX_OK;
}

/* Gets the next segment while this one plays on. Whatever goes wrong is dealt
 * with when the segment is due. */
static inline MpxStatus mpx_console_fetch_ahead(MpxConsoleAppState *s,
                                                const char *key) {
  if (s->stall_end_ms != 0u || s->now_ms < s->next_ahead_ms ||
      mpx_console_wants_change(s)) {
    return MPX_OK;
  }
  mpx_console_wait_media(s, key);
  s->wait_segment = true;
  s->wait_plays = true;
  mpx_console_timeout(s, MPX_CONSOLE_AHEAD_TIMEOUT_MS);
  mpx_sock_set_quiet(MPX_CONSOLE_QUIET_MS);
  MpxStatus st = mpx_player_fetch_ahead(s->player);
  mpx_sock_set_quiet(0u);
  mpx_console_timeout(s, 0u);
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
  if (st == MPX_ERR_CANCELLED) {
    return MPX_OK; /* For another title, or something else of this one. */
  }
  if (st == MPX_ERR_TIMEOUT) {
    printf("MPX_MEDIA gave_up=%d\n", (int)st); /* And asks again at once. */
  } else if (st != MPX_OK) {
    s->next_ahead_ms = s->now_ms + MPX_CONSOLE_STALL_RETRY_MS;
  }
  return st == MPX_ERR_UNAUTHORIZED ? st : MPX_OK;
}

/* Where a channel is and can go. The server's newest moves in steps, so the
 * clock fills in between them. */
static inline void mpx_console_update_live(MpxConsoleAppState *s) {
  const MpxMediaPlayer *player = s->player;
  MpxApp *app = &s->app;
  const int64_t now = (int64_t)s->now_ms;
  const int64_t lead = (int64_t)player->live_newest_ms - now;
  if (!s->live_known || lead > s->live_lead_ms) {
    s->live_lead_ms = lead;
  }
  const int64_t gap = now + s->live_lead_ms - (int64_t)player->position_ms;
  const uint64_t behind = gap > 0 ? (uint64_t)gap : 0u;
  const bool plays = player->state == MPX_PLAYER_PLAYING && s->stall_end_ms == 0u;
  if (!s->live_known || (plays && behind < s->live_nearest_ms)) {
    s->live_nearest_ms = behind > MPX_PLAYER_LIVE_SLACK_MS
                             ? behind
                             : (uint64_t)MPX_PLAYER_LIVE_SLACK_MS;
  }
  s->live_known = true;
  app->live_behind_ms = behind;
  app->live_oldest_ms = player->live_oldest_ms;
  app->live_edge_ms =
      player->position_ms +
      (behind > s->live_nearest_ms ? behind - s->live_nearest_ms : 0u);
}

/* Every MPX_CONSOLE_TIMELINE_MS and whenever playback pauses or resumes. It
 * keeps the place of a title and the tuner of a channel. */
static inline MpxStatus mpx_console_report(MpxConsoleAppState *s, bool live) {
  MpxApp *app = &s->app;
  if (s->playing_key[0] == '\0' || (!live && s->playing_dur_ms == 0u) ||
      (s->now_ms < s->next_timeline_ms &&
       s->timeline_paused == app->player_paused)) {
    return MPX_OK;
  }
  s->timeline_paused = app->player_paused;
  const char *state = app->player_paused ? "paused" : "playing";
  mpx_console_wait(s, MPX_CONSOLE_WAIT_FINISH);
  s->wait_plays = true;
  MpxStatus st;
  if (live) {
    uint64_t into_ms = 0u, length_ms = 1u;
    mpx_app_live_times(app, &into_ms, &length_ms);
    st = mpx_plex_report_live(&s->plex, s->playing_key, state, into_ms,
                              length_ms);
  } else {
    st = mpx_plex_report_timeline(&s->plex, s->playing_key, state,
                                  app->player_pos_ms, s->playing_dur_ms);
  }
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
  if (st != MPX_OK) {
    printf("MPX_PLEX timeline=%d\n", (int)st);
  } else if (!live) {
    mpx_console_forget_place(s, s->playing_key);
  }
  s->next_timeline_ms = s->now_ms + MPX_CONSOLE_TIMELINE_MS;
  /* A refused token ends playback like the player's own 401. */
  return st == MPX_ERR_UNAUTHORIZED ? st : MPX_OK;
}

static inline bool mpx_console_still_wants(const MpxConsoleAppState *s,
                                           const char *key) {
  const char *wanted = mpx_console_wanted_media(&s->app);
  return wanted != NULL && strcmp(wanted, key) == 0;
}

static inline void mpx_console_update_media(MpxConsoleAppState *s,
                                            MpxMediaHal *media,
                                            uint32_t step_ms) {
  MpxMediaPlayer *player = s->player;
  MpxApp *app = &s->app;
  const char *wanted = mpx_console_wanted_media(app);
  if (wanted == NULL || strcmp(wanted, s->playing_key) != 0) {
    if (wanted == NULL) {
      app->player_reopen = false;
    }
    if (s->playing_key[0] != '\0') {
      /* The viewer goes on meanwhile. What they want by then opens next. */
      (void)mpx_console_end_media(s, media);
      return;
    }
    if (wanted == NULL) {
      return;
    }
  }
  char key[sizeof(s->playing_key)]; /* Presses can change app under it. */
  snprintf(key, sizeof(key), "%s", wanted);
  const bool watching = mpx_app_playing(app);
  const bool live = key[0] == '/';
  MpxStatus st = MPX_OK;
  if (s->playing_key[0] == '\0') {
    app->player_reopen = false;
    s->live_known = false;
    mpx_console_begin_picture(s, key);
    st = mpx_console_open_media(s, media, key, false);
    mpx_console_end_picture(s);
  } else if (app->player_reopen) {
    /* A new quality or track needs a new transcode from the same place. */
    app->player_reopen = false;
    st = media->get_position_ms(media->ctx, &app->player_pos_ms);
    if (st == MPX_OK) {
      mpx_console_begin_picture(s, key);
      (void)media->close(media->ctx);
      st = mpx_console_open_media(s, media, key, true);
      mpx_console_end_picture(s);
    }
  } else if (watching && app->player_seek) {
    mpx_console_begin_picture(s, key);
    st = media->seek_ms(media->ctx, app->player_pos_ms);
    mpx_console_end_picture(s);
    s->stall_end_ms = 0u;
    if (st == MPX_OK) {
      st = mpx_console_decoder_status(s);
    }
  }
  if (st == MPX_ERR_CANCELLED && !mpx_console_still_wants(s, key)) {
    return;
  }
  if (st == MPX_ERR_UNAUTHORIZED && s->playing_key[0] == '\0') {
    mpx_console_handle_unauthorized(s);
    return;
  }
  if (watching && s->playing_dur_ms == 0u && st == MPX_OK) {
    s->playing_dur_ms = app->player_dur_ms;
  }

  /* In the lobby the title waits, buffered. */
  const bool paused = !watching || app->player_paused;
  if (st == MPX_OK && !app->in_room) {
    st = media->set_rate_milli(media->ctx, 1000); /* A room may nudge it. */
  }
  mpx_player_set_speed(player, mpx_app_speed_at(mpx_app_speed(app)).rate_milli);
  if (st == MPX_OK && player->state == MPX_PLAYER_PLAYING && paused) {
    st = media->pause(media->ctx);
  } else if (st == MPX_OK && player->state == MPX_PLAYER_PAUSED && !paused) {
    st = media->play(media->ctx);
  }
  if (st == MPX_OK && (player->state == MPX_PLAYER_PLAYING ||
                       player->state == MPX_PLAYER_OPEN)) {
    st = mpx_console_step_media(s, key, step_ms);
    if (st == MPX_OK) {
      st = mpx_console_fetch_ahead(s, key);
    }
  } else {
    s->stall_end_ms = 0u;
  }
  if ((!mpx_console_still_wants(s, key) || mpx_console_wants_change(s)) &&
      (st == MPX_OK || st == MPX_ERR_CANCELLED)) {
    return; /* Left while a segment was on its way, or asked for another. */
  }
  if (st == MPX_OK) {
    st = mpx_console_decoder_status(s);
  }
  if (st == MPX_OK && watching) {
    app->player_waiting = s->stall_end_ms != 0u;
    if (!s->late_seek) {
      st = media->get_position_ms(media->ctx, &app->player_pos_ms);
    }
    if (live) {
      mpx_console_update_live(s);
    }
  }
  /* While it waits for the server its place stays, and so does the report. */
  if (st == MPX_OK && watching && player->state != MPX_PLAYER_ENDED &&
      s->stall_end_ms == 0u) {
    st = mpx_console_report(s, live);
  }
  if (st != MPX_OK) {
    mpx_console_media_failed(s, media, st);
  } else if (watching && player->state == MPX_PLAYER_ENDED &&
             !mpx_console_end_media(s, media) &&
             mpx_console_still_wants(s, key)) {
    mpx_app_finish_player(app);
  }
}

#endif
