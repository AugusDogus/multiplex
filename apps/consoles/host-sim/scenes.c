/* Every page at every tier from fixed data: the visual oracle, and what the
 * 480i gate checks on each run. Needs no server. */
#include "scenes.h"

#include <stdio.h>
#include <string.h>

enum { NOW_S = 1798059000 }; /* 23 Dec 2026, 20:50 UTC. */

static void press(MpxApp *app, uint32_t button) {
  MpxInputState input = {.buttons_pressed = button};
  (void)mpx_app_tick(app, &input, app->now_ms + 400u);
}

static void rest(MpxApp *app) {
  MpxInputState idle = {0};
  (void)mpx_app_tick(app, &idle, app->now_ms + 400u);
  (void)mpx_app_tick(app, &idle, app->now_ms + 400u);
}

static const MpxCatalogItem *movie(const MpxApp *app, uint32_t i) {
  return mpx_list_at(&app->home[1].list, app->home[1].items, i % 6u);
}

static const MpxCatalogItem *episode(const MpxApp *app, uint32_t i) {
  return mpx_list_at(&app->home[2].list, app->home[2].items, i % 6u);
}

static void fill_shelf(MpxShelf *shelf, const char *heading, MpxTileShape shape,
                       uint32_t count) {
  mpx_list_init(&shelf->list, shelf->items, MPX_APP_SHELF_ITEMS,
                MPX_APP_SHELF_PAGE, shape, heading);
  shelf->list.total = count;
  shelf->list.load = MPX_LOAD_READY;
}

static void home(MpxApp *app) { rest(app); }

static void home_down(MpxApp *app) {
  press(app, MPX_BTN_DOWN);
  press(app, MPX_BTN_RIGHT);
  press(app, MPX_BTN_RIGHT);
  rest(app);
}

static void home_loading(MpxApp *app) {
  app->home_count = 0u;
  app->home_load = MPX_LOAD_WANTED;
  rest(app);
}

static void menu(MpxApp *app) {
  app->has_live_tv = true;
  app->libraries[2] = app->libraries[0];
  strcpy(app->libraries[2].key, "7");
  strcpy(app->libraries[2].title, "Home Videos and Old Tapes");
  app->libraries[2].pinned = false;
  app->library_count = 3u;
  rest(app);
  press(app, MPX_BTN_LEFT);
}

static void item_options(MpxApp *app) {
  app->is_demo_mode = false;
  app->home[0].items[0].view_offset_ms = 2918400u;
  rest(app);
  press(app, MPX_BTN_MENU);
  press(app, MPX_BTN_DOWN);
}

static void profile(MpxApp *app) {
  press(app, MPX_BTN_LEFT);
  press(app, MPX_BTN_UP);
  press(app, MPX_BTN_UP);
  press(app, MPX_BTN_ACCEPT);
  rest(app);
}

static void profile_pin(MpxApp *app) {
  profile(app);
  press(app, MPX_BTN_ACCEPT);
  app->request.kind = MPX_REQUEST_NONE;
  app->people_count = 2u;
  strcpy(app->people[0].name, "Augie");
  app->people[0].chosen = true;
  strcpy(app->people[1].name, "Maya");
  app->people[1].locked = true;
  press(app, MPX_BTN_DOWN);
  press(app, MPX_BTN_ACCEPT);
  press(app, MPX_BTN_ACCEPT);
}

static void library_grid(MpxApp *app) {
  static const char letters[] = "#ABCDEFGHIJKLMNOPQRSTUVWXYZ";
  press(app, MPX_BTN_LEFT);
  press(app, MPX_BTN_DOWN);
  press(app, MPX_BTN_ACCEPT); /* Movies. */
  app->tab_mask = 31u;
  app->tabs_load = MPX_LOAD_READY;
  press(app, MPX_BTN_R1); /* Library. */
  MpxList *list = &app->grid.list;
  list->load = MPX_LOAD_READY;
  list->total = 870u;
  for (uint32_t i = 0u; i < MPX_APP_GRID_ITEMS; ++i)
    mpx_list_put(list, app->grid.items, i, movie(app, i));
  app->letters_load = MPX_LOAD_READY;
  for (size_t i = 0u; i < 27u; ++i) {
    app->letters[i].label[0] = letters[i];
    app->letters[i].offset = (uint32_t)i * 32u;
  }
  app->letter_count = 27u;
  press(app, MPX_BTN_DOWN);
  press(app, MPX_BTN_RIGHT);
  rest(app);
}

