#include "mpx_ui.h"

#include <string.h>

/* Search: a drawn keyboard on the left, results on the right, grouped and
 * updating as you type. */

enum {
  KEY_COLUMNS = 6,
  KEY_LETTERS = 36, /* a to z, then 0 to 9: six rows of six. */
  KEY_SPACE = KEY_LETTERS,
  KEY_DELETE,
  KEY_CLEAR,
  KEY_COUNT,
  TYPING_PAUSE_MS = 450
};

static char key_char(unsigned key) {
  return key < 26u ? (char)('a' + key) : (char)('0' + (key - 26u));
}

static void type_key(MpxApp *app) {
  size_t len = strlen(app->query);
  const unsigned key = app->key_index;
  if (key == KEY_CLEAR) {
    app->query[0] = '\0';
  } else if (key == KEY_DELETE) {
    if (len > 0u)
      app->query[len - 1u] = '\0';
  } else if (len + 1u < sizeof(app->query)) {
    if (key == KEY_SPACE && (len == 0u || app->query[len - 1u] == ' '))
      return;
    app->query[len] = key == KEY_SPACE ? ' ' : key_char(key);
    app->query[len + 1u] = '\0';
  }
  app->search_due_ms = app->now_ms + TYPING_PAUSE_MS;
  if (app->query[0] == '\0') {
    app->shelf_count = 0u;
    app->shelves_load = MPX_LOAD_IDLE;
    app->search_due_ms = 0u;
  }
}

/* The last row is three wide keys under columns 0-1, 2-3 and 4-5. */
static void move_key(MpxApp *app, uint32_t pressed) {
  int key = app->key_index;
  const bool wide = key >= KEY_LETTERS;
  int row = wide ? 6 : key / KEY_COLUMNS;
  int col = wide ? (key - KEY_LETTERS) * 2 : key % KEY_COLUMNS;
  if ((pressed & MPX_BTN_LEFT) != 0u) {
    if (col == 0) {
      mpx_nav_open_menu(app);
      return;
    }
    col -= wide ? 2 : 1;
  } else if ((pressed & MPX_BTN_RIGHT) != 0u) {
    if (col + (wide ? 2 : 1) >= KEY_COLUMNS) {
      if (app->shelf_count > 0u)
        app->row = 1u;
      return;
    }
    col += wide ? 2 : 1;
  } else if ((pressed & MPX_BTN_UP) != 0u && row > 0) {
    --row;
  } else if ((pressed & MPX_BTN_DOWN) != 0u && row < 6) {
    ++row;
  }
  app->key_index = (uint8_t)(row == 6 ? KEY_LETTERS + col / 2
                                      : row * KEY_COLUMNS + col);
}

void mpx_page_search_tick(MpxApp *app, uint32_t pressed) {
  if (app->search_due_ms != 0u && app->now_ms >= app->search_due_ms) {
    app->search_due_ms = 0u;
    app->shelves_load = MPX_LOAD_WANTED;
  }
  if (pressed == 0u)
    return;
  if (app->row > app->shelf_count)
    app->row = (uint8_t)app->shelf_count;
  if ((pressed & MPX_BTN_BACK) != 0u) {
    if (app->row > 0u)
      app->row = 0u;
    else if (app->query[0] != '\0') {
      app->key_index = KEY_DELETE;
      type_key(app);
    } else {
      mpx_nav_open_menu(app);
    }
    return;
  }
  if (app->row == 0u) {
    if ((pressed & MPX_BTN_ACCEPT) != 0u)
      type_key(app);
    else if ((pressed & MPX_BTN_PLAY_PAUSE) != 0u) {
      app->key_index = KEY_SPACE;
      type_key(app);
    } else {
      move_key(app, pressed);
    }
    return;
  }
  MpxShelf *shelf = &app->shelves[app->row - 1u];
  if ((pressed & MPX_BTN_UP) != 0u) {
    if (app->row > 1u)
      --app->row;
  } else if ((pressed & MPX_BTN_DOWN) != 0u) {
    if (app->row < app->shelf_count)
      ++app->row;
  } else if ((pressed & (MPX_BTN_LEFT | MPX_BTN_RIGHT)) != 0u) {
    if (!mpx_nav_move_shelf(app, &shelf->list, pressed))
      app->row = 0u;
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    mpx_app_open_item(app, mpx_app_focused_item(app));
  } else if ((pressed & MPX_BTN_MENU) != 0u) {
    const MpxCatalogItem *item = mpx_app_focused_item(app);
    if (item != NULL) {
      app->panel_item = *item;
      mpx_panel_open(app, MPX_PANEL_ITEM);
    }
  }
}

