#define _POSIX_C_SOURCE 200809L
/*
 * Drives the shared console runner against a real server the way a viewer
 * would, with button presses only, and photographs every page. Time is
 * simulated, so nothing waits except the network.
 */
#include "../console_app.h"
#include "live_tour.h"
#include "mpx_console_io.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"


typedef struct Tour {
  const TourOptions *options;
  SimRaster raster;
  MpxPlatformHal hal;
  MpxSockNetContext net;
  MpxPcmRingAudio pcm;
  MpxKeyValueStorage kv;
  MpxMediaPlayer player;
  MpxAppConfig cfg;
  uint64_t now_us;
  uint32_t held;
  bool ok;
} Tour;

static MpxPlayerBuffer g_player_buffer;
static HostAvDecoder g_decoder;

static MpxStatus no_input(void *ctx, MpxInputState *out) {
  (void)ctx;
  memset(out, 0, sizeof(*out));
  return MPX_OK;
}

static MpxStatus decoder_status(void *ctx) {
  (void)ctx;
  return g_decoder.error;
}

static uint64_t tour_now(void *ctx) { return ((const Tour *)ctx)->now_us; }

/* The rasterizer is only needed for the pictures that are kept. */
static MpxStatus skip_frame(void *ctx, const MpxDrawList *list) {
  (void)ctx;
  (void)list;
  return MPX_OK;
}

static MpxConsoleAppState *app(void) { return &mpx_console_state; }

static void frame(Tour *t, uint32_t buttons, uint32_t ms) {
  int16_t drain[4096 * 2];
  t->now_us += (uint64_t)ms * 1000u;
  MpxInputState input = {.buttons_pressed = buttons, .buttons_held = t->held};
  mpx_console_app_frame(app(), &t->hal, &t->cfg, input, t->now_us);
  (void)mpx_pcm_ring_pop(&t->pcm, drain, 4096u);
}

/* Until nothing on screen is still loading. */
static void settle(Tour *t) {
  int quiet = 0;
  for (int i = 0; i < 400 && quiet < 3; ++i) {
    frame(t, 0u, 50u);
    MpxConsoleAppState *s = app();
    bool busy = mpx_loader_wants(&s->loader, &s->app) ||
                s->app.want_count > 0u || s->app.search_due_ms != 0u;
    quiet = busy ? 0 : quiet + 1;
  }
  frame(t, 0u, 400u); /* Let artwork finish fading in. */
  frame(t, 0u, 400u);
}

static void press(Tour *t, uint32_t button) { frame(t, button, 50u); }

static void shoot(Tour *t, const char *page) {
  char label[64], path[512];
  const unsigned tier = (unsigned)t->cfg.tier;
  snprintf(label, sizeof(label), "tier%u-%s", tier, page);
  snprintf(path, sizeof(path), "%s/live-%s.png", t->options->out_dir, label);
  sim_forget_video(&t->raster);
  MpxStatus st = mpx_app_render(&app()->app, &app()->drawlist, 16667u);
  if (st != MPX_OK) {
    fprintf(stderr, "ERROR: render %s failed (%d)\n", label, (int)st);
    t->ok = false;
    return;
  }
  if (!sim_check(&t->raster, &app()->drawlist, label, path))
    t->ok = false;
}

static void expect(Tour *t, bool ok, const char *what) {
  printf("  [LIVE %s] tier%u %s\n", ok ? "PASS" : "FAIL", (unsigned)t->cfg.tier,
         what);
  if (!ok)
    t->ok = false;
}

static bool sign_in(Tour *t) {
  MpxConsoleAppState *s = app();
  if (s->link == MPX_CONSOLE_LINK_PIN) {
    settle(t);
    shoot(t, "pin");
    if (!t->options->auto_approve)
      return false;
    char url[320];
    MpxHttpResponse response = {0};
    uint8_t body[1024];
    snprintf(url, sizeof(url), "%s/emulate/pins/%" PRIu64 "/approve",
             t->options->server, s->plex.pin_id);
    if (t->hal.net.http_request(t->hal.net.ctx, "POST", url, "", NULL, 0u, body,
                                sizeof(body), &response) != MPX_OK)
      return false;
    for (int i = 0; i < 40 && s->link == MPX_CONSOLE_LINK_PIN; ++i)
      frame(t, 0u, 500u);
  }
  return s->link == MPX_CONSOLE_LINK_ONLINE;
}