static void library_letters(MpxApp *app) {
  library_grid(app);
  for (int i = 0; i < 6; ++i)
    press(app, MPX_BTN_RIGHT);
  press(app, MPX_BTN_DOWN);
  press(app, MPX_BTN_UP);
  rest(app);
}

static void library_categories(MpxApp *app) {
  static const char *const names[] = {"Action",      "Adventure", "Animation",
                                      "Comedy",      "Crime",     "Documentary",
                                      "Drama",       "Family",    "Fantasy",
                                      "Science Fiction"};
  library_grid(app);
  press(app, MPX_BTN_L1);
  press(app, MPX_BTN_L1); /* Around to the last tab. */
  MpxList *list = &app->grid.list;
  list->load = MPX_LOAD_READY;
  list->total = 10u;
  for (uint32_t i = 0u; i < 10u; ++i) {
    MpxCatalogItem item = {.type = MPX_ITEM_CATEGORY};
    strcpy(item.title, names[i]);
    mpx_list_put(list, app->grid.items, i, &item);
  }
  rest(app);
}

static void detail_fixture(MpxApp *app) {
  static const char *const cast[][2] = {
      {"Ana Reyes", "Captain Ilsa Marr"}, {"Tom Okafor", "Engineer"},
      {"Priya Shah", "Navigator"},        {"Jun Mori", "Medic"},
      {"Lena Falk", "The Voice"},         {"Sam Cole", "Pilot"},
      {"Ines Duarte", "Archivist"},       {"Noah Birk", "Cook"}};
  MpxDetail *d = &app->detail;
  d->load = MPX_LOAD_READY;
  d->watchlist = MPX_WATCHLIST_OFF;
  d->watchlist_asked = true;
  strcpy(d->ratings, "Critics 89% \xC2\xB7 Audience 84%");
  strcpy(d->director, "Directed by Mara Voss");
  strcpy(d->picture, "1080p");
  d->part_id = 1u;
  static const MpxStream streams[] = {
      {MPX_STREAM_AUDIO, 1u, true, "English (AAC 5.1)"},
      {MPX_STREAM_AUDIO, 2u, false, "Japanese (AAC Stereo)"},
      {MPX_STREAM_SUBTITLE, 3u, true, "English (SRT)"},
      {MPX_STREAM_SUBTITLE, 4u, false, "Spanish (SRT)"}};
  memcpy(d->streams, streams, sizeof(streams));
  d->stream_count = sizeof(streams) / sizeof(streams[0]);
  fill_shelf(&app->shelves[0], "Cast", MPX_SHAPE_AVATAR, 8u);
  for (uint32_t i = 0u; i < 8u; ++i) {
    MpxCatalogItem person = {.type = MPX_ITEM_PERSON};
    strcpy(person.title, cast[i][0]);
    strcpy(person.subtitle, cast[i][1]);
    mpx_list_put(&app->shelves[0].list, app->shelves[0].items, i, &person);
  }
  fill_shelf(&app->shelves[1], "More Like This", MPX_SHAPE_POSTER, 6u);
  for (uint32_t i = 0u; i < 6u; ++i)
    mpx_list_put(&app->shelves[1].list, app->shelves[1].items, i,
                 movie(app, i + 1u));
  app->shelf_count = 2u;
}

static void movie_page(MpxApp *app) {
  press(app, MPX_BTN_DOWN);
  press(app, MPX_BTN_ACCEPT);
  app->is_demo_mode = false;
  detail_fixture(app);
  rest(app);
}

static void movie_cast(MpxApp *app) {
  movie_page(app);
  press(app, MPX_BTN_DOWN);
  press(app, MPX_BTN_RIGHT);
  rest(app);
}

