#include "mpx_ui.h"

#include <stdio.h>
#include <string.h>

/* The player. Controls stay hidden until a button is pressed, then leave on
 * their own. Inside a room every change goes through SyncPlay. */

enum {
  HUD_MS = 5000,
  SKIP_BACK_MS = 10000,
  SKIP_AHEAD_MS = 30000,
  STEP_MS = 10000,
  SCRUB_PAUSE_MS = 450,
  /* Less than this on one side of a channel is nowhere to skip to. */
  LEAST_LIVE_SKIP_MS = 3000
};

static const MpxMarker *active_marker(const MpxApp *app) {
  if (app->scrubbing)
    return NULL;
  for (size_t i = 0u; i < app->marker_count; ++i) {
    const MpxMarker *m = &app->markers[i];
    if (m->start_ms <= app->player_pos_ms && app->player_pos_ms < m->end_ms &&
        (app->player_dur_ms == 0u || m->end_ms <= app->player_dur_ms))
      return m;
  }
  return NULL;
}

/* The episode after this one, once its season has loaded. */
const MpxCatalogItem *mpx_player_next(const MpxApp *app) {
  const MpxShelf *shelf = &app->episodes;
  for (uint32_t i = 0u; i < shelf->list.total; ++i) {
    const MpxCatalogItem *item = mpx_list_at(&shelf->list, shelf->items, i);
    if (item == NULL || strcmp(item->rating_key, app->playing.rating_key))
      continue;
    do
      item = mpx_list_at(&shelf->list, shelf->items, ++i);
    while (item != NULL && item->type == MPX_ITEM_UNKNOWN);
    return item;
  }
  return NULL;
}

/* Credits of an episode offer the next one instead of the end. */
static const MpxCatalogItem *up_next(const MpxApp *app) {
  const MpxMarker *marker = active_marker(app);
  return marker != NULL && marker->type == MPX_MARKER_CREDITS && !app->in_room
             ? mpx_player_next(app)
             : NULL;
}

static void seek_to(MpxApp *app, uint64_t to_ms) {
  if (app->player_dur_ms > 0u && to_ms > app->player_dur_ms)
    to_ms = app->player_dur_ms;
  app->player_pos_ms = to_ms;
  app->player_seek = true;
  app->scrubbing = false;
  if (!app->player_in_room)
    return;
  MpxSyncEvent evt = {.kind = MPX_SYNC_EVT_LOCAL_SEEK,
                      .now_ms = app->now_ms,
                      .position_ms = to_ms};
  (void)mpx_sync_apply(&app->sync, &evt);
}

static void toggle(MpxApp *app) {
  app->player_paused = !app->player_paused;
  if (!app->player_in_room)
    return;
  MpxSyncEvent evt = {.kind = app->player_paused ? MPX_SYNC_EVT_LOCAL_PAUSE
                                                 : MPX_SYNC_EVT_LOCAL_PLAY,
                      .now_ms = app->now_ms,
                      .position_ms = app->player_pos_ms};
  (void)mpx_sync_apply(&app->sync, &evt);
}

/* Moves what the bar shows. Playback follows once it has rested. */
static void skip(MpxApp *app, int64_t by_ms) {
  const uint64_t from = app->scrubbing ? app->scrub_ms : app->player_pos_ms;
  const bool live = app->player_kind == MPX_MEDIA_LIVE_TV;
  /* A channel goes back as far as the server keeps it, and forward to as near
   * live as it has been playing. */
  const uint64_t first = live ? app->live_oldest_ms : 0u;
  const uint64_t last = live                       ? app->live_edge_ms
                        : app->player_dur_ms > 0u ? app->player_dur_ms
                                                   : UINT64_MAX;
  uint64_t to;
  if (by_ms < 0) {
    if (live && !app->scrubbing && from < first + LEAST_LIVE_SKIP_MS)
      return;
    const uint64_t by = (uint64_t)-by_ms;
    to = from > by && from - by > first ? from - by : first;
  } else {
    if (live && !app->scrubbing && last < from + LEAST_LIVE_SKIP_MS)
      return;
    const uint64_t by = (uint64_t)by_ms;
    to = last > by && from < last - by ? from + by : last;
    if (to < from)
      to = from;
  }
  app->scrubbing = true;
  app->scrub_ms = to;
  app->scrub_due_ms = app->now_ms + SCRUB_PAUSE_MS;
}

