#include "mpx_app.h"
#include "../../tokens/generated/mpx_tokens.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* ============================================================================
 * Static Presets & Helpers (Zero Malloc)
 * ============================================================================ */

size_t mpx_format_episode_code(uint32_t season, uint32_t episode, char *out,
                               size_t out_cap) {
  if (out == NULL || out_cap == 0u) {
    return 0u;
  }
  int n = snprintf(out, out_cap, "S%" PRIu32 " \xC2\xB7 E%" PRIu32, season,
                   episode);
  if (n < 0) {
    out[0] = '\0';
    return 0u;
  }
  return (size_t)n < out_cap ? (size_t)n : (out_cap - 1u);
}

size_t mpx_format_duration(uint64_t duration_ms, char *out, size_t out_cap) {
  if (out == NULL || out_cap == 0u) {
    return 0u;
  }
  uint64_t total_min =
      duration_ms == 0u ? 0u : ((duration_ms - 1u) / UINT64_C(60000)) + 1u;
  uint64_t hours = total_min / 60u;
  uint64_t mins = total_min % 60u;
  int n = 0;
  if (hours == 0u) {
    n = snprintf(out, out_cap, "%" PRIu64 "m", mins);
  } else if (mins == 0u) {
    n = snprintf(out, out_cap, "%" PRIu64 "h", hours);
  } else {
    n = snprintf(out, out_cap, "%" PRIu64 "h %" PRIu64 "m", hours, mins);
  }
  if (n < 0) {
    out[0] = '\0';
    return 0u;
  }
  return (size_t)n < out_cap ? (size_t)n : (out_cap - 1u);
}

size_t mpx_format_remaining_time(uint64_t duration_ms, uint64_t view_offset_ms,
                                 char *out, size_t out_cap) {
  if (out == NULL || out_cap == 0u) {
    return 0u;
  }
  uint64_t rem_ms =
      duration_ms > view_offset_ms ? (duration_ms - view_offset_ms) : 0u;
  char dur_buf[32];
  (void)mpx_format_duration(rem_ms, dur_buf, sizeof(dur_buf));
  int n = snprintf(out, out_cap, "%s left", dur_buf);
  if (n < 0) {
    out[0] = '\0';
    return 0u;
  }
  return (size_t)n < out_cap ? (size_t)n : (out_cap - 1u);
}

size_t mpx_format_item_count(size_t count, char *out, size_t out_cap) {
  if (out == NULL || out_cap == 0u) {
    return 0u;
  }
  int n = count == 1u ? snprintf(out, out_cap, "1 item")
                      : snprintf(out, out_cap, "%lu items",
                                 (unsigned long)count);
  if (n < 0) {
    out[0] = '\0';
    return 0u;
  }
  return (size_t)n < out_cap ? (size_t)n : (out_cap - 1u);
}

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
  it->backdrop_texture_id = tex_id > 0u ? tex_id + 1000u : 0u;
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
  copy_cstr(app->room_code, sizeof(app->room_code), "DEMO-ROOM");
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
            sizeof(app->seats[3].participant.device_id), "demo-web-04");
  app->seats[3].participant.can_create_room = false;
  app->seats[3].participant.is_present = false;
  copy_cstr(app->seats[3].display_name, sizeof(app->seats[3].display_name),
            "Kai \xC2\xB7 Web");
  app->seats[3].ready = false;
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
  app->is_demo_mode = false;

  app->home_zone = MPX_HOME_FOCUS_SHELF;
  app->active_shelf = 0u;

  (void)mpx_sync_init(&app->sync, dev, 0u, true, 0u, now_ms,
                      mpx_drift_config_default());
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
  app->is_demo_mode = true;
  app->marker_count = 0;
  app->marker_seek = false;
  app->scrobble = MPX_SCROBBLE_PENDING;

  app->home_zone = MPX_HOME_FOCUS_SHELF;
  app->active_shelf = 0u;
  app->shelf_focus_col[0] = 0u;
  app->shelf_focus_col[1] = 1u;
  app->shelf_focus_col[2] = 0u;
  app->shelf_focus_col[3] = 0u;
  app->shelf_focus_col[4] = 0u;

  memset(app->shelves, 0, sizeof(app->shelves));
  seed_default_catalog(app);
  for (size_t i = 0; i < MPX_APP_SHELF_COUNT; ++i)
    app->shelves[i].pinned = true;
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
  app->player_pos_ms =
      it->view_offset_ms
          ? it->view_offset_ms
          : ((uint64_t)it->duration_ms * it->progress_pct) / 100u;
  if (app->player_dur_ms && app->player_pos_ms > app->player_dur_ms)
    app->player_pos_ms = app->player_dur_ms;
  app->marker_count = 0;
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

/* Shoulders wrap. The D-pad stops at the hero and the last real shelf. */
static int adjacent_shelf(const MpxApp *app, int step, bool wrap) {
  int i = app->active_shelf;
  for (int n = 0; n < MPX_APP_SHELF_COUNT; ++n) {
    i += step;
    if (i < 0 || i >= MPX_APP_SHELF_COUNT) {
      if (!wrap)
        break;
      i = i < 0 ? MPX_APP_SHELF_COUNT - 1 : 0;
    }
    if (app->shelves[i].item_count)
      return i;
  }
  return -1;
}

static void tick_home(MpxApp *app, uint32_t pressed, uint64_t now_ms) {
  if ((pressed & MPX_BTN_MENU) != 0u) {
    app->prev_screen = MPX_SCREEN_HOME;
    app->screen = MPX_SCREEN_ROOM;
    return;
  }
  if (pressed & (MPX_BTN_L1 | MPX_BTN_R1)) {
    int next = adjacent_shelf(app, pressed & MPX_BTN_L1 ? -1 : 1, true);
    if (next >= 0) {
      app->active_shelf = (uint8_t)next;
      app->home_zone = MPX_HOME_FOCUS_SHELF;
      update_shelf_scroll_target(app, app->active_shelf, now_ms);
    }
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
  } else if (pressed & (MPX_BTN_UP | MPX_BTN_DOWN)) {
    bool up = (pressed & MPX_BTN_UP) != 0;
    int next = adjacent_shelf(app, up ? -1 : 1, false);
    if (next >= 0) {
      app->active_shelf = (uint8_t)next;
      update_shelf_scroll_target(app, app->active_shelf, now_ms);
    } else if (up) {
      app->home_zone = MPX_HOME_FOCUS_HERO_PLAY;
    }
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    if (count > 0u) {
      app->detail_shelf = app->active_shelf;
      app->detail_col = app->shelf_focus_col[app->active_shelf];
      app->detail_option_idx = 0u;
      app->library_pin_status = MPX_OK;
      app->history_failed = MPX_HISTORY_NONE;
      app->prev_screen = MPX_SCREEN_HOME;
      app->screen = MPX_SCREEN_DETAIL;
    }
  }
}

static size_t continue_index(const MpxApp *app, const char *key) {
  const MpxCatalogShelf *sh = &app->shelves[MPX_APP_CONTINUE_SHELF];
  for (size_t i = 0; i < sh->item_count; ++i)
    if (!strcmp(sh->items[i].rating_key, key))
      return i;
  return sh->item_count;
}

static bool has_watch_progress(const MpxCatalogItem *it) {
  return it != NULL && (it->view_offset_ms > 0u || it->progress_pct > 0u);
}

/* Drops the trailing " · 1h 10m left" segment and keeps the rest, such as the
 * show title that an episode's subtitle does not repeat. */
static void strip_remaining_time(char *metadata) {
  static const char sep[] = " \xC2\xB7 ";
  static const char suffix[] = " left";
  char *tail = NULL;
  for (char *p = strstr(metadata, sep); p != NULL; p = strstr(p + 1, sep))
    tail = p;
  size_t len = strlen(metadata);
  if (tail != NULL && len >= sizeof(suffix) - 1u &&
      strcmp(metadata + len - (sizeof(suffix) - 1u), suffix) == 0)
    *tail = '\0';
}

