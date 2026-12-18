#include "mpx_app.h"
#include "../../tokens/generated/mpx_tokens.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* ============================================================================
 * Static Presets & Helpers (Zero Malloc)
 * ============================================================================ */

static const char *const k_reaction_labels[MPX_APP_REACTION_CHOICES] = {
    "POPCORN", "FIRE", "LAUGH", "CLAP", "HEART"};

static const char *const k_quick_chats[4] = {
    "Ready to roll!", "Audio synced great", "Hold 10s please",
    "What a scene!"};

static const char *const k_audio_tracks[2] = {
    "Audio: Original 5.1 Surround", "Audio: Stereo Downmix (AAC)"};

static const char *const k_sub_tracks[2] = {"Subtitles: Off",
                                            "Subtitles: English (SDH)"};

static void copy_cstr(char *dst, size_t cap, const char *src) {
  if (dst == NULL || cap == 0u) {
    return;
  }
  if (src == NULL) {
    dst[0] = '\0';
    return;
  }
  size_t i = 0u;
  for (; i + 1u < cap && src[i] != '\0'; ++i) {
    dst[i] = src[i];
  }
  dst[i] = '\0';
}

static void init_item(MpxCatalogItem *it, MpxMediaKind kind, uint32_t tex_id,
                      uint32_t dur_ms, uint8_t progress, uint16_t chan,
                      const char *title, const char *sub, const char *meta) {
  memset(it, 0, sizeof(*it));
  it->kind = kind;
  it->texture_id = tex_id;
  it->duration_ms = dur_ms;
  it->progress_pct = progress;
  it->channel_number = chan;
  copy_cstr(it->title, sizeof(it->title), title);
  copy_cstr(it->subtitle, sizeof(it->subtitle), sub);
  copy_cstr(it->metadata, sizeof(it->metadata), meta);
}

static void seed_default_catalog(MpxApp *app) {
  /* Shelf 0: Movies */
  MpxCatalogShelf *m = &app->shelves[0];
  m->kind = MPX_MEDIA_MOVIE;
  copy_cstr(m->heading, sizeof(m->heading), "MOVIES");
  m->item_count = 6u;
  init_item(&m->items[0], MPX_MEDIA_MOVIE, 101u, 7680000u, 38u, 0u,
            "Solaris Drift", "2026 | 2h08m",
            "SCI-FI | 4K HDR10 | DIRECT PLAY | WATCH TOGETHER");
  init_item(&m->items[1], MPX_MEDIA_MOVIE, 102u, 6420000u, 0u, 0u,
            "Glass Harbor", "2025 | 1h47m",
            "THRILLER | 1080P | DTS-HD | DIRECT PLAY");
  init_item(&m->items[2], MPX_MEDIA_MOVIE, 103u, 8100000u, 72u, 0u,
            "Kestrel Run", "2024 | 2h15m",
            "ACTION | 4K DOLBY VISION | HLS 8 MBPS");
  init_item(&m->items[3], MPX_MEDIA_MOVIE, 104u, 5940000u, 15u, 0u,
            "Autumn Signal", "2024 | 1h39m",
            "DRAMA | 1080P | AAC STEREO");
  init_item(&m->items[4], MPX_MEDIA_MOVIE, 105u, 7020000u, 0u, 0u,
            "Cobalt Express", "2023 | 1h57m",
            "MYSTERY | 4K | WATCH TOGETHER READY");
  init_item(&m->items[5], MPX_MEDIA_MOVIE, 106u, 6180000u, 90u, 0u,
            "North Star 77", "2022 | 1h43m",
            "DOCUMENTARY | 1080P | DIRECT PLAY");

  /* Shelf 1: TV Shows */
  MpxCatalogShelf *tv = &app->shelves[1];
  tv->kind = MPX_MEDIA_TV;
  copy_cstr(tv->heading, sizeof(tv->heading), "TV SHOWS");
  tv->item_count = 6u;
  init_item(&tv->items[0], MPX_MEDIA_TV, 201u, 3180000u, 62u, 0u,
            "Orbital Line", "S2 E04 | 53m",
            "TV SERIES | S2E04 COLD APOGEE | 1080P");
  init_item(&tv->items[1], MPX_MEDIA_TV, 202u, 2760000u, 20u, 0u,
            "Red Mesa", "S1 E08 | 46m",
            "TV SERIES | S1E08 DUST DEVIL | 4K");
  init_item(&tv->items[2], MPX_MEDIA_TV, 203u, 1680000u, 0u, 0u,
            "Night Shift", "S4 E02 | 28m",
            "COMEDY | S4E02 GRAVEYARD | DIRECT PLAY");
  init_item(&tv->items[3], MPX_MEDIA_TV, 204u, 3420000u, 85u, 0u,
            "Fjord Watch", "S3 E01 | 57m",
            "CRIME | S3E01 WINTER TIDE | 1080P");
  init_item(&tv->items[4], MPX_MEDIA_TV, 205u, 2580000u, 0u, 0u,
            "Signal Corps", "S1 E03 | 43m",
            "HISTORY | S1E03 SHORTWAVE | 1080P");
  init_item(&tv->items[5], MPX_MEDIA_TV, 206u, 2940000u, 44u, 0u,
            "Citadel Nine", "S2 E09 | 49m",
            "SCI-FI | S2E09 ZERO HOUR | 4K HDR");

  /* Shelf 2: Live TV (EPG Channels) */
  MpxCatalogShelf *ltv = &app->shelves[2];
  ltv->kind = MPX_MEDIA_LIVE_TV;
  copy_cstr(ltv->heading, sizeof(ltv->heading), "LIVE TV");
  ltv->item_count = 6u;
  init_item(&ltv->items[0], MPX_MEDIA_LIVE_TV, 301u, 3600000u, 55u, 41u,
            "CH 4.1 News", "Evening Desk",
            "LIVE TV | HDHOMERUN TUNER 0 | 1080I MPEG-2");
  init_item(&ltv->items[1], MPX_MEDIA_LIVE_TV, 302u, 7200000u, 30u, 72u,
            "CH 7.2 Sports", "Overtime",
            "LIVE TV | 720P 60FPS | ZERO-BUFFER HLS");
  init_item(&ltv->items[2], MPX_MEDIA_LIVE_TV, 303u, 3600000u, 75u, 91u,
            "CH 9.1 Cinema", "Noir Hour",
            "LIVE TV | 480P SD | DIRECT MPEG-TS");
  init_item(&ltv->items[3], MPX_MEDIA_LIVE_TV, 304u, 1800000u, 40u, 114u,
            "CH 11.4 Sci", "Ocean Live",
            "LIVE TV | 1080P | CLOSED CAPTIONS");
  init_item(&ltv->items[4], MPX_MEDIA_LIVE_TV, 305u, 3600000u, 15u, 131u,
            "CH 13.1 Retro", "90s Arcade",
            "LIVE TV | 480I CRT FRIENDLY | STEREO");
  init_item(&ltv->items[5], MPX_MEDIA_LIVE_TV, 306u, 3600000u, 80u, 221u,
            "CH 22.1 Music", "Synth Live",
            "LIVE TV | 720P | 256 KBPS AAC");

  /* Shelf 3: Music */
  MpxCatalogShelf *mus = &app->shelves[3];
  mus->kind = MPX_MEDIA_MUSIC;
  copy_cstr(mus->heading, sizeof(mus->heading), "MUSIC");
  mus->item_count = 6u;
  init_item(&mus->items[0], MPX_MEDIA_MUSIC, 401u, 254000u, 42u, 0u,
            "Midnight Tape", "Vela | 4:14",
            "FLAC 24-BIT 48KHZ | TRACK 03 OF 11");
  init_item(&mus->items[1], MPX_MEDIA_MUSIC, 402u, 218000u, 0u, 0u,
            "Analog Bloom", "Kora | 3:38",
            "MP3 320 KBPS | ALBUM: WARM TAPE");
  init_item(&mus->items[2], MPX_MEDIA_MUSIC, 403u, 312000u, 0u, 0u,
            "Harbor Rain", "Soren | 5:12",
            "FLAC 16-BIT 44.1KHZ | AMBIENT");
  init_item(&mus->items[3], MPX_MEDIA_MUSIC, 404u, 196000u, 0u, 0u,
            "Neon Arcade", "Pulse | 3:16",
            "AAC 256 KBPS | OST EDITION");
  init_item(&mus->items[4], MPX_MEDIA_MUSIC, 405u, 285000u, 0u, 0u,
            "Static Choir", "Echo | 4:45",
            "FLAC LOSSLESS | LIVE AT REYKJAVIK");
  init_item(&mus->items[5], MPX_MEDIA_MUSIC, 406u, 240000u, 0u, 0u,
            "Copper Skies", "Maren | 4:00",
            "FLAC 24-BIT | JAZZ QUARTET");

  /* Shelf 4: Photos */
  MpxCatalogShelf *ph = &app->shelves[4];
  ph->kind = MPX_MEDIA_PHOTO;
  copy_cstr(ph->heading, sizeof(ph->heading), "PHOTOS");
  ph->item_count = 6u;
  init_item(&ph->items[0], MPX_MEDIA_PHOTO, 501u, 6000u, 0u, 0u,
            "Kyoto Dusk", "2026 | 42p",
            "PHOTO ALBUM | 35MM F/2.0 | 4:3 LIGHTBOX");
  init_item(&ph->items[1], MPX_MEDIA_PHOTO, 502u, 6000u, 0u, 0u,
            "Alps Ridge", "2026 | 19p",
            "PHOTO ALBUM | SNOWFALL | 16:9 WIDE");
  init_item(&ph->items[2], MPX_MEDIA_PHOTO, 503u, 6000u, 0u, 0u,
            "CRT Lab Bench", "2026 | 28p",
            "HARDWARE ARCHIVE | PVM-20M4U | 480I");
  init_item(&ph->items[3], MPX_MEDIA_PHOTO, 504u, 6000u, 0u, 0u,
            "Pacific Coast", "2025 | 64p",
            "ROAD TRIP | SUNSET | RAW JPEG");
  init_item(&ph->items[4], MPX_MEDIA_PHOTO, 505u, 6000u, 0u, 0u,
            "Night Market", "2025 | 31p",
            "STREET PHOTOGRAPHY | ISO 1600");
  init_item(&ph->items[5], MPX_MEDIA_PHOTO, 506u, 6000u, 0u, 0u,
            "Studio Setup", "2025 | 15p",
            "AUDIO GEAR | ANALOG MIXER");
}