static bool one_pair_of_shoulders(MpxPad pad) {
  return pad == MPX_PAD_GAMECUBE || pad == MPX_PAD_DREAMCAST ||
         pad == MPX_PAD_WII || pad == MPX_PAD_WII_SIDEWAYS;
}

/* The triggers held down. With one pair of shoulders, a press skips and
 * holding it goes on from there as the trigger would. */
static uint32_t held_triggers(MpxApp *app, uint64_t delta_ms) {
  enum { HOLD_MS = 400 };
  const uint32_t shoulders = app->held & (MPX_BTN_L1 | MPX_BTN_R1);
  app->shoulder_ms = shoulders != 0u ? app->shoulder_ms + delta_ms : 0u;
  uint32_t held = app->held & (MPX_BTN_L2 | MPX_BTN_R2);
  if (one_pair_of_shoulders(app->pad) && app->shoulder_ms >= HOLD_MS)
    held |= ((shoulders & MPX_BTN_L1) != 0u ? MPX_BTN_L2 : 0u) |
            ((shoulders & MPX_BTN_R1) != 0u ? MPX_BTN_R2 : 0u);
  return held;
}

/* A held trigger runs through the title, faster the longer it is held: a two
 * hour film takes about half a minute from end to end. */
static void tick_triggers(MpxApp *app, uint64_t delta_ms) {
  enum { SLOW_MS = 800, MIDDLE_MS = 2500, FRAME_MS = 100 };
  const uint32_t held = held_triggers(app, delta_ms);
  if (held == 0u || held == (MPX_BTN_L2 | MPX_BTN_R2) || app->panel_depth > 0u) {
    app->trigger_ms = 0u;
    return;
  }
  const uint64_t step = delta_ms > FRAME_MS ? FRAME_MS : delta_ms;
  const uint64_t most = app->player_dur_ms / 30000u;
  const uint64_t speed = app->trigger_ms < SLOW_MS     ? 15u
                         : app->trigger_ms < MIDDLE_MS ? 45u
                         : most > 90u                  ? most
                                                       : 90u;
  app->trigger_ms += step;
  if (app->hud == MPX_HUD_HIDDEN)
    app->hud = MPX_HUD_BAR;
  app->hud_until_ms = app->now_ms + HUD_MS;
  const int64_t by = (int64_t)(step * speed);
  skip(app, held == MPX_BTN_L2 ? -by : by);
}

static bool has_settings(const MpxApp *app) {
  return app->player_kind != MPX_MEDIA_LIVE_TV;
}

void mpx_page_player_scrub(MpxApp *app, uint32_t at, uint32_t of) {
  if (app->player_kind == MPX_MEDIA_LIVE_TV || of == 0u || at > of)
    return;
  app->scrubbing = true;
  app->scrub_ms = app->player_dur_ms * at / of;
  app->scrub_due_ms = app->now_ms + SCRUB_PAUSE_MS;
  app->hud = MPX_HUD_BAR;
  app->hud_until_ms = app->now_ms + HUD_MS;
}

/* A tap on row hud of the controls, or on what is not a control at all, which
 * shows or hides them. */
static void touch_hud(MpxUi *ui, MpxRect r, MpxHud hud, int col,
                      uint32_t press) {
  mpx_ui_touch(ui, (MpxTouchTarget){.rect = r,
                                    .kind = MPX_TOUCH_HUD,
                                    .press = press,
                                    .row = -1,
                                    .col = (int16_t)col,
                                    .index = (uint32_t)hud,
                                    .time_s = HUD_MS / 1000});
}

