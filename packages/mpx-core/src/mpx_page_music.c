#include "mpx_ui.h"

#include <stdio.h>
#include <string.h>

/* Music: the songs that play behind the pages, the page of an album or of any
 * playlist, the song that plays in large, and the bar with its name. */

/* ---- What plays ----------------------------------------------------------- */

bool mpx_app_finished(MpxMediaKind kind, uint64_t at_ms, uint64_t of_ms) {
  enum { LAST_MS = 2 * 60 * 1000 };
  uint64_t last = of_ms / 10u;
  if (kind == MPX_MEDIA_MUSIC)
    last = of_ms / 120u < LAST_MS ? of_ms / 120u : LAST_MS;
  return at_ms >= of_ms - last;
}

bool mpx_app_playing(const MpxApp *app) {
  return app->screen == MPX_SCREEN_PLAYER || app->music_on;
}

void mpx_music_stop(MpxApp *app) {
  if (!app->music_on)
    return;
  app->music_on = app->on_song = false;
  app->playing.rating_key[0] = '\0';
  app->player_failed = MPX_FAILURE_NONE;
  app->player_waiting = false;
  if (app->screen == MPX_SCREEN_MUSIC && !mpx_nav_back(app))
    (void)mpx_app_set_screen(app, MPX_SCREEN_HOME);
}

/* Takes the song at the focus of the queue. Until that has loaded nothing plays,
 * and the next tick looks again. */
static void take_song(MpxApp *app) {
  const MpxShelf *songs = &app->songs;
  const MpxCatalogItem *song =
      mpx_list_at(&songs->list, songs->items, songs->list.focus);
  app->music_on = true;
  app->player_kind = MPX_MEDIA_MUSIC;
  app->player_failed = MPX_FAILURE_NONE;
  app->player_waiting = !app->is_demo_mode;
  app->player_paused = app->player_late = app->player_in_room = false;
  app->player_seek = app->scrubbing = false;
  app->player_pos_ms = app->player_dur_ms = 0u;
  app->stream_path[0] = '\0';
  app->live_channel = 0u;
  app->marker_count = app->chapter_count = 0u;
  if (song == NULL) {
    memset(&app->playing, 0, sizeof(app->playing));
    return;
  }
  app->playing = *song;
  app->player_dur_ms = song->duration_ms;
  /* A server keeps the place of a spoken book. At its end it starts over. */
  if (!mpx_app_finished(song->kind, song->view_offset_ms, song->duration_ms))
    app->player_pos_ms = song->view_offset_ms;
}

void mpx_music_tick(MpxApp *app) {
  const MpxList *list = &app->songs.list;
  if (!app->music_on)
    return;
  if (app->playing.rating_key[0] == '\0' && list->load == MPX_LOAD_READY) {
    if (list->total == 0u) {
      mpx_music_stop(app);
      mpx_app_say(app, "There are no tracks here to play.");
    } else if (mpx_list_at(list, app->songs.items, list->focus) != NULL) {
      const bool paused = app->player_paused;
      take_song(app);
      app->player_paused = paused;
    }
  }
}

static MpxList *queue_init(MpxApp *app, const char *path, MpxListSource source) {
  MpxList *list = &app->songs.list;
  char keep[sizeof(list->path)];
  mpx_copy_text(keep, sizeof(keep), path);
  mpx_list_init(list, app->songs.items, MPX_APP_SHELF_ITEMS, MPX_APP_SHELF_PAGE,
                MPX_SHAPE_ROW, "");
  memcpy(list->path, keep, sizeof(keep));
  list->source = source;
  list->assume = MPX_ITEM_TRACK;
  return list;
}

void mpx_app_play_songs(MpxApp *app, const MpxList *from,
                        const MpxCatalogItem *items, uint32_t index) {
  if (app == NULL || from == NULL || index >= from->total || app->in_room)
    return;
  MpxList *list = queue_init(app, from->path, from->source);
  list->total = from->total;
  list->focus = index;
  list->load = MPX_LOAD_READY;
  for (uint32_t i = index; i < from->total && i < index + MPX_APP_SHELF_PAGE; ++i) {
    const MpxCatalogItem *item = mpx_list_at(from, items, i);
    if (item != NULL)
      mpx_list_put(list, app->songs.items, i, item);
  }
  take_song(app);
}

void mpx_app_play_listed(MpxApp *app, const char *path, uint32_t total,
                         uint32_t index, const MpxCatalogItem *song) {
  if (app == NULL || path == NULL || song == NULL || index >= total ||
      app->in_room)
    return;
  MpxList *list = queue_init(app, path, MPX_SOURCE_SERVER);
  list->total = total;
  list->focus = index;
  list->load = MPX_LOAD_READY;
  mpx_list_put(list, app->songs.items, index, song);
  take_song(app);
}

