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

static const char *const k_reaction_display[MPX_APP_REACTION_CHOICES] = {
    "Popcorn", "Fire", "Laugh", "Clap", "Heart"};

static const char *const k_quick_chats[4] = {
    "Ready to roll!", "Audio synced great", "Hold 10s please",
    "What a scene!"};

static const char *const k_audio_tracks[2] = {
    "Audio: Original 5.1 Surround", "Audio: Stereo Downmix (AAC)"};

static const char *const k_sub_tracks[2] = {"Subtitles: Off",
                                            "Subtitles: English (SDH)"};

static MpxColor mpx_with_alpha(MpxColor rgba, uint8_t alpha) {
  return (rgba & UINT32_C(0xFFFFFF00)) | (uint32_t)alpha;
}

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
  copy_cstr(m->heading, sizeof(m->heading), "Movies");
  m->item_count = 6u;
  init_item(&m->items[0], MPX_MEDIA_MOVIE, 101u, 7680000u, 38u, 0u,
            "Solaris Drift", "2026 \xC2\xB7 2h 08m",
            "2026 \xC2\xB7 Sci-Fi \xC2\xB7 2h 08m \xC2\xB7 4K HDR");
  init_item(&m->items[1], MPX_MEDIA_MOVIE, 102u, 6420000u, 0u, 0u,
            "Glass Harbor", "2025 \xC2\xB7 1h 47m",
            "2025 \xC2\xB7 Thriller \xC2\xB7 1h 47m \xC2\xB7 Direct Play");
  init_item(&m->items[2], MPX_MEDIA_MOVIE, 103u, 8100000u, 72u, 0u,
            "Kestrel Run", "2024 \xC2\xB7 2h 15m",
            "2024 \xC2\xB7 Action \xC2\xB7 2h 15m \xC2\xB7 Dolby Vision");
  init_item(&m->items[3], MPX_MEDIA_MOVIE, 104u, 5940000u, 15u, 0u,
            "Autumn Signal", "2024 \xC2\xB7 1h 39m",
            "2024 \xC2\xB7 Drama \xC2\xB7 1h 39m \xC2\xB7 1080p");
  init_item(&m->items[4], MPX_MEDIA_MOVIE, 105u, 7020000u, 0u, 0u,
            "Cobalt Express", "2023 \xC2\xB7 1h 57m",
            "2023 \xC2\xB7 Mystery \xC2\xB7 1h 57m \xC2\xB7 4K");
  init_item(&m->items[5], MPX_MEDIA_MOVIE, 106u, 6180000u, 90u, 0u,
            "North Star 77", "2022 \xC2\xB7 1h 43m",
            "2022 \xC2\xB7 Documentary \xC2\xB7 1h 43m \xC2\xB7 Direct Play");

  /* Shelf 1: Shows */
  MpxCatalogShelf *tv = &app->shelves[1];
  tv->kind = MPX_MEDIA_TV;
  copy_cstr(tv->heading, sizeof(tv->heading), "Shows");
  tv->item_count = 6u;
  init_item(&tv->items[0], MPX_MEDIA_TV, 201u, 3180000u, 62u, 0u,
            "Orbital Line", "S2 E04 \xC2\xB7 53m",
            "Series \xC2\xB7 S2 E04 Cold Apogee \xC2\xB7 1080p");
  init_item(&tv->items[1], MPX_MEDIA_TV, 202u, 2760000u, 20u, 0u,
            "Red Mesa", "S1 E08 \xC2\xB7 46m",
            "Series \xC2\xB7 S1 E08 Dust Devil \xC2\xB7 4K");
  init_item(&tv->items[2], MPX_MEDIA_TV, 203u, 1680000u, 0u, 0u,
            "Night Shift", "S4 E02 \xC2\xB7 28m",
            "Comedy \xC2\xB7 S4 E02 Graveyard \xC2\xB7 Direct Play");
  init_item(&tv->items[3], MPX_MEDIA_TV, 204u, 3420000u, 85u, 0u,
            "Fjord Watch", "S3 E01 \xC2\xB7 57m",
            "Crime \xC2\xB7 S3 E01 Winter Tide \xC2\xB7 1080p");
  init_item(&tv->items[4], MPX_MEDIA_TV, 205u, 2580000u, 0u, 0u,
            "Signal Corps", "S1 E03 \xC2\xB7 43m",
            "History \xC2\xB7 S1 E03 Shortwave \xC2\xB7 1080p");
  init_item(&tv->items[5], MPX_MEDIA_TV, 206u, 2940000u, 44u, 0u,
            "Citadel Nine", "S2 E09 \xC2\xB7 49m",
            "Sci-Fi \xC2\xB7 S2 E09 Zero Hour \xC2\xB7 4K HDR");

  /* Shelf 2: Live TV (EPG Channels) */
  MpxCatalogShelf *ltv = &app->shelves[2];
  ltv->kind = MPX_MEDIA_LIVE_TV;
  copy_cstr(ltv->heading, sizeof(ltv->heading), "Live TV");
  ltv->item_count = 6u;
  init_item(&ltv->items[0], MPX_MEDIA_LIVE_TV, 301u, 3600000u, 55u, 41u,
            "CH 4.1 News", "Evening Desk",
            "Live TV \xC2\xB7 HDHomeRun Tuner 0 \xC2\xB7 1080i");
  init_item(&ltv->items[1], MPX_MEDIA_LIVE_TV, 302u, 7200000u, 30u, 72u,
            "CH 7.2 Sports", "Overtime",
            "Live TV \xC2\xB7 720p 60fps \xC2\xB7 Low-Latency HLS");
  init_item(&ltv->items[2], MPX_MEDIA_LIVE_TV, 303u, 3600000u, 75u, 91u,
            "CH 9.1 Cinema", "Noir Hour",
            "Live TV \xC2\xB7 480p SD \xC2\xB7 Direct MPEG-TS");
  init_item(&ltv->items[3], MPX_MEDIA_LIVE_TV, 304u, 1800000u, 40u, 114u,
            "CH 11.4 Sci", "Ocean Live",
            "Live TV \xC2\xB7 1080p \xC2\xB7 Closed Captions");
  init_item(&ltv->items[4], MPX_MEDIA_LIVE_TV, 305u, 3600000u, 15u, 131u,
            "CH 13.1 Retro", "90s Arcade",
            "Live TV \xC2\xB7 480i CRT Friendly \xC2\xB7 Stereo");
  init_item(&ltv->items[5], MPX_MEDIA_LIVE_TV, 306u, 3600000u, 80u, 221u,
            "CH 22.1 Music", "Synth Live",
            "Live TV \xC2\xB7 720p \xC2\xB7 256 kbps AAC");

  /* Shelf 3: Music */
  MpxCatalogShelf *mus = &app->shelves[3];
  mus->kind = MPX_MEDIA_MUSIC;
  copy_cstr(mus->heading, sizeof(mus->heading), "Music");
  mus->item_count = 6u;
  init_item(&mus->items[0], MPX_MEDIA_MUSIC, 401u, 254000u, 42u, 0u,
            "Midnight Tape", "Vela \xC2\xB7 4:14",
            "FLAC 24-bit 48kHz \xC2\xB7 Track 3 of 11");
  init_item(&mus->items[1], MPX_MEDIA_MUSIC, 402u, 218000u, 0u, 0u,
            "Analog Bloom", "Kora \xC2\xB7 3:38",
            "MP3 320 kbps \xC2\xB7 Warm Tape");
  init_item(&mus->items[2], MPX_MEDIA_MUSIC, 403u, 312000u, 0u, 0u,
            "Harbor Rain", "Soren \xC2\xB7 5:12",
            "FLAC 16-bit 44.1kHz \xC2\xB7 Ambient");
  init_item(&mus->items[3], MPX_MEDIA_MUSIC, 404u, 196000u, 0u, 0u,
            "Neon Arcade", "Pulse \xC2\xB7 3:16",
            "AAC 256 kbps \xC2\xB7 OST Edition");
  init_item(&mus->items[4], MPX_MEDIA_MUSIC, 405u, 285000u, 0u, 0u,
            "Static Choir", "Echo \xC2\xB7 4:45",
            "FLAC Lossless \xC2\xB7 Live at Reykjavik");
  init_item(&mus->items[5], MPX_MEDIA_MUSIC, 406u, 240000u, 0u, 0u,
            "Copper Skies", "Maren \xC2\xB7 4:00",
            "FLAC 24-bit \xC2\xB7 Jazz Quartet");

  /* Shelf 4: Photos */
  MpxCatalogShelf *ph = &app->shelves[4];
  ph->kind = MPX_MEDIA_PHOTO;
  copy_cstr(ph->heading, sizeof(ph->heading), "Photos");
  ph->item_count = 6u;
  init_item(&ph->items[0], MPX_MEDIA_PHOTO, 501u, 6000u, 0u, 0u,
            "Kyoto Dusk", "2026 \xC2\xB7 42 photos",
            "Photo Album \xC2\xB7 35mm f/2.0 \xC2\xB7 4:3 Lightbox");
  init_item(&ph->items[1], MPX_MEDIA_PHOTO, 502u, 6000u, 0u, 0u,
            "Alps Ridge", "2026 \xC2\xB7 19 photos",
            "Photo Album \xC2\xB7 Snowfall \xC2\xB7 16:9 Wide");
  init_item(&ph->items[2], MPX_MEDIA_PHOTO, 503u, 6000u, 0u, 0u,
            "CRT Lab Bench", "2026 \xC2\xB7 28 photos",
            "Hardware Archive \xC2\xB7 PVM-20M4U \xC2\xB7 480i");
  init_item(&ph->items[3], MPX_MEDIA_PHOTO, 504u, 6000u, 0u, 0u,
            "Pacific Coast", "2025 \xC2\xB7 64 photos",
            "Road Trip \xC2\xB7 Sunset \xC2\xB7 RAW JPEG");
  init_item(&ph->items[4], MPX_MEDIA_PHOTO, 505u, 6000u, 0u, 0u,
            "Night Market", "2025 \xC2\xB7 31 photos",
            "Street Photography \xC2\xB7 ISO 1600");
  init_item(&ph->items[5], MPX_MEDIA_PHOTO, 506u, 6000u, 0u, 0u,
            "Studio Setup", "2025 \xC2\xB7 15 photos",
            "Audio Gear \xC2\xB7 Analog Mixer");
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
            "You \xC2\xB7 Console");
  app->seats[0].ready = true;

  app->seats[1].participant.plex_user_id = 100u;
  copy_cstr(app->seats[1].participant.device_id,
            sizeof(app->seats[1].participant.device_id), "rune-desktop-01");
  app->seats[1].participant.can_create_room = true;
  app->seats[1].participant.is_present = true;
  copy_cstr(app->seats[1].display_name, sizeof(app->seats[1].display_name),
            "Augie \xC2\xB7 Desktop");
  app->seats[1].ready = true;

  app->seats[2].participant.plex_user_id = 102u;
  copy_cstr(app->seats[2].participant.device_id,
            sizeof(app->seats[2].participant.device_id), "tvos-livingroom");
  app->seats[2].participant.can_create_room = true;
  app->seats[2].participant.is_present = true;
  copy_cstr(app->seats[2].display_name, sizeof(app->seats[2].display_name),
            "Maya \xC2\xB7 Apple TV");
  app->seats[2].ready = true;

  app->seats[3].participant.plex_user_id = 103u;
  copy_cstr(app->seats[3].participant.device_id,
            sizeof(app->seats[3].participant.device_id), "web-guest-04");
  app->seats[3].participant.can_create_room = false;
  app->seats[3].participant.is_present = false;
  copy_cstr(app->seats[3].display_name, sizeof(app->seats[3].display_name),
            "Kai \xC2\xB7 Web");
  app->seats[3].ready = false;

  (void)mpx_social_init(&app->social, 16u, 8u);
  MpxChatMessage c1 = {"c1", 100u, "Augie", "Starting right at the intro",
                       now_ms};
  MpxChatMessage c2 = {"c2", 102u, "Maya", "Synced up, looks awesome!",
                       now_ms};
  MpxChatMessage c3 = {"c3", 101u, "You", "Ready when everyone is set", now_ms};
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
      {MPX_MEDIA_MOVIE, "Movies"},
      {MPX_MEDIA_TV, "Shows"},
      {MPX_MEDIA_LIVE_TV, "Live TV"},
      {MPX_MEDIA_MUSIC, "Music"},
      {MPX_MEDIA_PHOTO, "Photos"},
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
  if (app->screen == MPX_SCREEN_ROOM && screen != MPX_SCREEN_ROOM) {
    app->last_drift_ms = 0;
    app->player_in_room = false;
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
    app->player_in_room = true;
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
    (void)mpx_app_set_screen(app, MPX_SCREEN_HOME);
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
      copy_cstr(msg.author, sizeof(msg.author), "You");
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
 * Monochrome Cinema Screen Renderers (Pure Multiplex Token DrawLists)
 * ============================================================================ */

static int16_t even_i16(int32_t v) { return (int16_t)(v & ~1); }

typedef struct MpxTypeScale {
  uint8_t caption;
  uint8_t body;
  uint8_t title;
  uint8_t display;
} MpxTypeScale;

static MpxTypeScale type_scale_for_tier(MpxTier tier) {
  MpxTypeScale ts;
  if (tier == MPX_TIER_4) {
    ts.caption = 12u; /* atlas 14px SemiBold: smallest 480i label stays >= 14px */
    ts.body = 14u;
    ts.title = 18u;
    ts.display = 28u;
  } else if (tier == MPX_TIER_3) {
    ts.caption = 14u;
    ts.body = 18u;
    ts.title = 24u;
    ts.display = 40u;
  } else {
    ts.caption = 20u; /* native 20px SemiBold metadata for couch distance */
    ts.body = 24u;
    ts.title = 28u;
    ts.display = 58u;
  }
  return ts;
}

/* Monochrome participant identity badge, keyed by name so the same person
 * keeps the same badge on Home and in the Room. Identity uses neutral
 * luminance steps only: semantic green/purple stay reserved for Ready/Host
 * status and the SyncPlay indicator. Every step keeps a high-contrast glyph
 * (dark on light, or white on dark) so initials never smear on CRT. */
typedef struct MpxAvatarStyle {
  MpxColor bg;
  MpxColor fg;
} MpxAvatarStyle;

static MpxAvatarStyle avatar_style_for_name(const char *name) {
  char c = (name != NULL) ? name[0] : '\0';
  if (c >= 'a' && c <= 'z') {
    c = (char)(c - 'a' + 'A');
  }
  switch (c) {
  case 'A':
    return (MpxAvatarStyle){MPX_COLOR_ACCENT_RGBA8, MPX_COLOR_ON_ACCENT_RGBA8};
  case 'M':
    return (MpxAvatarStyle){MPX_COLOR_SURFACE4_RGBA8,
                            MPX_COLOR_TEXT_PRIMARY_RGBA8};
  case 'K':
    return (MpxAvatarStyle){MPX_COLOR_SURFACE3_RGBA8,
                            MPX_COLOR_TEXT_SECONDARY_RGBA8};
  default:
    return (MpxAvatarStyle){MPX_COLOR_TEXT_SECONDARY_RGBA8,
                            MPX_COLOR_ON_ACCENT_RGBA8};
  }
}

/* Chat author names stay neutral: identity is not color-coded. */
static MpxColor author_accent_color(const char *author) {
  if (author != NULL && (author[0] == 'Y' || author[0] == 'y')) {
    return MPX_COLOR_TEXT_PRIMARY_RGBA8;
  }
  return MPX_COLOR_TEXT_SECONDARY_RGBA8;
}

static void seat_initials(const char *name, char out[3]) {
  out[0] = '?';
  out[1] = '\0';
  out[2] = '\0';
  if (name == NULL || name[0] == '\0') {
    return;
  }
  char c0 = name[0];
  if (c0 >= 'a' && c0 <= 'z') {
    c0 = (char)(c0 - 'a' + 'A');
  }
  out[0] = c0;
  if (name[1] != '\0' && name[1] != ' ') {
    char c1 = name[1];
    if (c1 >= 'a' && c1 <= 'z') {
      c1 = (char)(c1 - 'a' + 'A');
    }
    out[1] = c1;
  }
}

static const char *display_reaction_name(const char *code) {
  if (code == NULL || code[0] == '\0') {
    return "Popcorn";
  }
  for (size_t i = 0u; i < MPX_APP_REACTION_CHOICES; ++i) {
    if (strcmp(code, k_reaction_labels[i]) == 0) {
      return k_reaction_display[i];
    }
  }
  return code;
}

/* Signature Multiplex hairline: 1px on HD, min_stroke_px (2px) on 480i so the
 * edge never becomes a single interlaced scanline. Low alpha keeps the luma
 * step well under the 480i flicker threshold. */
static MpxColor hairline_color(void) {
  return mpx_with_alpha(MPX_COLOR_TEXT_PRIMARY_RGBA8, 0x24u);
}

/* Floating translucent dark-glass capsule with crisp hairline outline, shared by
 * the media-kind switcher, Watch Together pill and Room SyncPlay pill. */
static MpxStatus draw_glass_capsule(MpxDrawList *list, MpxRect r,
                                    uint8_t layer) {
  return mpx_draw_round_rect(
      list, r, mpx_with_alpha(MPX_COLOR_SURFACE1_RGBA8, 0xD0u),
      hairline_color(), list->layout.min_stroke_px, (uint16_t)(r.h / 2), 4u,
      layer);
}

/* Gap between a focused control and its focus ring, and the ring stroke. The
 * ring rect grows by FOCUS_RING_OUTSET per edge (even, so 480i rows stay
 * paired); callers keep that much room between the control and the safe rect.
 * A 4px gap and 4px stroke (480i strokes are even) each cover >= 2 full
 * scanlines even through the anti-aliased corner arcs, so neither the ring
 * nor the dark gap ever degrades into a 1-line interlace flicker. */
enum { FOCUS_RING_GAP = 4, FOCUS_RING_OUTSET = 8 };

/* Crisp bright white outline drawn ONLY around the single focused control, so
 * focus never reads like a toggled state (e.g. a green Ready pill). */
static MpxStatus draw_focus_ring(MpxDrawList *list, MpxRect control,
                                 uint16_t control_radius, uint8_t layer) {
  MpxRect ring = {(int16_t)(control.x - FOCUS_RING_OUTSET),
                  (int16_t)(control.y - FOCUS_RING_OUTSET),
                  (int16_t)(control.w + FOCUS_RING_OUTSET * 2),
                  (int16_t)(control.h + FOCUS_RING_OUTSET * 2)};
  uint8_t stroke = (uint8_t)(FOCUS_RING_OUTSET - FOCUS_RING_GAP);
  if (stroke < list->layout.min_stroke_px) {
    stroke = list->layout.min_stroke_px;
  }
  return mpx_draw_round_rect(list, ring, 0u, MPX_FOCUS_OUTLINE_RGBA8, stroke,
                             (uint16_t)(control_radius + FOCUS_RING_OUTSET),
                             4u, layer);
}

/* Tier 4 can only output SD, so capability badges like "4K HDR" are replaced
 * with an honest "SD" badge. Writes the metadata line into buf and returns it
 * (or the original string on HD tiers). Segments are " \xC2\xB7 " separated. */
static const char *tier_metadata(const MpxApp *app, const char *meta, char *buf,
                                 size_t cap) {
  static const char k_sep[] = " \xC2\xB7 ";
  static const char *const k_hd_badges[] = {"4K HDR", "4K", "HDR", "HDR10",
                                            "Dolby Vision", "UHD", "1080p"};
  if (app->tier != MPX_TIER_4 || meta == NULL || cap == 0u) {
    return meta;
  }
  size_t out = 0u;
  bool dropped = false;
  const char *p = meta;
  buf[0] = '\0';
  while (*p != '\0') {
    const char *sep = strstr(p, k_sep);
    size_t seg_len = sep != NULL ? (size_t)(sep - p) : strlen(p);
    bool is_hd = false;
    for (size_t b = 0u; b < sizeof(k_hd_badges) / sizeof(k_hd_badges[0]); ++b) {
      if (strlen(k_hd_badges[b]) == seg_len &&
          strncmp(p, k_hd_badges[b], seg_len) == 0) {
        is_hd = true;
        break;
      }
    }
    if (is_hd) {
      dropped = true;
    } else if (seg_len > 0u) {
      size_t need = (out > 0u ? sizeof(k_sep) - 1u : 0u) + seg_len;
      if (out + need >= cap) {
        break;
      }
      if (out > 0u) {
        memcpy(buf + out, k_sep, sizeof(k_sep) - 1u);
        out += sizeof(k_sep) - 1u;
      }
      memcpy(buf + out, p, seg_len);
      out += seg_len;
      buf[out] = '\0';
    }
    p = sep != NULL ? sep + (sizeof(k_sep) - 1u) : p + seg_len;
  }
  if (dropped) {
    static const char k_sd[] = "SD";
    size_t need = (out > 0u ? sizeof(k_sep) - 1u : 0u) + sizeof(k_sd) - 1u;
    if (out + need < cap) {
      if (out > 0u) {
        memcpy(buf + out, k_sep, sizeof(k_sep) - 1u);
        out += sizeof(k_sep) - 1u;
      }
      memcpy(buf + out, k_sd, sizeof(k_sd));
    }
  }
  return buf;
}

/* Crisp monochrome Multiplex ⌘ logo + wordmark */
static MpxStatus render_brand_mark(MpxApp *app, MpxDrawList *list,
                                   int16_t start_x, int16_t nav_y,
                                   int16_t nav_h, uint8_t layer,
                                   int16_t *out_end_x) {
  const MpxTypeScale ts = type_scale_for_tier(app->tier);
  static const char k_brand[] = "\xE2\x8C\x98 Multiplex";
  int16_t brand_w =
      (int16_t)(mpx_measure_text_px(app->tier, k_brand, ts.title) + 8);
  MpxRect brand_r = {start_x, nav_y, brand_w, nav_h};
  MpxStatus st = mpx_draw_glyph_run(list, brand_r, k_brand,
                                    MPX_COLOR_TEXT_PRIMARY_RGBA8, ts.title,
                                    MPX_ALIGN_LEFT, layer);
  if (out_end_x != NULL) {
    *out_end_x = (int16_t)(brand_r.x + brand_r.w);
  }
  return st;
}

/* Quiet floating monochrome cinema top navigation bar */
static MpxStatus render_home_nav(MpxApp *app, MpxDrawList *list) {
  const MpxRect safe = list->layout.safe_rect;
  const bool is_t4 = app->tier == MPX_TIER_4;
  const MpxTypeScale ts = type_scale_for_tier(app->tier);

  int16_t nav_y = even_i16(safe.y + (is_t4 ? 2 : 6));
  int16_t nav_h = is_t4 ? 32 : (app->tier == MPX_TIER_3 ? 40 : 52);

  /* Brand mark: crisp monochrome white Multiplex ⌘ logo + wordmark */
  int16_t left_pad = is_t4 ? 2 : 16;
  int16_t brand_end_x = 0;
  MpxStatus st = render_brand_mark(app, list, (int16_t)(safe.x + left_pad),
                                   nav_y, nav_h, 4u, &brand_end_x);
  if (st != MPX_OK) {
    return st;
  }

  /* Quiet translucent pill tabs (NO boxes on inactive tabs!) */
  static const char *const k_nav_labels[MPX_APP_SHELF_COUNT] = {
      "Movies", "Shows", "Live TV", "Music", "Photos"};
  /* Capsule height == nav height so both capsules share one radius; the active
   * tab is an elevated inner pill inset by an even margin (>= 2 scanlines of
   * glass between outline and pill so 480i never sees a 1-line seam). */
  int16_t cap_h = nav_h;
  int16_t cap_inset = 4;
  int16_t tab_pad_x = is_t4 ? 8 : (app->tier == MPX_TIER_3 ? 14 : 20);
  int16_t tab_gap = is_t4 ? 0 : (app->tier == MPX_TIER_3 ? 2 : 4);
  int16_t pill_h = (int16_t)(cap_h - cap_inset * 2);
  int16_t pill_y = (int16_t)(nav_y + cap_inset);

  /* Compute total tab strip width to center comfortably between brand and room pill */
  int16_t tab_widths[MPX_APP_SHELF_COUNT];
  int32_t total_tabs_w = 0;
  for (uint8_t i = 0u; i < MPX_APP_SHELF_COUNT; ++i) {
    int32_t tw = mpx_measure_text_px(app->tier, k_nav_labels[i], ts.body);
    tab_widths[i] = (int16_t)(tw + tab_pad_x * 2);
    total_tabs_w += tab_widths[i];
    if (i + 1u < MPX_APP_SHELF_COUNT) {
      total_tabs_w += tab_gap;
    }
  }

  /* Right-side Watch Together pill with crisp overlapping circular avatars A, M, K */
  const char *wt_label = is_t4 ? "Room" : "Watch Together";
  int16_t av_sz = is_t4 ? 20 : (app->tier == MPX_TIER_3 ? 24 : 30);
  int16_t av_step = is_t4 ? 22 : (app->tier == MPX_TIER_3 ? 19 : 24);
  int16_t av_group_w = (int16_t)(av_step * 2 + av_sz);
  uint8_t wt_font = ts.caption;
  int16_t wt_text_w =
      (int16_t)(mpx_measure_text_px(app->tier, wt_label, wt_font) + 4);
  int16_t wt_pad = even_i16((nav_h - av_sz) / 2);
  int16_t wt_w = (int16_t)(wt_pad + av_group_w + (is_t4 ? 6 : 10) + wt_text_w +
                           (is_t4 ? 8 : 14));
  int16_t wt_h = cap_h;
  int16_t wt_y = nav_y;
  int16_t wt_x = (int16_t)(safe.x + safe.w - wt_w - (is_t4 ? 2 : 16));

  int32_t cap_w = total_tabs_w + cap_inset * 2;
  int32_t mid_start = brand_end_x + (is_t4 ? 10 : 28);
  int32_t mid_end = wt_x - (is_t4 ? 10 : 28);
  int32_t cap_x = mid_start + ((mid_end - mid_start) - cap_w) / 2;
  if (cap_x < mid_start) {
    cap_x = mid_start;
  }

  /* Signature floating glass pill wrapping the media-kind switcher */
  MpxRect cap_r = {(int16_t)cap_x, nav_y, (int16_t)cap_w, cap_h};
  st = draw_glass_capsule(list, cap_r, 4u);
  if (st != MPX_OK) {
    return st;
  }

  int32_t tab_x = cap_x + cap_inset;
  for (uint8_t i = 0u; i < MPX_APP_SHELF_COUNT; ++i) {
    bool active = (i == app->active_shelf);
    MpxRect tr = {(int16_t)tab_x, pill_y, tab_widths[i], pill_h};
    if (active) {
      /* Clean elevated inner pill with its own hairline */
      st = mpx_draw_round_rect(
          list, tr, MPX_COLOR_SURFACE4_RGBA8,
          mpx_with_alpha(MPX_COLOR_TEXT_PRIMARY_RGBA8, 0x30u),
          list->layout.min_stroke_px, (uint16_t)(pill_h / 2), 4u, 5u);
      if (st != MPX_OK) {
        return st;
      }
    }
    st = mpx_draw_glyph_run(
        list, tr, k_nav_labels[i],
        active ? MPX_COLOR_TEXT_PRIMARY_RGBA8 : MPX_COLOR_TEXT_SECONDARY_RGBA8,
        ts.body, MPX_ALIGN_CENTER, 6u);
    if (st != MPX_OK) {
      return st;
    }
    tab_x += tab_widths[i] + tab_gap;
  }

  /* Watch Together pill: same glass, radius and hairline as the switcher */
  MpxRect wt_pill = {wt_x, wt_y, wt_w, wt_h};
  st = draw_glass_capsule(list, wt_pill, 4u);
  if (st != MPX_OK) {
    return st;
  }

  /* Overlapping monochrome circular avatars A, M, K (same badges as Room) */
  static const char *const k_av_initials[3] = {"A", "M", "K"};
  int16_t av_y = even_i16(wt_y + (wt_h - av_sz) / 2);
  for (uint8_t a = 0u; a < 3u; ++a) {
    MpxRect avr = {(int16_t)(wt_x + wt_pad + (int16_t)a * av_step), av_y, av_sz,
                   av_sz};
    if (a > 0u && !is_t4) {
      /* Crisp canvas cutout halo so overlapping HD badges stay distinct (480i
       * badges sit side by side: overlap crescents would flicker interlaced) */
      MpxRect halo = {(int16_t)(avr.x - 2), even_i16(avr.y - 2),
                      (int16_t)(avr.w + 4), even_i16(avr.h + 4)};
      st = mpx_draw_round_rect(
          list, halo, mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xF0u),
          mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xF0u), 0u,
          (uint16_t)(halo.h / 2), 2u, (uint8_t)(5u + a));
      if (st != MPX_OK) {
        return st;
      }
    }
    const MpxAvatarStyle av = avatar_style_for_name(k_av_initials[a]);
    st = mpx_draw_round_rect(list, avr, av.bg, av.bg, 0u,
                             (uint16_t)(av_sz / 2), 2u, (uint8_t)(5u + a));
    if (st != MPX_OK) {
      return st;
    }
    st = mpx_draw_glyph_run(list, avr, k_av_initials[a], av.fg, wt_font,
                            MPX_ALIGN_CENTER, (uint8_t)(5u + a));
    if (st != MPX_OK) {
      return st;
    }
  }

  MpxRect wt_tr = {(int16_t)(wt_x + wt_pad + av_group_w + (is_t4 ? 6 : 10)),
                   wt_y, wt_text_w, wt_h};
  return mpx_draw_glyph_run(list, wt_tr, wt_label, MPX_COLOR_TEXT_PRIMARY_RGBA8,
                            wt_font, MPX_ALIGN_LEFT, 8u);
}