static int16_t render_keyboard(MpxUi *ui, int16_t y) {
  const MpxApp *app = ui->app;
  const int16_t gap = ui->sd ? 4 : 8;
  /* Seven rows between the field and the hints. */
  int16_t key = (int16_t)(((ui->hint_y - y - 8) / 7 - gap) & ~1);
  const int16_t most = mpx_ui_px(ui, 80);
  if (!ui->sd && key > most)
    key = most;
  const bool here = app->row == 0u;
  for (unsigned i = 0u; i < KEY_COUNT; ++i) {
    const bool wide = i >= KEY_LETTERS;
    int16_t col = (int16_t)(wide ? (i - KEY_LETTERS) * 2u : i % KEY_COLUMNS);
    int16_t row = (int16_t)(wide ? 6u : i / KEY_COLUMNS);
    MpxRect r = {(int16_t)(ui->x + col * (key + gap)),
                 (int16_t)(y + row * (key + gap)),
                 (int16_t)(wide ? 2 * key + gap : key), key};
    mpx_ui_touch(ui, (MpxTouchTarget){.rect = r,
                                      .kind = MPX_TOUCH_KEY,
                                      .press = MPX_BTN_ACCEPT,
                                      .row = 0,
                                      .col = -1,
                                      .index = i});
    const bool on = here && i == app->key_index;
    mpx_ui_fill(ui, r,
                on ? MPX_COLOR_ACCENT_RGBA8
                   : mpx_ui_surface(ui, MPX_COLOR_SURFACE3_RGBA8, 0xD0u),
                (int16_t)(ui->radius / 2));
    char letter[2] = {wide ? ' ' : key_char(i), '\0'};
    const char *mark = i == KEY_SPACE    ? MPX_ICON_SPACE
                       : i == KEY_DELETE ? MPX_ICON_DELETE
                       : i == KEY_CLEAR  ? MPX_ICON_CROSS
                                         : letter;
    mpx_ui_icon(ui, r, mark,
                on ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8);
  }
  return (int16_t)(KEY_COLUMNS * (key + gap) - gap);
}

void mpx_page_search_render(MpxUi *ui) {
  static const MpxHint typing[] = {{MPX_HINT_CONFIRM, "Type"},
                                   {MPX_HINT_PLAY, "Space"},
                                   {MPX_HINT_BACK, "Delete"}};
  static const MpxHint results[] = {{MPX_HINT_CONFIRM, "Select"},
                                    {MPX_HINT_MENU, "Options"},
                                    {MPX_HINT_BACK, "Keyboard"}};
  MpxApp *app = ui->app;
  mpx_ui_ambient(ui, false);
  const int16_t field_h = (int16_t)(mpx_ui_line(ui->font.title) + 4);
  const int16_t y = (int16_t)((ui->top + field_h + (ui->sd ? 8 : 20)) & ~1);
  const int16_t keys = render_keyboard(ui, y);
  const bool empty = app->query[0] == '\0';
  /* Past the caret, which stands where the first letter will. */
  const int16_t hint = empty ? 10 : 0;
  mpx_ui_text(ui, (MpxRect){(int16_t)(ui->x + hint), ui->top,
                            (int16_t)(keys - hint), field_h},
              empty ? "Search" : app->query,
              empty ? MPX_COLOR_TEXT_TERTIARY_RGBA8
                    : MPX_COLOR_TEXT_PRIMARY_RGBA8,
              ui->font.title, MPX_ALIGN_LEFT);
  /* A caret after what was typed. */
  int16_t caret = empty ? 0 : mpx_ui_width(ui, app->query, ui->font.title);
  if (caret < keys)
    mpx_ui_fill(ui,
                (MpxRect){(int16_t)(ui->x + caret + 2),
                          (int16_t)((ui->top + 6) & ~1), ui->sd ? 2 : 3,
                          (int16_t)((field_h - 12) & ~1)},
                MPX_COLOR_ACCENT_RGBA8, 1);

  const int16_t x = (int16_t)(ui->x + keys + (ui->sd ? 28 : 2 * ui->gap));
  const int16_t w = (int16_t)(ui->safe.x + ui->safe.w - x);
  const bool waiting =
      app->shelves_load == MPX_LOAD_WANTED || app->search_due_ms != 0u;
  if (app->shelf_count > 0u) {
    size_t row = app->row > 0u ? app->row - 1u : 0u;
    MpxShelf *shelf = &app->shelves[row];
    ui->row = (int16_t)(row + 1u);
    mpx_ui_shelf(ui, &shelf->list, shelf->items, x, w, ui->top, app->row > 0u);
    /* The next group, as far as it fits. */
    const MpxRect tile = mpx_ui_tile_size(ui, shelf->list.shape);
    int16_t below = (int16_t)(ui->top + ui->tile_y - ui->shelf_y + tile.h +
                              mpx_ui_name_drop(ui, tile) +
                              mpx_ui_line(ui->font.body) +
                              (ui->sd ? 10
                                      : mpx_ui_line(ui->font.caption) +
                                            mpx_ui_px(ui, 20)));
    ui->row = (int16_t)(row + 2u);
    if (row + 1u < app->shelf_count &&
        below + mpx_ui_line(ui->font.title) < ui->hint_y)
      mpx_ui_shelf(ui, &app->shelves[row + 1u].list,
                   app->shelves[row + 1u].items, x, w, (int16_t)(below & ~1),
                   false);
  } else if (waiting && !empty) {
    const int16_t size = mpx_ui_px(ui, 72);
    mpx_ui_spinner(ui,
                   (MpxRect){(int16_t)(x + (w - size) / 2),
                             (int16_t)((ui->vp.h - size) / 2 & ~1), size, size},
                   MPX_COLOR_TEXT_PRIMARY_RGBA8);
  } else {
    mpx_ui_paragraph(
        ui, (MpxRect){x, (int16_t)(ui->vp.h * 2 / 5 & ~1), w, 0},
        empty ? "Find movies, shows and episodes on this server."
              : "Nothing on this server matches. Try fewer letters.",
        MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.body, 3);
  }
  mpx_ui_rail(ui);
  mpx_ui_hints(ui, app->row > 0u ? results : typing, 3u);
}
