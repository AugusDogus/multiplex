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
 * every 60 frames. While a request waits, the idle hook keeps the interface
 * running: it draws, takes presses, and plays on through what is buffered. A
 * press that leaves the page calls off what was loading for it.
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
 * Define MPX_CONSOLE_STEADY_HEIGHT where the best quality is more than the
 * console can play steadily. Playback then starts with the best one of at most
 * that many lines. Someone may still pick a better one.
 * Define MPX_CONSOLE_APP_MAX_FRAMES to bound the loop for host smoke tests.
 * POSIX targets must define _POSIX_C_SOURCE before their first include.
 */
/* The longest answer: a page of titles, or a picture. SD consoles, which say how
 * large a picture they take, ask for small ones. */
#ifdef MPX_ART_RGBA_BYTES
enum { MPX_CONSOLE_IO_BYTES = 64 * 1024 };
#else
enum { MPX_CONSOLE_IO_BYTES = 256 * 1024 };
#endif
#include "console_artwork.h"
#include "mpx_app.h"
#include "mpx_console_io.h"
#include "mpx_loader.h"
#include "mpx_player.h"
#include "mpx_plex.h"
#include "mpx_settings.h"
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
#ifdef __ORBIS__
/* The toolchain's headers number clocks as Linux does. The console's kernel is
 * FreeBSD, where 1 is the processor time this program has used. */
#undef CLOCK_MONOTONIC
#define CLOCK_MONOTONIC 4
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
  /* While something plays, most answers arrive before a frame is missed, and
   * drawing one would only keep the next segment waiting. */
  MPX_CONSOLE_IDLE_PLAYING_MS = 100,
  /* While a film is on screen. A picture lasts 42 ms, and drawing may take half
   * of that to decode it. With a longer rest every draw would find several to
   * decode, take longer still, and show only the last of them. */
  MPX_CONSOLE_IDLE_FILM_MS = 16,
  MPX_CONSOLE_TIMELINE_MS = 10000,
  /* A server that starts by converting 4K takes a while to its first segment.
   * Back calls it off sooner. */
  MPX_CONSOLE_OPEN_TIMEOUT_MS = 20000,
  /* A connection that says nothing for so long while the next segment is fetched
   * is taken for dead, as long as there is still something to play. */
  MPX_CONSOLE_QUIET_MS = 3000,
  /* One that keeps talking may take this long over it. */
  MPX_CONSOLE_AHEAD_TIMEOUT_MS = 15000,
  /* A segment that is late: how often to ask, and when to stop asking. */
  MPX_CONSOLE_STALL_RETRY_MS = 1000,
  MPX_CONSOLE_STALL_MAX_MS = 30000,
  MPX_CONSOLE_WS_RETRY_MS = 5000,
  MPX_CONSOLE_STOP_RETRY_MS = 5000,
  /* The sound queue and the hardware's buffers, with room to spare. */
  MPX_CONSOLE_HEAR_OUT_MS = 600,
  /* The offline demo looks for the server again this often, this long. */
  MPX_CONSOLE_OFFLINE_RETRY_MS = 10000,
  MPX_CONSOLE_OFFLINE_TIMEOUT_MS = 3000,
  /* A server that does not answer is tried again after this, then twice as
   * long each time up to the most. Each try also gives it longer to answer. */
  MPX_CONSOLE_REACH_MS = 3000,
  MPX_CONSOLE_REACH_MAX_MS = 60000,
  MPX_CONSOLE_REACH_TIMEOUT_MS = 10000,
  MPX_CONSOLE_REACH_TIMEOUT_MAX_MS = 20000,
  /* How long the network may take to come up before the card says so. */
  MPX_CONSOLE_NETWORK_MS = 15000,
  /* A segment later than this gets the spinner. */
  MPX_CONSOLE_LATE_MS = 500,
  MPX_CONSOLE_QUEUED_PRESSES = 8,
  MPX_CONSOLE_CA_PEM_MAX = 16384
};

typedef enum MpxConsoleLink {
  MPX_CONSOLE_LINK_OFFLINE = 0, /* demo catalog, no network calls */
  MPX_CONSOLE_LINK_PIN = 1,     /* waiting for PIN approval */
  MPX_CONSOLE_LINK_ONLINE = 2,  /* live catalog and playback */
  MPX_CONSOLE_LINK_WAITING = 3  /* signed in; the server has yet to answer */
} MpxConsoleLink;

/* What the interface may do while a request waits. */
typedef enum MpxConsoleWait {
  MPX_CONSOLE_WAIT_NONE = 0,
  MPX_CONSOLE_WAIT_QUEUE,  /* Draws; presses wait for the answer. */
  MPX_CONSOLE_WAIT_FINISH, /* Goes on as usual; the request still finishes. */
  MPX_CONSOLE_WAIT_PAGE,   /* Leaving the page calls the request off. */
  MPX_CONSOLE_WAIT_REACH,  /* So does choosing something else on the card. */
  MPX_CONSOLE_WAIT_MEDIA   /* So does no longer wanting what is opening. */
} MpxConsoleWait;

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
  /* Whether the network is up, on a console that brings it up beside the
   * interface. Nothing is asked of it before. */
  bool (*network_up)(void *ctx);
  /* What this console can play, best first, if its decoder sets the limit and
   * not its tier: see mpx_dc_media_qualities(). */
  MpxQuality qualities[MPX_APP_QUALITIES];
  size_t quality_count;
  /* The language this console is set to, such as "de", if it says. */
  const char *language;
  /* This console dims the screen by itself when nobody presses anything. Its HAL
   * then holds that off while mpx_player_shows_film(). */
  bool system_dims;
} MpxConsoleHooks;

