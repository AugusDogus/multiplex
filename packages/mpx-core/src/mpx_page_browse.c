#include "mpx_ui.h"

#include <stdio.h>
#include <string.h>

/* Home, a library, a list of anything (collection, playlist, category), and
 * all libraries. */

/* Only titles on this server have options. */
static bool has_options(const MpxApp *app) {
  return !mpx_nav_on_watchlist(app) &&
         mpx_nav_has_options(mpx_app_focused_item(app));
}

static void open_options(MpxApp *app) {
  if (!has_options(app))
    return;
  mpx_panel_options(app, mpx_app_focused_item(app), false);
}

/* name is the page's, on one that has no other place for it, or NULL. */
static void render_hints(MpxUi *ui, bool options, bool back, bool tabs,
                         const char *name) {
  MpxHint hints[4] = {{MPX_HINT_CONFIRM, "Select"}};
  size_t n = 1u;
  if (options)
    hints[n++] = (MpxHint){MPX_HINT_MENU, "More"};
  if (back)
    hints[n++] = (MpxHint){MPX_HINT_BACK, "Back"};
  if (tabs)
    hints[n++] = (MpxHint){MPX_HINT_SHOULDERS, "Tabs"};
  if (name != NULL)
    mpx_ui_hints_beside(ui, name, hints, n);
  else
    mpx_ui_hints(ui, hints, n);
}

/* ---- Home ---------------------------------------------------------------- */

void mpx_page_home_tick(MpxApp *app, uint32_t pressed) {
  const size_t rows = mpx_app_home_rows(app);
  MpxShelf *shelf = app->home_row < rows ? &app->home[app->home_row] : NULL;
  app->home_pushed = false;
  if ((pressed & MPX_BTN_BACK) != 0u) {
    /* To the top first, then the menu. */
    if (app->home_row > 0u || (shelf != NULL && shelf->list.focus > 0u)) {
      app->home_row = 0u;
      if (rows > 0u) {
        app->home[0].list.focus = 0u;
        mpx_nav_scroll_shelf(app, &app->home[0].list);
      }
    } else {
      mpx_nav_open_menu(app);
    }
  } else if ((pressed & MPX_BTN_UP) != 0u) {
    if (app->home_row > 0u)
      mpx_nav_step_shelf(app, &app->home_row, -1);
  } else if ((pressed & MPX_BTN_DOWN) != 0u) {
    if (app->home_row + 1u < rows)
      mpx_nav_step_shelf(app, &app->home_row, 1);
  } else if ((pressed & (MPX_BTN_LEFT | MPX_BTN_RIGHT)) != 0u) {
    if (shelf == NULL ? (pressed & MPX_BTN_LEFT) != 0u
                      : !mpx_nav_move_shelf(app, &shelf->list, pressed))
      mpx_nav_open_menu(app);
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    mpx_app_open_item(app, mpx_app_focused_item(app));
  } else if ((pressed & MPX_BTN_PLAY_PAUSE) != 0u) {
    const MpxCatalogItem *item = mpx_app_focused_item(app);
    if (item != NULL && item->type != MPX_ITEM_ROOM &&
        item->type != MPX_ITEM_CHANNEL)
      mpx_nav_act(app, item, MPX_ACTION_PLAY);
  } else if ((pressed & MPX_BTN_MENU) != 0u) {
    open_options(app);
  }
}

void mpx_page_home_render(MpxUi *ui) {
  MpxApp *app = ui->app;
  const bool loading = app->home_load != MPX_LOAD_READY;
  const size_t rows = mpx_app_home_rows(app);
  MpxShelf *next = app->home_row + 1u < rows
                       ? &app->home[app->home_row + 1u]
                   : loading ? mpx_ui_blank(ui, 1u, MPX_SHAPE_POSTER)
                             : NULL;
  bool peeks = false;
  mpx_ui_ambient(ui, true);
  ui->logo_h = mpx_ui_px(ui, MPX_FRAME_SHELF_TOP_PX * 3 / 10);
  if (!loading && app->home_count == 0u) {
    mpx_ui_empty(ui, "Nothing here yet",
                 "Add something to a library on this server to see it here.");
  } else {
    mpx_ui_title_block(ui, mpx_app_focused_item(app), ui->sd ? ui->title_y : ui->page_y,
                       ui->sd ? 2 : 3);
    /* Shapes hold focus until the first shelf arrives. */
    MpxShelf *here = app->home_row < rows
                         ? &app->home[app->home_row]
                         : mpx_ui_blank(ui, 0u, MPX_SHAPE_STILL);
    peeks = mpx_ui_shelves(ui, here, next, true);
    mpx_ui_logos_near(ui, &here->list, here->items);
  }
  mpx_ui_rail(ui);
  render_hints(ui, has_options(app), false, false, NULL);
  if (next != NULL && !peeks && next->list.heading[0] != '\0')
    mpx_ui_below(ui, next->list.heading);
}

/* ---- Library and lists ---------------------------------------------------- */

