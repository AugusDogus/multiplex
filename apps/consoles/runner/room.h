#ifndef MPX_RUNNER_ROOM_H
#define MPX_RUNNER_ROOM_H

/* Watch Together: joining, leaving, and following the room. Part of
 * ../console_app.h. */

#include "media.h"

/* Applies a remote SyncPlay State to the app and, in the player, to the media.
 * Drift is measured against the player position. The change is never echoed
 * back: only the viewer's own claims are sent. */
static inline MpxStatus mpx_console_apply_remote(MpxConsoleAppState *s,
                                                 MpxMediaHal *media,
                                                 MpxSyncEvent *evt) {
  MpxMediaPlayer *player = s->player;
  uint64_t local_ms = 0u;
  bool active = s->playing_key[0] != '\0' && player->state != MPX_PLAYER_IDLE &&
                !s->room_still;
  if (active && media->get_position_ms(media->ctx, &local_ms) == MPX_OK) {
    evt->has_local_position = true;
    evt->local_position_ms = local_ms;
  }
  MpxSyncOutcome out = mpx_app_apply_remote_sync(&s->app, evt);
  if (s->app.sync.authority == MPX_AUTH_CONFIRMED) {
    /* Giving up a claim can lower the room's commandId, and the next claim then
     * takes the same one. It is a new claim, which still has to be sent. */
    s->ws_sent_command = s->app.sync.command_id;
  }
  if (!out.accepted || !active || s->app.screen != MPX_SCREEN_PLAYER) {
    return MPX_OK;
  }
  MpxStatus st = MPX_OK;
  if (out.action == MPX_SYNC_ACTION_HARD_SEEK) {
    enum { MOST_MS = 3000 };
    const uint64_t began_ms = mpx_console_fresh_ms(s);
    s->sync_hard_seeks++;
    mpx_console_wait(s, MPX_CONSOLE_WAIT_QUEUE);
    s->app.player_waiting = true;
    /* The room goes on during the jump. Landing behind it would only lead to the
     * next one. */
    const uint64_t ahead_ms = out.position_ms + s->jump_ms;
    const bool lands = !out.paused && (s->app.player_dur_ms == 0u ||
                                       ahead_ms < s->app.player_dur_ms);
    st = media->seek_ms(media->ctx, lands ? ahead_ms : out.position_ms);
    mpx_console_end_picture(s);
    const uint64_t took_ms = mpx_console_fresh_ms(s) - began_ms;
    s->jump_ms = took_ms < MOST_MS ? (uint32_t)took_ms : (uint32_t)MOST_MS;
    s->stall_end_ms = 0u;
    if (st == MPX_OK) {
      st = mpx_console_decoder_status(s);
    }
  } else if (out.action == MPX_SYNC_ACTION_SOFT_NUDGE) {
    s->sync_soft_nudges++;
  }
  if (st == MPX_OK) {
    /* Within tolerance, and after a seek, any earlier nudge ends. */
    st = media->set_rate_milli(media->ctx,
                               out.action == MPX_SYNC_ACTION_SOFT_NUDGE
                                   ? out.rate_milli
                                   : 1000);
  }
  if (st == MPX_OK && out.paused && player->state == MPX_PLAYER_PLAYING) {
    st = media->pause(media->ctx);
  } else if (st == MPX_OK && !out.paused &&
             player->state == MPX_PLAYER_PAUSED) {
    st = media->play(media->ctx);
  }
  if (st == MPX_OK) {
    st = media->get_position_ms(media->ctx, &s->app.player_pos_ms);
  }
  printf("MPX_SYNC remote cmd=%" PRIu64 " action=%s drift=%" PRId64
         " paused=%d rate=%d media=%d\n",
         out.command_id, mpx_sync_action_name(out.action), out.drift_ms,
         (int)out.paused, (int)out.rate_milli, (int)st);
  return st;
}

/* Joins the room the loader found over SyncPlay: Hello, Set.file and List. A
 * room other than room_sync_code starts arbitration from commandId 0. Each
 * join resolves from the configured SyncPlay origin, so an earlier room's
 * advertised origin never leaks into the next. The advertised origin receives
 * the account token, so an untrusted one fails the join. */