void mpx_page_player_tick(MpxApp *app, uint32_t pressed, uint64_t delta_ms) {
  if (app->is_demo_mode && !app->player_paused) {
    /* Nothing plays offline, so the clock runs by itself. */
    app->player_pos_ms += delta_ms;
    if (app->player_dur_ms > 0u && app->player_pos_ms > app->player_dur_ms)
      app->player_pos_ms = app->player_dur_ms;
  }
  tick_triggers(app, delta_ms);
  if (app->scrubbing && app->now_ms >= app->scrub_due_ms)
    seek_to(app, app->scrub_ms);
  const bool visible = app->hud != MPX_HUD_HIDDEN;
  const MpxMarker *marker = active_marker(app);
  /* Skip has focus whenever no control does. */
  const bool skips = marker != NULL && app->hud <= MPX_HUD_BAR;
  if (app->player_waiting)
    app->hud_until_ms = app->now_ms + HUD_MS;
  if (pressed == 0u) {
    if (visible && !app->player_paused && !app->scrubbing &&
        app->panel_depth == 0u && app->now_ms >= app->hud_until_ms)
      app->hud = MPX_HUD_HIDDEN;
    return;
  }
  app->hud_until_ms = app->now_ms + HUD_MS;
  if ((pressed & MPX_BTN_BACK) != 0u) {
    if (app->hud >= MPX_HUD_BUTTONS)
      app->hud = MPX_HUD_BAR;
    else if (app->scrubbing)
      app->scrubbing = false;
    else if (visible && !app->player_paused && !app->player_waiting &&
             app->hud == MPX_HUD_BAR)
      app->hud = MPX_HUD_HIDDEN;
    else
      mpx_app_stop_player(app);
    return;
  }
  if ((pressed & MPX_BTN_PLAY_PAUSE) != 0u) {
    toggle(app);
    if (!visible)
      app->hud = MPX_HUD_BAR;
    return;
  }
  if ((pressed & MPX_BTN_MENU) != 0u) {
    if (has_settings(app))
      mpx_panel_open(app, MPX_PANEL_PLAYER);
    return;
  }
  if ((pressed & (MPX_BTN_L1 | MPX_BTN_R1)) != 0u) {
    if (!visible)
      app->hud = MPX_HUD_BAR;
    skip(app, (pressed & MPX_BTN_L1) != 0u ? -SKIP_BACK_MS : SKIP_AHEAD_MS);
    return;
  }
  if ((pressed & MPX_BTN_ACCEPT) != 0u && skips) {
    const MpxCatalogItem *next = up_next(app);
    if (next != NULL) {
      const MpxCatalogItem item = *next;
      mpx_app_play(app, &item, UINT32_MAX);
    } else {
      seek_to(app, marker->end_ms);
    }
    return;
  }
  if (!visible) {
    app->hud = MPX_HUD_BAR;
    /* The first press only shows the controls, except the ones that act. */
    if ((pressed & (MPX_BTN_LEFT | MPX_BTN_RIGHT | MPX_BTN_ACCEPT)) == 0u)
      return;
  }
  switch (app->hud) {
  case MPX_HUD_BUTTONS:
    if ((pressed & MPX_BTN_LEFT) != 0u)
      app->col = 0u;
    else if ((pressed & MPX_BTN_RIGHT) != 0u)
      app->col = 1u;
    else if ((pressed & MPX_BTN_DOWN) != 0u)
      app->hud = MPX_HUD_BAR;
    else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
      mpx_panel_open(app, MPX_PANEL_PLAYER);
      if (app->col == 0u)
        mpx_panel_open(app, MPX_PANEL_SUBTITLES);
    }
    break;
  case MPX_HUD_EPISODES:
    if ((pressed & MPX_BTN_UP) != 0u)
      app->hud = MPX_HUD_BAR;
    else if ((pressed & (MPX_BTN_LEFT | MPX_BTN_RIGHT)) != 0u)
      (void)mpx_nav_move_shelf(app, &app->episodes.list, pressed);
    else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
      const MpxCatalogItem *item = mpx_list_at(
          &app->episodes.list, app->episodes.items, app->episodes.list.focus);
      if (item != NULL && item->type != MPX_ITEM_UNKNOWN &&
          strcmp(item->rating_key, app->playing.rating_key)) {
        const MpxCatalogItem picked = *item;
        mpx_app_play(app, &picked, UINT32_MAX);
      }
    }
    break;
  case MPX_HUD_BAR:
  default:
    if ((pressed & MPX_BTN_LEFT) != 0u)
      skip(app, -STEP_MS);
    else if ((pressed & MPX_BTN_RIGHT) != 0u)
      skip(app, STEP_MS);
    else if ((pressed & MPX_BTN_UP) != 0u && has_settings(app)) {
      app->hud = MPX_HUD_BUTTONS;
      app->col = 1u;
    } else if ((pressed & MPX_BTN_DOWN) != 0u && !app->in_room &&
               app->episodes.list.load == MPX_LOAD_READY &&
               app->episodes.list.total > 1u)
      app->hud = MPX_HUD_EPISODES;
    else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
      if (app->scrubbing)
        seek_to(app, app->scrub_ms);
      else
        toggle(app);
    }
    break;
  }
}