static const char *const tab_labels[MPX_TAB_COUNT] = {
    "Recommended", "Library", "Collections", "Playlists", "Categories"};

static size_t shown_tabs(const MpxApp *app, uint8_t tabs[MPX_TAB_COUNT],
                         size_t *selected) {
  size_t n = 0u;
  *selected = 0u;
  for (uint8_t t = 0u; t < MPX_TAB_COUNT; ++t) {
    if ((app->tab_mask >> t & 1u) == 0u)
      continue;
    if (t == app->tab)
      *selected = n;
    tabs[n++] = t;
  }
  return n;
}

static void step_tab(MpxApp *app, int by, bool wrap) {
  uint8_t tabs[MPX_TAB_COUNT];
  size_t at, n = shown_tabs(app, tabs, &at);
  if (n < 2u)
    return;
  if (by < 0 && at == 0u) {
    if (!wrap) {
      mpx_nav_open_menu(app);
      return;
    }
    at = n;
  }
  at = by < 0 ? at - 1u : wrap ? (at + 1u) % n : at + 1u < n ? at + 1u : at;
  if (tabs[at] != app->tab)
    mpx_nav_set_tab(app, tabs[at]);
}

void mpx_page_library_step(MpxApp *app, int by) {
  uint8_t tabs[MPX_TAB_COUNT];
  size_t at, n = shown_tabs(app, tabs, &at);
  const int to = (int)at + by;
  if (by != 0 && to >= 0 && to < (int)n)
    mpx_nav_set_tab(app, tabs[to]);
}

static void scroll_grid(MpxApp *app) {
  MpxList *list = &app->grid.list;
  /* The focused row is always the whole one, and more shows under it. */
  int32_t to = (int32_t)list->focus / mpx_nav_grid_columns(app);
  /* A song has some before it on the page. */
  if (list->shape == MPX_SHAPE_ROW)
    to = to > 6 ? to - 6 : 0;
  if (to == list->scroll_to)
    return;
  list->scroll_from = list->scroll_to;
  list->scroll_to = to;
  list->scroll_ms = app->now_ms;
}

void mpx_page_grid_focus(MpxApp *app, uint32_t index) {
  app->grid.list.focus = index;
  scroll_grid(app);
}

static bool has_letters(const MpxApp *app) {
  return app->screen == MPX_SCREEN_LIBRARY && app->tab == MPX_TAB_LIBRARY &&
         app->letters_load != MPX_LOAD_IDLE && app->letter_count > 1u;
}

/* The grid leaves them room while they are still to come, so nothing moves then. */
static bool room_for_letters(const MpxApp *app) {
  return has_letters(app) ||
         (app->screen == MPX_SCREEN_LIBRARY && app->tab == MPX_TAB_LIBRARY &&
          app->letters_load == MPX_LOAD_WANTED);
}

static size_t letter_at(const MpxApp *app, uint32_t index) {
  size_t at = 0u;
  for (size_t i = 0u; i < app->letter_count; ++i)
    if (app->letters[i].offset <= index)
      at = i;
  return at;
}

enum { ROW_TABS = 0, ROW_CHIPS = 1, ROW_GRID = 2, ROW_LETTERS = 3 };

/* Returns false when focus should leave the grid upward. */
static bool tick_grid(MpxApp *app, uint32_t pressed) {
  MpxList *list = &app->grid.list;
  const uint32_t columns = (uint32_t)mpx_nav_grid_columns(app);
  const uint32_t col = list->focus % columns;
  if ((pressed & MPX_BTN_LEFT) != 0u) {
    if (col == 0u)
      mpx_nav_open_menu(app);
    else
      --list->focus;
  } else if ((pressed & MPX_BTN_RIGHT) != 0u) {
    if (col + 1u < columns && list->focus + 1u < list->total)
      ++list->focus;
    else if (has_letters(app) && !app->repeating)
      app->row = ROW_LETTERS;
  } else if ((pressed & MPX_BTN_UP) != 0u) {
    if (list->focus < columns)
      return false;
    list->focus -= columns;
  } else if ((pressed & MPX_BTN_DOWN) != 0u) {
    if (list->focus + columns < list->total)
      list->focus += columns;
    else if (list->total > 0u && list->focus / columns <
                                     (list->total - 1u) / columns)
      list->focus = list->total - 1u;
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    mpx_app_open_item(app, mpx_app_focused_item(app));
    return true;
  } else if ((pressed & MPX_BTN_PLAY_PAUSE) != 0u) {
    const MpxCatalogItem *item = mpx_app_focused_item(app);
    if (mpx_nav_on_watchlist(app)) /* plex.tv knows it, and not this server. */
      mpx_app_open_item(app, item);
    else if (item != NULL && list->shape != MPX_SHAPE_CARD &&
        item->kind != MPX_MEDIA_PHOTO)
      mpx_nav_act(app, item, MPX_ACTION_PLAY);
    return true;
  } else if ((pressed & MPX_BTN_MENU) != 0u) {
    open_options(app);
    return true;
  }
  scroll_grid(app);
  return true;
}

