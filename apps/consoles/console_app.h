#ifndef MPX_CONSOLE_APP_H
#define MPX_CONSOLE_APP_H

/*
 * Shared zero-malloc live app runner for every console, GameCube and Wii
 * included. Include from exactly one translation unit (the console main.c, or
 * gx_app.c). The run loop uses the static mpx_console_state; host tests may
 * drive several MpxConsoleAppState instances through start/frame/finish
 * directly.
 *
 * Boot: [Mbed TLS onto net_ctx->tls_ops] -> GET /identity (no token) -> load
 * the server-bound token -> Home. No token, or a 401, asks for a PIN. The
 * offline catalog appears only when no server answers.
 * Frame: input -> app tick -> one loader step (mpx_loader.h) -> playback and
 * /:/timeline -> Watch Together -> one artwork upload -> render -> MPX_PERF
 * every 60 frames. While a request waits, the idle hook keeps drawing, so a
 * tune that takes ten seconds still shows a moving spinner and can be called
 * off with Back.
 *
 * Endpoints are compile-time expressions (MPX_PLEX_SERVER_URL,
 * MPX_PLEX_AUTH_URL, MPX_PLEX_TOGETHER_URL, MPX_PLEX_SYNCPLAY_URL) or the
 * server_url_opt argument. A custom MPX_PLEX_AUTH_URL is treated as a local
 * emulator, so Together and SyncPlay default to the same origin. On POSIX the
 * MPX_PLEX_AUTH_URL, MPX_PLEX_TOGETHER_URL and MPX_PLEX_SYNCPLAY_URL
 * environment variables override them at runtime. Without a server URL the runner authenticates by
 * PIN and discovers a server via plex.tv. With MPX_ENABLE_TLS, POSIX hosts
 * trust the system CA bundle and other targets the embedded roots in
 * mpx_ca_bundle.h; on POSIX MPX_CONSOLE_CA_PEM (inline PEM) or
 * MPX_CONSOLE_CA_FILE (path) replaces them. MPX_CONSOLE_EXTERNAL_TLS means the
 * platform attaches its own.
 * Define MPX_CONSOLE_APP_MAX_FRAMES to bound the loop for host smoke tests.
 * Define MPX_CONSOLE_APP_BEFORE_RENDER(app) before including this header to
 * adjust the app after begin_frame (e.g. Switch docked/handheld tier).
 * POSIX targets must define _POSIX_C_SOURCE before their first include.
 */
#include "console_artwork.h"
#include "mpx_app.h"
#include "mpx_console_io.h"
#include "mpx_loader.h"
#include "mpx_player.h"
#include "mpx_plex.h"
#include "mpx_sock_hal.h"
#if defined(MPX_ENABLE_TLS) && !defined(MPX_CONSOLE_EXTERNAL_TLS)
#define MPX_CONSOLE_TLS
#include "mpx_tls_mbedtls.h"
#endif

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32) && !defined(NXDK)
#include <windows.h>
#define MPX_CONSOLE_CLOCK_WIN32
#elif defined(__unix__) || defined(__APPLE__) || defined(__SWITCH__) ||        \
    defined(__ORBIS__) || defined(__PROSPERO__)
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
  MPX_CONSOLE_PIN_POLL_MS = 1000,
  MPX_CONSOLE_IDLE_FRAME_MS = 33,
  MPX_CONSOLE_TIMELINE_MS = 10000,
  /* A server that starts by converting 4K takes a while to its first segment.
   * Back calls it off sooner. */
  MPX_CONSOLE_OPEN_TIMEOUT_MS = 20000,
  /* A segment that is late: how often to ask, and when to stop asking. */
  MPX_CONSOLE_STALL_RETRY_MS = 1000,
  MPX_CONSOLE_STALL_MAX_MS = 30000,
  MPX_CONSOLE_WS_RETRY_MS = 5000,
  MPX_CONSOLE_STOP_RETRY_MS = 5000,
  MPX_CONSOLE_CA_PEM_MAX = 16384
};

typedef enum MpxConsoleLink {
  MPX_CONSOLE_LINK_OFFLINE = 0, /* demo catalog, no network calls */
  MPX_CONSOLE_LINK_PIN = 1,     /* waiting for PIN approval */
  MPX_CONSOLE_LINK_ONLINE = 2   /* live catalog and playback */
} MpxConsoleLink;