static MpxStatus render_simple_top_bar(MpxApp *app, MpxDrawList *list,
                                       const char *subtitle,
                                       const char *status_pill,
                                       MpxColor dot_color) {
  const MpxRect safe = list->layout.safe_rect;
  const bool is_t4 = app->tier == MPX_TIER_4;
  const MpxTypeScale ts = type_scale_for_tier(app->tier);

  int16_t nav_y = even_i16(safe.y + (is_t4 ? 2 : 6));
  int16_t nav_h = is_t4 ? 32 : 52; /* matches render_home_nav capsules */

  /* Monochrome white Multiplex ⌘ logo + wordmark */
  int16_t brand_end_x = 0;
  MpxStatus st = render_brand_mark(app, list, (int16_t)(safe.x + (is_t4 ? 2 : 16)),
                                   nav_y, nav_h, 4u, &brand_end_x);
  if (st != MPX_OK) {
    return st;
  }

  if (subtitle != NULL && subtitle[0] != '\0') {
    MpxRect sub_r = {(int16_t)(brand_end_x + (is_t4 ? 6 : 14)), nav_y,
                     is_t4 ? 220 : 480, nav_h};
    st = mpx_draw_glyph_run_ellipsized(list, sub_r, subtitle,
                                       MPX_COLOR_TEXT_SECONDARY_RGBA8, ts.body,
                                       MPX_ALIGN_LEFT, 4u);
    if (st != MPX_OK) {
      return st;
    }
  }

  if (status_pill != NULL && status_pill[0] != '\0') {
    int16_t sdot = is_t4 ? 6 : 10;
    int16_t tw =
        (int16_t)(mpx_measure_text_px(app->tier, status_pill, ts.caption) + 4);
    int16_t pad = is_t4 ? 10 : 16;
    int16_t pw = (int16_t)(pad + sdot + (is_t4 ? 6 : 10) + tw + pad);
    int16_t ph = nav_h;
    MpxRect pr = {(int16_t)(safe.x + safe.w - pw - (is_t4 ? 2 : 16)), nav_y,
                  pw, ph};
    st = draw_glass_capsule(list, pr, 4u);
    if (st != MPX_OK) {
      return st;
    }
    MpxRect dr = {(int16_t)(pr.x + pad), even_i16(pr.y + (ph - sdot) / 2), sdot,
                  sdot};
    st = mpx_draw_round_rect(list, dr, dot_color, dot_color, 0u,
                             (uint16_t)(sdot / 2), 2u, 5u);
    if (st != MPX_OK) {
      return st;
    }
    MpxRect tr = {(int16_t)(dr.x + dr.w + (is_t4 ? 6 : 10)), pr.y, tw, ph};
    st = mpx_draw_glyph_run(list, tr, status_pill, MPX_COLOR_TEXT_PRIMARY_RGBA8,
                            ts.caption, MPX_ALIGN_LEFT, 5u);
  }
  return st;
}