static void tick_letters(MpxApp *app, uint32_t pressed) {
  size_t at = letter_at(app, app->grid.list.focus);
  if ((pressed & (MPX_BTN_LEFT | MPX_BTN_ACCEPT | MPX_BTN_BACK)) != 0u) {
    app->row = ROW_GRID;
    return;
  }
  if ((pressed & MPX_BTN_UP) != 0u && at > 0u)
    --at;
  else if ((pressed & MPX_BTN_DOWN) != 0u && at + 1u < app->letter_count)
    ++at;
  else
    return;
  app->grid.list.focus = app->letters[at].offset;
  scroll_grid(app);
}

/* A grid of its own, under the header of a collection or a playlist. */
static void tick_list(MpxApp *app, uint32_t pressed) {
  const MpxCatalogItem *item = mpx_play_list_open(app);
  MpxItemAction actions[5];
  const size_t n = item != NULL ? mpx_nav_actions(app, item, actions) : 0u;
  if (item == NULL || app->row > 0u) {
    if (!tick_grid(app, pressed) && n > 0u)
      app->row = app->col = 0u;
  } else if ((pressed & MPX_BTN_DOWN) != 0u) {
    if (app->grid.list.total > 0u)
      app->row = 1u;
  } else if ((pressed & MPX_BTN_PLAY_PAUSE) != 0u) {
    mpx_play_list_play(app, item);
  } else if ((pressed & MPX_BTN_MENU) != 0u) {
    if (n > 0u && actions[n - 1u] == MPX_ACTION_MORE)
      mpx_nav_act(app, item, MPX_ACTION_MORE);
  } else if ((pressed & MPX_BTN_UP) == 0u &&
             !mpx_nav_move_actions(app, item, pressed)) {
    mpx_nav_open_menu(app);
  }
}

void mpx_page_library_tick(MpxApp *app, uint32_t pressed) {
  const bool library = app->screen == MPX_SCREEN_LIBRARY;
  const bool grid = !library || app->tab != MPX_TAB_RECOMMENDED;
  if (library && app->row == ROW_LETTERS) {
    tick_letters(app, pressed);
    return;
  }
  if ((pressed & MPX_BTN_BACK) != 0u) {
    if (mpx_nav_back(app))
      return;
    if (app->row > ROW_TABS) {
      app->row = ROW_TABS;
      app->grid.list.focus = 0u;
      scroll_grid(app);
    } else {
      mpx_nav_open_menu(app);
    }
    return;
  }
  if (library && (pressed & (MPX_BTN_L1 | MPX_BTN_R1)) != 0u) {
    uint8_t row = app->row;
    step_tab(app, (pressed & MPX_BTN_L1) != 0u ? -1 : 1, true);
    app->row = row == ROW_TABS             ? ROW_TABS
               : app->tab == MPX_TAB_RECOMMENDED ? 1u
                                                 : ROW_GRID;
    return;
  }
  if (!library) {
    tick_list(app, pressed);
    return;
  }
  if (app->row == ROW_TABS) {
    if ((pressed & MPX_BTN_LEFT) != 0u)
      step_tab(app, -1, false);
    else if ((pressed & MPX_BTN_RIGHT) != 0u)
      step_tab(app, 1, false);
    else if ((pressed & (MPX_BTN_DOWN | MPX_BTN_ACCEPT)) != 0u)
      app->row = !grid                          ? 1u
                 : app->tab == MPX_TAB_LIBRARY ? ROW_CHIPS
                                               : ROW_GRID;
    return;
  }
  if (grid && app->row == ROW_CHIPS) {
    if ((pressed & MPX_BTN_LEFT) != 0u) {
      if (app->col == 0u)
        mpx_nav_open_menu(app);
      else
        app->col = 0u;
    } else if ((pressed & MPX_BTN_RIGHT) != 0u) {
      app->col = 1u;
    } else if ((pressed & MPX_BTN_UP) != 0u) {
      app->row = ROW_TABS;
    } else if ((pressed & MPX_BTN_DOWN) != 0u) {
      app->row = ROW_GRID;
    } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
      mpx_panel_open(app, app->col == 0u ? MPX_PANEL_FILTER : MPX_PANEL_SORT);
    }
    return;
  }
  if (grid) {
    if (!tick_grid(app, pressed))
      app->row = app->tab == MPX_TAB_LIBRARY ? ROW_CHIPS : ROW_TABS;
    return;
  }
  /* Recommended: rows are shelves, under the tabs. */
  MpxShelf *shelf = app->row <= app->shelf_count
                        ? &app->shelves[app->row - 1u]
                        : NULL;
  if ((pressed & MPX_BTN_UP) != 0u)
    --app->row;
  else if ((pressed & MPX_BTN_DOWN) != 0u) {
    if (app->row < app->shelf_count)
      ++app->row;
  } else if ((pressed & (MPX_BTN_LEFT | MPX_BTN_RIGHT)) != 0u) {
    if (shelf == NULL ? (pressed & MPX_BTN_LEFT) != 0u
                      : !mpx_nav_move_shelf(app, &shelf->list, pressed))
      mpx_nav_open_menu(app);
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    mpx_app_open_item(app, mpx_app_focused_item(app));
  } else if ((pressed & MPX_BTN_PLAY_PAUSE) != 0u) {
    mpx_nav_act(app, mpx_app_focused_item(app), MPX_ACTION_PLAY);
  } else if ((pressed & MPX_BTN_MENU) != 0u) {
    open_options(app);
  }
}

