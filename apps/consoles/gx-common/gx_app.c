#include "gx_app.h"
#include "../console_artwork.h"
#include "gx_media_codec.h"
#include "gx_tls.h"
#include "mpx_plex.h"

#if defined(__GAMECUBE__) || defined(__WII__)
#include <gccore.h>
#include <malloc.h>
#include <ogc/lwp_watchdog.h>
#endif

#include <stdio.h>
#include <string.h>

#ifndef MPX_GX_TOGETHER_URL
#ifdef MPX_PLEX_AUTH_URL
#define MPX_GX_TOGETHER_URL MPX_PLEX_AUTH_URL
#else
#define MPX_GX_TOGETHER_URL "https://together.plex.tv"
#endif
#endif
#ifndef MPX_GX_SYNCPLAY_URL
#ifdef MPX_PLEX_SYNCPLAY_URL
#define MPX_GX_SYNCPLAY_URL MPX_PLEX_SYNCPLAY_URL
#elif defined(MPX_PLEX_AUTH_URL)
#define MPX_GX_SYNCPLAY_URL MPX_PLEX_AUTH_URL
#else
#define MPX_GX_SYNCPLAY_URL "https://syncplay.plex.tv"
#endif
#endif

static MpxApp g_app;
static MpxConsoleArtwork g_artwork;
static MpxDrawList g_drawlist;
static MpxGxContext g_gx;
static MpxPlatformHal g_hal;
static MpxPlexClient g_plex;
static MpxGxMediaCodec g_codec;
static bool g_live;
static char g_room_sync_code[MPX_APP_ROOM_CODE_MAX];
static char g_room_source_uri[256];
static uint64_t g_ws_sent_command;
static bool g_ws_do_seek;
static bool g_ws_last_ready_sent;
static bool g_ws_ready_announced;
static uint64_t next_timeline_ms, next_stop_retry_ms;
static bool timeline_paused;
#ifdef MPX_GX_DEBUG_STATS
static unsigned aac_underruns;
#endif
static uint8_t g_plex_io_buf[65536];

_Static_assert(sizeof(g_app) + sizeof(g_drawlist) + sizeof(g_hal) +
                       sizeof(g_plex) + sizeof(g_plex_io_buf) +
                       sizeof(g_artwork) + sizeof(g_codec) <=
                   4u * 1024u * 1024u,
               "GX app exceeds its 4 MiB MEM1 budget");

static void log_memory(void) {
#if defined(__GAMECUBE__) || defined(__WII__)
  static size_t peak;
  struct mallinfo info = mallinfo();
  if (info.arena > peak)
    peak = info.arena;
  printf("MPX_MEM heap_used=%lu heap_arena=%lu heap_high_water=%lu "
         "mem1_free=%lu\n",
         (unsigned long)info.uordblks, (unsigned long)info.arena,
         (unsigned long)peak, (unsigned long)SYS_GetArena1Size());
#endif
}

static MpxStatus request_pin(void) {
  g_live = false;
  g_app.authenticated = false;
  g_room_sync_code[0] = '\0';
  MpxStatus st = mpx_plex_pin_request(&g_plex);
  printf("MPX_PLEX pin_request=%d\n", st);
  if (st == MPX_OK) {
    memcpy(g_app.pin_code, g_plex.pin_code, sizeof(g_app.pin_code));
    g_app.pin_focus_idx = 0;
    mpx_app_set_screen(&g_app, MPX_SCREEN_PIN_AUTH);
  }
  return st;
}

static MpxStatus fetch_catalog(void) {
  MpxStatus st = mpx_plex_fetch_catalog(&g_plex, &g_app);
  printf("MPX_PLEX catalog=%d\n", st);
  if (st == MPX_OK) {
    MpxStatus hub = mpx_plex_load_continue_watching(&g_plex, &g_app);
    if (hub != MPX_OK)
      printf("MPX_PLEX continue_watching=%d\n", hub);
    if (hub == MPX_ERR_UNAUTHORIZED)
      return hub;
    g_live = true;
    mpx_artwork_begin(&g_artwork, &g_app);
  }
  return st;
}

