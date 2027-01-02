/* The console interface: where focus goes, what every page says and fits at
 * every tier, and what the loader asks a server for. */
#include "../../tokens/generated/mpx_tokens.h"
#include "mpx_app.h"
#include "mpx_fb_render.h"
#include "mpx_font_atlas.h"
#include "mpx_loader.h"
#include "mpx_recall.h"
#include "../src/mpx_ui.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;

#define EXPECT(cond, ...)                                                      \
  do {                                                                         \
    if (!(cond)) {                                                             \
      ++g_failures;                                                            \
      fprintf(stderr, "FAIL: %s:%d: ", __FILE__, __LINE__);                    \
      fprintf(stderr, __VA_ARGS__);                                            \
      fputc('\n', stderr);                                                     \
    }                                                                          \
  } while (0)

static const MpxTier tiers[] = {MPX_TIER_2, MPX_TIER_3, MPX_TIER_4};
enum { TIERS = sizeof(tiers) / sizeof(tiers[0]) };

static MpxApp app;
static MpxDrawList list;

/* ---- Helpers ------------------------------------------------------------- */

static void start(MpxTier tier) {
  const MpxAppConfig cfg = {"gamecube", "gc-01", tier, 0u, MPX_PAD_GAMECUBE, false};
  EXPECT(mpx_app_init(&app, &cfg, 1000u) == MPX_OK, "init");
}

static void start_demo(MpxTier tier) {
  start(tier);
  EXPECT(mpx_app_seed_demo(&app) == MPX_OK, "seed the offline catalog");
}

static void press(uint32_t button) {
  const MpxInputState input = {.buttons_pressed = button};
  EXPECT(mpx_app_tick(&app, &input, app.now_ms + 50u) == MPX_OK, "tick");
}

static void wait_ms(uint32_t ms) {
  EXPECT(mpx_app_tick(&app, NULL, app.now_ms + ms) == MPX_OK, "tick");
}

/* A button kept down, over frames of 20 ms. */
static void hold(uint32_t button, uint32_t ms) {
  MpxInputState input = {.buttons_pressed = button, .buttons_held = button};
  for (uint32_t at = 0u; at < ms; at += 20u) {
    EXPECT(mpx_app_tick(&app, &input, app.now_ms + 20u) == MPX_OK, "tick");
    input.buttons_pressed = 0u;
  }
}

/* How dark the page is, of 255. */
static uint32_t dimmed(void) {
  const MpxDrawCmd *last = &list.cmds[list.cmd_count - 1u];
  const MpxRect vp = list.layout.viewport;
  return last->type == MPX_DRAW_GRADIENT_QUAD && last->rect.w >= vp.w &&
                 last->rect.h >= vp.h
             ? last->color & 0xFFu
             : 0u;
}

static const char *run_text(const MpxDrawCmd *cmd) {
  return cmd->type == MPX_DRAW_GLYPH_RUN
             ? &list.text_arena[cmd->data.glyph_run.text_offset]
             : "";
}

static const MpxDrawCmd *find_text(const char *text) {
  for (size_t i = 0u; i < list.cmd_count; ++i)
    if (list.cmds[i].type == MPX_DRAW_GLYPH_RUN &&
        !strcmp(run_text(&list.cmds[i]), text))
      return &list.cmds[i];
  return NULL;
}

static bool says(const char *text) { return find_text(text) != NULL; }

static bool says_start(const char *start) {
  for (size_t i = 0u; i < list.cmd_count; ++i)
    if (!strncmp(run_text(&list.cmds[i]), start, strlen(start)))
      return true;
  return false;
}

static bool says_part(const char *part) {
  for (size_t i = 0u; i < list.cmd_count; ++i)
    if (strstr(run_text(&list.cmds[i]), part) != NULL)
      return true;
  return false;
}

/* Every frame: inside the safe area, native type sizes, nothing cut off. */
static void render(const char *where) {
  EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK, "%s renders", where);
  EXPECT(mpx_drawlist_validate_safe_area(&list) == MPX_OK, "%s safe area",
         where);
  const bool crt = app.tier == MPX_TIER_4;
  for (size_t i = 0u; i < list.cmd_count; ++i) {
    const MpxDrawCmd *cmd = &list.cmds[i];
    if (cmd->type != MPX_DRAW_GLYPH_RUN)
      continue;
    const uint8_t px = cmd->data.glyph_run.font_size_px;
    uint16_t scale = 0u;
    const MpxFontFace *face = mpx_font_atlas_select(px, crt, &scale);
    EXPECT(face->px_size == px && face->deflicker_480i == crt && scale == 256u,
           "%s needs a native %upx face for '%s'", where, px, run_text(cmd));
    /* Icons are centered on their box and may pass it. */
    if ((uint8_t)run_text(cmd)[0] == 0xEEu)
      continue;
    EXPECT(mpx_measure_text_px(app.tier, run_text(cmd), px) <= cmd->rect.w,
           "%s cuts off '%s' (tier %u)", where, run_text(cmd),
           (unsigned)app.tier);
  }
}

static MpxCatalogItem title(MpxItemType type, const char *key,
                            const char *name) {
  MpxCatalogItem item = {.type = type,
                         .kind = type == MPX_ITEM_MOVIE ? MPX_MEDIA_MOVIE
                                                        : MPX_MEDIA_TV,
                         .duration_ms = 6000000u};
  mpx_copy_text(item.rating_key, sizeof(item.rating_key), key);
  mpx_copy_text(item.title, sizeof(item.title), name);
  return item;
}

static void fill(MpxShelf *shelf, const char *heading, const char *path,
                 const MpxCatalogItem *items, uint32_t count) {
  mpx_list_init(&shelf->list, shelf->items, MPX_APP_SHELF_ITEMS,
                MPX_APP_SHELF_PAGE, MPX_SHAPE_POSTER, heading);
  mpx_copy_text(shelf->list.path, sizeof(shelf->list.path), path);
  for (uint32_t i = 0u; i < count; ++i)
    mpx_list_put(&shelf->list, shelf->items, i, &items[i]);
  shelf->list.total = count;
  shelf->list.load = MPX_LOAD_READY;
}

/* Signed in to a server with two libraries, like the offline catalog but live:
 * nothing in it comes from the built-in titles. */
static void start_live(MpxTier tier) {
  start(tier);
  (void)mpx_app_set_screen(&app, MPX_SCREEN_HOME);
  app.authenticated = true;
  app.libraries_load = app.home_load = MPX_LOAD_READY;
  mpx_copy_text(app.profile_name, sizeof(app.profile_name), "Sam");
  mpx_copy_text(app.server_name, sizeof(app.server_name), "Attic");
  app.libraries[0] =
      (MpxLibrary){"1", "Movies", MPX_ITEM_MOVIE, MPX_MEDIA_MOVIE, false, MPX_CJK_FORM_JAPAN,
       MPX_KEYS_LATIN, ""};
  app.libraries[1] =
      (MpxLibrary){"2", "TV Shows", MPX_ITEM_SHOW, MPX_MEDIA_TV, false, MPX_CJK_FORM_JAPAN,
       MPX_KEYS_LATIN, ""};
  app.library_count = 2u;
}

/* ---- Start and sign-in ---------------------------------------------------- */

static void test_start(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start(tiers[t]);
    EXPECT(app.screen == MPX_SCREEN_PIN_AUTH && !app.authenticated &&
               app.home_count == 0u && app.seat_count == 0u &&
               !app.is_demo_mode,
           "starts signed out and empty");
    render("sign-in without a code");
    mpx_copy_text(app.pin_code, sizeof(app.pin_code), "Z9Q2");
    render("sign-in");
    EXPECT(says("Welcome to Multiplex") && says("Go to plex.tv/link and enter") &&
               says("Get a New Code") && says("Z") && says("9") && says("Q") &&
               says("2"),
           "the code is one box per character, under where it goes");
    press(MPX_BTN_ACCEPT);
    EXPECT(app.screen == MPX_SCREEN_PIN_AUTH && !app.authenticated,
           "only plex.tv can approve a sign-in");
    (void)mpx_app_set_screen(&app, MPX_SCREEN_HOME);
    app.home_load = MPX_LOAD_WANTED;
    render("home before its first shelf");
    app.home_load = MPX_LOAD_READY;
    render("home on an empty server");
    EXPECT(says("Nothing here yet"), "an empty server says so");
  }
}

/* ---- Focus ---------------------------------------------------------------- */

static void test_home_focus(void) {
  start_demo(MPX_TIER_4);
  EXPECT(app.is_demo_mode && app.home_count == 3u && app.seat_count == 4u,
         "offline catalog");
  render("offline home");
  EXPECT(says("Continue Watching"), "home opens on Continue Watching");
  const int16_t shelf_y = find_text("Continue Watching")->rect.y;

  press(MPX_BTN_DOWN);
  press(MPX_BTN_RIGHT);
  press(MPX_BTN_RIGHT);
  render("second shelf");
  EXPECT(app.home_row == 1u && app.home[1].list.focus == 2u, "third movie");
  EXPECT(find_text("Recently Added Movies") != NULL &&
             find_text("Recently Added Movies")->rect.y == shelf_y,
         "the focused shelf stays where the first one was");
  EXPECT(says("Kestrel Run"), "the title block follows focus");

  press(MPX_BTN_DOWN);
  press(MPX_BTN_RIGHT);
  press(MPX_BTN_UP);
  EXPECT(app.home_row == 1u && app.home[1].list.focus == 2u &&
             app.home[2].list.focus == 1u,
         "every shelf remembers its own place");

  press(MPX_BTN_ACCEPT);
  EXPECT(app.screen == MPX_SCREEN_DETAIL &&
             !strcmp(app.item.title, "Kestrel Run"),
         "opens the focused title");
  press(MPX_BTN_BACK);
  EXPECT(app.screen == MPX_SCREEN_HOME && app.home_row == 1u &&
             app.home[1].list.focus == 2u,
         "back lands on the tile it left");
  press(MPX_BTN_BACK);
  EXPECT(app.home_row == 0u && !app.menu_open, "back goes to the top first");
  press(MPX_BTN_BACK);
  EXPECT(app.menu_open, "and then to the menu");
}

/* No tile reaches the hints. A next shelf shows enough of its tiles to know it by, or
 * only its name. On a CRT the hints have air of their own. */
static void test_hint_space(void) {
  static const MpxTileShape shapes[] = {MPX_SHAPE_STILL, MPX_SHAPE_POSTER,
                                        MPX_SHAPE_AVATAR};
  const MpxCatalogItem item = title(MPX_ITEM_MOVIE, "11", "Tideline");
  unsigned with_tiles = 0u;
  for (size_t c = 0u; c < TIERS * 3u * 3u; ++c) {
    start_live(tiers[c / 9u]);
    fill(&app.home[0], "First", "/1", &item, 1u);
    fill(&app.home[1], "Second", "/2", &item, 1u);
    app.home[0].list.shape = shapes[c / 3u % 3u];
    app.home[1].list.shape = shapes[c % 3u];
    app.home_count = 2u;
    render("two shelves");
    const int16_t hints = find_text("Select")->rect.y;
    const int16_t air =
        app.tier == MPX_TIER_4 ? (int16_t)(find_text("Select")->rect.h / 2) : 4;
    const int16_t least = app.tier == MPX_TIER_2 ? 40 : 26;
    const MpxDrawCmd *next = find_text("Second");
    EXPECT(next != NULL, "the next shelf is named");
    for (size_t i = 0u; i < list.cmd_count; ++i)
      EXPECT(list.cmds[i].type != MPX_DRAW_CLIP_PUSH ||
                 list.cmds[i].rect.y + list.cmds[i].rect.h <= hints - air,
             "tiles stay clear of the hints");
    for (size_t i = 0u; i < app.touch.count; ++i) {
      const MpxTouchTarget *at = &app.touch.targets[i];
      if (at->list != &app.home[1].list)
        continue;
      ++with_tiles;
      EXPECT(at->rect.y > next->rect.y &&
                 at->rect.y + least <= hints - air,
             "enough of the next shelf shows to know it by");
    }
  }
  EXPECT(with_tiles > 0u, "stills leave room for the next shelf");
}

static void test_held_button(void) {
  start_demo(MPX_TIER_2);
  press(MPX_BTN_DOWN);
  MpxInputState held = {.buttons_pressed = MPX_BTN_RIGHT,
                        .buttons_held = MPX_BTN_RIGHT};
  (void)mpx_app_tick(&app, &held, app.now_ms + 16u);
  held.buttons_pressed = 0u;
  for (int i = 0; i < 25; ++i) /* 400 ms */
    (void)mpx_app_tick(&app, &held, app.now_ms + 16u);
  EXPECT(app.home[1].list.focus == 1u, "a press moves one tile");
  for (int i = 0; i < 25; ++i)
    (void)mpx_app_tick(&app, &held, app.now_ms + 16u);
  EXPECT(app.home[1].list.focus > 2u, "a held direction keeps moving");
}

static void test_menu(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    MpxCatalogItem item = title(MPX_ITEM_MOVIE, "11", "Tideline");
    fill(&app.home[0], "Recently Added", "/r", &item, 1u);
    app.home_count = 1u;
    app.has_live_tv = true;
    press(MPX_BTN_LEFT);
    EXPECT(app.menu_open, "left of the first tile is the menu");
    render("menu");
    EXPECT(says("Sam") && says("Search") && says("Home") && says("Movies") &&
               says("TV Shows") && says("Live TV") && !says("All Libraries"),
           "without pins the menu lists every library");
    press(MPX_BTN_RIGHT);
    EXPECT(!app.menu_open && app.home[0].list.focus == 0u,
           "right goes back to the page");

    app.libraries[0].pinned = true;
    press(MPX_BTN_LEFT);
    render("menu with a pin");
    EXPECT(says("Movies") && !says("TV Shows") && says("All Libraries"),
           "with a pin the rest move under All Libraries");
    press(MPX_BTN_DOWN);
    EXPECT(mpx_nav_menu_here(&app) + 1u == app.menu_focus && says("Watchlist"),
           "the Watchlist is under Home");
    press(MPX_BTN_DOWN);
    press(MPX_BTN_ACCEPT);
    EXPECT(app.screen == MPX_SCREEN_LIBRARY && app.library == 0u &&
               app.tab == MPX_TAB_RECOMMENDED && !app.menu_open,
           "a library opens on Recommended");

    /* More libraries than lines, with names wider than the menu. */
    for (size_t i = 0u; i < MPX_APP_LIBRARIES; ++i) {
      app.libraries[i] = app.libraries[1];
      mpx_copy_text(app.libraries[i].title, sizeof(app.libraries[i].title),
                    "A very long library name here");
    }
    app.library_count = MPX_APP_LIBRARIES;
    (void)mpx_app_set_screen(&app, MPX_SCREEN_HOME);
    press(MPX_BTN_LEFT);
    for (int i = 0; i < 30; ++i) {
      press(MPX_BTN_DOWN);
      render("long menu");
    }
    EXPECT(says("Live TV"), "the menu scrolls to its last row");
  }
}

/* The first library is under Home and the Watchlist in the menu. */
static void go_to_movies(void) {
  press(MPX_BTN_LEFT);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
}

/* Paging: a library of any size, in a fixed window. */
static void test_grid(void) {
  start_live(MPX_TIER_2);
  go_to_movies();
  press(MPX_BTN_R1);
  EXPECT(app.tab == MPX_TAB_LIBRARY && app.row == 2u,
         "shoulders change tabs and keep focus in the grid");
  MpxList *grid = &app.grid.list;
  EXPECT(!strcmp(grid->path, "/library/sections/1/all?type=1&sort=titleSort"),
         "movies by title: %s", grid->path);
  grid->total = 900u;
  grid->load = MPX_LOAD_READY;
  uint32_t from, count;
  for (int i = 0; i < 160; ++i) {
    mpx_app_grid_window(&app, &from, &count);
    EXPECT(grid->focus >= from && grid->focus < from + count &&
               count + MPX_APP_GRID_PAGE <= MPX_APP_GRID_ITEMS,
           "the window holds the focused title and fits its slots");
    for (uint32_t at = from; at < from + count && at < grid->total; ++at) {
      MpxCatalogItem item = title(MPX_ITEM_MOVIE, "9", "Row");
      mpx_list_put(grid, app.grid.items, at, &item);
    }
    EXPECT(mpx_list_missing(grid, app.grid.items, from, count) == grid->total,
           "a page never pushes out another one on screen");
    press(MPX_BTN_DOWN);
  }
  EXPECT(grid->focus == 894u, "down stops in the last row");
  EXPECT(mpx_list_at(grid, app.grid.items, 0u) == NULL,
         "rows far from focus have been let go");

  /* Letters jump, and the grid comes back to where they point. */
  app.letters_load = MPX_LOAD_READY;
  app.letter_count = 3u;
  app.letters[0] = (MpxLetter){"A", 0u};
  app.letters[1] = (MpxLetter){"M", 400u};
  app.letters[2] = (MpxLetter){"Z", 880u};
  for (int i = 0; i < 6; ++i)
    press(MPX_BTN_RIGHT);
  EXPECT(app.row == 3u, "right of the last column are the letters");
  press(MPX_BTN_UP);
  EXPECT(grid->focus == 400u, "a letter moves the grid");
  press(MPX_BTN_LEFT);
  EXPECT(app.row == 2u && grid->focus == 400u, "left goes back to it");

  /* Sorting is a panel over the page, and starts the list again. */
  while (app.row == 2u)
    press(MPX_BTN_UP);
  EXPECT(app.row == 1u, "above the grid are filter and sort");
  press(MPX_BTN_RIGHT);
  press(MPX_BTN_ACCEPT);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  EXPECT(app.panel_depth == 0u && app.sort == 1u &&
             strstr(grid->path, "sort=addedAt:desc") != NULL &&
             grid->again == MPX_AGAIN_OTHER,
         "date added: %s", grid->path);
  render("a new sort that is on its way");
  EXPECT(says("900 items") && says("By Date Added") && grid->total == 900u &&
             grid->load == MPX_LOAD_READY,
         "what was there stays until the answer comes");
  /* The same one again turns it around, and the letters go with A to Z only. */
  press(MPX_BTN_ACCEPT);
  EXPECT(strstr(grid->path, "sort=addedAt:desc") != NULL, "not yet");
  app.panel[0].focus = 1u;
  press(MPX_BTN_ACCEPT);
  EXPECT(app.sort == 1u && app.sort_back &&
             strstr(grid->path, "sort=addedAt") != NULL &&
             strstr(grid->path, ":desc") == NULL,
         "oldest first: %s", grid->path);
  press(MPX_BTN_ACCEPT);
  app.panel[0].focus = 0u;
  press(MPX_BTN_ACCEPT);
  EXPECT(app.sort == 0u && !app.sort_back && app.letters_due,
         "another one starts the usual way round: %s", grid->path);
}

static void tap_middle(MpxRect r);
static void tap_text(const char *text);

/* Under a shelf of stills the next one begins, as far as there is room. */
static void test_next_shelf(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    MpxCatalogItem items[6];
    for (size_t i = 0u; i < 6u; ++i) {
      items[i] = title(MPX_ITEM_MOVIE, "1", "Still");
      strcpy(items[i].art, "/art/1");
    }
    fill(&app.home[0], "First Row", "/a", items, 6u);
    app.home[0].list.shape = MPX_SHAPE_STILL;
    for (size_t i = 0u; i < 6u; ++i)
      strcpy(items[i].title, "Poster");
    fill(&app.home[1], "Second Row", "/b", items, 6u);
    app.home_count = 2u;
    render("two shelves");
    const MpxDrawCmd *first = find_text("First Row"),
                     *second = find_text("Second Row");
    EXPECT(first != NULL && second != NULL && second->rect.y > first->rect.y,
           "the next shelf is named, tier %u", (unsigned)tiers[t]);
    if (tiers[t] == MPX_TIER_4 || first == NULL || second == NULL)
      continue;
    EXPECT(second->rect.x == first->rect.x,
           "in its own place under this one, tier %u", (unsigned)tiers[t]);
    /* Its tiles can be tapped, and Down brings it up to where this one was. */
    const MpxTouchTarget *under = NULL;
    for (size_t i = 0u; i < app.touch.count; ++i)
      if (app.touch.targets[i].list == &app.home[1].list &&
          app.touch.targets[i].index == 1u)
        under = &app.touch.targets[i];
    EXPECT(under != NULL, "its second tile is on screen");
    if (under == NULL)
      continue;
    const int16_t place = first->rect.y;
    const MpxRect tile = under->rect;
    press(MPX_BTN_DOWN);
    wait_ms(1000u);
    render("the second shelf");
    second = find_text("Second Row");
    EXPECT(app.home_row == 1u && second != NULL && second->rect.y == place,
           "the focused shelf never moves on screen, tier %u",
           (unsigned)tiers[t]);
    press(MPX_BTN_UP);
    wait_ms(1000u);
    render("back up");
    tap_middle((MpxRect){tile.x, tile.y, tile.w, 40});
    EXPECT(app.home_row == 1u && app.home[1].list.focus == 1u,
           "a tap lands on the shelf below, tier %u", (unsigned)tiers[t]);
  }
}

/* The hints never cut off the poster that has focus. */
static void test_focused_poster_is_whole(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    go_to_movies();
    press(MPX_BTN_R1);
    MpxList *grid = &app.grid.list;
    grid->total = 40u;
    grid->load = MPX_LOAD_READY;
    for (uint32_t i = 0u; i < 40u; ++i) {
      MpxCatalogItem item = title(MPX_ITEM_MOVIE, "9", "Row");
      mpx_list_put(grid, app.grid.items, i, &item);
    }
    for (int row = 0; row < 7; ++row) {
      wait_ms(1000u);
      render("grid");
      const MpxDrawCmd *rim = NULL;
      for (size_t i = 0u; i < list.cmd_count; ++i)
        if (list.cmds[i].type == MPX_DRAW_ROUND_RECT_9SLICE &&
            list.cmds[i].color == MPX_FOCUS_OUTLINE_RGBA8)
          rim = &list.cmds[i];
      EXPECT(rim != NULL && rim->rect.h * 100 > rim->rect.w * 140,
             "row %d of the grid shows its whole focused poster, tier %u", row,
             (unsigned)tiers[t]);
      press(MPX_BTN_DOWN);
    }
  }
}

static void open_first_library(void) {
  go_to_movies();
  app.tab_mask = 31u;
  press(MPX_BTN_UP);
}

/* All five tabs are wider than a 480i line. The selected one is always whole,
 * and only tabs with something in them are offered. */
static void test_tabs(void) {
  static const char *const tabs[] = {"Recommended", "Library", "Collections",
                                     "Playlists", "Categories"};
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    go_to_movies();
    render("tabs before the server answered");
    EXPECT(says("Recommended") && says("Library") && !says("Collections"),
           "no tab is offered before it is known to have something");
    app.tab_mask = 31u;
    press(MPX_BTN_UP);
    for (size_t i = 0u; i < 5u; ++i) {
      render("tabs");
      const MpxDrawCmd *tab = find_text(tabs[i]);
      EXPECT(app.tab == i && tab != NULL &&
                 mpx_measure_text_px(app.tier, tabs[i],
                                     tab->data.glyph_run.font_size_px) <=
                     tab->rect.w,
             "'%s' is whole when selected, tier %u", tabs[i],
             (unsigned)tiers[t]);
      press(MPX_BTN_RIGHT);
    }
    EXPECT(app.tab == MPX_TAB_CATEGORIES, "right stops at the last tab");
    press(MPX_BTN_R1);
    EXPECT(app.tab == MPX_TAB_RECOMMENDED, "shoulders go around");
  }
}

/* Whichever tab is selected, each one on screen is whole (render checks that),
 * and an arrow stands for the ones that are not. */
static void test_tabs_say_there_are_more(void) {
  static const char *const tabs[] = {"Recommended", "Library", "Collections",
                                     "Playlists", "Categories"};
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    open_first_library();
    for (size_t i = 0u; i < 5u; ++i) {
      render("tabs");
      EXPECT(says(tabs[0]) != says(MPX_ICON_LEFT),
             "the first tab or an arrow at tab %zu, tier %u", i,
             (unsigned)tiers[t]);
      EXPECT(says(tabs[4]) != says(MPX_ICON_RIGHT),
             "the last tab or an arrow at tab %zu, tier %u", i,
             (unsigned)tiers[t]);
      EXPECT(i == 4u || says(tabs[i + 1u]), "the next tab shows, tier %u",
             (unsigned)tiers[t]);
      press(MPX_BTN_RIGHT);
    }
  }
}

/* In every row of a grid the focused poster has its name under it, and a long
 * name is not cut to the width of its poster. */
static void test_focused_poster_is_named(void) {
  static const char name[] = "Birds of Prey and Passage";
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    open_first_library();
    press(MPX_BTN_R1);
    MpxList *grid = &app.grid.list;
    grid->total = 40u;
    grid->load = MPX_LOAD_READY;
    const uint32_t columns = tiers[t] == MPX_TIER_4 ? 4u : 6u;
    for (uint32_t i = 0u; i < 40u; ++i) {
      MpxCatalogItem item = title(MPX_ITEM_MOVIE, "9", "Row");
      mpx_list_put(grid, app.grid.items, i, &item);
    }
    for (uint32_t row = 0u; row < 4u; ++row) {
      /* First, in between, and last, where the name runs the other way. */
      const uint32_t cols[] = {0u, 2u, columns - 1u};
      for (size_t c = 0u; c < 3u; ++c) {
        grid->focus = row * columns + cols[c];
        MpxCatalogItem plain = title(MPX_ITEM_MOVIE, "9", "Row");
        MpxCatalogItem lead = title(MPX_ITEM_MOVIE, "9", name);
        app.row = 2u;
        mpx_list_put(grid, app.grid.items, grid->focus, &lead);
        grid->scroll_from = grid->scroll_to = (int32_t)row;
        wait_ms(1000u);
        render("named grid");
        /* A 480i poster has room for ten letters; its name gets twenty. */
        EXPECT(tiers[t] == MPX_TIER_4 ? says_start("Birds of Prey and P")
                                      : says(name),
               "row %u column %u says its name, tier %u", (unsigned)row,
               (unsigned)cols[c], (unsigned)tiers[t]);
        mpx_list_put(grid, app.grid.items, grid->focus, &plain);
      }
    }
    /* With focus up on the tabs, no name runs over another. */
    grid->focus = 0u;
    grid->scroll_from = grid->scroll_to = 0;
    MpxCatalogItem lead = title(MPX_ITEM_MOVIE, "9", name);
    MpxCatalogItem beside = title(MPX_ITEM_MOVIE, "9", "Beside");
    /* With artwork, so only the caption can say it. */
    strcpy(beside.poster, "#101");
    mpx_list_put(grid, app.grid.items, 0u, &lead);
    mpx_list_put(grid, app.grid.items, 1u, &beside);
    app.row = 0u;
    render("grid under the tabs");
    EXPECT(says("Beside"), "the poster beside keeps its name, tier %u",
           (unsigned)tiers[t]);
  }
}

/* The rail's icons keep clear of the outline of whatever has focus. */
static void test_rail_stands_clear(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    const MpxCatalogItem item = title(MPX_ITEM_MOVIE, "1", "Tideline");
    fill(&app.home[0], "Row", "/r", &item, 1u);
    app.home_count = 1u;
    render("home");
    const MpxDrawCmd *icon = find_text(MPX_ICON_HOME), *rim = NULL;
    for (size_t i = 0u; i < list.cmd_count; ++i)
      if (list.cmds[i].type == MPX_DRAW_ROUND_RECT_9SLICE &&
          list.cmds[i].color == MPX_FOCUS_OUTLINE_RGBA8)
        rim = &list.cmds[i];
    const int air =
        icon != NULL && rim != NULL ? rim->rect.x - icon->rect.x - icon->rect.w
                                    : 0;
    EXPECT(air * 80 >= list.layout.viewport.h, "%d px of air, tier %u", air,
           (unsigned)tiers[t]);
  }
}

static void test_search(void) {
  start_live(MPX_TIER_4);
  (void)mpx_app_set_screen(&app, MPX_SCREEN_SEARCH);
  render("empty search");
  press(MPX_BTN_ACCEPT); /* a */
  press(MPX_BTN_RIGHT);
  press(MPX_BTN_ACCEPT); /* b */
  EXPECT(!strcmp(app.query, "ab") && app.shelves_load == MPX_LOAD_IDLE,
         "nothing is asked for while typing");
  wait_ms(500u);
  EXPECT(app.shelves_load == MPX_LOAD_WANTED, "a short pause searches");
  press(MPX_BTN_PLAY_PAUSE);
  press(MPX_BTN_PLAY_PAUSE);
  EXPECT(!strcmp(app.query, "ab "), "one space, never two");
  press(MPX_BTN_BACK);
  press(MPX_BTN_BACK);
  EXPECT(!strcmp(app.query, "a") && !app.menu_open, "back deletes first");
  for (size_t i = 0u; i < 2u * MPX_APP_QUERY_MAX; ++i) {
    app.key_index = 22u; /* w, the widest letter */
    press(MPX_BTN_ACCEPT);
  }
  EXPECT(strlen(app.query) == MPX_APP_QUERY_MAX - 1u, "the field is bounded");
  render("full search field");
  app.key_index = MPX_KEY_CLEAR;
  press(MPX_BTN_ACCEPT);
  press(MPX_BTN_BACK);
  EXPECT(app.query[0] == '\0' && app.menu_open, "then back opens the menu");
}

static const MpxTouchTarget *target(MpxTouchKind kind, uint32_t index);

/* To a key by arrows, as a thumb goes: up or down first, then along. */
static void steer(uint32_t key) {
  for (int i = 0; i < 30 && app.key_index != key; ++i) {
    render("a keyboard");
    const MpxRect at = target(MPX_TOUCH_KEY, app.key_index)->rect,
                  to = target(MPX_TOUCH_KEY, key)->rect;
    press(to.y + to.h <= at.y   ? MPX_BTN_UP
          : to.y >= at.y + at.h ? MPX_BTN_DOWN
          : to.x < at.x         ? MPX_BTN_LEFT
                                : MPX_BTN_RIGHT);
  }
  EXPECT(app.key_index == key && !app.menu_open, "key %u is reached, not %u",
         (unsigned)key, app.key_index);
}

/* From the menu, as someone would. */
static void open_search(void) {
  (void)mpx_app_set_screen(&app, MPX_SCREEN_HOME);
  press(MPX_BTN_LEFT);
  for (int i = 0; i < 20 && app.screen == MPX_SCREEN_HOME; ++i) {
    render("the menu");
    const MpxTouchTarget *row = target(MPX_TOUCH_MENU, 1u);
    tap_middle(row->rect);
  }
  EXPECT(app.screen == MPX_SCREEN_SEARCH, "the menu opens Search");
}

static void use_titles(const char *const *names, uint32_t count) {
  MpxCatalogItem items[8];
  for (uint32_t i = 0u; i < count; ++i)
    items[i] = title(MPX_ITEM_MOVIE, "1", names[i]);
  fill(&app.home[0], "Row", "/r", items, count);
  app.home_count = 1u;
}

static void test_alphabets(void) {
  static const struct {
    const char *all, *name;
  } typed[MPX_KEYS_COUNT] = {
      {"abcdefghijklmnopqrstuvwxyz0123456789", "ABC"},
      {"абвгдеёжзийклмнопрстуфхцчшщъыьэюяіїєґў0123456789", "АБВ"},
      {"αβγδεζηθικλμνξοπρσςτυφχψω0123456789", "αβγ"},
      {"აბგდევზთიკლმნოპჟრსტუფქღყშჩცძწჭხჯჰ0123456789", "აბგ"},
      {"աբգդեզէըթժիլխծկհձղճմյնշոչպջռսվտրցւփքօֆ0123456789", "ԱԲԳ"},
      {"ㄱㄲㄴㄷㄸㄹㅁㅂㅃㅅㅆㅇㅈㅉㅊㅋㅌㅍㅎㅏㅐㅑㅒㅓㅔㅕㅖㅗㅛㅜㅠㅡㅣ0123456789",
       "가나다"}};
  static const char *const english[] = {"Tideline", "Amélie", "千と千尋の神隠し"};
  for (size_t t = 0u; t < TIERS; ++t) {
    /* An English library starts in Latin, and nothing there is new: the key for
     * alphabets is only above the top row, and holding Up does not lead to it. */
    start_live(tiers[t]);
    use_titles(english, 3u);
    open_search();
    EXPECT(app.keys == MPX_KEYS_LATIN && app.key_index == 0u, "Latin first");
    steer(18u);
    const MpxInputState held = {.buttons_held = MPX_BTN_UP};
    press(MPX_BTN_UP);
    for (int i = 0; i < 40; ++i)
      EXPECT(mpx_app_tick(&app, &held, app.now_ms + 50u) == MPX_OK, "held");
    EXPECT(app.key_index == 0u, "holding Up stops at a, not %u", app.key_index);
    press(MPX_BTN_DOWN);

    /* Round all of them, reaching each key by arrows and typing with it. */
    for (int k = MPX_KEYS_LATIN; k < MPX_KEYS_COUNT; ++k) {
      EXPECT((int)app.keys == k, "alphabet %d follows, not %d", k,
             (int)app.keys);
      char joined[128] = "";
      const char *p = typed[k].all, *end = p + strlen(p);
      for (uint32_t key = 0u; p < end; ++key) {
        const char *from = p;
        (void)mpx_utf8_next(&p, end);
        steer(key);
        const size_t before = strlen(app.query);
        press(MPX_BTN_ACCEPT);
        EXPECT(strlen(app.query) == before + (size_t)(p - from) &&
                   !memcmp(app.query + before, from, (size_t)(p - from)),
               "key %u of %s types its letter", (unsigned)key, typed[k].name);
        strcat(joined, app.query + before);
        /* All of it goes, and nothing before it. */
        press(MPX_BTN_BACK);
        EXPECT(strlen(app.query) == before, "and Back takes it away whole");
      }
      EXPECT(!strcmp(joined, typed[k].all), "%s has every letter",
             typed[k].name);
      steer(MPX_KEY_CLEAR);
      steer(MPX_KEY_ALPHABET);
      render("the alphabet key");
      EXPECT(find_text(typed[k == 0 ? 1 : 0].name) != NULL,
             "one that was typed in leads back to Latin");
      if (k + 1 < MPX_KEYS_COUNT) {
        /* Past those already seen, without typing. */
        for (int i = 0; i < 12 && (int)app.keys != k + 1; ++i)
          press(MPX_BTN_ACCEPT);
      }
    }
    press(MPX_BTN_ACCEPT);
    EXPECT(app.keys == MPX_KEYS_LATIN, "back to Latin");
    press(MPX_BTN_ACCEPT);
    EXPECT(app.keys == MPX_KEYS_KOREAN, "and to the last one used");

    /* It stays, and a finger does the same. */
    open_search();
    EXPECT(app.keys == MPX_KEYS_KOREAN, "the choice is remembered");
    while (app.keys != MPX_KEYS_CYRILLIC) {
      render("tapping through");
      tap_middle(target(MPX_TOUCH_KEY, MPX_KEY_ALPHABET)->rect);
    }
    render("Cyrillic to tap");
    const MpxDrawCmd *key = find_text("ж");
    EXPECT(key != NULL, "a key to tap");
    if (key != NULL)
      tap_middle(key->rect);
    EXPECT(!strcmp(app.query, "ж"), "a tap types: '%s'", app.query);
    render("Delete to tap");
    tap_middle(target(MPX_TOUCH_KEY, MPX_KEY_DELETE)->rect);
    EXPECT(app.query[0] == '\0', "and deletes the letter");

    /* A full field takes no part of a letter, and is still drawn. */
    static const struct {
      MpxKeys keys;
      size_t bytes;
    } fits[] = {{MPX_KEYS_CYRILLIC, 94u}, {MPX_KEYS_GEORGIAN, 93u}};
    for (size_t f = 0u; f < 2u; ++f) {
      app.keys = fits[f].keys;
      app.query[0] = '\0';
      app.key_index = 24u;
      for (int i = 0; i < MPX_APP_QUERY_MAX; ++i)
        press(MPX_BTN_ACCEPT);
      EXPECT(strlen(app.query) == fits[f].bytes, "%zu bytes are whole letters",
             strlen(app.query));
      render("a full field");
      press(MPX_BTN_BACK);
      EXPECT(strlen(app.query) == fits[f].bytes - 2u - f, "one letter less");
    }
  }

  /* What the server keeps decides where it starts, and what comes next. */
  static const char *const russian[] = {"Сталкер", "Брат 2", "Alien"};
  static const char *const some[] = {"Alien", "2001", "Brazil", "Ο Θίασος"};
  start_live(MPX_TIER_2);
  app.library_count = 0u;
  use_titles(russian, 3u);
  open_search();
  EXPECT(app.keys == MPX_KEYS_CYRILLIC, "mostly Russian titles");
  render("Russian first");
  EXPECT(find_text("ABC") != NULL, "with Latin one press away");
  start_live(MPX_TIER_2);
  use_titles(some, 4u);
  open_search();
  EXPECT(app.keys == MPX_KEYS_LATIN && app.keys_offered == MPX_KEYS_GREEK,
         "a few Greek ones are offered next");
  start_live(MPX_TIER_2);
  for (size_t i = 0u; i < app.library_count; ++i)
    app.libraries[i].keys = MPX_KEYS_GEORGIAN;
  open_search();
  EXPECT(app.keys == MPX_KEYS_GEORGIAN, "the libraries' language counts");
}

/* One press of the Korean key with this letter. */
static void korean_key(uint32_t letter) {
  static const char keys[] = "ㄱㄲㄴㄷㄸㄹㅁㅂㅃㅅㅆㅇㅈㅉㅊㅋㅌㅍㅎㅏㅐㅑㅒㅓㅔㅕㅖㅗㅛㅜㅠㅡㅣ";
  const char *p = keys, *end = keys + strlen(keys);
  for (uint8_t key = 0u; p < end; ++key)
    if (mpx_utf8_next(&p, end) == letter) {
      app.key_index = key;
      press(MPX_BTN_ACCEPT);
      return;
    }
  EXPECT(false, "U+%04X has a key", (unsigned)letter);
}

static void korean_keys(const char *letters) {
  const char *p = letters, *end = p + strlen(p);
  while (p < end)
    korean_key(mpx_utf8_next(&p, end));
}

static void korean_start(MpxTier tier) {
  start_live(tier);
  (void)mpx_app_set_screen(&app, MPX_SCREEN_SEARCH);
  app.keys = MPX_KEYS_KOREAN;
}

/* U+AC00 and what follows it, in UTF-8. */
static void put_syllable(char out[4], unsigned lead, unsigned vowel,
                         unsigned tail) {
  const uint32_t cp = 0xAC00u + (lead * 21u + vowel) * 28u + tail;
  out[0] = (char)(0xE0u | cp >> 12);
  out[1] = (char)(0x80u | (cp >> 6 & 0x3Fu));
  out[2] = (char)(0x80u | (cp & 0x3Fu));
  out[3] = '\0';
}

static void test_korean(void) {
  /* Every syllable there is: typed, then with a vowel after it, then deleted. */
  static const char *const leads[] = {"ㄱ", "ㄲ", "ㄴ", "ㄷ", "ㄸ", "ㄹ", "ㅁ",
                                      "ㅂ", "ㅃ", "ㅅ", "ㅆ", "ㅇ", "ㅈ", "ㅉ",
                                      "ㅊ", "ㅋ", "ㅌ", "ㅍ", "ㅎ"};
  static const char *const vowels[] = {
      "ㅏ", "ㅐ",   "ㅑ",   "ㅒ",   "ㅓ", "ㅔ", "ㅕ",   "ㅖ",   "ㅗ",   "ㅗㅏ", "ㅗㅐ",
      "ㅗㅣ", "ㅛ", "ㅜ", "ㅜㅓ", "ㅜㅔ", "ㅜㅣ", "ㅠ", "ㅡ", "ㅡㅣ", "ㅣ"};
  /* The keys of an ending; what stays of it, and what a vowel takes along. */
  static const struct {
    const char *keys;
    uint8_t stays, goes;
  } tails[] = {{"", 0, 0},     {"ㄱ", 0, 0},   {"ㄲ", 0, 1},   {"ㄱㅅ", 1, 9},
               {"ㄴ", 0, 2},   {"ㄴㅈ", 4, 12}, {"ㄴㅎ", 4, 18}, {"ㄷ", 0, 3},
               {"ㄹ", 0, 5},   {"ㄹㄱ", 8, 0}, {"ㄹㅁ", 8, 6}, {"ㄹㅂ", 8, 7},
               {"ㄹㅅ", 8, 9}, {"ㄹㅌ", 8, 16}, {"ㄹㅍ", 8, 17}, {"ㄹㅎ", 8, 18},
               {"ㅁ", 0, 6},   {"ㅂ", 0, 7},   {"ㅂㅅ", 17, 9}, {"ㅅ", 0, 9},
               {"ㅆ", 0, 10},  {"ㅇ", 0, 11},  {"ㅈ", 0, 12},  {"ㅊ", 0, 14},
               {"ㅋ", 0, 15},  {"ㅌ", 0, 16},  {"ㅍ", 0, 17},  {"ㅎ", 0, 18}};
  korean_start(MPX_TIER_4);
  size_t wrong = 0u;
  for (unsigned l = 0u; l < 19u; ++l)
    for (unsigned v = 0u; v < 21u; ++v)
      for (unsigned t = 0u; t < 28u; ++t) {
        char keys[20], whole[4], moved[8];
        snprintf(keys, sizeof(keys), "%s%s%s", leads[l], vowels[v],
                 tails[t].keys);
        korean_keys(keys);
        put_syllable(whole, l, v, t);
        wrong += strcmp(app.query, whole) != 0;
        if (t > 0u) {
          korean_key(0x314Fu); /* ㅏ */
          put_syllable(moved, l, v, tails[t].stays);
          put_syllable(moved + 3, tails[t].goes, 0u, 0u);
          wrong += strcmp(app.query, moved) != 0;
          press(MPX_BTN_BACK); /* Its vowel, */
          press(MPX_BTN_BACK); /* its first letter, */
          put_syllable(whole, l, v, tails[t].stays);
          wrong += strcmp(app.query, whole) != 0;
          press(MPX_BTN_BACK); /* and the whole one before. */
        } else {
          for (size_t i = 0u; i < strlen(keys) / 3u; ++i) {
            wrong += app.query[0] == '\0';
            press(MPX_BTN_BACK);
          }
        }
        wrong += app.query[0] != '\0' || app.menu_open;
        app.query[0] = '\0';
      }
  EXPECT(wrong == 0u, "%zu of 11172 syllables go wrong", wrong);

  static const struct {
    const char *keys, *text;
  } words[] = {{"ㄱㅣㅅㅐㅇㅊㅜㅇ", "기생충"},
               {"ㄱㅗㅐㄴㅊㅏㄴㅎㅇㅏ", "괜찮아"},
               {"ㅇㅓㅂㅅㅇㅓ", "없어"},
               {"ㄱㅏㅂㅅㅇㅣ", "값이"},
               {"ㄷㅏㄹㄱㅣ", "달기"},
               {"ㅂㅜㅔㄹㄱ", "뷁"},
               {"ㅃㅏㅇㅈㅣㅂ", "빵집"},
               {"ㅇㅣㅆㅇㅓ", "있어"},
               {"ㅇㅏㅃㅏ", "아빠"},      /* No syllable ends in ㅃ. */
               {"ㅋㅋㅋ", "ㅋㅋㅋ"},      /* Not a word, but it can be typed. */
               {"ㅗㅏㄱㅏ", "ㅘ가"}};
  for (size_t i = 0u; i < sizeof(words) / sizeof(words[0]); ++i) {
    korean_start(tiers[i % TIERS]);
    korean_keys(words[i].keys);
    EXPECT(!strcmp(app.query, words[i].text), "'%s' types '%s', not '%s'",
           words[i].keys, words[i].text, app.query);
    render("a Korean word");
  }

  /* One key at a time out of the syllable being typed, then whole ones. */
  static const char *const less[] = {"안달", "안다", "안ㄷ", "안", ""};
  korean_start(MPX_TIER_2);
  korean_keys("ㅇㅏㄴㄷㅏㄹㄱ");
  EXPECT(!strcmp(app.query, "안닭"), "two syllables: %s", app.query);
  for (size_t i = 0u; i < 5u; ++i) {
    press(MPX_BTN_BACK);
    EXPECT(!strcmp(app.query, less[i]), "Back leaves '%s', not '%s'", less[i],
           app.query);
  }
  /* A space, another alphabet or a deletion before it finishes a syllable. */
  korean_keys("ㄱㅏ");
  press(MPX_BTN_PLAY_PAUSE);
  press(MPX_BTN_BACK);
  korean_keys("ㄴ");
  EXPECT(!strcmp(app.query, "가ㄴ"), "a finished one takes no more: %s",
         app.query);
  press(MPX_BTN_BACK);
  press(MPX_BTN_BACK);
  EXPECT(app.query[0] == '\0', "and goes whole");

  /* Only syllables are searched for, and what is listed stays meanwhile. */
  korean_keys("ㄱ");
  wait_ms(2000u);
  EXPECT(app.shelves_load == MPX_LOAD_IDLE && mpx_app_query_len(&app) == 0u,
         "a first letter alone asks for nothing");
  render("one letter");
  EXPECT(!says_start("No results"), "nor says that nothing was found");
  korean_keys("ㅣ");
  wait_ms(500u);
  EXPECT(app.shelves_load == MPX_LOAD_WANTED, "a syllable does");
  app.shelves_load = MPX_LOAD_READY;
  korean_keys("ㅗ"); /* 기ㅗ */
  wait_ms(500u);
  EXPECT(app.shelves_load == MPX_LOAD_READY && mpx_app_query_len(&app) == 3u,
         "a letter after it changes nothing yet");
  press(MPX_BTN_BACK);
  korean_keys("ㅅㅐ");
  wait_ms(500u);
  EXPECT(app.shelves_load == MPX_LOAD_WANTED && mpx_app_query_len(&app) == 6u,
         "the next syllable asks again");

  /* The limit cuts no syllable, and still lets the last one be finished. */
  korean_start(MPX_TIER_4);
  for (int i = 0; i < 60; ++i)
    korean_keys("ㄱㅏ");
  EXPECT(strlen(app.query) == 93u, "31 syllables: %zu", strlen(app.query));
  EXPECT(!strcmp(app.query + 90, "각"),
         "the last took an ending, which cannot move on: %s", app.query + 90);
  render("a full Korean field");
}

static void test_guide(void) {
  enum { NOW = 1798059000 }; /* On the half hour, plus ten minutes. */
  start_live(MPX_TIER_3);
  app.unix_origin_s = NOW - (int64_t)(app.now_ms / 1000u);
  MpxGuide *guide = &app.guide;
  guide->load = MPX_LOAD_READY;
  guide->channel_count = 2u;
  strcpy(guide->channels[0].title, "Open Ocean");
  strcpy(guide->channels[1].title, "Kitchen");
  (void)mpx_app_set_screen(&app, MPX_SCREEN_GUIDE);
  wait_ms(16u);
  render("guide before its listings");
  const uint32_t window = guide->window_s;
  EXPECT(window == NOW - NOW % 1800, "the guide starts at this half hour");
  guide->rows[0] = (MpxGuideRow){.channel = 1u, .window_s = window, .count = 2u};
  guide->rows[0].programs[0] = (MpxProgram){window, window + 3600u, "Reef", "", "", ""};
  guide->rows[0].programs[1] =
      (MpxProgram){window + 3600u, window + 7200u, "Tides", "", "", ""};
  render("guide");
  EXPECT(says("Reef") && says("Tides"), "programs on their channel");
  press(MPX_BTN_RIGHT);
  press(MPX_BTN_ACCEPT);
  EXPECT(app.request.kind == MPX_REQUEST_NONE &&
             strstr(app.message, "Tides starts at") != NULL,
         "a later program says when it starts: %s", app.message);
  press(MPX_BTN_LEFT);
  press(MPX_BTN_ACCEPT);
  EXPECT(app.request.kind == MPX_REQUEST_TUNE && app.request.index == 0u,
         "a program that is on tunes its channel");
  press(MPX_BTN_DOWN);
  EXPECT(guide->focus == 0u, "nothing else moves while it tunes");
  press(MPX_BTN_BACK);
  EXPECT(app.request.kind == MPX_REQUEST_NONE && app.screen == MPX_SCREEN_GUIDE,
         "back calls the tune off");
}

/* The cell that has focus, or an empty rectangle. */
static MpxRect lit_cell(void) {
  for (size_t i = 0u; i < list.cmd_count; ++i)
    if ((list.cmds[i].type == MPX_DRAW_ROUND_RECT_9SLICE ||
         list.cmds[i].type == MPX_DRAW_GRADIENT_QUAD) &&
        list.cmds[i].color == MPX_COLOR_ACCENT_RGBA8)
      return list.cmds[i].rect;
  return (MpxRect){0, 0, 0, 0};
}

/* Times without a program have focus like any other, and every press shows. */
static void test_guide_gaps(void) {
  enum { START = 1798057800, HALF_HOUR = 1800 };
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    app.unix_origin_s = START + 600 - (int64_t)(app.now_ms / 1000u);
    MpxGuide *guide = &app.guide;
    guide->load = MPX_LOAD_READY;
    guide->channel_count = 2u;
    strcpy(guide->channels[0].title, "Open Ocean");
    strcpy(guide->channels[1].title, "Kitchen");
    (void)mpx_app_set_screen(&app, MPX_SCREEN_GUIDE);
    render("guide before its listings");
    const uint32_t w = guide->window_s;
    guide->rows[0] = (MpxGuideRow){.channel = 1u, .window_s = w, .count = 3u};
    /* Two minutes between the first two, and half an hour before the last. */
    guide->rows[0].programs[0] = (MpxProgram){w, w + 1680u, "Reef", "", "", ""};
    guide->rows[0].programs[1] =
        (MpxProgram){w + HALF_HOUR, w + 2u * HALF_HOUR, "Tides", "", "", ""};
    guide->rows[0].programs[2] = (MpxProgram){
        w + 3u * HALF_HOUR, w + 4u * HALF_HOUR, "Kelp", "", "", ""};
    guide->rows[1] = (MpxGuideRow){.channel = 2u, .window_s = w};
    static const char *const names[] = {"Reef", "Tides", NULL, "Kelp", NULL, NULL};
    uint32_t seen[6];
    for (size_t i = 0u; i < 6u; ++i) {
      render("guide");
      const MpxProgram *on = mpx_guide_focused(&app);
      seen[i] = guide->cursor_s + guide->window_s;
      EXPECT(lit_cell().w > 8, "step %zu has focus, tier %u", i,
             (unsigned)tiers[t]);
      EXPECT(names[i] == NULL ? on == NULL
                              : on != NULL && !strcmp(on->title, names[i]),
             "step %zu is on %s, tier %u", i, names[i] ? names[i] : "a gap",
             (unsigned)tiers[t]);
      EXPECT(i == 0u || seen[i] != seen[i - 1u], "step %zu goes somewhere", i);
      press(MPX_BTN_RIGHT);
    }
    for (int i = 0; i < 12 && !app.menu_open; ++i) {
      render("guide");
      EXPECT(lit_cell().w > 8, "going back has focus, tier %u",
             (unsigned)tiers[t]);
      press(MPX_BTN_LEFT);
    }
    EXPECT(app.menu_open, "and leads to the menu");
  }
}

/* A line at the current time, and never through a program's name. */
static void test_guide_now_line(void) {
  enum { HALF_HOUR = 1800, START = 1798057800 };
  for (size_t t = 0u; t < TIERS; ++t)
    for (uint32_t minute = 1u; minute < 30u; ++minute) {
      start_live(tiers[t]);
      app.unix_origin_s =
          START + minute * 60u - (int64_t)(app.now_ms / 1000u);
      MpxGuide *guide = &app.guide;
      guide->load = MPX_LOAD_READY;
      guide->channel_count = 2u;
      strcpy(guide->channels[0].title, "Open Ocean");
      strcpy(guide->channels[1].title, "Kitchen");
      (void)mpx_app_set_screen(&app, MPX_SCREEN_GUIDE);
      render("guide before its window");
      guide->rows[0] = (MpxGuideRow){
          .channel = 1u, .window_s = guide->window_s, .count = 1u};
      guide->rows[0].programs[0] =
          (MpxProgram){guide->window_s, guide->window_s + 2u * HALF_HOUR,
                       "Midnight Patterns", "", "", ""};
      guide->rows[1] =
          (MpxGuideRow){.channel = 2u, .window_s = guide->window_s};
      render("guide line");
      EXPECT(says_start("Midnight") && says("No listings"), "both rows show");
      size_t lines = 0u;
      for (size_t i = 0u; i < list.cmd_count; ++i) {
        const MpxRect line = list.cmds[i].rect;
        if (list.cmds[i].type != MPX_DRAW_ROUND_RECT_9SLICE ||
            list.cmds[i].color != MPX_COLOR_LIVE_RGBA8)
          continue;
        ++lines;
        for (size_t j = 0u; j < list.cmd_count; ++j) {
          const MpxDrawCmd *text = &list.cmds[j];
          if (text->type != MPX_DRAW_GLYPH_RUN)
            continue;
          const uint8_t px = text->data.glyph_run.font_size_px;
          const int wide = mpx_measure_text_px(app.tier, run_text(text), px);
          const int middle = text->rect.y + text->rect.h / 2;
          EXPECT(line.x + line.w <= text->rect.x ||
                     line.x >= text->rect.x + wide ||
                     line.y >= middle + px / 3 ||
                     line.y + line.h <= middle - px / 3,
                 "the line runs through '%s' at minute %u, tier %u",
                 run_text(text), (unsigned)minute, (unsigned)tiers[t]);
          EXPECT(line.y >= middle + px / 3 || line.y + line.h <= middle - px / 3 ||
                     line.x + line.w > text->rect.x ||
                     line.x + line.w + 6 <= text->rect.x,
                 "the line touches '%s' at minute %u, tier %u", run_text(text),
                 (unsigned)minute, (unsigned)tiers[t]);
        }
      }
      EXPECT(lines >= 2u, "each row shows the time, tier %u",
             (unsigned)tiers[t]);
    }
}

/* ---- Player --------------------------------------------------------------- */

static void test_player(void) {
  start_demo(MPX_TIER_4);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  EXPECT(app.screen == MPX_SCREEN_DETAIL, "movie page");
  render("movie page");
  EXPECT(says("Resume"), "a started movie offers Resume");
  press(MPX_BTN_ACCEPT);
  EXPECT(app.screen == MPX_SCREEN_PLAYER && !app.player_paused &&
             !app.player_in_room && app.player_pos_ms == 2918400u,
         "resumes at 38%% of 128 minutes, got %" PRIu64, app.player_pos_ms);
  app.is_demo_mode = false; /* From here the clock is the player's. */

  press(MPX_BTN_R1);
  press(MPX_BTN_R1);
  press(MPX_BTN_L1);
  EXPECT(app.scrubbing && app.player_pos_ms == 2918400u && !app.player_seek,
         "skips add up before anything seeks");
  wait_ms(500u);
  EXPECT(!app.scrubbing && app.player_seek && app.player_pos_ms == 2968400u,
         "and then seek once, 30 + 30 - 10 seconds on");
  for (int i = 0; i < 300; ++i)
    press(MPX_BTN_R1);
  wait_ms(500u);
  EXPECT(app.player_pos_ms + 2000u == app.player_dur_ms,
         "never to the end or past it");

  press(MPX_BTN_ACCEPT);
  EXPECT(app.player_paused, "confirm pauses");
  wait_ms(20000u);
  EXPECT(app.hud == MPX_HUD_BAR, "paused controls stay");
  press(MPX_BTN_ACCEPT);
  wait_ms(6000u);
  EXPECT(app.hud == MPX_HUD_HIDDEN && !app.player_paused,
         "playing controls leave on their own");
  press(MPX_BTN_DOWN);
  EXPECT(app.hud == MPX_HUD_BAR, "any button brings them back");
  press(MPX_BTN_BACK);
  EXPECT(app.hud == MPX_HUD_HIDDEN && app.screen == MPX_SCREEN_PLAYER,
         "back hides them");
  press(MPX_BTN_BACK);
  EXPECT(app.screen == MPX_SCREEN_DETAIL, "back again returns to the page");
}

/* From the bar to a button of the player's controls, which says its name. */
static bool to_button(const char *name) {
  for (int i = 0; i < 3 && app.hud != MPX_HUD_BUTTONS; ++i)
    press(MPX_BTN_UP);
  for (int i = 0; i < 3; ++i)
    press(MPX_BTN_RIGHT);
  for (int i = 0; i < 3; ++i) {
    render("a button of the player");
    if (says(name))
      return true;
    press(MPX_BTN_LEFT);
  }
  return false;
}

/* The people button: who watches along, or alone a room of what plays. */
static void test_player_people(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_demo(tiers[t]);
    press(MPX_BTN_DOWN);
    press(MPX_BTN_ACCEPT);
    press(MPX_BTN_ACCEPT);
    app.is_demo_mode = false;
    app.home_load = MPX_LOAD_READY;
    strcpy(app.playing.rating_key, "101");
    const uint64_t at = app.player_pos_ms;
    EXPECT(app.screen == MPX_SCREEN_PLAYER && at > 0u, "a film plays alone");
    press(MPX_BTN_UP);
    render("controls");
    EXPECT(says("Settings"), "Up leads to settings, tier %u", (unsigned)tiers[t]);
    press(MPX_BTN_LEFT);
    render("controls");
    EXPECT(says("Watch Together"), "with people beside it");
    press(MPX_BTN_LEFT);
    press(MPX_BTN_LEFT);
    render("controls");
    EXPECT(says("Subtitles"), "and subtitles first");
    EXPECT(to_button("Watch Together"), "back to people");
    press(MPX_BTN_ACCEPT);
    EXPECT(app.screen == MPX_SCREEN_ROOM && app.in_room &&
               app.request.kind == MPX_REQUEST_ROOM,
           "which opens the lobby of the film");
    app.request.kind = MPX_REQUEST_NONE;
    app.room_linked = app.room_host = true;
    app.sync.paused = true;
    app.sync.position_ms = 0u;
    render("the lobby");
    EXPECT(says("Resume"), "Start goes on from there");
    press(MPX_BTN_ACCEPT);
    EXPECT(app.screen == MPX_SCREEN_PLAYER && app.player_in_room &&
               app.player_pos_ms == at && app.player_seek && !app.sync.paused,
           "at %" PRIu64 ", not %" PRIu64, at, app.player_pos_ms);

    static const char *const names[] = {"Robin", "Maya \xC2\xB7 Apple TV",
                                        "Bartholomew Featherstonehaugh-Cholmondeley"};
    app.seat_count = MPX_APP_ROOM_USERS;
    for (size_t i = 0u; i < MPX_APP_ROOM_USERS; ++i) {
      app.seats[i] = (MpxRoomSeat){.ready = i != 1u};
      app.seats[i].participant.is_present = i != 7u;
      mpx_copy_text(app.seats[i].display_name, sizeof(app.seats[i].display_name),
                    i < 3u ? names[i] : i == 7u ? "Absent" : "Someone");
    }
    app.local_seat_index = 0u;
    EXPECT(to_button("Room"), "in a room it is called that");
    press(MPX_BTN_ACCEPT);
    render("who watches along");
    EXPECT(says("7 viewers") && says("Robin") && says_part("(You)") && says("Maya") &&
               says("Buffering") && says("Ready") && !says("Absent"),
           "who is here, and how each keeps up, tier %u", (unsigned)tiers[t]);
    EXPECT(says("Invite Friends") && says("Leave Room"), "and what there is to do");
    press(MPX_BTN_ACCEPT);
    EXPECT(app.panel_depth == 2u && app.request.kind == MPX_REQUEST_FRIENDS,
           "the friends to invite");
    app.request.kind = MPX_REQUEST_NONE;
    press(MPX_BTN_BACK);
    app.room_host = false;
    render("a guest's");
    EXPECT(!says("Invite Friends") && says("Leave Room"),
           "Plex lets only the host invite");
    press(MPX_BTN_BACK);
    EXPECT(app.panel_depth == 0u && app.screen == MPX_SCREEN_PLAYER,
           "Back closes it, and the film plays on");
    press(MPX_BTN_ACCEPT);
    press(MPX_BTN_ACCEPT);
    EXPECT(!app.in_room && app.screen == MPX_SCREEN_DETAIL && app.panel_depth == 0u,
           "Leave Room goes back to the film's page");
    app.playing.kind = MPX_MEDIA_LIVE_TV;
    mpx_app_play(&app, &app.playing, 0u);
    press(MPX_BTN_UP);
    EXPECT(app.hud == MPX_HUD_BAR, "a channel has no such buttons");
  }
}

/* Nothing is left to stream where a title ends. */
static void test_seek_to_end(void) {
  start_demo(MPX_TIER_3);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  press(MPX_BTN_ACCEPT);
  EXPECT(app.screen == MPX_SCREEN_PLAYER && app.player_dur_ms > 60000u,
         "a film plays");
  app.is_demo_mode = false;
  mpx_page_player_scrub(&app, 1u, 1u);
  wait_ms(1000u);
  EXPECT(app.player_seek && app.player_pos_ms + 1000u <= app.player_dur_ms &&
             app.player_pos_ms + 5000u >= app.player_dur_ms,
         "the end of the bar is just before the end: %" PRIu64 " of %" PRIu64,
         app.player_pos_ms, app.player_dur_ms);
  /* Credits run to the end, so skipping them leads there too. */
  app.player_seek = false;
  app.player_pos_ms = app.player_dur_ms - 60000u;
  app.marker_count = 1u;
  app.markers[0] = (MpxMarker){.type = MPX_MARKER_CREDITS,
                               .start_ms = app.player_dur_ms - 61000u,
                               .end_ms = app.player_dur_ms};
  app.hud = MPX_HUD_HIDDEN;
  press(MPX_BTN_ACCEPT);
  EXPECT(app.player_seek && app.player_pos_ms + 1000u <= app.player_dur_ms,
         "Skip Credits stops there as well");
}

/* Skip Intro alone stands as far from the bottom as from the side, also on a
 * wide TV, where a page has the same margin on both sides. */
static void test_corner_gaps(void) {
  for (size_t t = 0u; t <= TIERS; ++t) {
    start_demo(t < TIERS ? tiers[t] : MPX_TIER_4);
    app.wide = t == TIERS;
    app.screen = MPX_SCREEN_PLAYER;
    app.hud = MPX_HUD_HIDDEN;
    app.marker_count = 1u;
    app.markers[0] = (MpxMarker){MPX_MARKER_INTRO, 0u, 1500000u};
    render("Skip Intro alone");
    const MpxRect vp = list.layout.viewport, safe = list.layout.safe_rect;
    EXPECT(vp.w == (app.wide ? MPX_WIDE_W : mpx_layout_for_tier(app.tier).viewport.w) &&
               safe.x == vp.w - safe.x - safe.w,
           "the page is as wide as the TV, with even margins");
    EXPECT(app.touch.count > 0u, "a button to press");
    const MpxRect r = app.touch.targets[app.touch.count - 1u].rect;
    const int side = vp.w - r.x - r.w, below = vp.h - r.y - r.h;
    EXPECT(r.w < vp.w && side - below >= -1 && side - below <= 1,
           "%d beside Skip Intro and %d under it", side, below);
  }
}

static void test_player_frame(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_demo(tiers[t]);
    app.screen = MPX_SCREEN_PLAYER;
    app.is_demo_mode = false;
    app.marker_count = 1u;
    app.markers[0] = (MpxMarker){MPX_MARKER_INTRO, 0u, 1500000u};
    render("player");
    const MpxRect vp = list.layout.viewport, safe = list.layout.safe_rect;
    const MpxDrawCmd *video = &list.cmds[0];
    EXPECT(video->type == MPX_DRAW_VIDEO_PLANE &&
               video->flags == MPX_DRAW_FLAG_FULL_BLEED &&
               video->rect.w == vp.w && video->rect.h == vp.h,
           "the picture fills the screen first");
    int32_t shade_end = 0;
    for (size_t i = 0u; i < list.cmd_count; ++i)
      if (list.cmds[i].type == MPX_DRAW_GRADIENT_QUAD &&
          list.cmds[i].flags == MPX_DRAW_FLAG_FULL_BLEED)
        shade_end = list.cmds[i].rect.y + list.cmds[i].rect.h;
    EXPECT(shade_end == vp.h, "the shade reaches the bottom edge");
    EXPECT(says("23:40") && says("-1:44:20"), "time so far and time left");
    const MpxDrawCmd *skip = find_text("Skip Intro");
    EXPECT(skip != NULL && skip->rect.x + skip->rect.w <= safe.x + safe.w,
           "Skip Intro inside an intro");
    press(MPX_BTN_ACCEPT);
    EXPECT(app.player_pos_ms == 1500000u && app.player_seek &&
               !app.player_paused,
           "confirm skips to the end of the intro");
    render("after the intro");
    EXPECT(!says("Skip Intro"), "and the button is gone");
    app.hud = MPX_HUD_HIDDEN;
    render("hidden controls");
    EXPECT(list.cmd_count == 1u, "nothing but the picture when hidden");

    /* A channel shows how near live it is, and has no settings. */
    app.player_kind = MPX_MEDIA_LIVE_TV;
    app.hud = MPX_HUD_BAR;
    render("live player");
    EXPECT(says("LIVE") && !says("25:00") && !says("Settings") && says("Skip"),
           "live offers only what live can do");
    press(MPX_BTN_MENU);
    EXPECT(app.panel_depth == 0u, "and no settings");
  }
}

/* Where a channel can go: seekRange.ts and LiveReach.swift have the rules. */
static void test_live_skip(void) {
  start_live(MPX_TIER_2);
  const MpxCatalogItem channel = {.type = MPX_ITEM_CHANNEL,
                                  .kind = MPX_MEDIA_LIVE_TV,
                                  .rating_key = "live",
                                  .title = "Open Ocean"};
  mpx_app_play(&app, &channel, 0u);
  app.player_waiting = false;
  /* 40 seconds in, 11 behind the broadcast, as near as it gets. */
  app.player_pos_ms = app.live_edge_ms = 40000u;
  app.live_behind_ms = 11000u;
  press(MPX_BTN_R1);
  EXPECT(!app.scrubbing, "a skip with nowhere to go does nothing");
  render("live");
  EXPECT(says("LIVE"), "as near live as it gets is live");
  press(MPX_BTN_L1);
  render("skipping back");
  EXPECT(says("0:21 behind live"), "the bar says where a skip leads");
  wait_ms(500u);
  EXPECT(app.player_seek && app.player_pos_ms == 30000u, "ten seconds back");
  app.live_behind_ms = 21000u;
  render("behind live");
  EXPECT(says("0:21 behind live") && !says("Live"), "and stays behind");
  press(MPX_BTN_R1);
  wait_ms(500u);
  EXPECT(app.player_pos_ms == 40000u,
         "forward ends as near live as it was, got %" PRIu64,
         app.player_pos_ms);
  app.live_oldest_ms = 35000u;
  press(MPX_BTN_L1);
  wait_ms(500u);
  EXPECT(app.player_pos_ms == 35000u, "back ends where the server's list does");
  press(MPX_BTN_L1);
  EXPECT(!app.scrubbing, "and then does nothing");
  press(MPX_BTN_PLAY_PAUSE);
  EXPECT(app.player_paused, "a channel can be paused");
  app.player_pos_ms = app.live_edge_ms = 40000u;
  app.live_behind_ms = 75000u;
  render("long paused");
  EXPECT(says("1:15 behind live"), "a minute behind is said in any case");
}

static void test_triggers(void) {
  start_demo(MPX_TIER_2);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  press(MPX_BTN_ACCEPT);
  app.is_demo_mode = false;
  app.player_waiting = false;
  const uint64_t from = app.player_pos_ms;
  MpxInputState held = {.buttons_pressed = MPX_BTN_R2,
                        .buttons_held = MPX_BTN_R2};
  uint64_t at[3];
  for (int s = 0; s < 3; ++s) {
    for (int i = 0; i < 60; ++i) {
      (void)mpx_app_tick(&app, &held, app.now_ms + 16u);
      held.buttons_pressed = 0u;
    }
    at[s] = app.scrub_ms;
  }
  EXPECT(app.scrubbing && !app.player_seek && app.player_pos_ms == from,
         "nothing seeks while a trigger is held");
  EXPECT(at[0] > from + 5000u && at[1] - at[0] > at[0] - from &&
             at[2] - at[1] > at[1] - at[0],
         "and it runs faster the longer it is held");
  wait_ms(500u);
  EXPECT(app.player_seek && app.player_pos_ms == at[2],
         "letting go plays from there");
  held.buttons_held = MPX_BTN_L2;
  for (int i = 0; i < 6000; ++i)
    (void)mpx_app_tick(&app, &held, app.now_ms + 16u);
  EXPECT(app.scrub_ms == 0u, "back stops at the start");
}

/* One pair of shoulders does both: a press skips, and holding it scrubs. */
static void test_held_shoulders(void) {
  static const MpxPad pads[] = {MPX_PAD_GAMECUBE, MPX_PAD_DREAMCAST,
                                MPX_PAD_WII, MPX_PAD_WII_CLASSIC};
  for (size_t i = 0u; i < 4u; ++i) {
    start_demo(MPX_TIER_4);
    press(MPX_BTN_DOWN);
    press(MPX_BTN_ACCEPT);
    press(MPX_BTN_ACCEPT);
    app.is_demo_mode = false;
    app.player_waiting = false;
    app.pad = pads[i];
    const uint64_t from = app.player_pos_ms;
    MpxInputState held = {.buttons_pressed = MPX_BTN_R1,
                          .buttons_held = MPX_BTN_R1};
    (void)mpx_app_tick(&app, &held, app.now_ms + 16u);
    const uint64_t skipped = app.scrub_ms;
    EXPECT(app.scrubbing && skipped > from, "a press skips at once");
    held.buttons_pressed = 0u;
    for (int f = 0; f < 12; ++f)
      (void)mpx_app_tick(&app, &held, app.now_ms + 16u);
    EXPECT(app.scrub_ms == skipped, "a short press is one skip");
    for (int f = 0; f < 60; ++f)
      (void)mpx_app_tick(&app, &held, app.now_ms + 16u);
    EXPECT((app.scrub_ms > skipped + 5000u) == (pads[i] != MPX_PAD_WII_CLASSIC),
           "holding it scrubs, unless the pad has triggers for that");
  }
}

/* The Remote has no play button to name. */
static void test_remote_hints(void) {
  start_demo(MPX_TIER_4);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  app.pad = MPX_PAD_WII;
  render("remote");
  EXPECT(says("A") && says("B") && !says("+"), "upright: A and B");
  app.pad = MPX_PAD_WII_SIDEWAYS;
  render("sideways");
  EXPECT(says("2") && says("1"), "sideways: 2 and 1");
}

/* Held directions hurry through a long list, and stop at its edge. */
static void test_held_pace(void) {
  start_live(MPX_TIER_2);
  (void)mpx_app_set_screen(&app, MPX_SCREEN_LIBRARY);
  press(MPX_BTN_R1); /* From the tabs to the Library grid. */
  app.row = 2u;
  app.grid.list.total = 2000u;
  app.grid.list.load = MPX_LOAD_READY;
  MpxInputState held = {.buttons_pressed = MPX_BTN_DOWN,
                        .buttons_held = MPX_BTN_DOWN};
  uint32_t row[6];
  for (int s = 0; s < 6; ++s) {
    for (int i = 0; i < 60; ++i) {
      (void)mpx_app_tick(&app, &held, app.now_ms + 16u);
      held.buttons_pressed = 0u;
    }
    row[s] = app.grid.list.focus / (uint32_t)MPX_FRAME_GRID_COLUMNS;
  }
  EXPECT(row[0] <= 7u && row[5] - row[4] >= 20u,
         "slow at first (%u rows), then quick (%u rows a second)", row[0],
         row[5] - row[4]);
  held = (MpxInputState){.buttons_pressed = MPX_BTN_LEFT,
                         .buttons_held = MPX_BTN_LEFT};
  app.grid.list.focus += 3u;
  for (int i = 0; i < 120; ++i) {
    (void)mpx_app_tick(&app, &held, app.now_ms + 16u);
    held.buttons_pressed = 0u;
  }
  EXPECT(!app.menu_open &&
             app.grid.list.focus % (uint32_t)MPX_FRAME_GRID_COLUMNS == 0u,
         "holding Left stops at the first column");
  press(MPX_BTN_LEFT);
  EXPECT(app.menu_open, "and a new press opens the menu");
}

static void test_next_episode(void) {
  start_demo(MPX_TIER_2);
  app.is_demo_mode = false;
  MpxCatalogItem season[3];
  for (uint32_t i = 0u; i < 3u; ++i) {
    char key[8];
    snprintf(key, sizeof(key), "70%u", i + 1u);
    season[i] = title(MPX_ITEM_EPISODE, key, i == 1u ? "Low Water" : "Other");
    season[i].season = 1u;
    season[i].episode = i + 1u;
    strcpy(season[i].parent_key, "70");
  }
  mpx_app_play(&app, &season[0], 0u);
  EXPECT(!strcmp(app.episodes.list.path, "/library/metadata/70/children") &&
             app.episodes.list.load == MPX_LOAD_WANTED,
         "the season is the player's episode row");
  fill(&app.episodes, "Episodes", app.episodes.list.path, season, 3u);
  app.marker_count = 1u;
  app.markers[0] = (MpxMarker){MPX_MARKER_CREDITS, 5400000u, 6000000u};
  app.player_pos_ms = 5500000u;
  render("credits");
  EXPECT(says("Up Next: Low Water"), "credits offer the next episode");
  press(MPX_BTN_ACCEPT);
  EXPECT(app.screen == MPX_SCREEN_PLAYER && app.player_pos_ms == 0u &&
             !strcmp(app.playing.rating_key, "702"),
         "and play it from the start");
  press(MPX_BTN_BACK);
  press(MPX_BTN_BACK);
  EXPECT(app.screen == MPX_SCREEN_HOME,
         "back leaves the player, not the first episode");

  /* One that cannot be opened here is passed over. */
  season[1].type = MPX_ITEM_UNKNOWN;
  mpx_app_play(&app, &season[0], 0u);
  fill(&app.episodes, "Episodes", app.episodes.list.path, season, 3u);
  app.marker_count = 1u;
  app.markers[0] = (MpxMarker){MPX_MARKER_CREDITS, 5400000u, 6000000u};
  app.player_pos_ms = 5500000u;
  press(MPX_BTN_ACCEPT);
  EXPECT(!strcmp(app.playing.rating_key, "703"), "the next one plays, not %s",
         app.playing.rating_key);
}

/* Five seconds before the end the next episode counts down. Its card has focus
 * while no control does, and calling it off lasts for this episode. */
static void test_up_next(void) {
  for (size_t t = 0u; t < TIERS; ++t)
    for (int how = 0; how < 4; ++how) {
      start_demo(tiers[t]);
      app.is_demo_mode = false;
      MpxCatalogItem season[2];
      for (uint32_t i = 0u; i < 2u; ++i) {
        season[i] = title(MPX_ITEM_EPISODE, i == 0u ? "701" : "702",
                          i == 0u ? "Other" : "Low Water");
        season[i].season = 1u;
        season[i].episode = i + 1u;
        strcpy(season[i].parent_key, "70");
      }
      mpx_app_play(&app, &season[0], 0u);
      fill(&app.episodes, "Episodes", app.episodes.list.path, season, 2u);
      app.hud = MPX_HUD_HIDDEN;
      app.player_waiting = false;
      app.player_pos_ms = 5994000u;
      render("six seconds left");
      EXPECT(!says("Play Now"), "not yet");
      app.player_pos_ms = 5996400u;
      app.settings.play_one = how == 3;
      wait_ms(16u);
      render("four seconds left");
      EXPECT(says("Up Next in 4 s") == (how != 3) &&
                 says("S1 \xC2\xB7 E2 \xC2\xB7 Low Water") == (how != 3) &&
                 says("Cancel") == (how != 3),
             "counts down, unless Auto Play is off, tier %u",
             (unsigned)tiers[t]);
      if (how == 0) {
        press(MPX_BTN_ACCEPT);
        EXPECT(!strcmp(app.playing.rating_key, "702") && app.player_pos_ms == 0u,
               "Play Now");
        continue;
      }
      if (how == 1) {
        press(MPX_BTN_RIGHT);
        EXPECT(!app.scrubbing && app.hud == MPX_HUD_HIDDEN,
               "Right goes to Cancel, not ahead");
        press(MPX_BTN_ACCEPT);
      } else if (how == 2) {
        press(MPX_BTN_BACK);
      }
      render("called off");
      EXPECT(app.screen == MPX_SCREEN_PLAYER && !says("Cancel"),
             "calling it off keeps the credits");
      mpx_app_finish_player(&app);
      EXPECT(app.screen == MPX_SCREEN_HOME, "and nothing follows them");
    }
}

/* Down shows the chapters from the one that plays, however many there are. */
static void test_chapters(void) {
  enum { COUNT = 60 };
  for (size_t t = 0u; t < TIERS; ++t) {
    start_demo(tiers[t]);
    app.is_demo_mode = false;
    MpxCatalogItem item = title(MPX_ITEM_MOVIE, "1", "Tideline");
    mpx_app_play(&app, &item, 0u);
    app.player_waiting = false;
    render("a film without chapters");
    EXPECT(!says("Chapters"), "says nothing of chapters");
    press(MPX_BTN_DOWN);
    EXPECT(app.hud == MPX_HUD_BAR, "Down has nowhere to go");
    app.chapter_count = COUNT;
    for (uint32_t i = 0u; i < COUNT; ++i) {
      app.chapters[i].start_ms = i * 100000u;
      snprintf(app.chapters[i].title, sizeof(app.chapters[i].title), "Part %u",
               (unsigned)i + 1u);
    }
    app.player_pos_ms = 3050000u;
    render("a film with chapters");
    EXPECT(says("Chapters"), "the hint line says where Down leads");
    press(MPX_BTN_DOWN);
    render("chapters");
    EXPECT(app.hud == MPX_HUD_CHAPTERS && app.chapter_row.list.focus == 30u,
           "opens on the one that plays, not %u",
           (unsigned)app.chapter_row.list.focus);
    for (uint32_t i = 31u; i < COUNT + 2u; ++i) {
      press(MPX_BTN_RIGHT);
      wait_ms(500u);
      render("further chapters");
      const uint32_t at = app.chapter_row.list.focus;
      char name[40];
      snprintf(name, sizeof(name), "Part %u", (unsigned)at + 1u);
      if (tiers[t] != MPX_TIER_2) {
        char clock[16];
        (void)mpx_format_clock(at * UINT64_C(100000), clock, sizeof(clock));
        snprintf(name, sizeof(name), "%s \xC2\xB7 Part %u", clock,
                 (unsigned)at + 1u);
      }
      EXPECT(says(name), "'%s' is there, tier %u", name, (unsigned)tiers[t]);
    }
    EXPECT(app.chapter_row.list.focus == COUNT - 1u, "to the last");
    press(MPX_BTN_LEFT);
    press(MPX_BTN_ACCEPT);
    EXPECT(app.hud == MPX_HUD_BAR && app.player_seek &&
               app.player_pos_ms == (COUNT - 2u) * 100000u,
           "confirm plays from there: %u", (unsigned)app.player_pos_ms);
    press(MPX_BTN_DOWN);
    press(MPX_BTN_BACK);
    EXPECT(app.hud == MPX_HUD_BAR && app.screen == MPX_SCREEN_PLAYER,
           "Back closes them");
  }
}

/* Playback that broke off waits for the viewer, at its place. */
static void test_playback_failed(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_demo(tiers[t]);
    app.is_demo_mode = false;
    MpxCatalogItem item = title(MPX_ITEM_MOVIE, "1", "Tideline");
    mpx_app_play(&app, &item, 90000u);
    for (int why = MPX_FAILURE_LINK; why <= MPX_FAILURE_PICTURE; ++why) {
      mpx_app_fail_player(&app, (MpxPlayerFailure)why);
      render("playback stopped");
      EXPECT(app.screen == MPX_SCREEN_PLAYER && says("Try Again") &&
                 says("Lower Quality") &&
                 says_start(why == MPX_FAILURE_PICTURE
                                ? "This console cannot play "
                                : "Playback stopped because "),
             "says so and what can be done, tier %u", (unsigned)tiers[t]);
    }
    EXPECT(!says_part("itself"), "nor does it promise more");
    app.player_goes_on = true;
    render("going on by itself");
    EXPECT(says_part("itself"), "unless the console tries again");
    press(MPX_BTN_PLAY_PAUSE);
    press(MPX_BTN_R1);
    EXPECT(app.player_failed != MPX_FAILURE_NONE && !app.scrubbing,
           "nothing else does anything");
    press(MPX_BTN_ACCEPT);
    EXPECT(app.player_failed == MPX_FAILURE_NONE && app.quality == 0u &&
               app.player_pos_ms == 90000u && app.player_waiting,
           "Retry starts again from its place");
    const size_t most = app.quality_count;
    for (size_t i = 1u; i < most; ++i) {
      mpx_app_fail_player(&app, MPX_FAILURE_SERVER);
      press(MPX_BTN_RIGHT);
      press(MPX_BTN_ACCEPT);
      EXPECT(app.quality == i, "Lower Quality is one step down");
    }
    mpx_app_fail_player(&app, MPX_FAILURE_SERVER);
    render("at the lowest quality");
    EXPECT(!says("Lower Quality") && says("Try Again"), "none lower is left");
    press(MPX_BTN_BACK);
    EXPECT(app.screen == MPX_SCREEN_HOME &&
               app.player_failed == MPX_FAILURE_NONE,
           "Back leaves");
  }
}

/* A channel is tuned again. Its old session is not opened a second time. */
static void test_channel_failed(void) {
  const MpxCatalogItem channel = {.type = MPX_ITEM_CHANNEL,
                                  .kind = MPX_MEDIA_LIVE_TV,
                                  .rating_key = "live",
                                  .title = "Open Ocean"};
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    mpx_app_play(&app, &channel, 0u);
    app.live_channel = 4u;
    mpx_app_fail_player(&app, MPX_FAILURE_SERVER);
    render("a channel stopped");
    EXPECT(app.screen == MPX_SCREEN_PLAYER && says("Try Again") &&
               !says("Lower Quality") && !says("Back to Room") &&
               says_start("Playback stopped because "),
           "it can be tuned again, tier %u", (unsigned)tiers[t]);
    press(MPX_BTN_RIGHT);
    press(MPX_BTN_ACCEPT);
    EXPECT(app.request.kind == MPX_REQUEST_TUNE && app.request.index == 3u &&
               app.player_failed != MPX_FAILURE_NONE,
           "Retry tunes the same channel");
    render("tuning again");
    EXPECT(!says("Try Again") && says("Back"), "meanwhile it waits");
    press(MPX_BTN_BACK);
    render("called off");
    EXPECT(app.request.kind == MPX_REQUEST_NONE && says("Try Again"),
           "Back calls that off");
    press(MPX_BTN_BACK);
    EXPECT(app.screen == MPX_SCREEN_HOME, "and then leaves");
  }
}

/* A page's own options leave out what it has buttons for. */
static void test_page_options(void) {
  start_live(MPX_TIER_2);
  MpxCatalogItem item = title(MPX_ITEM_MOVIE, "101", "Tideline");
  strcpy(item.summary, "The sea comes in.");
  item.view_offset_ms = 60000u;
  fill(&app.home[0], "Row", "/r", &item, 1u);
  app.home_count = 1u;
  press(MPX_BTN_MENU);
  while (!mpx_panel_focused(&app, "Details"))
    press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  EXPECT(app.screen == MPX_SCREEN_DETAIL && app.panel_depth == 0u &&
             !strcmp(app.item.rating_key, "101"),
         "Details opens the title's page");
  press(MPX_BTN_MENU);
  render("options of the page");
  EXPECT(says("Start Over") && says("Read Summary") && says("Get Info") &&
             says("Mark Unwatched") && !says("Details") &&
             !says("Watch Together") && !says("Mark Watched"),
         "only what has no button");
  while (!mpx_panel_focused(&app, "Get Info"))
    press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  EXPECT(app.request.kind == MPX_REQUEST_INFO &&
             !strcmp(app.request.key, "101"),
         "Get Info asks the server");
  app.request.kind = MPX_REQUEST_NONE;
  render("no files");
  EXPECT(says("Get Info"), "a panel of its own");
  for (size_t i = 0u; i < 40u; ++i) {
    snprintf(app.info[i].label, sizeof(app.info[i].label), "Fact %zu", i);
    strcpy(app.info[i].value, "Value");
  }
  app.info_count = 40u;
  render("a long list");
  EXPECT(says("Fact 0") && !says("Fact 39"), "starts at the top");
  for (int i = 0; i < 40; ++i) {
    press(MPX_BTN_DOWN);
    render("further down");
  }
  EXPECT(says("Fact 39") && !says("Fact 0"), "Down reaches the end, and stops");
  press(MPX_BTN_BACK);
  EXPECT(mpx_panel_top(&app) == MPX_PANEL_ITEM, "Back returns to the options");
}

static void choose_row(const char *label) {
  for (int i = 0; i < 30 && !mpx_panel_focused(&app, label); ++i)
    press(MPX_BTN_DOWN);
  EXPECT(mpx_panel_focused(&app, label), "'%s' is there", label);
  press(MPX_BTN_ACCEPT);
}

static void test_playlists(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    MpxCatalogItem item = title(MPX_ITEM_MOVIE, "101", "Tideline");
    fill(&app.home[0], "Row", "/r", &item, 1u);
    app.home_count = 1u;
    press(MPX_BTN_MENU);
    choose_row("Add to Playlist");
    EXPECT(app.request.kind == MPX_REQUEST_PLAYLISTS, "asks for the playlists");
    app.request.kind = MPX_REQUEST_NONE;
    strcpy(app.people[0].name, "Friday Night");
    strcpy(app.people[0].note, "2 items");
    app.people_count = 1u;
    render("playlists");
    EXPECT(says("New Playlist") && says("Friday Night") && says("2 items"),
           "lists them under a new one");
    choose_row("Friday Night");
    EXPECT(app.request.kind == MPX_REQUEST_PLAYLIST_ADD &&
               app.request.index == 0u,
           "adds the title to it");
    app.request.kind = MPX_REQUEST_NONE;
    app.panel[app.panel_depth - 1u].focus = 0u;
    choose_row("New Playlist");
    render("a name to type");
    EXPECT(says("Name") && says("Create"), "asks for a name");
    /* a, b, space, c, down to Create. */
    press(MPX_BTN_ACCEPT);
    press(MPX_BTN_RIGHT);
    press(MPX_BTN_ACCEPT);
    press(MPX_BTN_PLAY_PAUSE);
    press(MPX_BTN_RIGHT);
    press(MPX_BTN_ACCEPT);
    EXPECT(!strcmp(app.panel_name, "Ab C"), "words begin with a capital: '%s'",
           app.panel_name);
    press(MPX_BTN_LEFT);
    press(MPX_BTN_LEFT);
    press(MPX_BTN_LEFT);
    EXPECT(!app.menu_open && mpx_panel_top(&app) == MPX_PANEL_NAME,
           "Left stops at the edge");
    press(MPX_BTN_BACK);
    EXPECT(!strcmp(app.panel_name, "Ab "), "Back deletes");
    for (int i = 0; i < 10; ++i)
      press(MPX_BTN_DOWN);
    render("on Create");
    press(MPX_BTN_ACCEPT);
    EXPECT(app.request.kind == MPX_REQUEST_PLAYLIST_CREATE &&
               !strcmp(app.panel_name, "Ab"),
           "Create asks the server for '%s'", app.panel_name);
    app.request.kind = MPX_REQUEST_NONE;
    press(MPX_BTN_BACK);
    press(MPX_BTN_BACK);
    press(MPX_BTN_ACCEPT);
    EXPECT(app.request.kind == MPX_REQUEST_NONE && app.message[0] != '\0',
           "not without a name");
    press(MPX_BTN_BACK);
    EXPECT(mpx_panel_top(&app) == MPX_PANEL_PLAYLISTS, "then Back leaves");
  }
}

static void test_filters(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    mpx_nav_open_library(&app, 0u);
    mpx_nav_set_tab(&app, MPX_TAB_LIBRARY);
    app.row = 1u;
    app.col = 0u;
    press(MPX_BTN_ACCEPT);
    render("filters of an old server");
    EXPECT(says("All") && says("Unwatched") && !says("Any"),
           "Unwatched is always there");
    app.filters[1] = (MpxFilter){.name = "year", .title = "Year", .path = "/y"};
    app.filters[2] =
        (MpxFilter){.name = "contentRating", .title = "Content Rating", .path = "/r"};
    app.filter_count = 3u;
    choose_row("Unwatched");
    EXPECT(strstr(app.grid.list.path, "&unwatched=1") != NULL &&
               mpx_panel_top(&app) == MPX_PANEL_FILTER,
           "a flag filters at once, and the panel stays: %s", app.grid.list.path);
    choose_row("Year");
    EXPECT(app.request.kind == MPX_REQUEST_VALUES && app.request.index == 0u,
           "asks for the years");
    /* A thousand of them, a part at a time. */
    app.value_total = 1000u;
    for (int step = 0; step < 70; ++step) {
      if (app.request.kind == MPX_REQUEST_VALUES) {
        app.value_first = app.request.index;
        app.value_count = MPX_APP_VALUES;
        for (uint32_t i = 0u; i < MPX_APP_VALUES; ++i) {
          snprintf(app.values[i].key, sizeof(app.values[i].key), "%u",
                   (unsigned)(3000u - app.value_first - i));
          snprintf(app.values[i].title, sizeof(app.values[i].title), "%u",
                   (unsigned)(3000u - app.value_first - i));
        }
        app.request.kind = MPX_REQUEST_NONE;
      }
      press(MPX_BTN_DOWN);
      render("years");
    }
    EXPECT(app.request.kind == MPX_REQUEST_NONE && says("2930"),
           "the seventieth is on screen");
    press(MPX_BTN_ACCEPT);
    render("filters");
    EXPECT(strstr(app.grid.list.path, "&unwatched=1&year=2930") != NULL &&
               mpx_panel_top(&app) == MPX_PANEL_FILTER && says("2930") &&
               says("Any"),
           "and narrows the library further: %s", app.grid.list.path);
    press(MPX_BTN_BACK);
    render("a filtered library");
    EXPECT(says("Unwatched + 1") && app.letters_load == MPX_LOAD_IDLE,
           "which the chip says, without letters to jump to");
    app.grid.list.load = MPX_LOAD_READY;
    render("nothing matches");
    EXPECT(says("Nothing here"), "or that nothing is left");
    press(MPX_BTN_ACCEPT);
    app.panel[0].focus = 0u;
    choose_row("All");
    EXPECT(!mpx_app_filtered(&app) && app.panel_depth == 0u &&
               strstr(app.grid.list.path, "year") == NULL,
           "All lets go of every one: %s", app.grid.list.path);
  }
}

static void test_delete_playlist(void) {
  start_live(MPX_TIER_2);
  mpx_nav_open_list(&app, "/playlists", "Playlists", MPX_ITEM_PLAYLIST);
  MpxList *grid = &app.grid.list;
  for (uint32_t i = 0u; i < 3u; ++i) {
    const char *keys[] = {"801", "802", "803"};
    const MpxCatalogItem item = title(MPX_ITEM_PLAYLIST, keys[i], keys[i]);
    mpx_list_put(grid, app.grid.items, i, &item);
  }
  grid->total = 3u;
  grid->load = MPX_LOAD_READY;
  press(MPX_BTN_RIGHT);
  press(MPX_BTN_MENU);
  choose_row("Delete Playlist");
  render("sure?");
  EXPECT(says("Press again to delete") && app.request.kind == MPX_REQUEST_NONE,
         "asks first");
  press(MPX_BTN_UP);
  render("not sure");
  EXPECT(says("Delete Playlist"), "moving away takes it back");
  choose_row("Delete Playlist");
  press(MPX_BTN_ACCEPT);
  EXPECT(app.request.kind == MPX_REQUEST_PLAYLIST_DELETE &&
             !strcmp(app.panel_item.rating_key, "802"),
         "the second press deletes");
  mpx_app_drop_playlist(&app, "802");
  EXPECT(grid->total == 2u && grid->focus == 1u &&
             !strcmp(mpx_app_focused_item(&app)->rating_key, "803"),
         "the next one takes its place");
}

/* The last of a long cast runs off the screen as a circle. */
static void test_cut_circle(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    MpxCatalogItem people[12];
    for (size_t i = 0u; i < 12u; ++i)
      people[i] = title(MPX_ITEM_PERSON, "actor=1", "Ana Reyes");
    fill(&app.home[0], "Cast", "", people, 12u);
    app.home[0].list.shape = MPX_SHAPE_AVATAR;
    app.home_count = 1u;
    render("a long cast");
    size_t cut = 0u;
    for (size_t i = 0u; i < list.cmd_count; ++i) {
      const MpxDrawCmd *cmd = &list.cmds[i];
      if ((cmd->flags & MPX_DRAW_FLAG_OVERHANG) == 0u)
        continue;
      ++cut;
      EXPECT(cmd->rect.w == cmd->rect.h &&
                 cmd->data.round_rect.radius_px == cmd->rect.w / 2 &&
                 cmd->rect.x + cmd->rect.w > list.layout.viewport.w,
             "whole, and past the edge");
    }
    EXPECT(cut == (tiers[t] == MPX_TIER_4 ? 0u : 1u), "%zu cut circles, tier %u",
           cut, (unsigned)tiers[t]);
  }
}

static void test_player_settings(void) {
  start_demo(MPX_TIER_2);
  app.screen = MPX_SCREEN_PLAYER;
  app.is_demo_mode = false;
  app.detail.stream_count = 3u;
  app.detail.streams[0] =
      (MpxStream){.type = MPX_STREAM_AUDIO, .id = 1u, .selected = true, .label = "English (AAC Stereo)"};
  app.detail.streams[1] =
      (MpxStream){.type = MPX_STREAM_SUBTITLE, .id = 2u, .selected = false, .label = "English (SRT)"};
  app.detail.streams[2] =
      (MpxStream){.type = MPX_STREAM_SUBTITLE, .id = 3u, .selected = false, .label = "Spanish (SRT)"};
  press(MPX_BTN_MENU);
  render("player settings");
  EXPECT(says("Quality") && says("Subtitles") && !says("Audio"),
         "one audio track is no choice");
  EXPECT(says("720p \xC2\xB7 4 Mbps") || says("1080p \xC2\xB7 12 Mbps"),
         "it names the size and rate");
  static const MpxQuality small[] = {{1500u, 480u, 360u}, {500u, 320u, 240u}};
  const MpxApp usual = app;
  mpx_app_set_qualities(&app, small, 1u);
  render("one quality");
  EXPECT(!says("Quality") && says("Subtitles"), "one quality is no choice");
  mpx_app_set_qualities(&app, small, 2u);
  render("a small console");
  EXPECT(says("480x360 \xC2\xB7 1.5 Mbps"), "a small picture in full");
  app = usual;
  press(MPX_BTN_ACCEPT);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  EXPECT(app.quality == 1u && app.player_reopen && app.panel_depth == 0u,
         "a quality reopens the stream and closes the panel");
  press(MPX_BTN_MENU);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  EXPECT(app.request.kind == MPX_REQUEST_STREAM && app.request.on &&
             app.request.index == 2u && app.panel_depth == 0u,
         "so does a subtitle, which is saved on the server first");
  app.request.kind = MPX_REQUEST_NONE;
  press(MPX_BTN_MENU);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  press(MPX_BTN_ACCEPT);
  EXPECT(app.request.kind == MPX_REQUEST_NONE && app.panel_depth == 0u,
         "the one in use only closes it");
  press(MPX_BTN_MENU);
  press(MPX_BTN_ACCEPT);
  press(MPX_BTN_BACK);
  press(MPX_BTN_BACK);
  EXPECT(app.panel_depth == 0u && app.screen == MPX_SCREEN_PLAYER,
         "back closes one level at a time and never the player");
}

/* ---- Watch Together -------------------------------------------------------- */

static void open_lobby(MpxTier tier) {
  start_demo(tier);
  app.is_demo_mode = false;
  strcpy(app.home[1].items[0].rating_key, "42");
  press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  press(MPX_BTN_RIGHT);
  press(MPX_BTN_ACCEPT); /* Watch Together */
}

static void link_room(bool host) {
  app.request.kind = MPX_REQUEST_NONE;
  app.room_linked = true;
  app.room_host = host;
  app.sync.paused = true;
  app.sync.position_ms = 0u;
  static const char *const names[] = {"You", "Maya", "Kai"};
  app.seat_count = 3u;
  for (size_t i = 0u; i < 3u; ++i) {
    app.seats[i] = (MpxRoomSeat){.ready = i == 0u};
    app.seats[i].participant.is_present = i < 2u;
    strcpy(app.seats[i].display_name, names[i]);
  }
}

static void test_lobby(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    open_lobby(tiers[t]);
    EXPECT(app.screen == MPX_SCREEN_ROOM && app.in_room &&
               app.request.kind == MPX_REQUEST_ROOM &&
               !strcmp(app.playing.rating_key, "42"),
           "Watch Together opens the lobby and asks for a room");
    app.seat_count = 0u;
    render("lobby opening");
    EXPECT(!says("Start") && says("Leave"),
           "nothing to start before there is a room");
    link_room(true);
    render("host lobby");
    EXPECT(says("Start") && says("Invite") && says("Preparing") &&
               says_start("Kai has not joined yet."),
           "a host starts and invites, and reads who has not come");
    app.seat_count = 1u;
    render("lobby alone");
    EXPECT(says("Start") && says_start("Nobody else is invited yet."),
           "one can start alone");
    app.seat_count = 3u;
    app.seats[1].participant.is_present = false;
    render("lobby with two missing");
    EXPECT(says_start("Maya and Kai have not joined yet."), "both are named");
    link_room(false);
    render("guest lobby");
    EXPECT(says("Start") && !says("Invite") && says("Invited") &&
               says_start("Kai has not joined yet."),
           "a guest starts too, but only the host invites");
    app.seats[2].participant.is_present = true;
    render("full lobby");
    EXPECT(says("Everyone is here. Start when you like.") && says("Preparing"),
           "nobody is waited for");
    app.seats[2].participant.is_present = false;
    press(MPX_BTN_ACCEPT);
    EXPECT(app.screen == MPX_SCREEN_PLAYER && app.player_in_room &&
               !app.sync.paused && app.sync.authority == MPX_AUTH_CLAIMED,
           "a guest's Start starts the room, though Maya is not ready");
    render("room player");
    EXPECT(says("Waiting for Maya"), "the chip names who is behind");
    app.seats[1].ready = true;
    render("synced room player");
    EXPECT(says("In sync") && says("2"), "and counts who is watching");
    app.seats[app.local_seat_index].ready = false;
    render("a picture that stands still");
    EXPECT(says("Syncing"),
           "which is not in sync while the own picture stands still");
    app.seats[1].ready = false;
    render("nobody has a picture");
    EXPECT(says("Syncing"), "and waits for nobody else");
    app.seats[0].ready = app.seats[1].ready = true;
    press(MPX_BTN_ACCEPT);
    EXPECT(app.sync.paused && app.player_paused, "pausing pauses the room");
    app.hud = MPX_HUD_BAR;
    press(MPX_BTN_BACK);
    EXPECT(app.screen == MPX_SCREEN_ROOM && app.in_room && app.room_away,
           "back goes to the lobby and stays in the room");
    press(MPX_BTN_BACK);
    EXPECT(app.screen == MPX_SCREEN_DETAIL && !app.in_room &&
               !app.player_in_room && app.last_drift_ms == 0,
           "back again leaves it, to the page it came from");
  }
}

static MpxSyncOutcome remote(uint64_t id, uint64_t at_ms, bool paused) {
  const MpxSyncEvent evt = {.kind = MPX_SYNC_EVT_REMOTE_STATE,
                            .now_ms = app.now_ms,
                            .command_id = id,
                            .position_ms = at_ms,
                            .paused = paused};
  return mpx_app_apply_remote_sync(&app, &evt);
}

static void test_room_follows_start(void) {
  open_lobby(MPX_TIER_2);
  link_room(false);
  const uint64_t first = app.sync.command_id + 1u;
  EXPECT(remote(first, 0u, true).accepted && app.screen == MPX_SCREEN_ROOM,
         "a paused room stays in the lobby");
  EXPECT(remote(first + 1u, 30000u, false).accepted &&
             app.screen == MPX_SCREEN_PLAYER && app.player_pos_ms >= 30000u,
         "when someone starts, everyone goes to the player there");
  mpx_app_stop_player(&app);
  EXPECT(app.screen == MPX_SCREEN_ROOM && app.room_away, "stepped back");
  (void)remote(first + 2u, 60000u, false);
  EXPECT(app.screen == MPX_SCREEN_ROOM, "a playing room does not pull them in");
  (void)remote(first + 3u, 60000u, true);
  (void)remote(first + 4u, 60000u, false);
  EXPECT(app.screen == MPX_SCREEN_PLAYER, "starting again does");

  mpx_app_stop_player(&app);
  (void)remote(first + 5u, 0u, true);
  (void)remote(first + 6u, app.player_dur_ms + 5000u, false);
  EXPECT(app.screen == MPX_SCREEN_ROOM,
         "a room whose clock ran past the end has nothing to open");
}

/* The room plays an episode, with one after it. */
static void watch_episode(MpxTier tier) {
  open_lobby(tier);
  link_room(true);
  app.playing.type = MPX_ITEM_EPISODE;
  app.next.load = MPX_LOAD_READY;
  app.next.item = app.playing;
  app.next.item.season = 2u;
  app.next.item.episode = 5u;
  strcpy(app.next.item.rating_key, "43");
  strcpy(app.next.item.title, "The Long Way Round");
  press(MPX_BTN_ACCEPT);
  app.player_waiting = false;
  app.hud = MPX_HUD_HIDDEN;
  app.player_pos_ms = app.player_dur_ms - 4000u;
}

static void test_next_together(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    watch_episode(tiers[t]);
    render("up next in a room");
    EXPECT(says("Up Next in 4 s") && says("Play Now") && says("Cancel") &&
               mpx_app_is_offered_next(&app),
           "a room counts down to its next episode");
    press(MPX_BTN_ACCEPT);
    render("next room opening");
    EXPECT(app.next.opening && app.next.asked && says("Up Next") &&
               !says("Play Now") && app.screen == MPX_SCREEN_PLAYER,
           "Play Now opens it while this one plays on");
    mpx_app_finish_player(&app);
    render("next room opening after the end");
    EXPECT(app.next.ended && app.next.opening && says("Up Next"),
           "and the end does not close the player");
    mpx_app_stay(&app);
    render("lobby after a failure");
    EXPECT(app.screen == MPX_SCREEN_ROOM && app.in_room && !app.next.opening,
           "a failure leads back to the room, which still works");

    app.next.gone = true;
    app.seats[1].participant.is_present = false;
    render("lobby the others left");
    EXPECT(says("Follow") && says("The others have gone on to S2 \xC2\xB7 E5.") &&
               says("Leave Room"),
           "the lobby offers to follow");
    press(MPX_BTN_ACCEPT);
    render("lobby following");
    EXPECT(app.next.opening && says("Opening the next episode"),
           "Follow opens the next room");

    const MpxPlexRoom next = {.code = "new"};
    strcpy(app.room.code, "old");
    app.quality = 0u;
    mpx_app_enter_next(&app, &next);
    app.player_waiting = false;
    render("arriving in the next room");
    EXPECT(app.screen == MPX_SCREEN_PLAYER && app.in_room && app.player_paused &&
               !strcmp(app.playing.rating_key, "43") &&
               !strcmp(app.room_code, "new") && !strcmp(app.next.behind, "old") &&
               app.next.load == MPX_LOAD_WANTED &&
               says("Starts when the others are here"),
           "it opens in the player, and waits for the others");
  }
}

static void test_next_stays(void) {
  watch_episode(MPX_TIER_2);
  press(MPX_BTN_BACK);
  render("room without the card");
  EXPECT(app.stay && !says("Play Now") && !mpx_app_is_offered_next(&app),
         "Cancel stays behind");
  mpx_app_finish_player(&app);
  EXPECT(app.screen == MPX_SCREEN_ROOM && !app.next.opening && app.next.look,
         "at the end the lobby shows, and looks after the others");
  app.sync.position_ms = app.player_dur_ms;
  render("lobby at the end");
  EXPECT(says("Next Episode"), "from where it can still go on");

  watch_episode(MPX_TIER_2);
  app.settings.play_one = true;
  render("Auto Play off");
  EXPECT(!says("Play Now"), "with Auto Play off nothing counts down");
  mpx_app_finish_player(&app);
  EXPECT(app.screen == MPX_SCREEN_ROOM && !app.next.opening,
         "nor goes on by itself");
  app.settings.play_one = false;

  watch_episode(MPX_TIER_2);
  app.player_pos_ms = 1000u; /* It never got there, and the room did. */
  app.sync.position_ms = app.player_dur_ms + 4000u;
  wait_ms(20u);
  EXPECT(app.next.opening && !app.next.asked && app.next.ended,
         "a player that is stuck is taken along");
  press(MPX_BTN_BACK);
  EXPECT(app.screen == MPX_SCREEN_ROOM && !app.next.opening && app.in_room,
         "Back calls it off");

  watch_episode(MPX_TIER_2);
  app.next.load = MPX_LOAD_IDLE;
  mpx_app_finish_player(&app);
  EXPECT(app.screen == MPX_SCREEN_ROOM && !app.next.opening,
         "the last episode ends in the lobby, as before");
}

static void test_leave_listed_room(void) {
  start(MPX_TIER_2);
  app.is_demo_mode = false;
  app.room_total = 1u;
  strcpy(app.rooms[0].code, "room-9");
  MpxCatalogItem item = {.type = MPX_ITEM_ROOM, .title = "Orbital"};
  mpx_panel_options(&app, &item, false);
  render("a room's options");
  EXPECT(says("Join") && says("Leave Room"), "a listed room can be left");
  press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  EXPECT(app.request.kind == MPX_REQUEST_LEAVE_ROOM &&
             !strcmp(app.request.key, "room-9") && !app.in_room,
         "without joining it");
}

static void test_past_the_end(void) {
  start(MPX_TIER_4);
  app.screen = MPX_SCREEN_PLAYER;
  app.player_dur_ms = 120000u;
  MpxSyncEvent evt = {.kind = MPX_SYNC_EVT_REMOTE_STATE,
                      .now_ms = 10u,
                      .command_id = 1u,
                      .position_ms = 500000u,
                      .has_local_position = true,
                      .local_position_ms = 119000u};
  MpxSyncOutcome out = mpx_app_apply_remote_sync(&app, &evt);
  EXPECT(out.accepted && out.position_ms == 120000u &&
             app.player_pos_ms == 120000u,
         "a room clock past the end never seeks past the end");
}

/* A room goes on without the console, which can join it again. */
static void test_room_failed(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    open_lobby(tiers[t]);
    link_room(false);
    app.is_demo_mode = false;
    const uint64_t first = app.sync.command_id + 1u;
    (void)remote(first, 30000u, false);
    mpx_app_fail_player(&app, MPX_FAILURE_SERVER);
    render("a room's title stopped");
    EXPECT(app.in_room && says("Try Again") && says("Lower Quality") &&
               says("Back to Room"),
           "the card has a way back to the room, tier %u", (unsigned)tiers[t]);
    const MpxRect words = find_text("Back to Room")->rect;
    const int32_t right = words.x + words.w + words.h * 2 / 5;
    bool inside = false;
    for (size_t i = 0u; i < list.cmd_count; ++i) {
      const MpxRect r = list.cmds[i].rect;
      inside |= r.w < list.layout.safe_rect.w && r.y + words.h < words.y &&
                r.y + r.h > words.y + words.h && r.x + r.w > right;
    }
    EXPECT(inside, "which holds all its buttons, tier %u", (unsigned)tiers[t]);
    (void)remote(first + 1u, 90000u, false);
    press(MPX_BTN_ACCEPT);
    EXPECT(app.player_failed == MPX_FAILURE_NONE && !app.player_paused &&
               app.player_pos_ms >= 90000u && app.player_pos_ms < 95000u,
           "Retry joins the room where it is: %u", (unsigned)app.player_pos_ms);
    mpx_app_fail_player(&app, MPX_FAILURE_SERVER);
    (void)remote(first + 2u, 91000u, true);
    press(MPX_BTN_ACCEPT);
    EXPECT(app.player_paused && app.player_pos_ms == 91000u,
           "paused if the room is");
    mpx_app_fail_player(&app, MPX_FAILURE_SERVER);
    for (int i = 0; i < 3; ++i)
      press(MPX_BTN_RIGHT);
    press(MPX_BTN_ACCEPT);
    EXPECT(app.screen == MPX_SCREEN_ROOM && app.in_room &&
               app.player_failed == MPX_FAILURE_NONE,
           "Back to Room stays in it");

    mpx_app_fail_player(&app, MPX_FAILURE_LINK);
    render("a lobby whose title did not open");
    EXPECT(app.screen == MPX_SCREEN_ROOM && app.in_room &&
               app.player_failed != MPX_FAILURE_NONE && app.message[0] != '\0',
           "a lobby says so and stays");
    wait_ms(9000u);
    EXPECT(app.player_failed != MPX_FAILURE_NONE, "it leaves the server alone");
    wait_ms(1500u);
    EXPECT(app.player_failed == MPX_FAILURE_NONE, "and then tries again");
  }
  mpx_app_leave_room(&app);
  const MpxScreen left = app.screen;
  mpx_app_fail_player(&app, MPX_FAILURE_LINK);
  EXPECT(app.screen == left && app.player_failed == MPX_FAILURE_NONE,
         "a late failure does not disturb the page the viewer went to");
}

/* ---- Watched state --------------------------------------------------------- */

/* Rows of the open panel sit inside the safe area without touching. */
static void expect_panel_rows(size_t rows) {
  const MpxRect safe = list.layout.safe_rect;
  const char *labels[32];
  EXPECT(mpx_app_panel_labels(&app, labels, 32u) == rows, "%zu panel rows",
         rows);
  int32_t bottom = safe.y;
  for (size_t i = 0u; i < rows; ++i) {
    const MpxDrawCmd *row = find_text(labels[i]);
    EXPECT(row != NULL && row->rect.y >= bottom &&
               row->rect.y + row->rect.h <= safe.y + safe.h,
           "'%s' has its own line, tier %u", labels[i], (unsigned)app.tier);
    if (row != NULL)
      bottom = row->rect.y + row->rect.h;
  }
}

static void test_watched_options(void) {
  static const char continue_path[] = "/hubs/continueWatching/items";
  MpxCatalogItem item = title(MPX_ITEM_MOVIE, "101", "Night Kitchen");
  strcpy(item.metadata, "2026 \xC2\xB7 1h 40m");
  const struct {
    bool watched;
    uint32_t offset_ms;
    uint8_t pct;
    bool resume, mark, unmark, remove;
    size_t rows;
  } cases[] = {{false, 0u, 0u, false, true, false, false, 6u},
               {false, 1800000u, 30u, true, true, false, true, 8u},
               {false, 0u, 20u, true, true, false, false, 7u},
               {true, 0u, 0u, false, false, true, false, 6u}};
  for (size_t t = 0u; t < TIERS; ++t)
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
      start_live(tiers[t]);
      item.watched = cases[i].watched;
      item.view_offset_ms = cases[i].offset_ms;
      item.progress_pct = cases[i].pct;
      fill(&app.home[0], "Recently Added", "/recent", &item, 1u);
      app.home_count = 1u;
      press(MPX_BTN_MENU);
      render("title options");
      EXPECT(says(cases[i].resume ? "Resume" : "Play") &&
                 says("Start Over") == cases[i].resume &&
                 says("Mark Watched") == cases[i].mark &&
                 says("Mark Unwatched") == cases[i].unmark &&
                 says("Remove from Continue Watching") == cases[i].remove &&
                 says("Details") && says("Get Info") && !says("Read Summary"),
             "options of case %zu", i);
      expect_panel_rows(cases[i].rows);
    }

  /* Clearing a half-watched title clears every copy, and its place in
   * Continue Watching. */
  start_live(MPX_TIER_4);
  MpxCatalogItem started[3] = {title(MPX_ITEM_MOVIE, "7", "First"), item,
                               title(MPX_ITEM_MOVIE, "9", "Last")};
  started[1].watched = false;
  started[1].view_offset_ms = 1800000u;
  started[1].progress_pct = 30u;
  strcpy(started[1].metadata, "2026 \xC2\xB7 1h 40m \xC2\xB7 1h 10m left");
  fill(&app.home[0], "Continue Watching", continue_path, started, 3u);
  fill(&app.home[1], "Recently Added", "/recent", &started[1], 1u);
  app.home_count = 2u;
  press(MPX_BTN_RIGHT);
  press(MPX_BTN_MENU);
  choose_row("Mark Watched");
  EXPECT(app.request.kind == MPX_REQUEST_HISTORY &&
             app.request.history == MPX_HISTORY_WATCHED &&
             !strcmp(app.request.key, "101"),
         "Mark Watched asks the server");
  mpx_app_apply_history(&app, app.request.key, MPX_HISTORY_UNWATCHED);
  const MpxCatalogItem *copy = &app.home[1].items[0];
  EXPECT(!copy->watched && copy->view_offset_ms == 0u &&
             copy->progress_pct == 0u &&
             !strcmp(copy->metadata, "2026 \xC2\xB7 1h 40m"),
         "progress is gone from the other shelf: '%s'", copy->metadata);
  EXPECT(app.home[0].list.total == 2u && app.home[0].list.focus == 1u &&
             !strcmp(mpx_app_focused_item(&app)->rating_key, "9"),
         "focus moves to the neighbour that took its place");
  mpx_app_apply_history(&app, "9", MPX_HISTORY_REMOVE);
  EXPECT(app.home[0].list.focus == 0u &&
             !strcmp(mpx_app_focused_item(&app)->rating_key, "7"),
         "or to the last one left");
  mpx_app_apply_history(&app, "7", MPX_HISTORY_WATCHED);
  EXPECT(app.home_count == 1u &&
             !strcmp(app.home[0].list.heading, "Recently Added"),
         "an empty Continue Watching goes away");

  /* Only the time left goes: an episode keeps its show and number. */
  MpxCatalogItem episode = title(MPX_ITEM_EPISODE, "33", "Low Water");
  strcpy(episode.metadata,
         "Tideline \xC2\xB7 S1 \xC2\xB7 E2 \xC2\xB7 1h 10m left");
  episode.view_offset_ms = 1800000u;
  fill(&app.home[0], "Recently Added", "/recent", &episode, 1u);
  mpx_app_apply_history(&app, "33", MPX_HISTORY_UNWATCHED);
  EXPECT(!strcmp(app.home[0].items[0].metadata,
                 "Tideline \xC2\xB7 S1 \xC2\xB7 E2"),
         "episode facts after unwatched: '%s'", app.home[0].items[0].metadata);
}

/* ---- What a live page may say ---------------------------------------------- */

static void expect_live_copy(const char *where) {
  static const char *const banned[] = {
      "MPX-4821",
      "Join on plex.tv",
      "Send a message",
      "Popcorn",
      "Room Invite",
      "You can still start the room and share its link.",
      "Start the room and share its link instead.",
      "No Plex friends found",
      "share the link",
      "Join a Watch Together room by ID",
      "https://multiplex.gg/r/",
      "LIVE-SYNC",
      "web-guest-04",
      "Audio: Original 5.1 Surround",
      "Subtitles: English (SDH)",
      "Offline Demo",
      "Live CH 0.0",
      "Set Ready",
      "Not Ready",
      "Loading",
      "Connecting"};
  static const char *const demo_titles[] = {"Glass Harbor", "Kestrel Run",
                                            "Autumn Signal", "Cobalt Express",
                                            "North Star 77", "Orbital Line"};
  for (size_t i = 0u; i < list.cmd_count; ++i) {
    const MpxDrawCmd *cmd = &list.cmds[i];
    if (cmd->type == MPX_DRAW_TEXTURE_QUAD)
      EXPECT(cmd->data.texture_quad.texture_id >= MPX_APP_ART_FIRST_ID,
             "%s shows built-in picture %u", where,
             (unsigned)cmd->data.texture_quad.texture_id);
    for (size_t b = 0u; b < sizeof(banned) / sizeof(banned[0]); ++b)
      EXPECT(strstr(run_text(cmd), banned[b]) == NULL, "%s says '%s'", where,
             run_text(cmd));
    for (size_t d = 0u; d < sizeof(demo_titles) / sizeof(demo_titles[0]); ++d)
      EXPECT(strstr(run_text(cmd), demo_titles[d]) == NULL,
             "%s shows a built-in title '%s'", where, run_text(cmd));
  }
}

/* A tap comes after the page was drawn, so what it reaches must outlast that. */
static void expect_lasting_targets(const char *where) {
  const uintptr_t first = (uintptr_t)&app, last = first + sizeof(app);
  for (size_t i = 0u; i < app.touch.count; ++i) {
    const uintptr_t at = (uintptr_t)app.touch.targets[i].list;
    if (app.touch.targets[i].kind == MPX_TOUCH_TILE)
      EXPECT(at >= first && at < last, "%s: a tile's list is not the app's",
             where);
  }
}

/* Every page with every kind of title, the longest text the state can hold,
 * and every panel on top. */
static void test_live_pages(void) {
  static const MpxScreen screens[] = {
      MPX_SCREEN_PIN_AUTH, MPX_SCREEN_HOME,    MPX_SCREEN_DETAIL,
      MPX_SCREEN_PLAYER,   MPX_SCREEN_ROOM,    MPX_SCREEN_LIBRARY,
      MPX_SCREEN_LIST,     MPX_SCREEN_SEASON,  MPX_SCREEN_SEARCH,
      MPX_SCREEN_GUIDE,    MPX_SCREEN_LIBRARIES};
  static const MpxItemType types[] = {MPX_ITEM_MOVIE,   MPX_ITEM_SHOW,
                                      MPX_ITEM_SEASON,  MPX_ITEM_EPISODE,
                                      MPX_ITEM_CHANNEL, MPX_ITEM_ROOM,
                                      MPX_ITEM_PERSON,  MPX_ITEM_COLLECTION};
  static const char wide[] =
      "The Extraordinarily Wide and Wonderful Mammoth Wanderings of Wm. W. "
      "Whitcomb, Including Every Wayward Westward Meander and the Winter "
      "They Waited Out Among Wolves, With Commentary by the Whole Crew and "
      "Its Many Admirers";
  size_t states = 0u;
  for (size_t t = 0u; t < TIERS; ++t)
    for (size_t y = 0u; y < sizeof(types) / sizeof(types[0]); ++y)
      for (size_t s = 0u; s < sizeof(screens) / sizeof(screens[0]); ++s)
        for (unsigned longest = 0u; longest < 2u; ++longest) {
          start_live(tiers[t]);
          MpxCatalogItem item = title(types[y], "501", "Tideline");
          if (longest != 0u) {
            mpx_copy_text(item.title, sizeof(item.title), wide);
            mpx_copy_text(item.show_title, sizeof(item.show_title), wide);
            mpx_copy_text(item.subtitle, sizeof(item.subtitle), wide);
            mpx_copy_text(item.metadata, sizeof(item.metadata), wide);
            mpx_copy_text(item.summary, sizeof(item.summary), wide);
            item.view_offset_ms = 100u;
            item.progress_pct = 1u;
            item.season = item.episode = 188u;
          }
          MpxCatalogItem row[4] = {item, item, item, item};
          fill(&app.home[0], longest ? item.subtitle : "New", "/a", row, 4u);
          app.home_count = 1u;
          app.item = app.panel_item = app.playing = item;
          (void)mpx_app_set_screen(&app, MPX_SCREEN_HOME);
          app.screen = screens[s];
          fill(&app.shelves[0], "Cast", "/c", row, 4u);
          fill(&app.shelves[1], "More Like This", "/m", row, 4u);
          app.shelf_count = 2u;
          app.shelves_load = app.detail.load = MPX_LOAD_READY;
          app.tab_mask = 31u;
          mpx_list_init(&app.grid.list, app.grid.items, MPX_APP_GRID_ITEMS,
                        MPX_APP_GRID_PAGE, MPX_SHAPE_POSTER, item.title);
          for (uint32_t i = 0u; i < 4u; ++i)
            mpx_list_put(&app.grid.list, app.grid.items, i, &item);
          app.grid.list.total = 4u;
          app.grid.list.load = MPX_LOAD_READY;
          app.in_room = screens[s] == MPX_SCREEN_ROOM;
          app.hud = MPX_HUD_BAR;
          app.player_dur_ms = item.duration_ms;
          char where[64];
          snprintf(where, sizeof(where), "live tier %u screen %u type %u%s",
                   (unsigned)tiers[t], (unsigned)screens[s], (unsigned)types[y],
                   longest ? " longest" : "");
          for (uint8_t focus = 0u; focus < 3u; ++focus) {
            app.row = focus;
            render(where);
            expect_live_copy(where);
            expect_lasting_targets(where);
            ++states;
          }
          if (screens[s] != MPX_SCREEN_DETAIL &&
              screens[s] != MPX_SCREEN_PLAYER)
            continue;
          for (int kind = MPX_PANEL_PROFILE; kind <= MPX_PANEL_INVITE; ++kind) {
            app.panel_depth = 1u;
            app.panel[0] = (MpxPanelLevel){.kind = (MpxPanelKind)kind};
            render(where);
            expect_live_copy(where);
            ++states;
          }
        }
  printf("  [PASS] %zu live page states: safe area, native type, no cut text, "
         "no built-in copy\n",
         states);
}

/* How far down the tiles of a page that is still loading go. */
static int16_t lowest_shape(void) {
  const int16_t hints = find_text("Select")->rect.y;
  int16_t low = 0;
  for (size_t i = 0u; i < list.cmd_count; ++i) {
    const MpxDrawCmd *cmd = &list.cmds[i];
    if ((cmd->type == MPX_DRAW_GRADIENT_QUAD || cmd->type == MPX_DRAW_ROUND_RECT_9SLICE) &&
        cmd->rect.x > 0 && cmd->rect.w < list.layout.viewport.w / 2 &&
        cmd->rect.y < hints - 4 && cmd->rect.y + cmd->rect.h > low)
      low = (int16_t)(cmd->rect.y + cmd->rect.h);
  }
  return low;
}

/* Every grid and every stack of shelves that waits goes on to the hints. */
static void test_skeletons(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    const int16_t room = tiers[t] == MPX_TIER_4 ? 72 : tiers[t] == MPX_TIER_3 ? 60 : 70;
    for (uint8_t tab = 0u; tab < MPX_TAB_COUNT; ++tab) {
      start_live(tiers[t]);
      mpx_nav_open_library(&app, 0u);
      app.tab_mask = 31u;
      mpx_nav_set_tab(&app, tab);
      render("a library that loads");
      EXPECT(says("Movies"), "the page names its library");
      EXPECT(lowest_shape() + room >= find_text("Select")->rect.y,
             "tab %u ends at %d over hints at %d (tier %u)", (unsigned)tab,
             (int)lowest_shape(), (int)find_text("Select")->rect.y, (unsigned)app.tier);
    }
    start_live(tiers[t]);
    app.home_load = MPX_LOAD_WANTED;
    render("Home that loads");
    EXPECT(lowest_shape() + room >= find_text("Select")->rect.y, "Home too");
    EXPECT(!says("Continue Watching"), "and promises no shelf");
  }
}

/* Under a grid that loads is room for its letters, so no poster moves when they
 * come. */
static void test_letters_have_room(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    mpx_nav_open_library(&app, 0u);
    mpx_nav_set_tab(&app, MPX_TAB_LIBRARY);
    app.row = 2u;
    render("before the letters");
    const MpxRect before = app.touch.targets[4].rect;
    app.letters_load = MPX_LOAD_READY;
    app.letter_count = 3u;
    for (uint32_t i = 0u; i < 3u; ++i)
      app.letters[i] = (MpxLetter){{(char)('A' + i), '\0'}, i * 20u};
    render("with them");
    const MpxRect after = app.touch.targets[4].rect;
    EXPECT(app.touch.targets[4].kind == MPX_TOUCH_TILE && before.x == after.x &&
               before.y == after.y && before.w == after.w,
           "posters stay where they were (tier %u)", (unsigned)app.tier);
  }
}

/* The app is there from the first frame, and can be used before the server answers. */
static void test_waiting_start(void) {
  static const char *const never[] = {"Connecting", "Signed in", "Waiting", "Loading"};
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    app.libraries_load = app.home_load = MPX_LOAD_IDLE;
    app.has_live_tv = true;
    app.reach = (MpxReach){.waiting = true, .trying = true, .since_ms = app.now_ms};
    wait_ms(50u);
    render("the start");
    for (size_t i = 0u; i < 4u; ++i)
      EXPECT(!says_part(never[i]), "it says nothing about '%s'", never[i]);
    EXPECT(app.screen == MPX_SCREEN_HOME, "Home takes shape");
    press(MPX_BTN_ACCEPT);
    press(MPX_BTN_DOWN);
    press(MPX_BTN_MENU);
    press(MPX_BTN_PLAY_PAUSE);
    press(MPX_BTN_LEFT);
    render("the menu meanwhile");
    EXPECT(app.menu_open && says("Movies") && says("TV Shows") && says("Live TV"),
           "the menu is whole already");
    for (int i = 0; i < 3; ++i)
      press(MPX_BTN_DOWN);
    press(MPX_BTN_ACCEPT);
    press(MPX_BTN_R1);
    press(MPX_BTN_DOWN);
    EXPECT(app.screen == MPX_SCREEN_LIBRARY && app.library == 1u &&
               app.tab == MPX_TAB_LIBRARY,
           "a library opens");
    render("a library meanwhile");

    /* The server lists them the other way round, and there is one more. */
    const MpxLibrary now[] = {app.libraries[1], app.libraries[0], app.libraries[0]};
    MpxLibrary listed[3];
    memcpy(listed, now, sizeof(listed));
    strcpy(listed[2].key, "9");
    const uint8_t row = app.row;
    app.reach.waiting = false;
    mpx_app_put_libraries(&app, listed, 3u);
    mpx_app_reached(&app);
    EXPECT(app.screen == MPX_SCREEN_LIBRARY && app.library == 0u &&
               app.tab == MPX_TAB_LIBRARY && app.row == row && app.stack_depth == 0u &&
               app.grid.list.load == MPX_LOAD_WANTED,
           "the same library stays open, and loads");

    /* No answer for a while: the card, and then back to where the viewer was. */
    app.reach = (MpxReach){.waiting = true, .trying = true, .since_ms = app.now_ms};
    press(MPX_BTN_L1);
    wait_ms(7000u);
    EXPECT(app.screen == MPX_SCREEN_REACH, "after a while the page says why");
    render("the card");
    EXPECT(says("Waiting for Attic") && says("Try Again"), "in words");
    app.reach.waiting = false;
    mpx_app_put_libraries(&app, listed, 3u);
    mpx_app_reached(&app);
    EXPECT(app.screen == MPX_SCREEN_LIBRARY && app.library == 0u &&
               app.tab == MPX_TAB_RECOMMENDED && app.shelves_load == MPX_LOAD_WANTED,
           "the library is open again");

    /* It has gone from the server. */
    mpx_app_put_libraries(&app, &listed[1], 1u);
    EXPECT(app.screen == MPX_SCREEN_HOME && app.library == 0u,
           "without its library a page gives way to Home");

    /* A panel or the menu is not taken away. */
    app.reach = (MpxReach){.waiting = true, .why = MPX_REACH_SERVER};
    mpx_panel_open(&app, MPX_PANEL_PLAYBACK);
    wait_ms(50u);
    EXPECT(app.screen == MPX_SCREEN_HOME && app.panel_depth == 1u,
           "nothing changes under a panel");
    mpx_app_reached(&app);
    EXPECT(app.panel_depth == 1u, "nor does an answer close it");
  }
}

/* Signed in, and the server does not answer: the card. */
static void test_reach_page(void) {
  static const MpxReachWhy whys[] = {MPX_REACH_FIRST, MPX_REACH_NETWORK,
                                     MPX_REACH_SERVER, MPX_REACH_ERROR,
                                     MPX_REACH_NO_SERVERS, MPX_REACH_UNSAFE,
                                     MPX_REACH_NO_ADAPTER, MPX_REACH_NO_CABLE,
                                     MPX_REACH_NO_ADDRESS, MPX_REACH_NO_NETWORK};
  static const char *const says_why[] = {"long time", "nor plex.tv", "may be off",
                                         "with an error", "has no server yet",
                                         "secure connection", "firmly",
                                         "ends of the cable", "gives this console no",
                                         "settings, and"};
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    (void)mpx_app_set_screen(&app, MPX_SCREEN_REACH);
    mpx_copy_text(app.server_name, sizeof(app.server_name), "Attic");
    mpx_copy_text(app.profile_name, sizeof(app.profile_name), "Robin");
    app.reach = (MpxReach){.trying = true, .since_ms = app.now_ms};
    render("reach slow");
    EXPECT(says("Waiting for Attic") && says("Still trying"),
           "a server that takes long gets the card too");

    for (size_t i = 0u; i < sizeof(whys) / sizeof(whys[0]); ++i)
      for (unsigned longest = 0u; longest < 4u; ++longest) {
        const bool profiles = longest % 2u != 0u;
        if (longest > 1u) {
          memset(app.server_name, 'W', sizeof(app.server_name) - 1u);
          memset(app.profile_name, 'M', sizeof(app.profile_name) - 1u);
        }
        app.reach = (MpxReach){.why = whys[i],
                               .status = profiles ? MPX_ERR_PROTOCOL : MPX_OK,
                               .code = -9984,
                               .next_ms = app.now_ms + 11500u,
                               .profiles = profiles};
        render("reach card");
        EXPECT(says("Error 13 (-9984)") == profiles,
               "with the number of the error, if there is one");
        if (whys[i] != MPX_REACH_FIRST)
          EXPECT(says_part(says_why[i]) &&
                     says("Trying again in 12 s") ==
                         (whys[i] != MPX_REACH_NO_ADAPTER) &&
                     says("Try Again") && says("Sign Out"),
                 "the card says why, when and what to do (%u)", (unsigned)i);
        EXPECT(says("Choose Server") == (whys[i] != MPX_REACH_NO_SERVERS),
               "there are servers to choose from unless plex.tv lists none (%u)",
               (unsigned)i);
        EXPECT(says("Switch Profile") == profiles,
               "profiles only when there is another (%u)", (unsigned)i);
        /* The widest the last button gets. */
        app.prompt_col = 3u;
        press(MPX_BTN_ACCEPT);
        render("asks once more");
        EXPECT(says("Press Again"), "in full, next to all the others");
        app.prompt_col = 0u;
        app.panel_sure = false;
      }
    for (size_t i = 0u; i < sizeof(whys) / sizeof(whys[0]); ++i) {
      app.reach = (MpxReach){.why = whys[i], .nobody = true, .trying = i == 0u,
                             .status = i == 0u ? MPX_OK : MPX_ERR_IO};
      app.prompt_col = 2u;
      render("nobody is signed in");
      const bool asks = i != 0u && whys[i] < MPX_REACH_NO_ADAPTER;
      EXPECT(says("Try Again") == asks && !says("Choose Server") && !says("Switch Profile") &&
                 !says("Sign Out") && !says_part("signed in") && !says_part("MMM"),
             "there is nobody to go on as (%u)", (unsigned)i);
      EXPECT(says("Error 14") == (i != 0u), "the error has a number (%u)",
             (unsigned)i);
      EXPECT(i != 0u || (says("Waiting for the network") && says("Connecting")),
             "it says what is waited for");
      EXPECT((i != 1u && i != 2u) ||
                 (says("Cannot reach Plex") && says_part("plex.tv does not answer")),
             "and what does not answer");
      press(MPX_BTN_ACCEPT);
      EXPECT(app.reach.again == asks && app.panel_depth == 0u,
             "the one button tries again, unless there is no network to try (%u)",
             (unsigned)i);
    }
    app.prompt_col = 0u;
    app.reach = (MpxReach){.why = MPX_REACH_SERVER, .next_ms = app.now_ms + 99999u};
    render("reach card");
    press(MPX_BTN_LEFT | MPX_BTN_BACK);
    EXPECT(app.screen == MPX_SCREEN_REACH && !app.menu_open,
           "Left and Back stay on the card");
    press(MPX_BTN_ACCEPT);
    EXPECT(app.reach.again, "Try Again asks the runner");
    app.reach.again = false;
    press(MPX_BTN_RIGHT);
    press(MPX_BTN_ACCEPT);
    EXPECT(app.panel_depth == 1u && app.request.kind == MPX_REQUEST_SERVERS,
           "Choose Server lists them");
    app.panel_depth = 0u;
    app.request.kind = MPX_REQUEST_NONE;
    render("reach card");
    tap_text("Sign Out");
    render("asks once more");
    EXPECT(app.request.kind == MPX_REQUEST_NONE && says("Press Again"),
           "Sign Out asks once more");
    press(MPX_BTN_LEFT);
    press(MPX_BTN_RIGHT);
    render("moved away and back");
    press(MPX_BTN_ACCEPT);
    EXPECT(app.request.kind == MPX_REQUEST_NONE, "and again after moving away");
    render("asks once more");
    tap_text("Press Again");
    EXPECT(app.request.kind == MPX_REQUEST_SIGN_OUT, "a second tap signs out");
  }
}

/* Somebody else in the Plex Home may have a server that answers. */
static void test_reach_profiles(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    (void)mpx_app_set_screen(&app, MPX_SCREEN_REACH);
    app.reach = (MpxReach){.why = MPX_REACH_SERVER, .next_ms = app.now_ms + 99999u};
    press(MPX_BTN_RIGHT);
    press(MPX_BTN_RIGHT);
    press(MPX_BTN_ACCEPT);
    render("before the profiles are known");
    EXPECT(says("Press Again"), "on Sign Out");
    app.reach.profiles = true;
    wait_ms(50u);
    render("once they are");
    EXPECT(says("Switch Profile") && says("Press Again"),
           "the button appears, and focus stays where it was");

    press(MPX_BTN_LEFT);
    press(MPX_BTN_ACCEPT);
    EXPECT(app.panel_depth == 1u && mpx_panel_top(&app) == MPX_PANEL_PROFILES &&
               app.request.kind == MPX_REQUEST_PROFILES,
           "Switch Profile lists them");
    press(MPX_BTN_BACK);
    EXPECT(app.screen == MPX_SCREEN_REACH && app.panel_depth == 0u &&
               app.request.kind == MPX_REQUEST_NONE,
           "Back returns to the card");

    render("the card");
    tap_text("Choose Server");
    EXPECT(mpx_panel_top(&app) == MPX_PANEL_SERVERS, "a tap opens what it is on");
    press(MPX_BTN_BACK);
    app.reach.why = MPX_REACH_NO_SERVERS;
    wait_ms(50u);
    press(MPX_BTN_ACCEPT);
    EXPECT(app.panel_depth == 0u && app.reach.again,
           "when its button goes, focus is on Try Again");
    app.reach.again = false;
    press(MPX_BTN_RIGHT);
    press(MPX_BTN_ACCEPT);
    EXPECT(mpx_panel_top(&app) == MPX_PANEL_PROFILES, "and Switch Profile is next");
    press(MPX_BTN_BACK);
  }

  /* Two rows of two on a 4:3 picture. */
  start_live(MPX_TIER_4);
  (void)mpx_app_set_screen(&app, MPX_SCREEN_REACH);
  app.reach = (MpxReach){
      .why = MPX_REACH_SERVER, .next_ms = app.now_ms + 99999u, .profiles = true};
  press(MPX_BTN_DOWN);
  press(MPX_BTN_LEFT);
  press(MPX_BTN_ACCEPT);
  EXPECT(mpx_panel_top(&app) == MPX_PANEL_PROFILES, "Down goes to the button below");
  press(MPX_BTN_BACK);
  press(MPX_BTN_RIGHT);
  press(MPX_BTN_UP);
  press(MPX_BTN_RIGHT);
  press(MPX_BTN_ACCEPT);
  EXPECT(mpx_panel_top(&app) == MPX_PANEL_SERVERS,
         "Up to the one above, and a row ends at its last");
}

/* ---- Search before typing -------------------------------------------------- */

static bool recent_is(size_t at, const char *words) {
  const char *all[MPX_APP_RECENTS];
  return at < mpx_recents(&app, all) && !strcmp(all[at], words);
}

static void test_recents(void) {
  const char *all[MPX_APP_RECENTS];
  start_live(MPX_TIER_4);
  static const char *const words[] = {"one", "two", "three", "four", "five", "six"};
  for (size_t i = 0u; i < 6u; ++i)
    mpx_recents_add(&app, words[i]);
  EXPECT(mpx_recents(&app, all) == 5u && recent_is(0u, "six") && recent_is(4u, "two"),
         "the last five, newest first");
  app.recents_changed = false;
  mpx_recents_add(&app, "  FOUR ");
  EXPECT(mpx_recents(&app, all) == 5u && recent_is(0u, "FOUR") && recent_is(3u, "three") &&
             app.recents_changed,
         "the same words move to the front");
  mpx_recents_add(&app, "  ");
  EXPECT(recent_is(0u, "FOUR"), "spaces are nothing to look for");
  mpx_recents_add(&app, "ελλάδα");
  mpx_recents_add(&app, "ΕΛΛάΔΑ");
  EXPECT(recent_is(0u, "ΕΛΛάΔΑ") && recent_is(1u, "FOUR"), "in any alphabet");

  mpx_copy_text(app.profile_name, sizeof(app.profile_name), "Kim");
  EXPECT(mpx_recents(&app, all) == 0u, "another profile has its own");
  mpx_recents_add(&app, "seven");
  char text[MPX_RECALL_TEXT];
  (void)mpx_recents_write(&app, text);
  app.recent_count = 0u;
  mpx_recents_read(&app, text);
  EXPECT(mpx_recents(&app, all) == 1u && recent_is(0u, "seven"), "kept and read back");
  mpx_recents_clear(&app);
  EXPECT(mpx_recents(&app, all) == 0u, "Clear takes them");
  mpx_copy_text(app.profile_name, sizeof(app.profile_name), "Sam");
  EXPECT(mpx_recents(&app, all) == 5u && recent_is(0u, "ΕΛΛάΔΑ"), "but nobody else's");

  /* The longest ones of several profiles: the newest are stored whole. */
  app.recent_count = 0u;
  for (unsigned i = 0u; i < 3u * MPX_APP_RECENTS_KEPT; ++i) {
    char longest[MPX_APP_QUERY_MAX];
    memset(longest, 'a' + (int)(i % 26u), sizeof(longest) - 1u);
    longest[sizeof(longest) - 1u] = '\0';
    snprintf(app.profile_name, sizeof(app.profile_name), "Viewer %u", i % 7u);
    mpx_recents_add(&app, longest);
  }
  const size_t len = mpx_recents_write(&app, text);
  EXPECT(len == strlen(text) && len < MPX_RECALL_TEXT, "%u bytes", (unsigned)len);
  const MpxRecent newest = app.recents[0];
  mpx_recents_read(&app, text);
  EXPECT(app.recent_count > 4u && app.recents[0].who == newest.who &&
             !strcmp(app.recents[0].words, newest.words),
         "the newest stay");
  static const char *const odd[] = {"", "\n\n", "zz", "12345678", "12345678 ",
                                    "1234567g", "nonsense text that goes on\n"};
  for (size_t i = 0u; i < sizeof(odd) / sizeof(odd[0]); ++i) {
    mpx_recents_read(&app, odd[i]);
    EXPECT(app.recent_count == 0u, "nothing in '%s'", odd[i]);
  }
}

/* What the menu lists comes back as it was. */
static void test_menu_kept(void) {
  char text[MPX_RECALL_TEXT];
  start_live(MPX_TIER_4);
  app.libraries[1].pinned = true;
  app.libraries[1].form = MPX_CJK_FORM_TAIWAN;
  app.libraries[1].keys = MPX_KEYS_KOREAN;
  mpx_copy_text(app.libraries[0].title, sizeof(app.libraries[0].title), "Films 7 m101 x");
  app.has_live_tv = true;
  static MpxLibrary was[MPX_APP_LIBRARIES];
  memcpy(was, app.libraries, sizeof(was));
  (void)mpx_menu_write(&app, text);
  memset(app.libraries, 0, sizeof(app.libraries));
  app.library_count = 0u;
  app.has_live_tv = false;
  mpx_menu_read(&app, text);
  EXPECT(app.has_live_tv && app.library_count == 2u, "both libraries and Live TV");
  for (size_t i = 0u; i < 2u; ++i)
    EXPECT(!strcmp(app.libraries[i].key, was[i].key) &&
               !strcmp(app.libraries[i].title, was[i].title) &&
               app.libraries[i].type == was[i].type &&
               app.libraries[i].kind == was[i].kind &&
               app.libraries[i].pinned == was[i].pinned &&
               app.libraries[i].form == was[i].form && app.libraries[i].keys == was[i].keys,
           "library %u is the same", (unsigned)i);

  for (size_t i = 0u; i < MPX_APP_LIBRARIES; ++i) {
    app.libraries[i] = was[0];
    snprintf(app.libraries[i].key, sizeof(app.libraries[i].key), "%u",
             (unsigned)i + 1000000u);
    memset(app.libraries[i].title, 'W', sizeof(app.libraries[i].title) - 1u);
    app.libraries[i].title[sizeof(app.libraries[i].title) - 1u] = '\0';
  }
  app.library_count = MPX_APP_LIBRARIES;
  const size_t len = mpx_menu_write(&app, text);
  EXPECT(len == strlen(text) && len < MPX_RECALL_TEXT, "%u bytes", (unsigned)len);
  mpx_menu_read(&app, text);
  EXPECT(app.library_count == MPX_APP_LIBRARIES, "every one of many long names: %u",
         (unsigned)app.library_count);
  static const char *const odd[] = {"", "live 1", "live 1\n\n\n", "live 1\n7\n",
                                    "live 1\n7 m1\n", "live 1\n7 x100 A\n",
                                    "live 1\n7 m199 A\n", "7 m100 A"};
  for (size_t i = 0u; i < sizeof(odd) / sizeof(odd[0]); ++i) {
    mpx_menu_read(&app, odd[i]);
    EXPECT(app.library_count == 0u, "nothing in '%s'", odd[i]);
  }
}

static void fill_browse(void) {
  static const char *const names[] = {"Action",          "Adventure", "Animation",
                                      "Science Fiction", "Crime",     "Documentary"};
  for (uint32_t b = 0u; b < app.browse_count; ++b) {
    MpxBrowse *to = &app.browse[b];
    for (uint32_t i = 0u; i < MPX_APP_BROWSE_ITEMS; ++i) {
      MpxCatalogItem item = {.type = MPX_ITEM_CATEGORY};
      mpx_copy_text(item.title, sizeof(item.title), names[i]);
      snprintf(item.rating_key, sizeof(item.rating_key), "%u", (unsigned)i + 30u);
      mpx_list_put(&to->list, to->items, i, &item);
    }
    to->list.total = MPX_APP_BROWSE_ITEMS;
    to->list.load = MPX_LOAD_READY;
  }
}

static void empty_search(void) {
  (void)mpx_app_set_screen(&app, MPX_SCREEN_SEARCH);
  wait_ms(50u);
}

static void test_search_before_typing(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    const uint32_t columns = app.tier == MPX_TIER_4 ? 1u : 3u;
    empty_search();
    EXPECT(app.browse_count == 2u && app.browse[0].list.load == MPX_LOAD_WANTED,
           "with nothing pinned, both libraries");
    render("search that loads");
    EXPECT(!says("Recent") && !says("Clear") && says("Browse") && says("Movies"),
           "no heading for no searches");
    EXPECT(!says_start("Find "), "and no explaining");

    mpx_recents_add(&app, "top gun");
    mpx_recents_add(&app, "blue exorcist");
    fill_browse();
    render("search before typing");
    EXPECT(says("Recent") && says("top gun") && says("blue exorcist") && says("Clear") &&
               says("Action"),
           "searches, and categories under them");

    /* The keyboard, and down through all of it. */
    for (int i = 0; i < 6; ++i)
      press(MPX_BTN_RIGHT);
    EXPECT(app.row == 1u, "Right leads to the last search");
    press(MPX_BTN_DOWN);
    press(MPX_BTN_DOWN);
    render("on Clear");
    press(MPX_BTN_DOWN);
    EXPECT(mpx_search_browsed(&app) == 0 && app.browse[0].list.focus == 0u,
           "after Clear the first categories");
    for (uint32_t i = 0u; i < MPX_APP_BROWSE_ITEMS / columns; ++i) {
      render("down the categories");
      const MpxCatalogItem *on = mpx_app_focused_item(&app);
      EXPECT(on != NULL && says(on->title), "the one with focus is in view");
      press(MPX_BTN_DOWN);
    }
    EXPECT(mpx_search_browsed(&app) == 1 && app.browse[1].list.focus == 0u,
           "then those of the next library");
    press(MPX_BTN_RIGHT);
    EXPECT(app.browse[1].list.focus == (columns > 1u ? 1u : 0u), "and along them");
    press(MPX_BTN_UP);
    EXPECT(mpx_search_browsed(&app) == 0 &&
               app.browse[0].list.focus ==
                   MPX_APP_BROWSE_ITEMS - columns + (columns > 1u ? 1u : 0u),
           "Up goes back in the same column");
    press(MPX_BTN_BACK);
    EXPECT(app.row == 0u && app.screen == MPX_SCREEN_SEARCH && !app.menu_open,
           "Back returns to the field");

    /* A category opens what its tile does in the library, and Back comes back. */
    app.row = 5u;
    app.browse[1].list.focus = 3u;
    press(MPX_BTN_ACCEPT);
    EXPECT(app.screen == MPX_SCREEN_LIST && app.library == 1u &&
               !strcmp(app.grid.list.path, "/library/sections/2/all?type=2&genre=33"),
           "opens %s", app.grid.list.path);
    press(MPX_BTN_BACK);
    EXPECT(app.screen == MPX_SCREEN_SEARCH && app.row == 5u &&
               app.browse[1].list.focus == 3u &&
               app.browse[1].list.load == MPX_LOAD_READY,
           "and comes back to it, with nothing to load again");

    /* A search again. */
    app.row = 2u;
    press(MPX_BTN_ACCEPT);
    EXPECT(!strcmp(app.query, "top gun") && app.shelves_load == MPX_LOAD_WANTED,
           "a row searches for it at once");
    render("while it looks");
    EXPECT(!says("Recent") && !says("Browse"), "results take the place");
    MpxCatalogItem found = title(MPX_ITEM_MOVIE, "77", "Afterburner");
    fill(&app.shelves[0], "Movies", "", &found, 1u);
    app.shelf_count = 1u;
    app.shelves_load = MPX_LOAD_READY;
    EXPECT(recent_is(0u, "blue exorcist"), "looking is not finding");
    EXPECT(app.row == 1u, "focus waits for the first result");
    press(MPX_BTN_ACCEPT);
    EXPECT(app.screen == MPX_SCREEN_DETAIL && recent_is(0u, "top gun") &&
               recent_is(1u, "blue exorcist"),
           "once a result opens the search is the last one");
    press(MPX_BTN_BACK);
    mpx_copy_text(app.query, sizeof(app.query), "after");
    fill(&app.shelves[0], "Movies", "", &found, 1u);
    app.shelf_count = 1u;
    app.row = 1u;
    press(MPX_BTN_MENU);
    press(MPX_BTN_ACCEPT);
    EXPECT(app.screen == MPX_SCREEN_PLAYER && recent_is(0u, "after"),
           "playing it from its options counts as well");
    mpx_app_stop_player(&app);
    app.row = 0u;
    app.key_index = MPX_KEY_CLEAR;
    press(MPX_BTN_ACCEPT);
    render("the field is empty again");
    EXPECT(says("Recent") && says("Browse"), "and so is the page as before");

    /* Clear. */
    app.row = 4u;
    press(MPX_BTN_ACCEPT);
    render("after Clear");
    EXPECT(!says("Recent") && mpx_search_browsed(&app) == 0, "focus stays on something");
  }
}

/* Which libraries the categories are of. */
static void test_browse_libraries(void) {
  start_live(MPX_TIER_2);
  static const MpxItemType types[] = {MPX_ITEM_ARTIST, MPX_ITEM_MOVIE, MPX_ITEM_SHOW,
                                      MPX_ITEM_MOVIE, MPX_ITEM_SHOW,  MPX_ITEM_PHOTO};
  MpxLibrary all[6];
  for (size_t i = 0u; i < 6u; ++i) {
    all[i] = app.libraries[0];
    all[i].type = types[i];
    snprintf(all[i].key, sizeof(all[i].key), "%u", (unsigned)i);
  }
  mpx_app_put_libraries(&app, all, 6u);
  empty_search();
  EXPECT(app.browse_count == 3u && app.browse[0].library == 1u &&
             app.browse[1].library == 2u && app.browse[2].library == 3u,
         "the first three with films or shows");
  all[0].pinned = all[4].pinned = true;
  mpx_app_put_libraries(&app, all, 6u);
  wait_ms(50u);
  EXPECT(app.browse_count == 1u && app.browse[0].library == 4u, "only the pinned one");
  all[4].pinned = false;
  mpx_app_put_libraries(&app, all, 6u);
  wait_ms(50u);
  EXPECT(app.browse_count == 3u, "a pinned music library leaves films as they are");
  start_demo(MPX_TIER_2);
  empty_search();
  render("search offline");
  EXPECT(app.browse_count == 0u && !says("Browse"), "offline there are none to list");
}

static void test_perf_line(void) {
  start_demo(MPX_TIER_4);
  render("home");
  char line[512];
  size_t len = 0u;
  EXPECT(mpx_app_format_perf_json(&app, line, sizeof(line), &len) == MPX_OK &&
             strstr(line, "MPX_PERF {") != NULL &&
             strstr(line, "\"platform\":\"gamecube\"") != NULL,
         "the performance line names its platform");
  EXPECT(app.perf.mem_used_bytes < UINT64_C(1536) * 1024u,
         "state and draw list stay small: %" PRIu64 " bytes",
         app.perf.mem_used_bytes);
}

/* Signing out takes a phone to undo, so it asks once more. */
static void test_sign_out(void) {
  start_live(MPX_TIER_4);
  mpx_panel_open(&app, MPX_PANEL_PROFILE);
  choose_row("Sign Out");
  render("asks once more");
  EXPECT(says("Press again to sign out") && app.request.kind == MPX_REQUEST_NONE,
         "one press only asks");
  press(MPX_BTN_UP);
  press(MPX_BTN_DOWN);
  render("moved away and back");
  EXPECT(says("Sign Out"), "moving away forgets it");
  press(MPX_BTN_ACCEPT);
  press(MPX_BTN_BACK);
  mpx_panel_open(&app, MPX_PANEL_PROFILE);
  choose_row("Sign Out");
  EXPECT(app.request.kind == MPX_REQUEST_NONE, "so does closing the panel");
  press(MPX_BTN_ACCEPT);
  EXPECT(app.request.kind == MPX_REQUEST_SIGN_OUT, "two presses sign out");
}

/* What a page says and marks about where the viewer is. */
static void test_places(void) {
  start_live(MPX_TIER_4);
  app.libraries[0].pinned = true;
  MpxMenuRow rows[MPX_MENU_ROWS];
  (void)mpx_nav_menu_rows(&app, rows);
  mpx_nav_open_library(&app, 0u);
  EXPECT(rows[mpx_nav_menu_here(&app)].kind == MPX_MENU_LIBRARY,
         "a pinned library marks itself in the menu");
  mpx_nav_open_library(&app, 1u);
  EXPECT(rows[mpx_nav_menu_here(&app)].kind == MPX_MENU_ALL,
         "one that is not in the menu marks All Libraries");
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    app.libraries[0].pinned = true;
    (void)mpx_app_set_screen(&app, MPX_SCREEN_LIBRARIES);
    render("all libraries");
    size_t named = 0u;
    for (size_t i = 0u; i < list.cmd_count; ++i)
      named += strstr(run_text(&list.cmds[i]), "Attic") != NULL;
    EXPECT(named == 1u && says("Movies") && says("TV Shows"),
           "the libraries stand under the name of their server, tier %u",
           (unsigned)tiers[t]);
    app.has_live_tv = true;
    (void)mpx_app_set_screen(&app, MPX_SCREEN_LIBRARIES);
    render("all libraries and Live TV");
    EXPECT(says("Live TV"), "and Live TV after them");
    app.grid.list.focus = 2u;
    press(MPX_BTN_MENU);
    EXPECT(app.panel_depth == 0u, "which cannot be pinned");
    press(MPX_BTN_ACCEPT);
    EXPECT(app.screen == MPX_SCREEN_GUIDE, "and opens the guide");
  }
  /* Keys for a name lead to the same other alphabet as those of search. */
  start_live(MPX_TIER_4);
  mpx_panel_open(&app, MPX_PANEL_NAME);
  render("a name");
  EXPECT(says("\xD0\x90\xD0\x91\xD0\x92"), "the key says where it leads");
  app.panel[0].focus = MPX_KEY_ALPHABET;
  press(MPX_BTN_ACCEPT);
  EXPECT(app.keys == MPX_KEYS_CYRILLIC, "and leads there");
}

/* A focused poster's outline and what is around it. */
static void test_room_around_focus(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    MpxCatalogItem items[6];
    for (size_t i = 0u; i < 6u; ++i) {
      items[i] = title(MPX_ITEM_MOVIE, "1", "A Name Longer Than Its Poster");
      strcpy(items[i].poster, "#7");
    }
    fill(&app.home[0], "Row", "/a", items, 6u);
    app.home_count = 1u;
    render("a shelf");
    const MpxDrawCmd *heading = find_text("Row");
    int top = 0;
    for (size_t i = 0u; i < list.cmd_count; ++i)
      if (list.cmds[i].type == MPX_DRAW_ROUND_RECT_9SLICE &&
          list.cmds[i].color == MPX_FOCUS_OUTLINE_RGBA8)
        top = list.cmds[i].rect.y;
    /* A line is a little higher than its letters. */
    const int air = tiers[t] == MPX_TIER_4 ? 4 : -4;
    EXPECT(heading != NULL && top >= heading->rect.y + heading->rect.h + air,
           "the outline at %d is clear of its heading, tier %u", top,
           (unsigned)tiers[t]);

    mpx_nav_open_library(&app, 0u);
    mpx_nav_set_tab(&app, MPX_TAB_LIBRARY);
    MpxList *grid = &app.grid.list;
    for (uint32_t i = 0u; i < 6u; ++i)
      mpx_list_put(grid, app.grid.items, i, &items[i]);
    grid->total = 6u;
    grid->load = MPX_LOAD_READY;
    app.row = 1u;
    render("a grid");
    int32_t end = -1000;
    size_t names = 0u;
    for (size_t i = 0u; i < list.cmd_count; ++i) {
      const MpxDrawCmd *text = &list.cmds[i];
      if (strncmp(run_text(text), "A Name", 6u) != 0)
        continue;
      EXPECT(text->rect.x >= end + 8 || text->rect.x < end - 200,
             "names keep apart, tier %u", (unsigned)tiers[t]);
      end = text->rect.x + text->rect.w;
      ++names;
    }
    EXPECT(names >= 3u, "%zu names, tier %u", names, (unsigned)tiers[t]);
  }
}

/* A page opens with its own picture or none, never that of the page before. */
static void test_backdrop_of_its_own(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    MpxCatalogItem item = title(MPX_ITEM_MOVIE, "1", "First");
    strcpy(item.art, "/art/1");
    fill(&app.home[0], "Row", "/a", &item, 1u);
    app.home_count = 1u;
    wait_ms(16u);
    wait_ms(400u);
    EXPECT(!strcmp(app.ambient, "/art/1"), "the focused title's");
    mpx_app_open_item(&app, &item);
    wait_ms(16u);
    EXPECT(!strcmp(app.ambient, "/art/1"), "which its page keeps");
    MpxCatalogItem other = title(MPX_ITEM_MOVIE, "2", "Second");
    strcpy(other.art, "/art/2");
    mpx_app_open_item(&app, &other);
    wait_ms(16u);
    EXPECT(!strcmp(app.ambient, "/art/2") && app.ambient_last[0] == '\0',
           "another's page has its own at once: %s after %s", app.ambient,
           app.ambient_last);
    other.art[0] = '\0';
    strcpy(other.rating_key, "3");
    mpx_app_open_item(&app, &other);
    wait_ms(16u);
    EXPECT(app.ambient[0] == '\0', "or none");
  }
}

static void test_offline_label(void) {
  start_demo(MPX_TIER_4);
  press(MPX_BTN_LEFT);
  press(MPX_BTN_UP);
  press(MPX_BTN_UP);
  press(MPX_BTN_ACCEPT);
  render("offline profile");
  EXPECT(says("Offline Demo"), "the offline catalog names itself as one");
}

/* ---- Buttons per platform --------------------------------------------------- */

static void test_hints(void) {
  static const struct {
    MpxPad pad;
    const char *confirm, *menu;
  } pads[] = {{MPX_PAD_XBOX, "A", "Menu"},
              /* A button called Options, so what it does says More on all. */
              {MPX_PAD_PLAYSTATION, MPX_ICON_CROSS, "Options"},
              {MPX_PAD_PLAYSTATION_START, MPX_ICON_CROSS, "START"},
              {MPX_PAD_SWITCH, "A", "+"},
              {MPX_PAD_GAMECUBE, "A", "Y"},
              {MPX_PAD_WII, "A", "HOME"},
              {MPX_PAD_DREAMCAST, "A", "Y"}};
  for (size_t t = 0u; t < TIERS; ++t)
    for (size_t p = 0u; p < sizeof(pads) / sizeof(pads[0]); ++p) {
      start_demo(tiers[t]);
      app.pad = pads[p].pad;
      render("home hints");
      const MpxDrawCmd *confirm = NULL, *menu = find_text(pads[p].menu),
                       *label = find_text("More");
      /* The last A on the page: the profile's initial is one too. */
      for (size_t i = 0u; i < list.cmd_count; ++i)
        if (!strcmp(run_text(&list.cmds[i]), pads[p].confirm))
          confirm = &list.cmds[i];
      EXPECT(confirm != NULL && menu != NULL && label != NULL &&
                 confirm->rect.y == menu->rect.y &&
                 confirm->rect.x < menu->rect.x,
             "pad %u prints its own buttons on one line", (unsigned)p);
    }
}

/* The hint on the same line as Back. */
static bool hinted(const char *text) {
  const MpxDrawCmd *back = find_text("Back");
  for (size_t i = 0u; back != NULL && i < list.cmd_count; ++i)
    if (list.cmds[i].type == MPX_DRAW_GLYPH_RUN &&
        list.cmds[i].rect.y == back->rect.y &&
        !strcmp(run_text(&list.cmds[i]), text))
      return true;
  return false;
}

/* The longest line of hints there is. On a CRT, settings give way: they have a
 * button on screen. Nothing else may be dropped for want of room. */
static void test_skip_hints(void) {
  static const MpxMarker markers[] = {{MPX_MARKER_INTRO, 0u, 1500000u},
                                      {MPX_MARKER_CREDITS, 0u, 1500000u}};
  static const char *const labels[] = {"Skip Intro", "Skip Credits"};
  for (size_t t = 0u; t < TIERS; ++t)
    for (int pad = MPX_PAD_XBOX; pad <= MPX_PAD_WII_CLASSIC; ++pad)
      for (size_t m = 0u; m < 2u; ++m) {
        start_demo(tiers[t]);
        app.pad = (MpxPad)pad;
        app.screen = MPX_SCREEN_PLAYER;
        app.marker_count = 1u;
        app.markers[0] = markers[m];
        render("skip hints");
        EXPECT(hinted(labels[m]) && hinted("Skip") &&
                   (hinted("Settings") || tiers[t] == MPX_TIER_4),
               "pad %d, tier %u: confirm says %s and the rest fits", pad,
               (unsigned)tiers[t], labels[m]);
      }
}

/* ---- Text and pictures a server sends --------------------------------------- */

static void test_titles_of_other_languages(void) {
  static const struct {
    const char *title, *drawn;
  } names[] = {
      /* The letter, and then its accent. */
      {"Am\xC3\xA9lie", "Ame\xEE\x84"},
      {"\xC5\x81\xC3\xB8", "\xC5\x81\xC3\xB8"},
      {"Щит", "Щит"},
      {"Ζορμπάς", "Ζορμπάς"},
      {"\xF0\x9F\x8E\x84 Christmas", "Christmas"}};
  for (size_t t = 0u; t < TIERS; ++t)
    for (size_t n = 0u; n < sizeof(names) / sizeof(names[0]); ++n) {
      start_live(tiers[t]);
      const MpxCatalogItem item =
          title(MPX_ITEM_MOVIE, "1", names[n].title);
      fill(&app.home[0], "Row", "/r", &item, 1u);
      app.home_count = 1u;
      render("a title from abroad");
      EXPECT(says_start(names[n].drawn), "'%s' reads '%s', tier %u",
             names[n].title, names[n].drawn, (unsigned)tiers[t]);
    }
  /* Every accented letter is as wide as its plain one, and a script without
   * letters here holds its place with a box in every size. */
  for (uint32_t cp = 0xC0u; cp < 0x180u; ++cp) {
    uint32_t spelled[MPX_FONT_SPELLING_MAX];
    EXPECT(mpx_font_spell(cp, spelled) > 0u, "U+%04X is drawn", (unsigned)cp);
  }
  static const uint8_t sizes[] = {20, 23, 26, 28, 39, 43, 65};
  for (size_t i = 0u; i < sizeof(sizes); ++i)
    EXPECT(mpx_measure_text_px(MPX_TIER_2, "\xE5\x8D\x83", sizes[i]) >
               sizes[i] / 3,
           "a box at %u px", (unsigned)sizes[i]);
}

/* The lines a summary was broken into, top to bottom, as they were drawn. */
static size_t lines_of(const char *start, char out[8][256]) {
  size_t n = 0u;
  int16_t x = 0, y = 0;
  for (size_t i = 0u; i < list.cmd_count && n < 8u; ++i) {
    const MpxDrawCmd *cmd = &list.cmds[i];
    const char *text = run_text(cmd);
    const bool first = n == 0u && !strncmp(text, start, strlen(start));
    if (cmd->type != MPX_DRAW_GLYPH_RUN ||
        !(first || (n > 0u && cmd->rect.x == x && cmd->rect.y > y &&
                    cmd->rect.y <= y + 40)))
      continue;
    x = cmd->rect.x;
    y = cmd->rect.y;
    snprintf(out[n++], 256u, "%s", text);
  }
  return n;
}

/* A person without a photo shows their initial, in whatever alphabet. */
static void test_initials(void) {
  static const char *const people[][2] = {
      {"щедрин", "Щ"}, {"ђорђе", "Ђ"},   {"θόδωρος", "Θ"}, {"արամ", "Ա"},
      {"ვახტანგ", "ვ"}, {"Đặng", "Đ"},   {"Ưng", "Ư"},     {"émile", "E"},
      {"Øystein", "Ø"}, {"髙橋", "髙"}};
  for (size_t i = 0u; i < sizeof(people) / sizeof(people[0]); ++i) {
    start_live(MPX_TIER_2);
    MpxCatalogItem item = title(MPX_ITEM_MOVIE, "1", people[i][0]);
    item.poster[0] = item.thumb[0] = item.art[0] = '\0';
    fill(&app.home[0], "Row", "/r", &item, 1u);
    app.home[0].list.shape = MPX_SHAPE_AVATAR;
    app.home_count = 1u;
    render("a person without a photo");
    EXPECT(find_text(people[i][1]) != NULL, "%s is %s", people[i][0],
           people[i][1]);
  }
}

/* Two accents on a capital do not run into a letter of the line above. */
static void test_tall_lines(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    int apart[2] = {0, 0};
    for (size_t i = 0u; i < 2u; ++i) {
      start_live(tiers[t]);
      app.panel_item = title(MPX_ITEM_MOVIE, "1", "Tideline");
      app.panel_item.summary[0] = '\0';
      for (size_t word = 0u; word < 24u; ++word)
        strcat(app.panel_item.summary, i == 0u ? "gjpqy Xem " : "gjpqy ẤẾ ");
      const MpxCatalogItem behind = title(MPX_ITEM_MOVIE, "1", "Tideline");
      fill(&app.home[0], "Row", "/r", &behind, 1u);
      app.home_count = 1u;
      app.panel_depth = 1u;
      app.panel[0] = (MpxPanelLevel){.kind = MPX_PANEL_SUMMARY};
      render("a summary of two lines");
      const MpxDrawCmd *above = NULL;
      for (size_t c = 0u; c < list.cmd_count && apart[i] == 0; ++c) {
        const MpxDrawCmd *cmd = &list.cmds[c];
        if (strstr(run_text(cmd), "gjpqy") == NULL)
          continue;
        if (above != NULL)
          apart[i] = cmd->rect.y + cmd->rect.h / 2 +
                     cmd->data.glyph_run.drop - above->rect.y -
                     above->rect.h / 2 - above->data.glyph_run.drop;
        above = cmd;
      }
    }
    EXPECT(apart[1] > apart[0] && apart[1] <= apart[0] + 10,
           "tall capitals move down a little: %d, %d, tier %u", apart[0],
           apart[1], (unsigned)tiers[t]);
  }
}

static void test_wrapping(void) {
  static const char *const never_first[] = {
      "\u3001", "\u3002", "\uff0c", "\uff01", "\uff1f", "\u300d", "\u300f",
      "\u30fc", "\u3063", "\u30e3", "\u30fb", "\uff09"};
  static const char *const never_last[] = {"\u300c", "\u300e", "\uff08"};
  static const char *const texts[] = {
      /* Punctuation everywhere, so that every width meets some. */
      "\u300c\u3042\u3063\u300d\u3001\u30fc\u6f22\uff01\u300e\u5b57\u300f\uff08"
      "\u30ad\u30e3\uff09\u3002\u300c\u732b\u300d\u30fb\u72ac\uff1f\u5c71\u5ddd"
      "\u8349\u6728\u3001\u82b1\u9ce5\u98a8\u6708\u300c\u96ea\u300d\u3002\u6d77",
      "\u4e00\u4ee3\u5927\u4fa0\u674e\u6155\u767d\u6709\u9000\u51fa\u6c5f\u6e56"
      "\u4e4b\u610f\uff0c\u6258\u4ed8\u7ea2\u989c\u77e5\u5df1\u4fde\u79c0\u83b2"
      "\u5c06\u81ea\u5df1\u7684\u9752\u51a5\u5251\u5e26\u5230\u4eac\u57ce\uff0c"
      "\u4f5c\u4e3a\u793c\u7269\u9001\u7ed9\u8d1d\u52d2\u7237\u3002",
      "\uc804\uc6d0 \ubc31\uc218\ub85c \uc0b4 \uae38 \ub9c9\ub9c9\ud558\uc9c0\ub9cc "
      "\uc0ac\uc774\ub294 \uc88b\uc740 \uae30\ud0dd \uac00\uc871. \uc7a5\ub0a8 "
      "\uae30\uc6b0\uc5d0\uac8c \uba85\ubb38\ub300\uc0dd \uce5c\uad6c\uac00"};
  size_t broken = 0u;
  for (size_t t = 0u; t < TIERS; ++t)
    for (size_t k = 0u; k < 3u; ++k)
      for (size_t pad = 0u; pad < 12u; ++pad) {
        start_live(tiers[t]);
        MpxCatalogItem item = title(MPX_ITEM_MOVIE, "1", "Tideline");
        memset(item.summary, 'i', pad);
        mpx_copy_text(item.summary + pad, sizeof(item.summary) - pad, texts[k]);
        fill(&app.home[0], "Row", "/r", &item, 1u);
        app.home_count = 1u;
        app.panel_item = item;
        app.panel_depth = 1u;
        app.panel[0] = (MpxPanelLevel){.kind = MPX_PANEL_SUMMARY};
        render("a wrapped summary");
        char start[32], line[8][256];
        /* The panel is drawn last, so look for its copy of the text. */
        mpx_copy_text(start, pad > 0u ? pad + 1u : 13u, item.summary);
        size_t n = 0u;
        for (size_t i = list.cmd_count; i-- > 0u && n == 0u;)
          if (!strncmp(run_text(&list.cmds[i]), start, strlen(start)) &&
              list.cmds[i].layer == 8u) {
            const size_t count = list.cmd_count;
            memmove(&list.cmds[0], &list.cmds[i],
                    (count - i) * sizeof(list.cmds[0]));
            list.cmd_count = count - i;
            n = lines_of(start, line);
          }
        EXPECT(n >= 2u, "text %zu takes several lines, tier %u (%zu)", k,
               (unsigned)tiers[t], n);
        char joined[1024] = "", want[1024];
        for (size_t l = 0u; l < n; ++l) {
          ++broken;
          for (size_t c = 0u; c < sizeof(never_first) / sizeof(char *); ++c)
            EXPECT(l == 0u || strncmp(line[l], never_first[c], 3u) != 0,
                   "no line starts with '%s': %s", never_first[c], line[l]);
          const size_t len = strlen(line[l]);
          for (size_t c = 0u; c < 3u; ++c)
            EXPECT(l + 1u == n || len < 3u ||
                       strcmp(line[l] + len - 3u, never_last[c]) != 0,
                   "no line ends with '%s': %s", never_last[c], line[l]);
          strcat(joined, line[l]);
          if (k == 2u && l + 1u < n)
            strcat(joined, " "); /* Korean breaks only between words. */
        }
        /* China's shapes are marked in what is drawn. Take the marks away. */
        size_t w = 0u;
        for (const char *p = joined; *p != '\0';) {
          uint32_t cp = mpx_utf8_next(&p, joined + strlen(joined));
          cp = cp >= MPX_CJK_CHINA ? cp & 0xFFFFu : cp;
          if (cp < 0x80u) {
            want[w++] = (char)cp;
          } else {
            want[w++] = (char)(0xE0u | cp >> 12);
            want[w++] = (char)(0x80u | (cp >> 6 & 63u));
            want[w++] = (char)(0x80u | (cp & 63u));
          }
        }
        want[w] = '\0';
        EXPECT(n == 8u || !strcmp(want, item.summary), "nothing is lost: %s",
               want);
      }
  EXPECT(broken > 200u, "%zu lines", broken);
}

/* Cut at a whole letter, with the ellipsis, and no bracket left open. */
static void test_cutting(void) {
  static const char name[] = "\u5287\u5834\u7248\u300c\u9b3c\u6ec5\u306e\u5203"
                             "\u300d\u7121\u9650\u5217\u8eca\u7de8";
  for (size_t t = 0u; t < TIERS; ++t)
    for (int16_t w = 60; w < 460; w = (int16_t)(w + 3)) {
      EXPECT(mpx_drawlist_reset(&list, tiers[t]) == MPX_OK &&
                 mpx_draw_glyph_run_ellipsized(
                     &list, (MpxRect){100, 100, w, 40}, name, 0xFFFFFFFFu, 20u,
                     MPX_ALIGN_LEFT, 0u) == MPX_OK,
             "a name in %d px", w);
      const char *drawn = run_text(&list.cmds[0]);
      const size_t len = strlen(drawn);
      EXPECT(mpx_measure_text_px(tiers[t], drawn, 20u) <= w, "it fits %d px", w);
      if (!strcmp(drawn, name))
        continue;
      EXPECT(len % 3u == 0u && !strncmp(drawn, name, len - 3u) &&
                 !strcmp(drawn + len - 3u, "\xE2\x80\xA6") &&
                 (len < 6u || strncmp(drawn + len - 6u, "\u300c", 3u) != 0),
             "whole letters, then an ellipsis: %s", drawn);
    }
}

/* A picture that did not load leaves the title in its place, for good. */
static void test_artwork_that_failed(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    MpxCatalogItem item = title(MPX_ITEM_MOVIE, "1", "Tideline");
    strcpy(item.poster, "/gone.jpg");
    fill(&app.home[0], "Row", "/r", &item, 1u);
    app.home_count = 1u;
    render("artwork on its way");
    size_t before = 0u, after = 0u;
    for (size_t i = 0u; i < list.cmd_count; ++i)
      before += !strcmp(run_text(&list.cmds[i]), "Tideline");
    EXPECT(app.want_count > 0u, "the poster is asked for");
    app.art[0] = (MpxArtSlot){.hash = app.wants[0].hash};
    render("artwork that failed");
    for (size_t i = 0u; i < list.cmd_count; ++i)
      after += !strcmp(run_text(&list.cmds[i]), "Tideline");
    EXPECT(tiers[t] == MPX_TIER_4 ? after == before : after == before + 1u,
           "the tile names itself, tier %u (%zu, %zu)", (unsigned)tiers[t],
           before, after);
  }
}

static const MpxDrawCmd *find_logo(void) {
  for (size_t i = 0u; i < list.cmd_count; ++i)
    if (list.cmds[i].type == MPX_DRAW_TEXTURE_QUAD &&
        list.cmds[i].data.texture_quad.texture_id == MPX_APP_ART_FIRST_ID)
      return &list.cmds[i];
  return NULL;
}

/* A title is its logo once that is there, and its name until then, without one,
 * and on a CRT. Nothing under it moves when the logo arrives. */
static void test_title_logo(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    MpxCatalogItem items[2] = {title(MPX_ITEM_MOVIE, "1", "Tideline"),
                               title(MPX_ITEM_MOVIE, "2", "Harbor")};
    for (size_t i = 0u; i < 2u; ++i) {
      strcpy(items[i].metadata, "2024");
      snprintf(items[i].logo, sizeof(items[i].logo), "/logo/%zu", i);
    }
    fill(&app.home[0], "Row", "/r", items, 2u);
    app.home[0].list.shape = MPX_SHAPE_STILL;
    app.home_count = 1u;
    /* Tiles with a picture do not name themselves. */
    render("a logo on its way");
    const int16_t facts = find_text("2024")->rect.y;
    const MpxArtWant *wanted[2] = {NULL, NULL};
    for (size_t i = 0u; i < app.want_count; ++i)
      if (app.wants[i].form == MPX_ART_TITLE)
        wanted[!strcmp(app.wants[i].path, "/logo/1")] = &app.wants[i];
    EXPECT(says("Tideline"), "the name is there from the start");
    if (tiers[t] == MPX_TIER_4) {
      EXPECT(wanted[0] == NULL && wanted[1] == NULL, "a CRT asks for no logo");
      continue;
    }
    EXPECT(wanted[0] != NULL && wanted[1] != NULL,
           "asks for its logo and the next one");
    if (wanted[0] == NULL)
      continue;
    const uint32_t hash = wanted[0]->hash;
    const uint16_t most_w = wanted[0]->w, most_h = wanted[0]->h;
    size_t names = 0u, left = 0u;
    for (size_t i = 0u; i < list.cmd_count; ++i)
      names += !strcmp(run_text(&list.cmds[i]), "Tideline");
    app.art[0] = (MpxArtSlot){.hash = hash,
                              .ready = true,
                              .ready_ms = app.now_ms,
                              .w = (uint16_t)(most_w / 2u),
                              .h = (uint16_t)(most_h / 2u)};
    wait_ms(1000u);
    render("a logo");
    for (size_t i = 0u; i < list.cmd_count; ++i)
      left += !strcmp(run_text(&list.cmds[i]), "Tideline");
    const MpxDrawCmd *logo = find_logo();
    EXPECT(logo != NULL && logo->rect.w == most_w / 2 &&
               logo->rect.h == most_h / 2 && (logo->color & 0xFFu) == 255u &&
               left + 1u == names,
           "the logo at its own size, in place of the name");
    EXPECT(find_text("2024")->rect.y == facts &&
               (logo == NULL || logo->rect.y + logo->rect.h < facts),
           "standing over the facts, which stay");
    app.art[0].ready = false;
    render("a logo that failed");
    EXPECT(find_logo() == NULL && says("Tideline") &&
               find_text("2024")->rect.y < facts,
           "one that cannot be shown leaves the name in its usual place");
  }
}

/* ---- Artwork memory --------------------------------------------------------- */

/* The most a page asks for at once must fit the smallest texture pool of its
 * tier, or tiles on screen would push each other out forever. */
static void test_artwork_budget(void) {
  static const struct {
    MpxTier tier;
    size_t bytes, largest;
  } pools[] = {{MPX_TIER_4, MPX_ART_POOL_SD, 240u * 136u * 4u},
               {MPX_TIER_3, MPX_ART_POOL_HD, 640u * 360u * 4u},
               {MPX_TIER_2, MPX_ART_POOL_FHD, 960u * 540u * 4u}};
  static const MpxTileShape shapes[] = {MPX_SHAPE_POSTER, MPX_SHAPE_STILL,
                                        MPX_SHAPE_AVATAR};
  for (size_t p = 0u; p < 3u; ++p) {
    size_t worst = 0u, most = 0u;
    for (size_t s = 0u; s < 3u + 1u; ++s) {
      start_live(pools[p].tier);
      const bool grid = s == 3u;
      MpxCatalogItem item = title(MPX_ITEM_MOVIE, "1", "One");
      if (grid) {
        app.screen = MPX_SCREEN_LIST;
        mpx_list_init(&app.grid.list, app.grid.items, MPX_APP_GRID_ITEMS,
                      MPX_APP_GRID_PAGE, MPX_SHAPE_POSTER, "All");
        app.grid.list.total = MPX_APP_GRID_ITEMS;
        app.grid.list.load = MPX_LOAD_READY;
      } else {
        fill(&app.home[0], "Row", "/r", &item, 1u);
        app.home[0].list.shape = shapes[s];
        app.home[0].list.total = MPX_APP_SHELF_ITEMS;
        app.home_count = 1u;
      }
      for (uint32_t i = 0u; i < MPX_APP_GRID_ITEMS; ++i) {
        snprintf(item.poster, sizeof(item.poster), "/p/%u", (unsigned)i);
        snprintf(item.thumb, sizeof(item.thumb), "/t/%u", (unsigned)i);
        snprintf(item.art, sizeof(item.art), "/a/%u", (unsigned)i);
        snprintf(item.logo, sizeof(item.logo), "/l/%u", (unsigned)i);
        if (grid)
          mpx_list_put(&app.grid.list, app.grid.items, i, &item);
        else if (i < MPX_APP_SHELF_ITEMS)
          mpx_list_put(&app.home[0].list, app.home[0].items, i, &item);
      }
      wait_ms(16u);
      render("artwork page");
      size_t bytes = 0u;
      for (size_t i = 0u; i < app.want_count; ++i) {
        size_t one = (size_t)app.wants[i].w * app.wants[i].h * 4u;
        EXPECT(one <= pools[p].largest, "%ux%u fits the decode buffer",
               app.wants[i].w, app.wants[i].h);
        bytes += one;
      }
      EXPECT(app.want_count > 1u, "the page asks for its artwork");
      worst = bytes > worst ? bytes : worst;
      most = app.want_count > most ? app.want_count : most;
    }
    printf("  tier %u artwork: up to %zu pictures, %zu KiB of %zu KiB\n",
           (unsigned)pools[p].tier, most, worst / 1024u,
           pools[p].bytes / 1024u);
    /* Twice over, so leaving a page and coming back finds it still there. */
    EXPECT(worst + worst / 4u <= pools[p].bytes &&
               most <= mpx_app_art_slots(pools[p].tier),
           "a page's artwork fits the texture pool");
  }
}

/* ---- Loader ---------------------------------------------------------------- */

typedef struct Server {
  unsigned requests;
  unsigned rows_asked_max;
  const char *tune;    /* Body of a tune's answer. */
  bool unauthorized, down, together_down, resources_down;
  bool grid_down, dvrs_down;
  bool unknown; /* Title 3 and the third page are nothing that can be shown here. */
  char last[768];
  char log[64][160]; /* METHOD path */
  size_t logged;
} Server;

static size_t count_requests(const Server *server, const char *part) {
  size_t n = 0u;
  for (size_t i = 0u; i < server->logged; ++i)
    n += strstr(server->log[i], part) != NULL;
  return n;
}

static void put_row(char *body, size_t cap, size_t *len, const char *type,
                    unsigned key, const char *name) {
  int n = snprintf(body + *len, cap - *len,
                   "%s{\"ratingKey\":\"%u\",\"type\":\"%s\",\"title\":\"%s "
                   "%u\",\"duration\":6000000,\"thumb\":\"/t/%u\"}",
                   body[*len - 1u] == '[' ? "" : ",", key, type, name, key, key);
  *len += n > 0 ? (size_t)n : 0u;
}

static bool is_unknown(const Server *server, unsigned index) {
  return server->unknown && (index == 2u || index / MPX_APP_GRID_PAGE == 2u);
}

/* A server with a 900-title library, one friend's room and a tuner. */
static MpxStatus serve(void *ctx, const char *method, const char *url,
                       const char *headers, const uint8_t *body, size_t body_len,
                       uint8_t *out, size_t cap, MpxHttpResponse *resp) {
  Server *server = ctx;
  (void)headers;
  (void)body;
  (void)body_len;
  ++server->requests;
  mpx_copy_text(server->last, sizeof(server->last), url);
  const char *path = strstr(url, "://");
  path = path != NULL ? strchr(path + 3, '/') : NULL;
  if (path == NULL)
    return MPX_ERR_INVALID_ARG;
  if (server->logged < 64u)
    snprintf(server->log[server->logged++], sizeof(server->log[0]), "%s %.140s",
             method, path);
  if (server->down)
    return MPX_ERR_IO;
  char *text = (char *)out;
  const char *json = NULL;
  *resp = (MpxHttpResponse){.status_code = 200u, .date_unix_s = 1798059000u};
  if (server->unauthorized) {
    resp->status_code = 401u;
    return MPX_OK;
  }
  const char *start = strstr(path, "X-Plex-Container-Start=");
  const char *size = strstr(path, "X-Plex-Container-Size=");
  unsigned from = 0u, count = 0u;
  if (start != NULL)
    (void)sscanf(start, "X-Plex-Container-Start=%u", &from);
  if (size != NULL)
    (void)sscanf(size, "X-Plex-Container-Size=%u", &count);
  if (count > server->rows_asked_max && !strstr(path, "/livetv/"))
    server->rows_asked_max = count;

  if (!strncmp(path, "/library/sections?", 18) ||
      !strcmp(path, "/library/sections"))
    json = "{\"MediaContainer\":{\"Directory\":["
           "{\"key\":\"1\",\"type\":\"movie\",\"title\":\"Movies\"},"
           "{\"key\":\"2\",\"type\":\"show\",\"title\":\"TV Shows\","
           "\"language\":\"uk-UA\"},"
           "{\"key\":\"3\",\"type\":\"artist\",\"title\":\"Music\"}]}}";
  else if (strstr(path, "includeMeta=1") != NULL) {
    size_t len = (size_t)snprintf(
        text, cap, "{\"MediaContainer\":{\"size\":0,\"Meta\":{\"Type\":["
                   "{\"type\":\"movie\",\"Filter\":[");
    for (unsigned i = 0u; i < 28u; ++i)
      len += (size_t)snprintf(
          text + len, cap - len,
          "%s{\"filter\":\"f%u\",\"filterType\":\"string\",\"title\":"
          "\"Filter %u\",\"key\":\"/library/sections/1/f%u\"}",
          i > 0u ? "," : "", i, i + 1u, i);
    len += (size_t)snprintf(text + len, cap - len, "]}]}}}");
    resp->body_len = len;
    return MPX_OK;
  } else if ((strstr(path, "actor=5&") != NULL ||
              strstr(path, "actor=60&") != NULL ||
              strstr(path, "actor=61&") != NULL) &&
             !strncmp(path, "/library/sections/", 18)) {
    /* 5 is in two shows and no film, 60 in three episodes, 61 in nothing. */
    const bool shows = strstr(path, "actor=5&") != NULL &&
                       strstr(path, "type=2&") != NULL,
               guest = strstr(path, "actor=60&") != NULL &&
                       strstr(path, "type=4&") != NULL;
    const unsigned all = path[18] != '2' ? 0u : shows ? 2u : guest ? 3u : 0u;
    size_t len = (size_t)snprintf(
        text, cap, "{\"MediaContainer\":{\"totalSize\":%u,\"Metadata\":[", all);
    for (unsigned i = from; i < from + count && i < all; ++i)
      put_row(text, cap, &len, shows ? "show" : "episode", 500u + i,
              shows ? "Show" : "Part");
    len += (size_t)snprintf(text + len, cap - len, "]}}");
    resp->body_len = len;
    return MPX_OK;
  } else if (!strncmp(path, "/library/sections/", 18) &&
             strstr(path, "/categories?") != NULL) {
    /* 1 has 70, and the answer with more than 20 does not fit. 2 sends all it has,
     * whatever is asked, in Ukrainian. */
    static const char *const english[] = {"4-Koma manga", "ACTION", "Air force",
                                          "Angst", "Mystery", "Comedy", "Science fiction"};
    static const char *const other[] = {"Бойовик", "Драма", "Комедія", "Трилер",
                                        "Фантастика", "Жахи", "Аніме"};
    const bool first = path[18] == '1';
    const unsigned all = first ? 70u : 7u;
    if (first && count > 20u)
      return MPX_ERR_BUFFER_TOO_SMALL;
    size_t len = (size_t)snprintf(
        text, cap, "{\"MediaContainer\":{\"totalSize\":%u,\"Directory\":[", all);
    const unsigned begin = first ? from : 0u, end = first ? from + count : all;
    for (unsigned i = begin; i < end && i < all; ++i) {
      char name[40];
      snprintf(name, sizeof(name), "%s",
               !first                ? other[i]
               : i < 4u              ? english[i]
               : i == 30u || i == 50u || i == 69u ? english[i == 30u   ? 4
                                                            : i == 50u ? 5
                                                                       : 6]
                                     : "Between");
      len += (size_t)snprintf(
          text + len, cap - len,
          "%s{\"key\":\"/library/sections/%c/all?genre=%u\",\"type\":\"directory\","
          "\"title\":\"%s\",\"thumb\":\"/c/%u\"}",
          i > begin ? "," : "", path[18], i + 1u, name, i);
    }
    len += (size_t)snprintf(text + len, cap - len, "]}}");
    resp->body_len = len;
    return MPX_OK;
  } else if (!strncmp(path, "/library/sections/1/all", 23)) {
    size_t len = (size_t)snprintf(
        text, cap, "{\"MediaContainer\":{\"totalSize\":900,\"Metadata\":[");
    for (unsigned i = from; i < from + count && i < 900u; ++i)
      put_row(text, cap, &len, is_unknown(server, i) ? "station" : "movie", i + 1u,
              "Movie");
    len += (size_t)snprintf(text + len, cap - len, "]}}");
    resp->body_len = len;
    return MPX_OK;
  } else if (!strncmp(path, "/library/collections/70/children", 32) ||
           !strncmp(path, "/library/collections/71/children", 32) ||
           !strncmp(path, "/library/metadata/60/children", 29) ||
           !strncmp(path, "/library/metadata/62/allLeaves", 30)) {
    /* 70: 130 titles, of which the first twenty are shows. 71: three shows. 60: a
     * book of a hundred half hours, heard up to the 81st. 62: an artist's songs. */
    const unsigned what = path[9] == 'c' ? (path[22] == '1' ? 71u : 70u)
                                         : (path[19] == '0' ? 60u : 62u);
    const unsigned all = what == 70u ? 130u : what == 71u ? 3u : 100u;
    size_t len = (size_t)snprintf(
        text, cap, "{\"MediaContainer\":{\"totalSize\":%u,\"Metadata\":[", all);
    for (unsigned i = from; i < from + count && i < all; ++i)
      len += (size_t)snprintf(
          text + len, cap - len,
          "%s{\"ratingKey\":\"%u\",\"type\":\"%s\",\"title\":\"Title %u\","
          "\"duration\":%u,\"viewOffset\":%u}",
          i > from ? "," : "", what * 1000u + i,
          what == 71u || (what == 70u && i < 20u) ? "show"
          : what == 70u                          ? "movie"
                                                 : "track",
          i + 1u, what == 62u ? 180000u : 1800000u,
          what == 60u && i == 80u ? 600000u : 0u);
    len += (size_t)snprintf(text + len, cap - len, "]}}");
    if (len >= cap)
      return MPX_ERR_BUFFER_TOO_SMALL;
    resp->body_len = len;
    return MPX_OK;
  } else if (!strncmp(path, "/library/sections/1/firstCharacter", 34))
    json = "{\"MediaContainer\":{\"Directory\":["
           "{\"key\":\"A\",\"size\":400,\"title\":\"A\"},"
           "{\"key\":\"M\",\"size\":500,\"title\":\"M\"}]}}";
  else if (!strncmp(path, "/hubs/continueWatching/items", 28))
    json = "{\"MediaContainer\":{\"size\":1,\"totalSize\":1,\"Metadata\":["
           "{\"ratingKey\":\"5\",\"type\":\"movie\",\"title\":\"Half Seen\","
           "\"duration\":6000000,\"viewOffset\":1200000}]}}";
  else if (!strncmp(path, "/hubs?", 6))
    json = "{\"MediaContainer\":{\"Hub\":["
           "{\"key\":\"/hubs/continueWatching/items\",\"type\":\"mixed\","
           "\"title\":\"Continue Watching\",\"size\":1,"
           "\"hubIdentifier\":\"continueWatching\"},"
           "{\"key\":\"/hubs/home/recentlyAdded?type=1\",\"type\":\"movie\","
           "\"title\":\"Recently Added Movies\",\"size\":2,"
           "\"hubIdentifier\":\"home.movies.recent\"}]}}";
  else if (!strncmp(path, "/hubs/home/recentlyAdded", 24)) {
    size_t len = (size_t)snprintf(
        text, cap, "{\"MediaContainer\":{\"totalSize\":2,\"Metadata\":[");
    for (unsigned i = from; i < 2u; ++i)
      put_row(text, cap, &len, "movie", i + 61u, "New");
    len += (size_t)snprintf(text + len, cap - len, "]}}");
    resp->body_len = len;
    return MPX_OK;
  } else if (!strncmp(path, "/hubs/search?", 13))
    json = "{\"MediaContainer\":{\"Hub\":[{\"type\":\"movie\",\"Metadata\":["
           "{\"ratingKey\":\"41\",\"type\":\"movie\",\"title\":\"Alpha\"}]},"
           "{\"type\":\"actor\",\"Directory\":["
           "{\"tag\":\"Nobody\",\"key\":\"/library/sections/1/all?x=/../y\"},"
           "{\"tag\":\"Ana Reyes\",\"librarySectionTitle\":\"Movies\","
           "\"key\":\"/library/sections/1/all?actor=161\"},"
           "{\"tag\":\"Tom Okafor\",\"librarySectionTitle\":\"Movies\","
           "\"key\":\"/library/sections/1/all?actor=170\"},"
           "{\"tag\":\"Tom Okafor\",\"librarySectionTitle\":\"TV Shows\","
           "\"thumb\":\"/people/170\","
           "\"key\":\"/library/sections/2/all?actor=170\"},"
           "{\"tag\":\"Tom Okafor\",\"librarySectionTitle\":\"TV Shows\","
           "\"key\":\"/library/sections/2/all?actor=171\"}]}]}}";
  else if (!strncmp(path, "/rooms", 6)) {
    if (server->together_down)
      return MPX_ERR_TIMEOUT;
    json = "{\"rooms\":[{\"id\":\"r1\",\"title\":\"Tideline\",\"sourceUri\":"
           "\"server://pms/com.plexapp.plugins.library/library/metadata/77\","
           "\"createdBy\":7,"
           "\"users\":[{\"id\":7,\"title\":\"Maya\"},"
           "{\"id\":8,\"title\":\"Sam\"}]},"
           "{\"id\":\"r2\",\"title\":\"Gone\",\"sourceUri\":"
           "\"server://pms/com.plexapp.plugins.library/library/metadata/78\","
           "\"createdBy\":7,\"users\":[{\"id\":7,\"title\":\"Maya\"}]}]}";
  } else if (!strncmp(path, "/library/metadata/77?", 21))
    json = "{\"MediaContainer\":{\"size\":1,\"Metadata\":["
           "{\"ratingKey\":\"77\",\"type\":\"episode\",\"title\":\"Low Tide\","
           "\"duration\":1440000,\"summary\":\"The harbor empties.\","
           "\"thumb\":\"/still/77\",\"grandparentArt\":\"/art/7\","
           "\"librarySectionID\":2,\"contentRating\":\"TV-14\","
           "\"OnDeck\":{\"Metadata\":{\"ratingKey\":\"78\",\"type\":\"episode\","
           "\"title\":\"High Tide\",\"parentIndex\":2,\"index\":3}},"
           "\"Genre\":[{\"tag\":\"Drama\"},{\"tag\":\"Mystery\"}],"
           "\"Role\":[{\"id\":5,\"tag\":\"Tom Okafor\",\"role\":\"Captain\"},"
           "{\"id\":6,\"filter\":\"actor=60\",\"tag\":\"Priya Shah\"}]}]}}";
  else if (strstr(path, "/switch") != NULL)
    json = "{\"id\":9,\"title\":\"Kid\",\"authToken\":\"kid-token\"}";
  else if (!strncmp(path, "/api/v2/resources", 17)) {
    if (server->resources_down)
      return MPX_ERR_TIMEOUT;
    json = "[]";
  } else if (!strncmp(path, "/livetv/dvrs", 12) && strstr(path, "/tune"))
    json = server->tune;
  else if (!strncmp(path, "/livetv/dvrs", 12) && server->dvrs_down)
    return MPX_ERR_TIMEOUT;
  else if (!strncmp(path, "/livetv/dvrs", 12))
    json = "{\"MediaContainer\":{\"Dvr\":[{\"key\":\"12\",\"epgIdentifier\":"
           "\"tv.plex.providers.epg.xmltv:12\",\"lineup\":\"lineup://x\"}]}}";
  else if (!strncmp(path, "/livetv/epg/channels", 20))
    json = "{\"MediaContainer\":{\"Channel\":[{\"key\":\"ch-1\",\"title\":"
           "\"Open Ocean\",\"channelVcn\":\"11.4\",\"thumb\":"
           "\"https://logos.test/ocean.png\"}]}}";
  else if (strstr(path, "/grid?") != NULL &&
           strstr(path, "&channelGridKey=") == NULL)
    json = "{\"MediaContainer\":{\"Metadata\":[]}}"; /* Nothing for Home. */
  else if (strstr(path, "/grid?") != NULL) {
    if (server->grid_down)
      return MPX_ERR_TIMEOUT;
    json = "{\"MediaContainer\":{\"Metadata\":[{\"type\":\"movie\",\"title\":"
           "\"Reef\",\"Media\":[{\"beginsAt\":1798056000,\"endsAt\":"
           "1798069000}]}]}}";
  } else if (!strncmp(path, "/:/scrobble", 11)) {
    resp->status_code = server->tune != NULL ? 200u : 500u;
    return MPX_OK;
  } else {
    resp->status_code = 404u;
    return MPX_OK;
  }
  if (json == NULL || strlen(json) > cap)
    return MPX_ERR_BUFFER_TOO_SMALL;
  resp->body_len = strlen(json);
  memcpy(out, json, resp->body_len);
  return MPX_OK;
}

static MpxLoader loader;
static MpxPlexClient client;

static void connect_loader(Server *server, MpxTier tier) {
  static uint8_t io[65536];
  const MpxNetHal net = {.ctx = server, .http_request = serve};
  start(tier);
  EXPECT(mpx_plex_init(&client, net, (MpxStorageHal){0}, "http://plex.test",
                       "gc-01", io, sizeof(io)) == MPX_OK &&
             mpx_plex_set_endpoints(&client, "http://plex.test",
                                    "http://pms.test",
                                    "http://sync.test") == MPX_OK,
         "client");
  strcpy(client.token, "token");
  strcpy(client.account_token, "token");
  strcpy(client.machine_id, "pms");
  (void)mpx_app_set_screen(&app, MPX_SCREEN_HOME);
  mpx_loader_reset(&loader, &app, "http://together.test");
}

/* One frame of the runner. */
static MpxStatus step(Server *server, MpxLoaderEvent *event) {
  const unsigned before = server->requests;
  wait_ms(16u);
  render("while loading");
  MpxStatus st = mpx_loader_step(&loader, &client, &app, event);
  EXPECT(server->requests - before <= 3u, "a frame waits for %u requests",
         server->requests - before);
  return st;
}

static void settle(Server *server) {
  MpxLoaderEvent event = MPX_LOADER_NONE;
  for (int i = 0; i < 200 && event != MPX_LOADER_IDLE; ++i)
    EXPECT(step(server, &event) == MPX_OK, "loads");
  EXPECT(event == MPX_LOADER_IDLE, "comes to rest");
}

static void test_loader_home(void) {
  Server server = {0};
  connect_loader(&server, MPX_TIER_4);
  settle(&server);
  EXPECT(app.library_count == 3u && app.home_load == MPX_LOAD_READY &&
             app.has_live_tv && mpx_app_unix_s(&app) >= 1798059000u,
         "every library with something to play, a tuner, and the server's clock");
  EXPECT(app.home_count == 3u && app.home[0].items[0].type == MPX_ITEM_ROOM &&
             !strcmp(app.home[1].list.heading, "Continue Watching") &&
             !strcmp(app.home[2].list.heading, "Recently Added Movies"),
         "rooms, then Continue Watching once, then hubs (%zu shelves)",
         app.home_count);
  EXPECT(app.home[0].list.total == 1u &&
             !strcmp(app.home[0].items[0].title, "Tideline") &&
             !strcmp(app.home[0].items[0].thumb, "/still/77") &&
             !strcmp(app.home[0].items[0].art, "/art/7") &&
             app.home[0].items[0].type == MPX_ITEM_ROOM,
         "a room shows its episode's own pictures, and a room for a title that "
         "is gone is not offered");
  server.logged = 0u;
  wait_ms(25000u);
  settle(&server);
  EXPECT(count_requests(&server, "/rooms") == 1u &&
             count_requests(&server, "/library/metadata/77") == 0u &&
             !strcmp(app.home[0].items[0].thumb, "/still/77"),
         "looking for rooms again does not load what is already known");
  EXPECT(!strcmp(app.home[1].items[0].metadata, "1h 20m left"),
         "time left: %s", app.home[1].items[0].metadata);

  /* An unreachable room service takes nothing else away. */
  server = (Server){.together_down = true};
  connect_loader(&server, MPX_TIER_4);
  settle(&server);
  EXPECT(app.home_count == 2u && app.message[0] == '\0',
         "Home without Watch Together");

  /* A server that stops answering says so, and is asked again later. */
  server = (Server){.down = true};
  connect_loader(&server, MPX_TIER_4);
  MpxLoaderEvent event;
  EXPECT(step(&server, &event) == MPX_OK && app.message[0] != '\0',
         "an unreachable server is said, not returned");
  render("unreachable server");
  const unsigned asked = server.requests;
  (void)step(&server, &event);
  EXPECT(server.requests == asked, "and not hammered");
  server.down = false;
  wait_ms(6000u);
  settle(&server);
  EXPECT(app.home_count == 3u, "Home arrives when the server is back");

  /* A room that arrives takes the first place, and the last shelf goes. */
  server = (Server){.together_down = true};
  connect_loader(&server, MPX_TIER_4);
  settle(&server);
  while (app.home_count < MPX_APP_HOME_SHELVES) {
    app.home[app.home_count] = app.home[app.home_count - 1u];
    ++app.home_count;
  }
  app.home_row = MPX_APP_HOME_SHELVES - 1u;
  server.together_down = false;
  wait_ms(25000u);
  settle(&server);
  EXPECT(app.home_count == MPX_APP_HOME_SHELVES &&
             app.home[0].items[0].type == MPX_ITEM_ROOM &&
             mpx_app_focused_item(&app) != NULL,
         "a full Home keeps focus on a shelf (row %u of %zu)", app.home_row,
         app.home_count);

  server = (Server){.unauthorized = true};
  connect_loader(&server, MPX_TIER_4);
  EXPECT(step(&server, &event) == MPX_ERR_UNAUTHORIZED,
         "a refused token goes back to the runner");
}

/* ---- Nothing on screen moves ------------------------------------------------ */

static const char *focused_title(void) {
  const MpxCatalogItem *item = mpx_app_focused_item(&app);
  return item != NULL ? item->title : "";
}

/* Steps until it rests, with the same title in focus all the while. */
static void settle_still(Server *server, const char *title) {
  MpxLoaderEvent event = MPX_LOADER_NONE;
  for (int i = 0; i < 200 && event != MPX_LOADER_IDLE; ++i) {
    EXPECT(step(server, &event) == MPX_OK, "loads");
    EXPECT(!strcmp(focused_title(), title), "focus goes from '%s' to '%s'", title,
           focused_title());
  }
}

/* The first Home comes whole at its top, and a later one is there from the start. */
static void test_last_home(void) {
  Server server = {.together_down = true};
  connect_loader(&server, MPX_TIER_2);
  MpxLoaderEvent event = MPX_LOADER_NONE;
  bool shown = false;
  for (int i = 0; i < 200 && event != MPX_LOADER_IDLE; ++i) {
    (void)step(&server, &event);
    render("a first start");
    const bool first = says("Continue Watching"), next = says("Recently Added Movies");
    EXPECT(first == next, "the first two shelves come together");
    EXPECT(!shown || first, "and do not go again");
    shown = first;
  }
  EXPECT(shown, "Home is there");
  char kept[2][MPX_RECALL_HOME];
  for (size_t i = 0u; i < 2u; ++i) {
    const MpxShelf *top = mpx_loader_home_top(&loader, &app, i);
    EXPECT(mpx_home_write(&app, top, kept[i], 1024u) > 0u &&
               strlen(kept[i]) < 1024u,
           "shelf %zu fits on a memory card", i);
  }
  EXPECT(mpx_loader_home_top(&loader, &app, 2u) == NULL, "there is no third");
  MpxShelf named = *mpx_loader_home_top(&loader, &app, 0u);
  strcpy(named.items[0].title, "~Half Seen");
  for (size_t cap = 1u; cap < 1024u; ++cap) {
    char tight[1025];
    memset(tight, '#', sizeof(tight));
    EXPECT(mpx_home_write(&app, &named, tight, cap) < cap && tight[cap] == '#',
           "%zu bytes are enough for what it writes", cap);
  }
  char tilde[1024];
  (void)mpx_home_write(&app, &named, tilde, sizeof(tilde));

  connect_loader(&server, MPX_TIER_2);
  mpx_home_read(&app, kept[0]);
  mpx_home_read(&app, kept[1]);
  render("the next start");
  EXPECT(says("Continue Watching") && says("Recently Added Movies") &&
             says("Half Seen"),
         "the last Home is the first thing drawn");
  mpx_loader_start(&loader, &app, "http://together.test");
  settle_still(&server, "Half Seen");
  EXPECT(app.home_count == 2u && !app.home_pushed, "and is brought up to date (%zu)",
         app.home_count);

  app.home_count = 0u;
  mpx_home_read(&app, tilde);
  EXPECT(!strcmp(app.home[0].items[0].title, "~Half Seen"),
         "a title may begin like a shortened path");

  /* Somebody else's is not shown, and a damaged one does no harm. */
  start_live(MPX_TIER_2);
  app.home_count = 0u;
  strcpy(app.profile_name, "Another");
  mpx_home_read(&app, kept[0]);
  EXPECT(app.home_count == 0u, "another profile does not see it");
  start_live(MPX_TIER_2);
  for (size_t n = 0u; n < strlen(kept[0]); ++n) {
    char cut[1024];
    app.home_count = 0u;
    memcpy(cut, kept[0], n);
    cut[n] = '\0';
    mpx_home_read(&app, cut);
    render("half a Home");
  }
}

/* A room that is made while Home is open goes in over what the viewer sees. */
static void test_room_arrives(void) {
  Server server = {.together_down = true};
  connect_loader(&server, MPX_TIER_2);
  settle(&server);
  render("Home without rooms");
  const MpxRect before = find_text("Continue Watching")->rect;
  server.together_down = false;
  wait_ms(25000u);
  settle_still(&server, "Half Seen");
  render("Home with one");
  const MpxDrawCmd *after = find_text("Continue Watching");
  EXPECT(app.home[0].items[0].type == MPX_ITEM_ROOM && app.home_row == 1u &&
             after != NULL && after->rect.y == before.y,
         "nothing on screen moves for it");
  (void)mpx_app_set_screen(&app, MPX_SCREEN_SEARCH);
  (void)mpx_app_set_screen(&app, MPX_SCREEN_HOME);
  EXPECT(app.home_row == 0u, "the next look at Home begins with it");
}

/* A page that was open before shows what it had, and is then read again. */
static void test_known_pages(void) {
  static MpxKnownRows rows[24];
  static MpxKnownPage pages[3];
  Server server = {.together_down = true};
  connect_loader(&server, MPX_TIER_2);
  app.known = (MpxKnown){.rows = rows, .row_cap = 24u, .pages = pages, .page_cap = 3u};
  mpx_known_forget(&app);
  settle(&server);
  mpx_nav_open_library(&app, 0u);
  mpx_nav_set_tab(&app, MPX_TAB_LIBRARY);
  app.row = 2u;
  settle(&server);
  EXPECT(app.grid.list.total == 900u && focused_title()[0] != '\0', "a library");
  char first[MPX_APP_TITLE_MAX];
  strcpy(first, focused_title());
  const size_t letters = app.letter_count;
  (void)mpx_app_set_screen(&app, MPX_SCREEN_HOME);
  settle(&server);
  mpx_nav_open_library(&app, 0u);
  mpx_nav_set_tab(&app, MPX_TAB_LIBRARY);
  app.row = 2u;
  wait_ms(16u);
  render("the same library again");
  EXPECT(says(first) && says("900 items") && app.letter_count == letters &&
             letters > 0u,
         "its titles, how many there are, and the letters are there at once");
  server.logged = 0u;
  settle_still(&server, first);
  EXPECT(count_requests(&server, "/library/sections/1/all") > 0u,
         "and it is read again");

  /* Another sort waits for its answer behind what is there. */
  app.sort = 1u;
  mpx_nav_renew_grid(&app, 1u);
  render("a new sort");
  EXPECT(says(first) && says("900 items"), "the old tiles stay");
  settle(&server);
  EXPECT(app.grid.list.again == MPX_AGAIN_NO && app.grid.list.focus == 0u &&
             strstr(app.grid.list.path, "addedAt") != NULL && app.letter_count == 0u,
         "until the new ones take their place");

  /* A title's page, with its cast. */
  MpxCatalogItem item = title(MPX_ITEM_EPISODE, "77", "Low Tide");
  mpx_app_open_found(&app, &item);
  settle(&server);
  EXPECT(app.shelves[0].list.total == 2u, "a cast");
  (void)mpx_app_set_screen(&app, MPX_SCREEN_HOME);
  mpx_app_open_found(&app, &item);
  wait_ms(16u);
  render("the same title again");
  EXPECT(says("Cast") && says("Tom Okafor"), "its cast is there at once");
  press(MPX_BTN_DOWN);
  press(MPX_BTN_RIGHT);
  settle(&server);
  EXPECT(app.shelves[0].list.focus == 1u && app.row == 1u && !app.detail.again,
         "and focus stays while it is read again");
  mpx_loader_reset(&loader, &app, "http://together.test");
  EXPECT(rows[0].key == 0u && pages[0].key == 0u, "another server knows nothing of it");
  app.known = (MpxKnown){0};
}

/* The buttons of a title are where they are before the server has answered, and none
 * of them opens an empty menu. */
static void test_steady_buttons(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    MpxCatalogItem movie = title(MPX_ITEM_MOVIE, "11", "Tideline");
    movie.on_plex = true;
    MpxItemAction before[5], after[5];
    mpx_app_open_found(&app, &movie);
    const size_t n = mpx_nav_actions(&app, &app.item, before);
    app.detail.load = MPX_LOAD_READY;
    app.detail.watchlist_asked = true;
    app.detail.watchlist = MPX_WATCHLIST_OFF;
    EXPECT(n == 5u && mpx_nav_actions(&app, &app.item, after) == n &&
               !memcmp(before, after, sizeof(before)),
           "the same buttons before and after (%zu)", n);
    app.detail.watchlist = MPX_WATCHLIST_UNKNOWN;
    app.detail.watchlist_asked = false;
    mpx_nav_act(&app, &app.item, MPX_ACTION_WATCHLIST);
    EXPECT(app.detail.watchlist_wanted && app.request.kind == MPX_REQUEST_NONE,
           "a press waits until it is known what it does");

    start_live(tiers[t]);
    MpxCatalogItem show = title(MPX_ITEM_SHOW, "12", "Harbor");
    show.summary[0] = '\0';
    show.watched = true;
    mpx_app_open_found(&app, &show);
    const size_t m = mpx_nav_actions(&app, &app.item, after);
    EXPECT(m > 0u && after[m - 1u] != MPX_ACTION_MORE, "no button for nothing");
    press(MPX_BTN_MENU);
    EXPECT(app.panel_depth == 0u, "nor does the pad open an empty menu");
  }
}

static void test_watchlist_page(void) {
  Server server = {.together_down = true};
  connect_loader(&server, MPX_TIER_4);
  settle(&server);
  for (size_t i = 0u; i < app.home_count; ++i)
    EXPECT(strcmp(app.home[i].list.heading, "Watchlist") != 0,
           "Home has no Watchlist");
  EXPECT(count_requests(&server, "/library/sections/watchlist") == 0u,
         "and does not ask for it");
  press(MPX_BTN_LEFT);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  settle(&server);
  render("the Watchlist");
  EXPECT(mpx_nav_on_watchlist(&app) && says("Nothing on your Watchlist yet") &&
             count_requests(&server, "/library/sections/watchlist") > 0u,
         "it has a page of its own");
  MpxMenuRow rows[MPX_MENU_ROWS];
  const size_t here = mpx_nav_menu_here(&app);
  (void)mpx_nav_menu_rows(&app, rows);
  EXPECT(rows[here].kind == MPX_MENU_WATCHLIST, "and the menu says where one is");
}

/* A line of Get Info opens the tracks it stands for, and Back returns to it. */
static void test_folded_tracks(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    MpxCatalogItem movie = title(MPX_ITEM_MOVIE, "11", "Tideline");
    mpx_panel_options(&app, &movie, false);
    mpx_panel_open(&app, MPX_PANEL_INFO);
    app.request.kind = MPX_REQUEST_NONE;
    app.info_count = 70u;
    for (size_t i = 0u; i < 70u; ++i) {
      app.info[i] = (MpxInfoRow){.folded = i > 1u};
      snprintf(app.info[i].value, sizeof(app.info[i].value), "Track %zu", i);
    }
    strcpy(app.info[0].value, "Media");
    app.info[1].tracks = 68u;
    strcpy(app.info[1].label, "Subtitles");
    strcpy(app.info[1].value, "34 languages");
    render("folded");
    EXPECT(says("Subtitles") && says("34 languages") && !says("Track 2") &&
               app.info_end,
           "one line for all of them");
    press(MPX_BTN_DOWN);
    press(MPX_BTN_ACCEPT);
    render("open");
    EXPECT(mpx_panel_top(&app) == MPX_PANEL_TRACKS && says("Track 2"),
           "it opens");
    for (int i = 0; i < 80; ++i) {
      press(MPX_BTN_DOWN);
      render("further down");
    }
    EXPECT(says("Track 69"), "and goes on to the last");
    press(MPX_BTN_BACK);
    render("back");
    EXPECT(says("34 languages") && mpx_panel_top(&app) == MPX_PANEL_INFO,
           "Back folds them again");
  }
}

static void test_loader_pages(void) {
  Server server = {0};
  connect_loader(&server, MPX_TIER_2);
  settle(&server);
  go_to_movies();
  press(MPX_BTN_R1);
  server.logged = 0u;
  settle(&server);
  EXPECT(app.grid.list.total == 900u && app.letter_count == 2u &&
             app.letters[1].offset == 400u,
         "the whole library is there, and its letters");
  for (int i = 0; i < 60; ++i) {
    press(MPX_BTN_DOWN);
    settle(&server);
    EXPECT(mpx_app_focused_item(&app) != NULL, "row %d is loaded", i);
  }
  const uint32_t focus = app.grid.list.focus;
  char name[24];
  snprintf(name, sizeof(name), "Movie %" PRIu32, focus + 1u);
  EXPECT(focus == 360u && !strcmp(mpx_app_focused_item(&app)->title, name),
         "title %" PRIu32 " is %s", focus, mpx_app_focused_item(&app)->title);
  EXPECT(server.rows_asked_max <= MPX_APP_GRID_PAGE,
         "never more than a page at a time");

  /* A title and back: the same place, without loading it again. */
  press(MPX_BTN_ACCEPT);
  EXPECT(app.screen == MPX_SCREEN_DETAIL, "open");
  press(MPX_BTN_BACK);
  settle(&server);
  EXPECT(app.screen == MPX_SCREEN_LIBRARY && app.grid.list.focus == focus &&
             mpx_app_focused_item(&app) != NULL,
         "back to the same title");
}

/* Rows nothing here can show keep their place, so paging by the server's
 * offsets shows every other title once. */
static void test_loader_people(void) {
  Server server = {0};
  connect_loader(&server, MPX_TIER_2);
  settle(&server);
  MpxCatalogItem item = title(MPX_ITEM_EPISODE, "77", "Low Tide");
  mpx_app_open_found(&app, &item);
  settle(&server);
  render("a page with a cast");
  bool genres = false;
  for (size_t i = 0u; i < list.cmd_count; ++i)
    genres = genres || strstr(run_text(&list.cmds[i]), "Drama, Mystery") != NULL;
  EXPECT(says("TV-14") && genres,
         "who it is for stands apart from the facts");
  EXPECT(app.shelves[0].list.total == 2u, "its cast");
  /* On a show, the line over Play says which episode it starts. */
  app.item.type = MPX_ITEM_SHOW;
  render("a show");
  EXPECT(says("Play") && says("Next: S2 \xC2\xB7 E3"), "the next episode: '%s'", app.detail.next);
  app.item.type = MPX_ITEM_EPISODE;
  static const struct {
    const char *heading;
    uint32_t total;
  } in[] = {{"TV Shows with Tom Okafor", 2u}, {"Episodes with Priya Shah", 3u}};
  for (uint32_t i = 0u; i < 2u; ++i) {
    MpxCatalogItem person = app.shelves[0].items[i];
    mpx_app_open_item(&app, &person);
    render("someone of a cast, while that loads");
    EXPECT(app.screen == MPX_SCREEN_DETAIL && app.row == 1u && says_start("Movies with "),
           "%s: every library of films and shows", person.title);
    settle(&server);
    render("what they are in");
    EXPECT(app.shelf_count == 1u && app.row == 1u &&
               !strcmp(app.shelves[0].list.heading, in[i].heading) &&
               app.shelves[0].list.total == in[i].total && says(in[i].heading) &&
               !says_start("Movies with "),
           "%s is in %u of '%s', and shelves without anything are gone",
           person.title, (unsigned)app.shelves[0].list.total,
           app.shelves[0].list.heading);
    press(MPX_BTN_RIGHT);
    press(MPX_BTN_ACCEPT);
    EXPECT(app.item.type == (i == 0u ? MPX_ITEM_SHOW : MPX_ITEM_EPISODE),
           "a title opens");
    settle(&server);
    press(MPX_BTN_BACK);
    render("back from it");
    EXPECT(app.shelf_count == 1u && !says("Movies"),
           "Back does not list the empty ones again");
    wait_ms(6000u); /* The page of that title is not on this server. */
    settle(&server);
    EXPECT(app.row == 1u && app.shelves[0].list.focus == 1u,
           "and returns to where it was");
    press(MPX_BTN_BACK);
    settle(&server);
  }
  /* In nothing at all, which the server's index may say of somebody. */
  MpxCatalogItem nobody = title(MPX_ITEM_PERSON, "actor=61", "Ines Duarte");
  strcpy(app.server_name, "Attic");
  mpx_app_open_item(&app, &nobody);
  settle(&server);
  for (size_t t = 0u; t < TIERS; ++t) {
    app.tier = tiers[t];
    render("someone in nothing");
    EXPECT(says("Attic has nothing with Ines Duarte in it.") && says("Back") &&
               !says("Select"),
           "the page says so, tier %u", (unsigned)tiers[t]);
  }
  static const uint32_t all[] = {MPX_BTN_UP, MPX_BTN_DOWN, MPX_BTN_RIGHT,
                                 MPX_BTN_ACCEPT, MPX_BTN_PLAY_PAUSE, MPX_BTN_MENU};
  for (size_t i = 0u; i < 6u; ++i)
    press(all[i]);
  EXPECT(app.screen == MPX_SCREEN_DETAIL && app.shelf_count == 0u &&
             app.panel_depth == 0u && app.request.kind == MPX_REQUEST_NONE,
         "and no button leads to anything");
  press(MPX_BTN_BACK);
  EXPECT(app.item.type != MPX_ITEM_PERSON, "but Back");
}

/* Focus stays on the shelf it is on while others turn out to be empty, and never
 * ends up on none. */
static void test_person_shelves(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    app.library_count = 10u;
    for (size_t i = 0u; i < 10u; ++i) {
      app.libraries[i] = app.libraries[i % 2u];
      snprintf(app.libraries[i].key, sizeof(app.libraries[i].key), "%u",
               (unsigned)i + 1u);
      snprintf(app.libraries[i].title, sizeof(app.libraries[i].title), "%s %u",
               i % 2u == 0u ? "Films" : "Shows", (unsigned)i + 1u);
    }
    MpxCatalogItem who = title(MPX_ITEM_PERSON, "actor=5", "Tom Okafor");
    mpx_app_open_item(&app, &who);
    EXPECT(app.shelf_count == MPX_APP_PAGE_SHELVES &&
               !strcmp(app.shelves[0].list.heading, "Films 1 with Tom Okafor") &&
               !strcmp(app.shelves[4].list.heading, "Films 9 with Tom Okafor") &&
               !strcmp(app.shelves[5].list.heading, "Shows 2 with Tom Okafor") &&
               !strcmp(app.shelves[5].list.path,
                       "/library/sections/2/all?type=2&actor=5"
                       "&sort=originallyAvailableAt:desc"),
           "films first, then shows, newest first: %s", app.shelves[5].list.path);
    press(MPX_BTN_DOWN);
    press(MPX_BTN_DOWN);
    render("on the third");
    EXPECT(app.row == 3u && says("Films 5 with Tom Okafor"), "on Films 5");
    mpx_nav_drop_person_shelf(&app, 0u);
    render("the first is empty");
    EXPECT(app.row == 2u && says("Films 5 with Tom Okafor") &&
               app.shelf_count == MPX_APP_PAGE_SHELVES &&
               !strcmp(app.shelves[6].list.heading, "Shows 6 with Tom Okafor"),
           "focus stays on it, and the next library follows at the end");
    mpx_nav_drop_person_shelf(&app, 1u);
    EXPECT(app.row == 2u && !strcmp(app.shelves[1].list.heading, "Films 7 with Tom Okafor"),
           "its own turns out empty: the next takes its place");
    app.row = (uint8_t)app.shelf_count;
    size_t dropped = 2u;
    while (app.shelf_count > 0u && dropped < 40u) {
      EXPECT(app.row >= 1u && app.row <= app.shelf_count, "focus on row %u of %zu",
             (unsigned)app.row, app.shelf_count);
      mpx_nav_drop_person_shelf(&app, app.shelf_count - 1u);
      render("fewer and fewer");
      ++dropped;
    }
    EXPECT(dropped == 15u, "ten libraries, then the episodes of five, not %zu",
           dropped);
    EXPECT(says("Attic has nothing with Tom Okafor in it."), "and then nothing");
  }
}

/* With Auto Play off, the end of an episode is the end. */
static void test_auto_play(void) {
  for (int off = 0; off < 2; ++off) {
    start_live(MPX_TIER_2);
    MpxCatalogItem episodes[2] = {title(MPX_ITEM_EPISODE, "1", "One"),
                                  title(MPX_ITEM_EPISODE, "2", "Two")};
    fill(&app.home[0], "Row", "/r", episodes, 2u);
    app.home_count = 1u;
    mpx_app_play(&app, &episodes[0], 0u);
    fill(&app.episodes, "Episodes", "/e", episodes, 2u);
    if (off != 0) {
      mpx_app_play(&app, &episodes[0], 0u);
      fill(&app.episodes, "Episodes", "/e", episodes, 2u);
      app.screen = MPX_SCREEN_PLAYER;
      app.panel_depth = 1u;
      app.panel[0] = (MpxPanelLevel){.kind = MPX_PANEL_PLAYER};
      const char *labels[8];
      const size_t n = mpx_app_panel_labels(&app, labels, 8u);
      for (size_t i = 0u; i < n; ++i)
        if (!strcmp(labels[i], "Auto Play"))
          app.panel[0].focus = (uint8_t)i;
      press(MPX_BTN_ACCEPT);
      EXPECT(app.settings.play_one && app.panel_depth == 1u, "Auto Play turns off");
    }
    mpx_app_finish_player(&app);
    EXPECT((off == 0) == !strcmp(app.playing.rating_key, "2"),
           "the next one %s, not %s", off == 0 ? "plays" : "waits",
           app.playing.rating_key);
    EXPECT(off == 0 || app.screen != MPX_SCREEN_PLAYER, "and the player closes");
  }
}

static void test_loader_unknown(void) {
  Server server = {.unknown = true};
  connect_loader(&server, MPX_TIER_2);
  settle(&server);
  go_to_movies();
  press(MPX_BTN_R1);
  settle(&server);
  const MpxGrid *grid = &app.grid;
  bool seen[60] = {false};
  for (int row = 0; row < 12; ++row) {
    for (size_t at = 0u; at < grid->list.cap; ++at) {
      const MpxCatalogItem *item = &grid->items[at];
      if (item->slot == 0u)
        continue;
      char name[24];
      snprintf(name, sizeof(name), "Movie %" PRIu32, item->slot);
      EXPECT(!strcmp(item->title, name) &&
                 (item->type == MPX_ITEM_UNKNOWN) ==
                     is_unknown(&server, item->slot - 1u),
             "place %" PRIu32 " holds %s", item->slot, item->title);
      if (item->slot <= 60u)
        seen[item->slot - 1u] = true;
    }
    press(MPX_BTN_DOWN);
    settle(&server);
  }
  size_t missing = 0u;
  for (size_t i = 0u; i < 60u; ++i)
    missing += !seen[i];
  EXPECT(missing == 0u && grid->list.total == 900u,
         "%zu places stay empty, %" PRIu32 " titles", missing,
         grid->list.total);
  for (int row = 0; row < 12; ++row)
    press(MPX_BTN_UP);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_DOWN);
  for (int row = 0; row < 3 && grid->list.focus >= 6u; ++row)
    press(MPX_BTN_UP);
  press(MPX_BTN_RIGHT);
  press(MPX_BTN_RIGHT);
  settle(&server);
  render("a title that cannot be shown");
  EXPECT(grid->list.focus == 2u, "on that one, not %" PRIu32, grid->list.focus);
  const uint32_t buttons[] = {MPX_BTN_ACCEPT, MPX_BTN_PLAY_PAUSE, MPX_BTN_MENU};
  for (size_t i = 0u; i < 3u; ++i) {
    press(buttons[i]);
    EXPECT(app.screen == MPX_SCREEN_LIBRARY && app.panel_depth == 0u &&
               app.request.kind == MPX_REQUEST_NONE,
           "a title that cannot be shown does nothing");
  }
}

/* A page the server went away from says so itself, with a way to try again. */
static void test_page_gone(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    Server server = {0};
    connect_loader(&server, tiers[t]);
    settle(&server);
    server.down = true;
    mpx_nav_open_library(&app, 0u);
    mpx_nav_set_tab(&app, MPX_TAB_LIBRARY);
    MpxLoaderEvent event;
    EXPECT(step(&server, &event) == MPX_OK && mpx_app_gone(&app),
           "a page without anything is told");
    render("a page while the server is away");
    EXPECT(says_start("Cannot reach ") && says("Try Again") &&
               says("Choose Server") && says("Trying again in 5 s") &&
               says("Library") && !says_part("keeps trying"),
           "in the middle, once, under its tabs, tier %u", (unsigned)tiers[t]);
    press(MPX_BTN_RIGHT);
    press(MPX_BTN_ACCEPT);
    EXPECT(mpx_panel_top(&app) == MPX_PANEL_SERVERS, "another server can be chosen");
    press(MPX_BTN_BACK);
    app.request.kind = MPX_REQUEST_NONE;
    press(MPX_BTN_UP);
    EXPECT(app.row == 0u, "Up leads to the tabs");
    press(MPX_BTN_DOWN);
    press(MPX_BTN_LEFT);
    press(MPX_BTN_LEFT);
    EXPECT(app.menu_open, "and Left to the menu, which stays");
    press(MPX_BTN_RIGHT);
    server.down = false;
    press(MPX_BTN_ACCEPT);
    EXPECT(app.gone.again, "Try Again asks");
    (void)step(&server, &event);
    settle(&server);
    render("the server is back");
    EXPECT(!mpx_app_gone(&app) && !says("Try Again") && app.grid.list.total > 0u,
           "at once, and the page is there");
    /* With something to show, the page stays and a notice is enough. */
    server.down = true;
    app.grid.list.focus = 0u;
    app.libraries_load = MPX_LOAD_WANTED;
    wait_ms(6000u);
    (void)step(&server, &event);
    render("content that is kept");
    EXPECT(!mpx_app_gone(&app) && says_part("could not be reached"),
           "what is loaded stays, with a notice");
  }
}

/* The most a real server was seen to offer. */
static void test_loader_filters(void) {
  Server server = {0};
  connect_loader(&server, MPX_TIER_4);
  settle(&server);
  mpx_nav_open_library(&app, 0u);
  mpx_nav_set_tab(&app, MPX_TAB_LIBRARY);
  settle(&server);
  app.row = 1u;
  press(MPX_BTN_ACCEPT);
  for (int i = 0; i < 28; ++i)
    press(MPX_BTN_DOWN);
  render("many filters");
  EXPECT(app.filter_count == 28u && says("Filter 28"),
         "the last of 28 can be reached, of %u", (unsigned)app.filter_count);
}

/* An album of songs opened from an artist, on its page. */
static void open_songs(MpxTier tier, uint32_t count) {
  start_live(tier);
  MpxCatalogItem album = title(MPX_ITEM_ALBUM, "402", "Signals");
  album.kind = MPX_MEDIA_MUSIC;
  strcpy(album.show_title, "Band");
  strcpy(album.show_key, "401");
  mpx_app_open_item(&app, &album);
  MpxList *songs = &app.grid.list;
  songs->total = count;
  songs->load = MPX_LOAD_READY;
  for (uint32_t i = 0u; i < count && i < MPX_APP_GRID_ITEMS; ++i) {
    char key[12], name[24];
    snprintf(key, sizeof(key), "s%u", (unsigned)i);
    snprintf(name, sizeof(name), "Song %u", (unsigned)i + 1u);
    MpxCatalogItem song = title(MPX_ITEM_TRACK, key, name);
    song.kind = MPX_MEDIA_MUSIC;
    strcpy(song.show_title, "Band");
    song.duration_ms = 180000u;
    song.episode = i + 1u;
    mpx_list_put(songs, app.grid.items, i, &song);
  }
}

static void test_album(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    open_songs(tiers[t], 40u);
    render("an album");
    EXPECT(app.screen == MPX_SCREEN_ALBUM && says("Signals") && says("Song 1") &&
               !says("Watch Together"),
           "an album lists its songs, tier %u", (unsigned)tiers[t]);
    for (uint32_t i = 0u; i < 42u; ++i) {
      press(MPX_BTN_DOWN);
      render("further songs");
      char name[24];
      snprintf(name, sizeof(name), "Song %u", (unsigned)app.grid.list.focus + 1u);
      EXPECT(says(name), "'%s' is on the page, tier %u", name,
             (unsigned)tiers[t]);
    }
    EXPECT(app.grid.list.focus == 39u && !app.on_song, "down to the last");
    press(MPX_BTN_ACCEPT);
    EXPECT(app.music_on && !strcmp(app.playing.rating_key, "s39") &&
               app.screen == MPX_SCREEN_ALBUM,
           "confirm plays it, and the page stays");
    render("a song that plays");
    EXPECT(says_start("Song 40 \xC2\xB7 "), "the bar names it");
    mpx_app_finish_player(&app);
    EXPECT(!app.music_on, "nothing follows the last");
  }
}

static void test_songs(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    open_songs(tiers[t], 3u);
    press(MPX_BTN_PLAY_PAUSE);
    EXPECT(app.music_on && !strcmp(app.playing.title, "Song 1"),
           "Play starts at the beginning");
    app.player_waiting = false;
    mpx_app_finish_player(&app);
    EXPECT(!strcmp(app.playing.title, "Song 2") && app.player_pos_ms == 0u,
           "the next song follows");
    app.player_pos_ms = 9000u;
    mpx_app_step_song(&app, -1);
    EXPECT(!strcmp(app.playing.title, "Song 2") && app.player_pos_ms == 0u &&
               app.player_seek,
           "Previous goes to the beginning first");
    app.player_pos_ms = 1000u;
    mpx_app_step_song(&app, -1);
    EXPECT(!strcmp(app.playing.title, "Song 1"), "and then to the one before");

    /* The bar, from the end of a page and back. */
    while (!app.on_song)
      press(MPX_BTN_DOWN);
    EXPECT(app.grid.list.focus == 2u, "past the last row is the bar");
    render("the bar");
    press(MPX_BTN_UP);
    EXPECT(!app.on_song && app.grid.list.focus == 2u, "and back to that row");
    press(MPX_BTN_DOWN);
    press(MPX_BTN_ACCEPT);
    render("the song that plays");
    EXPECT(app.screen == MPX_SCREEN_MUSIC && says("Song 1") && says_start("-"),
           "it opens in large, tier %u", (unsigned)tiers[t]);
    press(MPX_BTN_ACCEPT);
    EXPECT(app.player_paused, "on Pause");
    press(MPX_BTN_PLAY_PAUSE);
    EXPECT(!app.player_paused, "which the button does as well");
    for (int why = MPX_FAILURE_LINK; why <= MPX_FAILURE_PICTURE; ++why) {
      mpx_app_fail_player(&app, (MpxPlayerFailure)why);
      render("a song that stopped");
      EXPECT(app.screen == MPX_SCREEN_MUSIC && says_start("The music stopped"),
             "it says why it stopped");
    }
    press(MPX_BTN_ACCEPT);
    EXPECT(app.player_failed == MPX_FAILURE_NONE && app.music_on, "Play retries");
    press(MPX_BTN_BACK);
    EXPECT(app.screen == MPX_SCREEN_ALBUM && app.grid.list.focus == 2u &&
               app.music_on,
           "Back leads to the page it was opened from");
    mpx_app_fail_player(&app, MPX_FAILURE_LINK);
    EXPECT(app.message[0] != '\0', "elsewhere a message says so");

    /* On a keyboard the button types. */
    mpx_nav_go(&app, MPX_SCREEN_SEARCH);
    mpx_page_search_open(&app);
    app.player_failed = MPX_FAILURE_NONE;
    app.query[0] = '\0';
    press(MPX_BTN_ACCEPT);
    const size_t typed = strlen(app.query);
    press(MPX_BTN_PLAY_PAUSE);
    EXPECT(strlen(app.query) == typed + 1u && !app.player_paused,
           "a space on the keyboard, not a pause");

    const MpxCatalogItem film = title(MPX_ITEM_MOVIE, "1", "Tideline");
    mpx_app_play(&app, &film, 0u);
    EXPECT(!app.music_on && app.screen == MPX_SCREEN_PLAYER &&
               app.player_kind == MPX_MEDIA_MOVIE,
           "a film takes its place");
  }
}

/* A film started from an album that was opened from the song in large. */
static void test_back_past_the_music(void) {
  open_songs(MPX_TIER_2, 3u);
  press(MPX_BTN_PLAY_PAUSE);
  while (!app.on_song)
    press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  EXPECT(app.screen == MPX_SCREEN_MUSIC, "the song in large");
  const MpxCatalogItem film = title(MPX_ITEM_MOVIE, "1", "Tideline");
  mpx_app_open_item(&app, &film);
  mpx_app_play(&app, &film, 0u);
  mpx_app_stop_player(&app);
  EXPECT(app.screen == MPX_SCREEN_DETAIL, "a film's page");
  press(MPX_BTN_BACK);
  EXPECT(app.screen == MPX_SCREEN_ALBUM,
         "Back passes over a song that is no more, to screen %d",
         (int)app.screen);
}

static void test_song_playlist(void) {
  start_live(MPX_TIER_2);
  MpxCatalogItem drive = title(MPX_ITEM_PLAYLIST, "9", "Drive");
  drive.kind = MPX_MEDIA_MUSIC;
  mpx_app_open_item(&app, &drive);
  EXPECT(app.screen == MPX_SCREEN_ALBUM &&
             !strcmp(app.grid.list.path, "/playlists/9/items"),
         "a playlist of songs has the page of an album");
  press(MPX_BTN_MENU);
  render("its options");
  EXPECT(says("Delete Playlist") && !says("Details"), "it can be deleted there");
  app.panel_depth = 0u;
  mpx_app_drop_playlist(&app, "9");
  EXPECT(app.screen == MPX_SCREEN_HOME, "which leaves its page");
}

/* What Play starts, and what a list says of itself, as in the other apps
 * (apps/desktop/src/play_list.rs). */
static void test_play_list(void) {
  enum { MINUTE = 60000 };
  static const struct {
    const char *what;
    struct {
      MpxItemType type;
      uint32_t minutes, at;
    } in[3];
    uint32_t count, first;
    bool begun;
    const char *text;
  } lists[] = {
      {"films", {{MPX_ITEM_MOVIE, 15u, 0u}, {MPX_ITEM_MOVIE, 3u, 0u}}, 2u, 1u,
       false, "2 items \xC2\xB7 18m"},
      {"a film begun further down",
       {{MPX_ITEM_MOVIE, 90u, 0u}, {MPX_ITEM_MOVIE, 90u, 5u}}, 2u, 1u, false,
       "2 items \xC2\xB7 3h"},
      {"a show, a photo and a film",
       {{MPX_ITEM_SHOW, 45u, 0u}, {MPX_ITEM_PHOTO, 0u, 0u}, {MPX_ITEM_MOVIE, 90u, 9u}},
       3u, 3u, true, "3 items"},
      {"a show", {{MPX_ITEM_SHOW, 45u, 0u}}, 1u, 0u, false, "1 item"},
      {"an album", {{MPX_ITEM_ALBUM, 0u, 0u}}, 1u, 0u, false, "1 album"},
      {"songs", {{MPX_ITEM_TRACK, 4u, 0u}, {MPX_ITEM_TRACK, 4u, 1u}}, 2u, 1u,
       false, "2 songs \xC2\xB7 8m"},
      {"a book", {{MPX_ITEM_TRACK, 40u, 0u}, {MPX_ITEM_TRACK, 50u, 1u}}, 2u, 2u,
       true, "1h 30m"},
      {"a book of one part", {{MPX_ITEM_TRACK, 1878u, 0u}}, 1u, 1u, false,
       "31h 18m"},
      {"a chapter that has ended",
       {{MPX_ITEM_TRACK, 40u, 40u}, {MPX_ITEM_TRACK, 40u, 0u}}, 2u, 1u, false,
       "1h 20m"},
      {"a long song among short ones",
       {{MPX_ITEM_TRACK, 4u, 0u}, {MPX_ITEM_TRACK, 40u, 0u}}, 2u, 1u, false,
       "2 songs \xC2\xB7 44m"},
      {"nothing", {{MPX_ITEM_UNKNOWN, 0u, 0u}}, 0u, 0u, false, "0 items"}};
  for (size_t i = 0u; i < sizeof(lists) / sizeof(lists[0]); ++i) {
    MpxPlayList is = {0};
    for (uint32_t k = 0u; k < lists[i].count; ++k) {
      MpxCatalogItem item = title(lists[i].in[k].type, "1", "One");
      item.duration_ms = lists[i].in[k].minutes * MINUTE;
      item.view_offset_ms = lists[i].in[k].at * MINUTE;
      mpx_play_list_add(&is, &item);
    }
    char text[64];
    mpx_play_list_text(&is, lists[i].count, text, sizeof(text));
    EXPECT(is.first == lists[i].first && is.begun == lists[i].begun &&
               !strcmp(text, lists[i].text),
           "%s: Play starts %u%s, '%s'", lists[i].what, (unsigned)is.first,
           is.begun ? " where it was" : "", text);
  }
}

static void fill_list(const MpxCatalogItem *items, uint32_t count) {
  for (uint32_t i = 0u; i < count; ++i)
    mpx_list_put(&app.grid.list, app.grid.items, i, &items[i]);
  app.grid.list.total = count;
  app.grid.list.load = MPX_LOAD_READY;
  wait_ms(16u);
}

/* Something on the page has focus, and only one thing. */
static size_t lit(void) {
  size_t n = 0u;
  for (size_t i = 0u; i < list.cmd_count; ++i)
    n += list.cmds[i].type == MPX_DRAW_ROUND_RECT_9SLICE &&
         (list.cmds[i].color == MPX_COLOR_ACCENT_RGBA8 ||
          list.cmds[i].color == MPX_FOCUS_OUTLINE_RGBA8);
  return n;
}

/* What a playlist of films and episodes says, one under another. */
static void test_film_list(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    MpxCatalogItem in[12];
    for (size_t i = 0u; i < 12u; ++i) {
      in[i] = title(MPX_ITEM_MOVIE, "1", "Afterglow");
      snprintf(in[i].rating_key, sizeof(in[i].rating_key), "f%u", (unsigned)i);
      snprintf(in[i].title, sizeof(in[i].title), "Film %u", (unsigned)i + 1u);
      strcpy(in[i].subtitle, "2010");
      strcpy(in[i].poster, "/poster");
      in[i].duration_ms = 900000u;
    }
    in[1].view_offset_ms = 300000u;
    in[1].progress_pct = 33u;
    in[2] = title(MPX_ITEM_EPISODE, "e1", "Low Water");
    strcpy(in[2].show_title, "Tideline");
    strcpy(in[2].subtitle, "S1 \xC2\xB7 E2");
    strcpy(in[2].thumb, "/still");
    in[2].duration_ms = 120000u;
    MpxCatalogItem of = title(MPX_ITEM_PLAYLIST, "70", "Friday Night");
    of.kind = MPX_MEDIA_MOVIE;
    strcpy(of.thumb, "/composite");
    mpx_app_open_item(&app, &of);
    fill_list(in, 12u);
    render("a playlist of films");
    EXPECT(app.screen == MPX_SCREEN_ALBUM && says("1") && says("Film 1") &&
               says("2010") && says("15m") && says("2") && says("10m left"),
           "number, title, year, length and how much is left, tier %u",
           (unsigned)tiers[t]);
    EXPECT(says("Low Water") && says("Tideline \xC2\xB7 S1 \xC2\xB7 E2"),
           "an episode by its own title, over its show, tier %u", (unsigned)tiers[t]);
    bool poster = false, still = false;
    for (size_t i = 0u; i < app.want_count; ++i) {
      poster = poster || (!strcmp(app.wants[i].path, "/poster") &&
                          app.wants[i].w < app.wants[i].h && app.wants[i].h <= 96u);
      still = still || (!strcmp(app.wants[i].path, "/still") &&
                        app.wants[i].w > app.wants[i].h);
    }
    EXPECT(poster && still, "with a small poster, and a still for an episode");
    wait_ms(400u);
    EXPECT(!strcmp(app.ambient, "/composite"), "its own picture behind it");
    for (int i = 0; i < 12; ++i)
      press(MPX_BTN_DOWN);
    render("the end of the playlist");
    EXPECT(app.grid.list.focus == 11u && says("Film 12"),
           "Down reaches the last of them");
    press(MPX_BTN_PLAY_PAUSE);
    EXPECT(app.screen == MPX_SCREEN_PLAYER && !strcmp(app.playing.title, "Film 12"),
           "Play plays that one at once");
    mpx_app_stop_player(&app);
    press(MPX_BTN_ACCEPT);
    EXPECT(app.screen == MPX_SCREEN_DETAIL && !strcmp(app.item.title, "Film 12"),
           "and a press opens it");
    press(MPX_BTN_BACK);
    EXPECT(app.screen == MPX_SCREEN_ALBUM && app.grid.list.focus == 11u,
           "with Back to where it was");
  }
}

/* Whether the backdrop, once it has settled, is this picture, and is drawn. */
static void expect_backdrop(const char *path, const char *where) {
  wait_ms(16u);
  wait_ms(400u);
  wait_ms(400u);
  render(where);
  bool drawn = false;
  const uint32_t id = (uint32_t)strtoul(path + 1, NULL, 10);
  for (size_t i = 0u; i < list.cmd_count; ++i)
    drawn = drawn || (list.cmds[i].type == MPX_DRAW_TEXTURE_QUAD &&
                      list.cmds[i].layer == 0u &&
                      list.cmds[i].data.texture_quad.texture_id == id);
  EXPECT(!strcmp(app.ambient, path) && drawn, "%s has '%s' behind it, not '%s'",
         where, path, app.ambient);
}

/* A mosaic is a wash of its colors behind a page, and sharp on a tile. */
static void test_mosaic_backdrop(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    static const char mosaic[] = "/playlists/42/composite/17";
    MpxCatalogItem item = title(MPX_ITEM_PLAYLIST, "42", "Friday");
    strcpy(item.thumb, mosaic);
    fill(&app.home[0], "Playlists", "/r", &item, 1u);
    app.home[0].list.shape = MPX_SHAPE_ALBUM;
    app.home_count = 1u;
    wait_ms(16u);
    wait_ms(400u);
    render("a playlist on a shelf");
    unsigned blurred = 0u, sharp = 0u;
    for (size_t i = 0u; i < app.want_count; ++i)
      if (!strcmp(app.wants[i].path, mosaic))
        ++*(app.wants[i].form == MPX_ART_BLURRED ? &blurred : &sharp);
    EXPECT(blurred == 1u && sharp == 1u,
           "blurred behind the page, sharp on its tile: %u and %u, tier %u", blurred,
           sharp, (unsigned)tiers[t]);
  }
}

/* How wide the frame of the focused tile is, as it is drawn. */
static int16_t frame_w(void) {
  int16_t w = 0;
  for (size_t i = 0u; i < list.cmd_count; ++i)
    if (list.cmds[i].type == MPX_DRAW_ROUND_RECT_9SLICE &&
        list.cmds[i].color == MPX_FOCUS_OUTLINE_RGBA8 && list.cmds[i].rect.w > w)
      w = list.cmds[i].rect.w;
  return w;
}

/* The frame of a tile is whole at both ends of a row, and beside the keys. */
static void test_whole_frames(void) {
  static const MpxTileShape shapes[] = {MPX_SHAPE_POSTER, MPX_SHAPE_ALBUM,
                                        MPX_SHAPE_PHOTO, MPX_SHAPE_CARD};
  const MpxCatalogItem item = title(MPX_ITEM_MOVIE, "1", "One");
  for (size_t t = 0u; t < TIERS; ++t) {
    for (size_t s = 0u; s < sizeof(shapes) / sizeof(shapes[0]); ++s) {
      start_live(tiers[t]);
      app.screen = MPX_SCREEN_LIST;
      mpx_list_init(&app.grid.list, app.grid.items, MPX_APP_GRID_ITEMS,
                    MPX_APP_GRID_PAGE, shapes[s], "All");
      app.grid.list.total = 24u;
      app.grid.list.load = MPX_LOAD_READY;
      for (uint32_t i = 0u; i < 24u; ++i)
        mpx_list_put(&app.grid.list, app.grid.items, i, &item);
      render("the first of a row");
      const int16_t first = frame_w();
      app.grid.list.focus = (uint32_t)mpx_nav_grid_columns(&app) - 1u;
      render("the last of a row");
      EXPECT(first > 0 && frame_w() == first,
             "the last frame is as wide as the first: %d of %d, tier %u, shape %u",
             (int)frame_w(), (int)first, (unsigned)tiers[t], (unsigned)shapes[s]);
    }
    start_live(tiers[t]);
    (void)mpx_app_set_screen(&app, MPX_SCREEN_SEARCH);
    strcpy(app.query, "one");
    MpxCatalogItem episode = title(MPX_ITEM_EPISODE, "2", "Low Water");
    fill(&app.shelves[0], "Episodes", "/e", &episode, 1u);
    app.shelves[0].list.shape = MPX_SHAPE_STILL;
    app.shelf_count = 1u;
    app.shelves_load = MPX_LOAD_READY;
    app.row = 1u;
    render("an episode that was found");
    EXPECT(says("Low Water"), "it has its name under it, tier %u",
           (unsigned)tiers[t]);
  }
}

/* Every page has a picture of what it is about, or of its focused tile. */
static void test_backdrops(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    strcpy(app.libraries[0].art, "#11");
    strcpy(app.libraries[1].art, "#12");
    (void)mpx_app_set_screen(&app, MPX_SCREEN_LIBRARIES);
    expect_backdrop("#11", "All Libraries");
    press(MPX_BTN_RIGHT);
    expect_backdrop("#12", "All Libraries, on the second");

    static const struct {
      MpxLibraryTab tab;
      MpxItemType type;
    } tabs[] = {{MPX_TAB_LIBRARY, MPX_ITEM_MOVIE},
                {MPX_TAB_COLLECTIONS, MPX_ITEM_COLLECTION},
                {MPX_TAB_PLAYLISTS, MPX_ITEM_PLAYLIST},
                {MPX_TAB_CATEGORIES, MPX_ITEM_CATEGORY}};
    for (size_t i = 0u; i < 4u; ++i) {
      start_live(tiers[t]);
      mpx_nav_open_library(&app, 0u);
      app.tab_mask = 31u;
      mpx_nav_set_tab(&app, (uint8_t)tabs[i].tab);
      app.row = 0u;
      MpxCatalogItem in[2] = {title(tabs[i].type, "1", "One"),
                              title(tabs[i].type, "2", "Two")};
      /* A category has only what the server puts on its tile. */
      strcpy(in[0].thumb, "#21");
      strcpy(in[1].thumb, "#22");
      fill_list(in, 2u);
      expect_backdrop("#21", "a tab with focus on it, of its first tile");
      app.row = 2u;
      press(MPX_BTN_RIGHT);
      expect_backdrop("#22", "the focused tile");
      app.row = 0u;
      expect_backdrop("#22", "and still that one, with focus back on the tabs");
    }

    start_live(tiers[t]);
    MpxCatalogItem of = title(MPX_ITEM_ALBUM, "80", "Signals");
    of.kind = MPX_MEDIA_MUSIC;
    strcpy(of.thumb, "#31");
    strcpy(of.poster, "#31");
    mpx_app_open_item(&app, &of);
    expect_backdrop("#31", "an album");
    MpxCatalogItem song = title(MPX_ITEM_TRACK, "s1", "Slow Envelope");
    song.kind = MPX_MEDIA_MUSIC;
    strcpy(song.thumb, "#32");
    fill_list(&song, 1u);
    press(MPX_BTN_PLAY_PAUSE);
    mpx_music_open(&app);
    expect_backdrop("#32", "the song that plays");

    start_live(tiers[t]);
    of = title(MPX_ITEM_ARTIST, "81", "The Oscillators");
    of.kind = MPX_MEDIA_MUSIC;
    strcpy(of.poster, "#33");
    mpx_app_open_item(&app, &of);
    expect_backdrop("#33", "an artist");

    start_live(tiers[t]);
    of = title(MPX_ITEM_PHOTO_ALBUM, "82", "Harbor");
    of.kind = MPX_MEDIA_PHOTO;
    strcpy(of.thumb, "#34");
    mpx_app_open_item(&app, &of);
    MpxCatalogItem photos[2] = {title(MPX_ITEM_MOVIE, "v", "A Video"),
                                title(MPX_ITEM_PHOTO, "p", "A Photo")};
    photos[1].kind = MPX_MEDIA_PHOTO;
    fill_list(photos, 2u);
    expect_backdrop("#34", "an album of photos");
    EXPECT(says("Play") && app.row == 0u, "with Play");
    press(MPX_BTN_ACCEPT);
    EXPECT(app.screen == MPX_SCREEN_PHOTO && app.grid.list.focus == 1u,
           "which shows the first photo");
  }
}

/* A press on Continue Watching opens the page on Resume. The pad's Play plays. */
static void test_continue_watching(void) {
  for (int play = 0; play < 2; ++play) {
    start_live(MPX_TIER_2);
    MpxCatalogItem item = title(MPX_ITEM_MOVIE, "101", "Night Kitchen");
    item.view_offset_ms = 1800000u;
    item.progress_pct = 30u;
    fill(&app.home[0], "Continue Watching", "/hubs/continueWatching/items", &item, 1u);
    app.home_count = 1u;
    press(play ? MPX_BTN_PLAY_PAUSE : MPX_BTN_ACCEPT);
    if (play) {
      EXPECT(app.screen == MPX_SCREEN_PLAYER && app.player_pos_ms == 1800000u,
             "Play goes on at once");
      continue;
    }
    render("its page");
    const MpxDrawCmd *resume = find_text("Resume");
    EXPECT(app.screen == MPX_SCREEN_DETAIL && resume != NULL &&
               resume->color == MPX_COLOR_ON_ACCENT_RGBA8,
           "with Resume selected");
    press(MPX_BTN_ACCEPT);
    EXPECT(app.screen == MPX_SCREEN_PLAYER && app.player_pos_ms == 1800000u,
           "which goes on from there");
  }
}

/* Every channel has a box of one size, whatever its logo is like. */
static void test_channel_logos(void) {
  enum { NOW = 1798059000 };
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    app.unix_origin_s = NOW - (int64_t)(app.now_ms / 1000u);
    app.guide.load = MPX_LOAD_READY;
    app.guide.channel_count = 3u;
    for (unsigned i = 0u; i < 3u; ++i) {
      snprintf(app.guide.channels[i].title, sizeof(app.guide.channels[i].title),
               "Name %u", i);
      snprintf(app.guide.channels[i].number, sizeof(app.guide.channels[i].number),
               "%u.1", i + 4u);
    }
    strcpy(app.guide.channels[0].thumb, "/wide");
    strcpy(app.guide.channels[1].thumb, "/dark");
    (void)mpx_app_set_screen(&app, MPX_SCREEN_GUIDE);
    render("logos asked for");
    unsigned asked = 0u;
    for (size_t i = 0u; i < app.want_count; ++i) {
      const MpxArtWant *want = &app.wants[i];
      if (want->form != MPX_ART_CHANNEL)
        continue;
      EXPECT(want->w == want->h, "in a square");
      MpxArtSlot *slot = &app.art[asked++];
      *slot = (MpxArtSlot){.hash = want->hash,
                           .ready = true,
                           .clear = true,
                           .w = want->w,
                           .h = want->h};
      if (!strcmp(want->path, "/wide"))
        slot->h = (uint16_t)(want->h / 8u);
      else
        slot->dark = true;
    }
    EXPECT(asked == 2u, "each logo is asked for once: %u", asked);
    render("logos");
    int x[2] = {0, 0}, light = 0;
    for (size_t i = 0u; i < list.cmd_count; ++i) {
      const MpxDrawCmd *cmd = &list.cmds[i];
      if (cmd->type == MPX_DRAW_TEXTURE_QUAD &&
          cmd->data.texture_quad.texture_id == MPX_APP_ART_FIRST_ID) {
        EXPECT(cmd->rect.w >= 7 * cmd->rect.h, "a wide one keeps its shape: %dx%d",
               cmd->rect.w, cmd->rect.h);
        x[0] = cmd->rect.x + cmd->rect.w / 2;
      } else if (cmd->type == MPX_DRAW_TEXTURE_QUAD &&
                 cmd->data.texture_quad.texture_id == MPX_APP_ART_FIRST_ID + 1u) {
        x[1] = cmd->rect.x + cmd->rect.w / 2;
      }
      light += cmd->type == MPX_DRAW_ROUND_RECT_9SLICE && cmd->rect.w == cmd->rect.h &&
               cmd->color == MPX_COLOR_TEXT_PRIMARY_RGBA8;
    }
    EXPECT(x[0] > 0 && x[0] - x[1] <= 1 && x[1] - x[0] <= 1,
           "all in the middle of the same column: %d and %d", x[0], x[1]);
    EXPECT(light == 1, "only the dark one has a light ground");
    const MpxDrawCmd *a = find_text("Name 1"), *b = find_text("Name 2");
    EXPECT(a != NULL && b != NULL && a->rect.x == b->rect.x && says("4.1") &&
               says("6.1"),
           "names and numbers line up, with a logo or without");
  }
}

static void test_collection_page(void) {
  for (size_t t = 0u; t < TIERS; ++t)
    for (int playlist = 0; playlist < 2; ++playlist) {
      start_live(tiers[t]);
      MpxCatalogItem films[2] = {title(MPX_ITEM_MOVIE, "1", "Afterglow"),
                                 title(MPX_ITEM_MOVIE, "2", "Tideline")};
      films[0].duration_ms = 900000u;
      films[1].duration_ms = 180000u;
      strcpy(films[0].art, "/art/1");
      MpxCatalogItem of = title(playlist ? MPX_ITEM_PLAYLIST : MPX_ITEM_COLLECTION,
                                "70", "Harbor Films");
      of.kind = MPX_MEDIA_MOVIE;
      of.duration_ms = 0u;
      strcpy(of.metadata, "2 items");
      mpx_app_open_item(&app, &of);
      render("while its titles load");
      EXPECT(says("Harbor Films") && says("2 items") && says("Play") && lit() == 1u,
             "the header is there at once, with focus on Play, tier %u",
             (unsigned)tiers[t]);
      fill_list(films, 2u);
      render("its titles");
      EXPECT(says("2 items") && says("18m") && says("Play") && says("Afterglow") &&
                 lit() == 1u,
             "how many and how long, tier %u", (unsigned)tiers[t]);
      wait_ms(400u);
      EXPECT(!strcmp(app.ambient, "/art/1"), "with a picture behind it");
      press(MPX_BTN_DOWN);
      render("on its first title");
      EXPECT(app.row == 1u && app.grid.list.focus == 0u && lit() == 1u,
             "Down leads to the first title");
      press(playlist ? MPX_BTN_DOWN : MPX_BTN_RIGHT);
      press(MPX_BTN_ACCEPT);
      EXPECT(app.screen == MPX_SCREEN_DETAIL, "which opens");
      press(MPX_BTN_BACK);
      render("back from a title");
      /* A playlist lists its titles one under another, a collection in a grid. */
      const MpxScreen page = playlist ? MPX_SCREEN_ALBUM : MPX_SCREEN_LIST;
      EXPECT(app.screen == page && app.row == 1u && app.grid.list.focus == 1u &&
                 says("Harbor Films"),
             "and Back returns to it");
      for (int i = 0; i < 3 && app.row > 0u; ++i)
        press(MPX_BTN_UP);
      press(MPX_BTN_ACCEPT);
      EXPECT(app.screen == MPX_SCREEN_PLAYER &&
                 !strcmp(app.playing.rating_key, "1") && app.player_pos_ms == 0u,
             "Play starts the first");
      mpx_app_apply_progress(&app, "1", 300000u);
      mpx_app_stop_player(&app);
      wait_ms(16u);
      render("after some of it");
      EXPECT(app.screen == page && app.row == 0u && says("Resume"),
             "and goes on with it later, tier %u", (unsigned)tiers[t]);
      press(MPX_BTN_PLAY_PAUSE);
      EXPECT(app.screen == MPX_SCREEN_PLAYER && app.player_pos_ms == 300000u,
             "as the Play button does");
      mpx_app_stop_player(&app);
      press(MPX_BTN_BACK);
      EXPECT(app.screen == MPX_SCREEN_HOME, "Back leaves");
    }
}

/* Shows have pages of their own, so a collection of them has no Play. */
static void test_collection_of_shows(void) {
  for (size_t t = 0u; t < TIERS; ++t)
    for (int said = 0; said < 2; ++said) {
      start_live(tiers[t]);
      const MpxCatalogItem shows[2] = {title(MPX_ITEM_SHOW, "1", "Orbital"),
                                       title(MPX_ITEM_SHOW, "2", "Low Water")};
      MpxCatalogItem of = title(MPX_ITEM_COLLECTION, "71", "Slow Shows");
      of.duration_ms = 0u;
      of.holds = said ? MPX_ITEM_SHOW : MPX_ITEM_UNKNOWN;
      mpx_app_open_item(&app, &of);
      render("while its shows load");
      EXPECT(says("Play") == !said && lit() == 1u,
             "Play is there unless the server said that it holds shows");
      fill_list(shows, 2u);
      render("its shows");
      EXPECT(!says("Play") && says("2 items") && lit() == 1u && app.row == 1u,
             "no Play, no length, and focus on the first show, tier %u",
             (unsigned)tiers[t]);
      press(MPX_BTN_UP);
      render("nothing above");
      EXPECT(lit() == 1u && app.row == 1u, "and nothing above it to get lost on");
      press(MPX_BTN_BACK);
    }
  /* None at all. */
  start_live(MPX_TIER_4);
  const MpxCatalogItem of = title(MPX_ITEM_COLLECTION, "72", "Empty");
  mpx_app_open_item(&app, &of);
  fill_list(NULL, 0u);
  render("an empty collection");
  EXPECT(!says("Play") && says("Nothing here"), "an empty one says so");
  static const uint32_t all[] = {MPX_BTN_UP, MPX_BTN_DOWN, MPX_BTN_ACCEPT,
                                 MPX_BTN_PLAY_PAUSE, MPX_BTN_MENU};
  for (size_t i = 0u; i < 5u; ++i)
    press(all[i]);
  EXPECT(app.screen == MPX_SCREEN_LIST && app.request.kind == MPX_REQUEST_NONE,
         "and no button does anything there");
}

/* From its tile. */
static void test_collection_tile(void) {
  for (int how = 0; how < 3; ++how) {
    start_live(MPX_TIER_4);
    MpxCatalogItem of = title(MPX_ITEM_COLLECTION, "70", "Harbor Films");
    of.duration_ms = 0u;
    of.holds = how == 2 ? MPX_ITEM_SHOW : MPX_ITEM_UNKNOWN;
    mpx_nav_open_list(&app, "/library/sections/1/collections", "Collections",
                      MPX_ITEM_COLLECTION);
    fill_list(&of, 1u);
    if (how == 0) {
      press(MPX_BTN_PLAY_PAUSE);
    } else {
      press(MPX_BTN_MENU);
      render("its options");
      EXPECT(says("Details") && says("Play") == (how == 1),
             "its options offer Play unless it holds shows");
      if (how == 2)
        continue;
      choose_row("Play");
    }
    EXPECT(app.request.kind == MPX_REQUEST_PLAY &&
               app.request.list == MPX_ITEM_COLLECTION &&
               !strcmp(app.request.key, "70"),
           "Play asks for what it starts with");
  }
}

/* An album of several long parts, whose page lies open under the music. */
static void test_book_page(void) {
  open_songs(MPX_TIER_2, 3u);
  for (uint32_t i = 0u; i < 3u; ++i)
    app.grid.items[i].duration_ms = 1800000u;
  strcpy(app.item.metadata, "Band \xC2\xB7 2023 \xC2\xB7 3 tracks");
  app.item.leaf_count = 3u;
  wait_ms(16u);
  render("a book");
  EXPECT(says("Band") && says("2023") && says("1h 30m") && !says("3 songs"),
         "a book says how long it is, not how many songs");
  mpx_app_apply_progress(&app, "s1", 600000u);
  wait_ms(16u);
  render("a book begun");
  EXPECT(says("Resume"), "Resume, once a part was heard");
  press(MPX_BTN_ACCEPT);
  EXPECT(!strcmp(app.playing.rating_key, "s1") && app.player_pos_ms == 600000u,
         "goes on with that part");
  open_songs(MPX_TIER_2, 3u);
  strcpy(app.item.metadata, "Band \xC2\xB7 2024 \xC2\xB7 3 tracks");
  app.item.leaf_count = 3u;
  wait_ms(16u);
  render("an album");
  EXPECT(says("Band") && says("2024") && says("3 songs") && says("9m"),
         "an album says both");
  open_songs(MPX_TIER_4, 3u);
  strcpy(app.item.metadata, "The Oscillators \xC2\xB7 2024 \xC2\xB7 3 tracks");
  app.item.leaf_count = 3u;
  wait_ms(16u);
  render("an album on SD");
  EXPECT(says("2024") && says("3 songs") && says("9m"), "and SD has room for it all");
}

/* A book of 31 hours, with as many chapters as one was seen to have. */
static void test_long_song(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    open_songs(tiers[t], 2u);
    MpxCatalogItem *book = &app.grid.items[0];
    book->duration_ms = 111600000u;
    press(MPX_BTN_PLAY_PAUSE);
    app.player_waiting = false;
    app.player_pos_ms = 36000000u;
    while (!app.on_song)
      press(MPX_BTN_DOWN);
    press(MPX_BTN_ACCEPT);
    render("a long song");
    EXPECT(says("10:00:00") && says("-21:00:00") && !says("Chapters"),
           "its time in hours, tier %u", (unsigned)tiers[t]);

    /* The bar: a press is ten seconds, and holding runs through it. */
    press(MPX_BTN_UP);
    press(MPX_BTN_RIGHT);
    render("a skip");
    EXPECT(app.scrubbing && says("10:00:10"), "shows where it leads");
    wait_ms(500u);
    EXPECT(!app.scrubbing && app.player_pos_ms == 36010000u, "and goes there");
    press(MPX_BTN_LEFT);
    press(MPX_BTN_BACK);
    EXPECT(!app.scrubbing && app.screen == MPX_SCREEN_MUSIC &&
               app.player_pos_ms == 36010000u,
           "Back calls a skip off");
    const uint64_t from = app.player_pos_ms;
    hold(MPX_BTN_RIGHT, 6000u);
    EXPECT(app.scrubbing && app.scrub_ms > from + 7200000u,
           "held for six seconds it passes hours: %u s",
           (unsigned)((app.scrub_ms - from) / 1000u));
    press(MPX_BTN_BACK);
    hold(MPX_BTN_L2, 6000u);
    EXPECT(app.scrub_ms + 7200000u < from, "as the trigger does, back");
    press(MPX_BTN_BACK);

    app.chapter_count = MPX_APP_CHAPTERS;
    for (uint32_t i = 0u; i < MPX_APP_CHAPTERS; ++i) {
      app.chapters[i] = (MpxChapter){.start_ms = i * 270000u};
      snprintf(app.chapters[i].title, sizeof(app.chapters[i].title), "Part %u",
               (unsigned)i + 1u);
    }
    app.player_pos_ms = 370u * 270000u + 5000u;
    press(MPX_BTN_DOWN);
    render("with chapters");
    EXPECT(says("Chapters") && says("Part 371"), "it names the one that plays");
    EXPECT(says("Speed"), "and there is room for the speed, tier %u",
           (unsigned)tiers[t]);
    while (!(app.panel_depth > 0u)) {
      press(MPX_BTN_RIGHT);
      if (app.col == 3u)
        press(MPX_BTN_ACCEPT);
    }
    render("chapters");
    EXPECT(app.panel[0].at == 370u && says("Part 371") && says("27:45:00"),
           "the list opens at it");
    for (uint32_t i = 0u; i < MPX_APP_CHAPTERS; ++i) {
      press(MPX_BTN_DOWN);
      render("further");
      char name[24];
      snprintf(name, sizeof(name), "Part %u", (unsigned)app.panel[0].at + 1u);
      EXPECT(says(name), "'%s' is in view", name);
    }
    EXPECT(app.panel[0].at == MPX_APP_CHAPTERS - 1u, "down to the last");
    press(MPX_BTN_ACCEPT);
    EXPECT(app.panel_depth == 0u && app.player_seek &&
               app.player_pos_ms == (MPX_APP_CHAPTERS - 1u) * 270000u,
           "confirm goes there");
    mpx_panel_open(&app, MPX_PANEL_CHAPTERS);
    mpx_app_step_song(&app, 1);
    press(MPX_BTN_DOWN);
    EXPECT(app.panel_depth == 0u && app.chapter_count == 0u,
           "the next song has none, and the list closes");
  }
}

static bool offers(const char *label) {
  const char *labels[8];
  const size_t n = mpx_app_panel_labels(&app, labels, 8u);
  for (size_t i = 0u; i < n; ++i)
    if (!strcmp(labels[i], label)) {
      app.panel[app.panel_depth - 1u].focus = (uint8_t)i;
      return true;
    }
  return false;
}

/* Minutes without a press, at a frame a second. */
static void nobody_for(uint32_t minutes) {
  for (uint32_t s = 0u; s < minutes * 60u; ++s)
    wait_ms(1000u);
}

static void test_left_alone(void) {
  start_demo(MPX_TIER_3);
  nobody_for(4u);
  render("used lately");
  EXPECT(dimmed() == 0u, "four minutes change nothing");
  nobody_for(2u);
  render("left alone");
  const uint32_t dim = dimmed();
  EXPECT(dim > 0x60u && dim < 0xC0u, "after five the page dims: %u",
         (unsigned)dim);
  nobody_for(10u);
  render("left alone for long");
  EXPECT(dimmed() > dim + 0x20u && dimmed() < 0xFFu,
         "after fifteen further, and it can still be seen");

  const uint32_t column = app.home[0].list.focus;
  hold(MPX_BTN_RIGHT, 1200u);
  render("woken");
  EXPECT(dimmed() == 0u && app.home[0].list.focus == column,
         "a press wakes it and does nothing else, however long it lasts");
  wait_ms(20u);
  press(MPX_BTN_RIGHT);
  EXPECT(app.home[0].list.focus == column + 1u, "the next one works");

  /* The finger that wakes it does not tap what is under it. */
  nobody_for(6u);
  const MpxInputState finger = {.touching = true, .touch_x = 300, .touch_y = 400};
  (void)mpx_app_tick(&app, &finger, app.now_ms + 20u);
  (void)mpx_app_tick(&app, &finger, app.now_ms + 20u);
  wait_ms(20u);
  render("touched");
  EXPECT(dimmed() == 0u && app.screen == MPX_SCREEN_HOME, "nor does a finger");

  /* A remote on the table trembles. */
  MpxInputState remote = {.pointing = true, .pointer_x = 300, .pointer_y = 300};
  for (uint32_t s = 0u; s < 6u * 60u; ++s) {
    remote.pointer_x = (int16_t)(300 + s % 3u);
    (void)mpx_app_tick(&app, &remote, app.now_ms + 1000u);
  }
  render("a remote that lies there");
  EXPECT(dimmed() > 0u, "does not keep it awake");
  remote.pointer_x = 500;
  (void)mpx_app_tick(&app, &remote, app.now_ms + 20u);
  render("a remote that is picked up");
  EXPECT(dimmed() == 0u, "but wakes it once it is picked up");

  /* A film is what everybody looks at. */
  MpxCatalogItem film = app.home[0].items[0];
  mpx_app_play(&app, &film, 0u);
  app.player_dur_ms = 0u;
  nobody_for(40u);
  render("a film");
  EXPECT(app.screen == MPX_SCREEN_PLAYER && dimmed() == 0u,
         "a film that plays stays bright");
  press(MPX_BTN_PLAY_PAUSE);
  nobody_for(6u);
  render("a paused film");
  EXPECT(app.player_paused && dimmed() > 0u, "one that is paused does not");
  press(MPX_BTN_PLAY_PAUSE);
  render("a film woken");
  EXPECT(app.player_paused && dimmed() == 0u, "and waking it does not play it");

  start_demo(MPX_TIER_3);
  app.system_dims = true;
  nobody_for(40u);
  render("a console that dims by itself");
  EXPECT(dimmed() == 0u, "is left to do it");
}

/* Music goes on over it. Only the song shows, and never for long in one place. */
static void test_music_left_alone(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_demo(tiers[t]);
    app.playing = (MpxCatalogItem){.type = MPX_ITEM_TRACK, .kind = MPX_MEDIA_MUSIC};
    strcpy(app.playing.rating_key, "7");
    strcpy(app.playing.title, "A Song");
    strcpy(app.playing.show_title, "The Band");
    app.music_on = true;
    app.player_kind = MPX_MEDIA_MUSIC;
    app.player_paused = false;
    app.player_dur_ms = 7200000u;
    nobody_for(6u);
    app.player_pos_ms = 83000u;
    render("a song alone");
    EXPECT(says("A Song") && says("The Band") && says("1:23 / 2:00:00"),
           "the song and its time stay, tier %u", (unsigned)tiers[t]);
    EXPECT(!says("Continue Watching"), "and the page does not");
    int32_t left = INT32_MAX, right = 0, top = INT32_MAX, bottom = 0;
    for (int s = 0; s < 240; ++s) {
      const MpxRect was = find_text("A Song")->rect;
      wait_ms(1000u);
      render("a song that wanders");
      const MpxRect r = find_text("A Song")->rect;
      const int32_t dx = r.x > was.x ? r.x - was.x : was.x - r.x;
      EXPECT(dx * 100 < list.layout.viewport.w * 2, "slowly");
      left = r.x < left ? r.x : left;
      right = r.x > right ? r.x : right;
      top = r.y < top ? r.y : top;
      bottom = r.y > bottom ? r.y : bottom;
    }
    EXPECT((right - left) * 100 > list.layout.viewport.w * 10 &&
               (bottom - top) * 100 > list.layout.viewport.h * 25,
           "far enough to leave its place, tier %u", (unsigned)tiers[t]);
    press(MPX_BTN_DOWN);
    render("the page again");
    EXPECT(says("Continue Watching") && dimmed() == 0u, "a press brings it back");
  }
}

/* Films and books each have a speed of their own. */
static void test_speeds(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    open_songs(tiers[t], 2u);
    app.grid.items[0].duration_ms = 111600000u;
    press(MPX_BTN_PLAY_PAUSE);
    app.player_waiting = false;
    while (!app.on_song)
      press(MPX_BTN_DOWN);
    press(MPX_BTN_ACCEPT);
    render("a book");
    EXPECT(says("Speed"), "a book has speeds, tier %u", (unsigned)tiers[t]);
    for (int i = 0; i < 4; ++i)
      press(MPX_BTN_RIGHT);
    press(MPX_BTN_ACCEPT);
    render("speeds");
    EXPECT(app.panel_depth == 1u && says("Normal") && says("0.5x") && says("2x"),
           "which it lists");
    press(MPX_BTN_DOWN);
    press(MPX_BTN_DOWN);
    press(MPX_BTN_ACCEPT);
    render("a faster book");
    EXPECT(app.panel_depth == 0u && says("1.5x") && !says("Speed") &&
               mpx_app_speed_at(mpx_app_speed(&app)).rate_milli == 1500,
           "from the one it has, and names the new one");
    mpx_app_step_song(&app, 1);
    app.player_waiting = false;
    render("a song");
    EXPECT(!says("1.5x") && mpx_app_speed(&app) == MPX_APP_SPEED_NORMAL,
           "a song has none");

    MpxCatalogItem film = title(MPX_ITEM_MOVIE, "9", "Film");
    film.duration_ms = 6000000u;
    mpx_app_play(&app, &film, 0u);
    EXPECT(mpx_app_speed(&app) == MPX_APP_SPEED_NORMAL, "nor has a film the book's");
    mpx_panel_open(&app, MPX_PANEL_PLAYER);
    EXPECT(offers("Speed"), "it has its own");
    press(MPX_BTN_ACCEPT);
    for (int i = 0; i < 4; ++i)
      press(MPX_BTN_DOWN);
    press(MPX_BTN_ACCEPT);
    EXPECT(app.panel_depth == 0u, "a speed closes the panel");
    press(MPX_BTN_MENU);
    render("a faster film");
    EXPECT(says("2x"), "twice as fast");
    mpx_app_play(&app, &film, 0u);
    EXPECT(mpx_app_speed(&app) == MPX_APP_SPEEDS - 1u, "Up Next keeps it");
    mpx_app_stop_player(&app);
    mpx_app_play(&app, &film, 0u);
    EXPECT(mpx_app_speed(&app) == MPX_APP_SPEED_NORMAL,
           "closing the player ends it");
    mpx_app_set_speed(&app, 0u);
    app.player_in_room = true;
    mpx_panel_open(&app, MPX_PANEL_PLAYER);
    EXPECT(mpx_app_speed(&app) == MPX_APP_SPEED_NORMAL && !offers("Speed"),
           "a room plays at one speed");
    app.player_in_room = false;
    app.player_kind = MPX_MEDIA_LIVE_TV;
    EXPECT(mpx_app_speed(&app) == MPX_APP_SPEED_NORMAL && !offers("Speed"),
           "and so does a channel");
    mpx_app_stop_player(&app);
    MpxCatalogItem book = title(MPX_ITEM_TRACK, "8", "Book");
    book.kind = MPX_MEDIA_MUSIC;
    book.duration_ms = 111600000u;
    fill(&app.home[0], "Books", "", &book, 1u);
    mpx_app_play_songs(&app, &app.home[0].list, app.home[0].items, 0u);
    EXPECT(mpx_app_speed_at(mpx_app_speed(&app)).rate_milli == 1500,
           "a book's stays, after a film as well");
  }
}

/* Photos, with an album and a video among them. */
static void test_photos(void) {
  for (size_t t = 0u; t < TIERS; ++t) {
    start_live(tiers[t]);
    app.libraries[0].type = MPX_ITEM_PHOTO;
    mpx_nav_open_library(&app, 0u);
    MpxList *grid = &app.grid.list;
    EXPECT(app.screen == MPX_SCREEN_LIBRARY && app.tab == MPX_TAB_RECOMMENDED,
           "a photo library opens like any other");
    /* A photo of a shelf turns to its neighbours there. */
    MpxCatalogItem near[3] = {title(MPX_ITEM_PHOTO, "a", "One"),
                              title(MPX_ITEM_PHOTO, "b", "Two"),
                              title(MPX_ITEM_PHOTO, "c", "Three")};
    fill(&app.shelves[0], "Recently Added in Photos", "/hubs/recent", near, 3u);
    app.shelves[0].list.shape = MPX_SHAPE_PHOTO;
    app.shelf_count = 1u;
    app.shelves_load = MPX_LOAD_READY;
    press(MPX_BTN_RIGHT);
    press(MPX_BTN_ACCEPT);
    render("a photo of a shelf");
    EXPECT(app.screen == MPX_SCREEN_PHOTO && says("Two") && says("2 of 3"),
           "it opens among those of its shelf");
    press(MPX_BTN_RIGHT);
    press(MPX_BTN_BACK);
    EXPECT(app.screen == MPX_SCREEN_LIBRARY && app.row == 1u &&
               app.restore_col == 2u,
           "and Back finds the one last seen");
    mpx_nav_set_tab(&app, MPX_TAB_LIBRARY);
    app.row = 2u;
    EXPECT(grid->shape == MPX_SHAPE_PHOTO &&
               !strcmp(grid->path, "/library/sections/1/all?sort=titleSort"),
           "Library has all of them: %s", grid->path);
    MpxMenuRow rows[MPX_MENU_ROWS];
    (void)mpx_nav_menu_rows(&app, rows);
    EXPECT(rows[mpx_nav_menu_here(&app)].kind == MPX_MENU_LIBRARY &&
               rows[mpx_nav_menu_here(&app)].library == 0u,
           "which the menu marks");
    grid->total = 6u;
    grid->load = MPX_LOAD_READY;
    for (uint32_t i = 0u; i < 6u; ++i) {
      char key[8], name[80];
      snprintf(key, sizeof(key), "p%u", (unsigned)i);
      snprintf(name, sizeof(name),
               i == 1u ? "The last evening of the summer at the lake" : "Photo %u",
               (unsigned)i);
      MpxCatalogItem photo =
          title(i == 2u   ? MPX_ITEM_PHOTO_ALBUM
                : i == 3u ? MPX_ITEM_MOVIE
                          : MPX_ITEM_PHOTO,
                key, name);
      photo.kind = i == 3u ? MPX_MEDIA_MOVIE : MPX_MEDIA_PHOTO;
      snprintf(photo.thumb, sizeof(photo.thumb), "/thumb/%u", (unsigned)i);
      snprintf(photo.poster, sizeof(photo.poster), "/library/parts/%u", (unsigned)i);
      mpx_list_put(grid, app.grid.items, i, &photo);
    }
    render("photos");
    EXPECT(says(MPX_ICON_GRID) && says(MPX_ICON_PLAY),
           "an album and a video are marked");
    press(MPX_BTN_MENU);
    press(MPX_BTN_PLAY_PAUSE);
    EXPECT(app.panel_depth == 0u && app.screen == MPX_SCREEN_LIBRARY,
           "one has no options and does not play");
    press(MPX_BTN_RIGHT);
    press(MPX_BTN_ACCEPT);
    render("a photo that loads");
    EXPECT(app.screen == MPX_SCREEN_PHOTO && says("2 of 4") &&
               !strcmp(app.photo.path, "/library/parts/1") &&
               app.photo.load == MPX_LOAD_WANTED,
           "the file is asked for, not its thumbnail, tier %u", (unsigned)tiers[t]);

    /* Its pieces fill the screen without a gap, at its own shape. */
    app.photo.load = MPX_LOAD_READY;
    app.photo.w = tiers[t] == MPX_TIER_4 ? 504u : 1000u;
    app.photo.h = tiers[t] == MPX_TIER_4 ? 336u : 700u;
    app.photo.tile_w = tiers[t] == MPX_TIER_4 ? 252u : 1000u;
    app.photo.tile_h = tiers[t] == MPX_TIER_4 ? 64u : 256u;
    render("a photo");
    int32_t area = 0, left = INT16_MAX, right = 0, top = INT16_MAX, low = 0;
    for (size_t i = 0u; i < list.cmd_count; ++i) {
      const MpxDrawCmd *cmd = &list.cmds[i];
      if (cmd->type != MPX_DRAW_TEXTURE_QUAD)
        continue;
      const MpxRect r = cmd->rect;
      area += r.w * r.h;
      left = r.x < left ? r.x : left;
      top = r.y < top ? r.y : top;
      right = r.x + r.w > right ? r.x + r.w : right;
      low = r.y + r.h > low ? r.y + r.h : low;
    }
    EXPECT(area == (right - left) * (low - top) && area > 0,
           "%d pixels are drawn once each, of %d", (int)area,
           (int)((right - left) * (low - top)));
    EXPECT(abs((right - left) * app.photo.h - (low - top) * app.photo.w) <
                   4 * app.photo.w &&
               (right - left >= list.layout.viewport.w - 2 ||
                low - top >= list.layout.viewport.h - 2),
           "as large as it goes: %dx%d", (int)(right - left), (int)(low - top));

    wait_ms(3100u);
    render("without its name");
    EXPECT(!says("2 of 4"), "the name goes after a while");
    press(MPX_BTN_ACCEPT);
    render("asked for");
    EXPECT(says("2 of 4"), "and comes back");
    press(MPX_BTN_RIGHT);
    render("past an album");
    EXPECT(grid->focus == 4u && says("3 of 4"), "Right passes album and video");
    app.photo.load = MPX_LOAD_FAILED;
    render("one that failed");
    EXPECT(says("This photo could not be shown"), "a failure says so");
    press(MPX_BTN_R1);
    press(MPX_BTN_RIGHT);
    EXPECT(grid->focus == 5u, "the last one stays");
    press(MPX_BTN_BACK);
    EXPECT(app.screen == MPX_SCREEN_LIBRARY && grid->focus == 5u &&
               grid->load == MPX_LOAD_READY,
           "Back leads to the one last seen, without loading again");
    grid->focus = 3u;
    press(MPX_BTN_ACCEPT);
    EXPECT(app.screen == MPX_SCREEN_DETAIL && !strcmp(app.item.rating_key, "p3"),
           "a video has a page to play it from");
    press(MPX_BTN_BACK);
    EXPECT(app.screen == MPX_SCREEN_LIBRARY && grid->focus == 3u,
           "and Back returns");
    grid->focus = 2u;
    press(MPX_BTN_ACCEPT);
    EXPECT(app.screen == MPX_SCREEN_LIST && app.stack_depth == 1u &&
               strstr(app.grid.list.path, "/library/metadata/p2/children"),
           "an album opens as a list");
  }
}

/* A row of a search holds artists and albums as well. */
static void test_songs_in_a_mix(void) {
  start_live(MPX_TIER_2);
  MpxCatalogItem mix[4] = {
      title(MPX_ITEM_TRACK, "1", "One"), title(MPX_ITEM_ALBUM, "2", "Album"),
      title(MPX_ITEM_TRACK, "3", "Three"), title(MPX_ITEM_ALBUM, "4", "Last")};
  for (size_t i = 0u; i < 4u; ++i)
    mix[i].kind = MPX_MEDIA_MUSIC;
  fill(&app.home[0], "Music", "", mix, 4u);
  app.home_count = 1u;
  app.home_row = 0u;
  press(MPX_BTN_ACCEPT);
  EXPECT(app.music_on && !strcmp(app.playing.title, "One") &&
             app.screen == MPX_SCREEN_HOME,
         "a track plays from any row");
  mpx_app_step_song(&app, 1);
  EXPECT(!strcmp(app.playing.title, "Three"), "the next track, not the album");
  mpx_app_step_song(&app, 1);
  EXPECT(!app.music_on, "albums at the end are no songs either");

  /* A spoken book goes on where it was. */
  mix[0].view_offset_ms = 1000000u;
  fill(&app.home[0], "Music", "", mix, 1u);
  press(MPX_BTN_ACCEPT);
  EXPECT(app.player_pos_ms == 1000000u, "from its place");
  mpx_app_stop_player(&app);
  mix[0].view_offset_ms = 5700000u;
  fill(&app.home[0], "Music", "", mix, 1u);
  press(MPX_BTN_ACCEPT);
  EXPECT(app.player_pos_ms == 5700000u, "at 95 in 100 as well");
  mpx_app_stop_player(&app);
  mix[0].view_offset_ms = 5980000u;
  fill(&app.home[0], "Music", "", mix, 1u);
  press(MPX_BTN_ACCEPT);
  EXPECT(app.player_pos_ms == 0u, "or, near its end, from the beginning");
}

static void test_loader_guide(void) {
  Server server = {.grid_down = true};
  connect_loader(&server, MPX_TIER_4);
  settle(&server);
  (void)mpx_app_set_screen(&app, MPX_SCREEN_GUIDE);
  settle(&server);
  render("listings that did not load");
  EXPECT(!says("No listings"), "a row that failed to load is not empty");
  server.logged = 0u;
  settle(&server);
  EXPECT(count_requests(&server, "/grid?") == 0u, "and is not hammered");
  server.grid_down = false;
  wait_ms(30000u);
  settle(&server);
  render("listings");
  EXPECT(says("Reef"), "it is asked for again");

  /* A channel's logo is asked for where there is room to show it. */
  server = (Server){0};
  connect_loader(&server, MPX_TIER_2);
  settle(&server);
  (void)mpx_app_set_screen(&app, MPX_SCREEN_GUIDE);
  settle(&server);
  render("a channel with a logo");
  bool asked = false;
  for (size_t i = 0u; i < app.want_count; ++i)
    asked = asked || !strcmp(app.wants[i].path, "https://logos.test/ocean.png");
  EXPECT(asked, "the guide asks for the channel's logo");

  /* One slow answer at the start does not take Live TV away. */
  server = (Server){.dvrs_down = true};
  connect_loader(&server, MPX_TIER_4);
  settle(&server);
  EXPECT(!app.has_live_tv && app.home_load == MPX_LOAD_READY &&
             app.message[0] == '\0',
         "Home does not wait for the tuner");
  server.logged = 0u;
  settle(&server);
  EXPECT(server.logged == 0u, "nor hammers it");
  server.dvrs_down = false;
  wait_ms(30000u);
  settle(&server);
  EXPECT(app.has_live_tv, "Live TV arrives when the tuner answers");

  server = (Server){.dvrs_down = true};
  connect_loader(&server, MPX_TIER_4);
  settle(&server);
  (void)mpx_app_set_screen(&app, MPX_SCREEN_GUIDE);
  MpxLoaderEvent event;
  (void)step(&server, &event);
  render("a guide that did not load");
  EXPECT(!says("No channels"), "a guide that failed to load is not empty");
  server.dvrs_down = false;
  wait_ms(30000u);
  settle(&server);
  EXPECT(app.guide.channel_count == 1u, "and is asked for again");
}

/* What can go wrong is told in words: whole at every size, also beside an open
 * panel, and without numbers, addresses or JSON. */
static void test_plain_errors(void) {
  static const char *const whats[] = {
      "", "The code on screen still works.", "The current track keeps playing.",
      "You are still on the server you were using.",
      "A Playlist With Rather a Long Name was not deleted."};
  static const struct {
    MpxStatus st;
    uint16_t http;
    const char *why;
  } causes[] = {{MPX_ERR_IO, 0u, "could not be reached"},
                {MPX_ERR_TIMEOUT, 200u, "could not be reached"},
                {MPX_ERR_PROTOCOL, 403u, "does not allow"},
                {MPX_ERR_NOT_FOUND, 404u, "no longer has this"},
                {MPX_ERR_PROTOCOL, 429u, "is busy"},
                {MPX_ERR_PROTOCOL, 500u, "ran into a problem"},
                {MPX_ERR_PARSE, 200u, "could not read"}};
  static const char *const fixed[] = {
      "Plex could not be reached, so this is a demo and nothing in it plays. "
      "Multiplex keeps trying to connect.",
      "That server does not answer. You are still on the one you were using. Check "
      "that it is on, then try again.",
      "This server does not have what that room is watching. Ask the host to share "
      "theirs, then join again.",
      "This console could not get the video ready. You are still in the room, and "
      "it tries again by itself.",
      "The music stopped: this console lost its connection to your Plex server. "
      "Check the network, then press Play."};
  enum { WHATS = sizeof(whats) / sizeof(whats[0]),
         CAUSES = sizeof(causes) / sizeof(causes[0]),
         FIXED = sizeof(fixed) / sizeof(fixed[0]) };
  size_t shown = 0u;
  for (size_t t = 0u; t < TIERS; ++t)
    for (unsigned i = 0u; i < 4u * WHATS * CAUSES + FIXED; ++i)
      for (int panel = 0; panel < 2; ++panel) {
        char said[sizeof(app.message)];
        start_demo(tiers[t]);
        (void)mpx_app_set_screen(&app, MPX_SCREEN_LIBRARIES);
        if (i < 4u * WHATS * CAUSES) {
          const unsigned cause = i / 4u % CAUSES;
          client.last_status = causes[cause].http;
          client.last_plex = i % 2u != 0u;
          mpx_plex_explain(&client, causes[cause].st, whats[i / 4u / CAUSES],
                           i / 2u % 2u != 0u ? MPX_ITSELF_TRIES : MPX_VIEWER_TRIES,
                           said, sizeof(said));
          EXPECT(strstr(said, causes[cause].why) != NULL &&
                     strstr(said, i % 2u != 0u ? "Plex " : "our Plex server ") != NULL,
                 "says who and why: %s", said);
        } else {
          mpx_copy_text(said, sizeof(said), fixed[i - 4u * WHATS * CAUSES]);
        }
        EXPECT(said[strcspn(said, "0123456789/{}<>_")] == '\0', "plain: %s", said);
        if (panel != 0)
          mpx_panel_open(&app, MPX_PANEL_PROFILE);
        mpx_app_say(&app, said);
        render("a failure");
        /* The last line drawn is the message's own, down to its last word. */
        const char *last = "", *word = strrchr(said, ' ') + 1;
        for (size_t k = 0u; k < list.cmd_count; ++k)
          if (list.cmds[k].type == MPX_DRAW_GLYPH_RUN)
            last = run_text(&list.cmds[k]);
        const size_t n = strlen(last), w = strlen(word);
        EXPECT(n >= w && !strcmp(last + n - w, word),
               "tier %u%s shows all of '%s', to '%s'", (unsigned)tiers[t],
               panel != 0 ? " beside a panel" : "", said, last);
        ++shown;
      }
  start_demo(MPX_TIER_4);
  app.is_demo_mode = false;
  mpx_panel_open(&app, MPX_PANEL_INVITE);
  app.request.kind = MPX_REQUEST_NONE;
  render("no friends");
  EXPECT(says_part("Friends you add"), "an empty list says what goes in it");
  strcpy(app.panel_failed, "This list could not be loaded.");
  render("friends that did not load");
  EXPECT(!says_part("Friends you add") && says_part("could not be loaded"),
         "one that did not load does not call itself empty");
  printf("  [PASS] %zu messages of what went wrong\n", shown);
}

static void play_from_tile(Server *server, MpxItemType type, const char *key) {
  MpxCatalogItem of = title(type, key, "A List");
  if (type == MPX_ITEM_ALBUM || type == MPX_ITEM_ARTIST)
    of.kind = MPX_MEDIA_MUSIC;
  connect_loader(server, MPX_TIER_4);
  settle(server);
  mpx_nav_act(&app, &of, MPX_ACTION_PLAY);
  settle(server);
}

/* What Play starts can be far down a list that is not open. */
static void test_loader_play_list(void) {
  Server server = {0};
  play_from_tile(&server, MPX_ITEM_COLLECTION, "70");
  EXPECT(app.screen == MPX_SCREEN_PLAYER &&
             !strcmp(app.playing.rating_key, "70020"),
         "a collection starts with its first film, after twenty shows, not %s",
         app.playing.rating_key);
  play_from_tile(&server, MPX_ITEM_COLLECTION, "71");
  EXPECT(app.screen == MPX_SCREEN_HOME &&
             says_part("There is nothing here to play"),
         "one of shows says that there is nothing to play");
  play_from_tile(&server, MPX_ITEM_ALBUM, "60");
  EXPECT(app.music_on && !strcmp(app.playing.rating_key, "60080") &&
             app.player_pos_ms == 600000u,
         "a book goes on with the chapter it is at, not %s",
         app.playing.rating_key);
  mpx_app_finish_player(&app);
  settle(&server);
  EXPECT(!strcmp(app.playing.rating_key, "60081"), "and then with the next");
  play_from_tile(&server, MPX_ITEM_ARTIST, "62");
  EXPECT(!strcmp(app.playing.rating_key, "62000") && app.player_pos_ms == 0u,
         "an artist starts with the first song");

  /* Its page looks through all of it, and Play need not wait for that. */
  for (int early = 0; early < 2; ++early) {
    connect_loader(&server, MPX_TIER_4);
    settle(&server);
    MpxCatalogItem of = title(MPX_ITEM_COLLECTION, "70", "A Long List");
    of.duration_ms = 0u;
    mpx_app_open_item(&app, &of);
    if (early == 0) {
      settle(&server);
      render("a long collection");
      EXPECT(says("130 items") && says("Play"), "a show among them has no length");
    }
    press(MPX_BTN_ACCEPT);
    settle(&server);
    EXPECT(app.screen == MPX_SCREEN_PLAYER &&
               !strcmp(app.playing.rating_key, "70020"),
           "Play starts the twenty-first, not %s", app.playing.rating_key);
  }
  connect_loader(&server, MPX_TIER_4);
  settle(&server);
  MpxCatalogItem book = title(MPX_ITEM_ALBUM, "60", "A Long Book");
  book.kind = MPX_MEDIA_MUSIC;
  mpx_app_open_item(&app, &book);
  settle(&server);
  render("a long book");
  EXPECT(says("50h") && says("Resume"), "a book of a hundred parts says 50h: %s",
         mpx_play_list_head(&app).metadata);
  press(MPX_BTN_ACCEPT);
  settle(&server);
  EXPECT(!strcmp(app.playing.rating_key, "60080"), "and resumes at the 81st");
}

/* A list that did not load says so where it would be, and nowhere else. */
static void test_loader_list_failed(void) {
  Server server = {0};
  connect_loader(&server, MPX_TIER_4);
  settle(&server);
  mpx_panel_open(&app, MPX_PANEL_INVITE);
  app.value_count = 3u; /* Of a filter that was open before. */
  server.down = true;
  MpxLoaderEvent event;
  for (int i = 0; i < 20 && app.request.kind != MPX_REQUEST_NONE; ++i)
    (void)step(&server, &event);
  render("friends that did not load");
  size_t said = 0u;
  for (size_t i = 0u; i < list.cmd_count; ++i)
    said += strstr(run_text(&list.cmds[i]), "could not be loaded") != NULL;
  EXPECT(said == 1u, "said %zu times", said);

  /* The PIN's own answer is above its digits, not at the foot of the panel. */
  start_live(MPX_TIER_3);
  mpx_panel_open(&app, MPX_PANEL_PROFILE_PIN);
  mpx_app_say(&app, "That PIN is not right. Try again.");
  render("a wrong PIN");
  const MpxDrawCmd *wrong = find_text("That PIN is not right. Try again."),
                   *one = find_text("1");
  EXPECT(wrong != NULL && one != NULL && wrong->rect.y < one->rect.y &&
             one->rect.y - wrong->rect.y < 120,
         "a wrong PIN is told beside it");
}

static void test_loader_tune(void) {
  Server server = {.tune = "{\"MediaContainer\":{\"message\":\"Could not tune "
                           "channel. No free tuner.\"}}"};
  connect_loader(&server, MPX_TIER_4);
  settle(&server);
  (void)mpx_app_set_screen(&app, MPX_SCREEN_GUIDE);
  settle(&server);
  press(MPX_BTN_ACCEPT);
  MpxLoaderEvent event;
  EXPECT(app.request.kind == MPX_REQUEST_TUNE && !app.request.shown,
         "asked");
  server.logged = 0u;
  EXPECT(mpx_loader_step(&loader, &client, &app, &event) == MPX_OK &&
             server.logged == 0u,
         "nothing blocks before the spinner has been drawn");
  EXPECT(step(&server, &event) == MPX_OK &&
             count_requests(&server,
                            "POST /livetv/dvrs/12/channels/ch-1/tune") == 1u,
         "then the channel is tuned by its guide key");
  EXPECT(app.screen == MPX_SCREEN_GUIDE &&
             strstr(app.message, "Open Ocean could not be tuned") != NULL &&
             strstr(app.message, "No free tuner") != NULL,
         "a refusal inside HTTP 200 stays on the guide and says why: %s",
         app.message);
  server.tune = "{\"MediaContainer\":{\"message\":\"Error 0x80 at "
                "/var/lib/tuner\"}}";
  press(MPX_BTN_ACCEPT);
  (void)step(&server, &event);
  EXPECT(strstr(app.message, "Every tuner may be in use") != NULL &&
             strstr(app.message, "0x80") == NULL,
         "a reason that is not for people stays out: %s", app.message);

  server.tune = "{\"MediaContainer\":{\"MediaSubscription\":[{"
                "\"MediaGrabOperation\":[{\"Metadata\":{\"key\":"
                "\"/livetv/sessions/abc\",\"ratingKey\":\"9\"}}]}]}}";
  press(MPX_BTN_ACCEPT);
  EXPECT(step(&server, &event) == MPX_OK && app.screen == MPX_SCREEN_PLAYER &&
             !strcmp(app.stream_path, "/livetv/sessions/abc") &&
             app.player_kind == MPX_MEDIA_LIVE_TV,
         "a tuned channel plays its live session");
  EXPECT(app.live_channel == 1u && !strcmp(client.live_item, "9"),
         "it is known which channel plays, and as what");
  server.logged = 0u;
  (void)mpx_plex_end_live(&client, app.stream_path);
  EXPECT(count_requests(&server,
                        "GET /:/timeline?ratingKey=9&key=%2Flivetv%2Fsessions"
                        "%2Fabc&state=stopped&time=0&duration=1") == 1u,
         "a channel that stops hands its tuner back");
  EXPECT(mpx_plex_end_live(&client, "/library/metadata/1") ==
             MPX_ERR_INVALID_ARG,
         "only a live session has a tuner");

  /* The guide says what is on, not the tune, and ends it on the dot. */
  const uint32_t now = mpx_app_unix_s(&app);
  MpxGuideRow *row = &app.guide.rows[0];
  row->channel = 1u;
  row->count = 2u;
  row->programs[0] = (MpxProgram){now - 60u, now + 1u, "First", "", "", ""};
  row->programs[1] = (MpxProgram){now + 1u, now + 60u, "Second", "", "", ""};
  app.guide.window_s = now + 7200u;
  const MpxProgram *on_air = mpx_guide_on_air(&app);
  EXPECT(on_air != NULL && !strcmp(on_air->title, "First"),
         "the player knows its program after the guide has moved on");
  row->programs[0].ends_s = row->programs[1].begins_s = now;
  on_air = mpx_guide_on_air(&app);
  EXPECT(on_air != NULL && !strcmp(on_air->title, "Second"),
         "the next program starts where the last one ends");
}

/* Before typing: the categories most people look for come first. */
static void test_loader_browse(void) {
  Server server = {0};
  MpxLoaderEvent event;
  connect_loader(&server, MPX_TIER_4);
  settle(&server);
  empty_search();
  while (mpx_loader_step(&loader, &client, &app, &event) == MPX_OK &&
         event != MPX_LOADER_IDLE)
    wait_ms(16u);
  static const char *const first[][MPX_APP_BROWSE_ITEMS] = {
      {"ACTION", "Comedy", "Science fiction", "Mystery", "4-Koma manga", "Air force"},
      {"Бойовик", "Драма", "Комедія", "Трилер", "Фантастика", "Жахи"}};
  for (size_t b = 0u; b < 2u; ++b) {
    const MpxBrowse *of = &app.browse[b];
    EXPECT(of->list.total == MPX_APP_BROWSE_ITEMS, "%u of library %u",
           (unsigned)of->list.total, (unsigned)b);
    for (uint32_t i = 0u; i < MPX_APP_BROWSE_ITEMS; ++i) {
      const MpxCatalogItem *item = mpx_list_at(&of->list, of->items, i);
      EXPECT(item != NULL && !strcmp(item->title, first[b][i]), "%s at %u, not %s",
             first[b][i], (unsigned)i, item != NULL ? item->title : "nothing");
    }
  }
  EXPECT(!strcmp(app.browse[0].items[1].rating_key, "51"), "with its own key: %s",
         app.browse[0].items[1].rating_key);
  EXPECT(count_requests(&server, "/sections/2/categories") == 1u,
         "a server that sends them all is asked once");
}

static void test_loader_search(void) {
  Server server = {0};
  connect_loader(&server, MPX_TIER_4);
  settle(&server);
  (void)mpx_app_set_screen(&app, MPX_SCREEN_SEARCH);
  press(MPX_BTN_ACCEPT); /* a */
  wait_ms(500u);
  settle(&server);
  render("search results");
  EXPECT(says("Alpha"), "a search shows what it found");
  EXPECT(app.shelf_count == 2u && app.shelves[1].list.total == 3u &&
             !strcmp(app.shelves[1].items[0].title, "Ana Reyes"),
         "people too, if they can be opened, each of them once: %u",
         (unsigned)app.shelves[1].list.total);
  const MpxCatalogItem *both = &app.shelves[1].items[1];
  EXPECT(!strcmp(both->subtitle, "Movies \xC2\xB7 TV Shows") &&
             !strcmp(both->thumb, "/people/170") &&
             !strcmp(app.shelves[1].items[2].subtitle, "TV Shows"),
         "with every library that knows them, and apart from a namesake: %s",
         both->subtitle);
  MpxCatalogItem person = app.shelves[1].items[0];
  mpx_app_open_item(&app, &person);
  EXPECT(app.screen == MPX_SCREEN_DETAIL && !strcmp(app.item.title, "Ana Reyes") &&
             app.shelf_count == 2u,
         "and lead to what they are in");
  press(MPX_BTN_BACK);
  settle(&server);
  person = app.shelves[1].items[1];
  mpx_app_open_item(&app, &person);
  render("someone in two libraries, while that loads");
  EXPECT(app.screen == MPX_SCREEN_DETAIL && says_start("Movies with Tom Okafor") &&
             !says(MPX_ICON_MORE) && app.row == 1u,
         "a shelf for each library");
  settle(&server);
  EXPECT(app.shelf_count == 1u && app.shelves[0].list.total == 900u,
         "that has something with them");
  press(MPX_BTN_UP);
  EXPECT(app.row == 1u, "nothing is above it");
  press(MPX_BTN_RIGHT);
  press(MPX_BTN_ACCEPT);
  EXPECT(app.screen == MPX_SCREEN_DETAIL && app.item.type == MPX_ITEM_MOVIE,
         "a title opens");
  settle(&server);
  press(MPX_BTN_BACK);
  settle(&server);
  render("back from a title");
  EXPECT(says("Movies with Tom Okafor") && app.row == 1u && app.shelf_count == 1u &&
             app.shelves[0].list.focus == 1u,
         "and Back returns to where it was");
  press(MPX_BTN_BACK);
  settle(&server);
  app.row = 0u;

  /* What is listed answers the query above it, or nothing is listed. */
  press(MPX_BTN_ACCEPT); /* aa */
  wait_ms(500u);
  server.down = true;
  MpxLoaderEvent event;
  EXPECT(step(&server, &event) == MPX_OK && app.message[0] != '\0',
         "a failed search is said");
  render("failed search");
  EXPECT(!says("Alpha") && !says_start("No results for"),
         "a failed search shows neither old results nor none");
  server.down = false;
  wait_ms(6000u);
  settle(&server);
  render("search again");
  EXPECT(says("Alpha"), "it is asked again when the server is back");

  EXPECT(app.libraries[0].keys == MPX_KEYS_LATIN &&
             app.libraries[1].keys == MPX_KEYS_CYRILLIC,
         "a library's language says its alphabet");

  /* Korean goes out in syllables. */
  app.keys = MPX_KEYS_KOREAN;
  app.query[0] = '\0';
  korean_keys("ㄱㅣㅅㅐㅇㅊ");
  EXPECT(!strcmp(app.query, "기생ㅊ"), "on the way to a word: %s", app.query);
  wait_ms(500u);
  settle(&server);
  EXPECT(strstr(server.last, "query=%EA%B8%B0%EC%83%9D&limit") != NULL,
         "without the letter begun: %s", server.last);

  /* Every byte of a letter is encoded, however long the text. */
  app.composing = false;
  strcpy(app.query, "ст");
  app.shelves_load = MPX_LOAD_WANTED;
  settle(&server);
  EXPECT(strstr(server.last, "/hubs/search?query=%D1%81%D1%82&limit=10&") != NULL,
         "Cyrillic is encoded: %s", server.last);
  app.query[0] = '\0';
  for (int i = 0; i < 31; ++i)
    strcat(app.query, "ჰ");
  app.shelves_load = MPX_LOAD_WANTED;
  settle(&server);
  EXPECT(strstr(server.last, "%E1%83%B0&limit=10&excludeElements=") != NULL &&
             strstr(server.last, "excludeFields=tagline,file") != NULL &&
             app.shelves_load == MPX_LOAD_READY,
         "so is a full field, with all that follows it");
}

/* Plex switched, but the profile's server could not be asked for. */
static void test_loader_switch(void) {
  Server server = {.resources_down = true};
  connect_loader(&server, MPX_TIER_4);
  settle(&server);
  strcpy(client.account_name, "Parent");
  client.account_id = 7u;
  app.people_count = 1u;
  app.people[0] = (MpxPerson){.id = 9u, .key = "u-9", .name = "Kid"};
  for (int i = 0; i < 2; ++i) {
    app.message[0] = '\0';
    app.request = (MpxRequest){.kind = MPX_REQUEST_SWITCH_PROFILE};
    MpxLoaderEvent event;
    (void)step(&server, &event);
    EXPECT(event != MPX_LOADER_TOKEN && !strcmp(client.token, "token") &&
               !strcmp(client.account_token, "token") &&
               client.account_id == 7u &&
               !strcmp(client.account_name, "Parent"),
           "a switch that fails halfway leaves the old profile signed in");
    EXPECT(app.home_count > 0u &&
               (strstr(app.message, "That profile has no server.") != NULL) == (i == 1),
           "and says so: %s", app.message);
    server.resources_down = false; /* Now it has no server at all. */
  }
}

static void test_loader_history(void) {
  Server server = {0};
  connect_loader(&server, MPX_TIER_4);
  settle(&server);
  press(MPX_BTN_DOWN);
  EXPECT(app.home_row == 1u, "on Continue Watching");
  press(MPX_BTN_MENU);
  while (!mpx_panel_focused(&app, "Mark Watched"))
    press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  MpxLoaderEvent event;
  (void)step(&server, &event);
  EXPECT(app.home[1].list.total == 1u && app.panel_depth == 1u &&
             app.message[0] != '\0' && app.request.kind == MPX_REQUEST_NONE,
         "a refused change leaves everything as it was, and says so");
  server.tune = ""; /* Scrobbles succeed now. */
  press(MPX_BTN_ACCEPT);
  (void)step(&server, &event);
  EXPECT(count_requests(&server, "/:/scrobble?") == 2u &&
             app.panel_depth == 0u && app.home_count == 2u,
         "an accepted one closes the panel and drops the finished title");
}

/* ---- Touch ---------------------------------------------------------------- */

static void finger(bool down, int x, int y, uint32_t ms) {
  const MpxInputState input = {
      .touching = down, .touch_x = (int16_t)x, .touch_y = (int16_t)y};
  EXPECT(mpx_app_tick(&app, &input, app.now_ms + ms) == MPX_OK, "touch tick");
}

static void tap_at(int x, int y) {
  finger(true, x, y, 16u);
  finger(false, 0, 0, 60u);
}

static void tap_middle(MpxRect r) { tap_at(r.x + r.w / 2, r.y + r.h / 2); }

static void tap_text(const char *text) {
  const MpxDrawCmd *cmd = find_text(text);
  EXPECT(cmd != NULL, "'%s' is on screen to tap", text);
  if (cmd != NULL)
    tap_middle(cmd->rect);
}

static const MpxTouchTarget *target(MpxTouchKind kind, uint32_t index) {
  for (size_t i = app.touch.count; i > 0u; --i)
    if (app.touch.targets[i - 1u].kind == kind &&
        app.touch.targets[i - 1u].index == index)
      return &app.touch.targets[i - 1u];
  EXPECT(false, "a target of kind %d for %u", (int)kind, (unsigned)index);
  return &app.touch.targets[0];
}

static void swipe(int dx, int dy) {
  enum { STEPS = 10 };
  const MpxRect vp = list.layout.viewport;
  for (int i = 0; i <= STEPS; ++i)
    finger(true, vp.w / 2 + dx * i / STEPS, vp.h / 2 + dy * i / STEPS, 16u);
  finger(false, 0, 0, 16u);
}

static void test_touch_browse(void) {
  start_demo(MPX_TIER_3);
  press(MPX_BTN_DOWN);
  render("home");
  tap_middle(target(MPX_TOUCH_TILE, 2u)->rect);
  EXPECT(app.screen == MPX_SCREEN_DETAIL &&
             !strcmp(app.item.title, "Kestrel Run"),
         "a tap opens the title under the finger, not the focused one");
  render("title");
  tap_text("Back");
  EXPECT(app.screen == MPX_SCREEN_HOME && app.home[1].list.focus == 2u,
         "the Back hint goes back");
  render("home again");
  const MpxTouchTarget first = *target(MPX_TOUCH_TILE, 0u);
  finger(true, first.rect.x + 5, first.rect.y + 5, 16u);
  finger(true, first.rect.x + 7, first.rect.y + 5, 600u);
  EXPECT(app.panel_depth == 1u && app.home[1].list.focus == 0u,
         "a long press opens the options of what it is on");
  finger(false, 0, 0, 16u);
  EXPECT(app.screen == MPX_SCREEN_HOME && app.panel_depth == 1u,
         "and letting go does nothing more");
  render("options");
  tap_at(first.rect.x + 5, first.rect.y + 5);
  EXPECT(app.panel_depth == 0u && app.screen == MPX_SCREEN_HOME,
         "a tap beside the panel closes it and reaches nothing under it");
  render("home without options");
  tap_middle(target(MPX_TOUCH_RAIL, 0u)->rect);
  EXPECT(app.menu_open, "the rail opens the menu");
  render("menu");
  tap_text("Search");
  EXPECT(!app.menu_open && app.screen == MPX_SCREEN_SEARCH, "a menu row opens");
  render("search");
  tap_text("m");
  EXPECT(!strcmp(app.query, "m"), "a key types its letter");
}

static void test_touch_swipe(void) {
  start_demo(MPX_TIER_3);
  render("home");
  swipe(0, -150);
  EXPECT(app.home_row == 1u && app.screen == MPX_SCREEN_HOME,
         "a swipe up brings the next shelf and opens nothing");
  swipe(-300, 0);
  EXPECT(app.home[1].list.focus == 2u, "a swipe left moves two tiles on (%u)",
         (unsigned)app.home[1].list.focus);
  swipe(10, 4);
  EXPECT(app.screen == MPX_SCREEN_HOME || app.screen == MPX_SCREEN_DETAIL,
         "a shaky tap is still a tap");
  /* The finger went down and up while a request held up the tick. */
  start_demo(MPX_TIER_3);
  press(MPX_BTN_DOWN);
  render("home");
  const MpxRect r = target(MPX_TOUCH_TILE, 1u)->rect;
  MpxInputState input = {.touching = true,
                         .touch_x = (int16_t)(r.x + 9),
                         .touch_y = (int16_t)(r.y + 9)};
  mpx_app_touch(&app, &input, app.now_ms + 10u);
  input.touching = false;
  mpx_app_touch(&app, &input, app.now_ms + 20u);
  wait_ms(30u);
  EXPECT(app.screen == MPX_SCREEN_DETAIL, "a tap during a wait is not lost");
}

static void test_touch_player(void) {
  start_demo(MPX_TIER_3);
  render("home");
  press(MPX_BTN_PLAY_PAUSE);
  EXPECT(app.screen == MPX_SCREEN_PLAYER, "playing");
  wait_ms(6000u);
  render("player");
  EXPECT(app.hud == MPX_HUD_HIDDEN, "controls are hidden");
  tap_at(640, 300);
  EXPECT(app.hud == MPX_HUD_BAR && !app.player_paused,
         "a tap on the picture shows the controls and does not pause");
  render("controls");
  const MpxTouchTarget track = *target(MPX_TOUCH_SEEK, 0u);
  tap_at(track.rect.x + track.rect.w / 2, track.rect.y + track.rect.h / 2);
  wait_ms(500u);
  EXPECT(app.player_seek && app.player_pos_ms > app.player_dur_ms * 49u / 100u &&
             app.player_pos_ms < app.player_dur_ms * 51u / 100u,
         "a tap halfway along the track goes there");
  render("controls after a seek");
  const uint64_t before = app.player_pos_ms;
  swipe(260, 0);
  EXPECT(app.scrubbing && app.scrub_ms > before, "a swipe right goes ahead");
  wait_ms(500u);
  render("controls");
  tap_middle(target(MPX_TOUCH_HUD, MPX_HUD_BUTTONS)->rect);
  EXPECT(app.panel_depth > 0u, "a button opens its panel");
  while (app.panel_depth > 0u)
    press(MPX_BTN_BACK);
  app.hud = MPX_HUD_BAR;
  render("controls");
  tap_at(640, 300);
  EXPECT(app.hud == MPX_HUD_HIDDEN && app.screen == MPX_SCREEN_PLAYER,
         "and a tap on the picture hides them again");
}

static void test_touch_pages(void) {
  start(MPX_TIER_3);
  mpx_copy_text(app.pin_code, sizeof(app.pin_code), "Z9Q2");
  render("sign-in");
  tap_middle(find_text("Get a New Code")->rect);
  EXPECT(app.new_code, "the button asks for a new code");

  start_live(MPX_TIER_3);
  open_first_library();
  app.tab_mask = 31u;
  render("tabs");
  tap_text("Library");
  EXPECT(app.tab == MPX_TAB_LIBRARY && app.row == 0u, "a tab opens");
  render("library");
  tap_text("By Title");
  EXPECT(app.panel_depth == 1u && app.panel[0].kind == MPX_PANEL_SORT,
         "a chip opens its choices");

  enum { NOW = 1798059000 };
  start_live(MPX_TIER_3);
  app.unix_origin_s = NOW - (int64_t)(app.now_ms / 1000u);
  MpxGuide *guide = &app.guide;
  guide->load = MPX_LOAD_READY;
  guide->channel_count = 2u;
  strcpy(guide->channels[0].title, "Open Ocean");
  strcpy(guide->channels[1].title, "Kitchen");
  (void)mpx_app_set_screen(&app, MPX_SCREEN_GUIDE);
  render("guide before its listings");
  const uint32_t window = guide->window_s;
  guide->rows[0] =
      (MpxGuideRow){.channel = 1u, .window_s = window, .count = 2u};
  guide->rows[0].programs[0] =
      (MpxProgram){window, window + 3600u, "Reef", "", "", ""};
  guide->rows[0].programs[1] =
      (MpxProgram){window + 3600u, window + 7200u, "Tides", "", "", ""};
  render("guide");
  tap_text("Tides");
  EXPECT(strstr(app.message, "Tides starts at") != NULL,
         "a tap on a later program says when it starts: %s", app.message);
  render("guide");
  tap_text("Kitchen");
  EXPECT(app.request.kind == MPX_REQUEST_TUNE && app.request.index == 1u,
         "a tap on a channel tunes it");
  render("tuning");
  tap_text("Reef");
  EXPECT(app.request.index == 1u, "nothing else is tuned meanwhile");
  tap_text("Back");
  EXPECT(app.request.kind == MPX_REQUEST_NONE, "Back calls it off");
}

/* ---- Pointing -------------------------------------------------------------- */

static void point(int x, int y, uint32_t ms) {
  const MpxInputState input = {
      .pointing = true, .pointer_x = (int16_t)x, .pointer_y = (int16_t)y};
  EXPECT(mpx_app_tick(&app, &input, app.now_ms + ms) == MPX_OK, "pointer tick");
}

/* From the middle of nowhere, in the steps a hand makes. */
static void sweep(int x, int y) {
  const int from_x = app.pointer.x, from_y = app.pointer.y;
  for (int i = 1; i <= 12; ++i)
    point(from_x + (x - from_x) * i / 12, from_y + (y - from_y) * i / 12, 16u);
}

static void point_press(uint32_t button) {
  const MpxInputState input = {.buttons_pressed = button,
                               .buttons_held = button,
                               .pointing = true,
                               .pointer_x = app.pointer.x,
                               .pointer_y = app.pointer.y};
  EXPECT(mpx_app_tick(&app, &input, app.now_ms + 16u) == MPX_OK, "press");
}

static void test_pointer_focus(void) {
  start_demo(MPX_TIER_4);
  press(MPX_BTN_DOWN); /* Posters: four whole ones and a cut one. */
  render("posters");
  const MpxRect second = target(MPX_TOUCH_TILE, 1u)->rect;
  const MpxRect third = target(MPX_TOUCH_TILE, 2u)->rect;
  const int32_t scroll = app.home[1].list.scroll_to;
  point(300, 60, 16u);
  point(302, 61, 16u);
  EXPECT(!app.pointer.shown, "a hand at rest shows no pointer");
  sweep(third.x + 20, third.y + 40);
  EXPECT(app.pointer.shown && app.home[1].list.focus == 2u &&
             app.home[1].list.scroll_to == scroll,
         "pointing moves focus and scrolls nothing");
  render("pointing");
  sweep(second.x + 20, second.y + 40);
  EXPECT(app.home[1].list.focus == 1u, "and on to the next");

  const MpxRect cut = target(MPX_TOUCH_TILE, 4u)->rect;
  EXPECT(cut.x + cut.w > list.layout.viewport.w, "the fifth is cut off");
  sweep(cut.x + 10, cut.y + 40);
  EXPECT(app.home[1].list.focus == 3u,
         "passing over a cut one leaves focus on the last whole one");
  sweep(second.x + 20, second.y + 40);

  /* The pad takes over, and the hand that still trembles does not. */
  point_press(MPX_BTN_RIGHT);
  EXPECT(!app.pointer.shown && app.home[1].list.focus == 2u,
         "a direction hides the pointer");
  for (int i = 0; i < 200; ++i)
    point(second.x + 20 + i % 5, second.y + 40 - i % 4, 16u);
  EXPECT(!app.pointer.shown && app.home[1].list.focus == 2u,
         "trembling does not bring it back");
  for (int i = 0; i < 200; ++i)
    point(second.x + 20 + i / 4, second.y + 40, 50u);
  EXPECT(!app.pointer.shown, "nor does a slow drift");
  /* The page moves under a still pointer, and focus stays with the pad. */
  sweep(second.x + 90, second.y + 120);
  EXPECT(app.pointer.shown, "a swing does");
  const uint32_t focus = app.home[1].list.focus;
  render("again");
  for (int i = 0; i < 20; ++i)
    point(app.pointer.x + i % 2, app.pointer.y, 16u);
  EXPECT(app.home[1].list.focus == focus, "a still pointer moves nothing");

  for (int i = 0; i < 300; ++i)
    point(app.pointer.x, app.pointer.y, 16u);
  EXPECT(!app.pointer.shown, "put down, it hides");
  sweep(second.x + 10, second.y + 10);
  EXPECT(app.pointer.shown, "and comes back when picked up");
  wait_ms(100u);
  EXPECT(app.pointer.shown, "a glitch does not hide it");
  wait_ms(300u);
  EXPECT(!app.pointer.shown, "pointing away does");
}

static void test_pointer_press(void) {
  start_demo(MPX_TIER_4);
  press(MPX_BTN_DOWN);
  render("posters");
  const MpxRect third = target(MPX_TOUCH_TILE, 2u)->rect;
  point(300, 60, 16u);
  sweep(third.x + 20, third.y + 40);
  render("pointing");
  point_press(MPX_BTN_ACCEPT);
  EXPECT(app.screen == MPX_SCREEN_DETAIL &&
             !strcmp(app.item.title, "Kestrel Run"),
         "A opens what it points at");
  render("title");
  const uint8_t col = app.col;
  sweep(400, 330);
  render("title");
  sweep(330, 90);
  render("title");
  point_press(MPX_BTN_ACCEPT);
  EXPECT(app.screen == MPX_SCREEN_DETAIL && app.col == col &&
             app.request.kind == MPX_REQUEST_NONE,
         "A on nothing does nothing");

  /* Play shrinks as it loses focus, and its neighbours move under the pointer. */
  app.col = 0u;
  render("title");
  const MpxTouchTarget *more = NULL;
  for (size_t i = 0u; i < app.touch.count; ++i)
    if (app.touch.targets[i].kind == MPX_TOUCH_CELL &&
        (more == NULL || app.touch.targets[i].col > more->col))
      more = &app.touch.targets[i];
  EXPECT(more != NULL && more->col > 1, "there are several buttons");
  const int16_t last = more != NULL ? more->col : 0;
  if (more != NULL)
    point(more->rect.x + more->rect.w - 4, more->rect.y + 10, 16u);
  EXPECT(app.col == last, "the last one lights up");
  render("title");
  point_press(MPX_BTN_ACCEPT);
  EXPECT(app.panel_depth == 1u, "and A presses it, though it moved away");
  point_press(MPX_BTN_BACK);
  while (app.screen != MPX_SCREEN_DETAIL && app.screen != MPX_SCREEN_HOME)
    point_press(MPX_BTN_BACK);
  if (app.screen == MPX_SCREEN_DETAIL)
    point_press(MPX_BTN_BACK);
  EXPECT(app.screen == MPX_SCREEN_HOME, "B goes back wherever it points");
}

static void test_pointer_edges(void) {
  start_demo(MPX_TIER_4);
  press(MPX_BTN_DOWN);
  render("posters");
  MpxList *shelf = &app.home[1].list;
  point(300, 60, 16u);
  sweep(300, 300);
  render("pointing");
  sweep(630, 300);
  const uint32_t from = shelf->focus;
  uint32_t steps = 0u, soonest = UINT32_MAX, since = 0u, was = from;
  for (int i = 0; i < 240; ++i) { /* 3.8 s, with the tremble of a hand. */
    point(630 + i % 5, 300 - i % 5, 16u);
    render("at the edge");
    since += 16u;
    if (shelf->focus != was) {
      soonest = since < soonest ? since : soonest;
      since = 0u;
      was = shelf->focus;
      ++steps;
    }
  }
  EXPECT(shelf->focus > from && soonest >= 440u && steps <= 6u,
         "the edge goes on one at a time (%u steps, %u ms apart)", steps,
         soonest);
  for (int i = 0; i < 400; ++i) {
    point(630, 300, 16u);
    render("held still at the edge");
  }
  EXPECT(shelf->focus + 1u == shelf->total && app.pointer.shown,
         "a steady hand goes on to the end");
  while (shelf->focus + 1u < shelf->total)
    point_press(MPX_BTN_RIGHT);
  render("end");
  point(300, 60, 16u);
  sweep(10, 300);
  for (int i = 0; i < 700; ++i) {
    point(10 + i % 5, 300 - i % 5, 16u);
    render("at the left edge");
  }
  EXPECT(shelf->focus == 0u && !app.menu_open,
         "the left edge goes back to the start and opens no menu");
}

static void test_pointer_lists(void) {
  start_demo(MPX_TIER_4);
  render("home");
  press(MPX_BTN_MENU);
  render("options");
  MpxPanelLevel *level = &app.panel[0];
  point(300, 60, 16u);
  const MpxRect last = target(MPX_TOUCH_PANEL, 3u)->rect;
  sweep(last.x + 40, last.y + 10);
  render("options");
  EXPECT(level->focus == 3u && target(MPX_TOUCH_PANEL, 3u)->rect.y == last.y,
         "rows stay under the pointer");
  point_press(MPX_BTN_BACK);
  EXPECT(app.panel_depth == 0u, "B closes it");

  /* More channels than fit: the pad keeps focus near the top of the guide. */
  start_live(MPX_TIER_4);
  app.unix_origin_s = 1798059000 - (int64_t)(app.now_ms / 1000u);
  app.guide.load = MPX_LOAD_READY;
  app.guide.channel_count = 20u;
  for (uint32_t i = 0u; i < 20u; ++i)
    snprintf(app.guide.channels[i].title, sizeof(app.guide.channels[i].title),
             "Channel %u", (unsigned)i);
  (void)mpx_app_set_screen(&app, MPX_SCREEN_GUIDE);
  render("guide");
  const MpxRect fifth = target(MPX_TOUCH_GUIDE, 4u)->rect;
  point(300, 60, 16u);
  sweep(fifth.x + 30, fifth.y + 10);
  render("guide");
  EXPECT(app.guide.focus == 4u &&
             target(MPX_TOUCH_GUIDE, 4u)->rect.y == fifth.y,
         "channels stay under the pointer");
}

static void test_pointer_player(void) {
  start_demo(MPX_TIER_4);
  render("home");
  press(MPX_BTN_PLAY_PAUSE);
  wait_ms(6000u);
  render("player");
  EXPECT(app.hud == MPX_HUD_HIDDEN, "controls are hidden");
  point(300, 200, 16u);
  sweep(340, 210);
  EXPECT(!app.pointer.shown && app.hud == MPX_HUD_HIDDEN,
         "a small move does not disturb a film");
  sweep(500, 300);
  EXPECT(app.pointer.shown && app.hud == MPX_HUD_BAR, "a swing does");
  render("controls");
  point_press(MPX_BTN_ACCEPT);
  EXPECT(app.player_paused, "A on the picture pauses");
  render("controls");
  const MpxTouchTarget track = *target(MPX_TOUCH_SEEK, 0u);
  sweep(track.rect.x + track.rect.w / 2, track.rect.y + track.rect.h / 2);
  EXPECT(!app.scrubbing, "passing over the track seeks nowhere");
  point_press(MPX_BTN_ACCEPT);
  EXPECT(app.scrubbing || app.player_seek, "A on it does");

  /* The card that says why playback stopped. */
  mpx_app_fail_player(&app, MPX_FAILURE_SERVER);
  press(0u);
  render("stopped");
  EXPECT(app.quality == 0u && app.prompt_col == 0u, "Retry is lit first");
  const MpxTouchTarget lower = *target(MPX_TOUCH_PROMPT, 1u);
  sweep(lower.rect.x + lower.rect.w / 2, lower.rect.y + lower.rect.h / 2);
  EXPECT(app.prompt_col == 1u && app.player_failed != MPX_FAILURE_NONE,
         "pointing lights a button of the card, and does not press it");
  render("stopped");
  point_press(MPX_BTN_ACCEPT);
  EXPECT(app.player_failed == MPX_FAILURE_NONE && app.quality == 1u,
         "A presses it");
}

/* Pointing at the side of a wide screen, where the page has no columns. */
/* The bar that says what plays, on a page of songs. */
static void test_pointer_song(void) {
  open_songs(MPX_TIER_4, 3u);
  press(MPX_BTN_PLAY_PAUSE);
  render("songs");
  const MpxRect bar = target(MPX_TOUCH_SONG, 0u)->rect;
  const MpxRect second = target(MPX_TOUCH_TILE, 1u)->rect;
  point(300, 60, 16u);
  sweep(bar.x + bar.w / 2, bar.y + bar.h / 2);
  EXPECT(app.on_song, "pointing at the bar lights it up");
  sweep(second.x + 20, second.y + second.h / 2);
  EXPECT(!app.on_song && app.grid.list.focus == 1u,
         "and a song takes the light back");
  sweep(bar.x + bar.w / 2, bar.y + bar.h / 2);
  render("the bar");
  point_press(MPX_BTN_ACCEPT);
  EXPECT(app.screen == MPX_SCREEN_MUSIC && app.music_on,
         "A opens what plays, in large");
}

static void test_pointer_beside(void) {
  start_demo(MPX_TIER_4);
  render("home");
  point(300, 60, 16u);
  sweep(-90, 200);
  render("beside the page");
  EXPECT(app.pointer.shown &&
             list.cmds[list.cmd_count - 1u].flags == MPX_DRAW_FLAG_ANYWHERE &&
             list.cmds[list.cmd_count - 1u].rect.x < 0,
         "the pointer is drawn there");
}

int main(void) {
  test_pointer_focus();
  test_pointer_press();
  test_pointer_edges();
  test_pointer_lists();
  test_pointer_player();
  test_pointer_song();
  test_pointer_beside();
  test_start();
  test_home_focus();
  test_hint_space();
  test_held_button();
  test_touch_browse();
  test_touch_swipe();
  test_touch_player();
  test_touch_pages();
  test_menu();
  test_grid();
  test_focused_poster_is_whole();
  test_next_shelf();
  test_focused_poster_is_named();
  test_tabs();
  test_tabs_say_there_are_more();
  test_rail_stands_clear();
  test_search();
  test_alphabets();
  test_korean();
  test_guide();
  test_guide_gaps();
  test_guide_now_line();
  test_titles_of_other_languages();
  test_initials();
  test_tall_lines();
  test_wrapping();
  test_cutting();
  test_artwork_that_failed();
  test_title_logo();
  test_player();
  test_player_people();
  test_seek_to_end();
  test_corner_gaps();
  test_player_frame();
  test_live_skip();
  test_triggers();
  test_held_shoulders();
  test_remote_hints();
  test_held_pace();
  test_next_episode();
  test_up_next();
  test_chapters();
  test_playback_failed();
  test_channel_failed();
  test_room_failed();
  test_page_options();
  test_playlists();
  test_filters();
  test_delete_playlist();
  test_cut_circle();
  test_player_settings();
  test_lobby();
  test_room_follows_start();
  test_next_together();
  test_next_stays();
  test_leave_listed_room();
  test_past_the_end();
  test_watched_options();
  test_live_pages();
  test_offline_label();
  test_reach_page();
  test_reach_profiles();
  test_perf_line();
  test_hints();
  test_sign_out();
  test_places();
  test_room_around_focus();
  test_backdrop_of_its_own();
  test_skip_hints();
  test_artwork_budget();
  test_skeletons();
  test_letters_have_room();
  test_waiting_start();
  test_recents();
  test_menu_kept();
  test_search_before_typing();
  test_browse_libraries();
  test_plain_errors();
  test_loader_home();
  test_loader_pages();
  test_last_home();
  test_room_arrives();
  test_known_pages();
  test_steady_buttons();
  test_watchlist_page();
  test_folded_tracks();
  test_person_shelves();
  test_loader_people();
  test_auto_play();
  test_loader_unknown();
  test_loader_browse();
  test_loader_search();
  test_loader_switch();
  test_album();
  test_songs();
  test_back_past_the_music();
  test_song_playlist();
  test_play_list();
  test_collection_page();
  test_film_list();
  test_backdrops();
  test_mosaic_backdrop();
  test_whole_frames();
  test_continue_watching();
  test_channel_logos();
  test_collection_of_shows();
  test_collection_tile();
  test_book_page();
  test_long_song();
  test_speeds();
  test_left_alone();
  test_music_left_alone();
  test_photos();
  test_songs_in_a_mix();
  test_loader_filters();
  test_page_gone();
  test_loader_guide();
  test_loader_play_list();
  test_loader_list_failed();
  test_loader_tune();
  test_loader_history();
  if (g_failures != 0) {
    fprintf(stderr, "FAILED with %d interface check(s).\n", g_failures);
    return 1;
  }
  printf("  [PASS] Console interface: focus, menu, grid, search, guide, player, "
         "rooms, watched state, hints and loader\n");
  return 0;
}