/* What a library is narrowed to: "Comedy", or "Comedy + 1" with one more. */
static const char *filtered_by(const MpxApp *app, char *out, size_t cap) {
  const MpxFilter *first = NULL;
  unsigned more = 0u;
  for (size_t i = 0u; i < app->filter_count; ++i) {
    const MpxFilter *f = &app->filters[i];
    if (f->set.key[0] == '\0')
      continue;
    if (first == NULL)
      first = f;
    else
      ++more;
  }
  if (first == NULL)
    return "All";
  const char *name = first->flag ? first->title : first->set.title;
  if (more == 0u)
    return name;
  snprintf(out, cap, "%s + %u", name, more);
  return out;
}

/* Filter and sort, then how many there are. Returns the y below. */
static int16_t render_chips(MpxUi *ui, int16_t y) {
  static const char *const sorts[] = {"By Title", "By Date Added", "By Year",
                                      "By Rating"};
  const MpxApp *app = ui->app;
  const int16_t h = ui->sd ? (int16_t)((ui->font.body + 8) & ~1) : ui->tab_h;
  const bool here = app->row == ROW_CHIPS;
  /* The first letter first, but the newest and the best. */
  const bool falls = app->sort_back != (app->sort != 0u);
  int16_t x = ui->x;
  char which[64];
  ui->chips = true;
  for (int16_t i = 0; i < 2; ++i) {
    const char *label = i == 0 ? filtered_by(app, which, sizeof(which))
                               : sorts[app->sort & 3u];
    /* A studio's name can take the whole line. */
    if (mpx_ui_width(ui, label, ui->font.body) > ui->w / 2)
      label = "Filtered";
    const int16_t w = mpx_ui_button(ui, x, y, h,
                                    i == 0  ? MPX_ICON_FILTER
                                    : falls ? MPX_ICON_DOWN
                                            : MPX_ICON_UP,
                                    label, here && app->col == i,
                                    app->grid.list.again == MPX_AGAIN_OTHER &&
                                        app->chip == i);
    mpx_ui_touch(ui, (MpxTouchTarget){.rect = {x, y, w, h},
                                      .kind = MPX_TOUCH_CELL,
                                      .press = MPX_BTN_ACCEPT,
                                      .row = ROW_CHIPS,
                                      .col = i});
    x = (int16_t)(x + w + (ui->sd ? 8 : mpx_ui_px(ui, i == 0 ? 16 : 32)));
  }
  ui->chips = false;
  if (app->grid.list.load == MPX_LOAD_READY) {
    char count[24];
    (void)mpx_format_item_count(app->grid.list.total, count, sizeof(count));
    mpx_ui_text(ui, (MpxRect){x, y, 260, h}, count,
                MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.caption,
                MPX_ALIGN_LEFT);
  }
  return (int16_t)(y + h);
}