static void season(MpxApp *app) {
  MpxCatalogItem s = {.type = MPX_ITEM_SEASON, .kind = MPX_MEDIA_TV};
  strcpy(s.rating_key, "202");
  strcpy(s.show_key, "201");
  strcpy(s.title, "Season 2");
  mpx_app_open_found(app, &s);
  app->is_demo_mode = false;
  fill_shelf(&app->shelves[0], "Season 2", MPX_SHAPE_STILL, 9u);
  app->shelves[0].list.numbered = true;
  for (uint32_t i = 0u; i < 9u; ++i) {
    MpxCatalogItem item = *episode(app, i);
    strcpy(item.show_title, "Orbital Line");
    item.season = 2u;
    item.episode = i + 1u;
    (void)mpx_format_episode_code(2u, i + 1u, item.subtitle,
                                  sizeof(item.subtitle));
    item.metadata[0] = '\0';
    mpx_join_text(item.metadata, sizeof(item.metadata), item.subtitle);
    mpx_join_text(item.metadata, sizeof(item.metadata), "46m");
    mpx_list_put(&app->shelves[0].list, app->shelves[0].items, i, &item);
  }
  fill_shelf(&app->shelves[1], "Seasons", MPX_SHAPE_POSTER, 5u);
  for (uint32_t i = 0u; i < 5u; ++i) {
    MpxCatalogItem other = s;
    snprintf(other.title, sizeof(other.title), "Season %u", (unsigned)i + 1u);
    snprintf(other.rating_key, sizeof(other.rating_key), "%u", (unsigned)i + 201u);
    mpx_list_put(&app->shelves[1].list, app->shelves[1].items, i, &other);
  }
  app->shelf_count = 2u;
  press(app, MPX_BTN_RIGHT);
  rest(app);
}

static void season_actions(MpxApp *app) {
  season(app);
  press(app, MPX_BTN_DOWN);
}

static void search(MpxApp *app) {
  (void)mpx_app_set_screen(app, MPX_SCREEN_SEARCH);
  strcpy(app->query, "star");
  app->key_index = 18u;
  fill_shelf(&app->shelves[0], "Movies", MPX_SHAPE_POSTER, 6u);
  fill_shelf(&app->shelves[1], "Episodes", MPX_SHAPE_STILL, 6u);
  for (uint32_t i = 0u; i < 6u; ++i) {
    mpx_list_put(&app->shelves[0].list, app->shelves[0].items, i,
                 movie(app, i + 5u));
    mpx_list_put(&app->shelves[1].list, app->shelves[1].items, i,
                 episode(app, i));
  }
  app->shelf_count = 2u;
  app->shelves_load = MPX_LOAD_READY;
  rest(app);
}

static void guide_fixture(MpxApp *app) {
  static const char *const channels[][2] = {
      {"KNXT News", "4.1"},   {"Overtime Sports", "7.2"}, {"Cinema Noir", "9.1"},
      {"Open Ocean", "11.4"}, {"90s Arcade", "13.1"},     {"Synth Live", "22.1"},
      {"Kitchen", "31.1"},    {"History", "44.2"},        {"Weather", "50.1"}};
  static const char *const shows[] = {
      "Evening Desk", "The Late Match",    "Noir Hour",    "Reef Cameras",
      "Pixel Quest",  "Midnight Patterns", "Slow Braises", "Empires of Salt",
      "Local Radar",  "World Tonight"};
  MpxGuide *g = &app->guide;
  app->has_live_tv = true;
  app->unix_origin_s = NOW_S - (int64_t)(app->now_ms / 1000u);
  app->utc_offset_min = 0;
  g->load = MPX_LOAD_READY;
  g->channel_count = 9u;
  g->window_s = NOW_S - NOW_S % 1800;
  g->cursor_s = NOW_S;
  for (uint16_t c = 0u; c < 9u; ++c) {
    strcpy(g->channels[c].title, channels[c][0]);
    strcpy(g->channels[c].number, channels[c][1]);
    snprintf(g->channels[c].key, sizeof(g->channels[c].key), "ch%u", c);
    MpxGuideRow *row = &g->rows[c % MPX_APP_GUIDE_ROWS];
    *row = (MpxGuideRow){.channel = (uint16_t)(c + 1u), .window_s = g->window_s};
    uint32_t at = g->window_s - (c % 3u) * 900u;
    for (uint8_t p = 0u; p < 6u && c != 5u; ++p) {
      MpxProgram *program = &row->programs[row->count++];
      memset(program, 0, sizeof(*program));
      program->begins_s = at;
      at += (1u + (c + p) % 3u) * 1800u;
      program->ends_s = at;
      strcpy(program->title, shows[(c * 3u + p) % 10u]);
      strcpy(program->episode, "S3 \xC2\xB7 E12 \xC2\xB7 The Long Way Round");
      strcpy(program->summary, "A quiet night turns when every station on the "
                               "coast hears the same call for help.");
      snprintf(program->art, sizeof(program->art), "#%u",
               1101u + (unsigned)(c + p) % 6u);
    }
  }
}