static MpxStatus connect_plex(const MpxAppConfig *cfg) {
#ifdef MPX_PLEX_AUTH_URL
  const char *auth = MPX_PLEX_AUTH_URL;
#else
  const char *auth = "https://plex.tv";
#endif
#ifdef MPX_PLEX_SERVER_URL
  const char *server = MPX_PLEX_SERVER_URL;
#else
  const char *server = auth; /* Replaced by authenticated PMS discovery. */
#endif
  MpxStatus st =
      mpx_plex_init(&g_plex, g_hal.net, g_hal.storage, auth,
                    cfg->local_device_id, g_plex_io_buf, sizeof(g_plex_io_buf));
  if (st == MPX_OK)
    st = mpx_plex_set_endpoints(&g_plex, auth, server, MPX_GX_SYNCPLAY_URL);
  if (st != MPX_OK)
    return st;
  st = mpx_gx_hal_init_network(&g_gx, true, 20);
  printf("MPX_NET status=%d ip=%s gateway=%s\n", st, g_gx.local_ip,
         g_gx.gateway_ip);
  if (!g_gx.network_ready) {
    return st;
  }
  st = mpx_gx_tls_init(&g_gx);
  printf("MPX_TLS init=%d\n", st);
  if (st != MPX_OK)
    return st;
#ifndef MPX_PLEX_SERVER_URL
  return request_pin();
#else
  st = mpx_plex_check_identity(&g_plex);
  if (st != MPX_OK) {
    printf("MPX_PLEX identity=%d\n", st);
    return st;
  }
  MpxStatus loaded = mpx_plex_load_token(&g_plex);
  printf("MPX_PLEX identity=%d credentials_load=%d\n", st, loaded);
  if (loaded != MPX_OK)
    return request_pin();
  st = fetch_catalog();
  return st == MPX_ERR_UNAUTHORIZED ? request_pin() : st;
#endif
}

static void show_demo(MpxStatus reason) {
  printf("MPX_PLEX offline_demo=%d\n", reason);
  g_live = false;
  mpx_app_seed_demo(&g_app);
}

static void renew_pin(void) {
  /* poll_pin always repeats discovery after approval for an unpinned PMS. */
  if (g_plex.token[0]) {
    MpxStatus cleared = mpx_plex_clear_token(&g_plex);
    if (cleared != MPX_OK && cleared != MPX_ERR_NOT_FOUND)
      printf("MPX_PLEX clear_token=%d\n", cleared);
  }
  MpxStatus st = request_pin();
  if (st != MPX_OK)
    show_demo(st);
}

static void poll_pin(void) {
  MpxStatus st = mpx_plex_pin_poll(&g_plex);
  if (st == MPX_ERR_INCOMPLETE) {
    return;
  }
  if (st == MPX_ERR_NOT_FOUND) {
    st = request_pin();
    if (st == MPX_OK) {
      return;
    }
  }
  if (st != MPX_OK) {
    show_demo(st);
    return;
  }
#ifndef MPX_PLEX_SERVER_URL
  st = mpx_plex_discover_server(&g_plex);
  printf("MPX_PLEX discovery=%d\n", st);
  if (st == MPX_ERR_UNAUTHORIZED) {
    renew_pin();
    return;
  }
  if (st != MPX_OK) {
    show_demo(st);
    return;
  }
#endif
  st = mpx_plex_save_token(&g_plex);
  printf("MPX_PLEX approved credentials_save=%d\n", st);
  st = fetch_catalog();
  if (st == MPX_ERR_UNAUTHORIZED) {
    renew_pin();
    return;
  }
  if (st != MPX_OK) {
    show_demo(st);
    return;
  }
#ifdef MPX_GX_AUTO_PLAY
  /* The catalog focuses the first populated shelf on success. */
  const MpxCatalogItem *item = mpx_app_focused_item(&g_app);
  if (item && item->rating_key[0]) {
    g_app.player_shelf = g_app.active_shelf;
    g_app.player_col = g_app.shelf_focus_col[g_app.active_shelf];
    g_app.player_kind = item->kind;
    g_app.player_dur_ms = item->duration_ms;
    g_app.player_pos_ms =
        0; /* Exercise segment zero even on a resumed title. */
    g_app.player_paused = false;
    mpx_app_set_screen(&g_app, MPX_SCREEN_PLAYER);
  }
#endif
}