static inline MpxStatus mpx_console_join_room(MpxConsoleAppState *s) {
  const MpxPlexRoom *room = &s->app.room;
  char syncplay[sizeof(s->plex.syncplay_base_url)];
  MpxStatus st = mpx_plex_set_endpoints(&s->plex, s->plex.auth_base_url,
                                        s->plex.server_base_url,
                                        s->syncplay_url);
  if (st == MPX_OK) {
    st = mpx_plex_resolve_syncplay_url(&s->plex, room->syncplay_url, syncplay,
                                       sizeof(syncplay));
    printf("MPX_SYNC advertised_syncplay=%s resolve=%d\n",
           room->syncplay_url[0] != '\0' ? room->syncplay_url : "-", (int)st);
  }
  if (st == MPX_OK) {
    st = mpx_plex_set_endpoints(&s->plex, s->plex.auth_base_url,
                                s->plex.server_base_url, syncplay);
  }
  if (st == MPX_OK && strcmp(s->app.room_code, s->room_sync_code) != 0) {
    MpxDriftConfig drift = s->app.sync.drift;
    st = mpx_sync_init(&s->app.sync, s->plex.client_id, 0u, true,
                       s->app.player_pos_ms, s->now_ms, drift);
    s->ws_sent_command = 0u;
    s->ws_seek_command = 0u;
    s->app.standstill = (MpxStandstill){0};
    s->room_still = false;
    snprintf(s->room_sync_code, sizeof(s->room_sync_code), "%s",
             s->app.room_code);
  }
  s->ws_ready_announced = false;
  return st == MPX_OK ? mpx_plex_ws_connect_for_media(
                            &s->plex, s->app.room_code, room->source_uri)
                      : st;
}

/* Claims the dropped link never had acknowledged are undone, so stale ones
 * are not replayed over what the room did meanwhile. */
static inline void mpx_console_rollback_disconnect(MpxConsoleAppState *s) {
  mpx_sync_rollback_unacked(&s->app.sync);
  if (s->app.screen == MPX_SCREEN_PLAYER) {
    s->app.player_paused = s->app.sync.paused;
  }
  s->ws_sent_command = s->app.sync.command_id;
  s->ws_seek_command = s->still_claim = 0u;
  s->ws_ready_announced = false;
  s->app.room_linked = false;
}

static inline bool mpx_console_picture_runs(const MpxConsoleAppState *s) {
  return s->playing_key[0] != '\0' && s->app.screen == MPX_SCREEN_PLAYER &&
         s->app.player_failed == MPX_FAILURE_NONE &&
         s->player->state == MPX_PLAYER_PLAYING && s->stall_end_ms == 0u;
}

/* Whether this seat has lost its picture to a server that is away. */
static inline void mpx_console_watch_picture(MpxConsoleAppState *s) {
  const MpxApp *app = &s->app;
  if (app->screen != MPX_SCREEN_PLAYER) {
    s->room_still = false;
  } else if (s->stall_end_ms != 0u || app->player_goes_on) {
    s->room_still = true;
  } else if (app->player_paused && s->playing_key[0] != '\0' &&
             !s->plex.server_away) {
    s->room_still = false; /* A paused room waits by itself. */
  }
  if (!s->room_still) {
    s->still_claim = 0u;
  }
}

/* The picture runs again after an outage. If nobody had one, everybody goes back
 * to where the last one lost it, with a seek like any other. Else somebody may
 * have watched on, and the room's next tick takes this seat there. */
static inline MpxStatus mpx_console_picture_back(MpxConsoleAppState *s,
                                                 MpxMediaHal *media) {
  enum { NEAR_MS = 500 };
  MpxApp *app = &s->app;
  uint64_t to_ms = 0u, at_ms = 0u;
  if (!mpx_standstill_back(&app->standstill, mpx_console_fresh_ms(s), &to_ms)) {
    printf("MPX_SYNC picture_back=joins\n");
    s->room_still = false;
    return MPX_OK;
  }
  MpxStatus st = media->get_position_ms(media->ctx, &at_ms);
  if (st == MPX_OK && (at_ms + NEAR_MS < to_ms || at_ms > to_ms + NEAR_MS)) {
    mpx_console_wait(s, MPX_CONSOLE_WAIT_QUEUE);
    app->player_waiting = true;
    st = media->seek_ms(media->ctx, to_ms);
    mpx_console_end_picture(s);
    if (st == MPX_OK) {
      st = mpx_console_decoder_status(s);
    }
    if (st == MPX_OK) {
      st = media->get_position_ms(media->ctx, &at_ms);
    }
  }
  if (st != MPX_OK) {
    return st;
  }
  const MpxSyncEvent evt = {.kind = MPX_SYNC_EVT_LOCAL_SEEK,
                            .now_ms = mpx_console_fresh_ms(s),
                            .position_ms = at_ms};
  (void)mpx_sync_apply(&app->sync, &evt);
  app->player_pos_ms = at_ms;
  s->ws_seek_command = s->still_claim = app->sync.command_id;
  printf("MPX_SYNC picture_back=%" PRIu64 "\n", at_ms);
  return MPX_OK;
}