static void guide(MpxApp *app) {
  (void)mpx_app_set_screen(app, MPX_SCREEN_GUIDE);
  guide_fixture(app);
  press(app, MPX_BTN_DOWN);
  press(app, MPX_BTN_DOWN);
  rest(app);
}

static void guide_tuning(MpxApp *app) {
  guide(app);
  press(app, MPX_BTN_ACCEPT);
}

static void room(MpxApp *app) {
  app->in_room = app->room_linked = true;
  app->sync.paused = true;
  app->sync.position_ms = 0u;
  strcpy(app->playing.rating_key, "101");
  app->screen = MPX_SCREEN_ROOM;
  app->seats[1].ready = app->seats[2].ready = false;
  rest(app);
}

static void player(MpxApp *app) {
  app->screen = MPX_SCREEN_PLAYER;
  app->player_paused = true;
  app->is_demo_mode = false;
}

static void player_room(MpxApp *app) {
  player(app);
  app->in_room = app->player_in_room = app->room_linked = true;
}

static void player_skip(MpxApp *app) {
  player(app);
  app->player_paused = false;
  app->hud = MPX_HUD_HIDDEN;
  app->marker_count = 1u;
  app->markers[0] = (MpxMarker){MPX_MARKER_INTRO, 0u, 1500000u};
}

static void player_settings(MpxApp *app) {
  player(app);
  detail_fixture(app);
  press(app, MPX_BTN_MENU);
  rest(app);
}

static void player_subtitles(MpxApp *app) {
  player_settings(app);
  press(app, MPX_BTN_DOWN);
  press(app, MPX_BTN_ACCEPT);
}

static void player_settings_off(MpxApp *app) {
  player_settings(app);
  app->detail.streams[2].selected = false;
}

static void player_episodes(MpxApp *app) {
  player(app);
  app->playing = *episode(app, 0u);
  strcpy(app->playing.rating_key, "e0");
  fill_shelf(&app->episodes, "Episodes", MPX_SHAPE_STILL, 6u);
  for (uint32_t i = 0u; i < 6u; ++i)
    mpx_list_put(&app->episodes.list, app->episodes.items, i, episode(app, i));
  press(app, MPX_BTN_DOWN);
  press(app, MPX_BTN_RIGHT);
}

static void message(MpxApp *app) {
  rest(app);
  mpx_app_say(app, "The server is not answering. Trying again.");
}

/* ---- What real libraries hold --------------------------------------------- */

static const char *const awkward[] = {
    "The Assassination of Jesse James by the Coward Robert Ford",
    "Am\xC3\xA9lie \xC3\x80 Montr\xC3\xA9" "al, \xC3\x89t\xC3\xA9 S\xC3\xBCr",
    "\xD0\xA1\xD1\x82\xD0\xB0\xD0\xBB\xD0\xBA\xD0\xB5\xD1\x80", /* Stalker. */
    "\xE5\x8D\x83\xE3\x81\xA8\xE5\x8D\x83\xE5\xB0\x8B", /* Spirited Away. */
    "\xF0\x9F\x8E\x84 Christmas",
    "\xC5\x81\xC3\xB3" "d\xC5\xBA \xC5\xBB\xC3\xB3\xC5\x82ta \xC3\x98re\xC4\x9F",
    "It",
    "Birds of Prey (and the Fantabulous Emancipation)"};