static void seed_default_room(MpxApp *app, const char *local_dev,
                              uint64_t now_ms) {
  copy_cstr(app->room_code, sizeof(app->room_code), "MPX-4821");
  (void)mpx_sync_init(&app->sync, local_dev, 12u, false, 1420000u, now_ms,
                      mpx_drift_config_default());
  app->last_drift_ms = 12;
  app->sync_ok = true;

  app->seat_count = 4u;
  app->local_seat_index = 0u;

  memset(&app->seats, 0, sizeof(app->seats));
  app->seats[0].participant.plex_user_id = 101u;
  copy_cstr(app->seats[0].participant.device_id,
            sizeof(app->seats[0].participant.device_id), local_dev);
  app->seats[0].participant.can_create_room = false;
  app->seats[0].participant.is_present = true;
  copy_cstr(app->seats[0].display_name, sizeof(app->seats[0].display_name),
            "YOU (CONSOLE)");
  app->seats[0].ready = true;

  app->seats[1].participant.plex_user_id = 100u;
  copy_cstr(app->seats[1].participant.device_id,
            sizeof(app->seats[1].participant.device_id), "rune-desktop-01");
  app->seats[1].participant.can_create_room = true;
  app->seats[1].participant.is_present = true;
  copy_cstr(app->seats[1].display_name, sizeof(app->seats[1].display_name),
            "AUGIE (HOST)");
  app->seats[1].ready = true;

  app->seats[2].participant.plex_user_id = 102u;
  copy_cstr(app->seats[2].participant.device_id,
            sizeof(app->seats[2].participant.device_id), "tvos-livingroom");
  app->seats[2].participant.can_create_room = true;
  app->seats[2].participant.is_present = true;
  copy_cstr(app->seats[2].display_name, sizeof(app->seats[2].display_name),
            "MAYA (TVOS)");
  app->seats[2].ready = true;

  app->seats[3].participant.plex_user_id = 103u;
  copy_cstr(app->seats[3].participant.device_id,
            sizeof(app->seats[3].participant.device_id), "web-guest-04");
  app->seats[3].participant.can_create_room = false;
  app->seats[3].participant.is_present = false;
  copy_cstr(app->seats[3].display_name, sizeof(app->seats[3].display_name),
            "KAI (OFFLINE)");
  app->seats[3].ready = false;

  (void)mpx_social_init(&app->social, 16u, 8u);
  MpxChatMessage c1 = {"c1", 100u, "AUGIE", "SyncPlay v1.6.4 locked in",
                       now_ms};
  MpxChatMessage c2 = {"c2", 102u, "MAYA", "CRT 480i looks super crisp!",
                       now_ms};
  MpxChatMessage c3 = {"c3", 101u, "YOU", "Ready when everyone is set", now_ms};
  (void)mpx_social_push_chat(&app->social, &c1);
  (void)mpx_social_push_chat(&app->social, &c2);
  (void)mpx_social_push_chat(&app->social, &c3);

  MpxReactionEvent rx = {"r1", 102u, "POPCORN", now_ms};
  (void)mpx_social_push_reaction(&app->social, &rx);
  app->last_reaction_burst_ms = now_ms;
  copy_cstr(app->last_reaction_label, sizeof(app->last_reaction_label),
            "POPCORN");
}

static uint64_t default_budget_for_tier(MpxTier tier) {
  switch (tier) {
  case MPX_TIER_4:
    return UINT64_C(24) * 1024u * 1024u;
  case MPX_TIER_3:
    return UINT64_C(256) * 1024u * 1024u;
  case MPX_TIER_2:
  case MPX_TIER_1:
  default:
    return UINT64_C(1024) * 1024u * 1024u;
  }
}

static void init_empty_shelves(MpxApp *app) {
  static const struct {
    MpxMediaKind kind;
    const char *heading;
  } k_shelves[MPX_APP_SHELF_COUNT] = {
      {MPX_MEDIA_MOVIE, "MOVIES"},
      {MPX_MEDIA_TV, "TV SHOWS"},
      {MPX_MEDIA_LIVE_TV, "LIVE TV"},
      {MPX_MEDIA_MUSIC, "MUSIC"},
      {MPX_MEDIA_PHOTO, "PHOTOS"},
  };
  for (size_t i = 0u; i < MPX_APP_SHELF_COUNT; ++i) {
    memset(&app->shelves[i], 0, sizeof(app->shelves[i]));
    app->shelves[i].kind = k_shelves[i].kind;
    copy_cstr(app->shelves[i].heading, sizeof(app->shelves[i].heading),
              k_shelves[i].heading);
    app->shelves[i].item_count = 0u;
  }
}