/* Up to the first row, then left into the menu, and down to a destination. */
static bool menu_to(Tour *t, MpxScreen screen, uint16_t library) {
  MpxConsoleAppState *s = app();
  for (int i = 0; i < 40 && !s->app.menu_open; ++i)
    press(t, i % 2 == 0 && s->app.stack_depth > 0u ? MPX_BTN_BACK
                                                   : MPX_BTN_LEFT);
  for (int i = 0; i < 24; ++i)
    press(t, MPX_BTN_UP);
  for (int i = 0; i < 24; ++i) {
    MpxScreen before = s->app.screen;
    (void)before;
    if (s->app.menu_focus > 0u) {
      press(t, MPX_BTN_ACCEPT);
      settle(t);
      if (s->app.screen == screen &&
          (screen != MPX_SCREEN_LIBRARY || s->app.library == library))
        return true;
      for (int j = 0; j < 40 && !s->app.menu_open; ++j)
        press(t, MPX_BTN_LEFT);
    }
    uint8_t at = s->app.menu_focus;
    press(t, MPX_BTN_DOWN);
    if (s->app.menu_focus == at && at > 0u)
      return false;
  }
  return false;
}

static void play_and_check(Tour *t) {
  MpxConsoleAppState *s = app();
  uint64_t frames = t->player.video_frames_decoded;
  press(t, MPX_BTN_ACCEPT);
  /* A show asks the server for its next episode first. */
  for (int i = 0; i < 20 && s->app.screen != MPX_SCREEN_PLAYER; ++i)
    frame(t, 0u, 50u);
  expect(t, s->app.screen == MPX_SCREEN_PLAYER, "Play opens the player");
  /* The resume point is where it starts, not zero. */
  for (int i = 0; i < 160 && t->player.position_ms < s->app.player_pos_ms + 1u &&
                  s->app.screen == MPX_SCREEN_PLAYER;
       ++i)
    frame(t, 0u, 50u);
  uint64_t from = t->player.position_ms;
  if (g_decoder.error != MPX_OK)
    printf("  [LIVE DECODE] refused: %s (video type 0x%02X, audio 0x%02X)\n",
           g_decoder.error_detail, t->player.ts.video_stream_type,
           t->player.ts.audio_stream_type);
  for (int i = 0; i < 100 && s->app.screen == MPX_SCREEN_PLAYER; ++i)
    frame(t, 0u, 50u);
  expect(t,
         t->player.position_ms >= from + 4000u &&
             t->player.video_frames_decoded > frames &&
             g_decoder.nonzero_pcm_samples > 0u,
         "H.264 and AAC decode while the clock moves");
  printf("  [LIVE DECODE] video_frames=%" PRIu64 " size=%ux%u pcm=%" PRIu64
         " segments=%" PRIu64 " position_ms=%" PRIu64 "\n",
         t->player.video_frames_decoded, (unsigned)g_decoder.width,
         (unsigned)g_decoder.height, g_decoder.decoded_pcm_frames,
         t->player.segments_fetched, t->player.position_ms);
  if (s->app.screen != MPX_SCREEN_PLAYER)
    return;
  /* Ten seconds on, in one seek after the last press. */
  uint64_t resets = g_decoder.seek_resets;
  press(t, MPX_BTN_RIGHT);
  for (int i = 0; i < 20; ++i)
    frame(t, 0u, 50u);
  expect(t, g_decoder.seek_resets == resets + 1u, "Right skips ahead once");
  press(t, MPX_BTN_PLAY_PAUSE);
  frame(t, 0u, 50u);
  expect(t, t->player.state == MPX_PLAYER_PAUSED, "Play/Pause pauses");
  shoot(t, "player");
  press(t, MPX_BTN_MENU);
  frame(t, 0u, 400u);
  shoot(t, "player-settings");
  /* The lowest quality, which needs a new transcode from the same place. */
  uint64_t at = t->player.position_ms;
  press(t, MPX_BTN_ACCEPT);
  for (int i = 0; i < 6; ++i)
    press(t, MPX_BTN_DOWN);
  press(t, MPX_BTN_ACCEPT);
  frame(t, 0u, 50u);
  uint64_t now = t->player.position_ms;
  expect(t, s->app.quality > 0u && now + 2000u > at && now < at + 2000u &&
                t->player.state != MPX_PLAYER_IDLE,
         "changing quality keeps the place");
  press(t, MPX_BTN_BACK);
  for (int i = 0; i < 6 && s->app.screen == MPX_SCREEN_PLAYER; ++i)
    press(t, MPX_BTN_BACK);
  frame(t, 0u, 50u);
  expect(t, s->playing_key[0] == '\0' && !mpx_console_stop_pending(&t->player),
         "Back stops the transcode");
}