/* Titles of every kind, every other one without artwork. */
static void library_awkward(MpxApp *app) {
  library_grid(app);
  for (uint32_t i = 0u; i < MPX_APP_GRID_ITEMS; ++i) {
    MpxCatalogItem item = *movie(app, i);
    mpx_copy_text(item.title, sizeof(item.title), awkward[i % 8u]);
    item.watched = i % 3u == 0u;
    if (item.watched)
      item.progress_pct = 0u;
    if (i % 2u == 1u)
      item.poster[0] = item.thumb[0] = item.art[0] = '\0';
    mpx_list_put(&app->grid.list, app->grid.items, i, &item);
  }
  app->grid.list.focus = 0u;
  app->grid.list.scroll_from = app->grid.list.scroll_to = 0;
  rest(app);
}

/* The same at the right edge, where the name has to run the other way. */
static void library_awkward_edge(MpxApp *app) {
  library_awkward(app);
  MpxCatalogItem item = *movie(app, 1u);
  mpx_copy_text(item.title, sizeof(item.title), awkward[0]);
  const uint32_t last = app->tier == MPX_TIER_4 ? 3u : 5u;
  mpx_list_put(&app->grid.list, app->grid.items, last, &item);
  app->grid.list.focus = last;
  rest(app);
}

static void library_letters_middle(MpxApp *app) {
  library_letters(app);
  for (int i = 0; i < 13; ++i)
    press(app, MPX_BTN_DOWN);
  rest(app);
}

static void library_empty(MpxApp *app) {
  library_grid(app);
  app->grid.list.total = 0u;
  app->letter_count = 0u;
  app->row = 0u;
  rest(app);
}

static void library_loading(MpxApp *app) {
  library_grid(app);
  app->grid.list.load = MPX_LOAD_WANTED;
  app->letters_load = MPX_LOAD_WANTED;
  memset(app->grid.items, 0, sizeof(app->grid.items));
  rest(app);
}

static void home_empty(MpxApp *app) {
  app->home_count = 0u;
  app->home_load = MPX_LOAD_READY;
  app->ambient[0] = app->ambient_next[0] = '\0';
  rest(app);
}

/* One long title alone on a shelf, with no artwork at all. */
static void home_single(MpxApp *app) {
  app->home_count = 1u;
  MpxShelf *shelf = &app->home[0];
  shelf->list.total = 1u;
  MpxCatalogItem *item = &shelf->items[0];
  mpx_copy_text(item->title, sizeof(item->title), awkward[0]);
  item->art[0] = item->thumb[0] = item->poster[0] = '\0';
  item->watched = true;
  item->progress_pct = 0u;
  app->ambient[0] = app->ambient_next[0] = '\0';
  rest(app);
}

/* A film the server knows little about. */
static void movie_bare(MpxApp *app) {
  movie_page(app);
  mpx_copy_text(app->item.title, sizeof(app->item.title), awkward[1]);
  app->item.metadata[0] = app->item.summary[0] = app->item.art[0] = '\0';
  app->detail.ratings[0] = app->detail.director[0] = '\0';
  app->detail.picture[0] = '\0';
  app->detail.stream_count = 0u;
  app->shelf_count = 0u;
  app->ambient[0] = app->ambient_next[0] = '\0';
  rest(app);
}

/* Deep into a show with more seasons and episodes than fit anywhere. */
static void season_long(MpxApp *app) {
  season(app);
  MpxShelf *seasons = &app->shelves[1];
  seasons->list.total = 17u;
  for (uint32_t i = 0u; i < 17u; ++i) {
    MpxCatalogItem other = app->item;
    snprintf(other.title, sizeof(other.title), "Season %u", (unsigned)i + 20u);
    snprintf(other.rating_key, sizeof(other.rating_key), "%u",
             (unsigned)i + 301u);
    mpx_list_put(&seasons->list, seasons->items, i, &other);
  }
  strcpy(app->item.rating_key, "312");
  MpxShelf *episodes = &app->shelves[0];
  episodes->list.total = 214u;
  for (uint32_t i = 200u; i < 214u; ++i) {
    MpxCatalogItem item = *episode(app, i);
    item.episode = i + 1u;
    mpx_copy_text(item.title, sizeof(item.title), awkward[0]);
    mpx_copy_text(item.show_title, sizeof(item.show_title),
                  "The Neverending Chronicle of the Orbital Line");
    if (i % 2u == 0u)
      item.thumb[0] = '\0';
    mpx_list_put(&episodes->list, episodes->items, i, &item);
  }
  episodes->list.focus = 206u;
  press(app, MPX_BTN_LEFT);
  rest(app);
}