static const MpxCatalogItem *current_media(void) {
  if (!g_live ||
      (g_app.screen != MPX_SCREEN_PLAYER &&
       !(g_app.screen == MPX_SCREEN_ROOM && g_app.player_in_room)) ||
      g_app.player_shelf >= MPX_APP_SHELF_COUNT) {
    return NULL;
  }
  const MpxCatalogShelf *shelf = &g_app.shelves[g_app.player_shelf];
  if (g_app.player_col >= shelf->item_count) {
    return NULL;
  }
  const MpxCatalogItem *item = &shelf->items[g_app.player_col];
  return item->rating_key[0] ? item : NULL;
}

static bool has_pending_stop(const MpxMediaPlayer *player) {
  for (size_t i = 0; i < MPX_PLAYER_MAX_PENDING_STOPS; ++i)
    if (player->pending_stops[i].url[0])
      return true;
  return false;
}

static MpxStatus close_media(const MpxCatalogItem *item) {
  MpxMediaHal *media = &g_hal.media;
  uint64_t position = g_gx.media_ctx.position_ms;
  MpxStatus report = MPX_OK;
  if (item->duration_ms && g_plex.token[0])
    report = mpx_plex_report_timeline(&g_plex, item->rating_key, "stopped",
                                      position, item->duration_ms);
  MpxStatus st = media->close(media->ctx);
  if (g_app.scrobble == MPX_SCROBBLE_DONE)
    mpx_app_apply_history(&g_app, item->rating_key, MPX_HISTORY_WATCHED);
  mpx_gx_media_reset(&g_codec);
  printf("MPX_MEDIA timeline_stop=%d close=%d stop_pending=%d\n", report, st,
         has_pending_stop(&g_gx.media_ctx));
  if (report == MPX_ERR_UNAUTHORIZED)
    return report;
  return st;
}

/* Do not submit synthetic PCM or count it as decoded audio during priming
 * or when the AAC stream ends just before EXTINF. */
static MpxStatus step_without_pcm(uint32_t delta_ms) {
  MpxPcmReader reader = g_gx.media_ctx.read_pcm;
  g_gx.media_ctx.read_pcm = NULL;
  MpxStatus st = mpx_gx_hal_step_media(&g_gx, delta_ms);
  g_gx.media_ctx.read_pcm = reader;
  return st;
}

static MpxStatus step_media(uint32_t delta_ms) {
  MpxMediaPlayer *player = &g_gx.media_ctx;
  if (g_codec.aac.have_time && player->position_ms < g_codec.aac.next_ms) {
    uint64_t delay = g_codec.aac.next_ms - player->position_ms;
    uint32_t prime = delay < delta_ms ? (uint32_t)delay : delta_ms;
    MpxStatus st = step_without_pcm(prime);
    if (st != MPX_OK || prime == delta_ms)
      return st;
    delta_ms -= prime;
  }
  uint64_t start = player->position_ms;
  g_codec.aac.underrun = false;
  MpxStatus st = mpx_gx_hal_step_media(&g_gx, delta_ms);
  if (st != MPX_ERR_INCOMPLETE || !g_codec.aac.underrun)
    return st;
#ifdef MPX_GX_DEBUG_STATS
  aac_underruns++;
#endif
  uint64_t advanced = player->position_ms - start;
  return step_without_pcm(advanced < delta_ms ? delta_ms - advanced : 0);
}

static void stop_playback(const MpxCatalogItem *item, MpxStatus st) {
  printf("MPX_MEDIA stop=%d\n", st);
  MpxStatus closed = close_media(item);
  if (st == MPX_ERR_UNAUTHORIZED || closed == MPX_ERR_UNAUTHORIZED)
    renew_pin();
  else
    mpx_app_set_screen(&g_app, MPX_SCREEN_HOME);
}