/* From the first tile of the open grid to another, as a viewer goes: down to its
 * row, then along. How many are in a row depends on the TV. */
static bool to_tile(Tour *t, uint32_t index) {
  const MpxList *grid = &app()->app.grid.list;
  for (uint32_t before = UINT32_MAX; grid->focus < index && grid->focus != before;) {
    before = grid->focus;
    press(t, MPX_BTN_DOWN);
    if (grid->focus > index) {
      press(t, MPX_BTN_UP);
      break;
    }
  }
  for (int i = 0; i < 8 && grid->focus < index; ++i)
    press(t, MPX_BTN_RIGHT);
  return grid->focus == index;
}

/* From the menu, or, when it is not pinned there, from All Libraries. */
static bool open_library(Tour *t, uint16_t at) {
  MpxConsoleAppState *s = app();
  if (menu_to(t, MPX_SCREEN_LIBRARY, at))
    return true;
  if (!menu_to(t, MPX_SCREEN_LIBRARIES, 0u) || !to_tile(t, at))
    return false;
  press(t, MPX_BTN_ACCEPT);
  settle(t);
  return s->app.screen == MPX_SCREEN_LIBRARY && s->app.library == at;
}

/* Every library, each with its picture behind it, and the playlists of the first
 * that has any. */
static void libraries(Tour *t) {
  MpxConsoleAppState *s = app();
  if (menu_to(t, MPX_SCREEN_LIBRARIES, 0u)) {
    settle(t);
    expect(t, s->app.grid.list.total >= s->app.library_count,
           "All Libraries has them all");
    expect(t, s->app.library_count == 0u || s->app.ambient[0] != '\0',
           "and shows a picture of the first");
    shoot(t, "all-libraries");
    if (s->app.library_count > 1u) {
      expect(t, to_tile(t, s->app.library_count - 1u), "the last can be reached");
      settle(t);
      shoot(t, "all-libraries-last");
    }
  }
  for (uint16_t at = 0u; at < s->app.library_count; ++at) {
    if ((s->app.libraries[at].type != MPX_ITEM_MOVIE &&
         s->app.libraries[at].type != MPX_ITEM_SHOW) ||
        !open_library(t, at))
      continue;
    settle(t);
    for (int i = 0; i < MPX_TAB_COUNT && s->app.tab != MPX_TAB_PLAYLISTS; ++i) {
      press(t, MPX_BTN_R1);
      settle(t);
    }
    if (s->app.tab != MPX_TAB_PLAYLISTS || s->app.grid.list.total == 0u)
      continue;
    shoot(t, "playlists");
    press(t, MPX_BTN_ACCEPT);
    settle(t);
    expect(t, s->app.screen == MPX_SCREEN_ALBUM && s->app.grid.list.total > 0u,
           "a playlist lists what is in it");
    shoot(t, "playlist");
    press(t, MPX_BTN_DOWN);
    settle(t);
    shoot(t, "playlist-row");
    return;
  }
}

