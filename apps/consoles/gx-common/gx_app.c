#include "gx_app.h"
#include "gx_media_codec.h"
#include "gx_tls.h"
#include "mpx_http.h"
#include "mpx_plex.h"

#if defined(__GAMECUBE__) || defined(__WII__)
#include <gccore.h>
#include <ogc/lwp_watchdog.h>
#endif

#include <stdio.h>
#include <string.h>

static MpxApp g_app;
static MpxDrawList g_drawlist;
static MpxGxContext g_gx;
static MpxPlatformHal g_hal;
static MpxPlexClient g_plex;
static MpxGxMediaCodec g_codec;
static bool g_live;
static bool ws_last_paused;
static uint64_t ws_sent_command;
static uint8_t g_plex_io_buf[65536];

_Static_assert(sizeof(g_app) + sizeof(g_drawlist) + sizeof(g_hal) +
                       sizeof(g_plex) + sizeof(g_plex_io_buf) +
                       sizeof(g_codec) <=
                   2u * 1024u * 1024u,
               "GX app exceeds its 2 MiB MEM1 budget");

static MpxStatus request_pin(void) {
  g_live = false;
  MpxStatus st = mpx_plex_pin_request(&g_plex);
  printf("MPX_PLEX pin_request=%d\n", st);
  if (st == MPX_OK) {
    memcpy(g_app.pin_code, g_plex.pin_code, sizeof(g_app.pin_code));
    g_app.pin_focus_idx = 0;
    g_app.authenticated = false;
    mpx_app_set_screen(&g_app, MPX_SCREEN_PIN_AUTH);
  }
  return st;
}

static MpxStatus fetch_catalog(void) {
  MpxStatus st = mpx_plex_fetch_catalog(&g_plex, &g_app);
  printf("MPX_PLEX catalog=%d\n", st);
  g_live = st == MPX_OK;
  return st;
}