static MpxStatus render_pin_auth(MpxApp *app, MpxDrawList *list) {
  const MpxRect safe = list->layout.safe_rect;
  const MpxRect vp = list->layout.viewport;
  const bool is_t4 = app->tier == MPX_TIER_4;
  const MpxTypeScale ts = type_scale_for_tier(app->tier);

  /* Subtle neutral monochrome cinema backdrop wash */
  MpxStatus st = mpx_draw_gradient_quad(
      list, vp, mpx_with_alpha(MPX_COLOR_SURFACE2_RGBA8, 0xFFu),
      MPX_COLOR_CANVAS_RGBA8, MPX_COLOR_CANVAS_RGBA8, MPX_COLOR_CANVAS_RGBA8,
      0u, MPX_CORNER_ALL, MPX_DRAW_FLAG_FULL_BLEED, 0u);
  if (st != MPX_OK) {
    return st;
  }

  st = render_simple_top_bar(app, list, "\xC2\xB7  Direct Plex Sign-In",
                             "plex.tv/link", MPX_COLOR_ACCENT_RGBA8);
  if (st != MPX_OK) {
    return st;
  }

  int16_t card_w = even_i16((safe.w * 70) / 100);
  int16_t card_h = even_i16((safe.h * 66) / 100);
  MpxRect card = {(int16_t)(safe.x + (safe.w - card_w) / 2),
                  even_i16(safe.y + (safe.h - card_h) / 2 + 12), card_w,
                  card_h};
  st = mpx_draw_shadow_rect(
      list, card, mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xCCu),
      (uint16_t)MPX_SHEET_RADIUS_PX, is_t4 ? 12u : 24u, 0, is_t4 ? 4 : 8, 2u);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_round_rect(
      list, card, mpx_with_alpha(MPX_COLOR_SURFACE1_RGBA8, 0xF4u),
      mpx_with_alpha(MPX_COLOR_TEXT_PRIMARY_RGBA8, 0x1Eu),
      list->layout.min_stroke_px, (uint16_t)MPX_SHEET_RADIUS_PX, 8u, 3u);
  if (st != MPX_OK) {
    return st;
  }

  MpxRect hdr = {(int16_t)(card.x + 16), even_i16(card.y + (is_t4 ? 20 : 36)),
                 (int16_t)(card.w - 32), is_t4 ? 26 : 44};
  st = mpx_draw_glyph_run(list, hdr, "Link your Plex account",
                          MPX_COLOR_TEXT_PRIMARY_RGBA8, ts.title,
                          MPX_ALIGN_CENTER, 4u);
  if (st != MPX_OK) {
    return st;
  }

  MpxRect url_r = {(int16_t)(card.x + 16),
                   even_i16(card.y + (is_t4 ? 50 : 88)), (int16_t)(card.w - 32),
                   is_t4 ? 22 : 34};
  st = mpx_draw_glyph_run(list, url_r, "Visit plex.tv/link and enter code",
                          MPX_COLOR_TEXT_SECONDARY_RGBA8, ts.body,
                          MPX_ALIGN_CENTER, 4u);
  if (st != MPX_OK) {
    return st;
  }

  int16_t pin_w = is_t4 ? 176 : 300;
  int16_t pin_h = is_t4 ? 58 : 96;
  MpxRect pin_box = {(int16_t)(card.x + (card.w - pin_w) / 2),
                     even_i16(card.y + (is_t4 ? 86 : 146)), pin_w, pin_h};
  st = mpx_draw_round_rect(
      list, pin_box, MPX_COLOR_SURFACE2_RGBA8,
      mpx_with_alpha(MPX_COLOR_ACCENT_RGBA8, 0x48u), list->layout.min_stroke_px,
      12u, 8u, 4u);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_glyph_run(
      list, pin_box, app->pin_code[0] != '\0' ? app->pin_code : "----",
      MPX_COLOR_ACCENT_RGBA8, ts.display, MPX_ALIGN_CENTER, 5u);
  if (st != MPX_OK) {
    return st;
  }

  int16_t btn_w = is_t4 ? 148 : 240;
  int16_t btn_h = is_t4 ? 34 : 54;
  int16_t btn_y = even_i16(card.y + card.h - btn_h - (is_t4 ? 20 : 36));
  int16_t bx0 = (int16_t)(card.x + card.w / 2 - btn_w - 8);
  int16_t bx1 = (int16_t)(card.x + card.w / 2 + 8);
  const char *labels[2] = {"Continue", "New Code"};
  int16_t bxs[2] = {bx0, bx1};
  for (uint8_t i = 0u; i < 2u; ++i) {
    bool foc = app->pin_focus_idx == i;
    MpxRect br = {bxs[i], btn_y, btn_w, btn_h};
    st = mpx_draw_round_rect(
        list, br,
        foc ? MPX_COLOR_ACCENT_RGBA8
            : mpx_with_alpha(MPX_COLOR_SURFACE3_RGBA8, 0xD8u),
        foc ? MPX_COLOR_ACCENT_RGBA8
            : mpx_with_alpha(MPX_COLOR_TEXT_PRIMARY_RGBA8, 0x2Au),
        foc ? 0u : list->layout.min_stroke_px, (uint16_t)(btn_h / 2), 6u, 4u);
    if (st != MPX_OK) {
      return st;
    }
    st = mpx_draw_glyph_run(
        list, br, labels[i],
        foc ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8, ts.body,
        MPX_ALIGN_CENTER, 5u);
    if (st != MPX_OK) {
      return st;
    }
  }
  return MPX_OK;
}