void mpx_app_step_song(MpxApp *app, int by) {
  enum { FROM_THE_TOP_MS = 3000 };
  MpxList *list = &app->songs.list;
  if (!app->music_on)
    return;
  /* A moment in, Previous means the beginning of this one. */
  if (by < 0 && (list->focus == 0u || app->player_pos_ms > FROM_THE_TOP_MS)) {
    app->player_pos_ms = 0u;
    app->player_seek = app->player_failed == MPX_FAILURE_NONE;
    return;
  }
  uint32_t at = list->focus;
  const MpxCatalogItem *song;
  /* Results of a search hold albums among the songs. */
  do {
    if (by > 0 ? at + 1u >= list->total : at == 0u) {
      if (by > 0)
        mpx_music_stop(app);
      return;
    }
    at = by > 0 ? at + 1u : at - 1u;
    song = mpx_list_at(list, app->songs.items, at);
  } while (song != NULL && song->type != MPX_ITEM_TRACK);
  list->focus = at;
  take_song(app);
}

void mpx_app_pause_song(MpxApp *app) {
  if (!app->music_on)
    return;
  if (app->player_failed != MPX_FAILURE_NONE)
    mpx_app_retry_player(app);
  else
    app->player_paused = !app->player_paused;
}

void mpx_app_song_window(const MpxApp *app, uint32_t *from, uint32_t *count) {
  const uint32_t at = app->songs.list.focus;
  *from = at > 0u ? at - 1u : 0u;
  *count = 4u;
}

/* ---- Pieces --------------------------------------------------------------- */

void mpx_ui_cover(MpxUi *ui, MpxRect r, const char *path) {
  if (mpx_ui_picture(ui, r, path, ui->radius, r))
    return;
  mpx_ui_fill(ui, r, mpx_ui_surface(ui, MPX_COLOR_SURFACE2_RGBA8, 0xD0u),
              ui->radius);
  mpx_ui_icon(ui, r, MPX_ICON_MUSIC, MPX_COLOR_TEXT_TERTIARY_RGBA8);
}

/* "The Oscillators · Signals" */
void mpx_ui_song_by(const MpxCatalogItem *song, char *out, size_t cap) {
  out[0] = '\0';
  mpx_join_text(out, cap, song->show_title);
  if (strcmp(song->subtitle, song->show_title) != 0)
    mpx_join_text(out, cap, song->subtitle);
}

/* ---- Album ---------------------------------------------------------------- */

enum { ROW_ACTIONS = 0, ROW_SONGS = 1 };

void mpx_page_album_tick(MpxApp *app, uint32_t pressed) {
  MpxList *list = &app->grid.list;
  const MpxCatalogItem *song = mpx_list_at(list, app->grid.items, list->focus);
  if ((pressed & MPX_BTN_BACK) != 0u) {
    if (!mpx_nav_back(app))
      (void)mpx_app_set_screen(app, MPX_SCREEN_HOME);
  } else if ((pressed & MPX_BTN_PLAY_PAUSE) != 0u) {
    if (app->row == ROW_SONGS && song != NULL && song->type != MPX_ITEM_TRACK)
      mpx_nav_act(app, song, MPX_ACTION_PLAY);
    else
      mpx_play_list_play(app, &app->item);
  } else if ((pressed & MPX_BTN_MENU) != 0u) {
    const bool song_row = app->row == ROW_SONGS;
    if (!song_row || song != NULL)
      mpx_panel_options(app, song_row ? song : &app->item, !song_row);
  } else if (app->row == ROW_ACTIONS) {
    if ((pressed & MPX_BTN_DOWN) != 0u) {
      if (list->total > 0u)
        mpx_nav_step_shelf(app, &app->row, 1);
    } else if ((pressed & MPX_BTN_UP) == 0u &&
               !mpx_nav_move_actions(app, &app->item, pressed)) {
      mpx_nav_open_menu(app);
    }
  } else if ((pressed & MPX_BTN_LEFT) != 0u) {
    mpx_nav_open_menu(app);
  } else if ((pressed & MPX_BTN_UP) != 0u) {
    if (list->focus == 0u)
      app->row = app->col = 0u; /* Play. */
    else
      mpx_page_grid_focus(app, list->focus - 1u);
  } else if ((pressed & MPX_BTN_DOWN) != 0u) {
    if (list->focus + 1u < list->total)
      mpx_page_grid_focus(app, list->focus + 1u);
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    mpx_app_open_item(app, song);
  }
}