void mpx_app_apply_history(MpxApp *app, const char *key,
                           MpxHistoryAction action) {
  if (!app || !key || !key[0] || action == MPX_HISTORY_NONE)
    return;
  for (size_t s = 0; s < MPX_APP_LIBRARY_COUNT; ++s) {
    MpxCatalogShelf *sh = &app->shelves[s];
    for (size_t i = 0; i < sh->item_count; ++i) {
      MpxCatalogItem *item = &sh->items[i];
      if (strcmp(item->rating_key, key))
        continue;
      if (action != MPX_HISTORY_REMOVE)
        item->watched = action == MPX_HISTORY_WATCHED;
      if (has_watch_progress(item))
        strip_remaining_time(item->metadata);
      item->view_offset_ms = item->progress_pct = 0;
    }
  }
  /* key may point into the shelf. Compact only after updating the libraries. */
  MpxCatalogShelf *sh = &app->shelves[MPX_APP_CONTINUE_SHELF];
  size_t index = continue_index(app, key);
  if (index == sh->item_count)
    return;
  --sh->item_count;
  memmove(&sh->items[index], &sh->items[index + 1],
          (sh->item_count - index) * sizeof(*sh->items));
  memset(&sh->items[sh->item_count], 0, sizeof(*sh->items));
  uint8_t *col = &app->shelf_focus_col[MPX_APP_CONTINUE_SHELF];
  if (*col && (*col > index || *col >= sh->item_count))
    --*col;
  update_shelf_scroll_target(app, MPX_APP_CONTINUE_SHELF, app->now_ms);
  if (sh->item_count)
    sh->kind = sh->items[0].kind;
  else if (app->active_shelf == MPX_APP_CONTINUE_SHELF) {
    int next = adjacent_shelf(app, 1, true);
    app->active_shelf = next >= 0 ? (uint8_t)next : 0;
  }
}

typedef enum {
  DETAIL_PLAY,
  DETAIL_ROOM,
  DETAIL_PIN,
  DETAIL_HISTORY,
  DETAIL_BACK
} DetailAction;
typedef struct {
  const char *label;
  DetailAction action;
  MpxHistoryAction history;
} DetailOption;

static size_t detail_options(const MpxApp *app, DetailOption *opts) {
  const MpxCatalogShelf *sh =
      &app->shelves[app->detail_shelf < MPX_APP_SHELF_COUNT ? app->detail_shelf
                                                            : 0];
  const MpxCatalogItem *it =
      app->detail_col < sh->item_count ? &sh->items[app->detail_col] : NULL;
  size_t n = 0;
  bool resume = has_watch_progress(it);
  opts[n++] = (DetailOption){resume ? "Resume" : "Play", DETAIL_PLAY,
                             MPX_HISTORY_NONE};
  opts[n++] =
      (DetailOption){"Start Watch Together", DETAIL_ROOM, MPX_HISTORY_NONE};
  if (sh->section_key[0]) {
    const char *label = app->library_pin_status != MPX_OK
                            ? "Pin update failed. Retry"
                        : sh->pinned ? "Unpin Library"
                                     : "Pin Library";
    opts[n++] = (DetailOption){label, DETAIL_PIN, MPX_HISTORY_NONE};
  }
  if (it && it->rating_key[0] && !app->is_demo_mode) {
    if (it->kind == MPX_MEDIA_MOVIE || it->kind == MPX_MEDIA_TV) {
      if (!it->watched)
        opts[n++] = (DetailOption){"Mark Watched", DETAIL_HISTORY,
                                   MPX_HISTORY_WATCHED};
      if (it->watched || has_watch_progress(it))
        opts[n++] = (DetailOption){"Mark Unwatched", DETAIL_HISTORY,
                                   MPX_HISTORY_UNWATCHED};
    }
    if (it->view_offset_ms ||
        continue_index(app, it->rating_key) <
            app->shelves[MPX_APP_CONTINUE_SHELF].item_count)
      opts[n++] = (DetailOption){"Remove from Continue Watching",
                                 DETAIL_HISTORY, MPX_HISTORY_REMOVE};
  }
  opts[n++] = (DetailOption){"Back to Library", DETAIL_BACK, MPX_HISTORY_NONE};
  return n;
}

static void tick_detail(MpxApp *app, uint32_t pressed) {
  if ((pressed & MPX_BTN_BACK) != 0u) {
    app->screen = MPX_SCREEN_HOME;
    return;
  }
  DetailOption opts[MPX_APP_DETAIL_OPTIONS];
  size_t count = detail_options(app, opts);
  if ((pressed & MPX_BTN_UP) != 0u && app->detail_option_idx > 0u) {
    app->detail_option_idx--;
  } else if ((pressed & MPX_BTN_DOWN) != 0u &&
             app->detail_option_idx + 1u < count) {
    app->detail_option_idx++;
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u &&
             app->detail_option_idx < count) {
    DetailOption opt = opts[app->detail_option_idx];
    switch (opt.action) {
    case DETAIL_PLAY:
    case DETAIL_ROOM:
      start_playback(app, app->detail_shelf, app->detail_col,
                     opt.action == DETAIL_ROOM);
      break;
    case DETAIL_PIN:
      app->library_pin_requested = true;
      break;
    case DETAIL_HISTORY:
      app->history_request = opt.history;
      break;
    case DETAIL_BACK:
      app->screen = MPX_SCREEN_HOME;
      break;
    }
  }
}

