#include "mpx_ui.h"

#include <stdio.h>
#include <string.h>

/* Music: the songs that play behind the pages, the page of an album or of a
 * playlist of songs, the song that plays in large, and the bar with its name. */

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

/* Everything of an artist, or an album or playlist that is not open. */
static bool songs_path(const MpxCatalogItem *item, char *path, size_t cap) {
  if (item->type == MPX_ITEM_PLAYLIST)
    snprintf(path, cap, "/playlists/%s/items", item->rating_key);
  else if (item->type != MPX_ITEM_ARTIST && item->type != MPX_ITEM_ALBUM)
    return false;
  else
    snprintf(path, cap, "/library/metadata/%s/%s", item->rating_key,
             item->type == MPX_ITEM_ARTIST ? "allLeaves" : "children");
  return item->rating_key[0] != '\0';
}

/* The song to begin with: the first, or the one a spoken book is at. */
static uint32_t first_song(const MpxApp *app) {
  const MpxGrid *grid = &app->grid;
  for (uint32_t i = 0u; i < grid->list.total && i < MPX_APP_GRID_ITEMS; ++i)
    if (mpx_item_started(mpx_list_at(&grid->list, grid->items, i)))
      return i;
  return 0u;
}

static bool album_open(const MpxApp *app, const MpxCatalogItem *item) {
  return app->screen == MPX_SCREEN_ALBUM &&
         app->grid.list.load == MPX_LOAD_READY &&
         !strcmp(app->item.rating_key, item->rating_key);
}

void mpx_music_play(MpxApp *app, const MpxCatalogItem *item) {
  char path[224];
  if (album_open(app, item)) {
    mpx_app_play_songs(app, &app->grid.list, app->grid.items, first_song(app));
  } else if (songs_path(item, path, sizeof(path))) {
    queue_init(app, path, MPX_SOURCE_SERVER)->load = MPX_LOAD_WANTED;
    take_song(app);
  }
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
    mpx_music_play(app, &app->item);
  } else if ((pressed & MPX_BTN_MENU) != 0u) {
    const bool song_row = app->row == ROW_SONGS;
    if (!song_row || song != NULL)
      mpx_panel_options(app, song_row ? song : &app->item, !song_row);
  } else if (app->row == ROW_ACTIONS) {
    if ((pressed & MPX_BTN_DOWN) != 0u) {
      if (list->total > 0u)
        app->row = ROW_SONGS;
    } else if ((pressed & MPX_BTN_UP) == 0u &&
               !mpx_nav_move_actions(app, &app->item, pressed)) {
      mpx_nav_open_menu(app);
    }
  } else if ((pressed & MPX_BTN_LEFT) != 0u) {
    mpx_nav_open_menu(app);
  } else if ((pressed & MPX_BTN_UP) != 0u) {
    if (list->focus == 0u)
      app->row = ROW_ACTIONS;
    else
      mpx_page_grid_focus(app, list->focus - 1u);
  } else if ((pressed & MPX_BTN_DOWN) != 0u) {
    if (list->focus + 1u < list->total)
      mpx_page_grid_focus(app, list->focus + 1u);
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u && song != NULL) {
    mpx_app_play_songs(app, list, app->grid.items, list->focus);
  }
}