/* How the rows of a list are cut. */
typedef struct Rows {
  int16_t h, pitch;
  int16_t art; /* The room for a small poster or still, or 0. */
} Rows;

/* An album says one line of a song. A playlist's titles are from anywhere, so each
 * says where, and films and episodes show their picture. */
static Rows rows_of(const MpxUi *ui) {
  const MpxApp *app = ui->app;
  const MpxList *list = &app->grid.list;
  const int16_t line = mpx_ui_line(ui->font.body);
  if (app->item.type == MPX_ITEM_ALBUM ||
      (ui->sd && app->item.kind == MPX_MEDIA_MUSIC)) {
    const int16_t h = ui->sd ? (int16_t)((line + 4) & ~1) : ui->menu_row;
    return (Rows){h, (int16_t)(h + (ui->sd ? 0 : mpx_ui_px(ui, 32))), 0};
  }
  if (app->item.kind == MPX_MEDIA_MUSIC) {
    const int16_t h = (int16_t)(mpx_ui_px(ui, 80) & ~1);
    return (Rows){h, (int16_t)(h + mpx_ui_px(ui, 32)), 0};
  }
  Rows rows = {.h = ui->sd ? 52 : (int16_t)(mpx_ui_px(ui, 112) & ~1)};
  rows.pitch = (int16_t)(rows.h + (ui->sd ? 0 : mpx_ui_px(ui, 32)));
  bool still = false;
  for (uint32_t i = 0u; i < list->total && i < list->cap; ++i) {
    const MpxCatalogItem *item = mpx_list_at(list, app->grid.items, i);
    still = still || (item != NULL && item->type == MPX_ITEM_EPISODE);
  }
  const int16_t high = (int16_t)(rows.h - (ui->sd ? 10 : mpx_ui_px(ui, 16)));
  rows.art = (int16_t)((still ? high * 16 / 9 : high * 2 / 3) & ~1);
  return rows;
}

/* The small poster of a film or still of an episode, in the middle of its room. */
static void render_art(MpxUi *ui, MpxRect room, const MpxCatalogItem *item) {
  const bool still = item->type == MPX_ITEM_EPISODE;
  MpxRect r = room;
  r.w = (int16_t)((still ? room.h * 16 / 9 : room.h * 2 / 3) & ~1);
  r.x = (int16_t)(room.x + (room.w - r.w) / 2);
  const int16_t radius = ui->radius;
  if (!mpx_ui_picture(ui, r, still ? item->thumb : item->poster, radius, r))
    mpx_ui_fill(ui, r, mpx_ui_surface(ui, MPX_COLOR_SURFACE3_RGBA8, 0xFFu), radius);
  if (item->progress_pct > 0u)
    mpx_ui_tile_progress(ui, r, radius, item->progress_pct);
}

/* What stands at the end of a row: how long a title is, or how much is left. */
static void length_of(const MpxCatalogItem *item, char *out, size_t cap) {
  out[0] = '\0';
  if (item->duration_ms == 0u)
    return;
  if (item->type == MPX_ITEM_TRACK)
    (void)mpx_format_clock(item->duration_ms, out, cap);
  else if (item->progress_pct > 0u && item->view_offset_ms < item->duration_ms)
    (void)mpx_format_remaining_time(item->duration_ms, item->view_offset_ms, out,
                                    cap);
  else
    (void)mpx_format_duration(item->duration_ms, out, cap);
}

/* A row that is still to come: number, picture, its lines and its length. */
static void render_blank(MpxUi *ui, MpxRect r, const Rows *rows, int16_t pad) {
  const bool album = ui->app->item.type == MPX_ITEM_ALBUM;
  const bool two = !album && !(ui->sd && ui->app->item.kind == MPX_MEDIA_MUSIC);
  const int16_t line = mpx_ui_line(ui->font.body), px = ui->font.body;
  const int16_t small = two ? mpx_ui_line(ui->font.note) : 0;
  const int16_t y = (int16_t)((r.y + (r.h - line - small) / 2) & ~1);
  int16_t x = (int16_t)(r.x + pad / 2 + px / 2);
  mpx_ui_bone(ui, (MpxRect){x, (int16_t)((r.y + (r.h - line) / 2) & ~1), px, line});
  mpx_ui_bone(ui, (MpxRect){(int16_t)(r.x + r.w - pad - 2 * px),
                            (int16_t)((r.y + (r.h - line) / 2) & ~1),
                            (int16_t)(2 * px), line});
  x = (int16_t)(r.x + pad / 2 + px * 2 + pad / 2);
  if (rows->art > 0) {
    const int16_t air = ui->sd ? 4 : mpx_ui_px(ui, 8);
    mpx_ui_fill(ui, (MpxRect){x, (int16_t)(r.y + air), rows->art,
                              (int16_t)(r.h - 2 * air)},
                MPX_UI_BONE, ui->radius);
    x = (int16_t)(x + rows->art + (ui->sd ? 10 : pad));
  }
  mpx_ui_bone(ui, (MpxRect){x, y, (int16_t)(r.w / 3), line});
  if (two)
    mpx_ui_bone(ui, (MpxRect){x, (int16_t)(y + line), (int16_t)(r.w / 5), small});
}

