#include "mpx_font_atlas.h"
#include "mpx_hangul.h"
#include "mpx_recall.h"
#include "mpx_ui.h"

#include <stdio.h>
#include <string.h>

/* Search: a drawn keyboard on the left. On the right what was searched for lately
 * and categories to look through, and once something is typed the results, grouped
 * and updating as you type. */

enum { KEY_ROWS = 6, TYPING_PAUSE_MS = 450 };

/* What each alphabet has, row by row, and then the digits. The letters of
 * Ukrainian and Belarusian are with the Russian ones. There are no keys for
 * accents: a server's index of titles leaves them out (spec/design/tv.md). */
static const struct {
  const char *name; /* On the key that leads to it. */
  int columns;
  const char *letters;
} alphabets[MPX_KEYS_COUNT] = {
    [MPX_KEYS_LATIN] = {"ABC", 6, "abcdefghijklmnopqrstuvwxyz0123456789"},
    [MPX_KEYS_CYRILLIC] = {"АБВ", 8,
                           "абвгдеёжзийклмнопрстуфхцчшщъыьэюяіїєґў0123456789"},
    [MPX_KEYS_GREEK] = {"αβγ", 6, "αβγδεζηθικλμνξοπρσςτυφχψω0123456789"},
    [MPX_KEYS_GEORGIAN] = {"აბგ", 8,
                           "აბგდევზთიკლმნოპჟრსტუფქღყშჩცძწჭხჯჰ0123456789"},
    [MPX_KEYS_ARMENIAN] = {"ԱԲԳ", 8,
                           "աբգդեզէըթժիլխծկհձղճմյնշոչպջռսվտրցւփքօֆ0123456789"},
    /* Compound vowels and endings come from pressing both of their letters. */
    [MPX_KEYS_KOREAN] = {"가나다", 8,
                         "ㄱㄲㄴㄷㄸㄹㅁㅂㅃㅅㅆㅇㅈㅉㅊㅋㅌㅍㅎ"
                         "ㅏㅐㅑㅒㅓㅔㅕㅖㅗㅛㅜㅠㅡㅣ0123456789"}};

/* The letter on a key, and how many letters there are. */
static size_t letters_of(MpxKeys keys, size_t key, char out[5]) {
  const char *p = alphabets[keys].letters, *end = p + strlen(p);
  size_t n = 0u;
  for (; p < end; ++n) {
    const char *from = p;
    (void)mpx_utf8_next(&p, end);
    if (n == key) {
      memcpy(out, from, (size_t)(p - from));
      out[p - from] = '\0';
    }
  }
  return n;
}

