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
  if (app->in_room)
    return app->next.load == MPX_LOAD_READY ? &app->next.item : NULL;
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
  return marker != NULL && marker->type == MPX_MARKER_CREDITS
             ? mpx_player_next(app)
             : NULL;
}

/* Seconds until the next episode starts by itself, or 0 when none is about to. */
static uint32_t up_next_in(const MpxApp *app) {
  enum { COUNT_MS = 5000 };
  if (app->settings.play_one || app->stay || app->next.opening || app->scrubbing ||
      app->player_failed != MPX_FAILURE_NONE ||
      app->player_kind == MPX_MEDIA_LIVE_TV ||
      app->player_pos_ms < COUNT_MS || app->player_pos_ms >= app->player_dur_ms ||
      app->player_dur_ms - app->player_pos_ms > COUNT_MS ||
      mpx_player_next(app) == NULL)
    return 0u;
  return (uint32_t)((app->player_dur_ms - app->player_pos_ms + 999u) / 1000u);
}

bool mpx_app_is_offered_next(const MpxApp *app) {
  return app->in_room && app->screen == MPX_SCREEN_PLAYER &&
         !app->settings.play_one && !app->stay &&
         (app->next.ended || up_next(app) != NULL || up_next_in(app) > 0u);
}

/* A room's clock runs on while a player waits for data. One that never got to
 * the end is taken along a while after it. */
void mpx_player_follow_room(MpxApp *app) {
  enum { STUCK_MS = 3000 };
  uint64_t back;
  /* It has only run out by the clock. Somebody takes it back. */
  if (mpx_standstill_back(&app->standstill, app->now_ms, &back))
    return;
  if (!app->in_room || app->sync.paused || app->next.opening ||
      app->next.ended || app->settings.play_one || app->stay ||
      app->player_dur_ms == 0u || mpx_player_next(app) == NULL ||
      mpx_sync_projected_position_ms(&app->sync, app->now_ms) <=
          app->player_dur_ms + STUCK_MS)
    return;
  app->next.ended = true;
  mpx_app_go_on(app, false);
}

/* On to the next episode, with the others when there are any. */
static void play_next(MpxApp *app, const MpxCatalogItem *next) {
  const MpxCatalogItem item = *next;
  if (app->in_room)
    mpx_app_go_on(app, true);
  else
    mpx_app_play_on(app, &item);
}

/* Down leads to the chapters, or without any to the season. */
static bool has_chapters(const MpxApp *app) { return app->chapter_count > 1u; }

static bool has_episodes(const MpxApp *app) {
  return !app->in_room && app->episodes.list.load == MPX_LOAD_READY &&
         app->episodes.list.total > 1u;
}

/* Fills the row with the chapters around the focused one. */
static void fill_chapters(MpxApp *app) {
  MpxShelf *row = &app->chapter_row;
  const uint32_t at = row->list.focus, ahead = MPX_APP_SHELF_ITEMS / 2u;
  for (uint32_t i = at > ahead ? at - ahead + 1u : 0u;
       i < app->chapter_count && i <= at + ahead; ++i) {
    if (mpx_list_at(&row->list, row->items, i) != NULL)
      continue;
    const MpxChapter *chapter = &app->chapters[i];
    char when[16];
    (void)mpx_format_clock(chapter->start_ms, when, sizeof(when));
    MpxCatalogItem item = {.type = MPX_ITEM_EPISODE, .kind = app->player_kind};
    /* SD and 720p have one line under a tile. */
    if (app->tier == MPX_TIER_3 || app->tier == MPX_TIER_4)
      snprintf(item.title, sizeof(item.title), "%s \xC2\xB7 %s", when,
               chapter->title);
    else {
      mpx_copy_text(item.title, sizeof(item.title), chapter->title);
      mpx_copy_text(item.subtitle, sizeof(item.subtitle), when);
    }
    mpx_copy_text(item.thumb, sizeof(item.thumb), chapter->thumb);
    mpx_list_put(&row->list, row->items, i, &item);
  }
}