static void render_row(MpxUi *ui, MpxRect r, const Rows *rows, uint32_t index,
                       bool focused) {
  const MpxApp *app = ui->app;
  const MpxCatalogItem *item =
      mpx_list_at(&app->grid.list, app->grid.items, index);
  const int16_t pad = ui->sd ? 6 : mpx_ui_px(ui, 24);
  if (item == NULL) {
    render_blank(ui, r, rows, pad);
    return;
  }
  if (focused)
    mpx_ui_fill(ui, r, MPX_COLOR_ACCENT_RGBA8, (int16_t)(2 * ui->radius));
  const MpxColor ink =
      focused ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8;
  const MpxColor quiet =
      focused ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_SECONDARY_RGBA8;
  const bool album = app->item.type == MPX_ITEM_ALBUM;
  const bool song = item->type == MPX_ITEM_TRACK;
  char number[12], length[32], label[MPX_APP_TITLE_MAX + MPX_APP_SUBTITLE_MAX];
  char under[MPX_APP_TITLE_MAX + MPX_APP_SUBTITLE_MAX] = "";
  snprintf(number, sizeof(number), "%u",
           (unsigned)(album && item->episode > 0u ? item->episode : index + 1u));
  mpx_copy_text(label, sizeof(label), item->title);
  const bool two = !album && !(ui->sd && song);
  if (item->type == MPX_ITEM_EPISODE) {
    mpx_copy_text(under, sizeof(under), item->show_title);
    mpx_join_text(under, sizeof(under), item->subtitle);
  } else if (two)
    mpx_ui_song_by(item, under, sizeof(under));
  else if (!album)
    mpx_join_text(label, sizeof(label), item->show_title);
  mpx_ui_text(ui, (MpxRect){(int16_t)(r.x + pad / 2), r.y,
                            (int16_t)(ui->font.body * 2), r.h},
              number, quiet, ui->font.caption, MPX_ALIGN_CENTER);
  int16_t right = (int16_t)(r.x + r.w - pad);
  if (app->music_on && !strcmp(app->playing.rating_key, item->rating_key)) {
    right = (int16_t)(right - ui->font.body);
    mpx_ui_icon(ui, (MpxRect){right, r.y, ui->font.body, r.h}, MPX_ICON_PLAYING,
                ink);
  } else {
    length_of(item, length, sizeof(length));
    const int16_t w = mpx_ui_width(ui, length, ui->font.caption);
    right = (int16_t)(right - w);
    mpx_ui_text(ui, (MpxRect){right, r.y, w, r.h}, length, quiet, ui->font.caption,
                MPX_ALIGN_RIGHT);
    if (!song && item->watched && item->progress_pct == 0u) {
      right = (int16_t)(right - ui->font.body - pad / 2);
      mpx_ui_icon(ui, (MpxRect){right, r.y, ui->font.body, r.h}, MPX_ICON_CHECK, ink);
    }
  }
  int16_t x = (int16_t)(r.x + pad / 2 + ui->font.body * 2 + pad / 2);
  if (rows->art > 0) {
    const int16_t air = ui->sd ? 4 : mpx_ui_px(ui, 8);
    render_art(ui, (MpxRect){x, (int16_t)(r.y + air), rows->art,
                             (int16_t)(r.h - 2 * air)},
               item);
    x = (int16_t)(x + rows->art + (ui->sd ? 10 : pad));
  }
  const int16_t w = (int16_t)(right - pad - x);
  const int16_t line = mpx_ui_line(ui->font.body);
  const int16_t small = two ? mpx_ui_line(ui->font.note) : 0;
  const int16_t y = (int16_t)((r.y + (r.h - line - small) / 2) & ~1);
  mpx_ui_text(ui, (MpxRect){x, y, w, line}, label, ink, ui->font.body,
              MPX_ALIGN_LEFT);
  mpx_ui_text(ui, (MpxRect){x, (int16_t)(y + line), w, small}, under, quiet,
              ui->font.note, MPX_ALIGN_LEFT);
}

/* An album, or a playlist of songs, films or episodes: its titles one under
 * another, below what is said of all of them. */