/* Constrain the shared Plex start request to the GX texture budget. */
static MpxStatus open_gx_stream(void *ctx, MpxMediaKind kind, const char *url,
                                uint64_t start) {
  const char *resolution = strstr(url, "&videoResolution=");
  const char *suffix = resolution ? strchr(resolution + 1, '&') : NULL;
  if (!suffix)
    return MPX_ERR_PROTOCOL;
  char bounded[MPX_HLS_URI_MAX];
  int n = snprintf(bounded, sizeof(bounded), "%.*s&videoResolution=%ux%u%s",
                   (int)(resolution - url), url, MPX_GX_VIDEO_WIDTH,
                   MPX_GX_VIDEO_HEIGHT, suffix);
  if (n < 0 || (size_t)n >= sizeof(bounded))
    return MPX_ERR_BUFFER_TOO_SMALL;
  return g_gx.media.open_stream(ctx, kind, bounded, start);
}

static void update_media(const MpxCatalogItem *previous, bool seek,
                         uint64_t frame_ms, uint32_t delta_ms) {
  const MpxCatalogItem *item = current_media();
  MpxMediaHal *media = &g_hal.media;
  if (previous && previous != item &&
      close_media(previous) == MPX_ERR_UNAUTHORIZED) {
    renew_pin();
    return;
  }
  if (!item)
    return;

  MpxStatus st = MPX_OK;
  if (item != previous) {
#ifdef MPX_GX_DEBUG_STATS
    aac_underruns = 0;
#endif
    mpx_gx_media_reset(&g_codec);
    MpxStatus markers = mpx_plex_prepare_playback(&g_plex, &g_app, item);
    if (markers != MPX_OK)
      printf("MPX_PLEX markers=%d\n", markers);
    if (markers == MPX_ERR_UNAUTHORIZED) {
      renew_pin();
      return;
    }
    st = mpx_plex_start_playback(&g_plex, media, item->rating_key, item->kind,
                                 g_app.player_pos_ms);
  } else if (seek) {
    st = media->seek_ms(media->ctx, g_app.player_pos_ms);
  }
  if (st == MPX_OK)
    st = g_codec.status;
  MpxPlayerState state = g_gx.media_ctx.state;
  if (st == MPX_OK && state == MPX_PLAYER_PLAYING && g_app.player_paused) {
    st = media->pause(media->ctx);
  } else if (st == MPX_OK && state == MPX_PLAYER_PAUSED &&
             !g_app.player_paused) {
    st = media->play(media->ctx);
  }
  if (st == MPX_OK && (g_gx.media_ctx.state == MPX_PLAYER_PLAYING ||
                       g_gx.media_ctx.state == MPX_PLAYER_OPEN)) {
    st = step_media(delta_ms);
  }
  if (st == MPX_OK) {
    st = media->get_position_ms(media->ctx, &g_app.player_pos_ms);
  }
  if (st == MPX_OK) {
    MpxStatus mark = mpx_plex_auto_scrobble(&g_plex, &g_app, item);
    if (mark != MPX_OK)
      printf("MPX_PLEX scrobble=%d\n", mark);
    if (mark == MPX_ERR_UNAUTHORIZED)
      st = mark;
  }
  if (st == MPX_OK && item->duration_ms &&
      g_gx.media_ctx.state != MPX_PLAYER_ENDED &&
      (item != previous || timeline_paused != g_app.player_paused ||
       (!g_app.player_paused && frame_ms >= next_timeline_ms))) {
    timeline_paused = g_app.player_paused;
    next_timeline_ms = frame_ms + 10000;
    MpxStatus report = mpx_plex_report_timeline(
        &g_plex, item->rating_key, timeline_paused ? "paused" : "playing",
        g_app.player_pos_ms, item->duration_ms);
    if (report != MPX_OK)
      printf("MPX_MEDIA timeline=%d\n", report);
    if (report == MPX_ERR_UNAUTHORIZED)
      st = report;
  }
  if (st != MPX_OK || g_gx.media_ctx.state == MPX_PLAYER_ENDED)
    stop_playback(item, st);
}