static void render_song(MpxUi *ui, MpxRect r, uint32_t index, bool focused) {
  const MpxApp *app = ui->app;
  const MpxCatalogItem *song =
      mpx_list_at(&app->grid.list, app->grid.items, index);
  const int16_t pad = ui->sd ? 6 : mpx_ui_px(ui, 20);
  if (song == NULL) {
    mpx_ui_fill(ui,
                (MpxRect){(int16_t)(r.x + pad), (int16_t)((r.y + r.h / 4) & ~1),
                          (int16_t)(r.w / 2), (int16_t)((r.h / 2) & ~1)},
                mpx_ui_surface(ui, MPX_COLOR_SURFACE3_RGBA8, 0xA0u), 4);
    return;
  }
  if (focused)
    mpx_ui_fill(ui, r, MPX_COLOR_ACCENT_RGBA8, ui->radius);
  const MpxColor ink =
      focused ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8;
  const MpxColor quiet =
      focused ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_SECONDARY_RGBA8;
  const bool album = app->item.type == MPX_ITEM_ALBUM;
  char number[12], length[24] = "", label[MPX_APP_TITLE_MAX + MPX_APP_SUBTITLE_MAX];
  snprintf(number, sizeof(number), "%u",
           (unsigned)(album && song->episode > 0u ? song->episode : index + 1u));
  mpx_copy_text(label, sizeof(label), song->title);
  if (!album)
    mpx_join_text(label, sizeof(label), song->show_title);
  const int16_t first = (int16_t)(ui->font.body * 2);
  mpx_ui_text(ui, (MpxRect){(int16_t)(r.x + pad / 2), r.y, first, r.h}, number,
              quiet, ui->font.body, MPX_ALIGN_CENTER);
  int16_t right = (int16_t)(r.x + r.w - pad);
  if (app->music_on && !strcmp(app->playing.rating_key, song->rating_key)) {
    mpx_ui_icon(ui, (MpxRect){(int16_t)(right - ui->font.body), r.y,
                              ui->font.body, r.h},
                MPX_ICON_PLAYING, ink);
    right = (int16_t)(right - ui->font.body);
  } else if (song->duration_ms > 0u) {
    (void)mpx_format_clock(song->duration_ms, length, sizeof(length));
    const int16_t w = mpx_ui_width(ui, length, ui->font.body);
    mpx_ui_text(ui, (MpxRect){(int16_t)(right - w), r.y, w, r.h}, length, quiet,
                ui->font.body, MPX_ALIGN_RIGHT);
    right = (int16_t)(right - w);
  }
  const int16_t x = (int16_t)(r.x + pad / 2 + first + pad / 2);
  mpx_ui_text(ui, (MpxRect){x, r.y, (int16_t)(right - pad - x), r.h}, label, ink,
              ui->font.body, MPX_ALIGN_LEFT);
}