MpxStatus mpx_app_init(MpxApp *app, const MpxAppConfig *cfg, uint64_t now_ms) {
  if (app == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(app, 0, sizeof(*app));
  const char *plat = (cfg != NULL && cfg->platform_name != NULL)
                         ? cfg->platform_name
                         : "host-sim";
  const char *dev = (cfg != NULL && cfg->local_device_id != NULL)
                        ? cfg->local_device_id
                        : "console-01";
  MpxTier tier = cfg != NULL ? cfg->tier : MPX_TIER_4;

  copy_cstr(app->platform_name, sizeof(app->platform_name), plat);
  app->tier = tier;
  app->screen = MPX_SCREEN_PIN_AUTH;
  app->prev_screen = MPX_SCREEN_PIN_AUTH;
  app->now_ms = now_ms;
  app->last_frame_ms = now_ms;

  app->pin_code[0] = '\0';
  app->pin_expires_sec = 0u;
  app->authenticated = false;

  app->home_zone = MPX_HOME_FOCUS_SHELF;
  app->active_shelf = 0u;

  init_empty_shelves(app);
  (void)mpx_sync_init(&app->sync, dev, 0u, true, 0u, now_ms,
                      mpx_drift_config_default());
  (void)mpx_social_init(&app->social, 16u, 8u);
  (void)mpx_hls_ring_init(&app->hls_ring);

  app->player_kind = MPX_MEDIA_MOVIE;
  app->player_paused = true;

  copy_cstr(app->perf.platform, sizeof(app->perf.platform), app->platform_name);
  app->perf.tier = tier;
  app->perf.mem_budget_bytes =
      (cfg != NULL && cfg->mem_budget_bytes > 0u)
          ? cfg->mem_budget_bytes
          : default_budget_for_tier(tier);
  app->perf.buffer_health_ms = 0u;
  app->perf.active_media_kind = MPX_MEDIA_MOVIE;
  return MPX_OK;
}

MpxStatus mpx_app_seed_demo(MpxApp *app) {
  if (app == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  char local_dev[MPX_DEVICE_ID_MAX];
  copy_cstr(local_dev, sizeof(local_dev),
            app->sync.local_device_id[0] != '\0' ? app->sync.local_device_id
                                                 : "console-01");

  app->screen = MPX_SCREEN_HOME;
  app->prev_screen = MPX_SCREEN_HOME;
  copy_cstr(app->pin_code, sizeof(app->pin_code), "K7M4");
  app->pin_expires_sec = 295u;
  app->authenticated = true;

  app->home_zone = MPX_HOME_FOCUS_SHELF;
  app->active_shelf = 0u;
  app->shelf_focus_col[0] = 0u;
  app->shelf_focus_col[1] = 1u;
  app->shelf_focus_col[2] = 0u;
  app->shelf_focus_col[3] = 0u;
  app->shelf_focus_col[4] = 0u;

  seed_default_catalog(app);
  seed_default_room(app, local_dev, app->now_ms);

  app->player_kind = MPX_MEDIA_MOVIE;
  app->player_shelf = 0u;
  app->player_col = 0u;
  app->player_pos_ms = 1420000u;
  app->player_dur_ms = app->shelves[0].items[0].duration_ms;
  app->player_paused = false;
  return MPX_OK;
}

MpxStatus mpx_app_set_screen(MpxApp *app, MpxScreen screen) {
  if (app == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  app->prev_screen = app->screen;
  app->screen = screen;
  return MPX_OK;
}

const MpxCatalogItem *mpx_app_focused_item(const MpxApp *app) {
  if (app == NULL) {
    return NULL;
  }
  uint8_t s = app->active_shelf < MPX_APP_SHELF_COUNT ? app->active_shelf : 0u;
  const MpxCatalogShelf *sh = &app->shelves[s];
  if (sh->item_count == 0u) {
    return NULL;
  }
  uint8_t c = app->shelf_focus_col[s];
  if (c >= sh->item_count) {
    c = (uint8_t)(sh->item_count - 1u);
  }
  return &sh->items[c];
}

static void update_shelf_scroll_target(MpxApp *app, uint8_t shelf_idx,
                                       uint64_t now_ms) {
  MpxLayoutMetrics layout = mpx_layout_for_tier(app->tier);
  int32_t step = (int32_t)layout.poster_w + (int32_t)layout.poster_gap;
  int32_t visible_full = (int32_t)layout.safe_rect.w / (step > 0 ? step : 1);
  if (visible_full < 1) {
    visible_full = 1;
  }
  int32_t col = (int32_t)app->shelf_focus_col[shelf_idx];
  int32_t target = 0;
  if (col >= visible_full - 1 && col > 0) {
    target = (col - (visible_full - 2)) * step;
  }
  if (target < 0) {
    target = 0;
  }
  if (target != app->shelf_scroll_to[shelf_idx]) {
    app->shelf_scroll_from[shelf_idx] = app->shelf_scroll_to[shelf_idx];
    app->shelf_scroll_to[shelf_idx] = (int16_t)target;
    app->shelf_scroll_start_ms[shelf_idx] = now_ms;
  }
}

static void start_playback(MpxApp *app, uint8_t shelf_idx, uint8_t col_idx,
                           bool in_room) {
  if (shelf_idx >= MPX_APP_SHELF_COUNT) {
    return;
  }
  const MpxCatalogShelf *sh = &app->shelves[shelf_idx];
  if (sh->item_count == 0u) {
    return;
  }
  if (col_idx >= sh->item_count) {
    col_idx = 0u;
  }
  const MpxCatalogItem *it = &sh->items[col_idx];
  app->player_kind = it->kind;
  app->player_shelf = shelf_idx;
  app->player_col = col_idx;
  app->player_dur_ms = it->duration_ms;
  app->player_pos_ms = ((uint64_t)it->duration_ms * it->progress_pct) / 100u;
  app->player_paused = false;
  app->player_in_room = in_room;
  app->prev_screen = app->screen;
  app->screen = in_room ? MPX_SCREEN_ROOM : MPX_SCREEN_PLAYER;
}

static void tick_pin_auth(MpxApp *app, uint32_t pressed) {
  if ((pressed & MPX_BTN_LEFT) != 0u && app->pin_focus_idx > 0u) {
    app->pin_focus_idx--;
  } else if ((pressed & MPX_BTN_RIGHT) != 0u && app->pin_focus_idx < 1u) {
    app->pin_focus_idx++;
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    if (app->pin_focus_idx == 0u) {
      app->authenticated = true;
      app->prev_screen = MPX_SCREEN_PIN_AUTH;
      app->screen = MPX_SCREEN_HOME;
    } else {
      /* Deterministic PIN rotation for offline demo */
      copy_cstr(app->pin_code, sizeof(app->pin_code),
                strcmp(app->pin_code, "K7M4") == 0 ? "R9P2" : "K7M4");
      app->pin_expires_sec = 300u;
    }
  }
}

static void tick_home(MpxApp *app, uint32_t pressed, uint64_t now_ms) {
  if ((pressed & MPX_BTN_MENU) != 0u) {
    app->prev_screen = MPX_SCREEN_HOME;
    app->screen = MPX_SCREEN_ROOM;
    return;
  }
  if ((pressed & MPX_BTN_L1) != 0u) {
    app->active_shelf = app->active_shelf == 0u
                            ? (uint8_t)(MPX_APP_SHELF_COUNT - 1u)
                            : (uint8_t)(app->active_shelf - 1u);
    app->home_zone = MPX_HOME_FOCUS_SHELF;
    update_shelf_scroll_target(app, app->active_shelf, now_ms);
    return;
  }
  if ((pressed & MPX_BTN_R1) != 0u) {
    app->active_shelf =
        (uint8_t)((app->active_shelf + 1u) % MPX_APP_SHELF_COUNT);
    app->home_zone = MPX_HOME_FOCUS_SHELF;
    update_shelf_scroll_target(app, app->active_shelf, now_ms);
    return;
  }

  if (app->home_zone == MPX_HOME_FOCUS_HERO_PLAY ||
      app->home_zone == MPX_HOME_FOCUS_HERO_ROOM) {
    if ((pressed & MPX_BTN_RIGHT) != 0u) {
      app->home_zone = MPX_HOME_FOCUS_HERO_ROOM;
    } else if ((pressed & MPX_BTN_LEFT) != 0u) {
      app->home_zone = MPX_HOME_FOCUS_HERO_PLAY;
    } else if ((pressed & MPX_BTN_DOWN) != 0u) {
      app->home_zone = MPX_HOME_FOCUS_SHELF;
    } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
      uint8_t col = app->shelf_focus_col[app->active_shelf];
      start_playback(app, app->active_shelf, col,
                     app->home_zone == MPX_HOME_FOCUS_HERO_ROOM);
    }
    return;
  }

  /* MPX_HOME_FOCUS_SHELF */
  uint8_t s = app->active_shelf;
  size_t count = app->shelves[s].item_count;
  if ((pressed & MPX_BTN_LEFT) != 0u) {
    if (app->shelf_focus_col[s] > 0u) {
      app->shelf_focus_col[s]--;
      update_shelf_scroll_target(app, s, now_ms);
    }
  } else if ((pressed & MPX_BTN_RIGHT) != 0u) {
    if (count > 0u && (size_t)(app->shelf_focus_col[s] + 1u) < count) {
      app->shelf_focus_col[s]++;
      update_shelf_scroll_target(app, s, now_ms);
    }
  } else if ((pressed & MPX_BTN_UP) != 0u) {
    if (app->active_shelf == 0u) {
      app->home_zone = MPX_HOME_FOCUS_HERO_PLAY;
    } else {
      app->active_shelf--;
      update_shelf_scroll_target(app, app->active_shelf, now_ms);
    }
  } else if ((pressed & MPX_BTN_DOWN) != 0u) {
    if (app->active_shelf + 1u < MPX_APP_SHELF_COUNT) {
      app->active_shelf++;
      update_shelf_scroll_target(app, app->active_shelf, now_ms);
    }
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    if (count > 0u) {
      app->detail_shelf = app->active_shelf;
      app->detail_col = app->shelf_focus_col[app->active_shelf];
      app->detail_option_idx = 0u;
      app->prev_screen = MPX_SCREEN_HOME;
      app->screen = MPX_SCREEN_DETAIL;
    }
  }
}

static void tick_detail(MpxApp *app, uint32_t pressed) {
  if ((pressed & MPX_BTN_BACK) != 0u) {
    app->screen = MPX_SCREEN_HOME;
    return;
  }
  if ((pressed & MPX_BTN_UP) != 0u && app->detail_option_idx > 0u) {
    app->detail_option_idx--;
  } else if ((pressed & MPX_BTN_DOWN) != 0u &&
             app->detail_option_idx + 1u < MPX_APP_DETAIL_OPTIONS) {
    app->detail_option_idx++;
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    switch (app->detail_option_idx) {
    case 0u:
      start_playback(app, app->detail_shelf, app->detail_col, false);
      break;
    case 1u:
      start_playback(app, app->detail_shelf, app->detail_col, true);
      break;
    case 2u:
      app->audio_track_idx = (uint8_t)((app->audio_track_idx + 1u) % 2u);
      break;
    case 3u:
      app->subtitle_track_idx = (uint8_t)((app->subtitle_track_idx + 1u) % 2u);
      break;
    default:
      app->screen = MPX_SCREEN_HOME;
      break;
    }
  }
}

static void tick_player(MpxApp *app, uint32_t pressed, uint64_t delta_ms) {
  if ((pressed & MPX_BTN_BACK) != 0u) {
    app->screen = MPX_SCREEN_HOME;
    return;
  }
  if ((pressed & MPX_BTN_MENU) != 0u) {
    app->prev_screen = MPX_SCREEN_PLAYER;
    app->screen = MPX_SCREEN_ROOM;
    return;
  }
  if ((pressed & (MPX_BTN_PLAY_PAUSE | MPX_BTN_ACCEPT)) != 0u) {
    app->player_paused = !app->player_paused;
  }

  MpxCatalogShelf *sh = &app->shelves[app->player_shelf];
  if (app->player_kind == MPX_MEDIA_LIVE_TV) {
    if ((pressed & (MPX_BTN_UP | MPX_BTN_R1)) != 0u && sh->item_count > 0u) {
      app->player_col = (uint8_t)((app->player_col + 1u) % sh->item_count);
      app->player_dur_ms = sh->items[app->player_col].duration_ms;
      app->player_pos_ms =
          ((uint64_t)app->player_dur_ms * sh->items[app->player_col].progress_pct) /
          100u;
    } else if ((pressed & (MPX_BTN_DOWN | MPX_BTN_L1)) != 0u &&
               sh->item_count > 0u) {
      app->player_col = app->player_col == 0u ? (uint8_t)(sh->item_count - 1u)
                                              : (uint8_t)(app->player_col - 1u);
      app->player_dur_ms = sh->items[app->player_col].duration_ms;
      app->player_pos_ms =
          ((uint64_t)app->player_dur_ms * sh->items[app->player_col].progress_pct) /
          100u;
    }
  } else if (app->player_kind == MPX_MEDIA_MUSIC ||
             app->player_kind == MPX_MEDIA_PHOTO) {
    if ((pressed & (MPX_BTN_RIGHT | MPX_BTN_R1)) != 0u && sh->item_count > 0u) {
      app->player_col = (uint8_t)((app->player_col + 1u) % sh->item_count);
      app->player_dur_ms = sh->items[app->player_col].duration_ms;
      app->player_pos_ms = 0u;
    } else if ((pressed & (MPX_BTN_LEFT | MPX_BTN_L1)) != 0u &&
               sh->item_count > 0u) {
      app->player_col = app->player_col == 0u ? (uint8_t)(sh->item_count - 1u)
                                              : (uint8_t)(app->player_col - 1u);
      app->player_dur_ms = sh->items[app->player_col].duration_ms;
      app->player_pos_ms = 0u;
    }
  } else {
    /* Video VOD seek +/- 10s */
    if ((pressed & MPX_BTN_LEFT) != 0u) {
      app->player_pos_ms =
          app->player_pos_ms > 10000u ? app->player_pos_ms - 10000u : 0u;
    } else if ((pressed & MPX_BTN_RIGHT) != 0u) {
      app->player_pos_ms += 10000u;
      if (app->player_dur_ms > 0u && app->player_pos_ms > app->player_dur_ms) {
        app->player_pos_ms = app->player_dur_ms;
      }
    }
  }

  if (!app->player_paused && delta_ms > 0u) {
    app->player_pos_ms += delta_ms;
    if (app->player_dur_ms > 0u && app->player_pos_ms >= app->player_dur_ms) {
      if (app->player_kind == MPX_MEDIA_PHOTO && sh->item_count > 0u) {
        app->player_col = (uint8_t)((app->player_col + 1u) % sh->item_count);
        app->player_pos_ms = 0u;
      } else {
        app->player_pos_ms = app->player_dur_ms;
      }
    }
  }
}

static void tick_room(MpxApp *app, uint32_t pressed, uint64_t now_ms) {
  if ((pressed & MPX_BTN_BACK) != 0u) {
    app->screen = MPX_SCREEN_HOME;
    return;
  }

  if ((pressed & MPX_BTN_DOWN) != 0u) {
    if (app->room_zone < MPX_ROOM_FOCUS_REACTIONS) {
      app->room_zone = (MpxRoomFocusZone)(app->room_zone + 1);
    }
  } else if ((pressed & MPX_BTN_UP) != 0u) {
    if (app->room_zone > MPX_ROOM_FOCUS_READY) {
      app->room_zone = (MpxRoomFocusZone)(app->room_zone - 1);
    }
  } else if ((pressed & MPX_BTN_LEFT) != 0u) {
    if (app->room_zone == MPX_ROOM_FOCUS_REACTIONS &&
        app->reaction_focus_idx > 0u) {
      app->reaction_focus_idx--;
    } else if (app->room_zone == MPX_ROOM_FOCUS_CHAT_SEND &&
               app->quick_chat_idx > 0u) {
      app->quick_chat_idx--;
    } else if (app->room_zone == MPX_ROOM_FOCUS_SYNC_PLAY) {
      app->room_zone = MPX_ROOM_FOCUS_READY;
    }
  } else if ((pressed & MPX_BTN_RIGHT) != 0u) {
    if (app->room_zone == MPX_ROOM_FOCUS_REACTIONS &&
        app->reaction_focus_idx + 1u < MPX_APP_REACTION_CHOICES) {
      app->reaction_focus_idx++;
    } else if (app->room_zone == MPX_ROOM_FOCUS_CHAT_SEND &&
               app->quick_chat_idx + 1u < 4u) {
      app->quick_chat_idx++;
    } else if (app->room_zone == MPX_ROOM_FOCUS_READY) {
      app->room_zone = MPX_ROOM_FOCUS_SYNC_PLAY;
    }
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    if (app->room_zone == MPX_ROOM_FOCUS_READY) {
      if (app->local_seat_index < app->seat_count) {
        app->seats[app->local_seat_index].ready =
            !app->seats[app->local_seat_index].ready;
      }
    } else if (app->room_zone == MPX_ROOM_FOCUS_SYNC_PLAY) {
      MpxSyncEvent evt;
      memset(&evt, 0, sizeof(evt));
      evt.kind =
          app->sync.paused ? MPX_SYNC_EVT_LOCAL_PLAY : MPX_SYNC_EVT_LOCAL_PAUSE;
      evt.now_ms = now_ms;
      evt.position_ms = app->sync.position_ms;
      MpxSyncOutcome out = mpx_sync_apply(&app->sync, &evt);
      app->player_paused = out.paused;
      app->last_drift_ms = (int32_t)out.drift_ms;
      app->sync_ok = out.accepted;
    } else if (app->room_zone == MPX_ROOM_FOCUS_CHAT_SEND) {
      MpxChatMessage msg;
      memset(&msg, 0, sizeof(msg));
      app->local_social_seq++;
      snprintf(msg.id, sizeof(msg.id), "loc-c-%" PRIu32, app->local_social_seq);
      msg.user_id = 101u;
      copy_cstr(msg.author, sizeof(msg.author), "YOU");
      copy_cstr(msg.body, sizeof(msg.body), k_quick_chats[app->quick_chat_idx]);
      msg.sent_at_ms = now_ms;
      (void)mpx_social_push_chat(&app->social, &msg);
      app->quick_chat_idx = (uint8_t)((app->quick_chat_idx + 1u) % 4u);
    } else if (app->room_zone == MPX_ROOM_FOCUS_REACTIONS) {
      MpxReactionEvent rx;
      memset(&rx, 0, sizeof(rx));
      app->local_social_seq++;
      snprintf(rx.id, sizeof(rx.id), "loc-r-%" PRIu32, app->local_social_seq);
      rx.user_id = 101u;
      copy_cstr(rx.emoji, sizeof(rx.emoji),
                k_reaction_labels[app->reaction_focus_idx]);
      rx.sent_at_ms = now_ms;
      (void)mpx_social_push_reaction(&app->social, &rx);
      app->last_reaction_burst_ms = now_ms;
      copy_cstr(app->last_reaction_label, sizeof(app->last_reaction_label),
                rx.emoji);
    }
  }
}

MpxStatus mpx_app_tick(MpxApp *app, const MpxInputState *input,
                       uint64_t now_ms) {
  if (app == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  uint64_t delta_ms = now_ms > app->now_ms ? (now_ms - app->now_ms) : 0u;
  app->now_ms = now_ms;
  uint32_t pressed = input != NULL ? input->buttons_pressed : 0u;

  switch (app->screen) {
  case MPX_SCREEN_PIN_AUTH:
    tick_pin_auth(app, pressed);
    break;
  case MPX_SCREEN_HOME:
    tick_home(app, pressed, now_ms);
    break;
  case MPX_SCREEN_DETAIL:
    tick_detail(app, pressed);
    break;
  case MPX_SCREEN_PLAYER:
    tick_player(app, pressed, delta_ms);
    break;
  case MPX_SCREEN_ROOM:
    tick_room(app, pressed, now_ms);
    break;
  }
  return MPX_OK;
}

MpxSyncOutcome mpx_app_apply_remote_sync(MpxApp *app, const MpxSyncEvent *evt) {
  MpxSyncOutcome out;
  memset(&out, 0, sizeof(out));
  if (app == NULL || evt == NULL) {
    out.status = MPX_ERR_INVALID_ARG;
    return out;
  }
  out = mpx_sync_apply(&app->sync, evt);
  if (out.accepted) {
    app->last_drift_ms = (int32_t)out.drift_ms;
    app->sync_ok = out.action != MPX_SYNC_ACTION_HARD_SEEK;
    app->player_pos_ms = out.position_ms;
    app->player_paused = out.paused;
  }
  return out;
}

/* ============================================================================
 * Screen Renderers (Pure Multiplex Token DrawLists, Safe-Area Guaranteed)
 * ============================================================================ */

static int16_t even_i16(int32_t v) { return (int16_t)(v & ~1); }

static MpxStatus render_top_bar(MpxApp *app, MpxDrawList *list,
                                const char *right_status) {
  const MpxRect safe = list->layout.safe_rect;
  const bool is_t4 = app->tier == MPX_TIER_4;
  int16_t bar_h = is_t4 ? 28 : 48;
  uint8_t body_px = list->layout.font_body_px;

  MpxRect bar = {safe.x, safe.y, safe.w, bar_h};
  MpxStatus st = mpx_draw_fill_rect(list, bar, MPX_COLOR_SURFACE1_RGBA8,
                                    MPX_COLOR_SURFACE4_RGBA8,
                                    list->layout.min_stroke_px, 0u);
  if (st != MPX_OK) {
    return st;
  }

  /* Brand pill */
  int16_t pill_w = is_t4 ? 112 : 184;
  MpxRect brand = {(int16_t)(safe.x + 6), (int16_t)(safe.y + 4), pill_w,
                   (int16_t)(bar_h - 8)};
  st = mpx_draw_round_rect(list, brand, MPX_COLOR_ACCENT_RGBA8,
                           MPX_COLOR_ACCENT_RGBA8, list->layout.min_stroke_px,
                           4u, 4u, 1u);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_glyph_run(list, brand, "MULTIPLEX", MPX_COLOR_ON_ACCENT_RGBA8,
                          body_px, MPX_ALIGN_CENTER, 2u);
  if (st != MPX_OK) {
    return st;
  }

  /* 5 Media Section Indicators on Home */
  if (app->screen == MPX_SCREEN_HOME) {
    static const char *const k_tabs[MPX_APP_SHELF_COUNT] = {
        "MOV", "TV", "LIVE", "MUS", "PHO"};
    static const char *const k_tabs_wide[MPX_APP_SHELF_COUNT] = {
        "MOVIES", "TV SHOWS", "LIVE TV", "MUSIC", "PHOTOS"};
    int16_t tab_x = (int16_t)(safe.x + pill_w + (is_t4 ? 12 : 24));
    int16_t tab_w = is_t4 ? 54 : 132;
    int16_t tab_gap = is_t4 ? 6 : 12;
    for (uint8_t i = 0u; i < MPX_APP_SHELF_COUNT; ++i) {
      bool active = (i == app->active_shelf);
      MpxColor accent = mpx_media_kind_accent(app->shelves[i].kind);
      MpxRect tr = {tab_x, (int16_t)(safe.y + 4), tab_w, (int16_t)(bar_h - 8)};
      st = mpx_draw_round_rect(
          list, tr, active ? accent : MPX_COLOR_SURFACE2_RGBA8,
          active ? accent : MPX_COLOR_SURFACE4_RGBA8,
          list->layout.min_stroke_px, 4u, 4u, 1u);
      if (st != MPX_OK) {
        return st;
      }
      st = mpx_draw_glyph_run(
          list, tr, is_t4 ? k_tabs[i] : k_tabs_wide[i],
          active ? MPX_COLOR_ON_STATE_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8,
          body_px, MPX_ALIGN_CENTER, 2u);
      if (st != MPX_OK) {
        return st;
      }
      tab_x = (int16_t)(tab_x + tab_w + tab_gap);
    }
  }

  /* Right-side context status */
  if (right_status != NULL) {
    int16_t rw = is_t4 ? (app->screen == MPX_SCREEN_HOME ? 108 : 260) : 440;
    MpxRect rr = {(int16_t)(safe.x + safe.w - rw - 8), (int16_t)(safe.y + 4),
                  rw, (int16_t)(bar_h - 8)};
    st = mpx_draw_glyph_run(list, rr, right_status,
                            MPX_COLOR_TEXT_PRIMARY_RGBA8, body_px,
                            MPX_ALIGN_RIGHT, 2u);
  }
  return st;
}

static MpxStatus render_pin_auth(MpxApp *app, MpxDrawList *list) {
  const MpxRect safe = list->layout.safe_rect;
  const bool is_t4 = app->tier == MPX_TIER_4;
  MpxStatus st = render_top_bar(app, list, "PLEX.TV/LINK");
  if (st != MPX_OK) {
    return st;
  }

  int16_t card_w = even_i16((safe.w * 72) / 100);
  int16_t card_h = even_i16((safe.h * 66) / 100);
  MpxRect card = {(int16_t)(safe.x + (safe.w - card_w) / 2),
                  even_i16(safe.y + (safe.h - card_h) / 2 + 12), card_w,
                  card_h};
  st = mpx_draw_round_rect(list, card, MPX_COLOR_SURFACE2_RGBA8,
                           MPX_COLOR_ACCENT_RGBA8, list->layout.min_stroke_px,
                           (uint16_t)MPX_SHEET_RADIUS_PX, 8u, 2u);
  if (st != MPX_OK) {
    return st;
  }

  MpxRect hdr = {(int16_t)(card.x + 16), even_i16(card.y + 18),
                 (int16_t)(card.w - 32), is_t4 ? 26 : 44};
  st = mpx_draw_glyph_run(list, hdr, "LINK YOUR PLEX ACCOUNT",
                          MPX_COLOR_TEXT_PRIMARY_RGBA8,
                          list->layout.font_title_px, MPX_ALIGN_CENTER, 3u);
  if (st != MPX_OK) {
    return st;
  }

  MpxRect url_r = {(int16_t)(card.x + 16),
                   even_i16(card.y + (is_t4 ? 50 : 76)), (int16_t)(card.w - 32),
                   is_t4 ? 24 : 36};
  st = mpx_draw_glyph_run(list, url_r, "VISIT PLEX.TV/LINK AND ENTER CODE",
                          MPX_COLOR_TEXT_SECONDARY_RGBA8,
                          list->layout.font_body_px, MPX_ALIGN_CENTER, 3u);
  if (st != MPX_OK) {
    return st;
  }

  int16_t pin_w = is_t4 ? 184 : 320;
  int16_t pin_h = is_t4 ? 56 : 92;
  MpxRect pin_box = {(int16_t)(card.x + (card.w - pin_w) / 2),
                     even_i16(card.y + (is_t4 ? 86 : 136)), pin_w, pin_h};
  st = mpx_draw_round_rect(list, pin_box, MPX_COLOR_SURFACE3_RGBA8,
                           MPX_COLOR_ACCENT_RGBA8,
                           (uint8_t)MPX_FOCUS_OUTLINE_WIDTH_PX, 8u, 8u, 3u);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_glyph_run(
      list, pin_box, app->pin_code[0] != '\0' ? app->pin_code : "----",
      MPX_COLOR_ACCENT_RGBA8,
      is_t4 ? (uint8_t)MPX_TIER4_FONT_PX_DISPLAY
            : (uint8_t)MPX_TIER2_FONT_PX_DISPLAY,
      MPX_ALIGN_CENTER, 4u);
  if (st != MPX_OK) {
    return st;
  }

  int16_t btn_w = is_t4 ? 156 : 260;
  int16_t btn_h = is_t4 ? 36 : 56;
  int16_t btn_y = even_i16(card.y + card.h - btn_h - 20);
  int16_t bx0 = (int16_t)(card.x + card.w / 2 - btn_w - 8);
  int16_t bx1 = (int16_t)(card.x + card.w / 2 + 8);
  const char *labels[2] = {"CONTINUE", "NEW CODE"};
  int16_t bxs[2] = {bx0, bx1};
  for (uint8_t i = 0u; i < 2u; ++i) {
    bool foc = app->pin_focus_idx == i;
    MpxRect br = {bxs[i], btn_y, btn_w, btn_h};
    st = mpx_draw_round_rect(
        list, br, foc ? MPX_COLOR_ACCENT_RGBA8 : MPX_COLOR_SURFACE3_RGBA8,
        foc ? MPX_COLOR_TEXT_PRIMARY_RGBA8 : MPX_COLOR_SURFACE4_RGBA8,
        foc ? (uint8_t)MPX_FOCUS_OUTLINE_WIDTH_PX : list->layout.min_stroke_px,
        6u, 6u, 3u);
    if (st != MPX_OK) {
      return st;
    }
    st = mpx_draw_glyph_run(
        list, br, labels[i],
        foc ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8,
        list->layout.font_body_px, MPX_ALIGN_CENTER, 4u);
    if (st != MPX_OK) {
      return st;
    }
  }
  return MPX_OK;
}

static MpxStatus render_home_shelf(MpxApp *app, MpxDrawList *list,
                                   uint8_t shelf_idx, int16_t y_top,
                                   bool shelf_is_focused, uint8_t layer) {
  const MpxRect safe = list->layout.safe_rect;
  const bool is_t4 = app->tier == MPX_TIER_4;
  const MpxCatalogShelf *sh = &app->shelves[shelf_idx];
  MpxColor accent = mpx_media_kind_accent(sh->kind);

  /* Shelf heading with media accent pip */
  int16_t head_h = is_t4 ? 22 : 36;
  MpxRect pip = {safe.x, even_i16(y_top + 2), is_t4 ? 6 : 8,
                 even_i16(head_h - 4)};
  MpxStatus st = mpx_draw_fill_rect(list, pip, accent, accent, 0u, layer);
  if (st != MPX_OK) {
    return st;
  }

  char head_line[64];
  snprintf(head_line, sizeof(head_line), "%s (%zu)", sh->heading,
           sh->item_count);
  MpxRect hrect = {(int16_t)(safe.x + (is_t4 ? 12 : 18)), y_top,
                   (int16_t)(safe.w - 20), head_h};
  st = mpx_draw_glyph_run(list, hrect, head_line, MPX_COLOR_TEXT_PRIMARY_RGBA8,
                          list->layout.font_title_px, MPX_ALIGN_LEFT, layer);
  if (st != MPX_OK) {
    return st;
  }

  /* Compute eased scroll offset */
  uint64_t elapsed = app->now_ms > app->shelf_scroll_start_ms[shelf_idx]
                         ? (app->now_ms - app->shelf_scroll_start_ms[shelf_idx])
                         : MPX_MOTION_LIFT_MS;
  mpx_q16_t t_q16 = elapsed >= MPX_MOTION_LIFT_MS
                        ? MPX_Q16_ONE
                        : (mpx_q16_t)((elapsed * (uint64_t)MPX_Q16_ONE) /
                                      MPX_MOTION_LIFT_MS);
  mpx_q16_t eased = mpx_ease_out_cubic_q16(t_q16);
  int32_t scroll_px = mpx_lerp_i32_q16(app->shelf_scroll_from[shelf_idx],
                                       app->shelf_scroll_to[shelf_idx], eased);

  int16_t row_y = even_i16(y_top + head_h + (is_t4 ? 6 : 10));
  int16_t tile_w = list->layout.poster_w;
  int16_t tile_h = is_t4 ? 172 : 256;
  if (row_y + tile_h > safe.y + safe.h) {
    tile_h = even_i16((safe.y + safe.h) - row_y);
  }
  if (tile_h < 60) {
    return MPX_OK;
  }

  MpxRect clip = {safe.x, row_y, safe.w, tile_h};
  st = mpx_draw_clip_push(list, clip, layer);
  if (st != MPX_OK) {
    return st;
  }

  int32_t step = (int32_t)tile_w + (int32_t)list->layout.poster_gap;
  for (size_t i = 0u; i < sh->item_count; ++i) {
    int32_t tx = (int32_t)safe.x + (int32_t)i * step - scroll_px;
    if (tx + tile_w <= safe.x || tx >= safe.x + safe.w) {
      continue;
    }
    const MpxCatalogItem *it = &sh->items[i];
    bool focused = shelf_is_focused && (app->shelf_focus_col[shelf_idx] == i);

    MpxRect bounds = {(int16_t)tx, row_y, tile_w, tile_h};
    uint8_t stroke = focused ? (uint8_t)MPX_FOCUS_OUTLINE_WIDTH_PX
                             : list->layout.min_stroke_px;
    MpxColor border = focused ? MPX_FOCUS_OUTLINE_RGBA8 : MPX_COLOR_SURFACE4_RGBA8;
    st = mpx_draw_round_rect(list, bounds, MPX_COLOR_SURFACE2_RGBA8, border,
                             stroke, list->layout.radius_px, 8u,
                             (uint8_t)(layer + 1u));
    if (st != MPX_OK) {
      (void)mpx_draw_clip_pop(list, layer);
      return st;
    }

    int16_t inset = is_t4 ? (focused ? 4 : 2) : (focused ? 4 : 2);
    int16_t art_h = even_i16((tile_h * 64) / 100);
    MpxRect art = {(int16_t)(bounds.x + inset), (int16_t)(bounds.y + inset),
                   (int16_t)(bounds.w - inset * 2),
                   even_i16(art_h - inset * 2)};
    if (art.w > 8 && art.h > 8) {
      st = mpx_draw_texture_quad(list, art, it->texture_id,
                                 MPX_COLOR_TEXT_PRIMARY_RGBA8,
                                 (uint8_t)(layer + 2u));
      if (st != MPX_OK) {
        (void)mpx_draw_clip_pop(list, layer);
        return st;
      }
    }

    /* Progress bar at bottom of artwork */
    if (it->progress_pct > 0u && art.w > 12) {
      int16_t bw = (int16_t)(((int32_t)(art.w - 8) * it->progress_pct) / 100);
      if (bw < 4) {
        bw = 4;
      }
      MpxRect pbar = {(int16_t)(art.x + 4), even_i16(art.y + art.h - 8), bw, 4};
      st = mpx_draw_fill_rect(list, pbar, accent, accent, 0u,
                              (uint8_t)(layer + 3u));
      if (st != MPX_OK) {
        (void)mpx_draw_clip_pop(list, layer);
        return st;
      }
    }

    /* Title + Subtitle inside lower card region (measured-width ellipsis) */
    int16_t pad_x = (int16_t)(inset + 2);
    int16_t text_x = (int16_t)(bounds.x + pad_x);
    int16_t visible_right = (int16_t)(bounds.x + bounds.w - pad_x);
    if (visible_right > safe.x + safe.w - 4) {
      visible_right = (int16_t)(safe.x + safe.w - 4);
    }
    int16_t text_w = (int16_t)(visible_right - text_x);
    if (text_w >= 32) {
      MpxRect tr = {text_x, even_i16(bounds.y + art_h + 2), text_w,
                    is_t4 ? 20 : 28};
      st = mpx_draw_glyph_run_ellipsized(
          list, tr, it->title,
          focused ? MPX_COLOR_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8,
          list->layout.font_body_px, MPX_ALIGN_LEFT, (uint8_t)(layer + 3u));
      if (st != MPX_OK) {
        (void)mpx_draw_clip_pop(list, layer);
        return st;
      }

      int16_t sub_y = even_i16(tr.y + tr.h + 2);
      if (sub_y + (is_t4 ? 18 : 24) <= bounds.y + bounds.h - inset) {
        MpxRect sr = {text_x, sub_y, text_w, is_t4 ? 18 : 24};
        st = mpx_draw_glyph_run_ellipsized(
            list, sr, it->subtitle, MPX_COLOR_TEXT_SECONDARY_RGBA8,
            list->layout.font_body_px, MPX_ALIGN_LEFT, (uint8_t)(layer + 3u));
        if (st != MPX_OK) {
          (void)mpx_draw_clip_pop(list, layer);
          return st;
        }
      }
    }
  }

  return mpx_draw_clip_pop(list, layer);
}

static MpxStatus render_home(MpxApp *app, MpxDrawList *list) {
  const MpxRect safe = list->layout.safe_rect;
  const bool is_t4 = app->tier == MPX_TIER_4;
  const MpxCatalogItem *feat = mpx_app_focused_item(app);
  MpxCatalogItem empty_feat;
  if (feat == NULL) {
    init_item(&empty_feat, app->shelves[app->active_shelf].kind, 0u, 0u, 0u, 0u,
              "No Library Loaded", "", "CONNECT TO PLEX MEDIA SERVER");
    feat = &empty_feat;
  }

  MpxStatus st = render_top_bar(
      app, list, is_t4 ? "[M] ROOM" : "ROOM MPX-4821  [MENU]");
  if (st != MPX_OK) {
    return st;
  }

  int16_t top_h = is_t4 ? 36 : 60;
  int16_t hero_h = is_t4 ? 176 : 320;
  MpxRect hero_r = {safe.x, even_i16(safe.y + top_h), safe.w, hero_h};

  /* Backdrop + scrim */
  st = mpx_draw_texture_quad(list, hero_r, feat->texture_id + 1000u,
                             MPX_COLOR_TEXT_PRIMARY_RGBA8, 2u);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_round_rect(
      list, hero_r,
      (MPX_COLOR_CANVAS_RGBA8 & UINT32_C(0xFFFFFF00)) | UINT32_C(0xD4),
      mpx_media_kind_accent(feat->kind), list->layout.min_stroke_px,
      list->layout.radius_px, 8u, 3u);
  if (st != MPX_OK) {
    return st;
  }

  /* Media Kind badge inside Hero */
  MpxColor accent = mpx_media_kind_accent(feat->kind);
  const char *kind_badge = app->shelves[app->active_shelf].heading;
  MpxRect badge = {(int16_t)(hero_r.x + 14), even_i16(hero_r.y + 12),
                   is_t4 ? 92 : 148, is_t4 ? 22 : 34};
  st = mpx_draw_round_rect(list, badge, accent, accent, 0u, 4u, 4u, 4u);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_glyph_run(list, badge, kind_badge, MPX_COLOR_ON_STATE_RGBA8,
                          list->layout.font_body_px, MPX_ALIGN_CENTER, 5u);
  if (st != MPX_OK) {
    return st;
  }

  /* Hero Title & Metadata */
  MpxRect title_r = {(int16_t)(hero_r.x + 14),
                     even_i16(hero_r.y + (is_t4 ? 42 : 64)),
                     (int16_t)(hero_r.w - 28), is_t4 ? 32 : 68};
  st = mpx_draw_glyph_run_ellipsized(
      list, title_r, feat->title, MPX_COLOR_TEXT_PRIMARY_RGBA8,
      is_t4 ? (uint8_t)MPX_TIER4_FONT_PX_DISPLAY
            : (uint8_t)MPX_TIER2_FONT_PX_DISPLAY,
      MPX_ALIGN_LEFT, 5u);
  if (st != MPX_OK) {
    return st;
  }

  MpxRect meta_r = {(int16_t)(hero_r.x + 14),
                    even_i16(hero_r.y + (is_t4 ? 80 : 144)),
                    (int16_t)(hero_r.w - 28), is_t4 ? 22 : 34};
  st = mpx_draw_glyph_run_ellipsized(list, meta_r, feat->metadata,
                                     MPX_COLOR_TEXT_SECONDARY_RGBA8,
                                     list->layout.font_body_px, MPX_ALIGN_LEFT,
                                     5u);
  if (st != MPX_OK) {
    return st;
  }

  /* Hero CTAs: PLAY NOW & WATCH TOGETHER */
  int16_t btn_h = is_t4 ? 32 : 52;
  int16_t btn_y = even_i16(hero_r.y + hero_r.h - btn_h - (is_t4 ? 12 : 20));
  int16_t btn1_w = is_t4 ? 136 : 220;
  int16_t btn2_w = is_t4 ? 184 : 300;
  bool play_foc = app->home_zone == MPX_HOME_FOCUS_HERO_PLAY;
  bool room_foc = app->home_zone == MPX_HOME_FOCUS_HERO_ROOM;

  MpxRect b1 = {(int16_t)(hero_r.x + 14), btn_y, btn1_w, btn_h};
  st = mpx_draw_round_rect(
      list, b1, play_foc ? MPX_COLOR_ACCENT_RGBA8 : MPX_COLOR_SURFACE3_RGBA8,
      play_foc ? MPX_COLOR_TEXT_PRIMARY_RGBA8 : MPX_COLOR_SURFACE4_RGBA8,
      play_foc ? (uint8_t)MPX_FOCUS_OUTLINE_WIDTH_PX
               : list->layout.min_stroke_px,
      6u, 6u, 5u);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_glyph_run(
      list, b1, "PLAY NOW",
      play_foc ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8,
      list->layout.font_body_px, MPX_ALIGN_CENTER, 6u);
  if (st != MPX_OK) {
    return st;
  }

  MpxRect b2 = {(int16_t)(b1.x + b1.w + 12), btn_y, btn2_w, btn_h};
  st = mpx_draw_round_rect(
      list, b2, room_foc ? MPX_COLOR_HOST_RGBA8 : MPX_COLOR_SURFACE3_RGBA8,
      room_foc ? MPX_COLOR_TEXT_PRIMARY_RGBA8 : MPX_COLOR_SURFACE4_RGBA8,
      room_foc ? (uint8_t)MPX_FOCUS_OUTLINE_WIDTH_PX
               : list->layout.min_stroke_px,
      6u, 6u, 5u);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_glyph_run(
      list, b2, "WATCH TOGETHER",
      room_foc ? MPX_COLOR_ON_STATE_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8,
      list->layout.font_body_px, MPX_ALIGN_CENTER, 6u);
  if (st != MPX_OK) {
    return st;
  }

  /* Active Shelf (and secondary shelf on Tier 2 / Tier 3 HD) */
  int16_t shelf0_y = even_i16(hero_r.y + hero_r.h + (is_t4 ? 12 : 20));
  st = render_home_shelf(app, list, app->active_shelf, shelf0_y,
                         app->home_zone == MPX_HOME_FOCUS_SHELF, 8u);
  if (st != MPX_OK) {
    return st;
  }

  if (!is_t4) {
    uint8_t next_shelf =
        (uint8_t)((app->active_shelf + 1u) % MPX_APP_SHELF_COUNT);
    int16_t shelf1_y = even_i16(shelf0_y + 318);
    if (shelf1_y + 120 < safe.y + safe.h) {
      st = render_home_shelf(app, list, next_shelf, shelf1_y, false, 14u);
    }
  }
  return st;
}

static MpxStatus render_detail(MpxApp *app, MpxDrawList *list) {
  MpxStatus st = render_home(app, list);
  if (st != MPX_OK) {
    return st;
  }
  const MpxCatalogShelf *sh =
      app->detail_shelf < MPX_APP_SHELF_COUNT ? &app->shelves[app->detail_shelf]
                                              : &app->shelves[0];
  const MpxCatalogItem *it =
      (sh->item_count > 0u && app->detail_col < sh->item_count)
          ? &sh->items[app->detail_col]
          : NULL;
  const char *opts[MPX_APP_DETAIL_OPTIONS] = {
      "Play Now", "Start Watch Together", k_audio_tracks[app->audio_track_idx],
      k_sub_tracks[app->subtitle_track_idx], "Back to Library"};
  MpxSheetSpec sheet;
  sheet.media_kind = it != NULL ? it->kind : sh->kind;
  sheet.title = it != NULL ? it->title : "No Item Selected";
  sheet.options = opts;
  sheet.option_count = MPX_APP_DETAIL_OPTIONS;
  sheet.selected_index = app->detail_option_idx;
  return mpx_ui_emit_sheet(list, &sheet, 24u);
}

static MpxStatus render_player(MpxApp *app, MpxDrawList *list) {
  const MpxCatalogShelf *sh =
      app->player_shelf < MPX_APP_SHELF_COUNT ? &app->shelves[app->player_shelf]
                                              : &app->shelves[0];
  const MpxCatalogItem *it =
      (sh->item_count > 0u && app->player_col < sh->item_count)
          ? &sh->items[app->player_col]
          : NULL;
  char status_buf[48];
  if (app->player_kind == MPX_MEDIA_LIVE_TV && it != NULL) {
    snprintf(status_buf, sizeof(status_buf), "LIVE CH %u.%u",
             (unsigned int)(it->channel_number / 10u),
             (unsigned int)(it->channel_number % 10u));
  } else if (app->player_kind == MPX_MEDIA_MUSIC) {
    snprintf(status_buf, sizeof(status_buf), "TRACK %u/%zu",
             (unsigned int)(app->player_col + 1u),
             sh->item_count > 0u ? sh->item_count : 1u);
  } else if (app->player_kind == MPX_MEDIA_PHOTO) {
    snprintf(status_buf, sizeof(status_buf), "PHOTO %u/%zu",
             (unsigned int)(app->player_col + 1u),
             sh->item_count > 0u ? sh->item_count : 1u);
  } else {
    snprintf(status_buf, sizeof(status_buf), "%s",
             app->player_paused ? "PAUSED" : "PLAYING");
  }

  MpxTransportSpec tr;
  tr.media_kind = app->player_kind;
  tr.title = it != NULL ? it->title : "No Media Loaded";
  tr.status_text = status_buf;
  tr.position_ms = app->player_pos_ms;
  tr.duration_ms = app->player_dur_ms > 0u ? app->player_dur_ms : 1000u;
  tr.paused = app->player_paused;
  tr.video_plane_id = 0u;
  return mpx_ui_emit_transport(list, &tr, 0u);
}

static MpxStatus render_room(MpxApp *app, MpxDrawList *list) {
  const MpxRect safe = list->layout.safe_rect;
  const bool is_t4 = app->tier == MPX_TIER_4;

  /* Elect leader deterministically from present seats */
  MpxParticipant parts[8];
  for (size_t i = 0u; i < app->seat_count && i < 8u; ++i) {
    parts[i] = app->seats[i].participant;
  }
  size_t order[8];
  size_t elected = mpx_elect_leaders(parts, app->seat_count, order, 8u);
  const char *leader_dev =
      elected > 0u ? parts[order[0]].device_id : "none";

  char sync_hdr[64];
  snprintf(sync_hdr, sizeof(sync_hdr), "SYNCPLAY 1.6.4 %+" PRId32 "MS",
           app->last_drift_ms);
  MpxStatus st = render_top_bar(app, list, sync_hdr);
  if (st != MPX_OK) {
    return st;
  }

  int16_t top_y = even_i16(safe.y + (is_t4 ? 36 : 58));
  int16_t body_h = even_i16((safe.y + safe.h) - top_y);
  int16_t left_w = even_i16((safe.w * 57) / 100);
  int16_t gap = is_t4 ? 10 : 18;
  int16_t right_x = (int16_t)(safe.x + left_w + gap);
  int16_t right_w = (int16_t)(safe.w - left_w - gap);

  /* --- LEFT PANE: Video Preview + Room Info + Seats + Action Buttons --- */
  MpxRect left_panel = {safe.x, top_y, left_w, body_h};
  st = mpx_draw_round_rect(list, left_panel, MPX_COLOR_SURFACE1_RGBA8,
                           app->sync_ok ? MPX_COLOR_SYNC_ACTIVE_RGBA8
                                        : MPX_COLOR_WARNING_RGBA8,
                           list->layout.min_stroke_px, list->layout.radius_px,
                           8u, 1u);
  if (st != MPX_OK) {
    return st;
  }

  /* Room title & code */
  char room_line[64];
  snprintf(room_line, sizeof(room_line), "ROOM %s | LEADER: %.12s",
           app->room_code[0] != '\0' ? app->room_code : "NONE", leader_dev);
  MpxRect rhead = {(int16_t)(left_panel.x + 10), even_i16(left_panel.y + 8),
                   (int16_t)(left_panel.w - 20), is_t4 ? 22 : 34};
  st = mpx_draw_glyph_run_ellipsized(list, rhead, room_line,
                                     MPX_COLOR_TEXT_PRIMARY_RGBA8,
                                     list->layout.font_body_px, MPX_ALIGN_LEFT,
                                     2u);
  if (st != MPX_OK) {
    return st;
  }

  /* Video plane preview box */
  int16_t vid_h = is_t4 ? 116 : 290;
  MpxRect vid_r = {(int16_t)(left_panel.x + 10),
                   even_i16(rhead.y + rhead.h + 6),
                   (int16_t)(left_panel.w - 20), vid_h};
  st = mpx_draw_video_plane(list, vid_r, 0u, 16u, 9u, MPX_COLOR_CANVAS_RGBA8,
                            2u);
  if (st != MPX_OK) {
    return st;
  }
  const MpxCatalogShelf *psh =
      app->player_shelf < MPX_APP_SHELF_COUNT ? &app->shelves[app->player_shelf]
                                              : &app->shelves[0];
  const char *np_title =
      (psh->item_count > 0u && app->player_col < psh->item_count)
          ? psh->items[app->player_col].title
          : "Idle";
  char np_line[64];
  snprintf(np_line, sizeof(np_line), "%s | %s | CMD #%" PRIu64, np_title,
           app->sync.paused ? "PAUSED" : "SYNCED", app->sync.command_id);
  MpxRect np_bar = {(int16_t)(vid_r.x + 6),
                    even_i16(vid_r.y + vid_r.h - (is_t4 ? 26 : 38)),
                    (int16_t)(vid_r.w - 12), is_t4 ? 22 : 32};
  st = mpx_draw_fill_rect(list, np_bar, MPX_COLOR_SURFACE2_RGBA8,
                          MPX_COLOR_SURFACE4_RGBA8, list->layout.min_stroke_px,
                          3u);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_glyph_run_ellipsized(list, np_bar, np_line,
                                     MPX_COLOR_SYNC_ACTIVE_RGBA8,
                                     list->layout.font_body_px, MPX_ALIGN_LEFT,
                                     4u);
  if (st != MPX_OK) {
    return st;
  }

  /* Seats list (up to 4 seats shown crisply on Tier 4, up to 8 on HD) */
  int16_t seats_y = even_i16(vid_r.y + vid_r.h + (is_t4 ? 10 : 18));
  MpxRect shdr = {(int16_t)(left_panel.x + 10), seats_y,
                  (int16_t)(left_panel.w - 20), is_t4 ? 20 : 30};
  st = mpx_draw_glyph_run(list, shdr, "SEATS (SYNCPLAY GROUP)",
                          MPX_COLOR_TEXT_SECONDARY_RGBA8,
                          list->layout.font_body_px, MPX_ALIGN_LEFT, 2u);
  if (st != MPX_OK) {
    return st;
  }

  int16_t seat_h = is_t4 ? 28 : 44;
  int16_t seat_gap = is_t4 ? 6 : 10;
  int16_t cy = even_i16(shdr.y + shdr.h + 4);
  for (size_t i = 0u; i < app->seat_count && i < 4u; ++i) {
    const MpxRoomSeat *seat = &app->seats[i];
    bool is_leader = elected > 0u && order[0] == i;
    MpxColor st_col = !seat->participant.is_present
                          ? MPX_COLOR_OFFLINE_RGBA8
                          : (seat->ready ? MPX_COLOR_SYNC_ACTIVE_RGBA8
                                         : MPX_COLOR_WARNING_RGBA8);
    MpxRect srow = {(int16_t)(left_panel.x + 10), cy,
                    (int16_t)(left_panel.w - 20), seat_h};
    st = mpx_draw_round_rect(list, srow, MPX_COLOR_SURFACE2_RGBA8, st_col,
                             list->layout.min_stroke_px, 4u, 4u, 2u);
    if (st != MPX_OK) {
      return st;
    }

    MpxRect name_r = {(int16_t)(srow.x + 8), even_i16(srow.y + 2),
                      (int16_t)(srow.w - (is_t4 ? 92 : 160)),
                      even_i16(srow.h - 4)};
    st = mpx_draw_glyph_run_ellipsized(list, name_r, seat->display_name,
                                       MPX_COLOR_TEXT_PRIMARY_RGBA8,
                                       list->layout.font_body_px,
                                       MPX_ALIGN_LEFT, 3u);
    if (st != MPX_OK) {
      return st;
    }

    const char *tag = !seat->participant.is_present
                          ? "OFF"
                          : (is_leader ? "HOST"
                                       : (seat->ready ? "READY" : "WAIT"));
    int16_t tag_w = is_t4 ? 72 : 120;
    MpxRect tag_r = {(int16_t)(srow.x + srow.w - tag_w - 6),
                     even_i16(srow.y + 4), tag_w, even_i16(srow.h - 8)};
    st = mpx_draw_fill_rect(list, tag_r,
                            is_leader ? MPX_COLOR_HOST_RGBA8 : st_col,
                            is_leader ? MPX_COLOR_HOST_RGBA8 : st_col, 0u, 3u);
    if (st != MPX_OK) {
      return st;
    }
    st = mpx_draw_glyph_run(list, tag_r, tag, MPX_COLOR_ON_STATE_RGBA8,
                            list->layout.font_body_px, MPX_ALIGN_CENTER, 4u);
    if (st != MPX_OK) {
      return st;
    }
    cy = even_i16(cy + seat_h + seat_gap);
  }

  /* Ready + Play/Pause Sync Controls */
  int16_t act_h = is_t4 ? 32 : 52;
  int16_t act_y = even_i16(left_panel.y + left_panel.h - act_h - 10);
  int16_t act_w = even_i16((left_panel.w - 30) / 2);
  bool ready_foc = app->room_zone == MPX_ROOM_FOCUS_READY;
  bool sync_foc = app->room_zone == MPX_ROOM_FOCUS_SYNC_PLAY;
  bool local_ready = app->local_seat_index < app->seat_count &&
                     app->seats[app->local_seat_index].ready;

  MpxRect rbtn = {(int16_t)(left_panel.x + 10), act_y, act_w, act_h};
  st = mpx_draw_round_rect(
      list, rbtn,
      ready_foc ? MPX_COLOR_ACCENT_RGBA8 : MPX_COLOR_SURFACE3_RGBA8,
      ready_foc ? MPX_COLOR_TEXT_PRIMARY_RGBA8 : MPX_COLOR_SYNC_ACTIVE_RGBA8,
      ready_foc ? (uint8_t)MPX_FOCUS_OUTLINE_WIDTH_PX
                : list->layout.min_stroke_px,
      6u, 6u, 3u);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_glyph_run(
      list, rbtn, local_ready ? "READY: ON" : "READY: OFF",
      ready_foc ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8,
      list->layout.font_body_px, MPX_ALIGN_CENTER, 4u);
  if (st != MPX_OK) {
    return st;
  }

  MpxRect pbtn = {(int16_t)(rbtn.x + act_w + 10), act_y, act_w, act_h};
  st = mpx_draw_round_rect(
      list, pbtn, sync_foc ? MPX_COLOR_ACCENT_RGBA8 : MPX_COLOR_SURFACE3_RGBA8,
      sync_foc ? MPX_COLOR_TEXT_PRIMARY_RGBA8 : MPX_COLOR_HOST_RGBA8,
      sync_foc ? (uint8_t)MPX_FOCUS_OUTLINE_WIDTH_PX
               : list->layout.min_stroke_px,
      6u, 6u, 3u);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_glyph_run(
      list, pbtn, app->sync.paused ? "SYNC PLAY" : "SYNC PAUSE",
      sync_foc ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8,
      list->layout.font_body_px, MPX_ALIGN_CENTER, 4u);
  if (st != MPX_OK) {
    return st;
  }

  /* --- RIGHT PANE: Live Chat Drawer + Quick Reaction Burst Picker --- */
  MpxRect right_panel = {right_x, top_y, right_w, body_h};
  st = mpx_draw_round_rect(list, right_panel, MPX_COLOR_SURFACE1_RGBA8,
                           MPX_COLOR_HOST_RGBA8, list->layout.min_stroke_px,
                           list->layout.radius_px, 8u, 1u);
  if (st != MPX_OK) {
    return st;
  }

  MpxRect chat_hdr = {(int16_t)(right_panel.x + 10),
                      even_i16(right_panel.y + 8),
                      (int16_t)(right_panel.w - 20), is_t4 ? 22 : 34};
  st = mpx_draw_glyph_run(list, chat_hdr, "LIVE CHAT",
                          MPX_COLOR_HOST_RGBA8, list->layout.font_title_px,
                          MPX_ALIGN_LEFT, 2u);
  if (st != MPX_OK) {
    return st;
  }

  /* Chat message feed */
  int16_t msg_y = even_i16(chat_hdr.y + chat_hdr.h + 8);
  int16_t msg_h = is_t4 ? 44 : 74;
  int16_t msg_limit = even_i16(right_panel.y + right_panel.h - (is_t4 ? 148 : 220));
  size_t total_chats = mpx_social_chat_count(&app->social);
  size_t start_chat = total_chats > 4u ? total_chats - 4u : 0u;
  for (size_t i = start_chat; i < total_chats && msg_y + msg_h <= msg_limit;
       ++i) {
    const MpxChatMessage *cm = mpx_social_chat_at(&app->social, i);
    if (cm == NULL) {
      continue;
    }
    MpxRect bubble = {(int16_t)(right_panel.x + 10), msg_y,
                      (int16_t)(right_panel.w - 20), msg_h};
    st = mpx_draw_round_rect(list, bubble, MPX_COLOR_SURFACE2_RGBA8,
                             MPX_COLOR_SURFACE4_RGBA8,
                             list->layout.min_stroke_px, 4u, 4u, 2u);
    if (st != MPX_OK) {
      return st;
    }
    MpxRect ar = {(int16_t)(bubble.x + 6), even_i16(bubble.y + 4),
                  (int16_t)(bubble.w - 12), is_t4 ? 18 : 26};
    st = mpx_draw_glyph_run_ellipsized(list, ar, cm->author,
                                       MPX_COLOR_ACCENT_RGBA8,
                                       list->layout.font_body_px,
                                       MPX_ALIGN_LEFT, 3u);
    if (st != MPX_OK) {
      return st;
    }
    MpxRect br = {(int16_t)(bubble.x + 6), even_i16(ar.y + ar.h + 2),
                  (int16_t)(bubble.w - 12), is_t4 ? 18 : 30};
    st = mpx_draw_glyph_run_ellipsized(list, br, cm->body,
                                       MPX_COLOR_TEXT_PRIMARY_RGBA8,
                                       list->layout.font_body_px,
                                       MPX_ALIGN_LEFT, 3u);
    if (st != MPX_OK) {
      return st;
    }
    msg_y = even_i16(msg_y + msg_h + (is_t4 ? 6 : 10));
  }

  /* Quick Chat Send Button */
  bool chat_foc = app->room_zone == MPX_ROOM_FOCUS_CHAT_SEND;
  int16_t qchat_y = even_i16(right_panel.y + right_panel.h - (is_t4 ? 132 : 194));
  MpxRect qchat_r = {(int16_t)(right_panel.x + 10), qchat_y,
                     (int16_t)(right_panel.w - 20), is_t4 ? 30 : 48};
  st = mpx_draw_round_rect(
      list, qchat_r,
      chat_foc ? MPX_COLOR_ACCENT_RGBA8 : MPX_COLOR_SURFACE3_RGBA8,
      chat_foc ? MPX_COLOR_TEXT_PRIMARY_RGBA8 : MPX_COLOR_SURFACE4_RGBA8,
      chat_foc ? (uint8_t)MPX_FOCUS_OUTLINE_WIDTH_PX
               : list->layout.min_stroke_px,
      6u, 6u, 2u);
  if (st != MPX_OK) {
    return st;
  }
  char qlabel[64];
  snprintf(qlabel, sizeof(qlabel), "SEND: %.18s",
           k_quick_chats[app->quick_chat_idx]);
  MpxRect qchat_text = {(int16_t)(qchat_r.x + 8), qchat_r.y,
                        (int16_t)(qchat_r.w - 16), qchat_r.h};
  st = mpx_draw_glyph_run_ellipsized(
      list, qchat_text, qlabel,
      chat_foc ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8,
      list->layout.font_body_px, MPX_ALIGN_LEFT, 3u);
  if (st != MPX_OK) {
    return st;
  }

  /* Reaction Burst Banner */
  int16_t burst_y = even_i16(qchat_r.y + qchat_r.h + (is_t4 ? 8 : 12));
  MpxRect burst_r = {(int16_t)(right_panel.x + 10), burst_y,
                     (int16_t)(right_panel.w - 20), is_t4 ? 26 : 42};
  char burst_text[48];
  snprintf(burst_text, sizeof(burst_text), "BURST: [%s] x%u",
           app->last_reaction_label[0] != '\0' ? app->last_reaction_label
                                               : "POPCORN",
           (unsigned int)MPX_REACTION_PARTICLES);
  st = mpx_draw_round_rect(list, burst_r, MPX_COLOR_SURFACE3_RGBA8,
                           MPX_COLOR_ACCENT_RGBA8, list->layout.min_stroke_px,
                           4u, 4u, 2u);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_glyph_run(list, burst_r, burst_text, MPX_COLOR_ACCENT_RGBA8,
                          list->layout.font_body_px, MPX_ALIGN_CENTER, 3u);
  if (st != MPX_OK) {
    return st;
  }

  /* Quick Reaction Picker Row (3 visible pills on Tier 4, 5 on HD) */
  int16_t pick_y = even_i16(burst_r.y + burst_r.h + (is_t4 ? 8 : 12));
  size_t show_n = is_t4 ? 3u : MPX_APP_REACTION_CHOICES;
  size_t start_r = 0u;
  if (is_t4 && app->reaction_focus_idx >= 3u) {
    start_r = (size_t)(app->reaction_focus_idx - 2u);
  }
  int16_t cell_gap = 6;
  int16_t cell_w =
      (int16_t)(((right_panel.w - 20) - (int16_t)(show_n - 1u) * cell_gap) /
                (int16_t)show_n);
  int16_t cell_h = is_t4 ? 30 : 46;
  for (size_t i = 0u; i < show_n && (start_r + i) < MPX_APP_REACTION_CHOICES;
       ++i) {
    size_t ri = start_r + i;
    bool rfoc = app->room_zone == MPX_ROOM_FOCUS_REACTIONS &&
                app->reaction_focus_idx == ri;
    MpxRect pr = {(int16_t)(right_panel.x + 10 + (int16_t)i * (cell_w + cell_gap)),
                  pick_y, cell_w, cell_h};
    st = mpx_draw_round_rect(
        list, pr, rfoc ? MPX_COLOR_ACCENT_RGBA8 : MPX_COLOR_SURFACE2_RGBA8,
        rfoc ? MPX_COLOR_TEXT_PRIMARY_RGBA8 : MPX_COLOR_SURFACE4_RGBA8,
        rfoc ? (uint8_t)MPX_FOCUS_OUTLINE_WIDTH_PX : list->layout.min_stroke_px,
        4u, 4u, 2u);
    if (st != MPX_OK) {
      return st;
    }
    st = mpx_draw_glyph_run(
        list, pr, k_reaction_labels[ri],
        rfoc ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8,
        list->layout.font_body_px, MPX_ALIGN_CENTER, 3u);
    if (st != MPX_OK) {
      return st;
    }
  }

  return MPX_OK;
}

MpxStatus mpx_app_render(MpxApp *app, MpxDrawList *out_list,
                         uint32_t frame_time_us) {
  if (app == NULL || out_list == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxStatus st = mpx_drawlist_reset(out_list, app->tier);
  if (st != MPX_OK) {
    return st;
  }

  switch (app->screen) {
  case MPX_SCREEN_PIN_AUTH:
    st = render_pin_auth(app, out_list);
    break;
  case MPX_SCREEN_HOME:
    st = render_home(app, out_list);
    break;
  case MPX_SCREEN_DETAIL:
    st = render_detail(app, out_list);
    break;
  case MPX_SCREEN_PLAYER:
    st = render_player(app, out_list);
    break;
  case MPX_SCREEN_ROOM:
    st = render_room(app, out_list);
    break;
  }
  if (st != MPX_OK) {
    return st;
  }

  /* Update live MpxPerfFrame telemetry */
  app->perf.frame_index += 1u;
  app->perf.timestamp_ms = app->now_ms;
  app->perf.frame_time_us = frame_time_us > 0u ? frame_time_us : 16667u;
  app->perf.fps_milli =
      (uint32_t)(UINT64_C(1000000000) / (uint64_t)app->perf.frame_time_us);
  app->perf.draw_cmd_count = (uint32_t)out_list->cmd_count;
  app->perf.mem_used_bytes = (uint64_t)(sizeof(MpxApp) + sizeof(MpxDrawList));
  app->perf.drift_ms = app->last_drift_ms;
  app->perf.buffer_health_ms = mpx_hls_ring_buffer_health_ms(&app->hls_ring);
  const MpxCatalogItem *cur = mpx_app_focused_item(app);
  app->perf.active_media_kind =
      app->screen == MPX_SCREEN_PLAYER
          ? app->player_kind
          : (cur != NULL ? cur->kind : MPX_MEDIA_MOVIE);

  return mpx_drawlist_validate_safe_area(out_list);
}

MpxStatus mpx_app_format_perf_json(const MpxApp *app, char *out_buf,
                                   size_t out_cap, size_t *out_written) {
  if (app == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  return mpx_perf_format_json(&app->perf, out_buf, out_cap, out_written);
}