/* An artist, an album, and a song that plays on behind Home. */
static void music(Tour *t) {
  MpxConsoleAppState *s = app();
  uint16_t at = 0u;
  while (at < s->app.library_count &&
         s->app.libraries[at].type != MPX_ITEM_ARTIST)
    ++at;
  if (at == s->app.library_count)
    return;
  if (!open_library(t, at)) {
    expect(t, false, "the music library opens");
    return;
  }
  press(t, MPX_BTN_R1);
  settle(t);
  shoot(t, "music-library");
  press(t, MPX_BTN_ACCEPT);
  settle(t);
  press(t, MPX_BTN_DOWN);
  shoot(t, "artist");
  press(t, MPX_BTN_ACCEPT);
  settle(t);
  expect(t, s->app.screen == MPX_SCREEN_ALBUM && s->app.grid.list.total > 0u,
         "an album lists its tracks");
  press(t, MPX_BTN_DOWN);
  if (t->options->play) {
    const uint64_t heard = g_decoder.nonzero_pcm_samples;
    press(t, MPX_BTN_ACCEPT);
    for (int i = 0; i < 40; ++i)
      frame(t, 0u, 50u);
    settle(t);
    shoot(t, "album");
    (void)menu_to(t, MPX_SCREEN_HOME, 0u);
    settle(t);
    for (int i = 0; i < 40; ++i)
      frame(t, 0u, 50u);
    shoot(t, "home-music");
    expect(t,
           s->app.music_on && s->app.screen == MPX_SCREEN_HOME &&
               g_decoder.nonzero_pcm_samples > heard + 96000u &&
               t->player.ts.video_pes_count == 0u,
           "a song is heard while Home is open, with no video in it");
    for (int i = 0; i < 12 && !s->app.on_song; ++i)
      press(t, MPX_BTN_DOWN);
    press(t, MPX_BTN_ACCEPT);
    settle(t);
    shoot(t, "music");
    for (uint32_t i = 0u; i < 60u && s->app.music_on; ++i)
      press(t, MPX_BTN_R1);
    frame(t, 0u, 50u);
    expect(t, !s->app.music_on && s->playing_key[0] == '\0',
           "it ends after the last track");
  }
}

