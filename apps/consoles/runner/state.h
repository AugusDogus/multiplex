#ifndef MPX_RUNNER_STATE_H
#define MPX_RUNNER_STATE_H

/* What the runner holds, its limits and its clock. Part of ../console_app.h. */

/* The longest answer: a page of titles, or a picture. SD consoles, which say how
 * large a picture they take, ask for small ones. */
#ifdef MPX_ART_RGBA_BYTES
enum {
  MPX_CONSOLE_IO_BYTES = 64 * 1024,
  MPX_CONSOLE_KNOWN_ROWS = 12, /* 13 KB each, */
  MPX_CONSOLE_KNOWN_PAGES = 3  /* and 30 KB. */
};
#else
enum {
  MPX_CONSOLE_IO_BYTES = 256 * 1024,
  MPX_CONSOLE_KNOWN_ROWS = 96,
  MPX_CONSOLE_KNOWN_PAGES = 16
};
#endif
#include "../console_artwork.h"
#include "mpx_app.h"
#include "mpx_console_io.h"
#include "mpx_loader.h"
#include "mpx_places.h"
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
  /* After longer than this without a look at what a room says, how old it is says
   * nothing of the way to it, until all of it has been read. A slow frame is part
   * of the way. */
  MPX_CONSOLE_ROOM_READ_MS = 1000,
  /* In a room the others hear after this that the picture stands still. The next
   * try gets all the time there is. */
  MPX_CONSOLE_ROOM_LATE_MS = 5000,
  /* A segment that is late: how often to ask, and when to stop asking. */
  MPX_CONSOLE_STALL_RETRY_MS = 1000,
  MPX_CONSOLE_STALL_MAX_MS = 30000,
  MPX_CONSOLE_WS_RETRY_MS = 5000,
  MPX_CONSOLE_STOP_RETRY_MS = 5000,
  /* The sound queue and the hardware's buffers, with room to spare. */
  MPX_CONSOLE_HEAR_OUT_MS = 600,
  /* Without a code, plex.tv is asked again this often, this long. */
  MPX_CONSOLE_OFFLINE_RETRY_MS = 10000,
  MPX_CONSOLE_OFFLINE_TIMEOUT_MS = 3000,
  /* A server that does not answer is tried again after this, then twice as
   * long each time up to the most. Each try also gives it longer to answer. */
  MPX_CONSOLE_REACH_MS = 3000,
  MPX_CONSOLE_REACH_MAX_MS = 60000,
  MPX_CONSOLE_REACH_TIMEOUT_MS = 10000,
  MPX_CONSOLE_REACH_TIMEOUT_MAX_MS = 20000,
  /* One that went away while in use: how often to ask whether it is back, and for
   * how long. */
  MPX_CONSOLE_LOOK_MS = 5000,
  MPX_CONSOLE_LOOK_TIMEOUT_MS = 5000,
  /* A film that stopped with it goes on by itself, for so long. If the server is
   * there and it still does not play, that is tried a few times, each after twice
   * as long as the one before. */
  MPX_CONSOLE_AGAIN_MAX_MS = 600000,
  MPX_CONSOLE_AGAIN_MS = 3000,
  MPX_CONSOLE_AGAIN_TRIES = 3,
  /* It answers, but not when it is told where a title stopped. */
  MPX_CONSOLE_PLACE_RETRY_MS = 60000,
  /* A segment later than this gets the spinner. */
  MPX_CONSOLE_LATE_MS = 500,
  /* How long nobody has pressed anything before Home is stored on a card. */
  MPX_CONSOLE_CARD_REST_MS = 10000,
  MPX_CONSOLE_QUEUED_PRESSES = 8,
  MPX_CONSOLE_CA_PEM_MAX = 16384
};

typedef enum MpxConsoleLink {
  MPX_CONSOLE_LINK_OFFLINE = 0, /* nobody signed in, and no code yet */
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

/* What is wrong, for the page that says so, and the number the console, the server
 * or the TLS library gave for it, or 0. */
typedef struct MpxConsoleFault {
  MpxReachWhy why;
  MpxStatus status;
  int32_t code;
} MpxConsoleFault;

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
   * interface and keeps trying. Asked every frame until it is, and nothing is asked
   * of the network before. Until then it may say what is wrong; a why of
   * MPX_REACH_FIRST is that nothing is yet. */
  bool (*network_up)(void *ctx, MpxConsoleFault *fault);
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
  /* What pages seen before showed: see MpxKnown. */
  MpxKnownRows known_rows[MPX_CONSOLE_KNOWN_ROWS];
  MpxKnownPage known_pages[MPX_CONSOLE_KNOWN_PAGES];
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
  uint64_t idle_poll_ms, idle_draw_ms, next_pin_ms;
  /* Configured origins; a room may advertise a trusted SyncPlay origin. */
  char auth_url[256], together_url[256], syncplay_url[256];
  MpxConsoleSaved saved;
  unsigned reach_tries;
  /* Where titles stopped that the server has yet to be told of. */
  MpxPlaces places;
  bool places_changed;
  uint64_t next_place_ms;
  /* plex.server_away, and it did not answer when asked for it either. */
  bool server_gone;
  bool begun; /* The first connection has been tried. */
  const MpxSockNetContext *sockets; /* Why the last connection failed. */
  uint64_t next_look_ms;
  /* The film that waits to go on (app.player_goes_on). again_until_ms is 0 while
   * none does. */
  char again_key[MPX_APP_KEY_MAX];
  uint64_t again_until_ms, next_again_ms;
  unsigned again_tries;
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
  /* The picture stopped because the server is away. Until it runs again, and the
   * room has been taken back if it should be, this seat says that it is not ready,
   * and neither follows the room nor tells it a place. */
  bool room_still;
  uint64_t still_claim; /* That takes the room back, or 0. */
  uint32_t jump_ms; /* How long the last jump to where the room is took. */
  uint64_t room_read_ms; /* When what the room says was last read, */
  bool room_behind;      /* and some of what waited since is still to come. */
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

static inline uint64_t mpx_console_time_us(const MpxConsoleAppState *s) {
  return s->hooks.now_us != NULL ? s->hooks.now_us(s->hooks.ctx)
                                 : mpx_console_now_us();
}

/* now_ms is from when the frame began, and a request may have waited since. */
static inline uint64_t mpx_console_fresh_ms(const MpxConsoleAppState *s) {
  const uint64_t ms =
      (mpx_console_time_us(s) - s->clock_origin_us) / UINT64_C(1000);
  return ms > s->now_ms ? ms : s->now_ms;
}

#endif
