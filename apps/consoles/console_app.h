#ifndef MPX_CONSOLE_APP_H
#define MPX_CONSOLE_APP_H

/*
 * Shared zero-malloc live app runner for the non-GX console entry points.
 * Include from exactly one translation unit (the console main.c); all state
 * is static to that unit.
 *
 * Boot order:
 *   GET /identity (no token) -> load server-bound token -> catalog
 *   (401 or no token -> PIN auth) -> offline demo only when unreachable.
 * Loop: input -> app tick -> HLS step + /:/timeline -> SyncPlay WS in the
 * Watch Together room -> render -> MPX_PERF every 60 frames.
 *
 * Endpoints are compile-time strings (MPX_PLEX_SERVER_URL, MPX_PLEX_AUTH_URL,
 * MPX_PLEX_SYNCPLAY_URL) or the server_url_opt argument. Without a server URL
 * the runner authenticates by PIN and discovers a server via plex.tv.
 * Define MPX_CONSOLE_APP_MAX_FRAMES to bound the loop for host smoke tests.
 * Define MPX_CONSOLE_APP_BEFORE_RENDER(app) before including this header to
 * adjust the app after begin_frame (e.g. Switch docked/handheld tier).
 */
#include "mpx_app.h"
#include "mpx_player.h"
#include "mpx_plex.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#ifndef MPX_PLEX_AUTH_URL
#define MPX_PLEX_AUTH_URL "https://plex.tv"
#endif
#ifndef MPX_PLEX_SYNCPLAY_URL
#define MPX_PLEX_SYNCPLAY_URL "https://syncplay.plex.tv"
#endif

enum {
  MPX_CONSOLE_FRAME_MS = 17,
  MPX_CONSOLE_PIN_POLL_FRAMES = 60,
  MPX_CONSOLE_TIMELINE_MS = 10000,
  MPX_CONSOLE_WS_RETRY_MS = 5000
};

typedef enum MpxConsoleLink {
  MPX_CONSOLE_LINK_OFFLINE = 0, /* demo catalog, no network calls */
  MPX_CONSOLE_LINK_PIN = 1,     /* waiting for PIN approval */
  MPX_CONSOLE_LINK_ONLINE = 2   /* live catalog and playback */
} MpxConsoleLink;

typedef struct MpxConsoleAppState {
  MpxApp app;
  MpxDrawList drawlist;
  MpxPlexClient plex;
  uint8_t plex_io[65536];
  MpxConsoleLink link;
  bool discover_after_pin;
  char playing_key[16];
  uint64_t playing_dur_ms, next_timeline_ms, next_ws_retry_ms;
  uint64_t ws_command_id;
  bool ws_last_paused;
} MpxConsoleAppState;

static MpxConsoleAppState mpx_console_state;

static inline MpxStatus mpx_console_request_pin(MpxConsoleAppState *s) {
  MpxStatus st = mpx_plex_pin_request(&s->plex);
  printf("MPX_PLEX pin_request=%d code=%s\n", (int)st,
         st == MPX_OK ? s->plex.pin_code : "-");
  if (st != MPX_OK) {
    return st;
  }
  memcpy(s->app.pin_code, s->plex.pin_code, sizeof(s->app.pin_code));
  s->app.pin_focus_idx = 0u;
  s->app.authenticated = false;
  s->link = MPX_CONSOLE_LINK_PIN;
  return mpx_app_set_screen(&s->app, MPX_SCREEN_PIN_AUTH);
}

/* MPX_OK means either online, or a 401 was recovered by issuing a new PIN
 * (link == MPX_CONSOLE_LINK_PIN). Any other status means unreachable. */
static inline MpxStatus mpx_console_load_catalog(MpxConsoleAppState *s) {
  MpxStatus st = mpx_plex_fetch_catalog(&s->plex, &s->app);
  printf("MPX_PLEX catalog=%d\n", (int)st);
  if (st == MPX_OK) {
    s->link = MPX_CONSOLE_LINK_ONLINE;
  } else if (st == MPX_ERR_UNAUTHORIZED) {
    /* The client already deleted the rejected server-bound token. */
    printf("MPX_PLEX unauthorized -> PIN recovery\n");
    return mpx_console_request_pin(s);
  }
  return st;
}

static inline void mpx_console_go_offline(MpxConsoleAppState *s,
                                          MpxStatus reason) {
  printf("MPX_PLEX offline_demo=%d\n", (int)reason);
  s->link = MPX_CONSOLE_LINK_OFFLINE;
  (void)mpx_app_seed_demo(&s->app);
}