static const MpxMarker *active_marker(const MpxApp *app) {
  for (size_t i = 0; i < app->marker_count; ++i) {
    const MpxMarker *marker = &app->markers[i];
    if (marker->start_ms <= app->player_pos_ms &&
        app->player_pos_ms < marker->end_ms &&
        (!app->player_dur_ms || marker->end_ms <= app->player_dur_ms))
      return marker;
  }
  return NULL;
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
  const MpxMarker *marker = active_marker(app);
  if (marker && (pressed & MPX_BTN_ACCEPT)) {
    app->player_pos_ms = marker->end_ms;
    app->marker_seek = true;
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
    app->room_zone = MPX_ROOM_FOCUS_SYNC_PLAY;
    (void)mpx_app_set_screen(app, MPX_SCREEN_HOME);
    return;
  }

  /* One horizontal row of controls: Play / Pause, Leave. */
  if ((pressed & MPX_BTN_LEFT) != 0u) {
    if (app->room_zone > MPX_ROOM_FOCUS_SYNC_PLAY) {
      app->room_zone = (MpxRoomFocusZone)(app->room_zone - 1);
    }
  } else if ((pressed & MPX_BTN_RIGHT) != 0u) {
    if (app->room_zone < MPX_ROOM_FOCUS_LEAVE) {
      app->room_zone = (MpxRoomFocusZone)(app->room_zone + 1);
    }
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    if (app->room_zone == MPX_ROOM_FOCUS_SYNC_PLAY) {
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
    } else if (app->room_zone == MPX_ROOM_FOCUS_LEAVE) {
      app->room_zone = MPX_ROOM_FOCUS_SYNC_PLAY;
      (void)mpx_app_set_screen(app, MPX_SCREEN_HOME);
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
  app->marker_seek = false;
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
  /* The room's clock runs on past the end. There is nothing to seek to. */
  MpxSyncEvent bounded = *evt;
  if (app->player_dur_ms > 0u && bounded.position_ms > app->player_dur_ms) {
    bounded.position_ms = app->player_dur_ms;
  }
  out = mpx_sync_apply(&app->sync, &bounded);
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
    ts.caption = 14u; /* Minimum legible CRT size, shared with body. */
    ts.body = 14u;
    ts.title = 18u;
    ts.display = 28u;
  } else if (tier == MPX_TIER_3) {
    ts.caption = 14u;
    ts.body = 18u;
    ts.title = 24u;
    ts.display = 40u;
  } else {
    ts.caption = 22u; /* secondary metadata stays readable from the couch */
    ts.body = 24u;
    ts.title = 28u;
    ts.display = 58u;
  }
  return ts;
}

/* One header geometry for every screen, so nothing jumps between them. */
typedef struct MpxNavMetrics {
  int16_t y, h;
  int16_t inset; /* Side margin inside the safe rect. */
  int16_t avatar, avatar_step;
} MpxNavMetrics;

static MpxNavMetrics nav_metrics(const MpxLayoutMetrics *layout) {
  const MpxRect safe = layout->safe_rect;
  switch (layout->tier) {
  case MPX_TIER_4:
    /* Badges never overlap at 480i, where they would fuse into one blob. */
    return (MpxNavMetrics){even_i16(safe.y + 2), 32, 8, 20, 22};
  case MPX_TIER_3:
    return (MpxNavMetrics){even_i16(safe.y + 6), 40, 16, 24, 19};
  default:
    return (MpxNavMetrics){even_i16(safe.y + 6), 52, 16, 30, 24};
  }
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
  uint32_t hash = UINT32_C(2166136261);
  if (name != NULL) {
    for (const char *p = name; *p != '\0'; ++p) {
      unsigned char ch = (unsigned char)*p;
      if (ch >= 'a' && ch <= 'z') {
        ch = (unsigned char)(ch - 'a' + 'A');
      }
      hash ^= (uint32_t)ch;
      hash *= UINT32_C(16777619);
    }
  }
  switch (hash & 3u) {
  case 0u:
    return (MpxAvatarStyle){MPX_COLOR_ACCENT_RGBA8, MPX_COLOR_ON_ACCENT_RGBA8};
  case 1u:
    return (MpxAvatarStyle){MPX_COLOR_SURFACE4_RGBA8,
                            MPX_COLOR_TEXT_PRIMARY_RGBA8};
  case 2u:
    return (MpxAvatarStyle){MPX_COLOR_SURFACE3_RGBA8,
                            MPX_COLOR_TEXT_SECONDARY_RGBA8};
  default:
    return (MpxAvatarStyle){MPX_COLOR_TEXT_SECONDARY_RGBA8,
                            MPX_COLOR_ON_ACCENT_RGBA8};
  }
}

/* "H:MM:SS" (or "M:SS" under an hour) playback clock. */
static void format_clock(uint64_t ms, char *buf, size_t cap) {
  uint64_t total_s = ms / 1000u;
  uint64_t h = total_s / 3600u;
  uint64_t m = (total_s / 60u) % 60u;
  uint64_t sec = total_s % 60u;
  if (h > 0u) {
    snprintf(buf, cap, "%" PRIu64 ":%02" PRIu64 ":%02" PRIu64, h, m, sec);
  } else {
    snprintf(buf, cap, "%" PRIu64 ":%02" PRIu64, m, sec);
  }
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

/* Capsule button. White fill and the ring always come together and only mark
 * focus; an unfocused button is plain glass. Uses layer and layer + 1. */
static MpxStatus draw_pill_button(MpxDrawList *list, MpxRect r,
                                  const char *label, uint8_t font_px,
                                  bool focused, uint8_t layer) {
  const uint16_t radius = (uint16_t)(r.h / 2);
  MpxStatus st;
  if (focused) {
    st = mpx_draw_round_rect(list, r, MPX_COLOR_ACCENT_RGBA8,
                             MPX_FOCUS_OUTLINE_RGBA8, 0u, radius, 6u, layer);
    if (st == MPX_OK) {
      st = draw_focus_ring(list, r, radius, (uint8_t)(layer + 1u));
    }
  } else {
    st = draw_glass_capsule(list, r, layer);
  }
  if (st != MPX_OK) {
    return st;
  }
  return mpx_draw_glyph_run(list, r, label,
                            focused ? MPX_COLOR_ON_ACCENT_RGBA8
                                    : MPX_COLOR_TEXT_PRIMARY_RGBA8,
                            font_px, MPX_ALIGN_CENTER, (uint8_t)(layer + 1u));
}

/* Centered label led by three dots that light up in turn while waiting. */
static MpxStatus draw_waiting_label(const MpxApp *app, MpxDrawList *list,
                                    MpxRect row, const char *label,
                                    MpxColor color, uint8_t font_px,
                                    uint8_t layer) {
  enum { DOTS = 3, STEP_MS = 2 * MPX_MOTION_SHEET_MS };
  const int16_t dot = app->tier == MPX_TIER_4 ? 6 : 8;
  const int16_t dots_w = (int16_t)(DOTS * 2 * dot);
  const int16_t text_w =
      (int16_t)(mpx_measure_text_px(app->tier, label, font_px) + 4);
  const int16_t x = (int16_t)(row.x + (row.w - dots_w - text_w) / 2);
  const uint64_t lit = app->now_ms / STEP_MS % DOTS;
  for (int16_t i = 0; i < DOTS; ++i) {
    MpxRect r = {(int16_t)(x + i * (dot + dot / 2)),
                 even_i16(row.y + (row.h - dot) / 2), dot, dot};
    MpxColor fill = (uint64_t)i == lit
                        ? MPX_COLOR_TEXT_PRIMARY_RGBA8
                        : mpx_with_alpha(MPX_COLOR_TEXT_PRIMARY_RGBA8, 0x50u);
    MpxStatus st = mpx_draw_round_rect(list, r, fill, fill, 0u,
                                       (uint16_t)(dot / 2), 2u, layer);
    if (st != MPX_OK) {
      return st;
    }
  }
  MpxRect text = {(int16_t)(x + dots_w), row.y, text_w, row.h};
  return mpx_draw_glyph_run(list, text, label, color, font_px, MPX_ALIGN_LEFT,
                            layer);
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

static int16_t brand_mark_width(MpxTier tier, bool compact) {
  return (int16_t)(mpx_measure_text_px(tier,
                                       compact ? "\xE2\x8C\x98"
                                               : "\xE2\x8C\x98 Multiplex",
                                       type_scale_for_tier(tier).title) +
                   8);
}

/* Crisp monochrome Multiplex ⌘ logo + wordmark (logo only when compact) */
static MpxStatus render_brand_mark(MpxApp *app, MpxDrawList *list,
                                   int16_t start_x, int16_t nav_y,
                                   int16_t nav_h, bool compact, uint8_t layer,
                                   int16_t *out_end_x) {
  const MpxTypeScale ts = type_scale_for_tier(app->tier);
  const char *brand =
      compact ? "\xE2\x8C\x98" : "\xE2\x8C\x98 Multiplex";
  int16_t brand_w = brand_mark_width(app->tier, compact);
  MpxRect brand_r = {start_x, nav_y, brand_w, nav_h};
  MpxStatus st = mpx_draw_glyph_run(list, brand_r, brand,
                                    MPX_COLOR_TEXT_PRIMARY_RGBA8, ts.title,
                                    MPX_ALIGN_LEFT, layer);
  if (out_end_x != NULL) {
    *out_end_x = (int16_t)(brand_r.x + brand_r.w);
  }
  return st;
}

static MpxStatus draw_seat_badges(MpxDrawList *list,
                                  const MpxRoomSeat *const *badge_seats,
                                  uint8_t badge_count, int16_t x, int16_t y,
                                  int16_t av_sz, int16_t av_step,
                                  uint8_t font_px) {
  MpxStatus st;
  for (uint8_t a = 0u; a < badge_count; ++a) {
    const MpxRoomSeat *seat = badge_seats[a];
    const char *label_src = seat->display_name[0] != '\0'
                                ? seat->display_name
                                : seat->participant.device_id;
    char initial[2] = {'?', '\0'};
    if (label_src[0] != '\0') {
      char ch = label_src[0];
      if (ch >= 'a' && ch <= 'z') {
        ch = (char)(ch - 'a' + 'A');
      }
      initial[0] = ch;
    }
    MpxRect avr = {(int16_t)(x + (int16_t)a * av_step), y, av_sz, av_sz};
    if (a > 0u && !list->layout.even_scanlines) {
      /* Crisp canvas cutout halo so overlapping HD badges stay distinct (avoid
       * thin contrasting crescents between overlapping badges on 480i) */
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
    const MpxAvatarStyle av = avatar_style_for_name(label_src);
    st = mpx_draw_round_rect(list, avr, av.bg, hairline_color(),
                             list->layout.min_stroke_px, (uint16_t)(av_sz / 2),
                             2u, (uint8_t)(5u + a));
    if (st != MPX_OK) {
      return st;
    }
    st = mpx_draw_glyph_run(list, avr, initial, av.fg, font_px,
                            MPX_ALIGN_CENTER, (uint8_t)(5u + a));
    if (st != MPX_OK) {
      return st;
    }
  }

  return MPX_OK;
}

static MpxStatus render_home_nav(MpxApp *app, MpxDrawList *list) {
  const MpxRect safe = list->layout.safe_rect;
  const bool is_t4 = app->tier == MPX_TIER_4;
  const MpxTypeScale ts = type_scale_for_tier(app->tier);

  const MpxNavMetrics nav = nav_metrics(&list->layout);
  const int16_t nav_y = nav.y;
  const int16_t nav_h = nav.h;

  /* Capsule height == nav height so both capsules share one radius; the active
   * tab is an elevated inner pill inset by an even margin (>= 2 scanlines of
   * glass between outline and pill so 480i never sees a 1-line seam). */
  int16_t cap_h = nav_h;
  int16_t cap_inset = 4;
  int16_t tab_pad_x = is_t4 ? 6 : (app->tier == MPX_TIER_3 ? 14 : 20);
  int16_t tab_gap = is_t4 ? 0 : (app->tier == MPX_TIER_3 ? 2 : 4);
  int16_t pill_h = (int16_t)(cap_h - cap_inset * 2);
  int16_t pill_y = (int16_t)(nav_y + cap_inset);

  /* Right-side Watch Together pill with real seat badges from app->seats[] (0..3).
   * When app->seat_count == 0, render a clean pill with ZERO fake avatars. */
  const char *wt_label = is_t4 ? "Room" : "Watch Together";
  const MpxRoomSeat *badge_seats[3];
  uint8_t badge_count = 0u;
  for (size_t i = 0u; i < app->seat_count && i < 8u && badge_count < 3u; ++i) {
    if (app->seats[i].participant.is_present) {
      badge_seats[badge_count++] = &app->seats[i];
    }
  }
  for (size_t i = 0u; i < app->seat_count && i < 8u && badge_count < 3u; ++i) {
    if (!app->seats[i].participant.is_present) {
      badge_seats[badge_count++] = &app->seats[i];
    }
  }

  int16_t av_sz = nav.avatar;
  int16_t av_step = nav.avatar_step;
  int16_t av_group_w =
      badge_count > 0u ? (int16_t)(av_step * (int16_t)(badge_count - 1u) + av_sz)
                       : 0;
  uint8_t wt_font = ts.caption;
  int16_t wt_text_w =
      (int16_t)(mpx_measure_text_px(app->tier, wt_label, wt_font) + 4);
  int16_t wt_pad =
      badge_count > 0u ? even_i16((nav_h - av_sz) / 2) : (is_t4 ? 10 : 16);
  int16_t wt_w = badge_count > 0u
                     ? (int16_t)(wt_pad + av_group_w + (is_t4 ? 6 : 10) +
                                 wt_text_w + (is_t4 ? 8 : 14))
                     : (int16_t)(wt_pad + wt_text_w + wt_pad);
  int16_t wt_h = cap_h;
  int16_t wt_y = nav_y;
  int16_t wt_x = (int16_t)(safe.x + safe.w - wt_w - nav.inset);

  uint8_t tabs[MPX_APP_SHELF_COUNT];
  const char *labels[MPX_APP_SHELF_COUNT];
  int16_t widths[MPX_APP_SHELF_COUNT];
  bool pinned = false;
  for (size_t i = 0; i < MPX_APP_SHELF_COUNT; ++i) {
    const MpxCatalogShelf *sh = &app->shelves[i];
    if (sh->pinned && sh->item_count && sh->heading[0])
      pinned = true;
  }
  int32_t total = 0;
  int count = 0;
  for (uint8_t i = 0; i < MPX_APP_SHELF_COUNT; ++i) {
    const MpxCatalogShelf *sh = &app->shelves[i];
    if (!sh->item_count || !sh->heading[0] ||
        (pinned && !sh->pinned && i != MPX_APP_CONTINUE_SHELF))
      continue;
    tabs[count] = i;
    /* The shelf heading below still spells out "Continue Watching". */
    labels[count] =
        is_t4 && i == MPX_APP_CONTINUE_SHELF ? "Continue" : sh->heading;
    widths[count] =
        (int16_t)(mpx_measure_text_px(app->tier, labels[count], ts.body) +
                  tab_pad_x * 2);
    total += widths[count++];
  }

  int32_t fixed = cap_inset * 2 + (count - 1) * tab_gap;
  int32_t mid_gap = is_t4 ? 10 : 28;
  const int16_t brand_x = (int16_t)(safe.x + nav.inset);
  /* 480i drops the wordmark before it shortens any tab. */
  bool compact = is_t4 && total + fixed + 2 * mid_gap >
                              wt_x - brand_x - brand_mark_width(app->tier, false);
  if (compact)
    mid_gap = 6;
  int16_t brand_end_x = 0;
  MpxStatus st = render_brand_mark(app, list, brand_x, nav_y, nav_h, compact,
                                   4u, &brand_end_x);
  if (st != MPX_OK) {
    return st;
  }

  int32_t mid_start = brand_end_x + mid_gap;
  int32_t mid_end = wt_x - mid_gap;
  int32_t available = mid_end - mid_start - fixed;
  if (total > available && count) {
    /* Share the remaining space among long labels after fitting short ones. */
    int32_t limit = available / count;
    for (int n = 0; n < count; ++n) {
      int32_t spare = available;
      int long_tabs = 0;
      for (int i = 0; i < count; ++i) {
        if (widths[i] <= limit)
          spare -= widths[i];
        else
          ++long_tabs;
      }
      if (!long_tabs || spare / long_tabs == limit)
        break;
      limit = spare / long_tabs;
    }
    total = 0;
    for (int i = 0; i < count; ++i) {
      if (widths[i] > limit)
        widths[i] = (int16_t)limit;
      total += widths[i];
    }
  }
  int32_t cap_w = total + fixed;
  int32_t cap_x = mid_start + (mid_end - mid_start - cap_w) / 2;

  /* Floating glass pill wrapping the library switcher. */
  MpxRect cap_r = {(int16_t)cap_x, nav_y, (int16_t)cap_w, cap_h};
  if (count) {
    st = draw_glass_capsule(list, cap_r, 4u);
    if (st != MPX_OK)
      return st;
  }

  int32_t tab_x = cap_x + cap_inset;
  for (int i = 0; i < count; ++i) {
    bool active = tabs[i] == app->active_shelf;
    MpxRect tr = {(int16_t)tab_x, pill_y, widths[i], pill_h};
    if (active) {
      /* At 480i a second bright border can leave a single dark scanline
       * between the active tab and the outer capsule at the curved edge. */
      st = mpx_draw_round_rect(
          list, tr, MPX_COLOR_SURFACE4_RGBA8,
          is_t4 ? MPX_COLOR_SURFACE4_RGBA8
                : mpx_with_alpha(MPX_COLOR_TEXT_PRIMARY_RGBA8, 0x30u),
          list->layout.min_stroke_px, (uint16_t)(pill_h / 2), 4u, 5u);
      if (st != MPX_OK) {
        return st;
      }
    }
    tr.x += tab_pad_x;
    tr.w -= 2 * tab_pad_x;
    st = mpx_draw_glyph_run_ellipsized(list, tr, labels[i],
                                       active ? MPX_COLOR_TEXT_PRIMARY_RGBA8
                                              : MPX_COLOR_TEXT_SECONDARY_RGBA8,
                                       ts.body, MPX_ALIGN_CENTER, 6u);
    if (st != MPX_OK) {
      return st;
    }
    tab_x += widths[i] + tab_gap;
  }

  /* Watch Together pill: same glass, radius and hairline as the switcher */
  MpxRect wt_pill = {wt_x, wt_y, wt_w, wt_h};
  st = draw_glass_capsule(list, wt_pill, 4u);
  if (st != MPX_OK) {
    return st;
  }

  st = draw_seat_badges(
      list, badge_seats, badge_count, (int16_t)(wt_x + wt_pad),
      even_i16(wt_y + (wt_h - av_sz) / 2), av_sz, av_step, wt_font);
  if (st != MPX_OK) {
    return st;
  }

  MpxRect wt_tr =
      badge_count > 0u
          ? (MpxRect){(int16_t)(wt_x + wt_pad + av_group_w + (is_t4 ? 6 : 10)),
                      wt_y, wt_text_w, wt_h}
          : (MpxRect){(int16_t)(wt_x + wt_pad), wt_y, wt_text_w, wt_h};
  return mpx_draw_glyph_run(list, wt_tr, wt_label, MPX_COLOR_TEXT_PRIMARY_RGBA8,
                            wt_font,
                            badge_count > 0u ? MPX_ALIGN_LEFT : MPX_ALIGN_CENTER,
                            8u);
}

static MpxStatus render_simple_top_bar(MpxApp *app, MpxDrawList *list,
                                       const char *subtitle,
                                       const char *status_pill,
                                       MpxColor dot_color) {
  const MpxRect safe = list->layout.safe_rect;
  const bool is_t4 = app->tier == MPX_TIER_4;
  const MpxTypeScale ts = type_scale_for_tier(app->tier);

  const MpxNavMetrics nav = nav_metrics(&list->layout);
  const int16_t nav_y = nav.y;
  const int16_t nav_h = nav.h;

  /* Monochrome white Multiplex ⌘ logo + wordmark */
  int16_t brand_end_x = 0;
  MpxStatus st = render_brand_mark(app, list, (int16_t)(safe.x + nav.inset),
                                   nav_y, nav_h, false, 4u, &brand_end_x);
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
    MpxRect pr = {(int16_t)(safe.x + safe.w - pw - nav.inset), nav_y, pw, ph};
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

  /* The card hugs its rows: heading, instructions, code, status, buttons. */
  const int16_t btn_w = is_t4 ? 148 : 240;
  const int16_t btn_h = is_t4 ? 34 : 54;
  const int16_t btn_gap = 3 * FOCUS_RING_OUTSET;
  const int16_t min_card_w = (int16_t)(2 * btn_w + btn_gap + (is_t4 ? 48 : 64));
  int16_t card_w = even_i16((safe.w * 44) / 100);
  if (card_w < min_card_w) {
    card_w = min_card_w;
  }
  const int16_t card_h = is_t4 ? 222 : 380;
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

  MpxRect hdr = {(int16_t)(card.x + 16), even_i16(card.y + (is_t4 ? 16 : 28)),
                 (int16_t)(card.w - 32), is_t4 ? 24 : 44};
  st = mpx_draw_glyph_run(list, hdr, "Link your Plex account",
                          MPX_COLOR_TEXT_PRIMARY_RGBA8, ts.title,
                          MPX_ALIGN_CENTER, 4u);
  if (st != MPX_OK) {
    return st;
  }

  MpxRect url_r = {(int16_t)(card.x + 16),
                   even_i16(card.y + (is_t4 ? 42 : 74)), (int16_t)(card.w - 32),
                   is_t4 ? 20 : 34};
  st = mpx_draw_glyph_run(list, url_r, "Visit plex.tv/link and enter code",
                          MPX_COLOR_TEXT_SECONDARY_RGBA8, ts.body,
                          MPX_ALIGN_CENTER, 4u);
  if (st != MPX_OK) {
    return st;
  }

  int16_t pin_w = is_t4 ? 176 : 300;
  int16_t pin_h = is_t4 ? 58 : 96;
  MpxRect pin_box = {(int16_t)(card.x + (card.w - pin_w) / 2),
                     even_i16(card.y + (is_t4 ? 72 : 124)), pin_w, pin_h};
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

  if (app->pin_code[0] != '\0') {
    MpxRect wait_r = {(int16_t)(card.x + 16),
                      even_i16(pin_box.y + pin_h + (is_t4 ? 6 : 14)),
                      (int16_t)(card.w - 32), is_t4 ? 20 : 30};
    st = draw_waiting_label(app, list, wait_r, "Waiting for approval",
                            MPX_COLOR_TEXT_SECONDARY_RGBA8, ts.caption, 4u);
    if (st != MPX_OK) {
      return st;
    }
  }

  static const char *const k_labels[2] = {"Continue", "New Code"};
  MpxRect btn = {(int16_t)(card.x + (card.w - 2 * btn_w - btn_gap) / 2),
                 even_i16(card.y + card.h - btn_h - (is_t4 ? 20 : 32)), btn_w,
                 btn_h};
  for (uint8_t i = 0u; i < 2u; ++i) {
    st = draw_pill_button(list, btn, k_labels[i], ts.body,
                          app->pin_focus_idx == i, 4u);
    if (st != MPX_OK) {
      return st;
    }
    btn.x = (int16_t)(btn.x + btn_w + btn_gap);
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
  snprintf(count_line, sizeof(count_line), "%lu titles",
           (unsigned long)sh->item_count);
  MpxRect crect = {(int16_t)(chev_r.x + chev_w + (is_t4 ? 6 : 10)),
                   even_i16(y_top + (is_t4 || is_t2 ? 4 : 6)), is_t4 ? 96 : 160,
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

  /* True 2:3 cinema poster proportions across all tiers */
  int16_t art_w = is_t4 ? 108 : (is_t2 ? 230 : 168);
  int16_t art_h = is_t4 ? 162 : (is_t2 ? 344 : 252);
  int16_t gap = is_t4 ? 16 : (is_t2 ? 30 : 24);
  uint16_t card_rad = is_t4 ? 8u : (is_t2 ? 14u : 10u);

  /* Heading -> lifted focus ring keeps >= 10px (480i) / 14px (HD) of air */
  int16_t row_y = even_i16(y_top + head_h + (is_t4 ? 20 : 32));
  if (row_y >= safe.y + safe.h - 8) {
    return MPX_OK;
  }

  int16_t text_title_h = is_t4 ? 20 : (is_t2 ? 30 : 24);
  int16_t text_sub_h = is_t4 ? 18 : (is_t2 ? 28 : 20);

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
    if (it->poster_texture_id) {
      st = mpx_draw_texture_quad_rounded(list, art, it->poster_texture_id,
                                         MPX_COLOR_TEXT_PRIMARY_RGBA8, card_rad,
                                         (uint8_t)(card_layer + 1u));
    } else {
      st = mpx_draw_gradient_quad(
          list, art, MPX_COLOR_SURFACE2_RGBA8, MPX_COLOR_SURFACE1_RGBA8,
          MPX_COLOR_CANVAS_RGBA8, MPX_COLOR_CANVAS_RGBA8, card_rad,
          MPX_CORNER_ALL, MPX_DRAW_FLAG_NONE, (uint8_t)(card_layer + 1u));
    }
    if (st != MPX_OK) {
      (void)mpx_draw_clip_pop(list, layer);
      return st;
    }

    /* A poster running off the 480i shelf dissolves instead of being sliced. */
    int32_t cut_x = safe.x + safe.w;
    if (is_t4 && !focused && tx + art_w > cut_x) {
      int16_t fade_w = (int16_t)(cut_x - tx < 24 ? cut_x - tx : 24);
      MpxRect fade = {(int16_t)(cut_x - fade_w), art.y, fade_w, art.h};
      st = mpx_draw_gradient_quad(
          list, fade, mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x00u),
          MPX_COLOR_CANVAS_RGBA8, mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x00u),
          MPX_COLOR_CANVAS_RGBA8, 0u, MPX_CORNER_ALL, MPX_DRAW_FLAG_NONE,
          (uint8_t)(card_layer + 2u));
      if (st != MPX_OK) {
        (void)mpx_draw_clip_pop(list, layer);
        return st;
      }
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
                               (focused ? (is_t4 ? 8 : 10) : 0));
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

  if (peek_only) {
    /* The next shelf melts into the bottom safe edge, below Detail's scrim. */
    const int16_t fade_h = 40;
    MpxRect fade = {safe.x, (int16_t)(clip_bottom - fade_h), safe.w, fade_h};
    st = mpx_draw_gradient_quad(
        list, fade, mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x00u),
        mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x00u), MPX_COLOR_CANVAS_RGBA8,
        MPX_COLOR_CANVAS_RGBA8, 0u, MPX_CORNER_ALL, MPX_DRAW_FLAG_NONE,
        (uint8_t)(layer + 3u));
    if (st != MPX_OK) {
      (void)mpx_draw_clip_pop(list, layer);
      return st;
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
    init_item(&empty_feat, app->shelves[app->active_shelf].kind, 0u, 0u, 0u, 0u,
              "No Library Loaded", "", "Connect to Plex Media Server");
    feat = &empty_feat;
  }

  /* =========================================================================
   * 1. FULL-BLEED CINEMATIC HERO BACKDROP + SILKY HARDWARE GRADIENT SCRIMS
   * ========================================================================= */
  int16_t hero_bleed_h =
      even_i16(is_t4 ? (vp.h * 58) / 100 : (vp.h * 55) / 100);
  MpxRect bleed_r = {0, 0, vp.w, hero_bleed_h};
  uint32_t hero_backdrop_id =
      feat->backdrop_texture_id ? feat->backdrop_texture_id
                                : feat->poster_texture_id;
  MpxStatus st = MPX_OK;
  if (hero_backdrop_id != 0u) {
    st = mpx_draw_texture_quad_full_bleed(
        list, bleed_r, hero_backdrop_id, MPX_COLOR_TEXT_PRIMARY_RGBA8, 0u);
  } else {
    st = mpx_draw_gradient_quad(
        list, bleed_r, MPX_COLOR_SURFACE2_RGBA8, MPX_COLOR_SURFACE1_RGBA8,
        MPX_COLOR_CANVAS_RGBA8, MPX_COLOR_CANVAS_RGBA8, 0u, MPX_CORNER_ALL,
        MPX_DRAW_FLAG_FULL_BLEED, 0u);
  }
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

  /* Subtle Offline Demo pill ONLY when running seeded demo fallback */
  if (app->is_demo_mode) {
    static const char k_demo_label[] = "Offline Demo";
    int16_t demo_tw =
        (int16_t)(mpx_measure_text_px(app->tier, k_demo_label, ts.caption) + 4);
    int16_t demo_pad = is_t4 ? 8 : 14;
    int16_t demo_w = (int16_t)(demo_tw + demo_pad * 2);
    int16_t demo_h = is_t4 ? 22 : 30;
    MpxRect demo_r = {(int16_t)(safe.x + safe.w - demo_w - (is_t4 ? 8 : 16)),
                      even_i16(title_r.y), demo_w, demo_h};
    st = draw_glass_capsule(list, demo_r, 5u);
    if (st != MPX_OK) {
      return st;
    }
    st = mpx_draw_glyph_run(list, demo_r, k_demo_label,
                            MPX_COLOR_TEXT_SECONDARY_RGBA8, ts.caption,
                            MPX_ALIGN_CENTER, 6u);
    if (st != MPX_OK) {
      return st;
    }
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
  int16_t btn_y = even_i16(meta_r.y + meta_r.h + (is_t4 ? 12 : 28));
  int16_t btn1_w = is_t4 ? 104 : (is_t2 ? 176 : 136);
  int16_t btn2_w = is_t4 ? 156 : (is_t2 ? 268 : 204);
  uint16_t pill_rad = (uint16_t)(btn_h / 2);
  bool play_foc = app->home_zone == MPX_HOME_FOCUS_HERO_PLAY;
  bool room_foc = app->home_zone == MPX_HOME_FOCUS_HERO_ROOM;

  /* Button 1: Play / Resume */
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
  st = draw_pill_button(
      list, b1,
      (feat->view_offset_ms || feat->progress_pct) ? "\xE2\x96\xB6  Resume"
                                                   : "\xE2\x96\xB6  Play",
      ts.body, play_foc, 5u);
  if (st != MPX_OK) {
    return st;
  }

  /* Button 2: Watch Together */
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
  st = draw_pill_button(list, b2, "Watch Together", ts.body, room_foc, 5u);
  if (st != MPX_OK) {
    return st;
  }

  /* =========================================================================
   * 4. POSTER SHELF (4.5 Cards on Tier 4, 6 Full Cards + Peek Shelf on Tier 2)
   * ========================================================================= */
  int16_t shelf0_y = even_i16(btn_y + btn_h + (is_t4 ? 16 : (is_t2 ? 40 : 30)));
  if (!app->shelves[app->active_shelf].item_count)
    return MPX_OK;
  st = render_home_shelf(app, list, app->active_shelf, shelf0_y,
                         app->home_zone == MPX_HOME_FOCUS_SHELF, false, 9u);
  if (st != MPX_OK) {
    return st;
  }

  if (is_t2) {
    int next_shelf = adjacent_shelf(app, 1, true);
    int16_t shelf1_y = even_i16(shelf0_y + 514);
    if (next_shelf >= 0 && next_shelf != app->active_shelf &&
        shelf1_y + 60 < safe.y + safe.h) {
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
  /* Dim the background until its text no longer competes with the sheet */
  st = mpx_draw_gradient_quad(
      list, vp, mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xCCu),
      mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xCCu),
      mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xE0u),
      mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0xE0u), 0u, MPX_CORNER_ALL,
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
  DetailOption opts[MPX_APP_DETAIL_OPTIONS];
  size_t count = detail_options(app, opts);

  const MpxRect safe = list->layout.safe_rect;
  const bool is_t4 = app->tier == MPX_TIER_4;
  const MpxTypeScale ts = type_scale_for_tier(app->tier);
  /* The sheet hugs its rows, so all MPX_APP_DETAIL_OPTIONS fit every tier and
   * short menus leave no dead space. HD needs a smaller share of the width. */
  int16_t sheet_w = even_i16((safe.w * (is_t4 ? 64 : 44)) / 100);
  int16_t row_h = is_t4 ? 34 : 54;
  int16_t row_gap = is_t4 ? 6 : 10;
  int16_t inset = 16;
  int16_t text_pad = is_t4 ? 12 : 16;
  int16_t title_h = is_t4 ? 26 : 40;
  int16_t title_gap = is_t4 ? 12 : 20;
  int16_t sheet_h = (int16_t)(inset + title_h + title_gap +
                              (int)count * (row_h + row_gap) - row_gap + inset);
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
  /* Title and row labels share one left edge. */
  int16_t text_inset = (int16_t)(inset + text_pad);
  MpxRect title_r = {(int16_t)(panel.x + text_inset), (int16_t)(panel.y + inset),
                     (int16_t)(panel.w - 2 * text_inset - mark_w), title_h};
  st = mpx_draw_glyph_run_ellipsized(
      list, title_r, it != NULL ? it->title : "No Item Selected",
      MPX_COLOR_TEXT_PRIMARY_RGBA8, ts.title, MPX_ALIGN_LEFT, 25u);
  if (st != MPX_OK) {
    return st;
  }
  MpxRect mark_r = {(int16_t)(panel.x + panel.w - text_inset - mark_w), title_r.y,
                    mark_w, title_r.h};
  st = mpx_draw_glyph_run(list, mark_r, "\xE2\x8C\x98",
                          MPX_COLOR_TEXT_SECONDARY_RGBA8, ts.title,
                          MPX_ALIGN_RIGHT, 25u);
  if (st != MPX_OK) {
    return st;
  }

  int16_t ry = (int16_t)(title_r.y + title_r.h + title_gap);
  for (size_t i = 0u; i < count; ++i) {
    bool sel = (i == app->detail_option_idx);
    MpxRect rr = {(int16_t)(panel.x + inset), ry,
                  (int16_t)(panel.w - 2 * inset), row_h};
    st = mpx_draw_round_rect(
        list, rr, sel ? MPX_COLOR_ACCENT_RGBA8 : MPX_COLOR_SURFACE2_RGBA8,
        sel ? MPX_COLOR_ACCENT_RGBA8 : hairline_color(),
        sel ? 0u : list->layout.min_stroke_px, 8u, 6u, 25u);
    if (st != MPX_OK) {
      return st;
    }
    MpxRect tr = {(int16_t)(rr.x + text_pad), rr.y,
                  (int16_t)(rr.w - 2 * text_pad), rr.h};
    st = mpx_draw_glyph_run_ellipsized(
        list, tr,
        opts[i].action == DETAIL_HISTORY &&
                opts[i].history == app->history_failed
            ? "Update failed. Retry"
            : opts[i].label,
        sel ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8, ts.body,
        MPX_ALIGN_LEFT, 26u);
    if (st != MPX_OK) {
      return st;
    }
    ry = (int16_t)(ry + row_h + row_gap);
  }
  return MPX_OK;
}

/* Keep enough shade behind the labels even over a white frame, fading to
 * transparent towards the unobstructed middle of the picture. */
static MpxStatus video_scrim(MpxDrawList *list, int16_t y, int16_t h,
                             MpxColor top, MpxColor bottom) {
  MpxRect rect = {0, y, list->layout.viewport.w, h};
  return mpx_draw_gradient_quad(list, rect, top, top, bottom, bottom, 0u,
                                MPX_CORNER_ALL, MPX_DRAW_FLAG_FULL_BLEED, 1u);
}

static MpxColor video_shade(void) {
  return mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8,
                        (uint8_t)(MPX_HERO_SCRIM_OPACITY_Q16 >> 8));
}

static int16_t scrubber_height(MpxTier tier) {
  return tier == MPX_TIER_4 ? 6 : 8;
}

static MpxStatus render_player(MpxApp *app, MpxDrawList *list) {
  const MpxCatalogShelf *sh =
      app->player_shelf < MPX_APP_SHELF_COUNT ? &app->shelves[app->player_shelf]
                                              : &app->shelves[0];
  const MpxCatalogItem *it =
      (sh->item_count > 0u && app->player_col < sh->item_count)
          ? &sh->items[app->player_col]
          : NULL;
  /* "23:40 / 2:08:00", led by "Paused · " while paused. */
  char elapsed[32], total[32], clock[96];
  const uint64_t dur_ms = app->player_dur_ms;
  format_clock(dur_ms > 0u && app->player_pos_ms > dur_ms ? dur_ms
                                                          : app->player_pos_ms,
               elapsed, sizeof(elapsed));
  format_clock(dur_ms, total, sizeof(total));
  const char *paused = app->player_paused ? "Paused \xC2\xB7 " : "";
  if (dur_ms > 0u) {
    snprintf(clock, sizeof(clock), "%s%s / %s", paused, elapsed, total);
  } else {
    snprintf(clock, sizeof(clock), "%s%s", paused, elapsed);
  }
  char status_buf[128];
  if (app->player_kind == MPX_MEDIA_LIVE_TV && it != NULL) {
    if (it->channel_number == 0u) {
      snprintf(status_buf, sizeof(status_buf), "Live TV");
    } else if ((it->channel_number % 10u) != 0u) {
      snprintf(status_buf, sizeof(status_buf), "Live CH %u.%u",
               (unsigned int)(it->channel_number / 10u),
               (unsigned int)(it->channel_number % 10u));
    } else {
      snprintf(status_buf, sizeof(status_buf), "Live CH %u",
               (unsigned int)(it->channel_number / 10u));
    }
  } else if (app->player_kind == MPX_MEDIA_MUSIC) {
    snprintf(status_buf, sizeof(status_buf), "Track %u/%lu \xC2\xB7 %s",
             (unsigned int)(app->player_col + 1u),
             (unsigned long)(sh->item_count > 0u ? sh->item_count : 1u), clock);
  } else if (app->player_kind == MPX_MEDIA_PHOTO) {
    snprintf(status_buf, sizeof(status_buf), "Photo %u/%lu",
             (unsigned int)(app->player_col + 1u),
             (unsigned long)(sh->item_count > 0u ? sh->item_count : 1u));
  } else {
    copy_cstr(status_buf, sizeof(status_buf), clock);
  }

  const MpxRect safe = list->layout.safe_rect;
  const bool is_t4 = app->tier == MPX_TIER_4;
  const MpxTypeScale ts = type_scale_for_tier(app->tier);
  MpxColor accent = mpx_media_kind_accent(app->player_kind);

  MpxStatus st = mpx_draw_video_plane_full_bleed(
      list, 0u, MPX_HERO_BACKDROP_ASPECT_W, MPX_HERO_BACKDROP_ASPECT_H,
      MPX_COLOR_CANVAS_RGBA8, 0u);
  if (st != MPX_OK) {
    return st;
  }

  /* Subtle monochrome Multiplex ⌘ badge in player top-left */
  static const char k_player_brand[] = "\xE2\x8C\x98 Multiplex";
  int16_t pb_pad = is_t4 ? 12 : 16;
  int16_t pb_tw =
      (int16_t)(mpx_measure_text_px(app->tier, k_player_brand, ts.caption) + 4);
  int16_t pb_h = is_t4 ? 28 : 38;
  const MpxNavMetrics nav = nav_metrics(&list->layout);
  MpxRect pb_r = {(int16_t)(safe.x + 16),
                  even_i16(nav.y + (nav.h - pb_h) / 2),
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
  const MpxMarker *marker = active_marker(app);
  if (marker) {
    const char *label =
        marker->type == MPX_MARKER_INTRO ? "Skip Intro" : "Skip Credits";
    int16_t w =
        even_i16(mpx_measure_text_px(app->tier, label, ts.body) + 2 * pb_pad);
    MpxRect pill = {(int16_t)(safe.x + safe.w - 16 - w),
                    even_i16(hud.y - pb_h - FOCUS_RING_OUTSET), w, pb_h};
    st = draw_pill_button(list, pill, label, ts.body, true, 2u);
    if (st != MPX_OK)
      return st;
  }

  const int16_t status_w =
      (int16_t)(mpx_measure_text_px(app->tier, status_buf, ts.body) + 4);
  MpxRect title_r = {(int16_t)(hud.x + 16), even_i16(hud.y + (is_t4 ? 16 : 28)),
                     (int16_t)(hud.w - 48 - status_w), is_t4 ? 26 : 36};

  /* Fully shaded by the title row, then on to the viewport edge. */
  const int16_t fade_y = even_i16(hud.y - hud_h / 2);
  st = video_scrim(list, fade_y, (int16_t)(title_r.y - fade_y),
                   mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0x00u), video_shade());
  if (st != MPX_OK) {
    return st;
  }
  st = video_scrim(list, title_r.y,
                   (int16_t)(list->layout.viewport.h - title_r.y),
                   video_shade(), MPX_COLOR_CANVAS_RGBA8);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_glyph_run_ellipsized(
      list, title_r, it != NULL ? it->title : "No Media Loaded",
      MPX_COLOR_TEXT_PRIMARY_RGBA8, ts.title, MPX_ALIGN_LEFT, 2u);
  if (st != MPX_OK) {
    return st;
  }

  MpxRect st_r = {(int16_t)(hud.x + hud.w - 16 - status_w), title_r.y, status_w,
                  title_r.h};
  st = mpx_draw_glyph_run(list, st_r, status_buf, accent, ts.body,
                          MPX_ALIGN_RIGHT, 2u);
  if (st != MPX_OK) {
    return st;
  }

  int16_t track_h = scrubber_height(app->tier);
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

typedef struct RoomPresence {
  const MpxRoomSeat *badges[3];
  uint8_t badge_count;
  unsigned present;
  unsigned waiting;
  const MpxRoomSeat *buffering;
} RoomPresence;

static RoomPresence room_presence(const MpxApp *app) {
  RoomPresence room = {0};
  for (size_t i = 0; i < app->seat_count && i < MPX_ROOM_SEATS_MAX; ++i) {
    const MpxRoomSeat *seat = &app->seats[i];
    if (!seat->participant.is_present) {
      continue;
    }
    ++room.present;
    if (room.badge_count < 3u) {
      room.badges[room.badge_count++] = seat;
    }
    if (!seat->ready) {
      ++room.waiting;
      room.buffering = seat;
    }
  }
  return room;
}

static MpxStatus room_header(MpxApp *app, MpxDrawList *list,
                             const RoomPresence *room, const char *title) {
  const MpxRect safe = list->layout.safe_rect;
  const MpxTypeScale ts = type_scale_for_tier(app->tier);
  const MpxNavMetrics nav = nav_metrics(&list->layout);
  const int16_t gap = even_i16(ts.caption / 2);
  const int16_t avatar = nav.avatar;
  const int16_t step = nav.avatar_step;
  const int16_t pad = (int16_t)((nav.h - avatar) / 2);
  const int16_t group =
      room->badge_count == 0u
          ? 0
          : (int16_t)(avatar + (room->badge_count - 1) * step + gap);
  const int16_t h = nav.h;
  const int16_t y = nav.y;
  const bool synced = room->present > 0 && !room->waiting && app->sync_ok;
  char status[64];
  if (room->waiting == 1u) {
    const char *name = room->buffering->display_name;
    const char *sep = strstr(name, " · ");
    int len = (int)(sep ? (size_t)(sep - name) : strlen(name));
    if (len > 0) {
      snprintf(status, sizeof(status), "Buffering: %.*s", len, name);
    } else {
      copy_cstr(status, sizeof(status), "1 viewer buffering");
    }
  } else if (room->waiting) {
    snprintf(status, sizeof(status), "%u viewers buffering", room->waiting);
  } else if (!room->present) {
    copy_cstr(status, sizeof(status), "Watch Together");
  } else {
    snprintf(status, sizeof(status), "%u watching · %s", room->present,
             synced ? "In sync" : "Syncing");
  }

  int16_t tw = (int16_t)mpx_measure_text_px(app->tier, status, ts.caption);
  if (tw > safe.w / 3) {
    tw = (int16_t)(safe.w / 3);
  }
  const int16_t w = (int16_t)(pad + group + tw + 4 * gap);
  MpxRect pill = {(int16_t)(safe.x + safe.w - nav.inset - w), y, w, h};
  MpxStatus st = draw_glass_capsule(list, pill, 3u);
  if (st != MPX_OK) {
    return st;
  }
  st = draw_seat_badges(list, room->badges, room->badge_count,
                        (int16_t)(pill.x + pad), even_i16(y + pad), avatar,
                        step, ts.caption);
  if (st != MPX_OK) {
    return st;
  }
  MpxRect dot = {(int16_t)(pill.x + pad + group), even_i16(y + (h - gap) / 2),
                 gap, gap};
  MpxColor color =
      synced ? MPX_COLOR_SYNC_ACTIVE_RGBA8 : MPX_COLOR_WARNING_RGBA8;
  st = mpx_draw_round_rect(list, dot, color, color, 0u, (uint16_t)(gap / 2), 2u,
                           4u);
  if (st != MPX_OK) {
    return st;
  }
  MpxRect label = {(int16_t)(dot.x + 2 * gap), y, tw, h};
  st = mpx_draw_glyph_run_ellipsized(list, label, status,
                                     MPX_COLOR_TEXT_PRIMARY_RGBA8, ts.caption,
                                     MPX_ALIGN_LEFT, 4u);
  if (st != MPX_OK) {
    return st;
  }

  int16_t x = 0;
  st = render_brand_mark(app, list, (int16_t)(safe.x + nav.inset), y, h, false,
                         4u, &x);
  if (st != MPX_OK) {
    return st;
  }
  MpxRect divider = {x, y, ts.body, h};
  st = mpx_draw_glyph_run(list, divider, "·", MPX_COLOR_TEXT_SECONDARY_RGBA8,
                          ts.body, MPX_ALIGN_CENTER, 4u);
  if (st != MPX_OK) {
    return st;
  }
  x = (int16_t)(x + divider.w + gap);
  MpxRect text = {x, y, (int16_t)(pill.x - gap - x), h};
  return mpx_draw_glyph_run_ellipsized(list, text, title,
                                       MPX_COLOR_TEXT_PRIMARY_RGBA8, ts.body,
                                       MPX_ALIGN_LEFT, 4u);
}

static MpxStatus room_controls(const MpxApp *app, MpxDrawList *list, int16_t y,
                               int16_t h) {
  const MpxRect safe = list->layout.safe_rect;
  const MpxTypeScale ts = type_scale_for_tier(app->tier);
  const char *labels[] = {app->sync.paused ? "▶ Play" : "Pause", "Leave Room"};
  const MpxRoomFocusZone zones[] = {MPX_ROOM_FOCUS_SYNC_PLAY,
                                    MPX_ROOM_FOCUS_LEAVE};
  const int16_t gap = (int16_t)(2 * FOCUS_RING_OUTSET + ts.body / 2);
  int16_t widths[2];
  for (size_t i = 0; i < 2; ++i) {
    widths[i] =
        (int16_t)(mpx_measure_text_px(app->tier, labels[i], ts.body) + h);
  }
  int16_t x = (int16_t)(safe.x + (safe.w - widths[0] - widths[1] - gap) / 2);
  for (size_t i = 0; i < 2; ++i) {
    const bool focused = app->room_zone == zones[i];
    MpxRect btn = {x, y, widths[i], h};
    MpxStatus st = draw_pill_button(list, btn, labels[i], ts.body, focused, 3u);
    if (st != MPX_OK) {
      return st;
    }
    x = (int16_t)(x + widths[i] + gap);
  }
  return MPX_OK;
}

static MpxStatus room_transport(const MpxApp *app, MpxDrawList *list,
                                const RoomPresence *room, uint32_t duration) {
  const MpxRect safe = list->layout.safe_rect;
  const MpxTypeScale ts = type_scale_for_tier(app->tier);
  const int16_t button_h = even_i16(ts.body * 5 / 2);
  const int16_t button_y =
      even_i16(safe.y + safe.h - FOCUS_RING_OUTSET - button_h);
  const int16_t row_h = even_i16(ts.caption * 2);
  const int16_t row_y =
      even_i16(button_y - FOCUS_RING_OUTSET - ts.caption / 2 - row_h);
  const int16_t bar_h = scrubber_height(app->tier);
  const int16_t inset = nav_metrics(&list->layout).inset;
  const int16_t inner_w = (int16_t)(safe.w - 2 * inset);
  MpxRect track = {(int16_t)(safe.x + inset), (int16_t)(row_y - bar_h), inner_w,
                   bar_h};
  uint64_t pos =
      app->player_in_room ? app->player_pos_ms : app->sync.position_ms;
  if (duration > 0u) {
    if (pos > duration) {
      pos = duration;
    }
    MpxStatus st = mpx_draw_round_rect(list, track, MPX_COLOR_ACCENT_GLOW_RGBA8,
                                       0u, 0u, (uint16_t)(bar_h / 2), 2u, 2u);
    if (st != MPX_OK) {
      return st;
    }
    track.w = (int16_t)(pos * (uint64_t)track.w / duration);
    if (track.w >= bar_h) {
      st = mpx_draw_round_rect(list, track, MPX_COLOR_TEXT_PRIMARY_RGBA8, 0u,
                               0u, (uint16_t)(bar_h / 2), 2u, 3u);
      if (st != MPX_OK) {
        return st;
      }
    }
  }

  char elapsed[32], total[32];
  format_clock(pos, elapsed, sizeof(elapsed));
  MpxRect row = {(int16_t)(safe.x + inset), row_y, inner_w, row_h};
  MpxStatus st =
      mpx_draw_glyph_run(list, row, elapsed, MPX_COLOR_TEXT_PRIMARY_RGBA8,
                         ts.caption, MPX_ALIGN_LEFT, 3u);
  if (st != MPX_OK) {
    return st;
  }
  if (duration > 0u) {
    format_clock(duration, total, sizeof(total));
    st = mpx_draw_glyph_run(list, row, total, MPX_COLOR_TEXT_PRIMARY_RGBA8,
                            ts.caption, MPX_ALIGN_RIGHT, 3u);
    if (st != MPX_OK) {
      return st;
    }
  }
  const char *state = app->sync.paused ? "Paused" : "Playing";
  char summary[64];
  if (room->present && !room->waiting) {
    snprintf(summary, sizeof(summary), "%s · Everyone is ready", state);
    st = mpx_draw_glyph_run(list, row, summary, MPX_COLOR_TEXT_PRIMARY_RGBA8,
                            ts.caption, MPX_ALIGN_CENTER, 3u);
  } else {
    if (room->waiting) {
      snprintf(summary, sizeof(summary), "%s · Waiting for %u viewer%s", state,
               room->waiting, room->waiting == 1 ? "" : "s");
    } else {
      snprintf(summary, sizeof(summary), "%s · Waiting for viewers", state);
    }
    st = draw_waiting_label(app, list, row, summary,
                            MPX_COLOR_TEXT_PRIMARY_RGBA8, ts.caption, 3u);
  }
  if (st != MPX_OK) {
    return st;
  }
  return room_controls(app, list, button_y, button_h);
}

static MpxStatus render_room(MpxApp *app, MpxDrawList *list) {
  const MpxRect vp = list->layout.viewport;
  MpxStatus st = mpx_draw_video_plane_full_bleed(
      list, 0u, MPX_HERO_BACKDROP_ASPECT_W, MPX_HERO_BACKDROP_ASPECT_H,
      MPX_COLOR_CANVAS_RGBA8, 0u);
  if (st != MPX_OK) {
    return st;
  }
  const MpxColor clear = mpx_with_alpha(MPX_COLOR_CANVAS_RGBA8, 0u);
  const MpxColor shade = video_shade();
  const int16_t top = even_i16(vp.h * 22 / 100);
  const int16_t bottom = even_i16(vp.h * 28 / 100);
  const int16_t top_edge = even_i16(top / 2);
  const int16_t fade = even_i16(bottom / 3);
  st = video_scrim(list, 0, top_edge, MPX_COLOR_CANVAS_RGBA8, shade);
  if (st != MPX_OK) {
    return st;
  }
  st = video_scrim(list, top_edge, (int16_t)(top - top_edge), shade, clear);
  if (st != MPX_OK) {
    return st;
  }
  st = video_scrim(list, (int16_t)(vp.h - bottom), fade, clear, shade);
  if (st != MPX_OK) {
    return st;
  }
  st = video_scrim(list, (int16_t)(vp.h - bottom + fade),
                  (int16_t)(bottom - fade), shade, MPX_COLOR_CANVAS_RGBA8);
  if (st != MPX_OK) {
    return st;
  }
  const MpxCatalogShelf *shelf = app->player_shelf < MPX_APP_SHELF_COUNT
                                     ? &app->shelves[app->player_shelf]
                                     : NULL;
  const MpxCatalogItem *item = shelf && app->player_col < shelf->item_count
                                   ? &shelf->items[app->player_col]
                                   : NULL;
  const RoomPresence room = room_presence(app);
  st = room_header(app, list, &room, item ? item->title : "No Media Selected");
  if (st != MPX_OK) {
    return st;
  }
  return room_transport(app, list, &room, item ? item->duration_ms : 0u);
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