static void render_letters(MpxUi *ui, int16_t top) {
  const MpxApp *app = ui->app;
  const int16_t w = (int16_t)(ui->font.body + 6);
  const int16_t x = (int16_t)(ui->safe.x + ui->safe.w - w);
  const int16_t room = (int16_t)(ui->floor - top);
  const bool here = app->row == ROW_LETTERS;
  const size_t count = app->letter_count;
  size_t at = letter_at(app, app->grid.list.focus);
  /* SD shows as many as fit at a readable size, around the current one. */
  int16_t step = (int16_t)(room / (int16_t)count);
  size_t fit = count, first = 0u;
  /* Kana, characters and accented letters are taller than plain capitals. */
  int16_t least = ui->font.caption;
  for (size_t i = 0u; i < count; ++i)
    if ((uint8_t)app->letters[i].label[0] >= 0x80u)
      least = (int16_t)(mpx_ui_line(ui->font.caption) - 2);
  if (step < least) {
    step = (int16_t)(least & ~1);
    fit = (size_t)(room / step);
    first = at > fit / 2u ? at - fit / 2u : 0u;
    if (first + fit > count)
      first = count - fit;
  }
  const int16_t most = ui->sd ? (int16_t)(2 * ui->font.caption) : mpx_ui_px(ui, 36);
  if (step > most && most >= least)
    step = most;
  top = (int16_t)((top + (room - (int16_t)fit * step) / 2) & ~1);
  /* The backdrop reaches this far, so the letters stand on a strip. */
  mpx_ui_fill(ui, (MpxRect){x, top, w, (int16_t)((int16_t)fit * (step & ~1))},
              mpx_ui_surface(ui, MPX_COLOR_SURFACE2_RGBA8, 0xE6u),
              (int16_t)(w / 2));
  for (size_t i = first; i < count && i < first + fit; ++i) {
    MpxRect r = {x, (int16_t)((top + (int16_t)(i - first) * step) & ~1), w,
                 (int16_t)(step & ~1)};
    mpx_ui_touch(ui, (MpxTouchTarget){.rect = r,
                                      .kind = MPX_TOUCH_LETTER,
                                      .row = ROW_GRID,
                                      .col = -1,
                                      .index = app->letters[i].offset});
    const bool up = i == first && first > 0u;
    const bool down = i + 1u == first + fit && first + fit < count;
    if (up || down) {
      /* More of the alphabet lies past this end. */
      mpx_ui_icon(ui, r, up ? MPX_ICON_UP : MPX_ICON_DOWN,
                  MPX_COLOR_TEXT_SECONDARY_RGBA8);
      continue;
    }
    if (i == at && (here || !ui->sd))
      mpx_ui_fill(ui, r,
                  here ? MPX_COLOR_ACCENT_RGBA8
                       : mpx_ui_surface(ui, MPX_COLOR_SURFACE4_RGBA8, 0xFFu),
                  (int16_t)(r.h / (ui->sd ? 4 : 2)));
    mpx_ui_text(ui, r, app->letters[i].label,
                i == at && here ? MPX_COLOR_ON_ACCENT_RGBA8
                : i == at       ? MPX_COLOR_TEXT_PRIMARY_RGBA8
                                : MPX_COLOR_TEXT_SECONDARY_RGBA8,
                ui->font.note, MPX_ALIGN_CENTER);
  }
}

/* Where each poster of a grid goes. */
typedef struct Grid {
  MpxRect size;
  int16_t columns, gap, drop, pitch, top;
  bool focused;
} Grid;

/* The name under poster i, as wide as that. The focused one may use most of the
 * gap, or run on under the poster beside it, which then keeps its own name to
 * itself. */
static void render_name(MpxUi *ui, const Grid *grid, MpxRect tile, uint32_t i,
                        const MpxCatalogItem *item) {
  const MpxApp *app = ui->app;
  const MpxList *list = &app->grid.list;
  const uint32_t columns = (uint32_t)grid->columns;
  const int16_t most = (int16_t)(tile.w + grid->gap - mpx_ui_px(ui, 14));
  const uint32_t focus = list->focus;
  const bool here = grid->focused && i == focus;
  const bool end = focus % columns + 1u == columns;
  const MpxCatalogItem *lead = mpx_list_at(list, app->grid.items, focus);
  if (item == NULL) {
    mpx_ui_caption(ui, (MpxRect){tile.x, (int16_t)(tile.y + tile.h + grid->drop), tile.w, 0},
                   list->shape, NULL, false, MPX_ALIGN_LEFT);
    return;
  }
  const bool runs_on =
      grid->focused && lead != NULL &&
      mpx_ui_width(ui, mpx_ui_tile_name(ui, list->shape, lead), ui->font.caption) >
          (end ? tile.w : most);
  if (runs_on && (end ? i + 1u == focus : i == focus + 1u) &&
      i / columns == focus / columns)
    return;
  MpxRect at = {tile.x, (int16_t)(tile.y + tile.h + grid->drop), tile.w, 0};
  if (here && !end)
    at.w = most;
  if (here && runs_on) {
    at.w = (int16_t)(2 * tile.w + grid->gap);
    if (end)
      at.x = (int16_t)(tile.x + tile.w - at.w);
  }
  mpx_ui_caption(ui, at, list->shape, item, here,
                 here && runs_on && end ? MPX_ALIGN_RIGHT : MPX_ALIGN_LEFT);
}

