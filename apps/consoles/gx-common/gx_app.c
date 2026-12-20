#include "gx_app.h"
#include "gx_aac_faad.h"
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
static MpxGxAacDecoder g_aac;
static bool g_live;
static uint8_t g_plex_io_buf[65536];

_Static_assert(sizeof(g_app) + sizeof(g_drawlist) + sizeof(g_hal) +
                       sizeof(g_plex) + sizeof(g_plex_io_buf) + sizeof(g_aac) <=
                   1024u * 1024u,
               "GX app exceeds its 1 MiB MEM1 budget");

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
#ifdef MPX_PLEX_SERVER_URL
  const char *server_url = MPX_PLEX_SERVER_URL;
#else
  if (!g_gx.gateway_ip[0]) {
    return MPX_ERR_NOT_FOUND;
  }
  char server_url[64];
  snprintf(server_url, sizeof(server_url), "http://%s:32401", g_gx.gateway_ip);
#endif
  st =
      mpx_plex_init(&g_plex, g_hal.net, g_hal.storage, server_url,
                    cfg->local_device_id, g_plex_io_buf, sizeof(g_plex_io_buf));
  if (st != MPX_OK) {
    return st;
  }
#if defined(MPX_PLEX_AUTH_URL) || defined(MPX_PLEX_SYNCPLAY_URL)
  const char *auth = server_url, *syncplay = server_url;
#ifdef MPX_PLEX_AUTH_URL
  auth = MPX_PLEX_AUTH_URL;
#endif
#ifdef MPX_PLEX_SYNCPLAY_URL
  syncplay = MPX_PLEX_SYNCPLAY_URL;
#endif
  st = mpx_plex_set_endpoints(&g_plex, auth, server_url, syncplay);
  if (st != MPX_OK)
    return st;
#endif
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
  /* The catalog focuses the first populated shelf on success. */
  const MpxCatalogItem *item = mpx_app_focused_item(&g_app);
  if (item && item->rating_key[0]) {
    g_app.player_shelf = g_app.active_shelf;
    g_app.player_col = g_app.shelf_focus_col[g_app.active_shelf];
    g_app.player_kind = item->kind;
    g_app.player_dur_ms = item->duration_ms;
    g_app.player_pos_ms =
        (uint64_t)item->duration_ms * item->progress_pct / 100u;
    g_app.player_paused = false;
    mpx_app_set_screen(&g_app, MPX_SCREEN_PLAYER);
  }
}

static const MpxCatalogItem *current_media(void) {
  if (!g_live || g_app.screen != MPX_SCREEN_PLAYER ||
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
  mpx_gx_aac_reset(&g_aac);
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
  g_aac.underrun = false;
  MpxStatus st = mpx_gx_hal_step_media(&g_gx, delta_ms);
  if (st != MPX_ERR_INCOMPLETE || !g_aac.underrun)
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

static void update_media(const MpxCatalogItem *previous, uint32_t pressed,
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
    mpx_gx_aac_reset(&g_aac);
    st = mpx_plex_start_playback(&g_plex, media, item->rating_key, item->kind,
                                 g_app.player_pos_ms);
  } else if (pressed & (MPX_BTN_LEFT | MPX_BTN_RIGHT)) {
    mpx_gx_aac_reset(&g_aac);
    st = media->seek_ms(media->ctx, g_app.player_pos_ms);
  }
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
           "audio_frames=%llu\n",
           st, (unsigned long long)g_aac.aac_frames_decoded,
           (unsigned long long)g_aac.nonzero_pcm_samples,
           (unsigned long long)g_gx.media_ctx.audio_frames_decoded);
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
  if (st != MPX_OK || g_gx.media_ctx.state == MPX_PLAYER_ENDED) {
    printf("MPX_MEDIA stop=%d\n", st);
    MpxStatus closed = close_media(item);
    if (st == MPX_ERR_UNAUTHORIZED || closed == MPX_ERR_UNAUTHORIZED) {
      renew_pin();
    } else {
      mpx_app_set_screen(&g_app, MPX_SCREEN_HOME);
    }
  }
}

/* The live catalog has no room ID. Select the first existing membership
 * from the server when the user enters Watch Together. */
static MpxStatus find_room(void) {
  char url[272], headers[320];
  snprintf(url, sizeof(url), "%s/rooms", g_plex.server_base_url);
  snprintf(headers, sizeof(headers),
           "Accept: application/json\r\nX-Plex-Token: %s\r\n", g_plex.token);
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
      if (st == MPX_ERR_UNAUTHORIZED)
        renew_pin();
      return;
    }
  }
  MpxSyncEvent evt;
  MpxStatus st = mpx_plex_ws_poll(&g_plex, frame_ms, &evt);
  if (st == MPX_OK)
    mpx_app_apply_remote_sync(&g_app, &evt);
  else if (st != MPX_ERR_INCOMPLETE) {
    if (!g_plex.ws_connected)
      g_app.room_code[0] = 0;
    printf("MPX_SYNC poll=%d\n", st);
  }
}

static void tick(MpxInputState input, uint64_t frame_ms, uint32_t delta_ms) {
  const MpxCatalogItem *previous = current_media();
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
  update_media(previous, input.buttons_pressed, delta_ms);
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
  mpx_gx_aac_init(&g_aac);
  mpx_gx_aac_attach(&g_aac, &g_gx.media_ctx);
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