static MpxStatus connect_plex(const MpxAppConfig *cfg) {
  MpxStatus st = mpx_gx_hal_init_network(&g_gx, true, 20);
  printf("MPX_NET status=%d ip=%s gateway=%s\n", st, g_gx.local_ip,
         g_gx.gateway_ip);
  if (!g_gx.network_ready) {
    return st;
  }
  st = mpx_gx_tls_init(&g_gx);
  printf("MPX_TLS init=%d\n", st);
  if (st != MPX_OK)
    return st;
#ifdef MPX_PLEX_SERVER_URL
  const char *server = MPX_PLEX_SERVER_URL;
  const char *auth = server, *syncplay = server;
#else
  const char *auth = "https://plex.tv", *syncplay = "wss://together.plex.tv";
  const char *server = auth; /* Replaced by authenticated PMS discovery. */
#endif
#ifdef MPX_PLEX_AUTH_URL
  auth = MPX_PLEX_AUTH_URL;
#endif
#ifdef MPX_PLEX_SYNCPLAY_URL
  syncplay = MPX_PLEX_SYNCPLAY_URL;
#endif
  st =
      mpx_plex_init(&g_plex, g_hal.net, g_hal.storage, server,
                    cfg->local_device_id, g_plex_io_buf, sizeof(g_plex_io_buf));
  if (st == MPX_OK)
    st = mpx_plex_set_endpoints(&g_plex, auth, server, syncplay);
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

static MpxStatus close_media(const MpxCatalogItem *item) {
  MpxMediaHal *media = &g_hal.media;
  uint64_t position = g_gx.media_ctx.position_ms;
  MpxStatus st = media->close(media->ctx);
  mpx_gx_media_reset(&g_codec);
  if (st != MPX_OK)
    printf("MPX_MEDIA close=%d\n", st);
  if (item->duration_ms && g_plex.token[0]) {
    MpxStatus report = mpx_plex_report_timeline(
        &g_plex, item->rating_key, "stopped", position, item->duration_ms);
    if (report != MPX_OK)
      printf("MPX_MEDIA timeline_stop=%d\n", report);
    if (report == MPX_ERR_UNAUTHORIZED)
      return report;
  }
  return st;
}

static MpxStatus step_media(uint32_t delta_ms) {
  MpxMediaPlayer *player = &g_gx.media_ctx;
  uint64_t start = player->position_ms;
  g_codec.aac.underrun = false;
  MpxStatus st = mpx_gx_hal_step_media(&g_gx, delta_ms);
  if (st != MPX_ERR_INCOMPLETE || !g_codec.aac.underrun)
    return st;
  /* AAC access units can end just before EXTINF. Advance across the gap
   * without submitting synthetic PCM or counting it as decoded audio. */
  uint64_t advanced = player->position_ms - start;
  MpxPcmReader reader = player->read_pcm;
  player->read_pcm = NULL;
  st = mpx_gx_hal_step_media(&g_gx,
                             advanced < delta_ms ? delta_ms - advanced : 0);
  player->read_pcm = reader;
  return st;
}

static void stop_playback(const MpxCatalogItem *item, MpxStatus st) {
  printf("MPX_MEDIA stop=%d\n", st);
  if (st == MPX_ERR_UNAUTHORIZED && g_plex.token[0]) {
    MpxStatus cleared = mpx_plex_clear_token(&g_plex);
    if (cleared != MPX_OK && cleared != MPX_ERR_NOT_FOUND)
      printf("MPX_PLEX clear_token=%d\n", cleared);
  }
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
                         uint32_t delta_ms) {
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
    mpx_gx_media_reset(&g_codec);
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
  if (item != previous || g_app.perf.frame_index % 60u == 0u) {
    printf("MPX_MEDIA open=%d aac_frames=%llu nonzero_pcm=%llu "
           "audio_frames=%llu video_frames_decoded=%llu video=%ux%u "
           "pts=%llu non_uniform_y=%llu yuv_quads=%lu room=%d\n",
           st, (unsigned long long)g_codec.aac.aac_frames_decoded,
           (unsigned long long)g_codec.aac.nonzero_pcm_samples,
           (unsigned long long)g_gx.media_ctx.audio_frames_decoded,
           (unsigned long long)g_gx.media_ctx.video_frames_decoded,
           g_codec.video_width, g_codec.video_height,
           (unsigned long long)g_codec.last_video_pts_ms,
           (unsigned long long)g_codec.non_uniform_y_samples,
           (unsigned long)g_gx.yuv_quads, g_app.player_in_room);
    if (st == MPX_OK && item->duration_ms) {
      MpxStatus report = mpx_plex_report_timeline(
          &g_plex, item->rating_key, g_app.player_paused ? "paused" : "playing",
          g_app.player_pos_ms, item->duration_ms);
      if (report != MPX_OK)
        printf("MPX_MEDIA timeline=%d\n", report);
      if (report == MPX_ERR_UNAUTHORIZED)
        st = report;
    }
  }
  if (st != MPX_OK || g_gx.media_ctx.state == MPX_PLAYER_ENDED)
    stop_playback(item, st);
}

/* The live catalog has no room ID. Select the first existing membership
 * from the server when the user enters Watch Together. */
static MpxStatus find_room(void) {
  char url[272], headers[320];
  const char *base = g_plex.syncplay_base_url;
  if (!strncmp(base, "ws", 2))
    snprintf(url, sizeof(url), "http%.253s/rooms", base + 2);
  else
    snprintf(url, sizeof(url), "%s/rooms", base);
  snprintf(headers, sizeof(headers),
           "Accept: application/json\r\nX-Plex-Token: %s\r\n",
           g_plex.account_token[0] ? g_plex.account_token : g_plex.token);
  MpxHttpResponse response = {0};
  MpxStatus st =
      g_plex.net.http_request(g_plex.net.ctx, "GET", url, headers, NULL, 0,
                              g_plex_io_buf, sizeof(g_plex_io_buf), &response);
  if (st != MPX_OK)
    return st;
  if (response.status_code == 401) {
    mpx_plex_clear_token(&g_plex);
    return MPX_ERR_UNAUTHORIZED;
  }
  if (response.status_code != 200 || response.body_len > sizeof(g_plex_io_buf))
    return MPX_ERR_PROTOCOL;
  MpxStrSlice body = {(const char *)g_plex_io_buf, response.body_len};
  MpxStrSlice rooms, room, id;
  bool first = true;
  st = mpx_json_find_value(body, "rooms", &rooms);
  if (st == MPX_OK)
    st = mpx_json_array_next(&rooms, &first, &room);
  if (st == MPX_OK)
    st = mpx_json_find_value(room, "id", &id);
  if (st != MPX_OK)
    return st;
  if (id.len < 3 || id.len - 2 >= sizeof(g_app.room_code) || id.ptr[0] != '"' ||
      id.ptr[id.len - 1] != '"' || memchr(id.ptr, 0, id.len))
    return MPX_ERR_PARSE;
  memcpy(g_app.room_code, id.ptr + 1, id.len - 2);
  g_app.room_code[id.len - 2] = 0;
  return MPX_OK;
}

static void apply_remote(MpxSyncEvent *evt) {
  const MpxCatalogItem *item = current_media();
  if (item) {
    evt->has_local_position = true;
    evt->local_position_ms = g_gx.media_ctx.position_ms;
  }
  MpxSyncOutcome outcome = mpx_app_apply_remote_sync(&g_app, evt);
  ws_last_paused = g_app.player_paused;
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

static void update_room(uint64_t frame_ms) {
  static uint64_t retry_ms;
  if (!g_live || !g_app.authenticated || g_app.screen != MPX_SCREEN_ROOM) {
    if (g_plex.ws_connected) {
      MpxStatus st = mpx_plex_ws_close(&g_plex);
      if (st != MPX_OK)
        printf("MPX_SYNC close=%d\n", st);
      g_app.room_code[0] = 0;
    }
    retry_ms = 0;
    return;
  }
  if (!g_plex.ws_connected) {
    if (frame_ms < retry_ms)
      return;
    retry_ms = frame_ms + 2000;
    MpxStatus st = g_app.room_code[0] ? MPX_OK : find_room();
    if (st == MPX_OK)
      st = mpx_plex_ws_connect(&g_plex, g_app.room_code);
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
  }
  /* Keep unsent local claims across a reconnect. A remote state confirms
   * authority and can never create an outbound command. */
  if (g_app.sync.authority == MPX_AUTH_CLAIMED &&
      (ws_last_paused != g_app.player_paused ||
       ws_sent_command != g_app.sync.command_id)) {
    MpxStatus sent =
        mpx_plex_ws_send_state(&g_plex, g_app.sync.command_id,
                               g_app.player_pos_ms, g_app.player_paused);
    printf("MPX_SYNC send=%d\n", sent);
    if (sent != MPX_OK)
      return;
    ws_last_paused = g_app.player_paused;
    ws_sent_command = g_app.sync.command_id;
  }
  MpxSyncEvent evt;
  MpxStatus st = mpx_plex_ws_poll(&g_plex, frame_ms, &evt);
  if (st == MPX_OK)
    apply_remote(&evt);
  else if (st != MPX_ERR_INCOMPLETE) {
    if (!g_plex.ws_connected)
      g_app.room_code[0] = 0;
    printf("MPX_SYNC poll=%d\n", st);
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
  }
  if (g_app.screen != MPX_SCREEN_ROOM)
    g_app.player_in_room = false;
  else if (g_live && before != MPX_SCREEN_ROOM) {
    if (before == MPX_SCREEN_PLAYER && previous)
      g_app.player_in_room = true;
    ws_last_paused = g_app.player_paused;
    ws_sent_command = 0;
    mpx_sync_init(&g_app.sync, g_plex.client_id, 0, ws_last_paused,
                  g_app.player_pos_ms, frame_ms, mpx_drift_config_default());
  } else if (current_media())
    seek = room_input(input.buttons_pressed, frame_ms);
  update_media(previous, seek, delta_ms);
  update_room(frame_ms);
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
  MpxStatus st = connect_plex(cfg);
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

    MpxRect vp;
    g_hal.gfx.begin_frame(g_hal.gfx.ctx, &vp);
    if (mpx_app_render(&g_app, &g_drawlist, frame_time_us) == MPX_OK) {
      g_hal.gfx.submit_drawlist(g_hal.gfx.ctx, &g_drawlist);
    }
    g_hal.gfx.end_frame(g_hal.gfx.ctx);
    if (g_app.perf.frame_index % 60u == 0u &&
        mpx_app_format_perf_json(&g_app, perf_buf, sizeof(perf_buf), NULL) ==
            MPX_OK) {
      printf("%s\n", perf_buf);
    }
  }
}