/* top is where its first tiles are, and on SD where they may lift to. */
static void render_grid(MpxUi *ui, int16_t top, bool focused) {
  MpxApp *app = ui->app;
  MpxList *list = &app->grid.list;
  const int16_t letters =
      !room_for_letters(app) ? 0
      : ui->sd          ? (int16_t)(ui->font.body + 6 + ui->rim + ui->lift)
                        : mpx_ui_px(ui, 64);
  const int16_t room = (int16_t)(ui->w - (letters > 0 ? letters : mpx_ui_frame(ui)));
  const bool poster = list->shape != MPX_SHAPE_CARD;
  Grid grid = {.size = mpx_ui_tile_size(ui, list->shape),
               .columns = (int16_t)mpx_nav_grid_columns(app),
               .gap = ui->gap,
               .focused = focused};
  /* How far a lifted tile passes its place, with its glow or some air. */
  const int16_t reach = (int16_t)(
      (ui->rim + ui->lift * grid.size.h / grid.size.w +
       (ui->sd      ? 5
        : ui->glass ? (int16_t)MPX_FOCUS_GLOW_RADIUS_PX
                    : 6)) &
      ~1);
  if (!poster) {
    grid.size.w =
        (int16_t)((room - (grid.columns - 1) * grid.gap) / grid.columns);
    grid.size.h = (int16_t)((grid.size.w * (int32_t)MPX_TILE_STILL_ASPECT_H /
                             (int32_t)MPX_TILE_STILL_ASPECT_W) &
                            ~1);
    if (app->screen == MPX_SCREEN_LIBRARIES)
      grid.size.h = ui->sd ? (int16_t)(ui->action + 6) : mpx_ui_px(ui, 96);
  }
  grid.top = (int16_t)((ui->sd ? top + reach : top) & ~1);
  grid.drop = mpx_ui_name_drop(ui, grid.size);
  /* Posters go on under the hints on other televisions, and melt here. */
  const int16_t end =
      ui->sd ? ui->floor : (int16_t)((ui->hint_y - mpx_ui_px(ui, 6)) & ~1);
  /* A name under every poster, and what it is where there are lines for it. */
  const int16_t caption =
      !poster ? 0
              : (int16_t)(grid.drop + mpx_ui_line(ui->font.caption) +
                          (ui->glass ? mpx_ui_line(ui->font.note) : 0));
  if (poster) {
    /* The columns are the rule, and the posters give. */
    const int16_t wide =
        (int16_t)((room - (grid.columns - 1) * grid.gap) / grid.columns);
    if (!ui->sd || grid.size.w > wide)
      grid.size.w = wide;
    grid.size.h =
        list->shape == MPX_SHAPE_ALBUM
            ? (int16_t)(grid.size.w & ~1)
        : list->shape == MPX_SHAPE_PHOTO ? mpx_ui_tile_size(ui, list->shape).h
            : (int16_t)((grid.size.w * (int32_t)MPX_TILE_POSTER_ASPECT_H /
                         (int32_t)MPX_TILE_POSTER_ASPECT_W) &
                        ~1);
    grid.gap =
        (int16_t)((room - grid.columns * grid.size.w) / (grid.columns - 1));
  }
  /* The next row's lifted tile clears this row's names. */
  grid.pitch =
      (int16_t)((grid.size.h + caption + (poster ? reach : grid.gap) + 1) & ~1);
  int32_t scroll = list->scroll_to * grid.pitch;
  uint64_t age = app->now_ms - list->scroll_ms;
  if (ui->glass && age < MPX_MOTION_LIFT_MS)
    scroll = mpx_lerp_i32_q16(
        list->scroll_from * grid.pitch, scroll,
        mpx_ease_out_cubic_q16(
            (mpx_q16_t)(age * MPX_Q16_ONE / MPX_MOTION_LIFT_MS)));
  MpxRect clip = {(int16_t)(ui->x - reach), (int16_t)(grid.top - reach),
                  (int16_t)(room + 2 * reach),
                  (int16_t)(end - grid.top + reach)};
  if (ui->status == MPX_OK)
    ui->status = mpx_draw_clip_push(ui->list, clip, ui->layer);
  const uint32_t columns = (uint32_t)grid.columns;
  const uint32_t from = (uint32_t)(scroll / grid.pitch) * columns;
  /* Until the first page says how many there are, shapes past the end of the page. */
  const uint32_t total = list->load == MPX_LOAD_READY ? list->total : UINT32_MAX;
  bool cut = false;
  for (int pass = 0; pass < 2; ++pass) {
    for (uint32_t i = from; i < total; ++i) {
      int32_t y = grid.top + (int32_t)(i / columns) * grid.pitch - scroll;
      if (y >= end)
        break;
      bool here = focused && i == list->focus;
      if (here != (pass == 1))
        continue;
      MpxRect r = {(int16_t)(ui->x + (int16_t)(i % columns) *
                                         (grid.size.w + grid.gap)),
                   (int16_t)(y & ~1), grid.size.w, grid.size.h};
      const MpxCatalogItem *item = mpx_list_at(list, app->grid.items, i);
      mpx_ui_tile(ui, r, list->shape, item, here, true);
      if (list->shape == MPX_SHAPE_PHOTO && item != NULL)
        mpx_ui_kind_badge(ui, r, item);
      mpx_ui_touch(ui, (MpxTouchTarget){
                           .rect = r,
                           .kind = MPX_TOUCH_TILE,
                           .press = MPX_BTN_ACCEPT,
                           .row = app->screen == MPX_SCREEN_LIBRARY ? ROW_GRID
                                  : mpx_play_list_open(app) != NULL ? 1
                                                                    : -1,
                           .col = -1,
                           .index = i,
                           .list = list});
      if (y + grid.size.h > end)
        cut = true;
      else if (poster && y + grid.size.h + caption <= end && y >= grid.top - reach)
        render_name(ui, &grid, r, i, item);
    }
  }
  /* A row that does not fit melts away instead of ending in a hard line. */
  const int16_t melt = (int16_t)((grid.size.h / 5) & ~1);
  if (cut && ui->status == MPX_OK) {
    mpx_ui_shade(ui, (MpxRect){clip.x, (int16_t)(end - melt), clip.w, melt}, 0u,
                 0u, 255u, 255u);
  }
  if (ui->status == MPX_OK)
    ui->status = mpx_draw_clip_pop(ui->list, ui->layer);
}