void mpx_page_album_render(MpxUi *ui) {
  static const MpxHint songs[] = {{MPX_HINT_CONFIRM, "Play"},
                                  {MPX_HINT_MENU, "More"},
                                  {MPX_HINT_BACK, "Back"}};
  static const MpxHint films[] = {{MPX_HINT_CONFIRM, "Select"},
                                  {MPX_HINT_PLAY, "Play"},
                                  {MPX_HINT_MENU, "More"},
                                  {MPX_HINT_BACK, "Back"}};
  MpxApp *app = ui->app;
  MpxList *list = &app->grid.list;
  const MpxCatalogItem *item = &app->item;
  mpx_ui_ambient(ui, true);
  const MpxCatalogItem head = mpx_play_list_head(app);
  int16_t y = mpx_ui_title_block(ui, &head, ui->page_y, ui->sd ? 1 : 3);
  /* Focus under the buttons moves its rows up into their place. SD, which has
   * fewer lines to move, keeps them. */
  const bool below = app->row == ROW_SONGS;
  y = ui->sd ? (int16_t)((y + mpx_ui_px(ui, 20)) & ~1) : ui->shelf_y;
  if (ui->sd || !below) {
    ui->row = ROW_ACTIONS;
    (void)mpx_ui_actions(ui, item, y, !below);
    y = (int16_t)((y + ui->action + mpx_ui_px(ui, ui->sd ? 24 : 32)) & ~1);
  }
  const Rows rows = rows_of(ui);
  const int16_t end = ui->sd ? ui->floor : (int16_t)(ui->hint_y - mpx_ui_px(ui, 8));
  const uint32_t fit = (uint32_t)((end - y + rows.pitch - rows.h) / rows.pitch);
  const uint32_t total = list->load == MPX_LOAD_READY ? list->total : fit;
  if (total == 0u) {
    mpx_ui_text(ui, (MpxRect){ui->x, y, ui->w, rows.h}, "Nothing here yet.",
                MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.body, MPX_ALIGN_LEFT);
  }
  /* The one before the focused title stays in view, and on SD some more. */
  const uint32_t before = ui->sd ? fit / 2u : 1u;
  uint32_t from = below && list->focus > before ? list->focus - before : 0u;
  if (from + fit > total)
    from = total > fit ? total - fit : 0u;
  const int16_t pad = ui->sd ? 6 : mpx_ui_px(ui, 24);
  y = (int16_t)(y + mpx_ui_slide(ui));
  for (uint32_t i = from; i < total && i < from + fit; ++i) {
    const MpxRect r = {(int16_t)(ui->x - pad),
                       (int16_t)((y + (int16_t)(i - from) * rows.pitch) & ~1),
                       (int16_t)(ui->w + pad), (int16_t)(rows.h - (ui->sd ? 2 : 0))};
    render_row(ui, r, &rows, i, below && i == list->focus && !app->on_song);
    mpx_ui_touch(ui, (MpxTouchTarget){.rect = r,
                                      .kind = MPX_TOUCH_TILE,
                                      .press = MPX_BTN_ACCEPT,
                                      .row = ROW_SONGS,
                                      .col = -1,
                                      .index = i,
                                      .list = list});
  }
  mpx_ui_rail(ui);
  if (item->kind == MPX_MEDIA_MUSIC)
    mpx_ui_hints(ui, songs, 3u);
  else
    mpx_ui_hints(ui, films, 4u);
}

/* ---- Now Playing ---------------------------------------------------------- */

enum { ROW_BAR = 0, ROW_BUTTONS = 1 };
typedef enum Button {
  BUTTON_PREVIOUS,
  BUTTON_PLAY,
  BUTTON_NEXT,
  BUTTON_CHAPTERS,
  BUTTON_SPEED
} Button;

static size_t transport(const MpxApp *app, Button out[5]) {
  size_t n = 0u;
  out[n++] = BUTTON_PREVIOUS;
  out[n++] = BUTTON_PLAY;
  if (app->songs.list.focus + 1u < app->songs.list.total)
    out[n++] = BUTTON_NEXT;
  if (app->chapter_count > 1u)
    out[n++] = BUTTON_CHAPTERS;
  if (mpx_app_has_speeds(app))
    out[n++] = BUTTON_SPEED;
  return n;
}

void mpx_music_open(MpxApp *app) {
  app->on_song = false;
  if (app->screen == MPX_SCREEN_MUSIC)
    return;
  mpx_nav_push(app);
  mpx_nav_go(app, MPX_SCREEN_MUSIC);
  app->row = ROW_BUTTONS;
  app->col = BUTTON_PLAY;
}