static void tour(Tour *t) {
  MpxConsoleAppState *s = app();
  settle(t);
  expect(t, s->app.screen == MPX_SCREEN_HOME && s->app.home_count > 0u,
         "Home has shelves");
  shoot(t, "home");
  expect(t, s->artwork.loaded > 0u && s->artwork.failed == 0u, "artwork loads");
  press(t, MPX_BTN_DOWN);
  press(t, MPX_BTN_RIGHT);
  settle(t);
  shoot(t, "home-down");
  press(t, MPX_BTN_MENU);
  frame(t, 0u, 400u);
  shoot(t, "options");
  press(t, MPX_BTN_BACK);

  expect(t, menu_to(t, MPX_SCREEN_LIBRARY, 0u), "the menu opens a library");
  shoot(t, "recommended");
  press(t, MPX_BTN_R1);
  settle(t);
  const MpxList *grid = &s->app.grid.list;
  expect(t, grid->load == MPX_LOAD_READY && grid->total > 0u, "Library lists");
  shoot(t, "library");
  /* To the very end, a page of rows at a time, and every tile is there. */
  t->held = MPX_BTN_DOWN;
  for (int i = 0; i < 2000 && grid->focus + 1u < grid->total &&
                  grid->focus + (uint32_t)MPX_FRAME_GRID_COLUMNS < grid->total;
       ++i)
    frame(t, 0u, 120u);
  t->held = 0u;
  press(t, MPX_BTN_DOWN);
  settle(t);
  uint32_t from, count;
  mpx_app_grid_window(&s->app, &from, &count);
  char line[96];
  snprintf(line, sizeof(line), "the grid reaches the last of %u items",
           (unsigned)grid->total);
  expect(t,
         mpx_app_focused_item(&s->app) != NULL &&
             mpx_list_missing(grid, s->app.grid.items, from, count) ==
                 grid->total,
         line);
  shoot(t, "library-end");
  press(t, MPX_BTN_ACCEPT);
  settle(t);
  expect(t, s->app.screen == MPX_SCREEN_DETAIL &&
                s->app.detail.load == MPX_LOAD_READY,
         "a movie opens its page");
  shoot(t, "movie");
  uint32_t kept = grid->focus;
  (void)kept;
  press(t, MPX_BTN_DOWN);
  settle(t);
  shoot(t, "movie-cast");
  press(t, MPX_BTN_UP);
  if (t->options->play)
    play_and_check(t);

  libraries(t);
  music(t);
  uint16_t shows = 0u;
  while (shows < s->app.library_count &&
         s->app.libraries[shows].type != MPX_ITEM_SHOW)
    ++shows;
  if (menu_to(t, MPX_SCREEN_LIBRARY, shows)) {
    press(t, MPX_BTN_R1);
    settle(t);
    press(t, MPX_BTN_ACCEPT);
    settle(t);
    shoot(t, "show");
    press(t, MPX_BTN_DOWN);
    press(t, MPX_BTN_ACCEPT);
    settle(t);
    expect(t, s->app.screen == MPX_SCREEN_SEASON &&
                  s->app.shelves[0].list.total > 0u,
           "a season lists its episodes");
    shoot(t, "season");
  }
  expect(t, menu_to(t, MPX_SCREEN_SEARCH, 0u), "the menu opens Search");
  settle(t);
  expect(t, s->app.browse_count > 0u && s->app.browse[0].list.total > 0u,
         "Search has categories before anything is typed");
  shoot(t, "search-before-typing");
  /* "o" then "r", typed on the drawn keyboard. */
  press(t, MPX_BTN_RIGHT);
  press(t, MPX_BTN_RIGHT);
  press(t, MPX_BTN_DOWN);
  press(t, MPX_BTN_DOWN);
  press(t, MPX_BTN_ACCEPT);
  for (int i = 0; i < 3; ++i)
    press(t, MPX_BTN_RIGHT);
  press(t, MPX_BTN_ACCEPT);
  settle(t);
  expect(t, !strcmp(s->app.query, "or") && s->app.shelf_count > 0u,
         "typing finds results");
  shoot(t, "search");
  if (s->app.has_live_tv) {
    expect(t, menu_to(t, MPX_SCREEN_GUIDE, 0u), "the menu opens the guide");
    settle(t);
    shoot(t, "guide");
    /* Tunes only on the emulator: a real tuner belongs to someone. */
    if (t->options->play && t->options->auto_approve) {
      press(t, MPX_BTN_ACCEPT);
      for (int i = 0; i < 60; ++i)
        frame(t, 0u, 50u);
      expect(t,
             s->app.screen == MPX_SCREEN_PLAYER &&
                 !strncmp(s->playing_key, "/livetv/sessions/", 17) &&
                 t->player.position_ms > 1000u,
             "a program on now tunes and plays");
      shoot(t, "live-player");
      const uint64_t live = t->player.position_ms;
      press(t, MPX_BTN_L1);
      for (int i = 0; i < 20; ++i)
        frame(t, 0u, 50u);
      expect(t,
             s->app.screen == MPX_SCREEN_PLAYER &&
                 t->player.position_ms + 7000u < live &&
                 mpx_app_live_lag_ms(&s->app) > 0u,
             "L1 goes back within a channel");
      shoot(t, "live-behind");
      press(t, MPX_BTN_BACK);
      press(t, MPX_BTN_BACK);
      frame(t, 0u, 50u);
      expect(t, s->app.screen == MPX_SCREEN_GUIDE && s->playing_key[0] == '\0',
             "Back returns to the guide");
    }
  }
}