static MpxStatus find_room(void) {
  const MpxCatalogItem *item = current_media();
  if (!item)
    item = mpx_app_focused_item(&g_app);
  MpxPlexRoom room;
  char source_uri[sizeof(room.source_uri)];
  if (!item || !g_plex.machine_id[0] ||
      mpx_plex_build_source_uri(g_plex.machine_id, item->rating_key, source_uri,
                                sizeof(source_uri)) != MPX_OK)
    return MPX_ERR_NOT_FOUND;
  MpxStatus st = mpx_plex_discover_room_for_media(&g_plex, MPX_GX_TOGETHER_URL,
                                                  source_uri, &room);
  if (st == MPX_ERR_NOT_FOUND)
    st = mpx_plex_create_room_for_media(&g_plex, MPX_GX_TOGETHER_URL,
                                        item->title, source_uri, &room);
  if (st != MPX_OK)
    return st;
  /* Resolve against the configured origin, never a previous room's host. */
  st = mpx_plex_set_endpoints(&g_plex, g_plex.auth_base_url,
                              g_plex.server_base_url, MPX_GX_SYNCPLAY_URL);
  char resolved[sizeof(g_plex.syncplay_base_url)];
  if (st == MPX_OK)
    st = mpx_plex_resolve_syncplay_url(&g_plex, room.syncplay_url, resolved,
                                       sizeof(resolved));
  if (st == MPX_OK)
    st = mpx_plex_set_endpoints(&g_plex, g_plex.auth_base_url,
                                g_plex.server_base_url, resolved);
  if (st == MPX_OK) {
    memcpy(g_app.room_code, room.code, sizeof(room.code));
    memcpy(g_room_source_uri, source_uri, sizeof(g_room_source_uri));
    mpx_plex_apply_room_users(&room, &g_app, g_plex.client_id);
  }
  return st;
}

static void apply_remote(MpxSyncEvent *evt) {
  const MpxCatalogItem *item = current_media();
  if (item) {
    evt->has_local_position = true;
    evt->local_position_ms = g_gx.media_ctx.position_ms;
  }
  MpxSyncOutcome outcome = mpx_app_apply_remote_sync(&g_app, evt);
  if (!outcome.accepted || !item)
    return;
  MpxMediaHal *media = &g_hal.media;
  MpxStatus st = MPX_OK;
  if (outcome.action == MPX_SYNC_ACTION_HARD_SEEK)
    st = media->seek_ms(media->ctx, outcome.position_ms);
  if (st == MPX_OK)
    st = g_codec.status;
  if (st == MPX_OK)
    st = media->set_rate_milli(media->ctx,
                               outcome.action == MPX_SYNC_ACTION_SOFT_NUDGE
                                   ? outcome.rate_milli
                                   : 1000);
  if (st == MPX_OK && outcome.paused &&
      g_gx.media_ctx.state == MPX_PLAYER_PLAYING)
    st = media->pause(media->ctx);
  else if (st == MPX_OK && !outcome.paused &&
           g_gx.media_ctx.state == MPX_PLAYER_PAUSED)
    st = media->play(media->ctx);
  if (st == MPX_OK)
    st = media->get_position_ms(media->ctx, &g_app.player_pos_ms);
  printf("MPX_SYNC action=%s position=%llu paused=%d rate=%d status=%d\n",
         mpx_sync_action_name(outcome.action),
         (unsigned long long)g_gx.media_ctx.position_ms,
         g_gx.media_ctx.state == MPX_PLAYER_PAUSED,
         (int)g_gx.media_ctx.rate_milli, st);
  if (st != MPX_OK)
    stop_playback(item, st);
}

static void rollback_disconnect(void) {
  mpx_sync_rollback_unacked(&g_app.sync);
  g_app.player_paused = g_app.sync.paused;
  g_ws_sent_command = g_app.sync.command_id;
  g_ws_do_seek = false;
  g_ws_last_ready_sent = false;
  g_ws_ready_announced = false;
  g_app.room_code[0] = 0;
}