static void tick_button(MpxApp *app, Button button) {
  if (button == BUTTON_PLAY)
    mpx_app_pause_song(app);
  else if (button == BUTTON_CHAPTERS)
    mpx_panel_open(app, MPX_PANEL_CHAPTERS);
  else if (button == BUTTON_SPEED)
    mpx_panel_open(app, MPX_PANEL_SPEED);
  else
    mpx_app_step_song(app, button == BUTTON_PREVIOUS ? -1 : 1);
}

void mpx_page_music_tick(MpxApp *app, uint32_t pressed) {
  Button buttons[5];
  const size_t n = transport(app, buttons);
  const bool bar = app->row == ROW_BAR && app->player_failed == MPX_FAILURE_NONE;
  if (app->col >= n)
    app->col = BUTTON_PLAY;
  if ((pressed & MPX_BTN_BACK) != 0u) {
    if (app->scrubbing)
      app->scrubbing = false;
    else if (!mpx_nav_back(app))
      (void)mpx_app_set_screen(app, MPX_SCREEN_HOME);
  } else if ((pressed & (MPX_BTN_L1 | MPX_BTN_R1)) != 0u) {
    mpx_app_step_song(app, (pressed & MPX_BTN_L1) != 0u ? -1 : 1);
  } else if ((pressed & MPX_BTN_MENU) != 0u) {
    if (app->playing.rating_key[0] != '\0')
      mpx_panel_options(app, &app->playing, true);
  } else if ((pressed & MPX_BTN_UP) != 0u) {
    app->row = ROW_BAR;
  } else if ((pressed & MPX_BTN_DOWN) != 0u) {
    app->row = ROW_BUTTONS;
  } else if ((pressed & (MPX_BTN_LEFT | MPX_BTN_RIGHT)) != 0u) {
    const bool right = (pressed & MPX_BTN_RIGHT) != 0u;
    /* Held down it runs, which mpx_player_scrubs sees to. */
    if (bar && !app->repeating)
      mpx_player_skip(app, right);
    else if (!bar && right && app->col + 1u < n)
      ++app->col;
    else if (!bar && !right && app->col > 0u)
      --app->col;
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    if (bar && app->scrubbing)
      mpx_player_seek(app, app->scrub_ms);
    else
      tick_button(app, bar ? BUTTON_PLAY : buttons[app->col]);
  }
}

static const char *trouble(const MpxApp *app) {
  switch (app->player_failed) {
  case MPX_FAILURE_LINK:
    return "The music stopped: this console lost its connection to your Plex "
           "server. Check the network, then press Play.";
  case MPX_FAILURE_SERVER:
    return "The music stopped: your Plex server would not send this track. Press "
           "Play to try again, or go on to the next.";
  case MPX_FAILURE_PICTURE:
    return "The music stopped: this console cannot play what the server sent. Go "
           "on to the next track.";
  case MPX_FAILURE_NONE:
  default:
    return NULL;
  }
}

void mpx_music_failed(MpxApp *app, MpxPlayerFailure why) {
  app->player_failed = why;
  app->player_waiting = app->player_late = false;
  app->player_paused = false;
  if (app->screen != MPX_SCREEN_MUSIC)
    mpx_app_say(app, trouble(app));
}