static inline MpxStatus mpx_console_connect(MpxConsoleAppState *s,
                                            const MpxPlatformHal *hal,
                                            const MpxAppConfig *cfg,
                                            const char *server_url_opt) {
  const char *server = server_url_opt;
#ifdef MPX_PLEX_SERVER_URL
  if (server == NULL || server[0] == '\0') {
    server = MPX_PLEX_SERVER_URL;
  }
#endif
  if (server != NULL && server[0] == '\0') {
    server = NULL;
  }
  const char *base = server != NULL ? server : MPX_PLEX_AUTH_URL;
  MpxStatus st =
      mpx_plex_init(&s->plex, hal->net, hal->storage, base,
                    cfg->local_device_id, s->plex_io, sizeof(s->plex_io));
  if (st == MPX_OK) {
    st = mpx_plex_set_endpoints(&s->plex, MPX_PLEX_AUTH_URL, base,
                                MPX_PLEX_SYNCPLAY_URL);
  }
  if (st != MPX_OK) {
    return st;
  }
  if (server == NULL) {
    /* Tokens are bound to a machineIdentifier, so none can be loaded yet. */
    s->discover_after_pin = true;
    return mpx_console_request_pin(s);
  }
  /* Identity is unauthenticated and must precede any token access. */
  st = mpx_plex_check_identity(&s->plex);
  printf("MPX_PLEX identity=%d machine=%s\n", (int)st,
         st == MPX_OK ? s->plex.machine_id : "-");
  if (st != MPX_OK) {
    return st;
  }
  MpxStatus loaded = mpx_plex_load_token(&s->plex);
  printf("MPX_PLEX credentials_load=%d\n", (int)loaded);
  return loaded == MPX_OK ? mpx_console_load_catalog(s)
                          : mpx_console_request_pin(s);
}

static inline void mpx_console_poll_pin(MpxConsoleAppState *s) {
  MpxStatus st = mpx_plex_pin_poll(&s->plex);
  if (st == MPX_ERR_INCOMPLETE) {
    return;
  }
  if (st == MPX_ERR_NOT_FOUND) {
    /* Expired PIN: issue a new code and keep waiting. */
    if (mpx_console_request_pin(s) == MPX_OK) {
      return;
    }
  }
  if (st == MPX_OK && s->discover_after_pin) {
    st = mpx_plex_discover_server(&s->plex);
    printf("MPX_PLEX discover=%d machine=%s\n", (int)st,
           st == MPX_OK ? s->plex.machine_id : "-");
    s->discover_after_pin = false;
  }
  if (st == MPX_OK) {
    MpxStatus saved = mpx_plex_save_token(&s->plex);
    printf("MPX_PLEX approved credentials_save=%d\n", (int)saved);
    st = mpx_console_load_catalog(s);
  }
  if (st != MPX_OK) {
    mpx_console_go_offline(s, st);
  }
}

static inline const MpxCatalogItem *
mpx_console_current_media(const MpxApp *app) {
  bool watching = app->screen == MPX_SCREEN_PLAYER ||
                  (app->screen == MPX_SCREEN_ROOM && app->player_in_room);
  if (!watching || app->player_shelf >= MPX_APP_SHELF_COUNT) {
    return NULL;
  }
  const MpxCatalogShelf *shelf = &app->shelves[app->player_shelf];
  if (app->player_col >= shelf->item_count) {
    return NULL;
  }
  const MpxCatalogItem *item = &shelf->items[app->player_col];
  return item->rating_key[0] != '\0' ? item : NULL;
}

/* Reports stopped, then closes the player (which sends transcode stop). */
static inline void mpx_console_stop_media(MpxConsoleAppState *s,
                                          MpxMediaHal *media,
                                          MpxStatus reason) {
  uint64_t pos = s->app.player_pos_ms;
  (void)media->get_position_ms(media->ctx, &pos);
  MpxStatus tl = mpx_plex_report_timeline(&s->plex, s->playing_key, "stopped",
                                          pos, s->playing_dur_ms);
  MpxStatus closed = media->close(media->ctx);
  printf("MPX_MEDIA stop=%d timeline=%d close=%d\n", (int)reason, (int)tl,
         (int)closed);
  s->playing_key[0] = '\0';
}

