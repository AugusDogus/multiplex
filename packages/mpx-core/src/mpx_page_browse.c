#include "mpx_ui.h"

#include <stdio.h>
#include <string.h>

/* Home, a library, a list of anything (collection, playlist, category), and
 * all libraries. */

static const MpxHint browse_hints[] = {{MPX_HINT_CONFIRM, "Select"},
                                       {MPX_HINT_MENU, "Options"},
                                       {MPX_HINT_BACK, "Back"},
                                       {MPX_HINT_SHOULDERS, "Tabs"}};

static void open_options(MpxApp *app) {
  const MpxCatalogItem *item = mpx_app_focused_item(app);
  if (item == NULL || item->type == MPX_ITEM_ROOM ||
      item->type == MPX_ITEM_CHANNEL || item->type == MPX_ITEM_CATEGORY ||
      item->type == MPX_ITEM_COLLECTION || item->type == MPX_ITEM_PLAYLIST)
    return;
  app->panel_item = *item;
  mpx_panel_open(app, MPX_PANEL_ITEM);
}

/* ---- Home ---------------------------------------------------------------- */

void mpx_page_home_tick(MpxApp *app, uint32_t pressed) {
  MpxShelf *shelf =
      app->home_row < app->home_count ? &app->home[app->home_row] : NULL;
  if ((pressed & MPX_BTN_BACK) != 0u) {
    /* To the top first, then the menu. */
    if (app->home_row > 0u || (shelf != NULL && shelf->list.focus > 0u)) {
      app->home_row = 0u;
      if (app->home_count > 0u) {
        app->home[0].list.focus = 0u;
        mpx_nav_scroll_shelf(app, &app->home[0].list);
      }
    } else {
      mpx_nav_open_menu(app);
    }
  } else if ((pressed & MPX_BTN_UP) != 0u) {
    if (app->home_row > 0u)
      --app->home_row;
  } else if ((pressed & MPX_BTN_DOWN) != 0u) {
    if (app->home_row + 1u < app->home_count)
      ++app->home_row;
  } else if ((pressed & (MPX_BTN_LEFT | MPX_BTN_RIGHT)) != 0u) {
    if (shelf == NULL ? (pressed & MPX_BTN_LEFT) != 0u
                      : !mpx_nav_move_shelf(app, &shelf->list, pressed))
      mpx_nav_open_menu(app);
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    mpx_app_open_item(app, mpx_app_focused_item(app));
  } else if ((pressed & MPX_BTN_PLAY_PAUSE) != 0u) {
    const MpxCatalogItem *item = mpx_app_focused_item(app);
    if (item != NULL && item->type != MPX_ITEM_ROOM &&
        item->type != MPX_ITEM_CHANNEL &&
        shelf->list.source != MPX_SOURCE_DISCOVER)
      mpx_nav_act(app, item, MPX_ACTION_PLAY);
  } else if ((pressed & MPX_BTN_MENU) != 0u) {
    if (shelf != NULL && shelf->list.source != MPX_SOURCE_DISCOVER)
      open_options(app);
  }
}

/* The focused shelf at its fixed place, and the next one under it. */
static void shelf_stack(MpxUi *ui, const MpxShelf *shelves, size_t count,
                        size_t row, bool focused) {
  if (row < count)
    mpx_ui_shelf(ui, &shelves[row].list, shelves[row].items, ui->x, ui->w,
                 ui->shelf_y, focused);
}

