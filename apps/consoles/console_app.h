#ifndef MPX_CONSOLE_APP_H
#define MPX_CONSOLE_APP_H

/*
 * Shared zero-malloc live app runner for the non-GX console entry points.
 * Include from exactly one translation unit (the console main.c). The run
 * loop uses the static mpx_console_state; host tests may drive several
 * MpxConsoleAppState instances through start/frame/finish directly.
 *
 * Boot order:
 *   [MPX_ENABLE_TLS: Mbed TLS onto net_ctx->tls_ops] -> GET /identity (no
 *   token) -> load server-bound token -> catalog (401 or no token -> PIN
 *   auth) -> offline demo only when unreachable.
 * Loop: input -> app tick -> HLS step + /:/timeline -> Watch Together room
 * (the room whose sourceUri matches the playing or focused title, discovered
 * or created over together.plex.tv /rooms, then SyncPlay WS; remote state
 * drives seek/rate/pause on the media player) -> render -> MPX_PERF every 60
 * frames. Times come from mpx_console_now_us().
 *
 * Endpoints are compile-time expressions (MPX_PLEX_SERVER_URL,
 * MPX_PLEX_AUTH_URL, MPX_PLEX_TOGETHER_URL, MPX_PLEX_SYNCPLAY_URL) or the
 * server_url_opt argument. A custom MPX_PLEX_AUTH_URL is treated as a local
 * emulator, so Together and SyncPlay default to the same origin. On POSIX the
 * MPX_PLEX_TOGETHER_URL and MPX_PLEX_SYNCPLAY_URL environment variables
 * override both at runtime. Without a server URL the runner authenticates by
 * PIN and discovers a server via plex.tv. With MPX_ENABLE_TLS, POSIX hosts
 * trust the system CA bundle and other targets the embedded roots in
 * mpx_ca_bundle.h; on POSIX MPX_CONSOLE_CA_PEM (inline PEM) or
 * MPX_CONSOLE_CA_FILE (path) replaces them.
 * Define MPX_CONSOLE_APP_MAX_FRAMES to bound the loop for host smoke tests.
 * Define MPX_CONSOLE_APP_BEFORE_RENDER(app) before including this header to
 * adjust the app after begin_frame (e.g. Switch docked/handheld tier).
 * POSIX targets must define _POSIX_C_SOURCE before their first include.
 */
#include "console_artwork.h"
#include "mpx_app.h"
#include "mpx_player.h"
#include "mpx_plex.h"
#include "mpx_sock_hal.h"
#ifdef MPX_ENABLE_TLS
#include "mpx_tls_mbedtls.h"
#endif

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32) && !defined(NXDK)
#include <windows.h>
#define MPX_CONSOLE_CLOCK_WIN32
#elif defined(__unix__) || defined(__APPLE__) || defined(__SWITCH__) ||        \
    defined(__ORBIS__) || defined(__PROSPERO__)
#include <time.h>
#define MPX_CONSOLE_POSIX
#ifndef CLOCK_MONOTONIC
#error                                                                         \
    "console_app.h needs CLOCK_MONOTONIC: define _POSIX_C_SOURCE 200809L before any include"
#endif
#endif

/* A custom auth origin is a local emulator that also serves Watch Together
 * and SyncPlay. */
#ifdef MPX_PLEX_AUTH_URL
#ifndef MPX_PLEX_TOGETHER_URL
#define MPX_PLEX_TOGETHER_URL MPX_PLEX_AUTH_URL
#endif
#ifndef MPX_PLEX_SYNCPLAY_URL
#define MPX_PLEX_SYNCPLAY_URL MPX_PLEX_AUTH_URL
#endif
#else
#define MPX_PLEX_AUTH_URL "https://plex.tv"
#endif
#ifndef MPX_PLEX_TOGETHER_URL
#define MPX_PLEX_TOGETHER_URL "https://together.plex.tv"
#endif
#ifndef MPX_PLEX_SYNCPLAY_URL
#define MPX_PLEX_SYNCPLAY_URL "https://syncplay.plex.tv"
#endif