static MpxColor shade(uint8_t alpha) {
  return mpx_ui_alpha(MPX_COLOR_CANVAS_RGBA8, alpha);
}

/* Sync state and people, top right. Returns its left edge. */
static int16_t render_chip(MpxUi *ui) {
  const MpxApp *app = ui->app;
  const MpxPresence room = mpx_room_presence(app);
  const bool synced = room.present > 0u && room.waiting == 0u && app->sync_ok;
  char text[96];
  if (!app->room_linked)
    mpx_copy_text(text, sizeof(text), "Reconnecting");
  else if (room.waiting == 1u && room.slow != NULL)
    snprintf(text, sizeof(text), "Waiting for %s", room.slow->display_name);
  else if (room.waiting > 1u)
    snprintf(text, sizeof(text), "Waiting for %u people", room.waiting);
  else
    snprintf(text, sizeof(text), "%u watching \xC2\xB7 %s", room.present,
             synced ? "In sync" : "Syncing");
  const int16_t h = ui->tab_h, pad = (int16_t)(h / 3);
  const int16_t dot = (int16_t)((h / 4) & ~1);
  int16_t w = (int16_t)(mpx_ui_width(ui, text, ui->font.caption) + 2 * pad +
                        dot + pad / 2);
  if (w > ui->safe.w / 2)
    w = (int16_t)(ui->safe.w / 2);
  MpxRect r = {(int16_t)(ui->safe.x + ui->safe.w - w), ui->top, w, h};
  mpx_ui_fill(ui, r, mpx_ui_surface(ui, MPX_COLOR_SURFACE1_RGBA8, 0xE0u),
              (int16_t)(h / 2));
  mpx_ui_fill(ui,
              (MpxRect){(int16_t)(r.x + pad), (int16_t)((r.y + (h - dot) / 2) & ~1),
                        dot, dot},
              synced ? MPX_COLOR_SYNC_ACTIVE_RGBA8 : MPX_COLOR_WARNING_RGBA8,
              (int16_t)(dot / 2));
  const int16_t x = (int16_t)(r.x + pad + dot + pad / 2);
  mpx_ui_text(ui, (MpxRect){x, r.y, (int16_t)(r.x + w - pad - x), h}, text,
              MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.caption, MPX_ALIGN_LEFT);
  return r.x;
}

static const char *skip_label(const MpxMarker *marker) {
  return marker->type == MPX_MARKER_INTRO ? "Skip Intro" : "Skip Credits";
}

static void render_skip(MpxUi *ui, int16_t bottom, bool focused) {
  const MpxMarker *marker = active_marker(ui->app);
  if (marker == NULL)
    return;
  const MpxCatalogItem *next = up_next(ui->app);
  char label[MPX_APP_TITLE_MAX + 16];
  if (next != NULL)
    snprintf(label, sizeof(label), "Up Next: %s", next->title);
  else
    mpx_copy_text(label, sizeof(label), skip_label(marker));
  int16_t w = (int16_t)(mpx_ui_width(ui, label, ui->font.body) +
                        2 * ((ui->action * 2 / 5) & ~1));
  if (w > ui->safe.w)
    return;
  const MpxRect r = {(int16_t)(ui->safe.x + ui->safe.w - w),
                     (int16_t)((bottom - ui->action) & ~1), w, ui->action};
  touch_hud(ui, r, ui->app->hud == MPX_HUD_HIDDEN ? MPX_HUD_HIDDEN : MPX_HUD_BAR,
            -1, MPX_BTN_ACCEPT);
  (void)mpx_ui_button(ui, r.x, r.y, r.h, NULL, label, focused, false);
}