uint32_t mpx_player_chapter(const MpxApp *app, uint64_t at_ms) {
  uint32_t i = 0u;
  while (i + 1u < app->chapter_count && app->chapters[i + 1u].start_ms <= at_ms)
    ++i;
  return i;
}

static void open_chapters(MpxApp *app) {
  MpxShelf *row = &app->chapter_row;
  const uint64_t now = app->scrubbing ? app->scrub_ms : app->player_pos_ms;
  mpx_list_init(&row->list, row->items, MPX_APP_SHELF_ITEMS, MPX_APP_SHELF_PAGE,
                MPX_SHAPE_STILL, "Chapters");
  row->list.total = (uint32_t)app->chapter_count;
  row->list.load = MPX_LOAD_READY;
  row->list.focus = mpx_player_chapter(app, now);
  mpx_nav_scroll_shelf(app, &row->list);
  row->list.scroll_from = row->list.scroll_to;
  fill_chapters(app);
  app->hud = MPX_HUD_CHAPTERS;
}

typedef enum WayOn { WAY_RETRY, WAY_LOWER, WAY_ROOM } WayOn;

/* What can be done once playback has stopped. */
static size_t ways_on(const MpxApp *app, WayOn out[3]) {
  size_t n = 0u;
  out[n++] = WAY_RETRY;
  if (app->player_kind != MPX_MEDIA_LIVE_TV &&
      app->quality + 1u < app->quality_count)
    out[n++] = WAY_LOWER;
  if (app->in_room)
    out[n++] = WAY_ROOM;
  return n;
}

static void tick_failed(MpxApp *app, uint32_t pressed) {
  WayOn ways[3];
  const size_t n = ways_on(app, ways);
  if ((pressed & MPX_BTN_BACK) != 0u) {
    mpx_app_stop_player(app);
  } else if ((pressed & MPX_BTN_LEFT) != 0u) {
    if (app->prompt_col > 0u)
      --app->prompt_col;
  } else if ((pressed & MPX_BTN_RIGHT) != 0u) {
    if (app->prompt_col + 1u < n)
      ++app->prompt_col;
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    const WayOn way = ways[app->prompt_col < n ? app->prompt_col : 0u];
    if (way == WAY_ROOM) {
      mpx_app_stop_player(app);
      return;
    }
    if (way == WAY_LOWER)
      ++app->quality;
    mpx_app_retry_player(app);
  }
}

/* True when the card took the press. Its buttons have focus while no control is
 * shown; over the controls, confirm still means Play Now. */
static bool tick_up_next(MpxApp *app, uint32_t pressed) {
  const bool hidden = app->hud == MPX_HUD_HIDDEN;
  if (hidden && (pressed & (MPX_BTN_LEFT | MPX_BTN_RIGHT)) != 0u) {
    app->prompt_col = (pressed & MPX_BTN_RIGHT) != 0u;
  } else if (hidden && (pressed & MPX_BTN_BACK) != 0u) {
    app->stay = true;
  } else if (app->hud <= MPX_HUD_BAR && (pressed & MPX_BTN_ACCEPT) != 0u) {
    if (app->prompt_col == 1u) {
      app->stay = true;
      return true;
    }
    play_next(app, mpx_player_next(app));
  } else {
    return false;
  }
  return true;
}