void mpx_page_music_render(MpxUi *ui) {
  static const MpxHint hints[] = {{MPX_HINT_CONFIRM, "Select"},
                                  {MPX_HINT_SHOULDERS, "Track"},
                                  {MPX_HINT_MENU, "More"},
                                  {MPX_HINT_BACK, "Back"}};
  MpxApp *app = ui->app;
  const MpxCatalogItem *song = &app->playing;
  /* Its words stand right over the picture. */
  mpx_ui_ambient_beside(ui, (int16_t)(ui->vp.w - ui->x));
  /* In the middle of the screen, where every television has it. */
  const int16_t size = ui->sd ? 180 : mpx_ui_px(ui, 604);
  const MpxRect art = {ui->x, (int16_t)(((ui->vp.h - size) / 2) & ~1), size, size};
  mpx_ui_cover(ui, art, song->thumb);
  const int16_t x = (int16_t)(art.x + size + (ui->sd ? 20 : mpx_ui_px(ui, 96)));
  const int16_t w = (int16_t)(ui->x + ui->w - x);
  const int16_t line = mpx_ui_line(ui->font.body), gap = ui->sd ? 14 : mpx_ui_px(ui, 32);
  const uint8_t face = ui->sd ? ui->font.title : ui->font.display;
  const uint8_t second = ui->sd ? ui->font.body : ui->font.title;
  const int16_t who = mpx_ui_line(second);
  const int16_t bar = ui->sd ? 6 : mpx_ui_px(ui, 8);
  const int16_t button_h = ui->sd ? ui->action : mpx_ui_px(ui, 96);
  const char *wrong = trouble(app);
  const int16_t name = mpx_ui_paragraph_h(ui, w, song->title, face, 2);
  const bool chapter = app->chapter_count > 1u;
  const int16_t words =
      wrong != NULL ? mpx_ui_paragraph_h(ui, w, wrong, ui->font.body, 6)
                    : (int16_t)(line + (chapter ? line : 0));
  const int16_t h = (int16_t)(name + who + gap + words + gap + button_h);
  int16_t y = (int16_t)(((ui->vp.h - h) / 2) & ~1);
  y = (int16_t)((y + mpx_ui_paragraph(ui, (MpxRect){x, y, w, 0}, song->title,
                                      MPX_COLOR_TEXT_PRIMARY_RGBA8, face, 2)) &
                ~1);
  mpx_ui_text(ui, (MpxRect){x, y, w, who}, song->show_title,
              MPX_COLOR_TEXT_SECONDARY_RGBA8, second, MPX_ALIGN_LEFT);
  y = (int16_t)((y + who + gap) & ~1);
  if (wrong != NULL) {
    mpx_ui_paragraph(ui, (MpxRect){x, y, w, 0}, wrong,
                     MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.body, 6);
  } else {
    /* The time, the bar and what is left, on one line. */
    char at[24], left[24] = "-";
    const uint32_t dur = (uint32_t)app->player_dur_ms;
    const uint64_t now = app->scrubbing ? app->scrub_ms : app->player_pos_ms;
    const uint32_t pos = now > dur ? dur : (uint32_t)now;
    const bool here = app->row == ROW_BAR;
    (void)mpx_format_clock(pos, at, sizeof(at));
    (void)mpx_format_clock(dur - pos, left + 1, sizeof(left) - 1u);
    /* As wide as they can get, so the bar keeps its length. */
    const char *most = dur >= 36000000u  ? "-00:00:00"
                       : dur >= 3600000u ? "-0:00:00"
                       : dur >= 600000u  ? "-00:00"
                                         : "-0:00";
    const int16_t time = mpx_ui_width(ui, most, ui->font.body);
    const int16_t air = ui->sd ? 8 : mpx_ui_px(ui, 16);
    mpx_ui_text(ui, (MpxRect){x, y, time, line}, at, MPX_COLOR_TEXT_PRIMARY_RGBA8,
                ui->font.body, MPX_ALIGN_LEFT);
    mpx_ui_text(ui, (MpxRect){(int16_t)(x + w - time), y, time, line}, left,
                MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.body, MPX_ALIGN_RIGHT);
    const MpxRect track = {(int16_t)(x + time + air),
                           (int16_t)((y + (line - bar) / 2) & ~1),
                           (int16_t)(w - 2 * (time + air)), bar};
    mpx_ui_progress(ui, track, pos, dur > 0u ? dur : 1u);
    /* The bar is thin; a line above and below it counts too. */
    mpx_ui_touch(ui, (MpxTouchTarget){
                         .rect = {track.x, (int16_t)(y - line), track.w,
                                  (int16_t)(3 * line)},
                         .kind = MPX_TOUCH_SEEK,
                         .row = -1,
                         .col = -1});
    if (here) {
      const int16_t knob = (int16_t)((ui->sd ? 14 : mpx_ui_px(ui, 28)) & ~1);
      const int16_t to = (int16_t)(
          track.x + (int16_t)((uint64_t)track.w * pos / (dur > 0u ? dur : 1u)));
      mpx_ui_fill(ui,
                  (MpxRect){(int16_t)(to - knob / 2),
                            (int16_t)((y + (line - knob) / 2) & ~1), knob, knob},
                  MPX_COLOR_ACCENT_RGBA8, (int16_t)(knob / 2));
    }
    if (chapter)
      mpx_ui_text(ui, (MpxRect){track.x, (int16_t)((y + line) & ~1), track.w, line},
                  app->chapters[mpx_player_chapter(app, pos)].title,
                  MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.body, MPX_ALIGN_CENTER);
  }
  y = (int16_t)((y + words + gap) & ~1);
  const bool still = app->player_paused || wrong != NULL;
  const char *const icons[] = {[BUTTON_PREVIOUS] = MPX_ICON_PREVIOUS,
                               [BUTTON_PLAY] = still ? MPX_ICON_PLAY : MPX_ICON_PAUSE,
                               [BUTTON_NEXT] = MPX_ICON_NEXT,
                               /* A small screen has no room for it. */
                               [BUTTON_CHAPTERS] = ui->sd ? NULL : MPX_ICON_TEXT,
                               [BUTTON_SPEED] = NULL};
  Button buttons[5];
  const size_t n = transport(app, buttons), speed = mpx_app_speed(app);
  ui->round = true;
  int16_t button = x;
  for (size_t i = 0u; i < n; ++i) {
    const bool busy = buttons[i] == BUTTON_PLAY &&
                      (app->player_waiting || app->player_late);
    /* The others are known by their symbols. */
    const int16_t wide = mpx_ui_button(
        ui, button, y, button_h, icons[buttons[i]],
        buttons[i] == BUTTON_CHAPTERS ? "Chapters"
        : buttons[i] != BUTTON_SPEED  ? NULL
        : speed == MPX_APP_SPEED_NORMAL
            ? "Speed"
            : mpx_app_speed_at(speed).label,
        app->col == i && (app->row == ROW_BUTTONS || wrong != NULL), busy);
    mpx_ui_touch(ui, (MpxTouchTarget){.rect = {button, y, wide, button_h},
                                      .kind = MPX_TOUCH_CELL,
                                      .press = MPX_BTN_ACCEPT,
                                      .row = ROW_BUTTONS,
                                      .col = (int16_t)i});
    button = (int16_t)(button + wide + (ui->sd ? 8 : mpx_ui_px(ui, 32)));
  }
  mpx_ui_hints(ui, hints, 4u);
}

