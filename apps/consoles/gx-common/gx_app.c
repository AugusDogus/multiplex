#include "gx_app.h"
#include "mpx_plex.h"

#include <stdio.h>
#include <string.h>

static MpxApp g_app;
static MpxDrawList g_drawlist;
static MpxGxContext g_gx;
static MpxPlatformHal g_hal;
static MpxPlexClient g_plex;
static uint8_t g_plex_io_buf[65536];

_Static_assert(sizeof(g_app) + sizeof(g_drawlist) + sizeof(g_hal) +
                       sizeof(g_plex) + sizeof(g_plex_io_buf) <=
                   1024u * 1024u,
               "GX app exceeds its 1 MiB MEM1 budget");

static MpxStatus request_pin(void) {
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
  MpxStatus loaded = mpx_plex_load_token(&g_plex);
  st = mpx_plex_check_identity(&g_plex);
  printf("MPX_PLEX identity=%d credentials_load=%d\n", st, loaded);
  if (st != MPX_OK) {
    return st;
  }
  return loaded == MPX_OK ? fetch_catalog() : request_pin();
}

static void show_demo(MpxStatus reason) {
  printf("MPX_PLEX offline_demo=%d\n", reason);
  mpx_app_seed_demo(&g_app);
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
  if (g_app.screen != MPX_SCREEN_PLAYER ||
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

static void update_media(const MpxCatalogItem *previous, uint32_t pressed) {
  const MpxCatalogItem *item = current_media();
  MpxMediaHal *media = &g_hal.media;
  if (!item) {
    if (previous) {
      media->close(media->ctx);
    }
    return;
  }

  MpxStatus st = MPX_OK;
  if (item != previous) {
    st = mpx_plex_start_playback(&g_plex, media, item->rating_key, item->kind,
                                 g_app.player_pos_ms);
    printf("MPX_MEDIA open=%d\n", st);
  } else if (pressed & (MPX_BTN_LEFT | MPX_BTN_RIGHT)) {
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
    st = mpx_gx_hal_step_media(&g_gx, 17u);
  }
  if (st == MPX_OK) {
    st = media->get_position_ms(media->ctx, &g_app.player_pos_ms);
  }
  if (st != MPX_OK || g_gx.media_ctx.state == MPX_PLAYER_ENDED) {
    printf("MPX_MEDIA stop=%d\n", st);
    media->close(media->ctx);
    mpx_app_set_screen(&g_app, MPX_SCREEN_HOME);
  }
}

static void tick(MpxInputState input, uint64_t frame_ms) {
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
  update_media(previous, input.buttons_pressed);
}

int mpx_gx_run(MpxGxConsoleModel model, const MpxAppConfig *cfg) {
  if (mpx_gx_hal_init(&g_gx, model, &g_hal) != MPX_OK) {
    return 1;
  }
  if (mpx_app_init(&g_app, cfg, 0u) != MPX_OK) {
    mpx_gx_hal_shutdown(&g_gx);
    return 1;
  }
  MpxStatus st = connect_plex(cfg);
  if (st != MPX_OK) {
    show_demo(st);
  }

  char perf_buf[384];
  for (uint64_t frame_ms = 0u;; frame_ms += 17u) {
    MpxInputState input = {0};
    g_hal.input.poll(g_hal.input.ctx, &input);
    tick(input, frame_ms);

    MpxRect vp;
    g_hal.gfx.begin_frame(g_hal.gfx.ctx, &vp);
    if (mpx_app_render(&g_app, &g_drawlist, 16683u) == MPX_OK) {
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