void mpx_page_home_render(MpxUi *ui) {
  MpxApp *app = ui->app;
  mpx_ui_ambient(ui, true);
  if (app->home_load == MPX_LOAD_READY && app->home_count == 0u) {
    mpx_ui_empty(ui, "Nothing here yet",
                 "Add something to a library on this server to see it here.");
  } else {
    /* Home has no tabs, so its title starts where they would. */
    mpx_ui_title_block(ui, mpx_app_focused_item(app), ui->title_y,
                       3);
    if (app->home_count > 0u) {
      shelf_stack(ui, app->home, app->home_count, app->home_row, true);
    } else {
      /* Shapes that hold focus until the first shelf arrives. */
      MpxShelf *blank = &app->shelves[MPX_APP_PAGE_SHELVES - 1u];
      mpx_list_init(&blank->list, blank->items, MPX_APP_SHELF_ITEMS,
                    MPX_APP_SHELF_PAGE, MPX_SHAPE_STILL, "Continue Watching");
      mpx_ui_shelf(ui, &blank->list, blank->items, ui->x, ui->w, ui->shelf_y,
                   true);
    }
  }
  mpx_ui_rail(ui);
  /* Only titles on this server have options. */
  const MpxCatalogItem *item = mpx_app_focused_item(app);
  const bool options = item != NULL && item->type != MPX_ITEM_ROOM &&
                       item->type != MPX_ITEM_CHANNEL &&
                       app->home[app->home_row].list.source !=
                           MPX_SOURCE_DISCOVER;
  mpx_ui_hints(ui, browse_hints, options ? 2u : 1u);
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

static void scroll_grid(MpxApp *app) {
  MpxList *list = &app->grid.list;
  int32_t row = (int32_t)list->focus / mpx_nav_grid_columns(app);
  /* The focused row stays on the same line once there is one above it. */
  int32_t to = row > 0 ? row - 1 : 0;
  /* Two whole rows fit only at 1080p; below, focus stays on the first. */
  if (app->tier >= MPX_TIER_3)
    to = row;
  if (to == list->scroll_to)
    return;
  list->scroll_from = list->scroll_to;
  list->scroll_to = to;
  list->scroll_ms = app->now_ms;
}

static bool has_letters(const MpxApp *app) {
  return app->screen == MPX_SCREEN_LIBRARY && app->tab == MPX_TAB_LIBRARY &&
         app->letters_load == MPX_LOAD_READY && app->letter_count > 1u;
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
    else if (has_letters(app))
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
    if (item != NULL && list->shape == MPX_SHAPE_POSTER &&
        item->type != MPX_ITEM_COLLECTION && item->type != MPX_ITEM_PLAYLIST)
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
    (void)tick_grid(app, pressed);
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
      mpx_panel_open(app, app->col == 0u ? MPX_PANEL_SORT : MPX_PANEL_FILTER);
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

/* Sort and filter, then how many there are. Returns the y below. */
static int16_t render_chips(MpxUi *ui, int16_t y) {
  static const char *const sorts[] = {"Title", "Date Added", "Year", "Rating"};
  const MpxApp *app = ui->app;
  const int16_t h = (int16_t)((ui->font.body + (ui->sd ? 8 : 16)) & ~1);
  const bool here = app->row == ROW_CHIPS;
  int16_t x = ui->x;
  x = (int16_t)(x + 8 +
                mpx_ui_button(ui, x, y, h, MPX_ICON_SORT, sorts[app->sort & 3u],
                              here && app->col == 0u, false));
  x = (int16_t)(x + 16 +
                mpx_ui_button(ui, x, y, h, NULL,
                              app->filter != 0u ? "Unwatched" : "All",
                              here && app->col == 1u, false));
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
  const int16_t room = (int16_t)(ui->hint_y - top - 4);
  const bool here = app->row == ROW_LETTERS;
  size_t at = letter_at(app, app->grid.list.focus);
  /* SD shows as many as fit at a readable size, around the current one. */
  int16_t step = (int16_t)(room / (int16_t)app->letter_count);
  size_t fit = app->letter_count, first = 0u;
  if (step < ui->font.caption) {
    step = (int16_t)(ui->font.caption & ~1);
    fit = (size_t)(room / step);
    first = at > fit / 2u ? at - fit / 2u : 0u;
    if (first + fit > app->letter_count)
      first = app->letter_count - fit;
  }
  if (step > 2 * ui->font.caption)
    step = (int16_t)(2 * ui->font.caption);
  for (size_t i = first; i < app->letter_count && i < first + fit; ++i) {
    MpxRect r = {x, (int16_t)((top + (int16_t)(i - first) * step) & ~1), w,
                 (int16_t)(step & ~1)};
    if (i == at && here)
      mpx_ui_fill(ui, r, MPX_COLOR_ACCENT_RGBA8, (int16_t)(r.h / 4));
    mpx_ui_text(ui, r, app->letters[i].label,
                i == at && here ? MPX_COLOR_ON_ACCENT_RGBA8
                : i == at       ? MPX_COLOR_TEXT_PRIMARY_RGBA8
                                : MPX_COLOR_TEXT_TERTIARY_RGBA8,
                ui->font.caption, MPX_ALIGN_CENTER);
  }
}

static void render_grid(MpxUi *ui, int16_t top, bool focused) {
  const MpxApp *app = ui->app;
  const MpxList *list = &app->grid.list;
  const int16_t columns = (int16_t)mpx_nav_grid_columns(app);
  const int16_t letters =
      has_letters(app) ? (int16_t)(ui->font.body + 6 + ui->rim + ui->lift) : 0;
  const int16_t room = (int16_t)(ui->w - letters);
  MpxRect size = mpx_ui_tile_size(ui, list->shape);
  int16_t gap = ui->gap;
  if (list->shape == MPX_SHAPE_POSTER &&
      columns * size.w + (columns - 1) * gap > room) {
    /* Six across is the rule; the posters give, not the columns. */
    size.w = (int16_t)((room - (columns - 1) * gap) / columns);
    size.h = (int16_t)((size.w * (int32_t)MPX_TILE_POSTER_ASPECT_H /
                        (int32_t)MPX_TILE_POSTER_ASPECT_W) &
                       ~1);
  } else if (list->shape == MPX_SHAPE_POSTER) {
    gap = (int16_t)((room - columns * size.w) / (columns - 1));
  }
  const bool poster = list->shape == MPX_SHAPE_POSTER;
  /* The name fits under every poster; on SD only the focused one says it. */
  const int16_t caption =
      !poster  ? 0
      : ui->sd ? (int16_t)(mpx_ui_line(ui->font.body) + 6)
      : ui->glass
          ? (int16_t)(mpx_ui_line(ui->font.body) +
                      mpx_ui_line(ui->font.caption) + ui->rim + ui->lift + 4)
          : (int16_t)(mpx_ui_line(ui->font.body) + ui->rim + ui->lift + 4);
  /* How far a lifted tile passes its place, and then some air. */
  const int16_t reach =
      (int16_t)((ui->rim + ui->lift * size.h / size.w + (ui->sd ? 5 : 6)) & ~1);
  /* The next row's lifted tile clears this row's captions. */
  const int16_t pitch =
      (int16_t)((size.h + caption + (poster ? reach : gap) + 1) & ~1);
  top = (int16_t)((top + reach) & ~1);
  int32_t scroll = list->scroll_to * pitch;
  uint64_t age = app->now_ms - list->scroll_ms;
  if (ui->glass && age < MPX_MOTION_LIFT_MS)
    scroll = mpx_lerp_i32_q16(
        list->scroll_from * pitch, scroll,
        mpx_ease_out_cubic_q16(
            (mpx_q16_t)(age * MPX_Q16_ONE / MPX_MOTION_LIFT_MS)));
  MpxRect clip = {(int16_t)(ui->x - reach),
                  (int16_t)((top - reach) & ~1), (int16_t)(room + 2 * reach),
                  (int16_t)((ui->hint_y - 4 - top + reach) & ~1)};
  if (ui->status == MPX_OK)
    ui->status = mpx_draw_clip_push(ui->list, clip, ui->layer);
  const uint32_t total =
      list->load == MPX_LOAD_READY ? list->total : (uint32_t)(columns * 2);
  uint32_t from = (uint32_t)(scroll / pitch) * (uint32_t)columns;
  for (int pass = 0; pass < 2; ++pass) {
    for (uint32_t i = from; i < total; ++i) {
      int32_t y = top + (int32_t)(i / (uint32_t)columns) * pitch - scroll;
      if (y >= clip.y + clip.h)
        break;
      bool here = focused && i == list->focus;
      if (here != (pass == 1))
        continue;
      MpxRect r = {
          (int16_t)(ui->x + (int16_t)(i % (uint32_t)columns) * (size.w + gap)),
          (int16_t)(y & ~1), size.w, size.h};
      bool room_below = y + size.h + caption <= clip.y + clip.h;
      mpx_ui_tile(ui, r, list->shape, mpx_list_at(list, app->grid.items, i),
                  here, room_below && (!ui->sd || here));
    }
  }
  /* A row cut by the hints melts away instead of ending in a hard line. */
  const int16_t end = (int16_t)(clip.y + clip.h);
  const int16_t melt = (int16_t)((size.h / 5) & ~1);
  if (from + 2u * (uint32_t)columns < total && ui->status == MPX_OK) {
    const MpxColor back = mpx_ui_backdrop_at(ui, end);
    const MpxColor clear = mpx_ui_alpha(back, 0u);
    mpx_ui_fade(ui, (MpxRect){clip.x, (int16_t)(end - melt), clip.w, melt},
                clear, clear, back, back);
  }
  if (ui->status == MPX_OK)
    ui->status = mpx_draw_clip_pop(ui->list, ui->layer);
}

void mpx_page_library_render(MpxUi *ui) {
  MpxApp *app = ui->app;
  const bool library = app->screen == MPX_SCREEN_LIBRARY;
  mpx_ui_ambient(ui, library && app->tab == MPX_TAB_RECOMMENDED);
  if (library) {
    uint8_t tabs[MPX_TAB_COUNT];
    const char *labels[MPX_TAB_COUNT];
    size_t selected, n = shown_tabs(app, tabs, &selected);
    for (size_t i = 0u; i < n; ++i)
      labels[i] = tab_labels[tabs[i]];
    mpx_ui_tabs(ui, labels, n, selected, app->row == ROW_TABS);
  }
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
      mpx_ui_title_block(ui, item, ui->title_y, 3);
      if (app->shelf_count > 0u) {
        shelf_stack(ui, app->shelves, app->shelf_count, row, app->row > 0u);
      } else {
        MpxShelf *blank = &app->shelves[MPX_APP_PAGE_SHELVES - 1u];
        mpx_list_init(&blank->list, blank->items, MPX_APP_SHELF_ITEMS,
                      MPX_APP_SHELF_PAGE, MPX_SHAPE_POSTER,
                      app->libraries[app->library].title);
        mpx_ui_shelf(ui, &blank->list, blank->items, ui->x, ui->w, ui->shelf_y,
                     app->row > 0u);
      }
    }
  } else {
    int16_t y = library ? (int16_t)(ui->top + ui->tab_h + mpx_ui_px(ui, 16))
                        : ui->top;
    if (!library) {
      int16_t h = mpx_ui_line(ui->font.title);
      mpx_ui_text(ui, (MpxRect){ui->x, y, ui->w, h}, app->grid.list.heading,
                  MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.title, MPX_ALIGN_LEFT);
      y = (int16_t)(y + h);
    } else if (app->tab == MPX_TAB_LIBRARY) {
      y = render_chips(ui, y);
    }
    y = (int16_t)(y & ~1);
    if (app->grid.list.load == MPX_LOAD_READY && app->grid.list.total == 0u)
      mpx_ui_empty(ui, "Nothing here",
                   app->filter != 0u ? "Everything here has been watched."
                                     : "This list is empty on the server.");
    else
      render_grid(ui, y, !library || app->row == ROW_GRID);
    if (has_letters(app))
      render_letters(ui, (int16_t)(y + 8));
  }
  mpx_ui_rail(ui);
  mpx_ui_hints(ui, browse_hints, library ? 4u : 3u);
}

/* ---- All libraries -------------------------------------------------------- */

void mpx_page_libraries_tick(MpxApp *app, uint32_t pressed) {
  if ((pressed & MPX_BTN_BACK) != 0u) {
    if (app->grid.list.focus > 0u)
      app->grid.list.focus = 0u;
    else
      mpx_nav_open_menu(app);
  } else if ((pressed & MPX_BTN_MENU) != 0u) {
    app->panel_library = (uint16_t)app->grid.list.focus;
    mpx_panel_open(app, MPX_PANEL_LIBRARY);
  } else {
    (void)tick_grid(app, pressed);
  }
}

void mpx_page_libraries_render(MpxUi *ui) {
  mpx_ui_ambient(ui, false);
  int16_t h = mpx_ui_line(ui->font.title);
  mpx_ui_text(ui, (MpxRect){ui->x, ui->top, ui->w, h}, "All Libraries",
              MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.title, MPX_ALIGN_LEFT);
  render_grid(ui, (int16_t)(ui->top + h), true);
  mpx_ui_rail(ui);
  mpx_ui_hints(ui, browse_hints, 3u);
}