void mpx_page_player_render(MpxUi *ui) {
  static const MpxHint hints[] = {{MPX_HINT_CONFIRM, "Pause"},
                                  {MPX_HINT_SHOULDERS, "Skip"},
                                  {MPX_HINT_MENU, "Settings"},
                                  {MPX_HINT_BACK, "Back"}};
  MpxApp *app = ui->app;
  ui->layer = 0u;
  if (ui->status == MPX_OK)
    ui->status = mpx_draw_video_plane_full_bleed(
        ui->list, 0u, MPX_HERO_BACKDROP_ASPECT_W, MPX_HERO_BACKDROP_ASPECT_H,
        MPX_COLOR_CANVAS_RGBA8, 0u);
  ui->layer = 1u;
  const int16_t line = mpx_ui_line(ui->font.body);
  const bool shown = app->hud != MPX_HUD_HIDDEN;
  touch_hud(ui, ui->vp, shown ? MPX_HUD_HIDDEN : MPX_HUD_BAR, -1, 0u);
  const bool live = app->player_kind == MPX_MEDIA_LIVE_TV;
  /* The bar sits above the hints; an episode row pushes it up. */
  int16_t bar_y = (int16_t)((ui->hint_y - mpx_ui_px(ui, 36) - line) & ~1);
  if (app->hud == MPX_HUD_EPISODES)
    bar_y = (int16_t)((ui->shelf_y - mpx_ui_px(ui, 24) - line) & ~1);
  if (app->player_waiting || app->player_late) {
    const int16_t size = mpx_ui_px(ui, 96);
    mpx_ui_spinner(ui,
                   (MpxRect){(int16_t)((ui->vp.w - size) / 2),
                             (int16_t)(((ui->vp.h - size) / 2) & ~1), size,
                             size},
                   MPX_COLOR_TEXT_PRIMARY_RGBA8);
  }
  if (!shown) {
    if (app->in_room)
      (void)render_chip(ui);
    render_skip(ui, (int16_t)(ui->safe.y + ui->safe.h), true);
    return;
  }

  /* Shade enough behind the text for a white picture, clear in the middle. */
  const int16_t top_h = (int16_t)((ui->vp.h / 4) & ~1);
  mpx_ui_fade(ui, (MpxRect){0, 0, ui->vp.w, top_h}, shade(0xE0u), shade(0xE0u),
              shade(0u), shade(0u));
  const int16_t solid = (int16_t)((bar_y - ui->action - 12) & ~1);
  const int16_t fade = (int16_t)((ui->vp.h / 8) & ~1);
  mpx_ui_fade(ui, (MpxRect){0, (int16_t)(solid - fade), ui->vp.w, fade},
              shade(0u), shade(0u), shade(0xD8u), shade(0xD8u));
  mpx_ui_fade(ui, (MpxRect){0, solid, ui->vp.w, (int16_t)(ui->vp.h - solid)},
              shade(0xD8u), shade(0xD8u), shade(0xF4u), shade(0xF4u));

  int16_t right = (int16_t)(ui->safe.x + ui->safe.w);
  if (app->in_room)
    right = render_chip(ui);
  const MpxCatalogItem *item = &app->playing;
  const bool episode = item->show_title[0] != '\0';
  /* The guide's own times decide what a channel has on. */
  const MpxProgram *on_air = live ? mpx_guide_on_air(app) : NULL;
  const int16_t head = mpx_ui_line(ui->font.title);
  const int16_t left = ui->x;
  mpx_ui_text(ui, (MpxRect){left, ui->top, (int16_t)(right - left - 16), head},
              on_air != NULL ? on_air->title
              : episode      ? item->show_title
                             : item->title,
              MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.title, MPX_ALIGN_LEFT);
  char facts[128] = "";
  if (episode) {
    char code[24] = "";
    if (item->season > 0u && item->episode > 0u)
      (void)mpx_format_episode_code(item->season, item->episode, code,
                                    sizeof(code));
    mpx_join_text(facts, sizeof(facts), code);
    mpx_join_text(facts, sizeof(facts), item->title);
  } else {
    mpx_join_text(facts, sizeof(facts), item->subtitle);
    if (on_air != NULL)
      mpx_join_text(facts, sizeof(facts), on_air->episode);
  }
  mpx_ui_text(ui,
              (MpxRect){left, (int16_t)((ui->top + head) & ~1),
                        (int16_t)(ui->safe.w - (left - ui->safe.x)), line},
              facts, MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.body,
              MPX_ALIGN_LEFT);

  /* Time, track, time left. */
  const uint64_t at = app->scrubbing ? app->scrub_ms : app->player_pos_ms;
  const bool on_bar = app->hud == MPX_HUD_BAR && active_marker(app) == NULL;
  char elapsed[24], remaining[24] = "";
  (void)mpx_format_clock(at, elapsed, sizeof(elapsed));
  if (app->player_dur_ms > 0u) {
    remaining[0] = '-';
    (void)mpx_format_clock(app->player_dur_ms > at ? app->player_dur_ms - at : 0u,
                           remaining + 1, sizeof(remaining) - 1u);
  }
  const int16_t mark = (int16_t)(ui->font.body + 2);
  int16_t x = left;
  mpx_ui_icon(ui, (MpxRect){x, bar_y, mark, line},
              app->player_paused ? MPX_ICON_PLAY : MPX_ICON_PAUSE,
              MPX_COLOR_TEXT_PRIMARY_RGBA8);
  /* The bar is thin; a line above and below it counts too. */
  const int16_t reach_y = (int16_t)(bar_y - line), reach_h = (int16_t)(3 * line);
  if (!live)
    touch_hud(ui, (MpxRect){(int16_t)(x - line), reach_y,
                            (int16_t)(mark + 2 * line), reach_h},
              MPX_HUD_BAR, -1, MPX_BTN_PLAY_PAUSE);
  x = (int16_t)(x + mark + 10);
  if (live) {
    /* Where the picture is, or would be once a skip lands. */
    uint64_t lag = mpx_app_live_lag_ms(app);
    if (app->scrubbing)
      lag = app->live_behind_ms + app->player_pos_ms > at
                ? app->live_behind_ms + app->player_pos_ms - at
                : 0u;
    char where[40] = "Live";
    if (lag > 0u) {
      (void)mpx_format_clock(lag, elapsed, sizeof(elapsed));
      snprintf(where, sizeof(where), "%s behind live", elapsed);
    }
    const int16_t live_w = mpx_ui_width(ui, where, ui->font.body);
    mpx_ui_text(ui, (MpxRect){x, bar_y, live_w, line}, where,
                lag > 0u ? MPX_COLOR_TEXT_PRIMARY_RGBA8 : MPX_COLOR_LIVE_RGBA8,
                ui->font.body, MPX_ALIGN_LEFT);
    /* A listing longer than a day fills a channel without a guide. */
    if (on_air != NULL && on_air->ends_s - on_air->begins_s <= 86400u) {
      const uint32_t now =
          mpx_app_unix_s(app) - (uint32_t)(mpx_app_live_lag_ms(app) / 1000u);
      remaining[0] = '-';
      (void)mpx_format_clock((uint64_t)(on_air->ends_s - now) * 1000u,
                             remaining + 1, sizeof(remaining) - 1u);
      const int16_t left_w = mpx_ui_width(ui, "-0:00:00", ui->font.body);
      const int16_t end = (int16_t)(ui->safe.x + ui->safe.w - left_w);
      mpx_ui_text(ui, (MpxRect){end, bar_y, left_w, line}, remaining,
                  MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.body, MPX_ALIGN_RIGHT);
      const int16_t track_x = (int16_t)(x + live_w + 14);
      mpx_ui_progress(ui,
                      (MpxRect){track_x, (int16_t)((bar_y + (line - 6) / 2) & ~1),
                                (int16_t)(end - 14 - track_x), 6},
                      now - on_air->begins_s, on_air->ends_s - on_air->begins_s);
    }
  } else {
    int16_t time_w = mpx_ui_width(ui, "0:00:00", ui->font.body);
    mpx_ui_text(ui, (MpxRect){x, bar_y, time_w, line}, elapsed,
                MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.body, MPX_ALIGN_LEFT);
    int16_t left_w = mpx_ui_width(ui, "-0:00:00", ui->font.body);
    int16_t end = (int16_t)(ui->safe.x + ui->safe.w - left_w);
    mpx_ui_text(ui, (MpxRect){end, bar_y, left_w, line}, remaining,
                MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.body, MPX_ALIGN_RIGHT);
    int16_t track_x = (int16_t)(x + time_w + 14);
    int16_t thick = ui->sd ? 6 : (int16_t)(on_bar ? 10 : 6);
    MpxRect track = {track_x, (int16_t)((bar_y + (line - thick) / 2) & ~1),
                     (int16_t)(end - 14 - track_x), thick};
    mpx_ui_touch(ui, (MpxTouchTarget){
                         .rect = {track.x, reach_y, track.w, reach_h},
                         .kind = MPX_TOUCH_SEEK,
                         .row = -1,
                         .col = -1});
    uint32_t total = app->player_dur_ms > 0u
                         ? (uint32_t)(app->player_dur_ms / 100u + 1u)
                         : 1u;
    mpx_ui_progress(ui, track, (uint32_t)(at / 100u), total);
    if (on_bar) {
      const int16_t knob = (int16_t)((line * 3 / 4) & ~1);
      uint64_t span = app->player_dur_ms > 0u ? app->player_dur_ms : 1u;
      uint64_t clamped = at > span ? span : at;
      int16_t knob_x =
          (int16_t)(track.x + (int64_t)(clamped * (uint64_t)track.w / span) -
                    knob / 2);
      mpx_ui_fill(ui,
                  (MpxRect){knob_x, (int16_t)((bar_y + (line - knob) / 2) & ~1),
                            knob, knob},
                  MPX_COLOR_ACCENT_RGBA8, (int16_t)(knob / 2));
    }
  }

  /* Subtitles and settings, above the right end. */
  const int16_t buttons_y = (int16_t)((bar_y - ui->action - 8) & ~1);
  int16_t buttons_x = (int16_t)(ui->safe.x + ui->safe.w);
  if (has_settings(app)) {
    static const char *const icons[] = {MPX_ICON_SUBTITLES, MPX_ICON_SETTINGS};
    for (int i = 1; i >= 0; --i) {
      buttons_x = (int16_t)(buttons_x - ui->action);
      touch_hud(ui, (MpxRect){buttons_x, buttons_y, ui->action, ui->action},
                MPX_HUD_BUTTONS, i, MPX_BTN_ACCEPT);
      (void)mpx_ui_button(ui, buttons_x, buttons_y, ui->action, icons[i], NULL,
                          app->hud == MPX_HUD_BUTTONS && app->col == i, false);
      buttons_x = (int16_t)(buttons_x - 12);
    }
  }
  render_skip(ui, (int16_t)(buttons_y - 12), app->hud == MPX_HUD_BAR);
  if (app->hud == MPX_HUD_EPISODES)
    mpx_ui_shelf(ui, &app->episodes.list, app->episodes.items, ui->x, ui->w,
                 ui->shelf_y, true);
  MpxHint shown_hints[4];
  memcpy(shown_hints, hints, sizeof(hints));
  if (active_marker(app) != NULL && app->hud == MPX_HUD_BAR)
    shown_hints[0].label = up_next(app) != NULL
                               ? "Play Next"
                               : skip_label(active_marker(app));
  else if (app->hud > MPX_HUD_BAR)
    shown_hints[0].label = "Select";
  else if (app->player_paused)
    shown_hints[0].label = "Play";
  /* A channel has no settings. A film has a button for them on screen, so that
   * is the hint to leave out when the others need the room. */
  const bool settings = !live && mpx_ui_hints_fit(ui, shown_hints, 4u);
  if (!settings)
    shown_hints[2] = shown_hints[3];
  mpx_ui_hints(ui, shown_hints, settings ? 4u : 3u);
}