/* ---- The bar -------------------------------------------------------------- */

bool mpx_music_has_button(const MpxApp *app) {
  const bool typing =
      app->panel_depth > 0u
          ? mpx_panel_top(app) == MPX_PANEL_NAME
          : app->screen == MPX_SCREEN_SEARCH && app->row == 0u && !app->menu_open;
  return app->music_on && !typing;
}

bool mpx_music_barred(const MpxApp *app) {
  return app->music_on && app->screen != MPX_SCREEN_PLAYER &&
         app->screen != MPX_SCREEN_MUSIC && app->screen != MPX_SCREEN_ROOM &&
         app->screen != MPX_SCREEN_PHOTO &&
         app->screen != MPX_SCREEN_PIN_AUTH && app->screen != MPX_SCREEN_REACH;
}

void mpx_ui_song(MpxUi *ui) {
  MpxApp *app = ui->app;
  if (!mpx_music_barred(app) || app->now_ms < app->message_ms)
    return;
  const int16_t h = ui->hint_h, pad = (int16_t)(h / 2), mark = ui->font.body;
  const int16_t right = (int16_t)(ui->safe.x + ui->safe.w);
  /* What the hints leave, or only the symbol. */
  const int16_t room = (int16_t)(right - ui->hint_end - 3 * pad - mark);
  char label[MPX_APP_TITLE_MAX + MPX_APP_SUBTITLE_MAX];
  mpx_copy_text(label, sizeof(label), app->playing.title);
  mpx_join_text(label, sizeof(label), app->playing.show_title);
  int16_t text = mpx_ui_width(ui, label, ui->font.caption);
  const int16_t most = ui->sd ? 200 : mpx_ui_px(ui, 520);
  text = text > most ? most : text;
  text = room < 4 * mark ? 0 : text > room ? room : text;
  const int16_t w = (int16_t)(2 * pad + mark + (text > 0 ? pad + text : 0));
  const MpxRect r = {(int16_t)(right - w), ui->hint_y, w, h};
  const MpxColor ink =
      app->on_song ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8;
  mpx_ui_fill(ui, r,
              app->on_song ? MPX_COLOR_ACCENT_RGBA8
                           : mpx_ui_surface(ui, MPX_COLOR_SURFACE3_RGBA8, 0xE0u),
              (int16_t)(h / 2));
  const MpxRect icon = {(int16_t)(r.x + pad), r.y, mark, h};
  if (app->player_waiting)
    mpx_ui_spinner(ui, (MpxRect){icon.x, (int16_t)((r.y + (h - mark) / 2) & ~1),
                                 mark, (int16_t)(mark & ~1)},
                   ink);
  else
    mpx_ui_icon(ui, icon,
                app->player_paused || app->player_failed != MPX_FAILURE_NONE
                    ? MPX_ICON_PAUSE
                    : MPX_ICON_PLAYING,
                ink);
  if (text > 0)
    mpx_ui_text(ui, (MpxRect){(int16_t)(icon.x + mark + pad), r.y, text, h}, label,
                ink, ui->font.caption, MPX_ALIGN_LEFT);
  mpx_ui_touch(ui, (MpxTouchTarget){.rect = r,
                                    .kind = MPX_TOUCH_SONG,
                                    .press = MPX_BTN_ACCEPT,
                                    .row = -1,
                                    .col = -1});
}