static void seek_to(MpxApp *app, uint64_t to_ms) {
  /* A server has nothing to stream from the very end, and calls that an error.
   * From just before it, the title ends as it always does. */
  enum { LAST_MS = 2000 };
  if (app->player_kind != MPX_MEDIA_LIVE_TV && app->player_dur_ms > LAST_MS &&
      to_ms > app->player_dur_ms - LAST_MS)
    to_ms = app->player_dur_ms - LAST_MS;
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
  /* In music the shoulders change the track. Its bar has the arrows. */
  const uint32_t arrows = app->held & (MPX_BTN_LEFT | MPX_BTN_RIGHT);
  if (app->screen == MPX_SCREEN_MUSIC && app->row == 0u && arrows != 0u) {
    app->shoulder_ms += delta_ms;
    return app->shoulder_ms < HOLD_MS               ? 0u
           : arrows == MPX_BTN_LEFT                 ? MPX_BTN_L2
           : arrows == MPX_BTN_RIGHT                ? MPX_BTN_R2
                                                    : 0u;
  }
  app->shoulder_ms = shoulders != 0u ? app->shoulder_ms + delta_ms : 0u;
  uint32_t held = app->held & (MPX_BTN_L2 | MPX_BTN_R2);
  if (app->screen != MPX_SCREEN_MUSIC && one_pair_of_shoulders(app->pad) &&
      app->shoulder_ms >= HOLD_MS)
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

void mpx_player_seek(MpxApp *app, uint64_t to_ms) { seek_to(app, to_ms); }

void mpx_player_skip(MpxApp *app, bool ahead) {
  skip(app, ahead ? STEP_MS : -STEP_MS);
}

void mpx_player_scrubs(MpxApp *app, uint64_t delta_ms) {
  tick_triggers(app, delta_ms);
  if (app->scrubbing && app->now_ms >= app->scrub_due_ms)
    seek_to(app, app->scrub_ms);
}

static bool has_settings(const MpxApp *app) {
  return app->player_kind != MPX_MEDIA_LIVE_TV;
}

typedef enum HudButton {
  HUD_SUBTITLES,
  HUD_PEOPLE, /* Who watches along, or a room of what plays. */
  HUD_SETTINGS
} HudButton;

static size_t hud_buttons(const MpxApp *app, HudButton out[3]) {
  size_t n = 0u;
  if (!has_settings(app))
    return n;
  out[n++] = HUD_SUBTITLES;
  if (app->in_room || app->playing.type == MPX_ITEM_MOVIE ||
      app->playing.type == MPX_ITEM_EPISODE)
    out[n++] = HUD_PEOPLE;
  out[n++] = HUD_SETTINGS;
  return n;
}

/* The lobby of what plays, as from its page, which Leave goes back to. Start goes
 * on from here. */
static void make_room(MpxApp *app) {
  const MpxCatalogItem item = app->playing;
  const uint64_t from = app->player_pos_ms;
  mpx_app_stop_player(app);
  mpx_app_open_room(app, &item, NULL);
  app->room_from_ms = from;
}

static void tick_buttons(MpxApp *app, uint32_t pressed) {
  HudButton buttons[3];
  const size_t n = hud_buttons(app, buttons);
  if (app->col >= n)
    app->col = (uint8_t)(n - 1u);
  if ((pressed & MPX_BTN_LEFT) != 0u) {
    if (app->col > 0u)
      --app->col;
  } else if ((pressed & MPX_BTN_RIGHT) != 0u) {
    if (app->col + 1u < n)
      ++app->col;
  } else if ((pressed & MPX_BTN_DOWN) != 0u) {
    app->hud = MPX_HUD_BAR;
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    const HudButton button = buttons[app->col];
    if (button == HUD_PEOPLE && !app->in_room) {
      make_room(app);
      return;
    }
    mpx_panel_open(app, button == HUD_PEOPLE ? MPX_PANEL_ROOM : MPX_PANEL_PLAYER);
    if (button == HUD_SUBTITLES)
      mpx_panel_open(app, MPX_PANEL_SUBTITLES);
  }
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
  if (app->next.ended) {
    /* Nothing plays while the next room opens. Back stays in this one. */
    if ((pressed & MPX_BTN_BACK) != 0u)
      mpx_app_stop_player(app);
    return;
  }
  if (app->player_failed != MPX_FAILURE_NONE) {
    tick_failed(app, pressed);
    return;
  }
  if (app->is_demo_mode && !app->player_paused) {
    /* Nothing plays offline, so the clock runs by itself. */
    app->player_pos_ms += delta_ms;
    if (app->player_dur_ms > 0u && app->player_pos_ms > app->player_dur_ms)
      app->player_pos_ms = app->player_dur_ms;
  }
  mpx_player_scrubs(app, delta_ms);
  const bool visible = app->hud != MPX_HUD_HIDDEN;
  if (up_next_in(app) == 0u)
    app->prompt_col = 0u;
  else if (pressed != 0u && tick_up_next(app, pressed))
    return;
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
    if (next != NULL && app->in_room) {
      mpx_app_go_on(app, true);
    } else if (next != NULL) {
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
    tick_buttons(app, pressed);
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
  case MPX_HUD_CHAPTERS:
    if ((pressed & MPX_BTN_UP) != 0u) {
      app->hud = MPX_HUD_BAR;
    } else if ((pressed & (MPX_BTN_LEFT | MPX_BTN_RIGHT)) != 0u) {
      (void)mpx_nav_move_shelf(app, &app->chapter_row.list, pressed);
      fill_chapters(app);
    } else if ((pressed & MPX_BTN_ACCEPT) != 0u &&
               app->chapter_row.list.focus < app->chapter_count) {
      seek_to(app, app->chapters[app->chapter_row.list.focus].start_ms);
      app->hud = MPX_HUD_BAR;
    }
    break;
  case MPX_HUD_BAR:
  default:
    if ((pressed & MPX_BTN_LEFT) != 0u)
      skip(app, -STEP_MS);
    else if ((pressed & MPX_BTN_RIGHT) != 0u)
      skip(app, STEP_MS);
    else if ((pressed & MPX_BTN_UP) != 0u && has_settings(app)) {
      HudButton buttons[3];
      app->hud = MPX_HUD_BUTTONS;
      app->col = (uint8_t)(hud_buttons(app, buttons) - 1u);
    } else if ((pressed & MPX_BTN_DOWN) != 0u && has_chapters(app))
      open_chapters(app);
    else if ((pressed & MPX_BTN_DOWN) != 0u && has_episodes(app))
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
  /* A picture that stands still is in sync with nothing, and it is not the others
   * whom this viewer waits for. */
  const bool stands = app->local_seat_index < app->seat_count &&
                      !app->seats[app->local_seat_index].ready;
  const bool synced =
      !stands && room.present > 0u && room.waiting == 0u && app->sync_ok;
  char text[96];
  const bool arriving = app->next.arriving && app->sync.paused;
  if (arriving)
    mpx_copy_text(text, sizeof(text), "Starts when the others are here");
  else if (!app->room_linked)
    mpx_copy_text(text, sizeof(text), "Reconnecting");
  else if (!stands && room.waiting == 1u && room.slow != NULL)
    snprintf(text, sizeof(text), "Waiting for %s", room.slow->display_name);
  else if (!stands && room.waiting > 1u)
    snprintf(text, sizeof(text), "Waiting for %u people", room.waiting);
  else
    mpx_copy_text(text, sizeof(text), synced ? "In sync" : "Syncing");
  /* Then how many are here. */
  char many[12] = "";
  if (!arriving && app->room_linked)
    snprintf(many, sizeof(many), "%u", room.present);
  const int16_t h = ui->tab_h, pad = (int16_t)(h / 3);
  const int16_t dot = (int16_t)((h / 3) & ~1), mark = ui->font.body;
  const int16_t count = many[0] != '\0'
                            ? (int16_t)(pad + mark + 6 +
                                        mpx_ui_width(ui, many, ui->font.caption))
                            : 0;
  int16_t w = (int16_t)(mpx_ui_width(ui, text, ui->font.caption) + 2 * pad +
                        dot + pad / 2 + count);
  if (w > ui->safe.w / 2 && !arriving)
    w = (int16_t)(ui->safe.w / 2);
  MpxRect r = {(int16_t)(ui->safe.x + ui->safe.w - w), ui->head_y, w, h};
  mpx_ui_fill(ui, r, mpx_ui_surface(ui, MPX_COLOR_SURFACE2_RGBA8, 0xE0u),
              (int16_t)(h / 2));
  const MpxColor state =
      synced ? MPX_COLOR_SYNC_ACTIVE_RGBA8 : MPX_COLOR_WARNING_RGBA8;
  mpx_ui_fill(ui,
              (MpxRect){(int16_t)(r.x + pad), (int16_t)((r.y + (h - dot) / 2) & ~1),
                        dot, dot},
              state, (int16_t)(dot / 2));
  const int16_t x = (int16_t)(r.x + pad + dot + pad / 2);
  const int16_t end = (int16_t)(r.x + w - pad);
  mpx_ui_text(ui, (MpxRect){x, r.y, (int16_t)(end - count - x), h}, text,
              synced ? state : MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.caption,
              MPX_ALIGN_LEFT);
  if (count > 0) {
    const int16_t at = (int16_t)(end - count + pad);
    mpx_ui_icon(ui, (MpxRect){at, r.y, mark, h}, MPX_ICON_PEOPLE,
                MPX_COLOR_TEXT_PRIMARY_RGBA8);
    mpx_ui_text(ui, (MpxRect){(int16_t)(at + mark + 6), r.y,
                              (int16_t)(end - at - mark - 6), h},
                many, MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.caption, MPX_ALIGN_LEFT);
  }
  return r.x;
}

static const char *skip_label(const MpxMarker *marker) {
  return marker->type == MPX_MARKER_INTRO ? "Skip Intro" : "Skip Credits";
}

static int16_t prompt_button(MpxUi *ui, int16_t x, int16_t y, const char *icon,
                             const char *label, uint8_t col, bool focused) {
  const int16_t w = mpx_ui_button(ui, x, y, ui->action, icon, label,
                                  focused && ui->app->prompt_col == col, false);
  mpx_ui_touch(ui, (MpxTouchTarget){.rect = {x, y, w, ui->action},
                                    .kind = MPX_TOUCH_PROMPT,
                                    .press = MPX_BTN_ACCEPT,
                                    .row = -1,
                                    .col = -1,
                                    .index = col});
  return (int16_t)(x + w + mpx_ui_px(ui, 16));
}

/* The next episode and how soon it starts, bottom right. A room's takes a
 * moment to open, and shows that instead. */
static void render_up_next(MpxUi *ui, uint32_t seconds, int16_t bottom) {
  const MpxCatalogItem *next = mpx_player_next(ui->app);
  char when[32], name[MPX_APP_TITLE_MAX + 24] = "", code[24] = "";
  if (seconds > 0u)
    snprintf(when, sizeof(when), "Up Next in %u s", (unsigned)seconds);
  else
    mpx_copy_text(when, sizeof(when), "Up Next");
  if (next->season > 0u && next->episode > 0u)
    (void)mpx_format_episode_code(next->season, next->episode, code,
                                  sizeof(code));
  mpx_join_text(name, sizeof(name), code);
  mpx_join_text(name, sizeof(name), next->title);
  const int16_t pad = ui->sd ? 14 : mpx_ui_px(ui, 32);
  const int16_t line = mpx_ui_line(ui->font.body), gap = (int16_t)(pad / 2);
  const int16_t inner = (int16_t)(ui->panel_w - 2 * pad);
  const int16_t names = mpx_ui_paragraph_h(ui, inner, name, ui->font.body, 2);
  const int16_t h =
      (int16_t)((2 * pad + line + names + gap + ui->action + 1) & ~1);
  const MpxRect r = {(int16_t)(ui->safe.x + ui->safe.w - ui->panel_w),
                     (int16_t)((bottom - h) & ~1), ui->panel_w, h};
  mpx_ui_fill(ui, r, mpx_ui_surface(ui, MPX_COLOR_SURFACE2_RGBA8, 0xF0u),
              (int16_t)(2 * ui->radius));
  int16_t y = (int16_t)((r.y + pad) & ~1);
  const int16_t x = (int16_t)(r.x + pad);
  mpx_ui_text(ui, (MpxRect){x, y, inner, line}, when,
              MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.body, MPX_ALIGN_LEFT);
  y = (int16_t)(y + line);
  mpx_ui_paragraph(ui, (MpxRect){x, y, inner, 0}, name,
                   MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.body, 2);
  y = (int16_t)((y + names + gap) & ~1);
  if (ui->app->next.opening) {
    const int16_t size = (int16_t)(ui->font.body & ~1);
    mpx_ui_spinner(ui,
                   (MpxRect){x, (int16_t)((y + (ui->action - size) / 2) & ~1),
                             size, size},
                   MPX_COLOR_TEXT_PRIMARY_RGBA8);
    return;
  }
  const bool focused = ui->app->hud <= MPX_HUD_BAR;
  const int16_t after =
      prompt_button(ui, x, y, MPX_ICON_PLAY, "Play Now", 0u, focused);
  (void)prompt_button(ui, after, y, NULL, "Cancel", 1u, focused);
}

static void render_wait(MpxUi *ui) {
  const int16_t size = mpx_ui_px(ui, 96);
  mpx_ui_spinner(ui,
                 (MpxRect){(int16_t)((ui->vp.w - size) / 2),
                           (int16_t)(((ui->vp.h - size) / 2) & ~1), size, size},
                 MPX_COLOR_TEXT_PRIMARY_RGBA8);
}

/* Behind the controls and the hints: enough for a white picture. */
static void shade_foot(MpxUi *ui, int16_t solid) {
  const int16_t fade = (int16_t)((ui->vp.h / 8) & ~1);
  mpx_ui_fade(ui, (MpxRect){0, (int16_t)(solid - fade), ui->vp.w, fade},
              shade(0u), shade(0u), shade(0xD8u), shade(0xD8u));
  mpx_ui_fade(ui, (MpxRect){0, solid, ui->vp.w, (int16_t)(ui->vp.h - solid)},
              shade(0xD8u), shade(0xD8u), shade(0xF4u), shade(0xF4u));
}

/* Why playback stopped, and the ways on. */
static void render_failed(MpxUi *ui) {
  static const MpxHint hints[] = {{MPX_HINT_CONFIRM, "Select"},
                                  {MPX_HINT_BACK, "Back"}};
  static const char *const why[] = {
      [MPX_FAILURE_LINK] =
          "Playback stopped because the server no longer answers.",
      [MPX_FAILURE_SERVER] = "Playback stopped because the server did not send "
                             "the rest of this stream.",
      [MPX_FAILURE_PICTURE] = "This console cannot play what the server sent."};
  static const char *const labels[] = {"Try Again", "Lower Quality", "Back to Room"};
  const MpxApp *app = ui->app;
  shade_foot(ui, (int16_t)((ui->hint_y - ui->hint_h / 2) & ~1));
  if (mpx_nav_busy(app, MPX_REQUEST_TUNE)) {
    render_wait(ui);
    mpx_ui_hints(ui, hints + 1, 1u);
    return;
  }
  const bool live = app->player_kind == MPX_MEDIA_LIVE_TV;
  WayOn ways[3];
  const size_t n = ways_on(app, ways);
  char text[240];
  snprintf(text, sizeof(text), "%s%s%s",
           live && app->player_failed == MPX_FAILURE_SERVER
               ? "Playback stopped because the server ended this channel."
               : why[app->player_failed],
           live           ? ""
           : app->in_room ? " You are still in the room."
                          : " Your place is kept.",
           app->player_goes_on
               ? " Multiplex keeps trying, and goes on by itself."
               : "");
  const int16_t pad = ui->sd ? 14 : mpx_ui_px(ui, 40);
  /* As wide as the buttons need, which three may. */
  int16_t inner = (int16_t)-mpx_ui_px(ui, 16);
  for (size_t i = 0u; i < n; ++i)
    inner = (int16_t)(inner + mpx_ui_px(ui, 16) +
                      mpx_ui_button_w(ui, ui->action, false, labels[ways[i]]));
  if (inner < ui->copy_w - 2 * pad)
    inner = (int16_t)(ui->copy_w - 2 * pad);
  const int16_t w = (int16_t)((inner + 2 * pad + 1) & ~1);
  const int16_t words = mpx_ui_paragraph_h(ui, inner, text, ui->font.body, 7);
  const int16_t h = (int16_t)((3 * pad + words + ui->action + 1) & ~1);
  const MpxRect r = {(int16_t)((ui->vp.w - w) / 2),
                     (int16_t)(((ui->vp.h - h) / 2) & ~1), w, h};
  const int16_t x = (int16_t)(r.x + pad);
  mpx_ui_fill(ui, r, mpx_ui_surface(ui, MPX_COLOR_SURFACE2_RGBA8, 0xFFu),
              (int16_t)(2 * ui->radius));
  mpx_ui_paragraph(ui, (MpxRect){x, (int16_t)((r.y + pad) & ~1), inner, 0}, text,
                   MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.body, 7);
  const int16_t y = (int16_t)((r.y + h - pad - ui->action) & ~1);
  int16_t at = x;
  for (size_t i = 0u; i < n; ++i)
    at = prompt_button(ui, at, y, NULL, labels[ways[i]], (uint8_t)i,
                       true);
  mpx_ui_hints(ui, hints, 2u);
}

static void render_skip(MpxUi *ui, int16_t bottom, bool focused) {
  const uint32_t seconds = up_next_in(ui->app);
  if (seconds > 0u || ui->app->next.opening) {
    render_up_next(ui, seconds, bottom);
    return;
  }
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
  if (app->player_failed != MPX_FAILURE_NONE) {
    render_failed(ui);
    return;
  }
  if (app->next.ended) {
    render_skip(ui, (int16_t)(ui->vp.h - ui->safe.x), false);
    mpx_ui_hints(ui, hints + 3, 1u);
    return;
  }
  const int16_t line = mpx_ui_line(ui->font.body);
  const bool shown = app->hud != MPX_HUD_HIDDEN;
  touch_hud(ui, ui->vp, shown ? MPX_HUD_HIDDEN : MPX_HUD_BAR, -1, 0u);
  const bool live = app->player_kind == MPX_MEDIA_LIVE_TV;
  /* The bar sits above the hints; an episode row pushes it up. */
  int16_t bar_y =
      (int16_t)((ui->hint_y - mpx_ui_px(ui, ui->sd ? 36 : 26) - line) & ~1);
  if (app->hud >= MPX_HUD_EPISODES)
    bar_y = (int16_t)((ui->shelf_y - mpx_ui_px(ui, 24) - line) & ~1);
  if (app->player_waiting || app->player_late)
    render_wait(ui);
  if (!shown) {
    if (app->in_room)
      (void)render_chip(ui);
    /* As far from the bottom as from the side. */
    render_skip(ui, (int16_t)(ui->vp.h - ui->safe.x), true);
    return;
  }

  /* Shade enough behind the text for a white picture, clear in the middle. It is
   * nearly whole behind the title, where a black bar over the film may end. */
  const int16_t head = mpx_ui_line(ui->font.title);
  const int16_t titled = (int16_t)((ui->head_y + head + line) & ~1);
  const int16_t clear = (int16_t)((ui->vp.h / 8) & ~1);
  mpx_ui_fade(ui, (MpxRect){0, 0, ui->vp.w, titled}, shade(0xF0u), shade(0xF0u),
              shade(0xF0u), shade(0xF0u));
  mpx_ui_fade(ui, (MpxRect){0, titled, ui->vp.w, clear}, shade(0xF0u),
              shade(0xF0u), shade(0u), shade(0u));
  shade_foot(ui, (int16_t)((bar_y - ui->action - 12) & ~1));

  int16_t right = (int16_t)(ui->safe.x + ui->safe.w);
  if (app->in_room)
    right = render_chip(ui);
  const MpxCatalogItem *item = &app->playing;
  const bool episode = item->show_title[0] != '\0';
  /* The guide's own times decide what a channel has on. */
  const MpxProgram *on_air = live ? mpx_guide_on_air(app) : NULL;
  const int16_t left = ui->x;
  mpx_ui_text(ui, (MpxRect){left, ui->head_y, (int16_t)(right - left - 16), head},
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
    if (item->duration_ms > 0u && !live) {
      char length[24];
      (void)mpx_format_duration(item->duration_ms, length, sizeof(length));
      mpx_join_text(facts, sizeof(facts), length);
    }
    if (on_air != NULL)
      mpx_join_text(facts, sizeof(facts), on_air->episode);
  }
  mpx_ui_text(ui,
              (MpxRect){left, (int16_t)((ui->head_y + head) & ~1),
                        (int16_t)(ui->safe.w - (left - ui->safe.x)),
                        mpx_ui_line(ui->font.caption)},
              facts, MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.caption,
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
    char where[40] = "LIVE";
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
      const int16_t thick = ui->sd ? 6 : mpx_ui_px(ui, 10);
      MpxRect track = {track_x, (int16_t)((bar_y + (line - thick) / 2) & ~1),
                       (int16_t)(end - 14 - track_x), thick};
      const uint32_t of = on_air->ends_s - on_air->begins_s;
      mpx_ui_progress(ui, track, 0u, of);
      track.w = (int16_t)((uint64_t)track.w * (now - on_air->begins_s) / of);
      mpx_ui_fill(ui, track, MPX_COLOR_LIVE_RGBA8, (int16_t)(thick / 2));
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

  /* Subtitles, people and settings, above the right end. The focused one says what
   * it is. */
  const int16_t buttons_y = (int16_t)((bar_y - ui->action - 8) & ~1);
  int16_t buttons_x = (int16_t)(ui->safe.x + ui->safe.w);
  static const char *const icons[] = {MPX_ICON_SUBTITLES, MPX_ICON_PEOPLE,
                                      MPX_ICON_SETTINGS};
  const char *const names[] = {"Subtitles", app->in_room ? "Room" : "Watch Together",
                               "Settings"};
  HudButton buttons[3];
  for (size_t i = hud_buttons(app, buttons); i-- > 0u;) {
    const bool focused = app->hud == MPX_HUD_BUTTONS && app->col == i;
    const char *name = focused ? names[buttons[i]] : NULL;
    const int16_t wide = mpx_ui_button_w(ui, ui->action, true, name);
    buttons_x = (int16_t)(buttons_x - wide);
    touch_hud(ui, (MpxRect){buttons_x, buttons_y, wide, ui->action},
              MPX_HUD_BUTTONS, (int)i, MPX_BTN_ACCEPT);
    (void)mpx_ui_button(ui, buttons_x, buttons_y, ui->action, icons[buttons[i]],
                        name, focused, false);
    buttons_x = (int16_t)(buttons_x - (ui->sd ? 12 : mpx_ui_px(ui, 16)));
  }
  render_skip(ui, (int16_t)(buttons_y - 12), app->hud == MPX_HUD_BAR);
  if (app->hud == MPX_HUD_EPISODES)
    mpx_ui_shelf(ui, &app->episodes.list, app->episodes.items, ui->x, ui->w,
                 ui->shelf_y, true);
  else if (app->hud == MPX_HUD_CHAPTERS)
    mpx_ui_shelf(ui, &app->chapter_row.list, app->chapter_row.items, ui->x, ui->w,
                 ui->shelf_y, true);
  MpxHint shown_hints[4];
  memcpy(shown_hints, hints, sizeof(hints));
  if (up_next_in(app) > 0u && app->hud == MPX_HUD_BAR)
    shown_hints[0].label = "Play Now";
  else if (active_marker(app) != NULL && app->hud == MPX_HUD_BAR)
    shown_hints[0].label = up_next(app) != NULL
                               ? "Play Next"
                               : skip_label(active_marker(app));
  else if (app->hud > MPX_HUD_BAR)
    shown_hints[0].label = "Select";
  else if (app->player_paused)
    shown_hints[0].label = "Play";
  const bool leads =
      app->hud == MPX_HUD_BAR && (has_chapters(app) || has_episodes(app));
  /* On SD where Down leads takes the place of Back, which explains itself. */
  const size_t count = ui->sd && leads ? 3u : 4u;
  /* A channel has no settings. A film has a button for them on screen, so that
   * is the hint to leave out when the others need the room. */
  const bool settings = !live && mpx_ui_hints_fit(ui, shown_hints, count);
  if (!settings)
    shown_hints[2] = shown_hints[3];
  mpx_ui_hints(ui, shown_hints, settings ? count : count - 1u);
  if (leads)
    mpx_ui_below(ui, has_chapters(app) ? "Chapters" : "Episodes");
}