static MpxStatus render_home_shelf(MpxApp *app, MpxDrawList *list,
                                   uint8_t shelf_idx, int16_t y_top,
                                   bool shelf_is_focused, bool peek_only,
                                   uint8_t layer) {
  const MpxRect safe = list->layout.safe_rect;
  const bool is_t4 = app->tier == MPX_TIER_4;
  const bool is_t2 = app->tier == MPX_TIER_2 || app->tier == MPX_TIER_1;
  const MpxTypeScale ts = type_scale_for_tier(app->tier);
  const MpxCatalogShelf *sh = &app->shelves[shelf_idx];
  MpxColor accent = mpx_media_kind_accent(sh->kind);

  /* Clean editorial shelf heading "Movies ›" + quiet muted count */
  static const char k_chevron[] = "\xE2\x80\xBA";
  int16_t left_x = (int16_t)(safe.x + (is_t4 ? 8 : 16));
  int16_t head_h = is_t4 ? 22 : (is_t2 ? 34 : 28);
  int16_t head_w =
      (int16_t)(mpx_measure_text_px(app->tier, sh->heading, ts.title) + 4);
  MpxRect hrect = {left_x, y_top, head_w, head_h};
  MpxStatus st = mpx_draw_glyph_run(
      list, hrect, sh->heading, MPX_COLOR_TEXT_PRIMARY_RGBA8, ts.title,
      MPX_ALIGN_LEFT, layer);
  if (st != MPX_OK) {
    return st;
  }
  int16_t chev_w =
      (int16_t)(mpx_measure_text_px(app->tier, k_chevron, ts.title) + 4);
  MpxRect chev_r = {(int16_t)(left_x + head_w + (is_t4 ? 2 : 4)), y_top,
                    chev_w, head_h};
  st = mpx_draw_glyph_run(list, chev_r, k_chevron,
                          MPX_COLOR_TEXT_SECONDARY_RGBA8, ts.title,
                          MPX_ALIGN_LEFT, layer);
  if (st != MPX_OK) {
    return st;
  }

  char count_line[32];
  snprintf(count_line, sizeof(count_line), "%zu titles", sh->item_count);
  MpxRect crect = {(int16_t)(chev_r.x + chev_w + (is_t4 ? 6 : 10)),
                   even_i16(y_top + (is_t4 ? 4 : 6)), is_t4 ? 96 : 160,
                   even_i16(head_h - 4)};
  st = mpx_draw_glyph_run(list, crect, count_line,
                          MPX_COLOR_TEXT_TERTIARY_RGBA8, ts.caption,
                          MPX_ALIGN_LEFT, layer);
  if (st != MPX_OK) {
    return st;
  }

  /* Eased horizontal scroll offset */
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

  /* Cinema 2:3 poster proportions: 4.5 cards on 480p, 6 symmetrical cards on 1080p */
  int16_t art_w = is_t4 ? 112 : (is_t2 ? 270 : 176);
  int16_t art_h = is_t4 ? 162 : (is_t2 ? 344 : 254);
  int16_t gap = is_t4 ? 16 : (is_t2 ? 30 : 24);
  uint16_t card_rad = is_t4 ? 8u : (is_t2 ? 14u : 10u);

  /* Heading -> lifted focus ring keeps >= 10px (480i) / 14px (HD) of air */
  int16_t row_y = even_i16(y_top + head_h + (is_t4 ? 20 : 32));
  if (row_y >= safe.y + safe.h - 8) {
    return MPX_OK;
  }

  int16_t text_title_h = is_t4 ? 20 : (is_t2 ? 30 : 24);
  int16_t text_sub_h = is_t4 ? 18 : (is_t2 ? 24 : 20);

  /* Allow vertical room for lifted focused card & shadow inside clip */
  int16_t lift_pad_y = is_t4 ? 10 : 20;
  int16_t clip_y = even_i16(row_y - lift_pad_y);
  if (clip_y < safe.y) {
    clip_y = safe.y;
  }
  int16_t clip_bottom = (int16_t)(safe.y + safe.h);
  MpxRect clip = {safe.x, clip_y, safe.w, even_i16(clip_bottom - clip_y)};
  st = mpx_draw_clip_push(list, clip, layer);
  if (st != MPX_OK) {
    return st;
  }

  int32_t step = (int32_t)art_w + (int32_t)gap;
  for (size_t i = 0u; i < sh->item_count; ++i) {
    int32_t tx = (int32_t)left_x + (int32_t)i * step - scroll_px;
    if (tx + art_w <= safe.x || tx >= safe.x + safe.w) {
      continue;
    }
    const MpxCatalogItem *it = &sh->items[i];
    bool focused = !peek_only && shelf_is_focused &&
                   (app->shelf_focus_col[shelf_idx] == i);

    /* Lifted card scales up 1.07x centered on the poster */
    int16_t expand_x = focused ? (is_t4 ? 4 : (is_t2 ? 10 : 6)) : 0;
    int16_t expand_y = focused ? (is_t4 ? 6 : (is_t2 ? 14 : 8)) : 0;
    MpxRect art = {(int16_t)(tx - expand_x), even_i16(row_y - expand_y),
                   (int16_t)(art_w + expand_x * 2),
                   even_i16(art_h + expand_y * 2)};

    uint8_t card_layer = (uint8_t)(layer + (focused ? 4u : 1u));

    if (focused) {
      /* 1. Soft dark elevation drop shadow */
      st = mpx_draw_shadow_rect(
          list, art, mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xC8u), card_rad,
          is_t4 ? 8u : 18u, 0, is_t4 ? 4 : 10, (uint8_t)(card_layer - 1u));
      if (st != MPX_OK) {
        (void)mpx_draw_clip_pop(list, layer);
        return st;
      }
      /* 2. Soft monochrome white ambient glow halo */
      st = mpx_draw_shadow_rect(
          list, art, MPX_COLOR_ACCENT_GLOW_RGBA8, card_rad,
          is_t4 ? 6u : 14u, 0, 0, (uint8_t)(card_layer - 1u));
      if (st != MPX_OK) {
        (void)mpx_draw_clip_pop(list, layer);
        return st;
      }
      /* 3. Crisp bright accent rim hugging the lifted poster seamlessly */
      int16_t rim = (int16_t)MPX_FOCUS_OUTLINE_WIDTH_PX;
      MpxRect rim_r = {(int16_t)(art.x - rim), even_i16(art.y - rim - 1),
                       (int16_t)(art.w + rim * 2),
                       even_i16(art.h + rim * 2 + 2)};
      st = mpx_draw_round_rect(
          list, rim_r, MPX_FOCUS_OUTLINE_RGBA8, MPX_FOCUS_OUTLINE_RGBA8, 0u,
          (uint16_t)(card_rad + (uint16_t)rim), 8u, card_layer);
      if (st != MPX_OK) {
        (void)mpx_draw_clip_pop(list, layer);
        return st;
      }
    } else if (!peek_only) {
      /* Calm subtle ambient depth shadow on unfocused cards (ZERO borders!) */
      st = mpx_draw_shadow_rect(
          list, art, mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x70u), card_rad,
          is_t4 ? 4u : 8u, 0, is_t4 ? 2 : 4, card_layer);
      if (st != MPX_OK) {
        (void)mpx_draw_clip_pop(list, layer);
        return st;
      }
    }

    /* Rounded poster artwork texture */
    st = mpx_draw_texture_quad_rounded(list, art, it->texture_id,
                                       MPX_COLOR_TEXT_PRIMARY_RGBA8, card_rad,
                                       (uint8_t)(card_layer + 1u));
    if (st != MPX_OK) {
      (void)mpx_draw_clip_pop(list, layer);
      return st;
    }

    /* Crisp hairline on unselected posters (skipped when clipped by the safe
     * rect so a clamped edge never draws a false border). */
    bool fully_visible = art.x >= safe.x && art.x + art.w <= safe.x + safe.w &&
                         art.y + art.h <= safe.y + safe.h;
    if (!focused && fully_visible) {
      st = mpx_draw_round_rect(list, art, 0u, hairline_color(),
                               list->layout.min_stroke_px, card_rad, 4u,
                               (uint8_t)(card_layer + 4u));
      if (st != MPX_OK) {
        (void)mpx_draw_clip_pop(list, layer);
        return st;
      }
    }

    if (peek_only) {
      continue;
    }

    /* Soft bottom vignette inside the poster art + sleek capsule progress bar */
    if (it->progress_pct > 0u) {
      int16_t vig_h = even_i16((art.h * 28) / 100);
      MpxRect vig = {art.x, even_i16(art.y + art.h - vig_h), art.w, vig_h};
      st = mpx_draw_gradient_quad(
          list, vig, mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x00u),
          mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x00u),
          mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xD8u),
          mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xD8u), card_rad,
          (uint8_t)(MPX_CORNER_BL | MPX_CORNER_BR), MPX_DRAW_FLAG_NONE,
          (uint8_t)(card_layer + 2u));
      if (st != MPX_OK) {
        (void)mpx_draw_clip_pop(list, layer);
        return st;
      }

      int16_t bar_pad = is_t4 ? 8 : 14;
      int16_t bar_h = is_t4 ? 4 : 6;
      int16_t track_w = (int16_t)(art.w - bar_pad * 2);
      int16_t bar_y = even_i16(art.y + art.h - bar_pad - bar_h);
      if (track_w > 12 && (int32_t)art.x + bar_pad + track_w <= safe.x + safe.w) {
        MpxRect track = {(int16_t)(art.x + bar_pad), bar_y, track_w, bar_h};
        st = mpx_draw_round_rect(
            list, track, mpx_with_alpha(MPX_COLOR_TEXT_PRIMARY_RGBA8, 0x3Cu),
            mpx_with_alpha(MPX_COLOR_TEXT_PRIMARY_RGBA8, 0x3Cu), 0u,
            (uint16_t)(bar_h / 2), 2u, (uint8_t)(card_layer + 2u));
        if (st != MPX_OK) {
          (void)mpx_draw_clip_pop(list, layer);
          return st;
        }
        int16_t bw = (int16_t)(((int32_t)track_w * it->progress_pct) / 100);
        if (bw < bar_h) {
          bw = bar_h;
        }
        MpxRect pbar = {track.x, bar_y, bw, bar_h};
        st = mpx_draw_round_rect(list, pbar, accent, accent, 0u,
                                 (uint16_t)(bar_h / 2), 2u,
                                 (uint8_t)(card_layer + 3u));
        if (st != MPX_OK) {
          (void)mpx_draw_clip_pop(list, layer);
          return st;
        }
      }
    }

    /* Clean Title + Year/Duration BELOW the poster (Apple TV / Infuse style).
     * Partially clipped edge cards stay caption-free so half-cut metadata
     * never clutters the overscan edge. */
    if (tx < safe.x || tx + art_w > safe.x + safe.w) {
      continue;
    }
    int16_t text_x = (int16_t)tx;
    int16_t text_w = art_w;
    int16_t title_y = even_i16(row_y + art_h + (is_t4 ? 8 : 16) +
                               (focused ? (is_t4 ? 4 : 10) : 0));
    if (text_w >= 28 && title_y + text_title_h <= safe.y + safe.h) {
      MpxRect tr = {text_x, title_y, text_w, text_title_h};
      st = mpx_draw_glyph_run_ellipsized(
          list, tr, it->title,
          focused ? MPX_COLOR_TEXT_PRIMARY_RGBA8
                  : mpx_with_alpha(MPX_COLOR_TEXT_PRIMARY_RGBA8, 0xE6u),
          ts.body, MPX_ALIGN_LEFT, (uint8_t)(card_layer + 2u));
      if (st != MPX_OK) {
        (void)mpx_draw_clip_pop(list, layer);
        return st;
      }

      int16_t sub_y = even_i16(title_y + text_title_h + (is_t4 ? 0 : 4));
      if (sub_y + text_sub_h <= safe.y + safe.h) {
        MpxRect sr = {text_x, sub_y, text_w, text_sub_h};
        st = mpx_draw_glyph_run_ellipsized(
            list, sr, it->subtitle, MPX_COLOR_TEXT_SECONDARY_RGBA8, ts.caption,
            MPX_ALIGN_LEFT, (uint8_t)(card_layer + 2u));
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
  const MpxRect vp = list->layout.viewport;
  const bool is_t4 = app->tier == MPX_TIER_4;
  const bool is_t2 = app->tier == MPX_TIER_2 || app->tier == MPX_TIER_1;
  const MpxTypeScale ts = type_scale_for_tier(app->tier);

  const MpxCatalogItem *feat = mpx_app_focused_item(app);
  MpxCatalogItem empty_feat;
  if (feat == NULL) {
    init_item(&empty_feat, app->shelves[app->active_shelf].kind, 101u, 0u, 0u,
              0u, "No Library Loaded", "", "Connect to Plex Media Server");
    feat = &empty_feat;
  }

  /* =========================================================================
   * 1. FULL-BLEED CINEMATIC HERO BACKDROP + SILKY HARDWARE GRADIENT SCRIMS
   * ========================================================================= */
  int16_t hero_bleed_h =
      even_i16(is_t4 ? (vp.h * 58) / 100 : (vp.h * 55) / 100);
  MpxRect bleed_r = {0, 0, vp.w, hero_bleed_h};
  MpxStatus st = mpx_draw_texture_quad_full_bleed(
      list, bleed_r, feat->texture_id + 1000u, MPX_COLOR_TEXT_PRIMARY_RGBA8,
      0u);
  if (st != MPX_OK) {
    return st;
  }

  /* Top nav legibility scrim */
  MpxRect top_scrim = {0, 0, vp.w, even_i16(is_t4 ? 64 : 136)};
  st = mpx_draw_gradient_quad(
      list, top_scrim, mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xC4u),
      mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xC4u),
      mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x00u),
      mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x00u), 0u, MPX_CORNER_ALL,
      MPX_DRAW_FLAG_FULL_BLEED, 1u);
  if (st != MPX_OK) {
    return st;
  }

  /* Left editorial scrim so Hero typography has >12:1 contrast while right horizon glows */
  MpxRect left_scrim = {0, 0, (int16_t)((vp.w * 68) / 100), hero_bleed_h};
  st = mpx_draw_gradient_quad(
      list, left_scrim, mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xDCu),
      mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x00u),
      mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xE8u),
      mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x00u), 0u, MPX_CORNER_ALL,
      MPX_DRAW_FLAG_FULL_BLEED, 1u);
  if (st != MPX_OK) {
    return st;
  }

  /* Seamless bottom melt into monochrome dark cinema canvas */
  int16_t melt_h = even_i16(is_t4 ? 136 : 260);
  MpxRect bot_scrim = {0, even_i16(hero_bleed_h - melt_h), vp.w, melt_h};
  st = mpx_draw_gradient_quad(
      list, bot_scrim, mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x00u),
      mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x00u), MPX_COLOR_CANVAS_RGBA8,
      MPX_COLOR_CANVAS_RGBA8, 0u, MPX_CORNER_ALL, MPX_DRAW_FLAG_FULL_BLEED, 2u);
  if (st != MPX_OK) {
    return st;
  }

  /* Subtle seamless monochrome silver-white ambient mist (0 -> peak -> 0, zero seam) */
  int16_t glow_w = (int16_t)((vp.w * 64) / 100);
  int16_t glow_mid_y = even_i16(hero_bleed_h - (is_t4 ? 28 : 56));
  int16_t glow_half_h = even_i16(is_t4 ? 56 : 112);
  MpxRect glow_top = {0, even_i16(glow_mid_y - glow_half_h), glow_w, glow_half_h};
  st = mpx_draw_gradient_quad(
      list, glow_top, mpx_with_alpha(MPX_COLOR_ACCENT_GLOW_RGBA8, 0x00u),
      mpx_with_alpha(MPX_COLOR_ACCENT_GLOW_RGBA8, 0x00u),
      mpx_with_alpha(MPX_COLOR_ACCENT_GLOW_RGBA8, 0x10u),
      mpx_with_alpha(MPX_COLOR_ACCENT_GLOW_RGBA8, 0x00u), 0u, MPX_CORNER_ALL,
      MPX_DRAW_FLAG_FULL_BLEED, 2u);
  if (st != MPX_OK) {
    return st;
  }
  MpxRect glow_bot = {0, glow_mid_y, glow_w, glow_half_h};
  st = mpx_draw_gradient_quad(
      list, glow_bot, mpx_with_alpha(MPX_COLOR_ACCENT_GLOW_RGBA8, 0x10u),
      mpx_with_alpha(MPX_COLOR_ACCENT_GLOW_RGBA8, 0x00u),
      mpx_with_alpha(MPX_COLOR_ACCENT_GLOW_RGBA8, 0x00u),
      mpx_with_alpha(MPX_COLOR_ACCENT_GLOW_RGBA8, 0x00u), 0u, MPX_CORNER_ALL,
      MPX_DRAW_FLAG_FULL_BLEED, 2u);
  if (st != MPX_OK) {
    return st;
  }

  /* =========================================================================
   * 2. FLOATING MONOCHROME NAVIGATION BAR (Strictly Inside Safe Rect)
   * ========================================================================= */
  st = render_home_nav(app, list);
  if (st != MPX_OK) {
    return st;
  }

  /* =========================================================================
   * 3. HERO EDITORIAL BLOCK (Strictly Inside Title-Safe Rect)
   * ========================================================================= */
  int16_t hero_x = (int16_t)(safe.x + (is_t4 ? 8 : 16));
  int16_t hero_text_w = (int16_t)((safe.w * 62) / 100);

  /* Hero Display Title (Inter Display Bold) */
  MpxRect title_r = {hero_x, even_i16(safe.y + (is_t4 ? 56 : 134)),
                     hero_text_w, is_t4 ? 34 : (is_t2 ? 68 : 48)};
  st = mpx_draw_glyph_run_ellipsized(list, title_r, feat->title,
                                     MPX_COLOR_TEXT_PRIMARY_RGBA8, ts.display,
                                     MPX_ALIGN_LEFT, 5u);
  if (st != MPX_OK) {
    return st;
  }

  /* Clean Cinema Metadata (2026 · Sci-Fi · 2h 08m · 4K HDR) */
  MpxRect meta_r = {hero_x, even_i16(title_r.y + title_r.h + (is_t4 ? 4 : 8)),
                    hero_text_w, is_t4 ? 20 : 32};
  char meta_buf[sizeof(feat->metadata)];
  st = mpx_draw_glyph_run_ellipsized(
      list, meta_r, tier_metadata(app, feat->metadata, meta_buf, sizeof(meta_buf)),
      MPX_COLOR_TEXT_SECONDARY_RGBA8, ts.body, MPX_ALIGN_LEFT, 5u);
  if (st != MPX_OK) {
    return st;
  }

  /* Tactile Full-Capsule Pill Buttons: Play + Watch Together */
  int16_t btn_h = is_t4 ? 32 : (is_t2 ? 54 : 42);
  int16_t btn_y = even_i16(meta_r.y + meta_r.h + (is_t4 ? 14 : 28));
  int16_t btn1_w = is_t4 ? 104 : (is_t2 ? 176 : 136);
  int16_t btn2_w = is_t4 ? 156 : (is_t2 ? 268 : 204);
  uint16_t pill_rad = (uint16_t)(btn_h / 2);
  bool play_foc = app->home_zone == MPX_HOME_FOCUS_HERO_PLAY;
  bool room_foc = app->home_zone == MPX_HOME_FOCUS_HERO_ROOM;

  /* Button 1: Crisp Monochrome White Play/Resume Pill with Pure Black Text */
  MpxRect b1 = {hero_x, btn_y, btn1_w, btn_h};
  /* Light grounded contact shadow (no heavy dark halo behind the pills) */
  st = mpx_draw_shadow_rect(
      list, b1,
      play_foc ? MPX_COLOR_ACCENT_GLOW_RGBA8
               : mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x48u),
      pill_rad, is_t4 ? 4u : 8u, 0, 2, 4u);
  if (st != MPX_OK) {
    return st;
  }
  if (play_foc) {
    st = draw_focus_ring(list, b1, pill_rad, 7u);
    if (st != MPX_OK) {
      return st;
    }
  }
  st = mpx_draw_round_rect(
      list, b1, MPX_COLOR_ACCENT_RGBA8,
      play_foc ? MPX_FOCUS_OUTLINE_RGBA8 : MPX_COLOR_ACCENT_RGBA8, 0u, pill_rad,
      6u, 5u);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_glyph_run(list, b1,
                          feat->progress_pct > 0u ? "\xE2\x96\xB6  Resume"
                                                  : "\xE2\x96\xB6  Play",
                          MPX_COLOR_ON_ACCENT_RGBA8, ts.body, MPX_ALIGN_CENTER,
                          6u);
  if (st != MPX_OK) {
    return st;
  }

  /* Button 2: Translucent Dark-Glass Watch Together Pill (Crisp White when Focused) */
  MpxRect b2 = {(int16_t)(b1.x + b1.w + (is_t4 ? 14 : 22)), btn_y, btn2_w,
                btn_h};
  st = mpx_draw_shadow_rect(
      list, b2,
      room_foc ? MPX_COLOR_ACCENT_GLOW_RGBA8
               : mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x40u),
      pill_rad, is_t4 ? 4u : 8u, 0, 2, 4u);
  if (st != MPX_OK) {
    return st;
  }
  if (room_foc) {
    st = draw_focus_ring(list, b2, pill_rad, 7u);
    if (st != MPX_OK) {
      return st;
    }
  }
  st = mpx_draw_round_rect(
      list, b2,
      room_foc ? MPX_COLOR_ACCENT_RGBA8
               : mpx_with_alpha(MPX_COLOR_SURFACE2_RGBA8, 0xD0u),
      room_foc ? MPX_FOCUS_OUTLINE_RGBA8
               : mpx_with_alpha(MPX_COLOR_TEXT_PRIMARY_RGBA8, 0x38u),
      room_foc ? 0u : list->layout.min_stroke_px, pill_rad, 6u, 5u);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_glyph_run(
      list, b2, "Watch Together",
      room_foc ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8,
      ts.body, MPX_ALIGN_CENTER, 6u);
  if (st != MPX_OK) {
    return st;
  }

  /* =========================================================================
   * 4. POSTER SHELF (4.5 Cards on Tier 4, 6 Full Cards + Peek Shelf on Tier 2)
   * ========================================================================= */
  int16_t shelf0_y = even_i16(btn_y + btn_h + (is_t4 ? 18 : (is_t2 ? 40 : 30)));
  st = render_home_shelf(app, list, app->active_shelf, shelf0_y,
                         app->home_zone == MPX_HOME_FOCUS_SHELF, false, 9u);
  if (st != MPX_OK) {
    return st;
  }

  if (is_t2) {
    uint8_t next_shelf =
        (uint8_t)((app->active_shelf + 1u) % MPX_APP_SHELF_COUNT);
    int16_t shelf1_y = even_i16(shelf0_y + 514);
    if (shelf1_y + 60 < safe.y + safe.h) {
      st = render_home_shelf(app, list, next_shelf, shelf1_y, false, true, 18u);
    }
  }
  return st;
}