static void update_room(uint64_t frame_ms) {
  static uint64_t retry_ms;
  bool in_room = g_app.authenticated && g_app.screen == MPX_SCREEN_ROOM;
  if (!g_live || !in_room) {
    char leave_code[MPX_APP_ROOM_CODE_MAX];
    snprintf(leave_code, sizeof(leave_code), "%s",
             g_app.room_code[0] ? g_app.room_code : g_room_sync_code);
    if (g_plex.ws_connected) {
      MpxStatus st = mpx_plex_ws_close(&g_plex);
      if (st != MPX_OK)
        printf("MPX_SYNC close=%d\n", st);
    }
    if (g_live && !in_room && leave_code[0] && g_plex.token[0]) {
      MpxStatus lst =
          mpx_plex_leave_room(&g_plex, MPX_GX_TOGETHER_URL, leave_code);
      if (lst != MPX_OK)
        printf("MPX_SYNC leave=%d\n", lst);
    }
    g_app.room_code[0] = 0;
    g_room_sync_code[0] = '\0';
    g_room_source_uri[0] = '\0';
    g_ws_last_ready_sent = false;
    g_ws_ready_announced = false;
    if (!g_app.is_demo_mode) {
      g_app.seat_count = 0;
      g_app.local_seat_index = 0;
    }
    retry_ms = 0;
    return;
  }
  if (!g_plex.ws_connected) {
    if (frame_ms < retry_ms)
      return;
    retry_ms = frame_ms + 2000;
    MpxStatus st = find_room();
    if (st == MPX_OK)
      st = mpx_plex_ws_connect_for_media(&g_plex, g_app.room_code,
                                         g_room_source_uri);
    printf("MPX_SYNC connect=%d\n", st);
    if (st != MPX_OK) {
      g_app.room_code[0] = 0;
      if (st == MPX_ERR_UNAUTHORIZED) {
        const MpxCatalogItem *item = current_media();
        if (item)
          stop_playback(item, st);
        else
          renew_pin();
      }
      return;
    }
    /* A replacement room for the same media has its own command sequence. */
    if (strcmp(g_app.room_code, g_room_sync_code)) {
      mpx_sync_init(&g_app.sync, g_plex.client_id, 0, g_app.player_paused,
                    g_app.player_pos_ms, frame_ms, mpx_drift_config_default());
      memcpy(g_room_sync_code, g_app.room_code, sizeof(g_room_sync_code));
      g_ws_do_seek = false;
    }
    g_ws_sent_command = g_app.sync.command_id;
  }
  {
    const MpxMediaPlayer *mp = &g_gx.media_ctx;
    bool playback_ready =
        mp->state == MPX_PLAYER_PLAYING || mp->state == MPX_PLAYER_PAUSED ||
        (mp->state == MPX_PLAYER_OPEN &&
         (mpx_hls_ring_buffer_health_ms(&mp->hls) >= 4000u || mp->hls.endlist));
    if (g_app.local_seat_index < g_app.seat_count) {
      g_app.seats[g_app.local_seat_index].ready = playback_ready;
    }
    if (!g_ws_ready_announced || playback_ready != g_ws_last_ready_sent) {
      MpxStatus rst = mpx_plex_ws_send_ready(&g_plex, playback_ready);
      if (rst != MPX_OK) {
        if (!g_plex.ws_connected) {
          rollback_disconnect();
        }
        return;
      }
      g_ws_last_ready_sent = playback_ready;
      g_ws_ready_announced = true;
    }
  }
  /* Send newly created local claims once; disconnect rolls back unacked claims. */
  if (g_app.sync.authority == MPX_AUTH_CLAIMED &&
      g_ws_sent_command != g_app.sync.command_id) {
    MpxStatus sent = mpx_plex_ws_send_state_ex(
        &g_plex, g_app.sync.command_id, g_app.player_pos_ms,
        g_app.player_paused, g_ws_do_seek, frame_ms);
    printf("MPX_SYNC send=%d command=%llu paused=%d\n", sent,
           (unsigned long long)g_app.sync.command_id, g_app.player_paused);
    if (sent != MPX_OK) {
      if (!g_plex.ws_connected)
        rollback_disconnect();
      else
        g_app.room_code[0] = 0;
      return;
    }
    g_ws_sent_command = g_app.sync.command_id;
  }
  for (unsigned i = 0; i < 4 && g_live && g_plex.ws_connected &&
                       g_app.screen == MPX_SCREEN_ROOM;
       ++i) {
    MpxSyncEvent evt;
    mpx_plex_ws_set_local_position(
        &g_plex, current_media() && g_gx.media_ctx.state == MPX_PLAYER_PLAYING,
        g_gx.media_ctx.position_ms);
    MpxStatus st = mpx_plex_ws_poll_room(&g_plex, &g_app, frame_ms, &evt);
    if (st == MPX_OK) {
      apply_remote(&evt);
      continue;
    }
    if (st != MPX_ERR_INCOMPLETE) {
      if (!g_plex.ws_connected)
        rollback_disconnect();
      printf("MPX_SYNC poll=%d\n", st);
    }
    break;
  }
}