bool live_tour(const TourOptions *options, MpxTier tier, MpxPad pad) {
  static Tour t;
  const bool sd = tier == MPX_TIER_4;
  memset(&t, 0, sizeof(t));
  t.options = options;
  t.ok = true;
  t.now_us = 1000000u;
  /* Tiers run at once, and a transcode session is named after the device. */
  static char device[24];
  snprintf(device, sizeof(device), "mpx-host-sim-%u", (unsigned)tier);
  t.cfg = (MpxAppConfig){"host-sim", device, tier, 0u, pad, false};
  MpxLayoutMetrics m = mpx_layout_for_tier(tier);
  if (!sim_init(&t.raster, (uint32_t)m.viewport.w, (uint32_t)m.viewport.h, sd))
    return false;
  t.hal.gfx = sim_gfx(&t.raster);
  t.hal.gfx.submit_drawlist = skip_frame;
  t.hal.input.poll = no_input;
  bool ok = mpx_sock_net_init(&t.net, 15000u, &t.hal.net) == MPX_OK &&
            mpx_pcm_ring_init(&t.pcm, &t.hal.audio) == MPX_OK &&
            mpx_kv_storage_init_ram(&t.kv, &t.hal.storage) == MPX_OK &&
            mpx_player_init(&t.player, t.hal.net, &t.hal.audio,
                            g_player_buffer.net_buf,
                            sizeof(g_player_buffer.net_buf),
                            &t.hal.media) == MPX_OK &&
            host_av_decoder_init(&g_decoder) == MPX_OK &&
            host_av_decoder_attach(&g_decoder, &t.player) == MPX_OK;
  if (!ok) {
    fprintf(stderr, "ERROR: host network, audio or decoder setup failed\n");
    return false;
  }
  t.raster.live_video = &g_decoder;
  MpxConsoleAppState *s = app();
  s->hooks = (MpxConsoleHooks){
      .ctx = &t, .decoder_status = decoder_status, .now_us = tour_now};
  if (options->token != NULL) {
    /* As if a PIN had been approved on an earlier boot. */
    static uint8_t io[65536];
    MpxPlexClient seed;
#ifdef MPX_CONSOLE_TLS
    (void)mpx_console_attach_tls(s, &t.net);
#endif
    ok = mpx_plex_init(&seed, t.hal.net, t.hal.storage, options->server,
                       device, io, sizeof(io)) == MPX_OK &&
         mpx_plex_check_identity(&seed) == MPX_OK;
    if (ok) {
      mpx_copy_text(seed.token, sizeof(seed.token), options->token);
      mpx_copy_text(seed.account_token, sizeof(seed.account_token),
                    options->account_token != NULL ? options->account_token
                                                   : options->token);
      ok = mpx_plex_save_token(&seed) == MPX_OK;
    }
    if (!ok)
      fprintf(stderr, "ERROR: the server did not answer /identity\n");
    mpx_sock_net_detach_tls(&t.net);
    mpx_console_app_release(s); /* Starting attaches TLS again. */
  }
  /* Real accounts live at plex.tv; the emulator is its own plex.tv. */
  if (ok && options->auto_approve)
    ok = setenv("MPX_PLEX_AUTH_URL", options->server, 1) == 0 &&
         setenv("MPX_PLEX_TOGETHER_URL", options->server, 1) == 0 &&
         setenv("MPX_PLEX_SYNCPLAY_URL", options->server, 1) == 0;
  if (!ok) {
    sim_free(&t.raster);
    host_av_decoder_free(&g_decoder);
    return false;
  }
  ok = mpx_console_app_start(s, &t.hal, &t.player, &t.net, &t.cfg,
                               options->server) == MPX_OK;
  if (ok && !sign_in(&t)) {
    fprintf(stderr, "ERROR: not signed in to %s (link=%d)\n", options->server,
            (int)s->link);
    ok = false;
  }
  if (ok)
    tour(&t);
  mpx_console_app_finish(s, &t.hal);
  mpx_sock_net_shutdown(&t.net);
  mpx_console_app_release(s);
  sim_free(&t.raster);
  host_av_decoder_free(&g_decoder);
  return ok && t.ok;
}