static inline void mpx_console_update_media(MpxConsoleAppState *s,
                                            MpxMediaHal *media,
                                            MpxMediaPlayer *player,
                                            uint32_t pressed, uint64_t now_ms) {
  const MpxCatalogItem *item = mpx_console_current_media(&s->app);
  if (item == NULL) {
    if (s->playing_key[0] != '\0') {
      mpx_console_stop_media(s, media, MPX_OK);
    }
    return;
  }

  MpxStatus st = MPX_OK;
  if (strcmp(item->rating_key, s->playing_key) != 0) {
    if (s->playing_key[0] != '\0') {
      mpx_console_stop_media(s, media, MPX_OK);
    }
    st = mpx_plex_start_playback(&s->plex, media, item->rating_key, item->kind,
                                 s->app.player_pos_ms);
    printf("MPX_MEDIA open=%d key=%s\n", (int)st, item->rating_key);
    if (st != MPX_OK) {
      (void)mpx_app_set_screen(&s->app, MPX_SCREEN_HOME);
      return;
    }
    memcpy(s->playing_key, item->rating_key, sizeof(s->playing_key));
    s->playing_dur_ms = item->duration_ms != 0u ? item->duration_ms : 1u;
    s->next_timeline_ms = now_ms;
  } else if ((pressed & (MPX_BTN_LEFT | MPX_BTN_RIGHT)) != 0u) {
    st = media->seek_ms(media->ctx, s->app.player_pos_ms);
  }

  if (st == MPX_OK && player->state == MPX_PLAYER_PLAYING &&
      s->app.player_paused) {
    st = media->pause(media->ctx);
  } else if (st == MPX_OK && player->state == MPX_PLAYER_PAUSED &&
             !s->app.player_paused) {
    st = media->play(media->ctx);
  }
  if (st == MPX_OK && (player->state == MPX_PLAYER_PLAYING ||
                       player->state == MPX_PLAYER_OPEN)) {
    st = mpx_player_step(player, MPX_CONSOLE_FRAME_MS);
  }
  if (st == MPX_OK) {
    st = media->get_position_ms(media->ctx, &s->app.player_pos_ms);
  }
  if (st == MPX_OK && player->state != MPX_PLAYER_ENDED &&
      now_ms >= s->next_timeline_ms) {
    MpxStatus tl = mpx_plex_report_timeline(
        &s->plex, s->playing_key, s->app.player_paused ? "paused" : "playing",
        s->app.player_pos_ms, s->playing_dur_ms);
    if (tl != MPX_OK) {
      printf("MPX_PLEX timeline=%d\n", (int)tl);
    }
    s->next_timeline_ms = now_ms + MPX_CONSOLE_TIMELINE_MS;
  }
  if (st != MPX_OK || player->state == MPX_PLAYER_ENDED) {
    mpx_console_stop_media(s, media, st);
    (void)mpx_app_set_screen(&s->app, MPX_SCREEN_HOME);
  }
}

static inline void mpx_console_update_room(MpxConsoleAppState *s,
                                           const MpxAppConfig *cfg,
                                           uint64_t now_ms) {
  bool in_room = s->app.screen == MPX_SCREEN_ROOM;
  if (!in_room) {
    if (s->plex.ws_connected) {
      printf("MPX_SYNC close=%d\n", (int)mpx_plex_ws_close(&s->plex));
    }
    return;
  }
  if (!s->plex.ws_connected && now_ms >= s->next_ws_retry_ms) {
    if (s->app.room_code[0] == '\0') {
      snprintf(s->app.room_code, sizeof(s->app.room_code), "%s",
               cfg->local_device_id);
    }
    MpxStatus st = mpx_plex_ws_connect(&s->plex, s->app.room_code);
    printf("MPX_SYNC connect=%d room=%s\n", (int)st, s->app.room_code);
    s->next_ws_retry_ms = now_ms + MPX_CONSOLE_WS_RETRY_MS;
    s->ws_last_paused = s->app.player_paused;
  }
  if (!s->plex.ws_connected) {
    return;
  }
  if (s->app.player_paused != s->ws_last_paused) {
    s->ws_last_paused = s->app.player_paused;
    MpxStatus st =
        mpx_plex_ws_send_state(&s->plex, ++s->ws_command_id,
                               s->app.player_pos_ms, s->app.player_paused);
    if (st != MPX_OK) {
      printf("MPX_SYNC send=%d\n", (int)st);
      return;
    }
  }
  /* Drain a bounded number of frames per video frame. */
  for (int i = 0; i < 4 && s->plex.ws_connected; ++i) {
    MpxSyncEvent evt;
    MpxStatus st = mpx_plex_ws_poll(&s->plex, now_ms, &evt);
    if (st == MPX_OK) {
      (void)mpx_app_apply_remote_sync(&s->app, &evt);
      continue;
    }
    if (st != MPX_ERR_INCOMPLETE) {
      printf("MPX_SYNC poll=%d\n", (int)st);
      if (s->plex.ws_connected) {
        (void)mpx_plex_ws_close(&s->plex);
      }
    }
    break;
  }
}