enum {
  /* One 59.94 Hz frame, used only where no monotonic clock exists. */
  MPX_CONSOLE_NOMINAL_FRAME_US = 16683,
  /* Bounds one player step after a stall; SyncPlay corrects the rest. */
  MPX_CONSOLE_MAX_STEP_MS = 250,
  MPX_CONSOLE_PIN_POLL_FRAMES = 60,
  MPX_CONSOLE_TIMELINE_MS = 10000,
  MPX_CONSOLE_WS_RETRY_MS = 5000,
  MPX_CONSOLE_STOP_RETRY_MS = 5000,
  MPX_CONSOLE_CA_PEM_MAX = 16384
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
  MpxConsoleArtwork artwork;
  uint8_t plex_io[65536];
  MpxMediaPlayer *player;
  MpxConsoleLink link;
  /* uses_discovery: the server came from /api/v2/resources, so a 401 must
   * rediscover it after the new PIN to refresh its accessToken. */
  bool uses_discovery, discover_after_pin;
  /* Configured origins; a room may advertise a trusted SyncPlay origin. */
  char together_url[256], syncplay_url[256];
  char playing_key[16];
  uint64_t playing_dur_ms, next_timeline_ms, next_ws_retry_ms;
  uint64_t next_stop_retry_ms;
  /* Monotonic clock: origin, previous frame, app time and last frame time. */
  uint64_t clock_origin_us, last_frame_us, now_ms;
  uint32_t frame_time_us;
  /* SyncPlay: the last local claim sent, seek command id and pause state. */
  uint64_t ws_sent_command, ws_seek_command;
  bool ws_last_paused;
  bool ws_last_ready_sent;
  bool ws_ready_announced;
  /* The room app.sync belongs to. Survives reconnects; leaving or a 401 clears
   * it. Unacknowledged claims roll back on disconnect. */
  char room_sync_code[MPX_APP_ROOM_CODE_MAX];
  char room_source_uri[256];
  /* SyncPlay diagnostics: frames sent and remote corrections applied. */
  uint64_t ws_states_sent, sync_hard_seeks, sync_soft_nudges;
#ifdef MPX_ENABLE_TLS
  MpxMbedTlsContext tls;
  MpxTlsOps tls_ops;
  bool tls_ready;
  char tls_ca_pem[MPX_CONSOLE_CA_PEM_MAX];
#endif
} MpxConsoleAppState;

static MpxConsoleAppState mpx_console_state;

/* Microseconds from an arbitrary monotonic origin. Targets without an OS
 * clock advance one nominal frame per call so timing stays bounded. */
static inline uint64_t mpx_console_now_us(void) {
  static uint64_t last_us;
#if defined(MPX_CONSOLE_POSIX)
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0 && ts.tv_sec >= 0 &&
      ts.tv_nsec >= 0) {
    uint64_t now = (uint64_t)ts.tv_sec * UINT64_C(1000000) +
                   (uint64_t)ts.tv_nsec / UINT64_C(1000);
    last_us = now > last_us ? now : last_us;
    return last_us;
  }
  last_us += MPX_CONSOLE_NOMINAL_FRAME_US;
  return last_us;
#elif defined(MPX_CONSOLE_CLOCK_WIN32)
  uint64_t now = (uint64_t)GetTickCount64() * UINT64_C(1000);
  last_us = now > last_us ? now : last_us;
  return last_us;
#else
  last_us += MPX_CONSOLE_NOMINAL_FRAME_US;
  return last_us;
#endif
}

#ifdef MPX_ENABLE_TLS
/* MPX_ERR_NOT_FOUND means no override: mpx_tls_mbedtls_init(NULL, 0) uses
 * the system CA bundle on POSIX and the embedded mpx_ca_bundle.h roots
 * elsewhere. A broken override is an error rather than a silent fallback. */
static inline MpxStatus mpx_console_load_ca(MpxConsoleAppState *s,
                                            size_t *out_len) {
  *out_len = 0u;
#if defined(MPX_CONSOLE_POSIX)
  const char *pem = getenv("MPX_CONSOLE_CA_PEM");
  if (pem != NULL && pem[0] != '\0') {
    size_t n = strlen(pem);
    if (n >= sizeof(s->tls_ca_pem)) {
      return MPX_ERR_BUFFER_TOO_SMALL;
    }
    memcpy(s->tls_ca_pem, pem, n + 1u);
    *out_len = n + 1u;
    return MPX_OK;
  }
  const char *path = getenv("MPX_CONSOLE_CA_FILE");
  if (path != NULL && path[0] != '\0') {
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
      return MPX_ERR_IO;
    }
    size_t n = fread(s->tls_ca_pem, 1u, sizeof(s->tls_ca_pem) - 1u, file);
    bool complete = feof(file) != 0 && ferror(file) == 0;
    (void)fclose(file);
    if (!complete || n == 0u) {
      return n == 0u ? MPX_ERR_IO : MPX_ERR_BUFFER_TOO_SMALL;
    }
    s->tls_ca_pem[n] = '\0';
    *out_len = n + 1u;
    return MPX_OK;
  }
#else
  (void)s;
#endif
  return MPX_ERR_NOT_FOUND;
}