/* The name of a collection or an album of photos, what is in it, and Play. Returns
 * where its grid goes. As on every page, focus under the buttons moves up what has
 * it, and SD, which has fewer lines to move, keeps them. */
static int16_t render_head(MpxUi *ui, const MpxCatalogItem *list) {
  MpxApp *app = ui->app;
  MpxItemAction actions[5];
  const MpxCatalogItem head = mpx_play_list_head(app);
  int16_t y = mpx_ui_title_block(ui, &head, ui->page_y, ui->sd ? 1 : 3);
  if (!ui->sd && app->row > 0u)
    return (int16_t)(ui->shelf_y + mpx_ui_px(ui, 24));
  y = ui->sd ? (int16_t)((y + mpx_ui_px(ui, 20)) & ~1) : ui->shelf_y;
  if (mpx_nav_actions(app, list, actions) > 0u) {
    ui->row = 0;
    (void)mpx_ui_actions(ui, list, y, app->row == 0u);
  }
  return (int16_t)(y + ui->action + mpx_ui_px(ui, ui->sd ? 12 : 32));
}

/* A small title and, beside it, how much there is. */
static void render_title(MpxUi *ui, const char *title, uint32_t items) {
  const int16_t h = mpx_ui_line(ui->font.title);
  char count[24] = "";
  if (items > 0u)
    (void)mpx_format_item_count(items, count, sizeof(count));
  const int16_t beside = mpx_ui_width(ui, count, ui->font.caption);
  int16_t w = mpx_ui_width(ui, title, ui->font.title);
  if (w > ui->w - beside - ui->gap)
    w = (int16_t)(ui->w - beside - ui->gap);
  mpx_ui_text(ui, (MpxRect){ui->x, ui->head_y, w, h}, title,
              MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.title, MPX_ALIGN_LEFT);
  mpx_ui_text(ui,
              (MpxRect){(int16_t)(ui->x + w + ui->gap),
                        (int16_t)((ui->head_y + (ui->sd ? 0 : mpx_ui_px(ui, 6))) & ~1),
                        beside, h},
              count, MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.caption,
              MPX_ALIGN_LEFT);
}

void mpx_ui_library_tabs(MpxUi *ui) {
  const MpxApp *app = ui->app;
  uint8_t tabs[MPX_TAB_COUNT];
  const char *labels[MPX_TAB_COUNT];
  size_t selected, n = shown_tabs(app, tabs, &selected);
  for (size_t i = 0u; i < n; ++i)
    labels[i] = tab_labels[tabs[i]];
  const int16_t x = ui->x, w = ui->w;
  if (!ui->sd) {
    /* Whose tabs they are, on their own line and left, where any picture is dark. */
    const int16_t most = (int16_t)(w / 3), gap = mpx_ui_px(ui, 32);
    const int16_t own = mpx_ui_width(ui, app->libraries[app->library].title, ui->font.title);
    const int16_t wide = own < most ? own : most;
    mpx_ui_text(ui, (MpxRect){x, ui->top, wide, ui->tab_h},
                app->libraries[app->library].title, MPX_COLOR_TEXT_PRIMARY_RGBA8,
                ui->font.title, MPX_ALIGN_LEFT);
    ui->x = (int16_t)(x + wide + gap);
    ui->w = (int16_t)(w - wide - gap);
  }
  mpx_ui_tabs(ui, labels, n, selected, app->row == ROW_TABS);
  ui->x = x;
  ui->w = w;
}