/* What a platform with its own decoders does differently. Every member is
 * optional. */
typedef struct MpxConsoleHooks {
  void *ctx;
  /* Instead of mpx_player_step, to pace decoded audio. */
  MpxStatus (*step_media)(void *ctx, uint32_t step_ms);
  /* A decoder failure ends playback like any other. */
  MpxStatus (*decoder_status)(void *ctx);
  /* Before a title opens and after it closes. */
  void (*reset_decoder)(void *ctx);
  uint64_t (*now_us)(void *ctx);
} MpxConsoleHooks;

typedef struct MpxConsoleAppState {
  MpxApp app;
  MpxDrawList drawlist;
  MpxPlexClient plex;
  MpxLoader loader;
  MpxConsoleArtwork artwork;
  uint8_t plex_io[65536];
  MpxMediaPlayer *player;
  MpxPlatformHal *hal;
  MpxConsoleHooks hooks;
  MpxConsoleLink link;
  /* uses_discovery: the server came from /api/v2/resources, so a 401 must
   * rediscover it after the new PIN to refresh its accessToken. */
  bool uses_discovery, discover_after_pin;
  bool has_utc_offset;
  /* Presses that arrived while a request was waiting. */
  uint32_t queued_buttons;
  uint64_t idle_frame_ms, next_pin_ms;
  /* Configured origins; a room may advertise a trusted SyncPlay origin. */
  char auth_url[256], together_url[256], syncplay_url[256];
  /* The server the next boot tries first. */
  char last_server[256];
  /* What is open: a rating key, or a tuned live session. */
  char playing_key[96];
  uint64_t playing_dur_ms, next_timeline_ms, next_ws_retry_ms;
  uint64_t next_stop_retry_ms;
  /* Playback waits for the server until stall_end_ms. 0 while it plays. */
  uint64_t stall_end_ms, next_stall_retry_ms;
  bool timeline_paused;
  bool opening; /* A picture is on its way, and Back calls it off. */
  /* Monotonic clock: origin, previous frame, app time and last frame time. */
  uint64_t clock_origin_us, last_frame_us, now_ms;
  uint32_t frame_time_us;
  /* SyncPlay: the last local claim sent and the one that was a seek. */
  uint64_t ws_sent_command, ws_seek_command;
  bool ws_last_ready_sent, ws_ready_announced;
  /* The room app.sync belongs to. Survives reconnects; leaving or a 401 clears
   * it. Unacknowledged claims roll back on disconnect. */
  char room_sync_code[MPX_APP_ROOM_CODE_MAX];
  /* SyncPlay diagnostics: frames sent and remote corrections applied. */
  uint64_t ws_states_sent, sync_hard_seeks, sync_soft_nudges;
#ifdef MPX_CONSOLE_TLS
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

#ifdef MPX_CONSOLE_TLS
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
  s->app.authenticated = false;
  s->link = MPX_CONSOLE_LINK_PIN;
  s->next_pin_ms = s->now_ms + MPX_CONSOLE_PIN_POLL_MS;
  return mpx_app_set_screen(&s->app, MPX_SCREEN_PIN_AUTH);
}

/* Shows Home, which fills in as the loader runs. Reading the libraries here
 * proves the token, so a refused one goes to the PIN instead of an empty
 * Home. */