/* Hangs up, and gives the seat up for good if the viewer left. Closing the
 * console is not leaving: the room stays in their list. */
static inline void mpx_console_close_room(MpxConsoleAppState *s, bool leaves) {
  mpx_console_wait(s, MPX_CONSOLE_WAIT_QUEUE);
  if (s->plex.ws_connected) {
    printf("MPX_SYNC close=%d\n", (int)mpx_plex_ws_close(&s->plex));
  }
  if (leaves && s->room_sync_code[0] != '\0' && s->plex.token[0] != '\0') {
    MpxStatus st =
        mpx_plex_leave_room(&s->plex, s->together_url, s->room_sync_code);
    printf("MPX_SYNC leave=%d room=%s\n", (int)st, s->room_sync_code);
  }
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
  s->room_sync_code[0] = '\0';
  s->ws_ready_announced = false;
  s->next_ws_retry_ms = 0u;
  s->app.room_code[0] = '\0';
  s->app.room_linked = false;
  if (!s->app.is_demo_mode) {
    s->app.seat_count = 0u;
    s->app.local_seat_index = 0u;
  }
}

/* Everybody comes from the episode before, and one of them starts the room. */
static inline void mpx_console_arrive(MpxConsoleAppState *s) {
  MpxApp *app = &s->app;
  if (!app->next.arriving) {
    return;
  }
  MpxNextSeats seats;
  mpx_plex_ws_seats(&s->plex, &app->room, &seats);
  const bool started = !app->sync.paused || app->sync.command_id > 0u;
  if (mpx_next_starts(&app->next.arrival, &seats, started, s->now_ms)) {
    const MpxSyncEvent evt = {.kind = MPX_SYNC_EVT_LOCAL_PLAY,
                              .now_ms = s->now_ms};
    (void)mpx_sync_apply(&app->sync, &evt);
    app->player_pos_ms = 0u;
    app->player_paused = app->screen != MPX_SCREEN_PLAYER;
    printf("MPX_SYNC starts seats=%zu\n", seats.count);
  }
  app->next.arriving = app->sync.paused && app->sync.command_id == 0u;
}