/* D-pad navigation belongs to the room UI. Use the shoulders to seek. */
static bool room_input(uint32_t buttons, uint64_t frame_ms) {
  MpxSyncEvent evt = {.kind = MPX_SYNC_EVT_LOCAL_SEEK,
                      .now_ms = frame_ms,
                      .position_ms = g_gx.media_ctx.position_ms};
  if (buttons & MPX_BTN_L1)
    evt.position_ms = evt.position_ms > 10000 ? evt.position_ms - 10000 : 0;
  else if (buttons & MPX_BTN_R1) {
    evt.position_ms += 10000;
    if (g_app.player_dur_ms && evt.position_ms > g_app.player_dur_ms)
      evt.position_ms = g_app.player_dur_ms;
  } else if (buttons & MPX_BTN_PLAY_PAUSE)
    evt.kind = g_app.player_paused ? MPX_SYNC_EVT_LOCAL_PLAY
                                   : MPX_SYNC_EVT_LOCAL_PAUSE;
  else
    return false;
  MpxSyncOutcome out = mpx_sync_apply(&g_app.sync, &evt);
  g_app.player_pos_ms = out.position_ms;
  g_app.player_paused = out.paused;
  return evt.kind == MPX_SYNC_EVT_LOCAL_SEEK;
}

static void tick(MpxInputState input, uint64_t frame_ms, uint32_t delta_ms) {
  const MpxCatalogItem *previous = current_media();
  MpxScreen before = g_app.screen;
  uint64_t previous_command = g_app.sync.command_id;
  bool seek = before == MPX_SCREEN_PLAYER &&
              (input.buttons_pressed & (MPX_BTN_LEFT | MPX_BTN_RIGHT));
  if (g_app.screen == MPX_SCREEN_PIN_AUTH) {
    /* Never let the demo Continue action approve a live PIN locally. */
    bool accept = (input.buttons_pressed & MPX_BTN_ACCEPT) != 0u;
    input.buttons_pressed &= ~MPX_BTN_ACCEPT;
    mpx_app_tick(&g_app, &input, frame_ms);
    if (accept && g_app.pin_focus_idx == 1u) {
      if (request_pin() != MPX_OK) {
        printf("MPX_PLEX keeping_previous_pin\n");
      }
    } else if (accept ||
               (g_app.perf.frame_index && g_app.perf.frame_index % 60u == 0u)) {
      poll_pin();
    }
  } else {
    mpx_app_tick(&g_app, &input, frame_ms);
    if (g_live && g_app.history_request) {
      if (mpx_plex_apply_detail_history(&g_plex, &g_app) ==
          MPX_ERR_UNAUTHORIZED)
        renew_pin();
    } else if (g_live && g_app.library_pin_requested) {
      g_app.library_pin_status = mpx_plex_toggle_detail_pin(&g_plex, &g_app);
      if (g_app.library_pin_status == MPX_OK &&
          fetch_catalog() == MPX_ERR_UNAUTHORIZED)
        renew_pin();
    }
  }
  if (g_app.screen != MPX_SCREEN_ROOM)
    g_app.player_in_room = false;
  else if (g_live && before != MPX_SCREEN_ROOM)
    g_app.room_code[0] = 0;
  else if (current_media())
    seek = room_input(input.buttons_pressed, frame_ms);
  /* Both the room UI and the controller can issue a play/pause claim. */
  if (g_app.sync.command_id != previous_command)
    g_ws_do_seek = seek;
  update_media(previous, seek || g_app.marker_seek, frame_ms, delta_ms);
  update_room(frame_ms);
  MpxMediaPlayer *player = &g_gx.media_ctx;
  if (!has_pending_stop(player)) {
    next_stop_retry_ms = 0;
  } else if (!next_stop_retry_ms) {
    next_stop_retry_ms = frame_ms + 2000;
  } else if (frame_ms >= next_stop_retry_ms) {
    MpxStatus st = mpx_player_retry_stop(player);
    printf("MPX_MEDIA stop_retry=%d\n", st);
    next_stop_retry_ms = frame_ms + 2000;
  }
}