void mpx_page_library_render(MpxUi *ui) {
  MpxApp *app = ui->app;
  bool peeks = false;
  const bool library = app->screen == MPX_SCREEN_LIBRARY;
  const bool on_grid =
      library ? app->row == ROW_GRID && app->tab != MPX_TAB_RECOMMENDED
              : app->row > 0u || mpx_play_list_open(app) == NULL;
  const MpxCatalogItem *list = library ? NULL : mpx_play_list_open(app);
  /* A tab of tiles says nothing over the picture, which SD can show more of. */
  const int16_t words = ui->sd && library && app->tab > MPX_TAB_LIBRARY
                            ? (int16_t)(ui->w / 4)
                            : ui->copy_w;
  if ((library && app->tab == MPX_TAB_RECOMMENDED) ||
      app->grid.list.shape == MPX_SHAPE_CARD)
    mpx_ui_ambient_beside(ui, words);
  else
    mpx_ui_ambient_tiles(ui, words);
  if (library)
    mpx_ui_library_tabs(ui);
  if (library && app->tab == MPX_TAB_RECOMMENDED) {
    size_t row = app->row > 0u ? app->row - 1u : 0u;
    const MpxCatalogItem *item =
        row < app->shelf_count
            ? mpx_list_at(&app->shelves[row].list, app->shelves[row].items,
                          app->shelves[row].list.focus)
            : NULL;
    if (app->shelves_load == MPX_LOAD_READY && app->shelf_count == 0u) {
      mpx_ui_empty(ui, "Nothing to recommend yet",
                   "Everything in this library is under Library.");
    } else {
      mpx_ui_title_block(ui, item, ui->title_y, ui->sd ? 2 : 3);
      const bool loading = app->shelf_count == 0u;
      row = row < app->shelf_count ? row : 0u;
      ui->row = (int16_t)(row + 1u);
      MpxShelf *here =
          loading ? mpx_ui_blank(ui, 0u, MPX_SHAPE_POSTER) : &app->shelves[row];
      MpxShelf *next = loading ? mpx_ui_blank(ui, 1u, MPX_SHAPE_POSTER)
                       : row + 1u < app->shelf_count ? &app->shelves[row + 1u]
                                                     : NULL;
      peeks = mpx_ui_shelves(ui, here, next, app->row > 0u);
      mpx_ui_logos_near(ui, &here->list, here->items);
    }
  } else {
    int16_t y;
    if (list != NULL) {
      y = render_head(ui, list);
    } else if (!library) {
      render_title(ui, app->grid.list.heading,
                   app->grid.list.load == MPX_LOAD_READY ? app->grid.list.total : 0u);
      /* The outline of the first row stays clear of it. */
      y = ui->sd ? (int16_t)(ui->head_y + mpx_ui_line(ui->font.title) +
                             mpx_ui_px(ui, 12))
                 : mpx_ui_px(ui, 150);
    } else {
      const bool chips = app->tab == MPX_TAB_LIBRARY;
      y = ui->sd ? (int16_t)(ui->top + ui->tab_h + mpx_ui_px(ui, 16))
                 : mpx_ui_px(ui, 99);
      if (chips)
        y = render_chips(ui, (int16_t)(y & ~1));
      if (!ui->sd)
        y = (int16_t)(y + mpx_ui_px(ui, 24));
    }
    y = (int16_t)(y & ~1);
    if (app->grid.list.load == MPX_LOAD_READY && app->grid.list.total == 0u)
      mpx_ui_empty(ui,
                   mpx_nav_on_watchlist(app) ? "Nothing on your Watchlist yet"
                                             : "Nothing here",
                   mpx_nav_on_watchlist(app)
                       ? "Add a movie or show from its page and it shows up here."
                   : library && app->tab == MPX_TAB_LIBRARY && mpx_app_filtered(app)
                       ? "Nothing in this library matches its filters."
                       : "This list is empty on the server.");
    else
      render_grid(ui, y, on_grid);
    if (has_letters(app))
      render_letters(ui, (int16_t)(y + (ui->sd ? 12 : 0)));
  }
  mpx_ui_rail(ui);
  const bool on_tile =
      on_grid || (library && app->tab == MPX_TAB_RECOMMENDED && app->row > 0u);
  const bool more = library && app->tab == MPX_TAB_RECOMMENDED && app->row > 0u &&
                    !peeks && app->row < app->shelf_count;
  /* SD needs all of the line its tabs are on. */
  render_hints(ui, on_tile && has_options(app), true, library,
               library && ui->sd && !more ? app->libraries[app->library].title : NULL);
  if (more)
    mpx_ui_below(ui, app->shelves[app->row].list.heading);
}

/* ---- All libraries -------------------------------------------------------- */

void mpx_page_libraries_tick(MpxApp *app, uint32_t pressed) {
  if ((pressed & MPX_BTN_BACK) != 0u) {
    if (app->grid.list.focus > 0u)
      app->grid.list.focus = 0u;
    else
      mpx_nav_open_menu(app);
  } else if ((pressed & MPX_BTN_MENU) != 0u) {
    /* Live TV, after them, has no options. */
    if (app->grid.list.focus < app->library_count) {
      app->panel_library = (uint16_t)app->grid.list.focus;
      mpx_panel_open(app, MPX_PANEL_LIBRARY);
    }
  } else {
    (void)tick_grid(app, pressed);
  }
}

void mpx_page_libraries_render(MpxUi *ui) {
  const MpxApp *app = ui->app;
  mpx_ui_ambient_beside(ui, (int16_t)(ui->sd ? ui->w / 2 : ui->copy_w));
  render_title(ui, "All Libraries", 0u);
  const int16_t h = mpx_ui_line(ui->font.title);
  const int16_t y = ui->sd ? (int16_t)(ui->head_y + h + 4) : mpx_ui_px(ui, 142);
  mpx_ui_text(ui, (MpxRect){ui->x, y, ui->w, h},
              app->server_name[0] != '\0' ? app->server_name : "Your Plex server",
              MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.title, MPX_ALIGN_LEFT);
  render_grid(ui, ui->sd ? (int16_t)(y + h) : mpx_ui_px(ui, 206), true);
  mpx_ui_rail(ui);
  render_hints(ui, app->grid.list.focus < app->library_count, true, false, NULL);
}