static void search_nothing(MpxApp *app) {
  (void)mpx_app_set_screen(app, MPX_SCREEN_SEARCH);
  strcpy(app->query, "zzyzx");
  app->shelf_count = 0u;
  app->shelves_load = MPX_LOAD_READY;
  rest(app);
}

static void search_start(MpxApp *app) {
  (void)mpx_app_set_screen(app, MPX_SCREEN_SEARCH);
  rest(app);
}

static void guide_empty(MpxApp *app) {
  (void)mpx_app_set_screen(app, MPX_SCREEN_GUIDE);
  app->has_live_tv = true;
  app->guide.load = MPX_LOAD_READY;
  rest(app);
}

static void guide_loading(MpxApp *app) {
  (void)mpx_app_set_screen(app, MPX_SCREEN_GUIDE);
  app->has_live_tv = true;
  app->unix_origin_s = NOW_S - (int64_t)(app->now_ms / 1000u);
  app->guide.load = MPX_LOAD_WANTED;
  rest(app);
}

/* Five minutes before the hour, so what ends and what starts are slivers, and
 * a guide with a logo for every channel. */
static void guide_crowded(MpxApp *app) {
  (void)mpx_app_set_screen(app, MPX_SCREEN_GUIDE);
  guide_fixture(app);
  app->unix_origin_s += 300;
  for (uint16_t c = 0u; c < 9u; ++c) {
    snprintf(app->guide.channels[c].thumb, sizeof(app->guide.channels[c].thumb),
             "#%u", 101u + c % 6u);
    mpx_copy_text(app->guide.channels[c].title,
                  sizeof(app->guide.channels[c].title),
                  c % 2u == 0u ? awkward[7] : awkward[1]);
    for (uint8_t p = 0u; p < app->guide.rows[c].count; ++p)
      mpx_copy_text(app->guide.rows[c].programs[p].title,
                    sizeof(app->guide.rows[c].programs[p].title),
                    awkward[(c + p) % 8u]);
  }
  press(app, MPX_BTN_DOWN);
  press(app, MPX_BTN_RIGHT);
  rest(app);
}

static void message_long(MpxApp *app) {
  rest(app);
  mpx_app_say(app, "This server could not convert the file for your console. "
                   "Try a lower quality, or play it on another device.");
}

static void pin_no_code(MpxApp *app) {
  app->screen = MPX_SCREEN_PIN_AUTH;
  app->ambient[0] = app->ambient_next[0] = app->pin_code[0] = '\0';
}

static void pin(MpxApp *app) {
  app->screen = MPX_SCREEN_PIN_AUTH;
  app->ambient[0] = app->ambient_next[0] = '\0';
}

const Scene scenes[] = {
    {"pin", pin},
    {"home", home},
    {"home-down", home_down},
    {"home-loading", home_loading},
    {"menu", menu},
    {"options", item_options},
    {"profile", profile},
    {"profile-pin", profile_pin},
    {"library", library_grid},
    {"library-letters", library_letters},
    {"categories", library_categories},
    {"movie", movie_page},
    {"movie-cast", movie_cast},
    {"season", season},
    {"season-actions", season_actions},
    {"search", search},
    {"guide", guide},
    {"guide-tuning", guide_tuning},
    {"room", room},
    {"player", player},
    {"player-room", player_room},
    {"player-skip", player_skip},
    {"player-settings", player_settings},
    {"player-settings-off", player_settings_off},
    {"player-subtitles", player_subtitles},
    {"player-episodes", player_episodes},
    {"message", message},
    {"pin-no-code", pin_no_code},
    {"home-empty", home_empty},
    {"home-single", home_single},
    {"library-awkward", library_awkward},
    {"library-awkward-edge", library_awkward_edge},
    {"library-letters-middle", library_letters_middle},
    {"library-empty", library_empty},
    {"library-loading", library_loading},
    {"movie-bare", movie_bare},
    {"season-long", season_long},
    {"search-start", search_start},
    {"search-nothing", search_nothing},
    {"guide-empty", guide_empty},
    {"guide-loading", guide_loading},
    {"guide-crowded", guide_crowded},
    {"message-long", message_long},
};
const size_t scene_count = sizeof(scenes) / sizeof(scenes[0]);