int mpx_gx_run(MpxGxConsoleModel model, const MpxAppConfig *cfg) {
  if (mpx_gx_hal_init(&g_gx, model, &g_hal) != MPX_OK) {
    return 1;
  }
  if (mpx_app_init(&g_app, cfg, 0u) != MPX_OK) {
    mpx_gx_hal_shutdown(&g_gx);
    return 1;
  }
  if (mpx_gx_media_attach(&g_codec, &g_gx) != MPX_OK) {
    mpx_gx_hal_shutdown(&g_gx);
    return 1;
  }
  g_hal.media.open_stream = open_gx_stream;
  log_memory();
  MpxStatus st = connect_plex(cfg);
  log_memory();
  if (st != MPX_OK) {
    show_demo(st);
  }

  char perf_buf[384];
  uint64_t elapsed_us = 0;
#if defined(__GAMECUBE__) || defined(__WII__)
  uint64_t prev_tick = gettime();
#endif
  for (;;) {
#if defined(__GAMECUBE__) || defined(__WII__)
    uint64_t now_tick = gettime();
    uint64_t us = ticks_to_microsecs(diff_ticks(prev_tick, now_tick));
    prev_tick = now_tick;
    uint32_t frame_time_us = us > 250000 ? 250000 : us ? (uint32_t)us : 1;
#else
    uint32_t frame_time_us = 16683;
#endif
    uint64_t previous_ms = elapsed_us / 1000;
    elapsed_us += frame_time_us;
    uint64_t frame_ms = elapsed_us / 1000;
    MpxInputState input = {0};
    g_hal.input.poll(g_hal.input.ctx, &input);
    tick(input, frame_ms, (uint32_t)(frame_ms - previous_ms));

    if (g_live)
      mpx_artwork_step(&g_artwork, &g_app, &g_plex, &g_hal.gfx);

    MpxRect vp;
    g_hal.gfx.begin_frame(g_hal.gfx.ctx, &vp);
    if (mpx_app_render(&g_app, &g_drawlist, frame_time_us) == MPX_OK) {
      g_hal.gfx.submit_drawlist(g_hal.gfx.ctx, &g_drawlist);
    }
    g_hal.gfx.end_frame(g_hal.gfx.ctx);
#ifdef MPX_GX_DEBUG_STATS
    static uint32_t last_quads;
    static uint64_t last_pts;
    if (g_gx.yuv_quads != last_quads &&
        (!last_quads || last_pts != g_codec.last_video_pts_ms)) {
      last_pts = g_codec.last_video_pts_ms;
      printf("MPX_VIDEO segments=%llu position=%llu pts=%llu yuv_quads=%lu "
             "non_uniform_y=%lu\n",
             (unsigned long long)g_gx.media_ctx.segments_fetched,
             (unsigned long long)g_gx.media_ctx.position_ms,
             (unsigned long long)last_pts, (unsigned long)g_gx.yuv_quads,
             (unsigned long)g_codec.non_uniform_y_samples);
    }
    last_quads = g_gx.yuv_quads;
#endif
    if (g_app.perf.frame_index % 60u == 0u &&
        mpx_app_format_perf_json(&g_app, perf_buf, sizeof(perf_buf), NULL) ==
            MPX_OK) {
      printf("%s\n", perf_buf);
      if (current_media()) {
        log_memory();
#ifdef MPX_GX_DEBUG_STATS
        printf("MPX_MEDIA video=%ux%u stream_type=%u video_frames_decoded=%llu "
               "aac_frames=%llu nonzero_pcm=%llu audio_frames=%llu "
               "aac_dropped=%llu ring_dropped=%llu aac_underruns=%u\n",
               g_codec.video_width, g_codec.video_height,
               g_gx.media_ctx.ts.video_stream_type,
               (unsigned long long)g_gx.media_ctx.video_frames_decoded,
               (unsigned long long)g_codec.aac.aac_frames_decoded,
               (unsigned long long)g_codec.aac.nonzero_pcm_samples,
               (unsigned long long)g_gx.media_ctx.audio_frames_decoded,
               (unsigned long long)g_codec.aac.dropped_frames,
               (unsigned long long)g_gx.audio_ctx.frames_dropped,
               aac_underruns);
#endif
      }
    }
  }
}