static MpxStatus render_detail(MpxApp *app, MpxDrawList *list) {
  MpxStatus st = render_home(app, list);
  if (st != MPX_OK) {
    return st;
  }
  const MpxRect vp = list->layout.viewport;
  /* Dim background subtly behind modal sheet */
  st = mpx_draw_gradient_quad(
      list, vp, mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x9Au),
      mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x9Au),
      mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xC4u),
      mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xC4u), 0u, MPX_CORNER_ALL,
      MPX_DRAW_FLAG_FULL_BLEED, 22u);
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

  const MpxRect safe = list->layout.safe_rect;
  const bool is_t4 = app->tier == MPX_TIER_4;
  const MpxTypeScale ts = type_scale_for_tier(app->tier);
  int16_t sheet_w = even_i16((safe.w * 64) / 100);
  int16_t sheet_h = even_i16((safe.h * 68) / 100);
  MpxRect panel = {(int16_t)(safe.x + (safe.w - sheet_w) / 2),
                   even_i16(safe.y + (safe.h - sheet_h) / 2), sheet_w, sheet_h};

  st = mpx_draw_shadow_rect(
      list, panel, mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xD8u),
      (uint16_t)MPX_SHEET_RADIUS_PX, is_t4 ? 12u : 24u, 0, is_t4 ? 6 : 12, 23u);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_round_rect(
      list, panel, mpx_with_alpha(MPX_COLOR_SURFACE1_RGBA8, 0xF8u),
      mpx_with_alpha(MPX_COLOR_TEXT_PRIMARY_RGBA8, 0x22u),
      list->layout.min_stroke_px, (uint16_t)MPX_SHEET_RADIUS_PX, 8u, 24u);
  if (st != MPX_OK) {
    return st;
  }

  int16_t mark_w = is_t4 ? 24 : 36;
  MpxRect title_r = {(int16_t)(panel.x + 18), even_i16(panel.y + 16),
                     (int16_t)(panel.w - 36 - mark_w), is_t4 ? 26 : 40};
  st = mpx_draw_glyph_run_ellipsized(
      list, title_r, it != NULL ? it->title : "No Item Selected",
      MPX_COLOR_TEXT_PRIMARY_RGBA8, ts.title, MPX_ALIGN_LEFT, 25u);
  if (st != MPX_OK) {
    return st;
  }
  MpxRect mark_r = {(int16_t)(panel.x + panel.w - 18 - mark_w), title_r.y,
                    mark_w, title_r.h};
  st = mpx_draw_glyph_run(list, mark_r, "\xE2\x8C\x98",
                          MPX_COLOR_TEXT_SECONDARY_RGBA8, ts.title,
                          MPX_ALIGN_RIGHT, 25u);
  if (st != MPX_OK) {
    return st;
  }

  int16_t row_h = is_t4 ? 34 : 54;
  int16_t row_gap = is_t4 ? 6 : 10;
  int16_t ry = even_i16(title_r.y + title_r.h + (is_t4 ? 12 : 20));
  for (size_t i = 0u; i < MPX_APP_DETAIL_OPTIONS; ++i) {
    if (ry + row_h > panel.y + panel.h - 12) {
      break;
    }
    bool sel = (i == app->detail_option_idx);
    MpxRect rr = {(int16_t)(panel.x + 16), ry, (int16_t)(panel.w - 32), row_h};
    st = mpx_draw_round_rect(
        list, rr, sel ? MPX_COLOR_ACCENT_RGBA8 : MPX_COLOR_SURFACE2_RGBA8,
        sel ? MPX_COLOR_ACCENT_RGBA8
            : mpx_with_alpha(MPX_COLOR_TEXT_PRIMARY_RGBA8, 0x16u),
        0u, 8u, 6u, 25u);
    if (st != MPX_OK) {
      return st;
    }
    MpxRect tr = {(int16_t)(rr.x + 12), rr.y, (int16_t)(rr.w - 24), rr.h};
    st = mpx_draw_glyph_run_ellipsized(
        list, tr, opts[i],
        sel ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8, ts.body,
        MPX_ALIGN_LEFT, 26u);
    if (st != MPX_OK) {
      return st;
    }
    ry = even_i16(ry + row_h + row_gap);
  }
  return MPX_OK;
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
    snprintf(status_buf, sizeof(status_buf), "Live CH %u.%u",
             (unsigned int)(it->channel_number / 10u),
             (unsigned int)(it->channel_number % 10u));
  } else if (app->player_kind == MPX_MEDIA_MUSIC) {
    snprintf(status_buf, sizeof(status_buf), "Track %u/%zu",
             (unsigned int)(app->player_col + 1u),
             sh->item_count > 0u ? sh->item_count : 1u);
  } else if (app->player_kind == MPX_MEDIA_PHOTO) {
    snprintf(status_buf, sizeof(status_buf), "Photo %u/%zu",
             (unsigned int)(app->player_col + 1u),
             sh->item_count > 0u ? sh->item_count : 1u);
  } else {
    snprintf(status_buf, sizeof(status_buf), "%s",
             app->player_paused ? "Paused" : "Playing");
  }

  const MpxRect safe = list->layout.safe_rect;
  const bool is_t4 = app->tier == MPX_TIER_4;
  const MpxTypeScale ts = type_scale_for_tier(app->tier);
  MpxColor accent = mpx_media_kind_accent(app->player_kind);

  MpxStatus st = mpx_draw_video_plane_rounded(
      list, safe, 0u, 16u, 9u, MPX_COLOR_CANVAS_RGBA8, is_t4 ? 8u : 12u, 0u);
  if (st != MPX_OK) {
    return st;
  }

  /* Subtle monochrome Multiplex ⌘ badge in player top-left */
  static const char k_player_brand[] = "\xE2\x8C\x98 Multiplex";
  int16_t pb_pad = is_t4 ? 12 : 16;
  int16_t pb_tw =
      (int16_t)(mpx_measure_text_px(app->tier, k_player_brand, ts.caption) + 4);
  int16_t pb_h = is_t4 ? 28 : 38;
  MpxRect pb_r = {(int16_t)(safe.x + (is_t4 ? 12 : 20)),
                  even_i16(safe.y + (is_t4 ? 12 : 20)),
                  (int16_t)(pb_tw + pb_pad * 2), pb_h};
  st = mpx_draw_round_rect(
      list, pb_r, mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xCCu),
      mpx_with_alpha(MPX_COLOR_TEXT_PRIMARY_RGBA8, 0x22u),
      list->layout.min_stroke_px, (uint16_t)(pb_h / 2), 4u, 2u);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_glyph_run(list, pb_r, k_player_brand,
                          MPX_COLOR_TEXT_PRIMARY_RGBA8, ts.caption,
                          MPX_ALIGN_CENTER, 3u);
  if (st != MPX_OK) {
    return st;
  }

  int16_t hud_h = is_t4 ? 80 : 120;
  MpxRect hud = {safe.x, even_i16(safe.y + safe.h - hud_h), safe.w, hud_h};
  st = mpx_draw_gradient_quad(
      list, hud, mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x00u),
      mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x00u),
      mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xF0u),
      mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xF0u), is_t4 ? 8u : 12u,
      (uint8_t)(MPX_CORNER_BL | MPX_CORNER_BR), MPX_DRAW_FLAG_NONE, 1u);
  if (st != MPX_OK) {
    return st;
  }

  MpxRect title_r = {(int16_t)(hud.x + 16), even_i16(hud.y + (is_t4 ? 16 : 28)),
                     (int16_t)(hud.w - 160), is_t4 ? 26 : 36};
  st = mpx_draw_glyph_run_ellipsized(
      list, title_r, it != NULL ? it->title : "No Media Loaded",
      MPX_COLOR_TEXT_PRIMARY_RGBA8, ts.title, MPX_ALIGN_LEFT, 2u);
  if (st != MPX_OK) {
    return st;
  }

  MpxRect st_r = {(int16_t)(hud.x + hud.w - 140), title_r.y, 124, title_r.h};
  st = mpx_draw_glyph_run(list, st_r, status_buf, accent, ts.body,
                          MPX_ALIGN_RIGHT, 2u);
  if (st != MPX_OK) {
    return st;
  }

  int16_t track_h = is_t4 ? 6 : 8;
  MpxRect track = {(int16_t)(hud.x + 16), even_i16(hud.y + hud.h - 24),
                   (int16_t)(hud.w - 32), track_h};
  st = mpx_draw_round_rect(
      list, track, mpx_with_alpha(MPX_COLOR_TEXT_PRIMARY_RGBA8, 0x38u),
      mpx_with_alpha(MPX_COLOR_TEXT_PRIMARY_RGBA8, 0x38u), 0u,
      (uint16_t)(track_h / 2), 2u, 2u);
  if (st != MPX_OK) {
    return st;
  }

  uint64_t dur = app->player_dur_ms > 0u ? app->player_dur_ms : 1000u;
  uint64_t pos = app->player_pos_ms > dur ? dur : app->player_pos_ms;
  int16_t fill_w = (int16_t)((pos * (uint64_t)track.w) / dur);
  if (fill_w >= track_h) {
    MpxRect fr = {track.x, track.y, fill_w, track_h};
    st = mpx_draw_round_rect(list, fr, accent, accent, 0u,
                             (uint16_t)(track_h / 2), 2u, 3u);
  }
  return st;
}