/* What the next boot needs to find the server again and to say which one it is
 * waiting for, one a line under MPX_KV_LAST_SERVER_KEY. The token is stored
 * under the machine's own name. */
typedef struct MpxConsoleSaved {
  char url[256], machine[128];
  char server[MPX_APP_NAME_MAX], profile[MPX_APP_NAME_MAX];
  char network[8]; /* "local" or "remote", or nothing from before it was kept. */
} MpxConsoleSaved;

typedef struct MpxConsoleAppState {
  MpxApp app;
  MpxDrawList drawlist;
  MpxPlexClient plex;
  MpxLoader loader;
  MpxConsoleArtwork artwork;
  uint8_t plex_io[MPX_CONSOLE_IO_BYTES];
  MpxMediaPlayer *player;
  MpxPlatformHal *hal;
  MpxConsoleHooks hooks;
  MpxConsoleLink link;
  /* uses_discovery: the server came from /api/v2/resources, so a 401 must
   * rediscover it after the new PIN to refresh its accessToken. */
  bool uses_discovery, discover_after_pin;
  bool has_utc_offset;
  MpxConsoleWait wait;
  bool wait_plays; /* The request is not the player's, so it may play on. */
  bool wait_segment; /* It is for the next segment of what plays. */
  uint32_t wait_page;
  char wait_media[96];
  uint64_t wait_since_ms;
  /* Presses that arrived during MPX_CONSOLE_WAIT_QUEUE, oldest first. */
  uint32_t queued_presses[MPX_CONSOLE_QUEUED_PRESSES];
  size_t queued_count;
  /* A seek asked for while a request was waiting, and in which title. */
  bool late_seek;
  uint64_t late_seek_ms;
  char late_seek_key[MPX_APP_KEY_MAX];
  uint64_t idle_poll_ms, idle_draw_ms, next_pin_ms, next_offline_ms;
  /* Configured origins; a room may advertise a trusted SyncPlay origin. */
  char auth_url[256], together_url[256], syncplay_url[256];
  MpxConsoleSaved saved;
  unsigned reach_tries;
  /* What is open: a rating key, or a tuned live session. */
  char playing_key[96];
  bool playing_music;
  uint64_t playing_dur_ms, next_timeline_ms, next_ws_retry_ms;
  uint64_t next_stop_retry_ms;
  /* Playback waits for the server until stall_end_ms. 0 while it plays. */
  uint64_t stall_end_ms, next_stall_retry_ms;
  uint64_t next_ahead_ms; /* The next segment was not there yet. */
  /* A channel: how far the broadcast is ahead of now_ms, on the player's
   * clock, and the nearest to it that has been playing. */
  bool live_known;
  int64_t live_lead_ms;
  uint64_t live_nearest_ms;
  bool timeline_paused;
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
  /* GetTickCount64 moves in steps of 16 ms, which shows in a moving picture. */
  LARGE_INTEGER ticks, hz;
  (void)QueryPerformanceCounter(&ticks);
  (void)QueryPerformanceFrequency(&hz);
  const uint64_t t = (uint64_t)ticks.QuadPart, f = (uint64_t)hz.QuadPart;
  const uint64_t now = t / f * UINT64_C(1000000) + t % f * UINT64_C(1000000) / f;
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
#elif defined(MPX_CONSOLE_CA_HEADER)
  /* A C string literal, for a test build's throwaway CA. */
  static const char pem[] =
#include MPX_CONSOLE_CA_HEADER
      ;
  _Static_assert(sizeof(pem) <= sizeof(s->tls_ca_pem), "the test CA is too big");
  memcpy(s->tls_ca_pem, pem, sizeof(pem));
  *out_len = sizeof(pem);
  return MPX_OK;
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

static inline MpxStatus mpx_console_idle(void *ctx);

/* Consoles with a decoder run it when they draw the player. */
static inline bool mpx_console_shows_film(const MpxConsoleAppState *s) {
  return s->hooks.decoder_status != NULL && s->playing_key[0] != '\0' &&
         s->app.screen == MPX_SCREEN_PLAYER;
}

static inline void mpx_console_wait(MpxConsoleAppState *s, MpxConsoleWait wait) {
  s->wait = wait;
  s->wait_plays = s->wait_segment = false;
  s->wait_page = mpx_app_page_key(&s->app);
  s->wait_since_ms = s->app.now_ms;
  const uint64_t rest_ms = mpx_console_shows_film(s)
                               ? MPX_CONSOLE_IDLE_FRAME_MS
                               : MPX_CONSOLE_IDLE_PLAYING_MS;
  if (s->player != NULL && s->player->state == MPX_PLAYER_PLAYING &&
      s->idle_draw_ms < s->app.now_ms + rest_ms) {
    s->idle_draw_ms = s->app.now_ms + rest_ms;
  }
  mpx_sock_set_idle(wait != MPX_CONSOLE_WAIT_NONE ? mpx_console_idle : NULL,
                    wait != MPX_CONSOLE_WAIT_NONE ? s : NULL);
}

static inline void mpx_console_timeout(MpxConsoleAppState *s, uint32_t ms) {
  const MpxNetHal *net = &s->hal->net;
  if (net->set_timeout != NULL) {
    net->set_timeout(net->ctx, ms);
  }
}

static inline MpxStatus mpx_console_request_pin(MpxConsoleAppState *s) {
  mpx_console_wait(s, MPX_CONSOLE_WAIT_QUEUE);
  MpxStatus st = mpx_plex_pin_request(&s->plex);
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
  printf("MPX_PLEX pin_request=%d code=%s\n", (int)st,
         st == MPX_OK ? s->plex.pin_code : "-");
  if (st != MPX_OK) {
    return st;
  }
  memcpy(s->app.pin_code, s->plex.pin_code, sizeof(s->app.pin_code));
  s->app.authenticated = s->app.is_demo_mode = false;
  s->link = MPX_CONSOLE_LINK_PIN;
  s->next_pin_ms = s->now_ms + MPX_CONSOLE_PIN_POLL_MS;
  return mpx_app_set_screen(&s->app, MPX_SCREEN_PIN_AUTH);
}

/* Shows Home, which fills in as the loader runs. Reading the libraries here
 * proves the token, so a refused one never gets an empty Home. */
static inline MpxStatus mpx_console_open_home(MpxConsoleAppState *s,
                                              MpxConsoleWait wait) {
  mpx_loader_reset(&s->loader, &s->app, s->together_url);
  mpx_app_art_reset(&s->app);
  mpx_console_wait(s, wait);
  MpxStatus st = mpx_plex_load_libraries(&s->plex, &s->app);
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
  printf("MPX_PLEX catalog=%d libraries=%u\n", (int)st,
         (unsigned)s->app.library_count);
  if (st == MPX_OK) {
    s->link = MPX_CONSOLE_LINK_ONLINE;
    return mpx_app_set_screen(&s->app, MPX_SCREEN_HOME);
  }
  s->app.authenticated = false;
  return st;
}

static inline MpxStatus mpx_console_load_catalog(MpxConsoleAppState *s) {
  MpxStatus st = mpx_console_open_home(s, MPX_CONSOLE_WAIT_QUEUE);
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
  s->next_offline_ms = s->now_ms + MPX_CONSOLE_OFFLINE_RETRY_MS;
  (void)mpx_app_seed_demo(&s->app);
  mpx_app_say(&s->app, "Plex could not be reached, so this is a demo and nothing "
                       "in it plays. Multiplex keeps trying to connect.");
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
    s->plex.logos = cfg->tier != MPX_TIER_4;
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
  mpx_console_wait(s, MPX_CONSOLE_WAIT_QUEUE);
  MpxStatus st = mpx_plex_check_identity(&s->plex);
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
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

static inline bool mpx_console_network_up(const MpxConsoleAppState *s) {
  return s->hooks.network_up == NULL || s->hooks.network_up(s->hooks.ctx);
}

/* The server may have been switched on after the console. The demo stays usable
 * while it is looked for. */
static inline void mpx_console_retry_offline(MpxConsoleAppState *s) {
  if (s->plex.net.http_request == NULL || s->now_ms < s->next_offline_ms) {
    return;
  }
  s->next_offline_ms = s->now_ms + MPX_CONSOLE_OFFLINE_RETRY_MS;
  if (!mpx_console_network_up(s)) {
    return;
  }
  mpx_console_timeout(s, MPX_CONSOLE_OFFLINE_TIMEOUT_MS);
  mpx_console_wait(s, MPX_CONSOLE_WAIT_FINISH);
  MpxStatus st = s->uses_discovery ? mpx_plex_pin_request(&s->plex)
                                   : mpx_plex_check_identity(&s->plex);
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
  mpx_console_timeout(s, 0u);
  if (st == MPX_OK) {
    st = mpx_console_connect(s);
    printf("MPX_PLEX back_online=%d link=%d\n", (int)st, (int)s->link);
  }
  if (st != MPX_OK && !s->app.is_demo_mode) {
    mpx_console_go_offline(s, st);
  }
}

static inline void mpx_console_explain(MpxConsoleAppState *s, MpxStatus st,
                                       const char *what, MpxTryAgain again) {
  char said[sizeof(s->app.message)];
  mpx_plex_explain(&s->plex, st, what, again, said, sizeof(said));
  mpx_app_say(&s->app, said);
}

static inline void mpx_console_poll_pin(MpxConsoleAppState *s) {
  /* A token here means the PIN was approved, but what followed failed. */
  const bool approved = s->plex.token[0] != '\0';
  mpx_console_wait(s, MPX_CONSOLE_WAIT_QUEUE);
  MpxStatus st = approved ? MPX_OK : mpx_plex_pin_poll(&s->plex);
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
  if (mpx_console_transient(st)) {
    mpx_console_explain(s, st, "The code stays the same.", MPX_ITSELF_TRIES);
  }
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
    mpx_console_wait(s, MPX_CONSOLE_WAIT_QUEUE);
    st = mpx_plex_discover_server(&s->plex);
    mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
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
  if (app->is_demo_mode || app->playing.rating_key[0] == '\0' ||
      app->player_failed != MPX_FAILURE_NONE) {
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
  MpxStatus tl = MPX_OK;
  if (watched && s->plex.token[0] != '\0') {
    tl = mpx_plex_report_timeline(&s->plex, s->playing_key, "stopped", pos,
                                  s->playing_dur_ms);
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
  const bool finished = watched && mpx_app_finished(
      music ? MPX_MEDIA_MUSIC : MPX_MEDIA_MOVIE, pos, s->playing_dur_ms);
  if (watched && !music) {
    if (finished)
      mpx_app_apply_history(&s->app, s->playing_key, MPX_HISTORY_WATCHED);
    else
      mpx_app_apply_progress(&s->app, s->playing_key, pos);
  } else if (watched && s->playing_dur_ms >= MPX_APP_LONG_TRACK_MS) {
    /* Nothing marks a track as played. A long one keeps its place. */
    if (finished)
      mpx_app_apply_history(&s->app, s->playing_key, MPX_HISTORY_UNWATCHED);
    else
      mpx_app_apply_progress(&s->app, s->playing_key, pos);
  }
  s->playing_key[0] = '\0';
  s->next_stop_retry_ms = s->now_ms + MPX_CONSOLE_STOP_RETRY_MS;
  return tl;
}

static inline void mpx_console_retry_stop(MpxConsoleAppState *s, bool force) {
  if (!mpx_console_stop_pending(s->player) ||
      (!force && s->now_ms < s->next_stop_retry_ms)) {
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
  mpx_app_fail_player(&s->app,
                      reason == MPX_ERR_IO || reason == MPX_ERR_TIMEOUT
                          ? MPX_FAILURE_LINK
                      : reason == MPX_ERR_UNSUPPORTED || reason == MPX_ERR_PARSE
                          ? MPX_FAILURE_PICTURE
                          : MPX_FAILURE_SERVER);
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
    if (st == MPX_ERR_UNAUTHORIZED) {
      return st;
    }
  }
  if (music && !reopen && app->player_dur_ms >= MPX_APP_LONG_TRACK_MS) {
    /* Its chapters, which it can do without. */
    MpxStatus st = mpx_plex_load_detail(&s->plex, key, NULL, NULL, NULL, app);
    if (st == MPX_ERR_UNAUTHORIZED || st == MPX_ERR_CANCELLED) {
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
  }
  s->wait_segment = true;
  MpxStatus st = s->hooks.step_media != NULL
                     ? s->hooks.step_media(s->hooks.ctx, step_ms)
                     : mpx_player_step(s->player, step_ms);
  mpx_console_end_picture(s);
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
  if (st == MPX_OK && watching && player->state != MPX_PLAYER_ENDED) {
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
    mpx_console_wait(s, MPX_CONSOLE_WAIT_QUEUE);
    s->app.player_waiting = true;
    st = media->seek_ms(media->ctx, out.position_ms);
    mpx_console_end_picture(s);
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
  mpx_console_wait(s, MPX_CONSOLE_WAIT_QUEUE);
  if (s->plex.ws_connected) {
    printf("MPX_SYNC close=%d\n", (int)mpx_plex_ws_close(&s->plex));
  }
  if (s->room_sync_code[0] != '\0' && s->plex.token[0] != '\0') {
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

/* One look at the controller while a request waits. The answer still belongs
 * to the frame that asked, so a seek is kept for the next one. */
static inline void mpx_console_idle_tick(MpxConsoleAppState *s,
                                         const MpxInputState *input,
                                         uint64_t now_ms) {
  MpxApp *app = &s->app;
  const bool seek = app->player_seek;
  (void)mpx_app_tick(app, input, now_ms);
  if (app->player_seek && mpx_app_playing(app)) {
    s->late_seek = true;
    s->late_seek_ms = app->player_pos_ms;
    memcpy(s->late_seek_key, app->playing.rating_key,
           sizeof(s->late_seek_key));
  }
  app->player_seek = seek;
}

/* Plays what is already buffered while another request waits. It stops short of
 * the segment's end, where the player would need the network itself. */
static inline void mpx_console_idle_play(MpxConsoleAppState *s,
                                         uint64_t now_us, uint64_t now_ms) {
  MpxMediaPlayer *player = s->player;
  if (!s->wait_plays || s->playing_key[0] == '\0' || s->stall_end_ms != 0u ||
      player->state != MPX_PLAYER_PLAYING || s->app.player_paused ||
      player->playlist_url[0] == '\0' || now_ms <= s->now_ms) {
    return;
  }
  const uint64_t left = player->segment_end_ms > player->position_ms
                            ? player->segment_end_ms - player->position_ms - 1u
                            : 0u;
  uint64_t step = now_ms - s->now_ms;
  step = step > MPX_CONSOLE_MAX_STEP_MS ? MPX_CONSOLE_MAX_STEP_MS : step;
  const uint64_t most = left * 1000u / mpx_player_pace(player);
  step = step > most ? most : step;
  /* A failure shows again on the next frame, which handles it. */
  if (step > 0u) {
    (void)(s->hooks.step_media != NULL
               ? s->hooks.step_media(s->hooks.ctx, (uint32_t)step)
               : mpx_player_step(player, (uint32_t)step));
  }
  if (!s->late_seek && mpx_app_playing(&s->app)) {
    s->app.player_pos_ms = player->position_ms;
  }
  s->now_ms = now_ms;
  s->last_frame_us = now_us;
}

/* The viewer has gone on from the card to something else. */
static inline bool mpx_console_reach_left(const MpxConsoleAppState *s) {
  return s->app.panel_depth > 0u || s->app.request.kind != MPX_REQUEST_NONE;
}

/* Runs while a request waits, so that nothing ever freezes. */
static inline MpxStatus mpx_console_idle(void *ctx) {
  MpxConsoleAppState *s = ctx;
  const uint64_t now_us = mpx_console_time_us(s);
  const uint64_t now_ms = (now_us - s->clock_origin_us) / UINT64_C(1000);
  if (now_ms < s->idle_poll_ms) {
    return MPX_OK;
  }
  /* Often enough that no tap falls between two looks. */
  const bool film = s->wait_plays && mpx_console_shows_film(s);
  s->idle_poll_ms =
      now_ms + (film ? MPX_CONSOLE_IDLE_FILM_MS : MPX_CONSOLE_IDLE_FRAME_MS);
  MpxInputState input = {0};
  if (s->hal->input.poll == NULL ||
      s->hal->input.poll(s->hal->input.ctx, &input) != MPX_OK) {
    input = (MpxInputState){0};
  }
  if (s->wait == MPX_CONSOLE_WAIT_QUEUE) {
    if (input.buttons_pressed != 0u &&
        s->queued_count < MPX_CONSOLE_QUEUED_PRESSES) {
      s->queued_presses[s->queued_count++] = input.buttons_pressed;
    }
    mpx_app_touch(&s->app, &input, now_ms);
    s->app.now_ms = now_ms;
  } else {
    mpx_console_idle_tick(s, &input, now_ms);
  }
  if (s->wait == MPX_CONSOLE_WAIT_MEDIA && !s->wait_plays &&
      s->playing_key[0] != '\0' && mpx_app_playing(&s->app) &&
      now_ms - s->wait_since_ms >= MPX_CONSOLE_LATE_MS) {
    s->app.player_late = true;
  }
  /* What was just asked for waits for this request, or calls it off. */
  const bool change = mpx_console_wants_change(s);
  if (change) {
    s->app.player_waiting = true;
  }
  mpx_console_idle_play(s, now_us, now_ms);
  /* Some consoles draw with the CPU. The answer comes first there: unless a
   * button was pressed or a film plays on, drawing takes a third of the wait
   * at most. */
  if (now_ms >= s->idle_draw_ms || input.buttons_pressed != 0u ||
      input.touching || s->app.pointer.shown) {
    mpx_console_draw(s);
    const uint64_t done_ms =
        (mpx_console_time_us(s) - s->clock_origin_us) / UINT64_C(1000);
    uint64_t rest_ms = 2u * (done_ms - now_ms);
    if (film && rest_ms > MPX_CONSOLE_IDLE_FILM_MS) {
      rest_ms = MPX_CONSOLE_IDLE_FILM_MS;
    }
    s->idle_draw_ms = done_ms + rest_ms;
  }
  const bool left =
      (s->wait == MPX_CONSOLE_WAIT_REACH && mpx_console_reach_left(s)) ||
      (s->wait == MPX_CONSOLE_WAIT_PAGE &&
       mpx_app_page_key(&s->app) != s->wait_page) ||
      (s->wait == MPX_CONSOLE_WAIT_MEDIA &&
       (!mpx_console_still_wants(s, s->wait_media) ||
        (s->wait_segment && change)));
  return left ? MPX_ERR_CANCELLED : MPX_OK;
}

/* When a song or a film ends by itself, its last sound is still on its way to
 * the speakers. The server has been told by now, so there may be little left to
 * wait for. */
static inline void mpx_console_hear_out(void *ctx) {
  MpxConsoleAppState *s = ctx;
  const MpxAudioHal *audio = &s->hal->audio;
  const uint64_t until_us = mpx_console_time_us(s) +
                            (uint64_t)MPX_CONSOLE_HEAR_OUT_MS * 1000u;
  while (audio->drain != NULL && audio->drain(audio->ctx) &&
         mpx_console_time_us(s) < until_us) {
    (void)mpx_console_idle(s);
  }
}

/* What may happen while the loader's next request waits. Reading a page can be
 * dropped at any time. A change to the account or the server cannot. */
static inline MpxConsoleWait mpx_console_browse_wait(const MpxApp *app) {
  switch (app->request.kind) {
  case MPX_REQUEST_NONE:
    /* Every page needs the libraries. */
    return app->libraries_load == MPX_LOAD_WANTED ? MPX_CONSOLE_WAIT_FINISH
                                                  : MPX_CONSOLE_WAIT_PAGE;
  case MPX_REQUEST_PLAY:
  case MPX_REQUEST_TUNE:
  case MPX_REQUEST_OPEN_WATCHLISTED:
  case MPX_REQUEST_ROOM_ITEM:
  case MPX_REQUEST_PROFILES:
  case MPX_REQUEST_SERVERS:
  case MPX_REQUEST_FRIENDS:
  case MPX_REQUEST_INFO:
  case MPX_REQUEST_PLAYLISTS:
  case MPX_REQUEST_VALUES:
    return MPX_CONSOLE_WAIT_PAGE;
  case MPX_REQUEST_HISTORY:
  case MPX_REQUEST_STREAM:
    return MPX_CONSOLE_WAIT_FINISH;
  case MPX_REQUEST_WATCHLIST:
  case MPX_REQUEST_PIN_LIBRARY:
  case MPX_REQUEST_PLAYLIST_ADD:
  case MPX_REQUEST_PLAYLIST_CREATE:
  case MPX_REQUEST_PLAYLIST_DELETE:
  case MPX_REQUEST_ROOM:
  case MPX_REQUEST_SWITCH_PROFILE:
  case MPX_REQUEST_SWITCH_SERVER:
  case MPX_REQUEST_INVITE:
  case MPX_REQUEST_SIGN_OUT:
    break;
  }
  return MPX_CONSOLE_WAIT_QUEUE;
}

static inline void mpx_console_browse(MpxConsoleAppState *s) {
  MpxLoaderEvent event = MPX_LOADER_NONE;
  mpx_console_wait(s, mpx_console_browse_wait(&s->app));
  s->wait_plays = true;
  const uint64_t said = s->app.message_ms;
  MpxStatus st = mpx_loader_step(&s->loader, &s->plex, &s->app, &event);
  if (s->app.message_ms > said) {
    printf("MPX_PLEX said http=%u plex_tv=%d\n", (unsigned)s->plex.last_status,
           (int)s->plex.last_plex);
  }
  if (st == MPX_OK && event == MPX_LOADER_IDLE) {
    mpx_artwork_step(&s->artwork, &s->app, &s->plex, &s->hal->gfx);
  }
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
  if (st == MPX_ERR_UNAUTHORIZED) {
    /* Whatever is playing was opened with the same token. */
    mpx_console_media_failed(s, &s->hal->media, st);
  } else if (event == MPX_LOADER_TOKEN) {
    /* Another server or profile: its token is stored under its own name. */
    s->uses_discovery = true;
    s->link = MPX_CONSOLE_LINK_ONLINE;
    printf("MPX_PLEX switched credentials_save=%d\n",
           (int)mpx_plex_save_token(&s->plex));
  } else if (event == MPX_LOADER_SIGNED_OUT) {
    if (s->hal->storage.delete_blob != NULL) {
      (void)s->hal->storage.delete_blob(s->hal->storage.ctx,
                                        MPX_KV_LAST_SERVER_KEY);
    }
    s->saved = (MpxConsoleSaved){0};
    s->discover_after_pin = s->uses_discovery;
    st = mpx_console_request_pin(s);
    if (st != MPX_OK) {
      mpx_console_go_offline(s, st);
    }
  }
}

/* One try at the server the saved sign-in is for: where it was, then where
 * plex.tv says it is. Only a 401 from either gives the sign-in up. */
static inline void mpx_console_reach(MpxConsoleAppState *s) {
  MpxReach *reach = &s->app.reach;
  uint32_t patience = 0u; /* The first try is over at the usual time. */
  if (s->reach_tries > 0u) {
    patience = s->reach_tries * (uint32_t)MPX_CONSOLE_REACH_TIMEOUT_MS;
    if (patience > MPX_CONSOLE_REACH_TIMEOUT_MAX_MS) {
      patience = MPX_CONSOLE_REACH_TIMEOUT_MAX_MS;
    }
  }
  reach->again = false;
  reach->trying = true;
  mpx_console_timeout(s, patience);
  mpx_console_wait(s, MPX_CONSOLE_WAIT_REACH);
  MpxStatus st = mpx_plex_confirm_server(&s->plex);
  MpxReachWhy why = s->plex.last_status != 0u && st != MPX_ERR_NOT_FOUND
                        ? MPX_REACH_ERROR
                        : MPX_REACH_SERVER;
  if (st != MPX_OK && s->uses_discovery && !mpx_console_reach_left(s)) {
    mpx_console_timeout(s, 0u);
    memcpy(s->plex.wanted_machine, s->plex.machine_id,
           sizeof(s->plex.wanted_machine));
    const MpxStatus found = mpx_plex_discover_server(&s->plex);
    s->plex.wanted_machine[0] = '\0';
    if (found == MPX_OK) {
      printf("MPX_PLEX moved credentials_save=%d\n",
             (int)mpx_plex_save_token(&s->plex));
    }
    if (found == MPX_OK || found == MPX_ERR_UNAUTHORIZED) {
      st = found;
    } else if (why == MPX_REACH_SERVER && s->plex.last_status == 0u) {
      why = MPX_REACH_NETWORK;
    }
    mpx_console_timeout(s, patience);
  }
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
  if (st == MPX_OK && !mpx_console_reach_left(s)) {
    st = mpx_console_open_home(s, MPX_CONSOLE_WAIT_REACH);
    why = s->plex.last_status != 0u ? MPX_REACH_ERROR : MPX_REACH_SERVER;
  }
  mpx_console_timeout(s, 0u);
  reach->trying = false;
  if (s->link == MPX_CONSOLE_LINK_ONLINE) {
    printf("MPX_PLEX reached tries=%u\n", s->reach_tries + 1u);
    return;
  }
  if (st == MPX_ERR_UNAUTHORIZED) {
    mpx_console_handle_unauthorized(s);
    return;
  }
  uint64_t rest_ms = MPX_CONSOLE_REACH_MS;
  if (!mpx_console_reach_left(s)) {
    for (unsigned i = 0u;
         i < s->reach_tries && rest_ms < MPX_CONSOLE_REACH_MAX_MS; ++i) {
      rest_ms *= 2u;
    }
    if (rest_ms > MPX_CONSOLE_REACH_MAX_MS) {
      rest_ms = MPX_CONSOLE_REACH_MAX_MS;
    }
    reach->why = why;
    ++s->reach_tries;
  }
  reach->next_ms = s->now_ms + rest_ms;
  printf("MPX_PLEX waiting=%d why=%d tries=%u next_ms=%u\n", (int)st, (int)why,
         s->reach_tries, (unsigned)rest_ms);
}

static inline void mpx_console_keep_reaching(MpxConsoleAppState *s) {
  MpxReach *reach = &s->app.reach;
  if (s->app.request.kind != MPX_REQUEST_NONE) {
    mpx_console_browse(s);
    return;
  }
  if (s->app.panel_depth > 0u) {
    return;
  }
  if (!mpx_console_network_up(s)) {
    reach->again = false;
    reach->trying = true;
    if (s->now_ms - reach->since_ms >= MPX_CONSOLE_NETWORK_MS) {
      reach->why = MPX_REACH_NETWORK;
    }
    return;
  }
  if (reach->again || s->now_ms >= reach->next_ms) {
    mpx_console_reach(s);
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
  /* One press a frame, in the order they came. */
  if (s->queued_count > 0u) {
    const uint32_t oldest = s->queued_presses[0];
    --s->queued_count;
    memmove(&s->queued_presses[0], &s->queued_presses[1],
            s->queued_count * sizeof(s->queued_presses[0]));
    if (input.buttons_pressed != 0u) {
      s->queued_presses[s->queued_count++] = input.buttons_pressed;
    }
    input.buttons_pressed = oldest;
  }
  (void)mpx_app_tick(&s->app, &input, s->now_ms);
  if (s->late_seek) {
    s->late_seek = false;
    if (mpx_app_playing(&s->app) && !s->app.player_seek &&
        !strcmp(s->late_seek_key, s->app.playing.rating_key)) {
      s->app.player_pos_ms = s->late_seek_ms;
      s->app.player_seek = true;
    }
  }
  if (s->link != MPX_CONSOLE_LINK_PIN) {
    return;
  }
  if (s->app.new_code) {
    s->app.new_code = false;
    const MpxStatus st = mpx_console_request_pin(s);
    if (st != MPX_OK) {
      printf("MPX_PLEX keeping_previous_pin\n");
      mpx_console_explain(s, st, "The code on screen still works.",
                          MPX_VIEWER_TRIES);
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

static inline bool mpx_console_read_saved(const MpxStorageHal *storage,
                                          MpxConsoleSaved *out) {
  char text[sizeof(MpxConsoleSaved)];
  size_t len = 0u;
  *out = (MpxConsoleSaved){0};
  if (storage->read_blob == NULL ||
      storage->read_blob(storage->ctx, MPX_KV_LAST_SERVER_KEY, (uint8_t *)text,
                         sizeof(text) - 1u, &len) != MPX_OK ||
      len >= sizeof(text)) {
    return false;
  }
  text[len] = '\0';
  char *const lines[] = {out->url, out->machine, out->server, out->profile,
                         out->network};
  const size_t caps[] = {sizeof(out->url), sizeof(out->machine),
                         sizeof(out->server), sizeof(out->profile),
                         sizeof(out->network)};
  const char *at = text;
  for (size_t i = 0u; i < sizeof(lines) / sizeof(lines[0]); ++i) {
    const size_t n = strcspn(at, "\n");
    if (n >= caps[i]) {
      return false;
    }
    memcpy(lines[i], at, n);
    at += n + (at[n] != '\0' ? 1u : 0u);
  }
  return out->url[0] != '\0';
}

static inline void mpx_console_read_settings(MpxConsoleAppState *s) {
  const MpxStorageHal *storage = &s->hal->storage;
  char text[MPX_KV_VALUE_MAX + 1];
  size_t len = 0u;
  if (storage->read_blob != NULL &&
      storage->read_blob(storage->ctx, MPX_KV_SETTINGS_KEY, (uint8_t *)text,
                         sizeof(text) - 1u, &len) == MPX_OK) {
    text[len] = '\0';
    mpx_settings_read(&s->app, text);
  }
}

/* Takes up the sign-in that is stored for this server. Nothing is asked of the
 * network for that. */
static inline bool mpx_console_resume(MpxConsoleAppState *s,
                                      const MpxConsoleSaved *saved) {
  if (saved->machine[0] == '\0' ||
      mpx_plex_set_endpoints(&s->plex, s->auth_url, saved->url,
                             s->syncplay_url) != MPX_OK) {
    return false;
  }
  memcpy(s->plex.machine_id, saved->machine, sizeof(s->plex.machine_id));
  const MpxStatus loaded = mpx_plex_load_token(&s->plex);
  printf("MPX_PLEX credentials_load=%d\n", (int)loaded);
  if (loaded != MPX_OK) {
    return false;
  }
  s->saved = *saved;
  if (saved->network[0] != '\0') {
    s->plex.server_local = !strcmp(saved->network, "local");
  }
  memcpy(s->plex.server_name, saved->server, sizeof(s->plex.server_name));
  memcpy(s->app.server_name, saved->server, sizeof(s->app.server_name));
  memcpy(s->app.profile_name, saved->profile, sizeof(s->app.profile_name));
  s->link = MPX_CONSOLE_LINK_WAITING;
  s->app.reach = (MpxReach){.trying = true, .since_ms = s->now_ms};
  s->app.prompt_col = 0u;
  s->reach_tries = 0u;
  (void)mpx_app_set_screen(&s->app, MPX_SCREEN_REACH);
  return true;
}

/* Initializes the app, attaches TLS (MPX_ENABLE_TLS) and connects. With a
 * stored sign-in a server that does not answer is waited for. Without one a
 * network failure falls back to the offline demo. Invalid configuration fails
 * early.
 *
 * Without a configured server one is found through plex.tv after a PIN. */
static inline MpxStatus
mpx_console_app_start(MpxConsoleAppState *s, MpxPlatformHal *hal,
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
  player->hear_out = mpx_console_hear_out;
  player->hear_out_ctx = s;
  s->hal = hal;
  MpxStatus st = mpx_app_init(&s->app, cfg, 0u);
  s->app.system_dims = hooks.system_dims;
  if (hooks.quality_count > 0u) {
    mpx_app_set_qualities(&s->app, hooks.qualities, hooks.quality_count);
  }
#ifdef MPX_CONSOLE_STEADY_HEIGHT
  while (s->app.quality + 1u < s->app.quality_count &&
         mpx_app_quality(&s->app).h > MPX_CONSOLE_STEADY_HEIGHT) {
    s->app.quality++;
  }
#endif
  s->app.settings.quality_home = s->app.settings.quality_away = s->app.quality;
  s->app.language = mpx_language_of(hooks.language);
  mpx_console_read_settings(s);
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
  MpxConsoleSaved saved;
  const bool known = mpx_console_read_saved(&hal->storage, &saved) &&
                     (s->uses_discovery ||
                      !strcmp(saved.url, s->plex.server_base_url));
  const bool network = mpx_console_network_up(s);
  if (known && mpx_console_resume(s, &saved)) {
    if (network) {
      mpx_console_reach(s);
    }
    s->queued_count = 0u;
    return MPX_OK;
  }
  if (known && network && s->uses_discovery && saved.machine[0] == '\0' &&
      mpx_plex_set_endpoints(&s->plex, s->auth_url, saved.url,
                             s->syncplay_url) == MPX_OK) {
    /* Stored before the machine's name was: only the server can tell it. */
    s->uses_discovery = false;
    s->app.screen = MPX_SCREEN_HOME;
    st = mpx_console_connect(s);
    s->uses_discovery = true;
    s->queued_count = 0u;
    if (st == MPX_OK) {
      s->discover_after_pin = s->link == MPX_CONSOLE_LINK_PIN;
      return MPX_OK;
    }
    s->app.screen = MPX_SCREEN_PIN_AUTH;
  }
  if (known && s->uses_discovery) {
    st = mpx_plex_set_endpoints(&s->plex, s->auth_url, s->auth_url,
                                s->syncplay_url);
    if (st != MPX_OK) {
      return st;
    }
  }
  /* Something to look at while the server answers: Home taking shape where one
   * is known, else the sign-in page, which needs a code first. */
  if (!s->uses_discovery) {
    s->app.screen = MPX_SCREEN_HOME;
  }
  st = network ? mpx_console_connect(s) : MPX_ERR_IO;
  s->queued_count = 0u;
  if (st != MPX_OK) {
    mpx_console_go_offline(s, st);
  }
  return MPX_OK;
}

/* Keeps the server in use for the next boot, once its libraries have said who
 * is signed in. A failed write is not retried: it costs one more PIN. */
static inline void mpx_console_remember_server(MpxConsoleAppState *s) {
  if (s->link != MPX_CONSOLE_LINK_ONLINE ||
      s->app.libraries_load != MPX_LOAD_READY ||
      s->hal->storage.write_blob == NULL) {
    return;
  }
  MpxConsoleSaved now = {0};
  snprintf(now.url, sizeof(now.url), "%s", s->plex.server_base_url);
  snprintf(now.machine, sizeof(now.machine), "%s", s->plex.machine_id);
  snprintf(now.server, sizeof(now.server), "%s", s->app.server_name);
  snprintf(now.profile, sizeof(now.profile), "%s", s->app.profile_name);
  snprintf(now.network, sizeof(now.network), "%s",
           s->plex.server_local ? "local" : "remote");
  if (memcmp(&now, &s->saved, sizeof(now)) == 0) {
    return;
  }
  s->saved = now;
  char text[sizeof(now) + 5u];
  const int n = snprintf(text, sizeof(text), "%s\n%s\n%s\n%s\n%s", now.url,
                         now.machine, now.server, now.profile, now.network);
  MpxStatus st = s->hal->storage.write_blob(
      s->hal->storage.ctx, MPX_KV_LAST_SERVER_KEY, (const uint8_t *)text,
      (size_t)n);
  printf("MPX_PLEX last_server_save=%d\n", (int)st);
}

/* Keeps changed settings for the next boot. A memory card takes so long that a
 * film would stutter, so there it waits for a pause or another stream. */
static inline void mpx_console_remember_settings(MpxConsoleAppState *s) {
  const MpxStorageHal *storage = &s->hal->storage;
  MpxApp *app = &s->app;
  const bool film = app->screen == MPX_SCREEN_PLAYER && !app->player_paused &&
                    !app->player_waiting && !app->player_reopen &&
                    app->player_failed == MPX_FAILURE_NONE;
  if (!app->settings_changed || film || storage->write_blob == NULL) {
    return;
  }
  app->settings_changed = false;
  char text[MPX_SETTINGS_TEXT];
  const size_t len = mpx_settings_write(app, text);
  const MpxStatus st = storage->write_blob(
      storage->ctx, MPX_KV_SETTINGS_KEY, (const uint8_t *)text, len);
  printf("MPX_SETTINGS save=%d\n", (int)st);
  if (st != MPX_OK) {
    mpx_app_say(app, "Your settings could not be saved. They stay until this "
                     "console is switched off.");
  }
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
  if (s->link == MPX_CONSOLE_LINK_OFFLINE) {
    mpx_console_retry_offline(s);
  }
  if (s->link == MPX_CONSOLE_LINK_WAITING) {
    mpx_console_keep_reaching(s);
  }
  mpx_console_remember_server(s);
  mpx_console_remember_settings(s);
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
  s->app.player_paused = true; /* No film is left to disturb. */
  mpx_console_remember_settings(s);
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