void mpx_page_album_render(MpxUi *ui) {
  static const MpxHint hints[] = {{MPX_HINT_CONFIRM, "Play"},
                                  {MPX_HINT_MENU, "Options"},
                                  {MPX_HINT_BACK, "Back"}};
  MpxApp *app = ui->app;
  MpxList *list = &app->grid.list;
  const MpxCatalogItem *item = &app->item;
  mpx_ui_ambient(ui, false);
  /* As large as the memory for one picture allows on SD. */
  const int16_t size = ui->sd ? 180 : mpx_ui_px(ui, 560);
  const MpxRect art = {(int16_t)(ui->x + ui->w - size), ui->top, size, size};
  mpx_ui_cover(ui, art, item->thumb);
  const int16_t w = (int16_t)(art.x - ui->x - (ui->sd ? 14 : mpx_ui_px(ui, 60)));
  if (ui->copy_w > w)
    ui->copy_w = w;
  int16_t y = mpx_ui_title_block(ui, item, ui->top, 0);
  y = (int16_t)((y + mpx_ui_px(ui, 20)) & ~1);
  ui->row = ROW_ACTIONS;
  (void)mpx_ui_actions(ui, item, y, app->row == ROW_ACTIONS);
  y = (int16_t)((y + ui->action + mpx_ui_px(ui, 24)) & ~1);

  const int16_t h =
      (int16_t)((mpx_ui_line(ui->font.body) + (ui->sd ? 4 : mpx_ui_px(ui, 24))) &
                ~1);
  const uint32_t fit = (uint32_t)((ui->floor - y) / h);
  const uint32_t total = list->load == MPX_LOAD_READY ? list->total : fit;
  if (total == 0u) {
    mpx_ui_text(ui, (MpxRect){ui->x, y, w, h}, "Nothing here yet.",
                MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.body, MPX_ALIGN_LEFT);
  }
  /* The focused song stays near the middle while there are more both ways. */
  uint32_t from = list->focus > fit / 2u ? list->focus - fit / 2u : 0u;
  if (from + fit > total)
    from = total > fit ? total - fit : 0u;
  const int16_t pad = ui->sd ? 6 : mpx_ui_px(ui, 20);
  for (uint32_t i = from; i < total && i < from + fit; ++i) {
    const MpxRect r = {(int16_t)(ui->x - pad / 2),
                       (int16_t)(y + (int16_t)(i - from) * h), (int16_t)(w + pad),
                       (int16_t)(h - 2)};
    render_song(ui, r, i,
                app->row == ROW_SONGS && i == list->focus && !app->on_song);
    mpx_ui_touch(ui, (MpxTouchTarget){.rect = r,
                                      .kind = MPX_TOUCH_TILE,
                                      .press = MPX_BTN_ACCEPT,
                                      .row = ROW_SONGS,
                                      .col = -1,
                                      .index = i,
                                      .list = list});
  }
  mpx_ui_rail(ui);
  mpx_ui_hints(ui, hints, 3u);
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
                                  {MPX_HINT_MENU, "Options"},
                                  {MPX_HINT_BACK, "Back"}};
  MpxApp *app = ui->app;
  const MpxCatalogItem *song = &app->playing;
  mpx_ui_ambient(ui, false);
  const int16_t size = ui->sd ? 180 : mpx_ui_px(ui, 604);
  const MpxRect art = {ui->x,
                       (int16_t)((ui->top + (ui->floor - ui->top - size) / 2) & ~1),
                       size, size};
  mpx_ui_cover(ui, art, song->thumb);
  const int16_t x = (int16_t)(art.x + size + (ui->sd ? 20 : mpx_ui_px(ui, 72)));
  const int16_t w = (int16_t)(ui->x + ui->w - x);
  const int16_t line = mpx_ui_line(ui->font.body), gap = ui->sd ? 14 : mpx_ui_px(ui, 40);
  const uint8_t face = ui->sd ? ui->font.title : ui->font.display;
  const int16_t bar = ui->sd ? 6 : mpx_ui_px(ui, 10);
  const char *wrong = trouble(app);
  const int16_t name = mpx_ui_paragraph_h(ui, w, song->title, face, 2);
  const int16_t words =
      wrong != NULL ? mpx_ui_paragraph_h(ui, w, wrong, ui->font.body, 6) : 0;
  const int16_t h = (int16_t)(name + line + gap +
                              (wrong != NULL ? words : bar + 8 + line) + gap +
                              ui->action);
  int16_t y = (int16_t)((ui->top + (ui->floor - ui->top - h) / 2) & ~1);
  y = (int16_t)((y + mpx_ui_paragraph(ui, (MpxRect){x, y, w, 0}, song->title,
                                      MPX_COLOR_TEXT_PRIMARY_RGBA8, face, 2)) &
                ~1);
  char by[2 * MPX_APP_SUBTITLE_MAX];
  mpx_ui_song_by(song, by, sizeof(by));
  mpx_ui_text(ui, (MpxRect){x, y, w, line}, by, MPX_COLOR_TEXT_SECONDARY_RGBA8,
              ui->font.body, MPX_ALIGN_LEFT);
  y = (int16_t)((y + line + gap) & ~1);
  if (wrong != NULL) {
    mpx_ui_paragraph(ui, (MpxRect){x, y, w, 0}, wrong,
                     MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.body, 6);
    y = (int16_t)((y + words + gap) & ~1);
  } else {
    char at[24], of[24];
    const uint32_t dur = (uint32_t)app->player_dur_ms;
    const uint64_t now = app->scrubbing ? app->scrub_ms : app->player_pos_ms;
    const uint32_t pos = now > dur ? dur : (uint32_t)now;
    const bool here = app->row == ROW_BAR;
    (void)mpx_format_clock(pos, at, sizeof(at));
    (void)mpx_format_clock(dur, of, sizeof(of));
    mpx_ui_progress(ui, (MpxRect){x, y, w, bar}, pos, dur > 0u ? dur : 1u);
    /* The bar is thin; a line above and below it counts too. */
    mpx_ui_touch(ui, (MpxTouchTarget){
                         .rect = {x, (int16_t)(y - line), w, (int16_t)(2 * line + bar)},
                         .kind = MPX_TOUCH_SEEK,
                         .row = -1,
                         .col = -1});
    if (here) {
      const int16_t knob = (int16_t)((ui->sd ? 14 : mpx_ui_px(ui, 28)) & ~1);
      const int16_t to = (int16_t)(x + (int16_t)((uint64_t)w * pos / (dur > 0u ? dur : 1u)));
      mpx_ui_fill(ui,
                  (MpxRect){(int16_t)(to - knob / 2),
                            (int16_t)((y + bar / 2 - knob / 2) & ~1), knob, knob},
                  MPX_COLOR_ACCENT_RGBA8, (int16_t)(knob / 2));
    }
    y = (int16_t)((y + bar + 8) & ~1);
    mpx_ui_text(ui, (MpxRect){x, y, w, line}, at,
                app->scrubbing ? MPX_COLOR_TEXT_PRIMARY_RGBA8
                               : MPX_COLOR_TEXT_SECONDARY_RGBA8,
                ui->font.body, MPX_ALIGN_LEFT);
    if (app->chapter_count > 1u) {
      const int16_t side = (int16_t)(mpx_ui_width(ui, of, ui->font.body) + 2 * bar);
      mpx_ui_text(ui, (MpxRect){(int16_t)(x + side), y, (int16_t)(w - 2 * side), line},
                  app->chapters[mpx_player_chapter(app, pos)].title,
                  MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.body,
                  MPX_ALIGN_CENTER);
    }
    mpx_ui_text(ui, (MpxRect){x, y, w, line}, of, MPX_COLOR_TEXT_SECONDARY_RGBA8,
                ui->font.body, MPX_ALIGN_RIGHT);
    y = (int16_t)((y + line + gap) & ~1);
  }
  const bool still = app->player_paused || wrong != NULL;
  const char *const icons[] = {[BUTTON_PREVIOUS] = MPX_ICON_PREVIOUS,
                               [BUTTON_PLAY] = still ? MPX_ICON_PLAY : MPX_ICON_PAUSE,
                               [BUTTON_NEXT] = MPX_ICON_NEXT,
                               /* A small screen has no room for it. */
                               [BUTTON_CHAPTERS] = ui->sd ? NULL : MPX_ICON_TEXT,
                               [BUTTON_SPEED] = NULL};
  Button buttons[5];
  const size_t n = transport(app, buttons), speed = mpx_app_speed(app);
  int16_t button = x;
  for (size_t i = 0u; i < n; ++i) {
    const bool busy = buttons[i] == BUTTON_PLAY &&
                      (app->player_waiting || app->player_late);
    /* The others are known by their symbols. */
    const int16_t wide = mpx_ui_button(
        ui, button, y, ui->action, icons[buttons[i]],
        buttons[i] == BUTTON_CHAPTERS ? "Chapters"
        : buttons[i] != BUTTON_SPEED  ? NULL
        : speed == MPX_APP_SPEED_NORMAL
            ? "Speed"
            : mpx_app_speed_at(speed).label,
        app->col == i && (app->row == ROW_BUTTONS || wrong != NULL), busy);
    mpx_ui_touch(ui, (MpxTouchTarget){.rect = {button, y, wide, ui->action},
                                      .kind = MPX_TOUCH_CELL,
                                      .press = MPX_BTN_ACCEPT,
                                      .row = ROW_BUTTONS,
                                      .col = (int16_t)i});
    button = (int16_t)(button + wide + mpx_ui_px(ui, 20));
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