static inline void mpx_console_update_room(MpxConsoleAppState *s,
                                           MpxMediaHal *media) {
  MpxApp *app = &s->app;
  if (app->in_room) {
    mpx_console_watch_picture(s);
  } else {
    s->room_still = false;
    if (s->plex.ws_connected || s->room_sync_code[0] != '\0') {
      mpx_console_close_room(s, true);
    }
    return;
  }
  if (s->plex.ws_connected && app->room_code[0] != '\0' &&
      strcmp(app->room_code, s->room_sync_code) != 0) {
    /* On to the room of the next episode. The loader leaves this one. */
    printf("MPX_SYNC moves=%d\n", (int)mpx_plex_ws_close(&s->plex));
    s->ws_ready_announced = false;
  }
  if (!s->plex.ws_connected) {
    app->room_linked = false;
    if (app->request.kind != MPX_REQUEST_NONE) {
      return;
    }
    if (app->room_code[0] == '\0') {
      /* The last join failed, so the room may be gone: find it again. */
      if (s->now_ms >= s->next_ws_retry_ms) {
        s->next_ws_retry_ms = s->now_ms + MPX_CONSOLE_WS_RETRY_MS;
        mpx_app_rejoin_room(app);
      }
      return;
    }
    mpx_console_wait(s, MPX_CONSOLE_WAIT_QUEUE);
    MpxStatus st = mpx_console_join_room(s);
    mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
    printf("MPX_SYNC connect=%d room=%s\n", (int)st, app->room_code);
    if (st != MPX_OK) {
      s->next_ws_retry_ms = s->now_ms + MPX_CONSOLE_WS_RETRY_MS;
      app->room_code[0] = '\0';
      if (st == MPX_ERR_UNAUTHORIZED) {
        mpx_console_media_failed(s, media, st);
      }
      return;
    }
    s->next_ws_retry_ms = 0u;
  }
  const MpxMediaPlayer *player = s->player;
  bool ready = s->playing_key[0] != '\0' && !s->room_still &&
               (player->state == MPX_PLAYER_PLAYING ||
                player->state == MPX_PLAYER_PAUSED ||
                (player->state == MPX_PLAYER_OPEN &&
                 (mpx_hls_ring_buffer_health_ms(&player->hls) >= 4000u ||
                  player->hls.endlist)));
  if (app->local_seat_index < app->seat_count) {
    app->seats[app->local_seat_index].ready = ready;
  }
  if (!s->ws_ready_announced || ready != s->ws_last_ready_sent) {
    MpxStatus st = mpx_plex_ws_send_ready(&s->plex, ready);
    printf("MPX_SYNC ready=%d st=%d\n", (int)ready, (int)st);
    if (st != MPX_OK) {
      if (!s->plex.ws_connected) {
        mpx_console_rollback_disconnect(s);
      }
      return;
    }
    s->ws_last_ready_sent = ready;
    s->ws_ready_announced = true;
  }
  if (app->room_linked) {
    mpx_console_arrive(s);
  }
  if (app->player_seek) {
    s->ws_seek_command = app->sync.command_id;
  }
  /* Only local claims are sent, with the claim's commandId, so the room
   * accepts them and the echo is recognized as our own. */
  if (app->sync.authority == MPX_AUTH_CLAIMED && !s->late_seek &&
      app->sync.command_id != s->ws_sent_command) {
    bool do_seek = app->sync.command_id == s->ws_seek_command;
    app->sync.position_ms = app->player_pos_ms;
    app->sync.last_update_ms = s->now_ms;
    MpxStatus st = mpx_plex_ws_send_state_ex(
        &s->plex, app->sync.command_id, app->player_pos_ms, app->sync.paused,
        do_seek, s->now_ms);
    printf("MPX_SYNC send cmd=%" PRIu64 " pos=%" PRIu64
           " paused=%d seek=%d st=%d\n",
           app->sync.command_id, app->player_pos_ms, (int)app->sync.paused,
           (int)do_seek, (int)st);
    if (st != MPX_OK) {
      if (!s->plex.ws_connected) {
        mpx_console_rollback_disconnect(s);
      }
      return;
    }
    s->ws_sent_command = app->sync.command_id;
    s->ws_states_sent++;
    if (s->still_claim != 0u && s->still_claim <= app->sync.command_id) {
      s->room_still = false; /* The room is where the picture is. */
      s->still_claim = 0u;
    }
  }
  /* Drain a bounded number of frames per video frame. */
  s->room_behind |=
      mpx_console_fresh_ms(s) > s->room_read_ms + MPX_CONSOLE_ROOM_READ_MS;
  bool heard_all = false;
  for (int i = 0; i < 4 && s->plex.ws_connected; ++i) {
    MpxSyncEvent evt;
    uint64_t at = 0u;
    bool measured = app->screen == MPX_SCREEN_PLAYER && !s->room_still &&
                    player->state == MPX_PLAYER_PLAYING &&
                    media->get_position_ms(media->ctx, &at) == MPX_OK;
    mpx_plex_ws_set_local_position(&s->plex, measured, at);
    if (s->room_behind) {
      s->plex.ws_stamp_pending = false;
    }
    MpxStatus st = mpx_plex_ws_poll_room(&s->plex, app,
                                         mpx_console_fresh_ms(s), &evt);
    if (st == MPX_OK) {
      /* Start counts from where the room is, so there is none before it said. */
      app->room_linked = app->next.linked = true;
      st = mpx_console_apply_remote(s, media, &evt);
      if (st != MPX_OK) {
        mpx_console_media_failed(s, media, st);
        return;
      }
      continue;
    }
    if (st != MPX_ERR_INCOMPLETE) {
      printf("MPX_SYNC poll=%d\n", (int)st);
      if (s->plex.ws_connected) {
        (void)mpx_plex_ws_close(&s->plex);
      }
      mpx_console_rollback_disconnect(s);
      app->room_code[0] = '\0';
    }
    heard_all = st == MPX_ERR_INCOMPLETE;
    break;
  }
  s->room_read_ms = mpx_console_fresh_ms(s);
  s->room_behind = s->room_behind && !heard_all;
  /* What came while a request waited is as old as that, until the last of it. And
   * a claim is not where the room is before the room has it. */
  const MpxRoomPicture picture =
      heard_all && app->room_linked &&
              app->sync.authority == MPX_AUTH_CONFIRMED
          ? mpx_plex_ws_picture(&s->plex, s->ws_last_ready_sent)
          : MPX_ROOM_UNKNOWN;
  if (picture == MPX_ROOM_UNKNOWN) {
    return;
  }
  mpx_standstill_look(&app->standstill, picture == MPX_ROOM_NOBODY, &app->sync,
                      app->player_dur_ms, mpx_console_fresh_ms(s));
  if (s->room_still && s->still_claim == 0u && mpx_console_picture_runs(s)) {
    const MpxStatus st = mpx_console_picture_back(s, media);
    if (st != MPX_OK) {
      mpx_console_media_failed(s, media, st);
    }
  }
}

#endif