/* Attach before the first request so every request can use https/wss. */
static inline MpxStatus mpx_console_attach_tls(MpxConsoleAppState *s,
                                               MpxSockNetContext *net_ctx) {
  size_t len = 0u;
  MpxStatus st = mpx_console_load_ca(s, &len);
  bool override = st == MPX_OK;
  if (st == MPX_ERR_NOT_FOUND) {
    st = MPX_OK;
  }
  if (st == MPX_OK) {
    st = mpx_tls_mbedtls_init(&s->tls,
                              override ? (const uint8_t *)s->tls_ca_pem : NULL,
                              len, &s->tls_ops);
  }
  printf("MPX_TLS init=%d ca=%s\n", (int)st, override ? "override" : "default");
  if (st != MPX_OK) {
    printf("MPX_TLS https/wss unavailable; http/ws endpoints still work\n");
    return st;
  }
  s->tls_ready = true;
  net_ctx->tls_ops = &s->tls_ops;
  return MPX_OK;
}
#endif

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
    MpxStatus hub = mpx_plex_load_continue_watching(&s->plex, &s->app);
    if (hub != MPX_OK)
      printf("MPX_PLEX continue_watching=%d\n", (int)hub);
    if (hub == MPX_ERR_UNAUTHORIZED)
      st = hub;
  }
  if (st == MPX_OK) {
    s->link = MPX_CONSOLE_LINK_ONLINE;
    mpx_artwork_begin(&s->artwork, &s->app);
  } else if (st == MPX_ERR_UNAUTHORIZED) {
    /* The client already deleted the rejected server-bound token. */
    printf("MPX_PLEX unauthorized -> PIN recovery\n");
    s->discover_after_pin = s->uses_discovery;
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

static inline MpxStatus mpx_console_set_origin(char out[256], const char *env,
                                               const char *fallback) {
  const char *url = fallback;
#if defined(MPX_CONSOLE_POSIX)
  const char *value = getenv(env);
  if (value != NULL && value[0] != '\0') {
    url = value;
  }
#else
  (void)env;
#endif
  int n = snprintf(out, 256u, "%s", url);
  return n >= 0 && n < 256 ? MPX_OK : MPX_ERR_BUFFER_TOO_SMALL;
}

static inline MpxStatus mpx_console_configure(MpxConsoleAppState *s,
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
  MpxStatus st = mpx_console_set_origin(
      s->together_url, "MPX_PLEX_TOGETHER_URL", MPX_PLEX_TOGETHER_URL);
  if (st == MPX_OK) {
    st = mpx_console_set_origin(s->syncplay_url, "MPX_PLEX_SYNCPLAY_URL",
                                MPX_PLEX_SYNCPLAY_URL);
  }
  if (st == MPX_OK) {
    st = mpx_plex_init(&s->plex, hal->net, hal->storage, MPX_PLEX_AUTH_URL,
                       cfg->local_device_id, s->plex_io, sizeof(s->plex_io));
  }
  if (st == MPX_OK) {
    st = mpx_plex_set_endpoints(&s->plex, MPX_PLEX_AUTH_URL, base,
                                s->syncplay_url);
  }
  s->uses_discovery = server == NULL;
  return st;
}

static inline MpxStatus mpx_console_connect(MpxConsoleAppState *s) {
  if (s->uses_discovery) {
    /* Tokens are bound to a machineIdentifier, so none can be loaded yet. */
    s->discover_after_pin = true;
    return mpx_console_request_pin(s);
  }
  /* Identity is unauthenticated and must precede any token access. */
  MpxStatus st = mpx_plex_check_identity(&s->plex);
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
  (void)media->get_position_ms(media->ctx, &pos);
  MpxStatus tl = mpx_plex_report_timeline(&s->plex, s->playing_key, "stopped",
                                          pos, s->playing_dur_ms);
  MpxStatus closed = media->close(media->ctx);
  printf("MPX_MEDIA stop=%d timeline=%d close=%d stop_pending=%d\n",
         (int)reason, (int)tl, (int)closed,
         mpx_console_stop_pending(s->player));
  if (closed == MPX_ERR_CAPACITY) {
    printf("MPX_MEDIA stop_queue_full slots=%d: a transcode stop could not be "
           "queued; the PMS must reap that session on its idle timeout\n",
           (int)MPX_PLAYER_MAX_PENDING_STOPS);
  }
  if (s->app.scrobble == MPX_SCROBBLE_DONE)
    mpx_app_apply_history(&s->app, s->playing_key, MPX_HISTORY_WATCHED);
  s->playing_key[0] = '\0';
  s->next_stop_retry_ms = s->now_ms + MPX_CONSOLE_STOP_RETRY_MS;
  return tl;
}

static inline void mpx_console_retry_stop(MpxConsoleAppState *s, bool force) {
  if (!mpx_console_stop_pending(s->player) ||
      (!force && s->now_ms < s->next_stop_retry_ms)) {
    return;
  }
  MpxStatus st = mpx_player_retry_stop(s->player);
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
  if ((s->app.room_code[0] != '\0' || s->room_sync_code[0] != '\0') &&
      s->plex.token[0] != '\0') {
    const char *code =
        s->app.room_code[0] != '\0' ? s->app.room_code : s->room_sync_code;
    (void)mpx_plex_leave_room(&s->plex, s->together_url, code);
  }
  s->room_sync_code[0] = '\0';
  s->ws_last_ready_sent = false;
  s->ws_ready_announced = false;
  if (s->uses_discovery) {
    s->discover_after_pin = true;
  }
  MpxStatus st = mpx_console_request_pin(s);
  if (st != MPX_OK) {
    mpx_console_go_offline(s, st);
  }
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
  MpxStatus tl = MPX_OK;
  if (s->playing_key[0] != '\0') {
    tl = mpx_console_stop_media(s, media, reason);
  }
  if (reason == MPX_ERR_UNAUTHORIZED || tl == MPX_ERR_UNAUTHORIZED) {
    mpx_console_handle_unauthorized(s);
    return;
  }
  (void)mpx_app_set_screen(&s->app, MPX_SCREEN_HOME);
}

/* Seeks the active title. In a Watch Together room the seek becomes a local
 * SyncPlay claim that mpx_console_update_room broadcasts. */
static inline MpxStatus mpx_console_seek(MpxConsoleAppState *s,
                                         MpxMediaHal *media,
                                         uint64_t target_ms) {
  if (s->playing_key[0] == '\0') {
    return MPX_ERR_INVALID_ARG;
  }
  MpxStatus st = media->seek_ms(media->ctx, target_ms);
  if (st != MPX_OK) {
    return st;
  }
  s->app.player_pos_ms = target_ms;
  if (s->app.screen == MPX_SCREEN_ROOM) {
    MpxSyncEvent evt = {.kind = MPX_SYNC_EVT_LOCAL_SEEK,
                        .now_ms = s->now_ms,
                        .position_ms = target_ms};
    (void)mpx_sync_apply(&s->app.sync, &evt);
    s->ws_seek_command = s->app.sync.command_id;
  }
  return MPX_OK;
}

static inline void mpx_console_update_media(MpxConsoleAppState *s,
                                            MpxMediaHal *media,
                                            uint32_t pressed,
                                            uint32_t step_ms) {
  MpxMediaPlayer *player = s->player;
  const MpxCatalogItem *item = mpx_console_current_media(&s->app);
  if (item == NULL) {
    if (s->playing_key[0] != '\0') {
      (void)mpx_console_end_media(s, media);
    }
    return;
  }

  MpxStatus st = MPX_OK;
  if (strcmp(item->rating_key, s->playing_key) != 0) {
    if (s->playing_key[0] != '\0' && mpx_console_end_media(s, media)) {
      return;
    }
    MpxStatus markers = mpx_plex_prepare_playback(&s->plex, &s->app, item);
    if (markers != MPX_OK)
      printf("MPX_PLEX markers=%d\n", (int)markers);
    if (markers == MPX_ERR_UNAUTHORIZED) {
      mpx_console_handle_unauthorized(s);
      return;
    }
    st = mpx_plex_start_playback(&s->plex, media, item->rating_key, item->kind,
                                 s->app.player_pos_ms);
    printf("MPX_MEDIA open=%d key=%s\n", (int)st, item->rating_key);
    if (st != MPX_OK) {
      mpx_console_media_failed(s, media, st);
      return;
    }
    memcpy(s->playing_key, item->rating_key, sizeof(s->playing_key));
    s->playing_dur_ms = item->duration_ms != 0u ? item->duration_ms : 1u;
    s->next_timeline_ms = s->now_ms;
  } else if (s->app.screen == MPX_SCREEN_PLAYER &&
             (s->app.marker_seek ||
              (pressed & (MPX_BTN_LEFT | MPX_BTN_RIGHT)))) {
    st = mpx_console_seek(s, media, s->app.player_pos_ms);
  } else if (s->app.screen == MPX_SCREEN_ROOM &&
             (pressed & (MPX_BTN_L1 | MPX_BTN_R1)) != 0u) {
    /* The D-pad navigates the room UI, so the shoulders seek 10 s (as on
     * GX). */
    uint64_t at = s->app.player_pos_ms;
    uint64_t target = (pressed & MPX_BTN_L1) != 0u
                          ? (at > 10000u ? at - 10000u : 0u)
                          : at + 10000u;
    if (s->playing_dur_ms > 1u && target > s->playing_dur_ms) {
      target = s->playing_dur_ms;
    }
    st = mpx_console_seek(s, media, target);
  }

  if (st == MPX_OK && player->state == MPX_PLAYER_PLAYING &&
      s->app.player_paused) {
    /* The elapsed interval preceded this input. A pause rolled back on
     * disconnect must not cost a full frame of playback on each retry. */
    if (s->app.screen == MPX_SCREEN_ROOM)
      st = mpx_player_step(player, step_ms);
    if (st == MPX_OK && player->state == MPX_PLAYER_PLAYING)
      st = media->pause(media->ctx);
  } else if (st == MPX_OK && player->state == MPX_PLAYER_PAUSED &&
             !s->app.player_paused) {
    st = media->play(media->ctx);
  }
  if (st == MPX_OK && (player->state == MPX_PLAYER_PLAYING ||
                       player->state == MPX_PLAYER_OPEN)) {
    st = mpx_player_step(player, step_ms);
  }
  if (st == MPX_OK) {
    st = media->get_position_ms(media->ctx, &s->app.player_pos_ms);
  }
  if (st == MPX_OK) {
    MpxStatus mark = mpx_plex_auto_scrobble(&s->plex, &s->app, item);
    if (mark != MPX_OK)
      printf("MPX_PLEX scrobble=%d\n", (int)mark);
    if (mark == MPX_ERR_UNAUTHORIZED)
      st = mark;
  }
  if (st == MPX_OK && player->state != MPX_PLAYER_ENDED &&
      s->now_ms >= s->next_timeline_ms) {
    MpxStatus tl = mpx_plex_report_timeline(
        &s->plex, s->playing_key, s->app.player_paused ? "paused" : "playing",
        s->app.player_pos_ms, s->playing_dur_ms);
    if (tl != MPX_OK) {
      printf("MPX_PLEX timeline=%d\n", (int)tl);
    }
    if (tl == MPX_ERR_UNAUTHORIZED) {
      /* The PMS rejected the token mid-playback: same recovery as the
       * player's own 401. */
      st = tl;
    }
    s->next_timeline_ms = s->now_ms + MPX_CONSOLE_TIMELINE_MS;
  }
  if (st != MPX_OK) {
    mpx_console_media_failed(s, media, st);
  } else if (player->state == MPX_PLAYER_ENDED &&
             !mpx_console_end_media(s, media)) {
    (void)mpx_app_set_screen(&s->app, MPX_SCREEN_HOME);
  }
}

/* Applies a remote SyncPlay State to the app and, while a title is open, to
 * the media player. Drift is measured against the player position, and
 * ws_last_paused follows so the change is never echoed back to the room. */
static inline MpxStatus mpx_console_apply_remote(MpxConsoleAppState *s,
                                                 MpxMediaHal *media,
                                                 MpxSyncEvent *evt) {
  MpxMediaPlayer *player = s->player;
  bool active = s->playing_key[0] != '\0' && player->state != MPX_PLAYER_IDLE;
  uint64_t local_ms = 0u;
  if (active && media->get_position_ms(media->ctx, &local_ms) == MPX_OK) {
    evt->has_local_position = true;
    evt->local_position_ms = local_ms;
  }
  MpxSyncOutcome out = mpx_app_apply_remote_sync(&s->app, evt);
  s->ws_last_paused = s->app.player_paused;
  if (!out.accepted || !active) {
    return MPX_OK;
  }
  MpxStatus st = MPX_OK;
  if (out.action == MPX_SYNC_ACTION_HARD_SEEK) {
    s->sync_hard_seeks++;
    st = media->seek_ms(media->ctx, out.position_ms);
    if (st == MPX_OK) {
      st = media->set_rate_milli(media->ctx, 1000);
    }
  } else if (out.action == MPX_SYNC_ACTION_SOFT_NUDGE) {
    s->sync_soft_nudges++;
    st = media->set_rate_milli(media->ctx, out.rate_milli);
  } else {
    /* Within tolerance: end any earlier nudge. */
    st = media->set_rate_milli(media->ctx, 1000);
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

/* The title a new room is for: the playing title, else the focused one. */
static inline const MpxCatalogItem *mpx_console_room_media(const MpxApp *app) {
  if (app->player_in_room && app->player_shelf < MPX_APP_SHELF_COUNT &&
      app->player_col < app->shelves[app->player_shelf].item_count) {
    return &app->shelves[app->player_shelf].items[app->player_col];
  }
  return mpx_app_focused_item(app);
}

/* Joins the account's Watch Together room for the current title over
 * /rooms, creating one when none matches its sourceUri, then sends SyncPlay
 * Hello, Set.file and List. A room other than room_sync_code starts SyncPlay
 * arbitration from commandId 0. Disconnects cleanly roll back unacknowledged
 * local claims so stale pre-disconnect claims are never blindly replayed over
 * newer room state. Each discovery resolves from the configured SyncPlay
 * origin, so an earlier room's advertised origin never leaks into the next
 * room. The advertised origin receives the account token, so an untrusted one
 * fails the join (mpx_plex_resolve_syncplay_url). */
static inline MpxStatus mpx_console_join_room(MpxConsoleAppState *s) {
  if (s->app.room_code[0] == '\0') {
    const MpxCatalogItem *item = mpx_console_room_media(&s->app);
    if (item == NULL) {
      return MPX_ERR_NOT_FOUND;
    }
    MpxPlexRoom room;
    char source_uri[sizeof(room.source_uri)];
    MpxStatus st = mpx_plex_build_source_uri(
        s->plex.machine_id, item->rating_key, source_uri, sizeof(source_uri));
    if (st != MPX_OK) {
      return st;
    }
    st = mpx_plex_discover_room_for_media(&s->plex, s->together_url, source_uri,
                                          &room);
    printf("MPX_SYNC room_discover=%d source=%s\n", (int)st, source_uri);
    if (st == MPX_ERR_NOT_FOUND) {
      st = mpx_plex_create_room_for_media(&s->plex, s->together_url,
                                          item->title, source_uri, &room);
      printf("MPX_SYNC room_create=%d\n", (int)st);
    }
    if (st != MPX_OK) {
      return st;
    }
    st = mpx_plex_set_endpoints(&s->plex, s->plex.auth_base_url,
                                s->plex.server_base_url, s->syncplay_url);
    char syncplay[sizeof(s->plex.syncplay_base_url)];
    if (st == MPX_OK) {
      st = mpx_plex_resolve_syncplay_url(&s->plex, room.syncplay_url, syncplay,
                                         sizeof(syncplay));
      printf("MPX_SYNC advertised_syncplay=%s resolve=%d\n",
             room.syncplay_url[0] != '\0' ? room.syncplay_url : "-", (int)st);
    }
    if (st == MPX_OK) {
      st = mpx_plex_set_endpoints(&s->plex, s->plex.auth_base_url,
                                  s->plex.server_base_url, syncplay);
    }
    if (st != MPX_OK) {
      return st;
    }
    snprintf(s->app.room_code, sizeof(s->app.room_code), "%s", room.code);
    snprintf(s->room_source_uri, sizeof(s->room_source_uri), "%s", source_uri);
    mpx_plex_apply_room_users(&room, &s->app, s->plex.client_id);
  }
  if (strcmp(s->app.room_code, s->room_sync_code) != 0) {
    MpxDriftConfig drift = s->app.sync.drift;
    MpxStatus st =
        mpx_sync_init(&s->app.sync, s->plex.client_id, 0u, s->app.player_paused,
                      s->app.player_pos_ms, s->now_ms, drift);
    if (st != MPX_OK) {
      return st;
    }
    s->ws_sent_command = 0u;
    s->ws_seek_command = 0u;
    snprintf(s->room_sync_code, sizeof(s->room_sync_code), "%s",
             s->app.room_code);
  }
  s->ws_last_ready_sent = false;
  s->ws_ready_announced = false;
  return mpx_plex_ws_connect_for_media(&s->plex, s->app.room_code,
                                       s->room_source_uri);
}

static inline void mpx_console_rollback_disconnect(MpxConsoleAppState *s) {
  mpx_sync_rollback_unacked(&s->app.sync);
  s->app.player_paused = s->app.sync.paused;
  s->ws_last_paused = s->app.sync.paused;
  s->ws_sent_command = s->app.sync.command_id;
  s->ws_seek_command = 0u;
  s->ws_last_ready_sent = false;
  s->ws_ready_announced = false;
  s->app.room_code[0] = '\0';
}

static inline void mpx_console_update_room(MpxConsoleAppState *s,
                                           MpxMediaHal *media) {
  bool in_room = s->app.screen == MPX_SCREEN_ROOM;
  if (!in_room) {
    char leave_code[MPX_APP_ROOM_CODE_MAX];
    snprintf(leave_code, sizeof(leave_code), "%s",
             s->app.room_code[0] != '\0' ? s->app.room_code
                                         : s->room_sync_code);
    if (s->plex.ws_connected) {
      printf("MPX_SYNC close=%d\n", (int)mpx_plex_ws_close(&s->plex));
    }
    if (leave_code[0] != '\0' && s->plex.token[0] != '\0') {
      MpxStatus lst =
          mpx_plex_leave_room(&s->plex, s->together_url, leave_code);
      printf("MPX_SYNC leave=%d room=%s\n", (int)lst, leave_code);
    }
    /* Rediscover on the next entry: the room may be gone by then. */
    s->app.room_code[0] = '\0';
    s->room_sync_code[0] = '\0';
    s->room_source_uri[0] = '\0';
    s->ws_last_ready_sent = false;
    s->ws_ready_announced = false;
    if (!s->app.is_demo_mode) {
      s->app.seat_count = 0u;
      s->app.local_seat_index = 0u;
    }
    return;
  }
  if (!s->plex.ws_connected && s->now_ms >= s->next_ws_retry_ms) {
    MpxStatus st = mpx_console_join_room(s);
    printf("MPX_SYNC connect=%d room=%s\n", (int)st,
           s->app.room_code[0] != '\0' ? s->app.room_code : "-");
    s->next_ws_retry_ms = s->now_ms + MPX_CONSOLE_WS_RETRY_MS;
    s->ws_last_paused = s->app.player_paused;
    if (st != MPX_OK) {
      s->app.room_code[0] = '\0';
    }
    if (st == MPX_ERR_UNAUTHORIZED) {
      mpx_console_media_failed(s, media, st);
      return;
    }
  }
  if (!s->plex.ws_connected) {
    return;
  }
  bool playback_ready =
      (s->player != NULL) &&
      (s->player->state == MPX_PLAYER_PLAYING ||
       s->player->state == MPX_PLAYER_PAUSED ||
       (s->player->state == MPX_PLAYER_OPEN &&
        (mpx_hls_ring_buffer_health_ms(&s->player->hls) >= 4000u ||
         s->player->hls.endlist)));
  if (s->app.local_seat_index < s->app.seat_count) {
    s->app.seats[s->app.local_seat_index].ready = playback_ready;
  }
  if (!s->ws_ready_announced || playback_ready != s->ws_last_ready_sent) {
    MpxStatus rst = mpx_plex_ws_send_ready(&s->plex, playback_ready);
    printf("MPX_SYNC ready=%d st=%d\n", (int)playback_ready, (int)rst);
    if (rst != MPX_OK) {
      if (!s->plex.ws_connected) {
        mpx_console_rollback_disconnect(s);
      }
      return;
    }
    s->ws_last_ready_sent = playback_ready;
    s->ws_ready_announced = true;
  }
  if (s->app.player_paused != s->ws_last_paused &&
      s->app.player_paused != s->app.sync.paused) {
    /* A local toggle that bypassed SyncPlay becomes a claim. */
    MpxSyncEvent evt = {.kind = s->app.player_paused ? MPX_SYNC_EVT_LOCAL_PAUSE
                                                     : MPX_SYNC_EVT_LOCAL_PLAY,
                        .now_ms = s->now_ms,
                        .position_ms = s->app.player_pos_ms};
    (void)mpx_sync_apply(&s->app.sync, &evt);
  }
  s->ws_last_paused = s->app.player_paused;
  /* Only local claims are sent, with the claim's commandId, so the room
   * accepts them and the echo is recognized as our own. */
  if (s->app.sync.authority == MPX_AUTH_CLAIMED &&
      s->app.sync.command_id != s->ws_sent_command) {
    bool do_seek = s->app.sync.command_id == s->ws_seek_command;
    s->app.sync.position_ms = s->app.player_pos_ms;
    s->app.sync.last_update_ms = s->now_ms;
    MpxStatus st = mpx_plex_ws_send_state_ex(
        &s->plex, s->app.sync.command_id, s->app.player_pos_ms,
        s->app.sync.paused, do_seek, s->now_ms);
    printf("MPX_SYNC send cmd=%" PRIu64 " pos=%" PRIu64
           " paused=%d seek=%d st=%d\n",
           s->app.sync.command_id, s->app.player_pos_ms,
           (int)s->app.sync.paused, (int)do_seek, (int)st);
    if (st != MPX_OK) {
      if (!s->plex.ws_connected) {
        mpx_console_rollback_disconnect(s);
      }
      return;
    }
    s->ws_sent_command = s->app.sync.command_id;
    s->ws_states_sent++;
  }
  /* Drain a bounded number of frames per video frame. */
  for (int i = 0; i < 4 && s->plex.ws_connected; ++i) {
    MpxSyncEvent evt;
    uint64_t at = 0u;
    bool measured = s->playing_key[0] != '\0' && s->player != NULL &&
                    s->player->state == MPX_PLAYER_PLAYING &&
                    media->get_position_ms(media->ctx, &at) == MPX_OK;
    mpx_plex_ws_set_local_position(&s->plex, measured, at);
    MpxStatus st =
        mpx_plex_ws_poll_room(&s->plex, &s->app, s->now_ms, &evt);
    if (st == MPX_OK) {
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
      /* Roll back unacked claims on disconnect and rediscover on reconnect. */
      mpx_console_rollback_disconnect(s);
    }
    break;
  }
}

static inline void mpx_console_tick(MpxConsoleAppState *s,
                                    MpxInputState input) {
  if (s->link != MPX_CONSOLE_LINK_PIN) {
    (void)mpx_app_tick(&s->app, &input, s->now_ms);
    if (s->link == MPX_CONSOLE_LINK_ONLINE && s->app.history_request) {
      MpxStatus st = mpx_plex_apply_detail_history(&s->plex, &s->app);
      if (st == MPX_ERR_UNAUTHORIZED)
        mpx_console_handle_unauthorized(s);
    } else if (s->link == MPX_CONSOLE_LINK_ONLINE &&
               s->app.library_pin_requested) {
      s->app.library_pin_status = mpx_plex_toggle_detail_pin(&s->plex, &s->app);
      if (s->app.library_pin_status == MPX_OK)
        (void)mpx_console_load_catalog(s);
    }
    return;
  }
  /* Never let the PIN screen's Continue action approve a live PIN locally. */
  bool accept = (input.buttons_pressed & MPX_BTN_ACCEPT) != 0u;
  input.buttons_pressed &= ~(uint32_t)MPX_BTN_ACCEPT;
  (void)mpx_app_tick(&s->app, &input, s->now_ms);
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

/* Initializes the app, attaches TLS (MPX_ENABLE_TLS) and connects. Network
 * failures fall back to the offline demo. Invalid configuration fails early. */
static inline MpxStatus
mpx_console_app_start(MpxConsoleAppState *s, MpxPlatformHal *hal,
                      MpxMediaPlayer *player, MpxSockNetContext *net_ctx,
                      const MpxAppConfig *cfg, const char *server_url_opt) {
  if (s == NULL || hal == NULL || player == NULL || net_ctx == NULL ||
      cfg == NULL || hal->media.ctx != player || hal->net.ctx != net_ctx) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(s, 0, sizeof(*s));
  s->player = player;
  MpxStatus st = mpx_app_init(&s->app, cfg, 0u);
  if (st == MPX_OK) {
    st = mpx_console_configure(s, hal, cfg, server_url_opt);
  }
  if (st != MPX_OK) {
    return st;
  }
#ifdef MPX_ENABLE_TLS
  (void)mpx_console_attach_tls(s, net_ctx);
#endif
  s->clock_origin_us = s->last_frame_us = mpx_console_now_us();
  st = mpx_console_connect(s);
  if (st != MPX_OK) {
    mpx_console_go_offline(s, st);
  }
  return MPX_OK;
}

static inline void mpx_console_app_frame(MpxConsoleAppState *s,
                                         MpxPlatformHal *hal,
                                         const MpxAppConfig *cfg,
                                         MpxInputState input, uint64_t now_us) {
  (void)cfg; /* Kept for entry-point compatibility. */
  uint64_t elapsed_us =
      now_us > s->last_frame_us ? now_us - s->last_frame_us : 0u;
  s->last_frame_us = now_us > s->last_frame_us ? now_us : s->last_frame_us;
  s->frame_time_us =
      elapsed_us > UINT32_MAX ? UINT32_MAX : (uint32_t)elapsed_us;
  uint64_t now_ms = (s->last_frame_us - s->clock_origin_us) / UINT64_C(1000);
  uint64_t delta_ms = now_ms - s->now_ms;
  s->now_ms = now_ms;
  uint32_t step_ms = delta_ms > MPX_CONSOLE_MAX_STEP_MS
                         ? (uint32_t)MPX_CONSOLE_MAX_STEP_MS
                         : (uint32_t)delta_ms;

  mpx_console_tick(s, input);
  if (s->link == MPX_CONSOLE_LINK_ONLINE) {
    mpx_console_update_media(s, &hal->media, input.buttons_pressed, step_ms);
  }
  if (s->link == MPX_CONSOLE_LINK_ONLINE) {
    mpx_console_update_room(s, &hal->media);
  }
  mpx_console_retry_stop(s, false);
  if (s->link == MPX_CONSOLE_LINK_ONLINE)
    mpx_artwork_step(&s->artwork, &s->app, &s->plex, &hal->gfx);

  MpxRect vp;
  if (hal->gfx.begin_frame(hal->gfx.ctx, &vp) == MPX_OK) {
#ifdef MPX_CONSOLE_APP_BEFORE_RENDER
    MPX_CONSOLE_APP_BEFORE_RENDER(&s->app);
#endif
    if (mpx_app_render(&s->app, &s->drawlist, s->frame_time_us) == MPX_OK) {
      (void)hal->gfx.submit_drawlist(hal->gfx.ctx, &s->drawlist);
    }
    (void)hal->gfx.end_frame(hal->gfx.ctx);
  }
  char perf_buf[384];
  if (s->app.perf.frame_index % 60u == 0u &&
      mpx_app_format_perf_json(&s->app, perf_buf, sizeof(perf_buf), NULL) ==
          MPX_OK) {
    printf("%s\n", perf_buf);
  }
}

/* Stops media (retrying a failed transcode stop once more) and leaves the
 * room. Call before the HAL shuts down its network stack. */
static inline void mpx_console_app_finish(MpxConsoleAppState *s,
                                          MpxPlatformHal *hal) {
  if (s->playing_key[0] != '\0') {
    (void)mpx_console_stop_media(s, &hal->media, MPX_OK);
  }
  mpx_console_retry_stop(s, true);
  if (s->plex.ws_connected) {
    (void)mpx_plex_ws_close(&s->plex);
  }
  if ((s->app.room_code[0] != '\0' || s->room_sync_code[0] != '\0') &&
      s->plex.token[0] != '\0') {
    const char *code =
        s->app.room_code[0] != '\0' ? s->app.room_code : s->room_sync_code;
    (void)mpx_plex_leave_room(&s->plex, s->together_url, code);
  }
  printf("MPX_CONSOLE exit link=%d screen=%d frames=%" PRIu64 "\n",
         (int)s->link, (int)s->app.screen, s->app.perf.frame_index);
}

/* Frees TLS. Call after the HAL shut down its socket context. */
static inline void mpx_console_app_release(MpxConsoleAppState *s) {
#ifdef MPX_ENABLE_TLS
  if (s->tls_ready) {
    mpx_tls_mbedtls_free(&s->tls);
    s->tls_ready = false;
  }
#else
  (void)s;
#endif
}

static inline int mpx_console_app_run(MpxPlatformHal *hal,
                                      MpxMediaPlayer *player,
                                      MpxSockNetContext *net_ctx,
                                      const MpxAppConfig *cfg,
                                      const char *server_url_opt) {
  MpxConsoleAppState *s = &mpx_console_state;
  if (mpx_console_app_start(s, hal, player, net_ctx, cfg, server_url_opt) !=
      MPX_OK) {
    return 1;
  }
#ifdef MPX_CONSOLE_APP_MAX_FRAMES
  for (uint64_t frame = 0u; frame < (uint64_t)(MPX_CONSOLE_APP_MAX_FRAMES);
       ++frame) {
#else
  for (;;) {
#endif
    MpxInputState input = {0};
    if (hal->input.poll(hal->input.ctx, &input) != MPX_OK) {
      memset(&input, 0, sizeof(input));
    }
    mpx_console_app_frame(s, hal, cfg, input, mpx_console_now_us());
  }
#ifdef MPX_CONSOLE_APP_MAX_FRAMES
  mpx_console_app_finish(s, hal);
  return 0;
#endif
}

#endif /* MPX_CONSOLE_APP_H */