static inline MpxStatus mpx_console_load_catalog(MpxConsoleAppState *s) {
  mpx_loader_reset(&s->loader, &s->app, s->together_url);
  mpx_app_art_reset(&s->app);
  MpxStatus st = mpx_plex_load_libraries(&s->plex, &s->app);
  printf("MPX_PLEX catalog=%d libraries=%u\n", (int)st,
         (unsigned)s->app.library_count);
  if (st == MPX_OK) {
    s->link = MPX_CONSOLE_LINK_ONLINE;
    return mpx_app_set_screen(&s->app, MPX_SCREEN_HOME);
  }
  s->app.authenticated = false;
  if (st == MPX_ERR_UNAUTHORIZED) {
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
  MpxStatus st = mpx_console_set_origin(s->auth_url, "MPX_PLEX_AUTH_URL",
                                        MPX_PLEX_AUTH_URL);
  if (st == MPX_OK) {
    st = mpx_console_set_origin(s->together_url, "MPX_PLEX_TOGETHER_URL",
                                MPX_PLEX_TOGETHER_URL);
  }
  const char *base = server != NULL ? server : s->auth_url;
  if (st == MPX_OK) {
    st = mpx_console_set_origin(s->syncplay_url, "MPX_PLEX_SYNCPLAY_URL",
                                MPX_PLEX_SYNCPLAY_URL);
  }
  if (st == MPX_OK) {
    st = mpx_plex_init(&s->plex, hal->net, hal->storage, s->auth_url,
                       cfg->local_device_id, s->plex_io, sizeof(s->plex_io));
  }
  if (st == MPX_OK) {
    st = mpx_plex_set_endpoints(&s->plex, s->auth_url, base,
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

/* The connection or the server failed, so the same request may work later. */
static inline bool mpx_console_transient(MpxStatus st) {
  return st == MPX_ERR_TIMEOUT || st == MPX_ERR_IO || st == MPX_ERR_PROTOCOL;
}

static inline void mpx_console_poll_pin(MpxConsoleAppState *s) {
  /* A token here means the PIN was approved, but what followed failed. */
  const bool approved = s->plex.token[0] != '\0';
  MpxStatus st = approved ? MPX_OK : mpx_plex_pin_poll(&s->plex);
  if (st == MPX_ERR_INCOMPLETE || mpx_console_transient(st)) {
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
    s->discover_after_pin = st != MPX_OK;
  }
  if (st == MPX_OK) {
    MpxStatus saved = mpx_plex_save_token(&s->plex);
    printf("MPX_PLEX approved credentials_save=%d\n", (int)saved);
    st = mpx_console_load_catalog(s);
  }
  /* The PIN page stays up and the next poll picks up where this one failed. */
  if (st != MPX_OK && !mpx_console_transient(st)) {
    mpx_console_go_offline(s, st);
  }
}

/* What should be open now: the title in the player, or in the lobby of a room
 * so everyone is ready when the host starts. */
static inline const char *mpx_console_wanted_media(const MpxApp *app) {
  if (app->is_demo_mode || app->playing.rating_key[0] == '\0') {
    return NULL;
  }
  bool lobby = app->screen == MPX_SCREEN_ROOM && app->room_linked;
  if (app->screen != MPX_SCREEN_PLAYER && !lobby) {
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
  (void)media->get_position_ms(media->ctx, &pos);
  /* Live sessions and titles that only waited in a lobby have no position to
   * remember. */
  bool watched = s->playing_dur_ms != 0u && s->playing_key[0] != '/';
  MpxStatus tl = MPX_OK;
  if (watched && s->plex.token[0] != '\0') {
    tl = mpx_plex_report_timeline(&s->plex, s->playing_key, "stopped", pos,
                                  s->playing_dur_ms);
  }
  MpxStatus closed = media->close(media->ctx);
  if (s->playing_key[0] == '/' && s->plex.token[0] != '\0') {
    tl = mpx_plex_end_live(&s->plex, s->playing_key);
  }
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
  if (s->app.scrobble == MPX_SCROBBLE_DONE)
    mpx_app_apply_history(&s->app, s->playing_key, MPX_HISTORY_WATCHED);
  else if (watched)
    mpx_app_apply_progress(&s->app, s->playing_key, pos);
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
  mpx_app_stop_player(&s->app);
  if (reason == MPX_ERR_CANCELLED) {
    return;
  }
  mpx_app_say(&s->app, "Playback stopped: the server ended the stream. Your "
                       "place is saved; try again.");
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
  const uint64_t from = app->player_pos_ms;
  if (!live && !reopen) {
    MpxStatus st = mpx_plex_prepare_playback(&s->plex, app);
    if (st != MPX_OK) {
      printf("MPX_PLEX markers=%d\n", (int)st);
    }
    if (st == MPX_ERR_UNAUTHORIZED) {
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
                                .burn_subtitles = !live && app->burn_subtitles};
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
    s->playing_dur_ms = 0u;
    s->next_timeline_ms = s->now_ms;
    s->stall_end_ms = 0u;
  }
  return st;
}

static inline MpxStatus mpx_console_idle(void *ctx);

/* Around opening and seeking, which wait for the server: the interface keeps
 * drawing its spinner. Nothing is being played meanwhile. */
static inline void mpx_console_wait(MpxConsoleAppState *s, bool begin) {
  const MpxNetHal *net = &s->hal->net;
  s->app.player_waiting = begin && s->app.screen == MPX_SCREEN_PLAYER;
  mpx_sock_set_idle(begin ? mpx_console_idle : NULL, begin ? s : NULL);
  if (net->set_timeout != NULL) {
    net->set_timeout(net->ctx, begin ? MPX_CONSOLE_OPEN_TIMEOUT_MS : 0u);
  }
}

/* Plays on by step_ms. At the live edge there may be nothing new yet, and any
 * segment can be late: hold the position and ask again for a while. */
static inline MpxStatus mpx_console_step_media(MpxConsoleAppState *s,
                                               uint32_t step_ms) {
  const bool stalled = s->stall_end_ms != 0u;
  if (stalled && s->now_ms < s->next_stall_retry_ms) {
    return MPX_OK;
  }
  if (stalled) {
    s->opening = s->app.screen == MPX_SCREEN_PLAYER;
    mpx_console_wait(s, true);
  }
  MpxStatus st = s->hooks.step_media != NULL
                     ? s->hooks.step_media(s->hooks.ctx, step_ms)
                     : mpx_player_step(s->player, step_ms);
  if (stalled) {
    mpx_console_wait(s, false);
    s->opening = false;
  }
  if (st != MPX_ERR_INCOMPLETE && st != MPX_ERR_TIMEOUT && st != MPX_ERR_IO) {
    s->stall_end_ms = 0u;
    return st;
  }
  if (!stalled) {
    s->stall_end_ms = s->now_ms + MPX_CONSOLE_STALL_MAX_MS;
  } else if (s->now_ms >= s->stall_end_ms) {
    return st;
  }
  printf("MPX_MEDIA waiting=%d\n", (int)st);
  s->next_stall_retry_ms = s->now_ms + MPX_CONSOLE_STALL_RETRY_MS;
  return MPX_OK;
}

static inline void mpx_console_update_media(MpxConsoleAppState *s,
                                            MpxMediaHal *media,
                                            uint32_t step_ms) {
  MpxMediaPlayer *player = s->player;
  MpxApp *app = &s->app;
  const char *key = mpx_console_wanted_media(app);
  if (key == NULL) {
    if (s->playing_key[0] != '\0') {
      (void)mpx_console_end_media(s, media);
    }
    app->player_reopen = false;
    return;
  }
  const bool watching = app->screen == MPX_SCREEN_PLAYER;
  const bool live = key[0] == '/';
  MpxStatus st = MPX_OK;
  if (strcmp(key, s->playing_key) != 0) {
    if (s->playing_key[0] != '\0' && mpx_console_end_media(s, media)) {
      return;
    }
    s->opening = watching;
    mpx_console_wait(s, true);
    st = mpx_console_open_media(s, media, key, false);
    mpx_console_wait(s, false);
    s->opening = false;
  } else if (app->player_reopen) {
    /* A new quality or track needs a new transcode from the same place. */
    st = media->get_position_ms(media->ctx, &app->player_pos_ms);
    if (st == MPX_OK) {
      mpx_console_wait(s, true);
      (void)media->close(media->ctx);
      st = mpx_console_open_media(s, media, key, true);
      mpx_console_wait(s, false);
    }
  } else if (watching && app->player_seek) {
    mpx_console_wait(s, true);
    st = media->seek_ms(media->ctx, app->player_pos_ms);
    mpx_console_wait(s, false);
    s->stall_end_ms = 0u;
    if (st == MPX_OK) {
      st = mpx_console_decoder_status(s);
    }
  }
  app->player_reopen = false;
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
  if (st == MPX_OK && player->state == MPX_PLAYER_PLAYING && paused) {
    st = media->pause(media->ctx);
  } else if (st == MPX_OK && player->state == MPX_PLAYER_PAUSED && !paused) {
    st = media->play(media->ctx);
  }
  if (st == MPX_OK && (player->state == MPX_PLAYER_PLAYING ||
                       player->state == MPX_PLAYER_OPEN)) {
    st = mpx_console_step_media(s, step_ms);
  } else {
    s->stall_end_ms = 0u;
  }
  if (st == MPX_OK) {
    st = mpx_console_decoder_status(s);
  }
  if (st == MPX_OK && watching) {
    app->player_waiting = s->stall_end_ms != 0u;
    st = media->get_position_ms(media->ctx, &app->player_pos_ms);
  }
  if (st == MPX_OK && watching && !live) {
    MpxStatus mark = mpx_plex_auto_scrobble(&s->plex, app, &app->playing);
    if (mark != MPX_OK) {
      printf("MPX_PLEX scrobble=%d\n", (int)mark);
    }
    if (mark == MPX_ERR_UNAUTHORIZED) {
      st = mark;
    }
  }
  if (st == MPX_OK && watching && !live && s->playing_dur_ms != 0u &&
      player->state != MPX_PLAYER_ENDED &&
      (s->now_ms >= s->next_timeline_ms ||
       s->timeline_paused != app->player_paused)) {
    s->timeline_paused = app->player_paused;
    MpxStatus tl = mpx_plex_report_timeline(
        &s->plex, s->playing_key, app->player_paused ? "paused" : "playing",
        app->player_pos_ms, s->playing_dur_ms);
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
  } else if (watching && player->state == MPX_PLAYER_ENDED &&
             !mpx_console_end_media(s, media)) {
    mpx_app_stop_player(app);
  }
}

/* Applies a remote SyncPlay State to the app and, in the player, to the media.
 * Drift is measured against the player position. The change is never echoed
 * back: only the viewer's own claims are sent. */
static inline MpxStatus mpx_console_apply_remote(MpxConsoleAppState *s,
                                                 MpxMediaHal *media,
                                                 MpxSyncEvent *evt) {
  MpxMediaPlayer *player = s->player;
  uint64_t local_ms = 0u;
  bool active = s->playing_key[0] != '\0' && player->state != MPX_PLAYER_IDLE;
  if (active && media->get_position_ms(media->ctx, &local_ms) == MPX_OK) {
    evt->has_local_position = true;
    evt->local_position_ms = local_ms;
  }
  MpxSyncOutcome out = mpx_app_apply_remote_sync(&s->app, evt);
  if (!out.accepted || !active || s->app.screen != MPX_SCREEN_PLAYER) {
    return MPX_OK;
  }
  MpxStatus st = MPX_OK;
  if (out.action == MPX_SYNC_ACTION_HARD_SEEK) {
    s->sync_hard_seeks++;
    st = media->seek_ms(media->ctx, out.position_ms);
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
  s->ws_seek_command = 0u;
  s->ws_ready_announced = false;
  s->app.room_linked = false;
}

static inline void mpx_console_close_room(MpxConsoleAppState *s) {
  if (s->plex.ws_connected) {
    printf("MPX_SYNC close=%d\n", (int)mpx_plex_ws_close(&s->plex));
  }
  if (s->room_sync_code[0] != '\0' && s->plex.token[0] != '\0') {
    MpxStatus st =
        mpx_plex_leave_room(&s->plex, s->together_url, s->room_sync_code);
    printf("MPX_SYNC leave=%d room=%s\n", (int)st, s->room_sync_code);
  }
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

static inline void mpx_console_update_room(MpxConsoleAppState *s,
                                           MpxMediaHal *media) {
  MpxApp *app = &s->app;
  if (!app->in_room) {
    if (s->plex.ws_connected || s->room_sync_code[0] != '\0') {
      mpx_console_close_room(s);
    }
    return;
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
    MpxStatus st = mpx_console_join_room(s);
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
  app->room_linked = true;
  const MpxMediaPlayer *player = s->player;
  bool ready = s->playing_key[0] != '\0' &&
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
  if (app->player_seek) {
    s->ws_seek_command = app->sync.command_id;
  }
  /* Only local claims are sent, with the claim's commandId, so the room
   * accepts them and the echo is recognized as our own. */
  if (app->sync.authority == MPX_AUTH_CLAIMED &&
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
  }
  /* Drain a bounded number of frames per video frame. */
  for (int i = 0; i < 4 && s->plex.ws_connected; ++i) {
    MpxSyncEvent evt;
    uint64_t at = 0u;
    bool measured = app->screen == MPX_SCREEN_PLAYER &&
                    player->state == MPX_PLAYER_PLAYING &&
                    media->get_position_ms(media->ctx, &at) == MPX_OK;
    mpx_plex_ws_set_local_position(&s->plex, measured, at);
    MpxStatus st = mpx_plex_ws_poll_room(&s->plex, app, s->now_ms, &evt);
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
      mpx_console_rollback_disconnect(s);
      app->room_code[0] = '\0';
    }
    break;
  }
}

static inline uint64_t mpx_console_time_us(const MpxConsoleAppState *s) {
  return s->hooks.now_us != NULL ? s->hooks.now_us(s->hooks.ctx)
                                 : mpx_console_now_us();
}

static inline void mpx_console_draw(MpxConsoleAppState *s) {
  MpxPlatformHal *hal = s->hal;
  MpxRect vp;
  if (hal->gfx.begin_frame(hal->gfx.ctx, &vp) != MPX_OK) {
    return;
  }
#ifdef MPX_CONSOLE_APP_BEFORE_RENDER
  MPX_CONSOLE_APP_BEFORE_RENDER(&s->app);
#endif
  const MpxMediaPlayer *player = s->player;
  s->app.perf.buffer_health_ms =
      player->segment_end_ms > player->position_ms &&
              player->state != MPX_PLAYER_IDLE
          ? (uint32_t)(player->segment_end_ms - player->position_ms)
          : 0u;
  if (mpx_app_render(&s->app, &s->drawlist, s->frame_time_us) == MPX_OK) {
    (void)hal->gfx.submit_drawlist(hal->gfx.ctx, &s->drawlist);
  }
  (void)hal->gfx.end_frame(hal->gfx.ctx);
}

/* Runs while a request waits: keeps the picture moving and collects presses
 * for the next frame. Back calls off a tune, a search for what to play, or a
 * title that is still opening. */
static inline MpxStatus mpx_console_idle(void *ctx) {
  MpxConsoleAppState *s = ctx;
  uint64_t now_ms =
      (mpx_console_time_us(s) - s->clock_origin_us) / UINT64_C(1000);
  if (now_ms < s->idle_frame_ms) {
    return MPX_OK;
  }
  s->idle_frame_ms = now_ms + MPX_CONSOLE_IDLE_FRAME_MS;
  MpxInputState input = {0};
  if (s->hal->input.poll(s->hal->input.ctx, &input) == MPX_OK) {
    s->queued_buttons |= input.buttons_pressed;
  }
  const MpxRequestKind kind = s->app.request.kind;
  if ((s->opening || kind == MPX_REQUEST_TUNE || kind == MPX_REQUEST_PLAY) &&
      (s->queued_buttons & MPX_BTN_BACK) != 0u) {
    s->queued_buttons = 0u;
    return MPX_ERR_CANCELLED;
  }
  s->app.now_ms = now_ms;
  mpx_console_draw(s);
  return MPX_OK;
}

static inline void mpx_console_browse(MpxConsoleAppState *s) {
  MpxLoaderEvent event = MPX_LOADER_NONE;
  /* Playback feeds the decoder between frames, so nothing may draw while it
   * waits. */
  bool draws = s->player->state == MPX_PLAYER_IDLE;
  if (draws) {
    mpx_sock_set_idle(mpx_console_idle, s);
  }
  MpxStatus st = mpx_loader_step(&s->loader, &s->plex, &s->app, &event);
  if (st == MPX_OK && event == MPX_LOADER_IDLE) {
    mpx_artwork_step(&s->artwork, &s->app, &s->plex, &s->hal->gfx);
  }
  mpx_sock_set_idle(NULL, NULL);
  if (st == MPX_ERR_UNAUTHORIZED) {
    /* Whatever is playing was opened with the same token. */
    mpx_console_media_failed(s, &s->hal->media, st);
  } else if (event == MPX_LOADER_TOKEN) {
    /* Another server or profile: its token is stored under its own name. */
    s->uses_discovery = true;
    printf("MPX_PLEX switched credentials_save=%d\n",
           (int)mpx_plex_save_token(&s->plex));
  } else if (event == MPX_LOADER_SIGNED_OUT) {
    s->discover_after_pin = s->uses_discovery;
    st = mpx_console_request_pin(s);
    if (st != MPX_OK) {
      mpx_console_go_offline(s, st);
    }
  }
}

/* Minutes between the console's own clock and UTC, for the guide. A POSIX
 * host knows its zone. A console's RTC is set to local time, so the difference
 * from the server's clock is the zone. */
static inline void mpx_console_find_zone(MpxConsoleAppState *s) {
  const uint32_t unix_s = mpx_app_unix_s(&s->app);
  if (s->has_utc_offset || unix_s == 0u) {
    return;
  }
  s->has_utc_offset = true;
  int64_t minutes = 0;
#if defined(MPX_CONSOLE_POSIX) && !defined(__DREAMCAST__)
  time_t now = (time_t)unix_s;
  struct tm local, utc;
  if (localtime_r(&now, &local) != NULL && gmtime_r(&now, &utc) != NULL) {
    minutes = (local.tm_hour - utc.tm_hour) * 60 + local.tm_min - utc.tm_min;
    int days = local.tm_year != utc.tm_year ? local.tm_year - utc.tm_year
                                            : local.tm_yday - utc.tm_yday;
    minutes += (int64_t)days * 1440;
  }
#elif defined(__GAMECUBE__) || defined(__WII__) || defined(__DREAMCAST__)
  int64_t behind = (int64_t)time(NULL) - (int64_t)unix_s;
  /* Zones are whole quarter hours, at most 14 hours away. Anything else is a
   * clock nobody set. */
  minutes = (behind + (behind < 0 ? -450 : 450)) / 900 * 15;
  if (minutes < -14 * 60 || minutes > 14 * 60) {
    minutes = 0;
  }
#endif
  s->app.utc_offset_min = (int32_t)minutes;
}

static inline void mpx_console_tick(MpxConsoleAppState *s,
                                    MpxInputState input) {
  input.buttons_pressed |= s->queued_buttons;
  s->queued_buttons = 0u;
  (void)mpx_app_tick(&s->app, &input, s->now_ms);
  if (s->link != MPX_CONSOLE_LINK_PIN) {
    return;
  }
  if ((input.buttons_pressed & MPX_BTN_ACCEPT) != 0u) {
    if (mpx_console_request_pin(s) != MPX_OK) {
      printf("MPX_PLEX keeping_previous_pin\n");
    }
  } else if (s->now_ms >= s->next_pin_ms) {
    s->next_pin_ms = s->now_ms + MPX_CONSOLE_PIN_POLL_MS;
    mpx_console_poll_pin(s);
  }
}

/* Frees TLS. Call after the HAL shut down its socket context. */
static inline void mpx_console_app_release(MpxConsoleAppState *s) {
#ifdef MPX_CONSOLE_TLS
  if (s->tls_ready) {
    mpx_tls_mbedtls_free(&s->tls);
    s->tls_ready = false;
  }
#else
  (void)s;
#endif
}

static inline MpxStatus
mpx_console_start_on(MpxConsoleAppState *s, MpxPlatformHal *hal,
                      MpxMediaPlayer *player, MpxSockNetContext *net_ctx,
                      const MpxAppConfig *cfg, const char *server_url_opt) {
  MpxConsoleHooks hooks = s != NULL ? s->hooks : (MpxConsoleHooks){0};
  if (s == NULL || hal == NULL || player == NULL || net_ctx == NULL ||
      cfg == NULL || hal->media.ctx != player || hal->net.ctx != net_ctx) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(s, 0, sizeof(*s));
  s->hooks = hooks; /* Set by the platform before starting. */
  s->player = player;
  s->hal = hal;
  MpxStatus st = mpx_app_init(&s->app, cfg, 0u);
  if (st == MPX_OK) {
    st = mpx_console_configure(s, hal, cfg, server_url_opt);
  }
  if (st != MPX_OK) {
    return st;
  }
#ifdef MPX_CONSOLE_TLS
  (void)mpx_console_attach_tls(s, net_ctx);
#endif
  s->clock_origin_us = s->last_frame_us = mpx_console_time_us(s);
  st = mpx_console_connect(s);
  if (st != MPX_OK) {
    mpx_console_go_offline(s, st);
  }
  return MPX_OK;
}

/* Initializes the app, attaches TLS (MPX_ENABLE_TLS) and connects. Network
 * failures fall back to the offline demo. Invalid configuration fails early.
 *
 * Without a configured server one is found through plex.tv, and tokens are
 * stored per server. Trying the last server first lets a boot skip the PIN. */
static inline MpxStatus
mpx_console_app_start(MpxConsoleAppState *s, MpxPlatformHal *hal,
                      MpxMediaPlayer *player, MpxSockNetContext *net_ctx,
                      const MpxAppConfig *cfg, const char *server_url_opt) {
#ifndef MPX_PLEX_SERVER_URL
  if (hal != NULL && hal->storage.read_blob != NULL &&
      (server_url_opt == NULL || server_url_opt[0] == '\0')) {
    char last[sizeof(s->last_server)];
    size_t len = 0u;
    if (hal->storage.read_blob(hal->storage.ctx, MPX_KV_LAST_SERVER_KEY,
                               (uint8_t *)last, sizeof(last) - 1u,
                               &len) == MPX_OK &&
        len > 0u) {
      last[len] = '\0';
      MpxStatus st = mpx_console_start_on(s, hal, player, net_ctx, cfg, last);
      if (st == MPX_OK && s->link != MPX_CONSOLE_LINK_OFFLINE) {
        /* From here on behave as if discovery had found it. */
        s->uses_discovery = true;
        s->discover_after_pin = s->link == MPX_CONSOLE_LINK_PIN;
        memcpy(s->last_server, last, len + 1u);
        printf("MPX_PLEX last_server=ok link=%d\n", (int)s->link);
        return st;
      }
      /* It moved or is off. Discovery can find its new address. Starting over
       * attaches TLS again, so let go of this one. */
      printf("MPX_PLEX last_server=unreachable\n");
      net_ctx->tls_ops = NULL;
      mpx_console_app_release(s);
    }
  }
#endif
  return mpx_console_start_on(s, hal, player, net_ctx, cfg, server_url_opt);
}

/* Keeps the server in use, found by discovery or chosen in the menu, for the
 * next boot. A failed write is not retried: it costs one more PIN. */
static inline void mpx_console_remember_server(MpxConsoleAppState *s) {
  const char *url = s->plex.server_base_url;
  if (!s->uses_discovery || s->link != MPX_CONSOLE_LINK_ONLINE ||
      s->hal->storage.write_blob == NULL || !strcmp(url, s->last_server)) {
    return;
  }
  snprintf(s->last_server, sizeof(s->last_server), "%s", url);
  MpxStatus st = s->hal->storage.write_blob(
      s->hal->storage.ctx, MPX_KV_LAST_SERVER_KEY, (const uint8_t *)url,
      strlen(url));
  printf("MPX_PLEX last_server_save=%d\n", (int)st);
}

static inline void mpx_console_app_frame(MpxConsoleAppState *s,
                                         MpxPlatformHal *hal,
                                         const MpxAppConfig *cfg,
                                         MpxInputState input, uint64_t now_us) {
  (void)cfg; /* Kept for entry-point compatibility. */
  s->hal = hal;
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
  mpx_console_remember_server(s);
  if (s->link == MPX_CONSOLE_LINK_ONLINE) {
    mpx_console_update_media(s, &hal->media, step_ms);
  }
  if (s->link == MPX_CONSOLE_LINK_ONLINE) {
    mpx_console_update_room(s, &hal->media);
  }
  if (s->link == MPX_CONSOLE_LINK_ONLINE) {
    mpx_console_browse(s);
    mpx_console_find_zone(s);
  }
  mpx_console_retry_stop(s, false);
  mpx_console_draw(s);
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
  mpx_console_close_room(s);
  printf("MPX_CONSOLE exit link=%d screen=%d frames=%" PRIu64 "\n",
         (int)s->link, (int)s->app.screen, s->app.perf.frame_index);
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
    mpx_console_app_frame(s, hal, cfg, input, mpx_console_time_us(s));
  }
#ifdef MPX_CONSOLE_APP_MAX_FRAMES
  mpx_console_app_finish(s, hal);
  return 0;
#endif
}

#endif /* MPX_CONSOLE_APP_H */