static MpxStatus render_room(MpxApp *app, MpxDrawList *list) {
  const MpxRect safe = list->layout.safe_rect;
  const MpxRect vp = list->layout.viewport;
  const bool is_t4 = app->tier == MPX_TIER_4;
  const MpxTypeScale ts = type_scale_for_tier(app->tier);

  /* =========================================================================
   * 1. FULL-BLEED DARK CINEMA AMBIENT BACKDROP (NO NEON CAGES!)
   * ========================================================================= */
  MpxStatus st = mpx_draw_texture_quad_full_bleed(
      list, vp, 1101u, MPX_COLOR_TEXT_PRIMARY_RGBA8, 0u);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_gradient_quad(
      list, vp, mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xDCu),
      mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xEAu),
      mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xFAu), MPX_COLOR_CANVAS_RGBA8, 0u,
      MPX_CORNER_ALL, MPX_DRAW_FLAG_FULL_BLEED, 1u);
  if (st != MPX_OK) {
    return st;
  }
  /* Subtle monochrome white ambient sheen in upper left */
  MpxRect room_glow = {0, 0, (int16_t)((vp.w * 55) / 100),
                       even_i16((vp.h * 50) / 100)};
  st = mpx_draw_gradient_quad(
      list, room_glow, mpx_with_alpha(MPX_COLOR_ACCENT_GLOW_RGBA8, 0x12u),
      mpx_with_alpha(MPX_COLOR_ACCENT_GLOW_RGBA8, 0x00u),
      mpx_with_alpha(MPX_COLOR_ACCENT_GLOW_RGBA8, 0x00u),
      mpx_with_alpha(MPX_COLOR_ACCENT_GLOW_RGBA8, 0x00u), 0u, MPX_CORNER_ALL,
      MPX_DRAW_FLAG_FULL_BLEED, 1u);
  if (st != MPX_OK) {
    return st;
  }

  /* Elect leader deterministically from present seats */
  MpxParticipant parts[8];
  size_t online_count = 0u;
  for (size_t i = 0u; i < app->seat_count && i < 8u; ++i) {
    parts[i] = app->seats[i].participant;
    if (parts[i].is_present) {
      online_count++;
    }
  }
  size_t order[8];
  size_t elected = mpx_elect_leaders(parts, app->seat_count, order, 8u);

  char room_sub[MPX_APP_ROOM_CODE_MAX + sizeof("\xC2\xB7  Room ") - 1];
  if (strcmp(app->room_code, "Local Room") == 0 ||
      strcmp(app->room_code, "Preview") == 0) {
    snprintf(room_sub, sizeof(room_sub), "\xC2\xB7  %s", app->room_code);
  } else {
    snprintf(room_sub, sizeof(room_sub), "\xC2\xB7  Room %s",
             app->room_code[0] != '\0' ? app->room_code : "MPX");
  }
  char sync_pill[48];
  snprintf(sync_pill, sizeof(sync_pill), "SyncPlay  \xC2\xB7  %+" PRId32 "ms",
           app->last_drift_ms);
  st = render_simple_top_bar(
      app, list, room_sub, sync_pill,
      app->sync_ok ? MPX_COLOR_SYNC_ACTIVE_RGBA8 : MPX_COLOR_WARNING_RGBA8);
  if (st != MPX_OK) {
    return st;
  }

  /* =========================================================================
   * 2. CLEAN TWO-COLUMN CINEMA LOUNGE (Strictly Inside Safe Rect)
   * ========================================================================= */
  int16_t top_y = even_i16(safe.y + (is_t4 ? 2 : 6) + (is_t4 ? 32 : 52) +
                           (is_t4 ? 8 : 16));
  int16_t body_h = even_i16((safe.y + safe.h) - top_y);
  int16_t gap = is_t4 ? 14 : 28;
  int16_t left_w = even_i16((safe.w * 56) / 100);
  int16_t right_x = (int16_t)(safe.x + left_w + gap);
  int16_t right_w = (int16_t)(safe.w - left_w - gap);

  /* --- LEFT COLUMN: Rounded 16:9 Live Video Preview Card --- */
  int16_t vid_h = even_i16(is_t4 ? 166 : (left_w * 9) / 16);
  if (vid_h > even_i16(body_h - (is_t4 ? 236 : 340))) {
    vid_h = even_i16(body_h - (is_t4 ? 236 : 340));
  }
  uint16_t vid_rad = is_t4 ? 10u : 16u;
  MpxRect vid_r = {safe.x, top_y, left_w, vid_h};

  st = mpx_draw_shadow_rect(
      list, vid_r, mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xC4u), vid_rad,
      is_t4 ? 8u : 16u, 0, is_t4 ? 4 : 8, 2u);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_video_plane_rounded(list, vid_r, 0u, 16u, 9u,
                                    MPX_COLOR_CANVAS_RGBA8, vid_rad, 3u);
  if (st != MPX_OK) {
    return st;
  }

  /* Smooth bottom scrim inside video preview */
  int16_t vscrim_h = even_i16(is_t4 ? 56 : 96);
  MpxRect vscrim = {vid_r.x, even_i16(vid_r.y + vid_r.h - vscrim_h), vid_r.w,
                    vscrim_h};
  st = mpx_draw_gradient_quad(
      list, vscrim, mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x00u),
      mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x00u),
      mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xE8u),
      mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xE8u), vid_rad,
      (uint8_t)(MPX_CORNER_BL | MPX_CORNER_BR), MPX_DRAW_FLAG_NONE, 4u);
  if (st != MPX_OK) {
    return st;
  }

  const MpxCatalogShelf *psh =
      app->player_shelf < MPX_APP_SHELF_COUNT ? &app->shelves[app->player_shelf]
                                              : &app->shelves[0];
  const char *np_title =
      (psh->item_count > 0u && app->player_col < psh->item_count)
          ? psh->items[app->player_col].title
          : "Solaris Drift";

  int16_t np_y = even_i16(vid_r.y + vid_r.h - (is_t4 ? 38 : 58));
  int16_t np_title_w =
      (int16_t)(mpx_measure_text_px(app->tier, np_title, ts.body) + 8);
  MpxRect np_tr = {(int16_t)(vid_r.x + (is_t4 ? 12 : 20)), np_y, np_title_w,
                   is_t4 ? 20 : 28};
  st = mpx_draw_glyph_run(list, np_tr, np_title, MPX_COLOR_TEXT_PRIMARY_RGBA8,
                          ts.body, MPX_ALIGN_LEFT, 5u);
  if (st != MPX_OK) {
    return st;
  }

  /* The top-right SyncPlay pill owns sync state + drift; the video caption
   * only flags the exceptional paused state. */
  if (app->sync.paused) {
    MpxRect np_mr = {(int16_t)(np_tr.x + np_tr.w + 2), np_y,
                     (int16_t)(vid_r.x + vid_r.w - (np_tr.x + np_tr.w) - 14),
                     is_t4 ? 20 : 28};
    st = mpx_draw_glyph_run_ellipsized(list, np_mr, "\xC2\xB7  Paused",
                                       MPX_COLOR_WARNING_RGBA8, ts.caption,
                                       MPX_ALIGN_LEFT, 5u);
    if (st != MPX_OK) {
      return st;
    }
  }

  /* Sleek progress bar inside video preview bottom edge */
  int16_t vbar_pad = is_t4 ? 12 : 20;
  int16_t vbar_h = is_t4 ? 4 : 6;
  int16_t vbar_w = (int16_t)(vid_r.w - vbar_pad * 2);
  MpxRect vtrack = {(int16_t)(vid_r.x + vbar_pad),
                    even_i16(vid_r.y + vid_r.h - (is_t4 ? 10 : 16)), vbar_w,
                    vbar_h};
  st = mpx_draw_round_rect(
      list, vtrack, mpx_with_alpha(MPX_COLOR_TEXT_PRIMARY_RGBA8, 0x36u),
      mpx_with_alpha(MPX_COLOR_TEXT_PRIMARY_RGBA8, 0x36u), 0u,
      (uint16_t)(vbar_h / 2), 2u, 5u);
  if (st != MPX_OK) {
    return st;
  }
  MpxRect vfill = {vtrack.x, vtrack.y, (int16_t)((vbar_w * 38) / 100), vbar_h};
  st = mpx_draw_round_rect(list, vfill, MPX_COLOR_ACCENT_RGBA8,
                           MPX_COLOR_ACCENT_RGBA8, 0u, (uint16_t)(vbar_h / 2),
                           2u, 6u);
  if (st != MPX_OK) {
    return st;
  }

  st = mpx_draw_round_rect(list, vid_r, 0u, hairline_color(),
                           list->layout.min_stroke_px, vid_rad, 4u, 7u);
  if (st != MPX_OK) {
    return st;
  }

  /* --- LEFT COLUMN: Clean Seat Rows with Circular Avatar Initials --- */
  int16_t seats_hdr_y = even_i16(vid_r.y + vid_r.h + (is_t4 ? 10 : 22));
  char seats_hdr[48];
  snprintf(seats_hdr, sizeof(seats_hdr), "Watching Together  \xC2\xB7  %zu online",
           online_count);
  MpxRect shdr = {(int16_t)(safe.x + (is_t4 ? 6 : 10)), seats_hdr_y,
                  (int16_t)(left_w - (is_t4 ? 6 : 10)), is_t4 ? 20 : 26};
  st = mpx_draw_glyph_run(list, shdr, seats_hdr, MPX_COLOR_TEXT_SECONDARY_RGBA8,
                          ts.caption, MPX_ALIGN_LEFT, 4u);
  if (st != MPX_OK) {
    return st;
  }

  int16_t seat_h = is_t4 ? 34 : 52;
  int16_t seat_gap = is_t4 ? 4 : 10;
  int16_t cy = even_i16(shdr.y + shdr.h + (is_t4 ? 4 : 10));
  int16_t act_h = is_t4 ? 32 : 50;
  /* Inset by the focus ring outset so the ring never clips at the safe rect */
  int16_t act_y = even_i16(safe.y + safe.h - act_h - FOCUS_RING_OUTSET);

  for (size_t i = 0u; i < app->seat_count && i < 4u; ++i) {
    if (cy + seat_h > act_y - (is_t4 ? 6 : 14)) {
      break;
    }
    const MpxRoomSeat *seat = &app->seats[i];
    bool is_leader = elected > 0u && order[0] == i;
    bool present = seat->participant.is_present;

    MpxRect srow = {safe.x, cy, left_w, seat_h};
    st = mpx_draw_round_rect(
        list, srow, mpx_with_alpha(MPX_COLOR_SURFACE1_RGBA8, 0xDCu),
        hairline_color(), list->layout.min_stroke_px, is_t4 ? 8u : 12u, 4u,
        3u);
    if (st != MPX_OK) {
      return st;
    }

    /* Monochrome identity badge (same palette as Home) with 2-letter initials */
    int16_t av_sz = is_t4 ? 26 : 36;
    MpxRect avr = {(int16_t)(srow.x + (is_t4 ? 6 : 10)),
                   even_i16(srow.y + (seat_h - av_sz) / 2), av_sz, av_sz};
    const MpxAvatarStyle av = avatar_style_for_name(seat->display_name);
    /* 480i: rounded-square badge. A bright full circle's outermost columns
     * light only 1 scanline, which flickers interlaced; straight sides don't. */
    uint16_t av_rad = is_t4 ? 8u : (uint16_t)(av_sz / 2);
    st = mpx_draw_round_rect(list, avr, av.bg, av.bg, 0u, av_rad, 2u, 4u);
    if (st != MPX_OK) {
      return st;
    }
    char inits[3];
    seat_initials(seat->display_name, inits);
    st = mpx_draw_glyph_run(list, avr, inits, av.fg, ts.caption,
                            MPX_ALIGN_CENTER, 5u);
    if (st != MPX_OK) {
      return st;
    }

    /* Seat Name */
    int16_t pill_w = is_t4 ? 58 : 96;
    int16_t name_x = (int16_t)(avr.x + avr.w + (is_t4 ? 8 : 14));
    int16_t name_w = (int16_t)((srow.x + srow.w - pill_w - 14) - name_x);
    MpxRect name_r = {name_x, srow.y, name_w, seat_h};
    st = mpx_draw_glyph_run_ellipsized(
        list, name_r, seat->display_name,
        present ? MPX_COLOR_TEXT_PRIMARY_RGBA8 : MPX_COLOR_TEXT_SECONDARY_RGBA8,
        ts.body, MPX_ALIGN_LEFT, 4u);
    if (st != MPX_OK) {
      return st;
    }

    /* Clean Quiet Status Pill on Right */
    const char *tag =
        !present ? "Offline" : (is_leader ? "Host" : (seat->ready ? "Ready" : "Wait"));
    MpxColor pill_bg =
        !present ? mpx_with_alpha(MPX_COLOR_SURFACE3_RGBA8, 0xC0u)
                 : (is_leader
                        ? mpx_with_alpha(MPX_COLOR_HOST_RGBA8, 0x1Cu)
                        : (seat->ready
                               ? mpx_with_alpha(MPX_COLOR_SYNC_ACTIVE_RGBA8, 0x1Cu)
                               : mpx_with_alpha(MPX_COLOR_WARNING_RGBA8, 0x1Cu)));
    MpxColor pill_fg =
        !present ? MPX_COLOR_TEXT_SECONDARY_RGBA8
                 : (is_leader ? MPX_COLOR_HOST_RGBA8
                              : (seat->ready ? MPX_COLOR_SYNC_ACTIVE_RGBA8
                                             : MPX_COLOR_WARNING_RGBA8));
    int16_t pill_h = is_t4 ? 20 : 30;
    MpxRect tag_r = {(int16_t)(srow.x + srow.w - pill_w - (is_t4 ? 6 : 12)),
                     even_i16(srow.y + (seat_h - pill_h) / 2), pill_w, pill_h};
    st = mpx_draw_round_rect(list, tag_r, pill_bg, pill_bg, 0u,
                             (uint16_t)(pill_h / 2), 4u, 4u);
    if (st != MPX_OK) {
      return st;
    }
    st = mpx_draw_glyph_run(list, tag_r, tag, pill_fg, ts.caption,
                            MPX_ALIGN_CENTER, 5u);
    if (st != MPX_OK) {
      return st;
    }

    cy = even_i16(cy + seat_h + seat_gap);
  }

  /* --- LEFT COLUMN: Tactile Ready & Pause Capsule Pills --- */
  int16_t act_gap = is_t4 ? 12 : 16;
  int16_t act_x = (int16_t)(safe.x + FOCUS_RING_OUTSET);
  int16_t act_row_w = (int16_t)(left_w - FOCUS_RING_OUTSET * 2);
  int16_t act_w = even_i16((act_row_w - act_gap) / 2);
  uint16_t act_rad = (uint16_t)(act_h / 2);
  bool ready_foc = app->room_zone == MPX_ROOM_FOCUS_READY;
  bool sync_foc = app->room_zone == MPX_ROOM_FOCUS_SYNC_PLAY;
  bool local_ready = app->local_seat_index < app->seat_count &&
                     app->seats[app->local_seat_index].ready;

  /* Toggled Ready = dark pill, soft green outline + bright green label.
   * Focus = white pill + separate white ring, so the two never read alike. */
  MpxRect rbtn = {act_x, act_y, act_w, act_h};
  st = mpx_draw_round_rect(
      list, rbtn,
      ready_foc ? MPX_COLOR_ACCENT_RGBA8
                : (local_ready
                       ? mpx_with_alpha(MPX_COLOR_SYNC_ACTIVE_RGBA8, 0x1Cu)
                       : mpx_with_alpha(MPX_COLOR_SURFACE2_RGBA8, 0xDCu)),
      ready_foc ? MPX_FOCUS_OUTLINE_RGBA8
                : (local_ready
                       ? mpx_with_alpha(MPX_COLOR_SYNC_ACTIVE_RGBA8, 0x48u)
                       : hairline_color()),
      list->layout.min_stroke_px, act_rad, 6u, 4u);
  if (st != MPX_OK) {
    return st;
  }
  if (ready_foc) {
    st = draw_focus_ring(list, rbtn, act_rad, 6u);
    if (st != MPX_OK) {
      return st;
    }
  }
  st = mpx_draw_glyph_run(
      list, rbtn, local_ready ? "Ready" : "Set Ready",
      ready_foc ? MPX_COLOR_ON_ACCENT_RGBA8
                : (local_ready ? MPX_COLOR_SYNC_ACTIVE_RGBA8
                               : MPX_COLOR_TEXT_PRIMARY_RGBA8),
      ts.body, MPX_ALIGN_CENTER, 5u);
  if (st != MPX_OK) {
    return st;
  }

  MpxRect pbtn = {(int16_t)(rbtn.x + act_w + act_gap), act_y,
                  (int16_t)(act_row_w - act_w - act_gap), act_h};
  st = mpx_draw_round_rect(
      list, pbtn,
      sync_foc ? MPX_COLOR_ACCENT_RGBA8
               : mpx_with_alpha(MPX_COLOR_SURFACE2_RGBA8, 0xDCu),
      sync_foc ? MPX_FOCUS_OUTLINE_RGBA8 : hairline_color(),
      list->layout.min_stroke_px, act_rad, 6u, 4u);
  if (st != MPX_OK) {
    return st;
  }
  if (sync_foc) {
    st = draw_focus_ring(list, pbtn, act_rad, 6u);
    if (st != MPX_OK) {
      return st;
    }
  }
  st = mpx_draw_glyph_run(
      list, pbtn, app->sync.paused ? "Resume Sync" : "Pause",
      sync_foc ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8,
      ts.body, MPX_ALIGN_CENTER, 5u);
  if (st != MPX_OK) {
    return st;
  }

  /* =========================================================================
   * 3. RIGHT COLUMN: SUBTLE MONOCHROME DARK-GLASS CHAT CARD
   * ========================================================================= */
  uint16_t chat_rad = is_t4 ? 12u : 18u;
  MpxRect right_panel = {right_x, top_y, right_w, body_h};
  st = mpx_draw_shadow_rect(
      list, right_panel, mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xC0u),
      chat_rad, is_t4 ? 8u : 16u, 0, is_t4 ? 4 : 8, 2u);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_round_rect(
      list, right_panel, mpx_with_alpha(MPX_COLOR_SURFACE1_RGBA8, 0xECu),
      hairline_color(),
      list->layout.min_stroke_px, chat_rad, 8u, 3u);
  if (st != MPX_OK) {
    return st;
  }

  int16_t cpad = is_t4 ? 12 : 20;
  MpxRect chat_hdr = {(int16_t)(right_panel.x + cpad),
                      even_i16(right_panel.y + (is_t4 ? 10 : 18)),
                      (int16_t)(right_panel.w - cpad * 2), is_t4 ? 22 : 34};
  st = mpx_draw_glyph_run(list, chat_hdr, "Live Chat",
                          MPX_COLOR_TEXT_PRIMARY_RGBA8, ts.title,
                          MPX_ALIGN_LEFT, 4u);
  if (st != MPX_OK) {
    return st;
  }

  /* Bottom controls inside right chat card (computed upward so chat breathes) */
  int16_t react_h = is_t4 ? 30 : 46;
  /* Spacing leaves room for the focus ring outset around each control */
  int16_t pick_y =
      even_i16(right_panel.y + right_panel.h - react_h - FOCUS_RING_OUTSET - 6);
  int16_t burst_h = is_t4 ? 24 : 36;
  int16_t burst_y =
      even_i16(pick_y - burst_h - FOCUS_RING_OUTSET - (is_t4 ? 6 : 8));
  int16_t qchat_h = is_t4 ? 30 : 46;
  int16_t qchat_y =
      even_i16(burst_y - qchat_h - FOCUS_RING_OUTSET - (is_t4 ? 4 : 6));

  /* Chat message feed (clean borderless soft cards, subtle sender accent) */
  int16_t msg_y = even_i16(chat_hdr.y + chat_hdr.h + (is_t4 ? 10 : 16));
  int16_t msg_h = is_t4 ? 50 : 74;
  int16_t msg_gap = is_t4 ? 8 : 12;
  int16_t msg_limit = even_i16(qchat_y - (is_t4 ? 10 : 16));
  size_t total_chats = mpx_social_chat_count(&app->social);
  size_t start_chat = total_chats > 4u ? total_chats - 4u : 0u;
  for (size_t i = start_chat; i < total_chats && msg_y + msg_h <= msg_limit;
       ++i) {
    const MpxChatMessage *cm = mpx_social_chat_at(&app->social, i);
    if (cm == NULL) {
      continue;
    }
    MpxRect bubble = {(int16_t)(right_panel.x + cpad), msg_y,
                      (int16_t)(right_panel.w - cpad * 2), msg_h};
    st = mpx_draw_round_rect(
        list, bubble, mpx_with_alpha(MPX_COLOR_SURFACE2_RGBA8, 0xCCu),
        mpx_with_alpha(MPX_COLOR_SURFACE2_RGBA8, 0xCCu), 0u, is_t4 ? 8u : 12u,
        4u, 4u);
    if (st != MPX_OK) {
      return st;
    }

    MpxRect ar = {(int16_t)(bubble.x + (is_t4 ? 10 : 14)),
                  even_i16(bubble.y + (is_t4 ? 4 : 10)),
                  (int16_t)(bubble.w - (is_t4 ? 20 : 28)), is_t4 ? 20 : 24};
    st = mpx_draw_glyph_run_ellipsized(list, ar, cm->author,
                                       author_accent_color(cm->author),
                                       ts.caption, MPX_ALIGN_LEFT, 5u);
    if (st != MPX_OK) {
      return st;
    }

    MpxRect br = {ar.x, even_i16(ar.y + ar.h + (is_t4 ? 2 : 4)), ar.w,
                  is_t4 ? 20 : 28};
    st = mpx_draw_glyph_run_ellipsized(list, br, cm->body,
                                       MPX_COLOR_TEXT_PRIMARY_RGBA8, ts.body,
                                       MPX_ALIGN_LEFT, 5u);
    if (st != MPX_OK) {
      return st;
    }
    msg_y = even_i16(msg_y + msg_h + msg_gap);
  }

  /* Quick Chat Send Pill */
  bool chat_foc = app->room_zone == MPX_ROOM_FOCUS_CHAT_SEND;
  MpxRect qchat_r = {(int16_t)(right_panel.x + cpad), qchat_y,
                     (int16_t)(right_panel.w - cpad * 2), qchat_h};
  st = mpx_draw_round_rect(
      list, qchat_r,
      chat_foc ? MPX_COLOR_ACCENT_RGBA8
               : mpx_with_alpha(MPX_COLOR_SURFACE2_RGBA8, 0xE6u),
      chat_foc ? MPX_FOCUS_OUTLINE_RGBA8 : hairline_color(),
      list->layout.min_stroke_px, (uint16_t)(qchat_h / 2), 6u, 4u);
  if (st != MPX_OK) {
    return st;
  }
  if (chat_foc) {
    st = draw_focus_ring(list, qchat_r, (uint16_t)(qchat_h / 2), 6u);
    if (st != MPX_OK) {
      return st;
    }
  }
  char qlabel[64];
  snprintf(qlabel, sizeof(qlabel), "Send: %s",
           k_quick_chats[app->quick_chat_idx]);
  MpxRect qchat_text = {(int16_t)(qchat_r.x + 12), qchat_r.y,
                        (int16_t)(qchat_r.w - 24), qchat_r.h};
  st = mpx_draw_glyph_run_ellipsized(
      list, qchat_text, qlabel,
      chat_foc ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8,
      ts.caption, MPX_ALIGN_LEFT, 5u);
  if (st != MPX_OK) {
    return st;
  }

  /* Subtle Reaction Burst Banner (NO ASCII brackets!) */
  MpxRect burst_r = {(int16_t)(right_panel.x + cpad), burst_y,
                     (int16_t)(right_panel.w - cpad * 2), burst_h};
  char burst_text[48];
  snprintf(burst_text, sizeof(burst_text), "%s burst  \xC2\xB7  x%u",
           display_reaction_name(app->last_reaction_label),
           (unsigned int)MPX_REACTION_PARTICLES);
  st = mpx_draw_round_rect(
      list, burst_r, mpx_with_alpha(MPX_COLOR_ACCENT_RGBA8, 0x20u),
      mpx_with_alpha(MPX_COLOR_ACCENT_RGBA8, 0x44u), 0u,
      (uint16_t)(burst_h / 2), 4u, 4u);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_glyph_run(list, burst_r, burst_text, MPX_COLOR_ACCENT_RGBA8,
                          ts.caption, MPX_ALIGN_CENTER, 5u);
  if (st != MPX_OK) {
    return st;
  }

  /* Tactile Reaction Pills (Popcorn, Fire, Laugh on T4; all 5 on HD) */
  size_t show_n = is_t4 ? 3u : MPX_APP_REACTION_CHOICES;
  size_t start_r = 0u;
  if (is_t4 && app->reaction_focus_idx >= 3u) {
    start_r = (size_t)(app->reaction_focus_idx - 2u);
  }
  if (start_r + show_n > MPX_APP_REACTION_CHOICES) {
    show_n = MPX_APP_REACTION_CHOICES - start_r;
  }
  /* Gap clears the focus ring outset (+ gap) of a focused neighbour */
  int16_t cell_gap = (int16_t)(FOCUS_RING_OUTSET * 2 + (is_t4 ? 0 : 4));
  int16_t avail_w = (int16_t)(right_panel.w - cpad * 2);
  /* Proportional pills: each pill is its label width plus an equal share of
   * the leftover row width, so every label gets the same side padding. */
  int16_t label_w[MPX_APP_REACTION_CHOICES] = {0};
  int32_t labels_total = 0;
  for (size_t i = 0u; i < show_n; ++i) {
    label_w[i] = (int16_t)mpx_measure_text_px(
        app->tier, k_reaction_display[start_r + i], ts.caption);
    labels_total += label_w[i];
  }
  int32_t spare =
      avail_w - (int32_t)(show_n - 1u) * cell_gap - labels_total;
  int16_t pad_share = (int16_t)(spare > 0 ? spare / (int32_t)show_n : 0);
  uint16_t pill_rad = (uint16_t)(react_h / 2);

  int16_t pill_x = (int16_t)(right_panel.x + cpad);
  for (size_t i = 0u; i < show_n; ++i) {
    size_t ri = start_r + i;
    bool rfoc = app->room_zone == MPX_ROOM_FOCUS_REACTIONS &&
                app->reaction_focus_idx == ri;
    int16_t cell_w = even_i16(label_w[i] + pad_share);
    MpxRect pr = {pill_x, pick_y, cell_w, react_h};
    pill_x = (int16_t)(pill_x + cell_w + cell_gap);
    if (rfoc) {
      st = draw_focus_ring(list, pr, pill_rad, 6u);
      if (st != MPX_OK) {
        return st;
      }
    }
    st = mpx_draw_round_rect(
        list, pr,
        rfoc ? MPX_COLOR_ACCENT_RGBA8
             : mpx_with_alpha(MPX_COLOR_SURFACE2_RGBA8, 0xE0u),
        rfoc ? MPX_FOCUS_OUTLINE_RGBA8 : hairline_color(),
        rfoc ? 0u : list->layout.min_stroke_px, pill_rad, 4u, 5u);
    if (st != MPX_OK) {
      return st;
    }
    st = mpx_draw_glyph_run(
        list, pr, k_reaction_display[ri],
        rfoc ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8,
        ts.caption, MPX_ALIGN_CENTER, 6u);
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