/* The alphabet of the first letter of a title that is in any. */
static MpxKeys alphabet_of(const char *text) {
  const char *p = text, *end = text + strlen(text);
  while (p < end) {
    const uint32_t cp = mpx_utf8_next(&p, end);
    if (cp >= 0x400u && cp < 0x530u)
      return MPX_KEYS_CYRILLIC;
    if ((cp >= 0x370u && cp < 0x400u) || (cp >= 0x1F00u && cp < 0x2000u))
      return MPX_KEYS_GREEK;
    if ((cp >= 0x10A0u && cp < 0x1100u) || (cp >= 0x1C90u && cp < 0x1CC0u))
      return MPX_KEYS_GEORGIAN;
    if (cp >= 0x530u && cp < 0x590u)
      return MPX_KEYS_ARMENIAN;
    if ((cp >= 0xAC00u && cp <= 0xD7A3u) || (cp >= 0x1100u && cp < 0x1200u))
      return MPX_KEYS_KOREAN;
    if ((cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') ||
        (cp >= 0xC0u && cp < 0x250u) || (cp >= 0x1E00u && cp < 0x1F00u))
      return MPX_KEYS_LATIN;
  }
  return MPX_KEYS_COUNT;
}

void mpx_page_search_open(MpxApp *app) {
  app->key_index = 0u;
  app->composing = false;
  mpx_keys_offer(app);
}

void mpx_keys_offer(MpxApp *app) {
  if (app->keys_chosen)
    return;
  /* What the libraries are kept in, and the titles on Home are written in. */
  enum { A_LIBRARY = 4 };
  unsigned votes[MPX_KEYS_COUNT + 1] = {0u};
  for (size_t i = 0u; i < app->library_count; ++i)
    votes[app->libraries[i].keys] += A_LIBRARY;
  for (size_t s = 0u; s < app->home_count; ++s)
    for (uint32_t i = 0u; i < app->home[s].list.total; ++i) {
      const MpxCatalogItem *item =
          i < app->home[s].list.cap
              ? mpx_list_at(&app->home[s].list, app->home[s].items, i)
              : NULL;
      if (item == NULL)
        break;
      ++votes[alphabet_of(item->title)];
    }
  app->keys_offered = MPX_KEYS_CYRILLIC;
  for (int k = MPX_KEYS_CYRILLIC; k < MPX_KEYS_COUNT; ++k)
    if (votes[k] > votes[app->keys_offered])
      app->keys_offered = (MpxKeys)k;
  app->keys = votes[app->keys_offered] > votes[MPX_KEYS_LATIN]
                  ? app->keys_offered
                  : MPX_KEYS_LATIN;
  app->keys_used = true;
}

/* Between Latin and the one in use, or to look for another, through them all. */
static MpxKeys next_alphabet(const MpxApp *app) {
  if (app->keys == MPX_KEYS_LATIN)
    return app->keys_offered;
  if (app->keys_used)
    return MPX_KEYS_LATIN;
  int next = app->keys == app->keys_offered ? MPX_KEYS_LATIN : (int)app->keys;
  do
    ++next;
  while (next == (int)app->keys_offered);
  return next < MPX_KEYS_COUNT ? (MpxKeys)next : MPX_KEYS_LATIN;
}

size_t mpx_app_query_len(const MpxApp *app) {
  const char *p = app->query, *end = p + strlen(p), *last = p;
  uint32_t cp = 0u;
  while (p < end) {
    last = p;
    cp = mpx_utf8_next(&p, end);
  }
  return (size_t)((app->composing && mpx_hangul_is_letter(cp) ? last : end) -
                  app->query);
}

/* The first letter of a word as a capital, for names. */
static void capitalize(const char *text, size_t len, char letter[5]) {
  if (len > 0u && text[len - 1u] != ' ')
    return;
  const char *p = letter;
  const uint32_t cp = mpx_utf8_next(&p, letter + strlen(letter));
  const uint32_t capital = mpx_ui_capital(cp);
  if (capital == cp)
    return;
  if (capital < 0x80u) {
    letter[0] = (char)capital;
  } else { /* Every script with capitals takes two bytes. */
    letter[0] = (char)(0xC0u | capital >> 6);
    letter[1] = (char)(0x80u | (capital & 0x3Fu));
  }
}

void mpx_keys_type(MpxApp *app, unsigned key, char *text, size_t cap,
                   bool name) {
  size_t len = strlen(text);
  char letter[5] = " ";
  if (key == MPX_KEY_ALPHABET) {
    app->composing = false;
    app->keys = next_alphabet(app);
    app->keys_chosen = true;
    app->keys_used = false;
    return;
  }
  if (key == MPX_KEY_CLEAR) {
    text[0] = '\0';
    app->composing = false;
    return;
  }
  if (key == MPX_KEY_DELETE) {
    /* A letter of the syllable being typed, or all the bytes of the last. */
    if (!mpx_hangul_delete(text, &app->composing)) {
      while (len > 0u && ((uint8_t)text[--len] & 0xC0u) == 0x80u) {
      }
      text[len] = '\0';
    }
    return;
  }
  if (key == MPX_KEY_SPACE) {
    if (len == 0u || text[len - 1u] == ' ')
      return;
  } else if (key >= letters_of(app->keys, key, letter)) {
    return;
  } else if (app->keys != MPX_KEYS_LATIN) {
    app->keys_offered = app->keys;
    app->keys_used = true;
  }
  const char *p = letter;
  const uint32_t cp = mpx_utf8_next(&p, letter + strlen(letter));
  /* A letter that does not fit is not begun. */
  if (mpx_hangul_is_letter(cp)) {
    (void)mpx_hangul_type(text, cap, &app->composing, cp);
    return;
  }
  if (name)
    capitalize(text, len, letter);
  if (len + strlen(letter) < cap) {
    strcpy(text + len, letter);
    app->composing = false;
  }
}

/* ---- Before typing ---------------------------------------------------------- */

bool mpx_search_asks(const MpxApp *app) { return mpx_app_query_len(app) > 0u; }

/* The searches, and Clear after them. */
static size_t recent_rows(const MpxApp *app) {
  const char *words[MPX_APP_RECENTS];
  const size_t n = mpx_recents(app, words);
  return n > 0u ? n + 1u : 0u;
}

int mpx_search_browsed(const MpxApp *app) {
  const size_t first = mpx_search_row(app, 0u);
  return !mpx_search_asks(app) && app->row >= first &&
                 app->row < first + app->browse_count
             ? (int)(app->row - first)
             : -1;
}

size_t mpx_search_row(const MpxApp *app, size_t at) {
  return recent_rows(app) + 1u + at;
}

/* The film and show libraries that are pinned, or all of them if none is, up to as
 * many as there is room for. */
static void browse_open(MpxApp *app) {
  bool pinned = false;
  app->browse_count = 0u;
  app->browse_load = MPX_LOAD_READY;
  if (app->is_demo_mode)
    return; /* There is no server to list them. */
  for (int pass = 0; pass < 2 && !pinned; ++pass)
    for (size_t i = 0u; i < app->library_count; ++i) {
      const MpxLibrary *lib = &app->libraries[i];
      if ((lib->type != MPX_ITEM_MOVIE && lib->type != MPX_ITEM_SHOW) ||
          (pass == 0 && !lib->pinned) || app->browse_count == MPX_APP_BROWSE)
        continue;
      pinned = true;
      MpxBrowse *to = &app->browse[app->browse_count++];
      to->library = (uint16_t)i;
      mpx_list_init(&to->list, to->items, MPX_APP_BROWSE_ITEMS, MPX_APP_BROWSE_ITEMS,
                    MPX_SHAPE_CARD, lib->title);
      snprintf(to->list.path, sizeof(to->list.path),
               "/library/sections/%s/categories", lib->key);
      to->list.source = MPX_SOURCE_SERVER;
      to->list.assume = MPX_ITEM_CATEGORY;
      to->list.load = MPX_LOAD_WANTED;
    }
}

/* Beside the keys a 4:3 picture has room for one name. */
static uint32_t browse_columns(const MpxApp *app) {
  return app->tier != MPX_TIER_4 ? 3u : app->wide ? 2u : 1u;
}

/* Searches again for what row was. */
static void ask_again(MpxApp *app) {
  const char *words[MPX_APP_RECENTS];
  const size_t n = mpx_recents(app, words);
  if (app->row > n) {
    mpx_recents_clear(app);
    app->row = app->browse_count > 0u ? 1u : 0u;
    return;
  }
  mpx_copy_text(app->query, sizeof(app->query), words[app->row - 1u]);
  app->composing = false;
  app->row = 1u; /* The first thing it finds. */
  app->restore_col = 0u;
  app->shelf_count = 0u;
  app->shelves_load = MPX_LOAD_WANTED;
  app->search_due_ms = 0u;
}

/* Into the categories above or below, in the same column. */
static void step_browse(MpxApp *app, int way, uint32_t col) {
  app->row = (uint8_t)(app->row + way);
  const int at = mpx_search_browsed(app);
  if (at < 0)
    return;
  MpxList *list = &app->browse[at].list;
  const uint32_t columns = browse_columns(app);
  const uint32_t last = list->total > 0u ? list->total - 1u : 0u;
  list->focus = way > 0 ? col : last / columns * columns + col;
  if (list->focus > last)
    list->focus = last;
}

static void tick_browse(MpxApp *app, MpxBrowse *browse, uint32_t pressed) {
  MpxList *list = &browse->list;
  const uint32_t columns = browse_columns(app), col = list->focus % columns;
  const size_t rows = recent_rows(app) + app->browse_count;
  if ((pressed & MPX_BTN_LEFT) != 0u) {
    if (col == 0u)
      app->row = 0u;
    else
      --list->focus;
  } else if ((pressed & MPX_BTN_RIGHT) != 0u) {
    if (col + 1u < columns && list->focus + 1u < list->total)
      ++list->focus;
  } else if ((pressed & MPX_BTN_UP) != 0u) {
    if (list->focus >= columns)
      list->focus -= columns;
    else if (app->row > 1u)
      step_browse(app, -1, col);
  } else if ((pressed & MPX_BTN_DOWN) != 0u) {
    if (list->focus + columns < list->total)
      list->focus += columns;
    else if (list->total > 0u &&
             list->focus / columns < (list->total - 1u) / columns)
      list->focus = list->total - 1u;
    else if (app->row < rows)
      step_browse(app, 1, col);
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    const MpxCatalogItem *item = mpx_app_focused_item(app);
    if (item != NULL) {
      app->library = browse->library;
      mpx_app_open_item(app, item);
    }
  }
}

static void tick_before(MpxApp *app, uint32_t pressed) {
  const int browsed = mpx_search_browsed(app);
  const size_t above = recent_rows(app);
  if (browsed >= 0) {
    tick_browse(app, &app->browse[browsed], pressed);
  } else if ((pressed & MPX_BTN_LEFT) != 0u) {
    app->row = 0u;
  } else if ((pressed & MPX_BTN_UP) != 0u) {
    if (app->row > 1u)
      --app->row;
  } else if ((pressed & MPX_BTN_DOWN) != 0u) {
    if (app->row < above + app->browse_count)
      step_browse(app, 1, 0u);
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    ask_again(app);
  }
}

/* How many rows the right side has. */
static size_t rows_of(const MpxApp *app) {
  return mpx_search_asks(app) ? app->shelf_count
                              : recent_rows(app) + app->browse_count;
}

static bool is_waiting(const MpxApp *app) {
  return mpx_search_asks(app) && app->shelf_count == 0u &&
         (app->shelves_load == MPX_LOAD_WANTED || app->search_due_ms != 0u);
}

/* ---- Typing ------------------------------------------------------------------ */

static void type_key(MpxApp *app) {
  const size_t asked = mpx_app_query_len(app);
  char before[MPX_APP_QUERY_MAX];
  mpx_copy_text(before, sizeof(before), app->query);
  mpx_keys_type(app, app->key_index, app->query, sizeof(app->query), false);
  if (!strcmp(before, app->query))
    return;
  /* What is listed is still the answer until there is another syllable. */
  const size_t ask = mpx_app_query_len(app);
  if (ask > 0u && ask == asked && !memcmp(before, app->query, ask))
    return;
  app->search_due_ms = app->now_ms + TYPING_PAUSE_MS;
  if (ask == 0u) {
    app->shelf_count = 0u;
    app->shelves_load = MPX_LOAD_IDLE;
    app->search_due_ms = 0u;
  }
}

/* Under the letters are three wide keys, each below a third of the columns. The
 * key for the alphabet is above them all, where only Up leads. */
MpxKeysEdge mpx_keys_move(const MpxApp *app, uint8_t *at, uint32_t pressed) {
  char letter[5];
  const int columns = alphabets[app->keys].columns;
  const int count = (int)letters_of(app->keys, 0u, letter);
  const int key = *at;
  const bool above = key == MPX_KEY_ALPHABET;
  const bool wide = !above && key >= MPX_KEY_SPACE;
  int row = above ? -1 : wide ? KEY_ROWS : key / columns;
  int col = above ? columns - 1 : wide ? key - MPX_KEY_SPACE : key % columns;
  if ((pressed & MPX_BTN_LEFT) != 0u) {
    if (col == 0 || above)
      return MPX_KEYS_LEFT;
    --col;
  } else if ((pressed & MPX_BTN_RIGHT) != 0u) {
    if (above || col + 1 >= (wide ? 3 : columns) || (!wide && key + 1 >= count))
      return MPX_KEYS_RIGHT;
    ++col;
  } else if ((pressed & MPX_BTN_UP) != 0u) {
    /* Holding Up stops at the letters. */
    if (above || (row == 0 && app->repeating))
      return MPX_KEYS_STAY;
    if (wide)
      col = col * columns / 3;
    --row;
  } else if ((pressed & MPX_BTN_DOWN) != 0u) {
    if (wide)
      return MPX_KEYS_DOWN;
    ++row;
    if (row == KEY_ROWS)
      col = col * 3 / columns;
  }
  int to = row < 0           ? MPX_KEY_ALPHABET
           : row == KEY_ROWS ? MPX_KEY_SPACE + col
                             : row * columns + col;
  if (row >= 0 && row < KEY_ROWS && to >= count)
    to = count - 1;
  *at = (uint8_t)to;
  return MPX_KEYS_STAY;
}

void mpx_page_search_tick(MpxApp *app, uint32_t pressed) {
  if (app->browse_load == MPX_LOAD_IDLE && app->library_count > 0u)
    browse_open(app);
  if (app->search_due_ms != 0u && app->now_ms >= app->search_due_ms) {
    app->search_due_ms = 0u;
    app->shelves_load = MPX_LOAD_WANTED;
  }
  if (pressed == 0u)
    return;
  const size_t rows = rows_of(app);
  /* A skeleton holds focus. */
  if (app->row > rows && !is_waiting(app))
    app->row = (uint8_t)rows;
  if ((pressed & MPX_BTN_BACK) != 0u) {
    if (app->row > 0u)
      app->row = 0u;
    else if (app->query[0] != '\0') {
      app->key_index = MPX_KEY_DELETE;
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
      app->key_index = MPX_KEY_SPACE;
      type_key(app);
    } else {
      const MpxKeysEdge edge = mpx_keys_move(app, &app->key_index, pressed);
      if (edge == MPX_KEYS_LEFT)
        mpx_nav_open_menu(app);
      else if (edge == MPX_KEYS_RIGHT && rows > 0u)
        app->row = 1u;
    }
    return;
  }
  if (!mpx_search_asks(app)) {
    tick_before(app, pressed);
    return;
  }
  if (is_waiting(app)) {
    if ((pressed & MPX_BTN_LEFT) != 0u)
      app->row = 0u;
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
    const MpxCatalogItem *item = mpx_app_focused_item(app);
    if (item != NULL)
      mpx_recents_add(app, app->query);
    mpx_app_open_item(app, item);
  } else if ((pressed & MPX_BTN_MENU) != 0u) {
    const MpxCatalogItem *item = mpx_app_focused_item(app);
    if (mpx_nav_has_options(item))
      mpx_panel_options(app, item, false);
  }
}

/* The keyboard being drawn: which key has focus, and whose it is. */
typedef struct Pad {
  int key;
  MpxTouchKind kind;
} Pad;

static void render_key(MpxUi *ui, Pad pad, MpxRect r, unsigned key,
                       const char *mark) {
  const bool on = pad.key == (int)key;
  mpx_ui_touch(ui, (MpxTouchTarget){.rect = r,
                                    .kind = pad.kind,
                                    .press = MPX_BTN_ACCEPT,
                                    .row = pad.kind == MPX_TOUCH_KEY ? 0 : -1,
                                    .col = -1,
                                    .index = key});
  mpx_ui_fill(ui, r,
              on ? MPX_COLOR_ACCENT_RGBA8
                 : mpx_ui_surface(ui, MPX_COLOR_SURFACE3_RGBA8, 0xD0u),
              (int16_t)(ui->radius / 2));
  mpx_ui_icon(ui, r, mark,
              on ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8);
}

/* Its letters in area, seven rows with the wide keys. Returns how wide it is. */
static int16_t render_letters(MpxUi *ui, Pad pad, MpxRect area) {
  const MpxKeys keys = ui->app->keys;
  const int16_t gap = ui->sd ? 4 : 8, columns = (int16_t)alphabets[keys].columns;
  int16_t key = (int16_t)((area.h / 7 - gap) & ~1);
  const int16_t most = mpx_ui_px(ui, 80);
  if (!ui->sd && key > most)
    key = most;
  /* As wide as the field over them, and square on SD, where eight are narrower than
   * six and no wider together. */
  int16_t w = ui->sd ? key : (int16_t)((area.w + gap) / columns - gap);
  if (ui->sd && columns > 6)
    w = (int16_t)((6 * (key + gap) - gap * columns) / columns);
  if (columns * (w + gap) - gap > area.w)
    w = (int16_t)((area.w + gap) / columns - gap);
  const int16_t all = (int16_t)(columns * (w + gap) - gap);
  char letter[5];
  const size_t count = letters_of(keys, 0u, letter);
  for (size_t i = 0u; i < count; ++i) {
    const int16_t col = (int16_t)(i % (size_t)columns);
    const int16_t row = (int16_t)(i / (size_t)columns);
    (void)letters_of(keys, i, letter);
    render_key(ui, pad,
               (MpxRect){(int16_t)(area.x + col * (w + gap)),
                         (int16_t)(area.y + row * (key + gap)), w, key},
               (unsigned)i, letter);
  }
  static const char *const marks[] = {MPX_ICON_SPACE, MPX_ICON_DELETE,
                                      MPX_ICON_CROSS};
  for (int i = 0; i < 3; ++i) {
    const int16_t from = (int16_t)(i * (all + gap) / 3);
    const int16_t to = (int16_t)((i + 1) * (all + gap) / 3 - gap);
    render_key(ui, pad,
               (MpxRect){(int16_t)(area.x + from),
                         (int16_t)(area.y + KEY_ROWS * (key + gap)),
                         (int16_t)(to - from), key},
               MPX_KEY_SPACE + (unsigned)i, marks[i]);
  }
  return all;
}

int16_t mpx_ui_keyboard(MpxUi *ui, MpxRect area, const char *text,
                        const char *prompt, int key, MpxTouchKind kind) {
  const Pad pad = {key, kind};
  const int16_t field_h =
      ui->sd ? (int16_t)(mpx_ui_line(ui->font.title) + 4) : ui->action;
  const int16_t y = (int16_t)((area.y + field_h + (ui->sd ? 8 : mpx_ui_px(ui, 24))) & ~1);
  const int16_t keys = render_letters(
      ui, pad, (MpxRect){area.x, y, area.w, (int16_t)(area.y + area.h - y)});
  /* What the alphabet key leads to, at the end of the field. */
  const char *next = alphabets[next_alphabet(ui->app)].name;
  const int16_t key_w =
      (int16_t)(mpx_ui_width(ui, next, ui->font.body) + (ui->sd ? 14 : 24));
  const int16_t key_h =
      ui->sd ? (int16_t)((mpx_ui_line(ui->font.body) + 6) & ~1) : field_h;
  render_key(ui, pad,
             (MpxRect){(int16_t)(area.x + keys - key_w),
                       (int16_t)((area.y + (field_h - key_h) / 2) & ~1), key_w,
                       key_h},
             MPX_KEY_ALPHABET, next);
  const bool empty = text[0] == '\0';
  const uint8_t px = ui->font.body;
  MpxRect field = {area.x, area.y, (int16_t)(keys - key_w - (ui->sd ? 8 : 16)), field_h};
  if (!ui->sd) {
    /* A box, as wherever something is typed. */
    mpx_ui_fill(ui, field, mpx_ui_surface(ui, MPX_COLOR_SURFACE2_RGBA8, 0xFFu),
                (int16_t)(2 * ui->radius));
    const int16_t in = mpx_ui_px(ui, 20);
    field.x = (int16_t)(field.x + in);
    field.w = (int16_t)(field.w - 2 * in);
  }
  /* Past the caret, which stands where the first letter will. */
  const int16_t hint = empty ? 10 : 0;
  /* A long one shows its end, where it is typed. */
  const char *shown = text, *end = text + strlen(text);
  while (mpx_ui_width(ui, shown, px) > field.w)
    (void)mpx_utf8_next(&shown, end);
  mpx_ui_text(ui, (MpxRect){(int16_t)(field.x + hint), field.y,
                            (int16_t)(field.w - hint), field_h},
              empty ? prompt : shown,
              empty ? MPX_COLOR_TEXT_TERTIARY_RGBA8
                    : MPX_COLOR_TEXT_PRIMARY_RGBA8,
              px, MPX_ALIGN_LEFT);
  /* A caret after what was typed. */
  const int16_t caret = empty ? 0 : mpx_ui_width(ui, shown, px);
  const int16_t caret_h = (int16_t)((px + 6) & ~1);
  mpx_ui_fill(ui,
              (MpxRect){(int16_t)(field.x + caret + 2),
                        (int16_t)((field.y + (field_h - caret_h) / 2) & ~1),
                        ui->sd ? 2 : 3, caret_h},
              MPX_COLOR_ACCENT_RGBA8, 1);
  return keys;
}

/* What shows before typing can be higher than the screen. It is gone through twice:
 * to see where focus is, and then to draw it from where that shows. */
typedef struct Column {
  bool draws;
  MpxRect area;
  int16_t y; /* Of what comes next. */
  int16_t top, low; /* Of what has focus, with what belongs to it. */
  int16_t low_end;  /* Where the page ends for what may be cut. */
  bool focused;
  /* Where each line of it begins: the page never begins in the middle of one. */
  int16_t lines[48];
  size_t count;
} Column;

static void begin_line(Column *c, int16_t y) {
  if (c->count < sizeof(c->lines) / sizeof(c->lines[0]))
    c->lines[c->count++] = y;
}

/* Whether what starts at y and is this high can be seen whole. */
static bool whole(const Column *c, int16_t y, int16_t h) {
  return c->draws && y >= c->area.y && y + h <= c->low_end;
}

static void column_text(MpxUi *ui, Column *c, const char *text, uint8_t px,
                        MpxColor color) {
  const int16_t h = mpx_ui_line(px);
  begin_line(c, c->y);
  if (whole(c, c->y, h))
    mpx_ui_text(ui, (MpxRect){c->area.x, c->y, c->area.w, h}, text, color, px,
                MPX_ALIGN_LEFT);
  c->y = (int16_t)(c->y + h);
}

/* What was searched for, a row each, and Clear. */
static void render_recents(MpxUi *ui, Column *c) {
  const MpxApp *app = ui->app;
  const char *words[MPX_APP_RECENTS];
  const size_t n = mpx_recents(app, words);
  const int16_t h = ui->menu_row, pad = ui->sd ? 6 : mpx_ui_px(ui, 20);
  const int16_t mark = ui->font.body, from = c->y;
  if (n == 0u)
    return;
  column_text(ui, c, "Recent", ui->font.title, MPX_COLOR_TEXT_PRIMARY_RGBA8);
  c->y = (int16_t)((c->y + (ui->sd ? 4 : mpx_ui_px(ui, 12))) & ~1);
  for (size_t i = 0u; i <= n; ++i) {
    const MpxRect r = {c->area.x, c->y, c->area.w, (int16_t)(h - (ui->sd ? 2 : 4))};
    const bool here = app->row == i + 1u && !app->on_song;
    begin_line(c, r.y);
    c->y = (int16_t)(c->y + h);
    if (app->row == i + 1u) {
      c->focused = true;
      c->top = i == 0u ? from : r.y;
      c->low = c->y;
    }
    if (!whole(c, r.y, r.h))
      continue;
    const MpxColor ink = here     ? MPX_COLOR_ON_ACCENT_RGBA8
                         : i == n ? MPX_COLOR_TEXT_SECONDARY_RGBA8
                                  : MPX_COLOR_TEXT_PRIMARY_RGBA8;
    if (here)
      mpx_ui_fill(ui, r, MPX_COLOR_ACCENT_RGBA8, ui->radius);
    mpx_ui_icon(ui, (MpxRect){(int16_t)(r.x + pad), r.y, mark, r.h},
                i == n ? MPX_ICON_CROSS : MPX_ICON_RECENT,
                here || i == n ? ink : MPX_COLOR_TEXT_SECONDARY_RGBA8);
    const int16_t x = (int16_t)(r.x + 2 * pad + mark);
    mpx_ui_text(ui, (MpxRect){x, r.y, (int16_t)(r.x + r.w - pad - x), r.h},
                i == n ? "Clear" : words[i], ink, ui->font.body, MPX_ALIGN_LEFT);
    mpx_ui_touch(ui, (MpxTouchTarget){.rect = r,
                                      .kind = MPX_TOUCH_CELL,
                                      .press = MPX_BTN_ACCEPT,
                                      .row = (int16_t)(i + 1u),
                                      .col = -1});
  }
  c->y = (int16_t)((c->y + mpx_ui_px(ui, ui->sd ? 28 : 32)) & ~1);
}

/* The categories of a library. Without one, shapes of them. */
static void render_browse(MpxUi *ui, Column *c, MpxBrowse *browse, int16_t row) {
  const MpxApp *app = ui->app;
  const uint32_t columns = browse_columns(app);
  const int16_t air = (int16_t)(ui->rim + ui->lift);
  const int16_t gap = ui->sd ? 10 : ui->gap;
  const int16_t w = (int16_t)((c->area.w - air - ((int16_t)columns - 1) * gap) /
                              (int16_t)columns);
  /* As wide as half a phone, and no higher where it is as wide as the column. */
  const int16_t shape = (int16_t)(columns > 1u ? w : w / 2);
  const int16_t h = (int16_t)((shape * (int32_t)MPX_TILE_STILL_ASPECT_H /
                               (int32_t)MPX_TILE_STILL_ASPECT_W) &
                              ~1);
  const bool ready = browse != NULL && browse->list.load == MPX_LOAD_READY;
  const uint32_t count = ready ? browse->list.total : (uint32_t)MPX_APP_BROWSE_ITEMS;
  const int16_t from = c->y;
  c->y = (int16_t)((c->y + (ui->sd ? 2 : mpx_ui_px(ui, 8))) & ~1);
  if (browse != NULL) {
    column_text(ui, c, browse->list.heading, ui->font.body,
                MPX_COLOR_TEXT_SECONDARY_RGBA8);
  } else {
    const int16_t line = mpx_ui_line(ui->font.body);
    if (whole(c, c->y, line))
      mpx_ui_bone(ui, (MpxRect){c->area.x, c->y, (int16_t)(w / 2), line});
    c->y = (int16_t)(c->y + line);
  }
  c->y = (int16_t)((c->y + air + (ui->sd ? 2 : 4)) & ~1);
  const int16_t top = c->y;
  const uint32_t focus = browse != NULL ? browse->list.focus : 0u;
  const bool here = browse != NULL && app->row == row && !app->on_song;
  /* The one with focus last, over its neighbours. */
  for (int pass = 0; pass < 2; ++pass)
    for (uint32_t i = 0u; i < count; ++i) {
      const bool on = here && i == focus;
      const MpxRect r = {(int16_t)(c->area.x + (int16_t)(i % columns) * (w + gap)),
                         (int16_t)((top + (int16_t)(i / columns) * (h + gap)) & ~1), w,
                         h};
      if (!c->draws || on != (pass == 1) || r.y >= c->low_end ||
          r.y + h + air <= c->area.y)
        continue;
      mpx_ui_category(ui, r,
                      browse != NULL ? mpx_list_at(&browse->list, browse->items, i)
                                     : NULL,
                      on, whole(c, r.y, h));
      if (browse != NULL)
        mpx_ui_touch(ui, (MpxTouchTarget){.rect = r,
                                          .kind = MPX_TOUCH_TILE,
                                          .press = MPX_BTN_ACCEPT,
                                          .row = row,
                                          .col = -1,
                                          .index = i,
                                          .list = &browse->list});
    }
  const int16_t lines = (int16_t)((count + columns - 1u) / columns);
  for (int16_t i = 0; i < lines; ++i)
    begin_line(c, (int16_t)(top + i * (h + gap) - air));
  c->y = (int16_t)((top + lines * (h + gap) + (ui->sd ? 2 : gap / 2)) & ~1);
  if (browse != NULL && app->row == row) {
    const int16_t at = (int16_t)(top + (int16_t)(focus / columns) * (h + gap));
    c->focused = true;
    c->top = focus < columns ? from : (int16_t)(at - air);
    c->low = (int16_t)(at + h + air);
  }
}

static int16_t scrolled(const MpxUi *ui) {
  const MpxApp *app = ui->app;
  const uint64_t age = app->now_ms - app->search_ms;
  return !ui->glass || age >= MPX_MOTION_LIFT_MS
             ? app->search_to
             : (int16_t)mpx_lerp_i32_q16(
                   app->search_from, app->search_to,
                   mpx_ease_out_cubic_q16(
                       (mpx_q16_t)(age * MPX_Q16_ONE / MPX_MOTION_LIFT_MS)));
}

/* Scrolls no further than it takes to see what has focus and a little of what is
 * beyond it. Nothing moves under a pointer that only passes over it. */
static void follow(MpxUi *ui, const Column *c, int16_t start) {
  MpxApp *app = ui->app;
  const int16_t margin = app->pointer.shown ? 0 : mpx_ui_px(ui, ui->sd ? 40 : 72);
  const int16_t view = (int16_t)(c->low_end - start);
  const int32_t top = c->top - start - margin, low = c->low - start + margin,
                all = c->y - start - view;
  int32_t to = app->search_to;
  if (!c->focused) {
    to = 0;
  } else {
    to = low > to + view ? low - view : to;
    to = top < to ? top : to;
  }
  to = to > all ? all : to;
  to = to < 0 ? 0 : to & ~1;
  for (size_t i = 0u; i < c->count; ++i)
    if (c->lines[i] - start >= to) {
      to = c->lines[i] - start;
      break;
    }
  if (to == app->search_to)
    return;
  app->search_from = scrolled(ui);
  app->search_to = (int16_t)to;
  app->search_ms = app->now_ms;
}

static void render_column(MpxUi *ui, Column *c) {
  MpxApp *app = ui->app;
  render_recents(ui, c);
  /* Which libraries there are is not known before the server has ever answered. */
  const bool unknown = app->browse_load == MPX_LOAD_IDLE && !app->is_demo_mode &&
                       app->libraries_load != MPX_LOAD_READY;
  if (app->browse_count > 0u || unknown)
    column_text(ui, c, "Browse", ui->font.title, MPX_COLOR_TEXT_PRIMARY_RGBA8);
  for (uint8_t i = 0u; i < app->browse_count; ++i)
    render_browse(ui, c, &app->browse[i], (int16_t)mpx_search_row(app, i));
  for (int i = 0; i < 2 && unknown && app->browse_count == 0u; ++i)
    render_browse(ui, c, NULL, -1);
}

static void render_before(MpxUi *ui, int16_t x, int16_t w) {
  const int16_t start = ui->head_y;
  const int16_t end =
      ui->sd ? ui->floor : (int16_t)((ui->hint_y - mpx_ui_px(ui, 6)) & ~1);
  const int16_t reach =
      (int16_t)(ui->rim + ui->lift + (ui->glass ? (int16_t)MPX_FOCUS_GLOW_RADIUS_PX : 0));
  Column c = {.area = {x, (int16_t)(start - (ui->sd ? 0 : mpx_ui_px(ui, 12))), w, 0},
              .y = start,
              .low_end = end};
  c.area.h = (int16_t)(end - c.area.y);
  render_column(ui, &c);
  follow(ui, &c, start);
  const int16_t scroll = scrolled(ui);
  c.y = (int16_t)(start - scroll);
  c.draws = true;
  const MpxRect clip = {(int16_t)(x - reach), c.area.y, (int16_t)(w + 2 * reach),
                        c.area.h};
  if (ui->status == MPX_OK)
    ui->status = mpx_draw_clip_push(ui->list, clip, ui->layer);
  render_column(ui, &c);
  /* What goes on under the page melts there instead of ending in a hard line. */
  const int16_t melt = mpx_ui_px(ui, ui->sd ? 40 : 48);
  if (c.y > end && ui->status == MPX_OK)
    mpx_ui_shade(ui, (MpxRect){clip.x, (int16_t)((end - melt) & ~1), clip.w, melt}, 0u,
                 0u, 255u, 255u);
  if (ui->status == MPX_OK)
    ui->status = mpx_draw_clip_pop(ui->list, ui->layer);
}

/* A group of results, and the next one as far as it fits. */
static void render_groups(MpxUi *ui, MpxShelf *here, MpxShelf *next, int16_t row,
                          int16_t x, int16_t w) {
  ui->row = row;
  mpx_ui_shelf(ui, &here->list, here->items, x, w, ui->head_y, ui->app->row > 0u);
  const MpxRect tile = mpx_ui_tile_size(ui, here->list.shape);
  const int16_t below = (int16_t)(ui->head_y + ui->tile_y - ui->shelf_y + tile.h +
                                  mpx_ui_name_drop(ui, tile) +
                                  mpx_ui_line(ui->font.caption) +
                                  (ui->sd ? 10 : mpx_ui_line(ui->font.note) + ui->gap));
  ui->row = (int16_t)(row + 1);
  if (next != NULL && below + mpx_ui_line(ui->font.title) <= ui->floor)
    mpx_ui_shelf(ui, &next->list, next->items, x, w, (int16_t)(below & ~1), false);
}

void mpx_page_search_render(MpxUi *ui) {
  static const MpxHint typing[] = {{MPX_HINT_CONFIRM, "Type"},
                                   {MPX_HINT_PLAY, "Space"},
                                   {MPX_HINT_BACK, "Delete"}};
  static const MpxHint results[] = {{MPX_HINT_CONFIRM, "Select"},
                                    {MPX_HINT_MENU, "More"},
                                    {MPX_HINT_BACK, "Keyboard"}};
  static const MpxHint plain[] = {{MPX_HINT_CONFIRM, "Select"},
                                  {MPX_HINT_BACK, "Keyboard"}};
  MpxApp *app = ui->app;
  mpx_ui_ambient_tiles(ui, ui->copy_w);
  /* The entry on the left, as wide as the menu, under the name of the page. SD keeps
   * that line for the keys. */
  MpxRect area = {ui->x, ui->top, ui->w, (int16_t)(ui->floor - ui->top)};
  if (!ui->sd) {
    mpx_ui_text(ui, (MpxRect){ui->x, ui->head_y, ui->menu_w, mpx_ui_line(ui->font.title)},
                "Search", MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.title,
                MPX_ALIGN_LEFT);
    area.y = (int16_t)(mpx_ui_px(ui, 118) & ~1);
    area.w = ui->menu_w;
    area.h = (int16_t)(ui->floor - area.y);
  }
  const int16_t keys =
      mpx_ui_keyboard(ui, area, app->query, "Search",
                      app->row == 0u ? app->key_index : -1, MPX_TOUCH_KEY);

  const int16_t x = (int16_t)(ui->x + keys + (ui->sd ? 28 : 2 * ui->gap));
  const int16_t w = (int16_t)(ui->safe.x + ui->safe.w - x);
  if (!mpx_search_asks(app)) {
    render_before(ui, x, w);
  } else if (is_waiting(app)) {
    render_groups(ui, mpx_ui_blank(ui, 0u, MPX_SHAPE_POSTER),
                  mpx_ui_blank(ui, 1u, MPX_SHAPE_POSTER), 1, x, w);
  } else if (app->shelf_count > 0u) {
    const size_t row = app->row > 0u && app->row <= app->shelf_count ? app->row - 1u : 0u;
    render_groups(ui, &app->shelves[row],
                  row + 1u < app->shelf_count ? &app->shelves[row + 1u] : NULL,
                  (int16_t)(row + 1u), x, w);
  } else {
    char text[MPX_APP_QUERY_MAX + 32];
    snprintf(text, sizeof(text), "No results for \"%s\"", app->query);
    mpx_ui_paragraph(ui, (MpxRect){x, (int16_t)(mpx_ui_px(ui, 118) & ~1), w, 0}, text,
                     MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.body, 3);
  }
  mpx_ui_rail(ui);
  if (app->row == 0u)
    mpx_ui_hints(ui, typing, 3u);
  else if (mpx_nav_has_options(mpx_app_focused_item(app)))
    mpx_ui_hints(ui, results, 3u);
  else
    mpx_ui_hints(ui, plain, 2u);
}