static inline void mpx_console_tick(MpxConsoleAppState *s, MpxInputState input,
                                    uint64_t now_ms) {
  if (s->link != MPX_CONSOLE_LINK_PIN) {
    (void)mpx_app_tick(&s->app, &input, now_ms);
    return;
  }
  /* Never let the PIN screen's Continue action approve a live PIN locally. */
  bool accept = (input.buttons_pressed & MPX_BTN_ACCEPT) != 0u;
  input.buttons_pressed &= ~(uint32_t)MPX_BTN_ACCEPT;
  (void)mpx_app_tick(&s->app, &input, now_ms);
  if (accept && s->app.pin_focus_idx == 1u) {
    if (mpx_console_request_pin(s) != MPX_OK) {
      printf("MPX_PLEX keeping_previous_pin\n");
    }
  } else if (accept ||
             (s->app.perf.frame_index != 0u &&
              s->app.perf.frame_index % MPX_CONSOLE_PIN_POLL_FRAMES == 0u)) {
    mpx_console_poll_pin(s);
  }
}

static inline int mpx_console_app_run(MpxPlatformHal *hal,
                                      MpxMediaPlayer *player,
                                      const MpxAppConfig *cfg,
                                      const char *server_url_opt) {
  MpxConsoleAppState *s = &mpx_console_state;
  if (hal == NULL || player == NULL || cfg == NULL ||
      hal->media.ctx != player || mpx_app_init(&s->app, cfg, 0u) != MPX_OK) {
    return 1;
  }
  MpxStatus st = mpx_console_connect(s, hal, cfg, server_url_opt);
  if (st != MPX_OK) {
    mpx_console_go_offline(s, st);
  }

  char perf_buf[384];
  uint64_t frame_ms = 0u;
#ifdef MPX_CONSOLE_APP_MAX_FRAMES
  for (uint64_t frame = 0u; frame < (uint64_t)(MPX_CONSOLE_APP_MAX_FRAMES);
       ++frame, frame_ms += MPX_CONSOLE_FRAME_MS) {
#else
  for (;; frame_ms += MPX_CONSOLE_FRAME_MS) {
#endif
    MpxInputState input = {0};
    if (hal->input.poll(hal->input.ctx, &input) != MPX_OK) {
      memset(&input, 0, sizeof(input));
    }
    mpx_console_tick(s, input, frame_ms);
    if (s->link == MPX_CONSOLE_LINK_ONLINE) {
      mpx_console_update_media(s, &hal->media, player, input.buttons_pressed,
                               frame_ms);
      mpx_console_update_room(s, cfg, frame_ms);
    }

    MpxRect vp;
    if (hal->gfx.begin_frame(hal->gfx.ctx, &vp) == MPX_OK) {
#ifdef MPX_CONSOLE_APP_BEFORE_RENDER
      MPX_CONSOLE_APP_BEFORE_RENDER(&s->app);
#endif
      if (mpx_app_render(&s->app, &s->drawlist, 16683u) == MPX_OK) {
        (void)hal->gfx.submit_drawlist(hal->gfx.ctx, &s->drawlist);
      }
      (void)hal->gfx.end_frame(hal->gfx.ctx);
    }
    if (s->app.perf.frame_index % 60u == 0u &&
        mpx_app_format_perf_json(&s->app, perf_buf, sizeof(perf_buf), NULL) ==
            MPX_OK) {
      printf("%s\n", perf_buf);
    }
  }
#ifdef MPX_CONSOLE_APP_MAX_FRAMES
  if (s->playing_key[0] != '\0') {
    mpx_console_stop_media(s, &hal->media, MPX_OK);
  }
  if (s->plex.ws_connected) {
    (void)mpx_plex_ws_close(&s->plex);
  }
  printf("MPX_CONSOLE exit link=%d screen=%d frames=%" PRIu64 "\n",
         (int)s->link, (int)s->app.screen, s->app.perf.frame_index);
  return 0;
#endif
}

#endif /* MPX_CONSOLE_APP_H */
