/* Every page at every tier from fixed data: the visual oracle, and what the
 * 480i gate checks on each run. Needs no server. */
#include "../../../packages/mpx-core/src/mpx_ui.h"
#include "mpx_recall.h"
#include "mpx_settings.h"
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

/* Over the brightest backdrop, where text is hardest to read and an edge in the
 * shade is easiest to see. A new backdrop fades in once the page has rested. */
static void home_light(MpxApp *app) {
  press(app, MPX_BTN_DOWN);
  strcpy(app->home[1].items[0].art, "#1199");
  rest(app);
  rest(app);
}

static void home_down(MpxApp *app) {
  press(app, MPX_BTN_DOWN);
  press(app, MPX_BTN_RIGHT);
  press(app, MPX_BTN_RIGHT);
  rest(app);
}

/* A remote points at the second tile. */
static void home_pointer(MpxApp *app) {
  home_down(app);
  const MpxRect vp = mpx_app_layout(app).viewport;
  app->pointer = (MpxPointer){.shown = true,
                              .x = (int16_t)(vp.w * 2 / 5),
                              .y = (int16_t)(vp.h * 7 / 10)};
}

static void home_loading(MpxApp *app) {
  app->home_count = 0u;
  app->home_load = MPX_LOAD_WANTED;
  rest(app);
}

/* Signed in, and the server has yet to answer. What the menu lists is known. */
static void start(MpxApp *app) {
  app->is_demo_mode = false;
  app->libraries_load = MPX_LOAD_IDLE;
  app->home_load = MPX_LOAD_IDLE;
  app->home_count = 0u;
  app->has_live_tv = true;
  app->reach = (MpxReach){.waiting = true, .trying = true, .since_ms = app->now_ms};
  app->ambient[0] = app->ambient_next[0] = '\0';
  rest(app);
}

static void start_menu(MpxApp *app) {
  start(app);
  press(app, MPX_BTN_LEFT);
  press(app, MPX_BTN_DOWN);
}

static void start_library(MpxApp *app) {
  start_menu(app);
  press(app, MPX_BTN_ACCEPT);
  rest(app);
}

static void start_search(MpxApp *app) {
  start(app);
  app->library_count = 0u; /* Not known either, the first time. */
  press(app, MPX_BTN_LEFT);
  press(app, MPX_BTN_UP);
  press(app, MPX_BTN_ACCEPT);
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

static void pin_refused(MpxApp *app) {
  (void)mpx_app_set_screen(app, MPX_SCREEN_PIN_AUTH);
  mpx_app_say(app, "Plex no longer accepts this console's sign-in. Sign in "
                   "again to go on; your places are saved.");
}

/* The third row of the profile's panel, and what is under it. */
static void playback(MpxApp *app) {
  profile(app);
  app->settings.audio = mpx_language_of("pt");
  app->settings.show = MPX_SUBTITLES_FOREIGN;
  press(app, MPX_BTN_DOWN);
  press(app, MPX_BTN_DOWN);
  press(app, MPX_BTN_ACCEPT);
}

static void playback_choice(MpxApp *app, unsigned row) {
  playback(app);
  while (row-- > 0u)
    press(app, MPX_BTN_DOWN);
  press(app, MPX_BTN_ACCEPT);
}
static void playback_quality(MpxApp *app) { playback_choice(app, 0u); }
static void playback_language(MpxApp *app) { playback_choice(app, 2u); }
static void playback_show(MpxApp *app) { playback_choice(app, 4u); }

static void about(MpxApp *app) {
  profile(app);
  for (int i = 0; i < 3; ++i)
    press(app, MPX_BTN_DOWN);
  press(app, MPX_BTN_ACCEPT);
}

static void library_grid(MpxApp *app) {
  static const char letters[] = "#ABCDEFGHIJKLMNOPQRSTUVWXYZ";
  press(app, MPX_BTN_LEFT);
  press(app, MPX_BTN_DOWN);
  press(app, MPX_BTN_ACCEPT); /* Movies. */
  app->tab_mask = 31u;
  app->tabs_load = app->filters_load = MPX_LOAD_READY;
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

/* The letters over the brightest backdrop. */
static void library_letters_light(MpxApp *app) {
  library_grid(app);
  for (size_t i = 0u; i < MPX_APP_GRID_ITEMS; ++i)
    strcpy(app->grid.items[i].art, "#1199");
  for (int i = 0; i < 6; ++i)
    press(app, MPX_BTN_RIGHT);
  rest(app);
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

/* Under the longest name a library has. */
static void library_long_name(MpxApp *app) {
  library_grid(app);
  strcpy(app->libraries[0].title, "Documentaries and Concert Films");
}

static void library_recommended_loading(MpxApp *app) {
  press(app, MPX_BTN_LEFT);
  press(app, MPX_BTN_DOWN);
  press(app, MPX_BTN_ACCEPT);
  rest(app);
}

static void categories_loading(MpxApp *app) {
  library_categories(app);
  app->grid.list.load = MPX_LOAD_WANTED;
  memset(app->grid.items, 0, sizeof(app->grid.items));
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
  strcpy(d->score, "84%");
  strcpy(d->director, "Directed by Mara Voss");
  strcpy(d->picture, "1080p");
  d->part_id = 1u;
  static const MpxStream streams[] = {
      {.type = MPX_STREAM_AUDIO, .id = 1u, .selected = true, .label = "English (AAC 5.1)"},
      {.type = MPX_STREAM_AUDIO, .id = 2u, .selected = false, .label = "Japanese (AAC Stereo)"},
      {.type = MPX_STREAM_SUBTITLE, .id = 3u, .selected = true, .label = "English (SRT)"},
      {.type = MPX_STREAM_SUBTITLE, .id = 4u, .selected = false, .label = "Spanish (SRT)"}};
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

static void movie_loading(MpxApp *app) {
  press(app, MPX_BTN_DOWN);
  press(app, MPX_BTN_ACCEPT);
  app->is_demo_mode = false;
  rest(app);
}

static void movie_light(MpxApp *app) {
  movie_page(app);
  strcpy(app->item.art, "#1199");
  rest(app);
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

static void season_loading(MpxApp *app) {
  season(app);
  app->shelves[0].list.load = MPX_LOAD_WANTED;
  memset(app->shelves[0].items, 0, sizeof(app->shelves[0].items));
  app->ambient[0] = app->ambient_next[0] = '\0';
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

static void search_loading(MpxApp *app) {
  search(app);
  app->shelf_count = 0u;
  app->shelves_load = MPX_LOAD_WANTED;
}

/* Nothing typed yet: the last searches, and categories of two libraries. */
static void search_start(MpxApp *app) {
  static const char *const words[] = {"studio ghibli", "the long way to a small planet",
                                      "top gun", "star trek", "blue exorcist"};
  static const char *const names[] = {"Action",          "Adventure", "Animation",
                                      "Science Fiction", "Crime",     "Documentary"};
  app->is_demo_mode = false;
  for (size_t i = 0u; i < 5u; ++i)
    mpx_recents_add(app, words[i]);
  (void)mpx_app_set_screen(app, MPX_SCREEN_SEARCH);
  rest(app);
  for (uint32_t b = 0u; b < app->browse_count; ++b) {
    MpxList *list = &app->browse[b].list;
    list->load = MPX_LOAD_READY;
    list->total = MPX_APP_BROWSE_ITEMS;
    for (uint32_t i = 0u; i < list->total; ++i) {
      MpxCatalogItem item = {.type = MPX_ITEM_CATEGORY};
      strcpy(item.title, names[i]);
      strcpy(item.thumb, (b == 0u ? movie(app, i) : episode(app, i))->art);
      mpx_list_put(list, app->browse[b].items, i, &item);
    }
  }
}

static void search_recent(MpxApp *app) {
  search_start(app);
  for (int i = 0; i < 6; ++i)
    press(app, MPX_BTN_RIGHT);
  press(app, MPX_BTN_DOWN);
  rest(app);
}

/* On a category, over the brightest pictures. */
static void search_browse(MpxApp *app) {
  search_recent(app);
  for (uint32_t i = 0u; i < MPX_APP_BROWSE_ITEMS; i += 2u)
    strcpy(app->browse[0].items[i].thumb, "#1199");
  for (int i = 0; i < 5; ++i)
    press(app, MPX_BTN_DOWN);
  press(app, MPX_BTN_RIGHT);
}

static void search_browse_last(MpxApp *app) {
  search_browse(app);
  for (int i = 0; i < 6; ++i)
    press(app, MPX_BTN_DOWN);
}

static void search_start_loading(MpxApp *app) {
  search_start(app);
  mpx_recents_clear(app);
  for (size_t b = 0u; b < app->browse_count; ++b) {
    app->browse[b].list.load = MPX_LOAD_WANTED;
    memset(app->browse[b].items, 0, sizeof(app->browse[b].items));
  }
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

/* The button for who watches along, and what it opens in a full room. */
static void player_people_button(MpxApp *app) {
  player_room(app);
  press(app, MPX_BTN_UP);
  press(app, MPX_BTN_LEFT);
}

static void player_people(MpxApp *app) {
  static const char *const names[] = {"Robin", "Maya",
                                      "Bartholomew Featherstonehaugh", "Kai"};
  app->seat_count = MPX_APP_ROOM_USERS;
  for (size_t i = 0u; i < MPX_APP_ROOM_USERS; ++i) {
    app->seats[i] = (MpxRoomSeat){.ready = i != 2u,
                                  .participant = {.is_present = true}};
    strcpy(app->seats[i].display_name, names[i % 4u]);
  }
  app->local_seat_index = 0u;
  player_people_button(app);
  press(app, MPX_BTN_ACCEPT);
  rest(app);
}

static void player_together(MpxApp *app) {
  player(app);
  press(app, MPX_BTN_UP);
  press(app, MPX_BTN_LEFT);
}

static void player_skip(MpxApp *app) {
  player(app);
  app->player_paused = false;
  app->hud = MPX_HUD_HIDDEN;
  app->marker_count = 1u;
  app->markers[0] = (MpxMarker){MPX_MARKER_INTRO, 0u, 1500000u};
}

static void player_skip_controls(MpxApp *app) {
  player_skip(app);
  app->hud = MPX_HUD_BAR;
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

static void player_chapters(MpxApp *app) {
  static const char *const names[] = {"Opening", "The Signal", "Chapter 3",
                                      "What the Archivist Knew", "Descent",
                                      "Credits"};
  player(app);
  app->chapter_count = 6u;
  for (uint32_t i = 0u; i < 6u; ++i) {
    app->chapters[i] = (MpxChapter){.start_ms = i * 1080000u};
    strcpy(app->chapters[i].title, names[i]);
    mpx_copy_text(app->chapters[i].thumb, sizeof(app->chapters[i].thumb),
                  movie(app, i)->art);
  }
  press(app, MPX_BTN_DOWN);
  press(app, MPX_BTN_RIGHT);
}

static void player_up_next(MpxApp *app) {
  player_episodes(app);
  for (uint32_t i = 0u; i < 6u; ++i)
    snprintf(app->episodes.items[i].rating_key,
             sizeof(app->episodes.items[i].rating_key), "e%u", (unsigned)i);
  app->player_paused = false;
  app->player_pos_ms = app->player_dur_ms - 3600u;
  app->hud = MPX_HUD_HIDDEN;
}

static void player_failed(MpxApp *app) {
  player(app);
  app->player_failed = MPX_FAILURE_SERVER;
}

static void player_goes_on(MpxApp *app) {
  player(app);
  app->player_failed = MPX_FAILURE_SERVER;
  app->player_goes_on = true;
}

static void player_goes_on_room(MpxApp *app) {
  player_room(app);
  app->player_failed = MPX_FAILURE_SERVER;
  app->player_goes_on = true;
}

static void player_failed_live(MpxApp *app) {
  player(app);
  app->player_kind = MPX_MEDIA_LIVE_TV;
  app->player_failed = MPX_FAILURE_SERVER;
}

static void player_failed_room(MpxApp *app) {
  player_room(app);
  app->player_failed = MPX_FAILURE_PICTURE;
}

/* Songs in the grid of the page, from an album or a playlist. */
static void songs(MpxApp *app, MpxItemType of) {
  static const char *const names[] = {
      "Third Harmonic", "Slow Envelope", "Carrier Wave", "Square One",
      "The Long Way Down to the Bottom of a Very Quiet Sea", "Sidechain",
      "Low Pass", "High Shelf", "Noise Floor", "Ring", "Tape Delay",
      "One More Take"};
  app->is_demo_mode = false;
  app->item = (MpxCatalogItem){.type = of,
                               .kind = MPX_MEDIA_MUSIC,
                               .rating_key = "402",
                               .show_key = "401",
                               .title = "Signals",
                               .show_title = "The Oscillators",
                               .metadata = "The Oscillators \xC2\xB7 2024 \xC2\xB7 12 tracks",
                               .thumb = "#103"};
  MpxList *list = &app->grid.list;
  mpx_list_init(list, app->grid.items, MPX_APP_GRID_ITEMS, MPX_APP_GRID_PAGE,
                MPX_SHAPE_ROW, "Signals");
  for (uint32_t i = 0u; i < 12u; ++i) {
    MpxCatalogItem song = {.type = MPX_ITEM_TRACK,
                           .kind = MPX_MEDIA_MUSIC,
                           .episode = i + 1u,
                           .duration_ms = 151000u + i * 23000u,
                           .show_title = "The Oscillators",
                           .subtitle = "Signals",
                           .thumb = "#103"};
    snprintf(song.rating_key, sizeof(song.rating_key), "s%u", (unsigned)i);
    snprintf(song.title, sizeof(song.title), "%s", names[i]);
    mpx_list_put(list, app->grid.items, i, &song);
  }
  list->total = 12u;
  list->load = MPX_LOAD_READY;
  app->screen = MPX_SCREEN_ALBUM;
  app->row = 1u;
  rest(app);
}

static void plays_song(MpxApp *app, uint32_t index) {
  mpx_app_play_songs(app, &app->grid.list, app->grid.items, index);
  app->player_waiting = false;
  app->player_pos_ms = 62000u;
}

static void album(MpxApp *app) {
  songs(app, MPX_ITEM_ALBUM);
  plays_song(app, 1u);
  app->grid.list.focus = 4u;
}

static void album_loading(MpxApp *app) {
  songs(app, MPX_ITEM_ALBUM);
  app->grid.list.load = MPX_LOAD_WANTED;
  memset(app->grid.items, 0, sizeof(app->grid.items));
}

static void song_list(MpxApp *app) {
  songs(app, MPX_ITEM_PLAYLIST);
  app->item.show_key[0] = '\0';
  strcpy(app->item.title, "Songs for a Long Drive");
  strcpy(app->item.metadata, "12 items");
  app->grid.list.focus = 9u;
}

static void music(MpxApp *app) {
  songs(app, MPX_ITEM_ALBUM);
  plays_song(app, 4u);
  app->screen = MPX_SCREEN_MUSIC;
  app->col = 1u;
  rest(app);
}

static void music_long(MpxApp *app) {
  music(app);
  app->player_dur_ms = 8999000u;
  app->player_pos_ms = 8052000u;
}

static void book(MpxApp *app) {
  static const char *const names[] = {"Prologue", "The Harbor", "Slack Water",
                                      "What the Pilot Said", "Neap", "Spring",
                                      "Ebb", "The Second Boat", "Low Water",
                                      "Fog", "The Bell", "High Water"};
  music(app);
  strcpy(app->playing.title, "The Whole Year Aloud");
  strcpy(app->playing.show_title, "Wren Aldous");
  strcpy(app->playing.subtitle, "The Tide Tables");
  app->player_dur_ms = 111600000u;
  app->player_pos_ms = 38052000u;
  app->chapter_count = 12u;
  for (uint32_t i = 0u; i < 12u; ++i) {
    app->chapters[i] = (MpxChapter){.start_ms = i * 9300000u};
    strcpy(app->chapters[i].title, names[i]);
  }
  app->row = 0u;
}

static void book_speeds(MpxApp *app) {
  book(app);
  mpx_app_set_speed(app, 4u);
  app->row = 1u;
  app->col = 4u;
  mpx_panel_open(app, MPX_PANEL_SPEED);
  rest(app);
}

static void book_chapters(MpxApp *app) {
  book(app);
  mpx_panel_open(app, MPX_PANEL_CHAPTERS);
  rest(app);
}

/* Nobody has pressed anything for so many minutes, and a while. */
static void left_for(MpxApp *app, uint32_t minutes) {
  app->now_ms += minutes * 60000u + 8000u;
}

static void home_dim(MpxApp *app) { left_for(app, 5u); }
static void home_dark(MpxApp *app) { left_for(app, 15u); }

static void player_paused_dim(MpxApp *app) {
  player(app);
  left_for(app, 5u);
}

static void music_alone(MpxApp *app) {
  music(app);
  left_for(app, 5u);
}

static void music_alone_later(MpxApp *app) {
  music(app);
  strcpy(app->playing.title, "The Oscillators Play the Longest Title on the Shelf");
  left_for(app, 8u);
}

static void music_alone_dark(MpxApp *app) {
  music(app);
  left_for(app, 16u);
}

static void music_failed(MpxApp *app) {
  music(app);
  app->player_failed = MPX_FAILURE_SERVER;
}

static void music_bar(MpxApp *app) {
  songs(app, MPX_ITEM_ALBUM);
  plays_song(app, 2u);
  app->screen = MPX_SCREEN_HOME;
  rest(app);
}

static void music_bar_focus(MpxApp *app) {
  music_bar(app);
  app->on_song = true;
}

/* A film with more tracks than fit on a page, which are behind a line each. */
static void media_info(MpxApp *app) {
  static const char *const rows[][2] = {
      {"", "Media"},
      {"Container", "MKV"},
      {"Resolution", "1080 (1920\xC3\x97" "1080)"},
      {"File", "/srv/media/Movies/Solaris Drift (2026)/"
               "Solaris.Drift.2026.1080p.BluRay.x265.DTS-HD.MA.5.1.mkv"},
      {"Size", "6.1 GB"},
      {"Audio", "English, French"},
      {"", "English (DTS-HD MA 5.1)"},
      {" ", "DTS \xC2\xB7 5.1(side) \xC2\xB7 Selected \xC2\xB7 Default"},
      {"", "French (AC3 5.1)"},
      {" ", "AC3 \xC2\xB7 5.1(side)"},
      {"Subtitles", "34 languages"}};
  app->is_demo_mode = false;
  rest(app);
  app->panel_item = *movie(app, 0u);
  app->panel_depth = 1u;
  app->panel[0] = (MpxPanelLevel){.kind = MPX_PANEL_INFO, .focus = 5u};
  app->info_count = sizeof(rows) / sizeof(rows[0]);
  for (size_t i = 0u; i < app->info_count; ++i) {
    app->info[i] = (MpxInfoRow){.folded = i > 5u && i < 10u,
                                .tracks = i == 5u ? 4u : i == 10u ? 68u : 0u};
    mpx_copy_text(app->info[i].label, sizeof(app->info[i].label), rows[i][0]);
    mpx_copy_text(app->info[i].value, sizeof(app->info[i].value), rows[i][1]);
  }
}

static void media_tracks(MpxApp *app) {
  media_info(app);
  app->info_open = 5u;
  app->panel_depth = 2u;
  app->panel[1] = (MpxPanelLevel){.kind = MPX_PANEL_TRACKS};
}

static void sign_out(MpxApp *app) {
  app->is_demo_mode = false;
  rest(app);
  app->panel_depth = 1u;
  app->panel_sure = true;
  app->panel[0] = (MpxPanelLevel){.kind = MPX_PANEL_PROFILE, .focus = 4u};
}

static void watchlist(MpxApp *app) {
  app->is_demo_mode = false;
  rest(app);
  mpx_nav_open_list(app, mpx_watchlist_path, "Watchlist", MPX_ITEM_MOVIE);
  for (uint32_t i = 0u; i < 4u; ++i)
    mpx_list_put(&app->grid.list, app->grid.items, i, movie(app, i));
  app->grid.list.total = 4u;
  app->grid.list.load = MPX_LOAD_READY;
}

static void show_panel(MpxApp *app, MpxPanelKind kind) {
  app->panel[app->panel_depth++] = (MpxPanelLevel){.kind = kind};
}

static void playlists(MpxApp *app) {
  static const char *const names[] = {"Friday Night", "Slow Sundays",
                                      "Films With Boats In Them"};
  app->is_demo_mode = false;
  rest(app);
  app->panel_item = *movie(app, 0u);
  show_panel(app, MPX_PANEL_PLAYLISTS);
  for (size_t i = 0u; i < 3u; ++i) {
    strcpy(app->people[i].name, names[i]);
    snprintf(app->people[i].note, sizeof(app->people[i].note), "%u items",
             (unsigned)(i + 1u) * 7u);
  }
  app->people_count = 3u;
}

static void filters(MpxApp *app) {
  static const char *const names[] = {"Genre", "Year", "Decade",
                                      "Content Rating", "Director", "Country"};
  library_grid(app);
  app->filter_count = 7u;
  for (size_t i = 0u; i < 6u; ++i) {
    app->filters[i + 1u] = (MpxFilter){.path = "/v"};
    strcpy(app->filters[i + 1u].title, names[i]);
  }
  app->filters[0].set = (MpxFilterValue){.key = "1"};
  app->filters[3].set = (MpxFilterValue){"1990", "1990s"};
  show_panel(app, MPX_PANEL_FILTER);
  app->panel[0].focus = 4u;
}

static void filter_values(MpxApp *app) {
  filters(app);
  app->panel_filter = 3u;
  show_panel(app, MPX_PANEL_VALUES);
  app->value_total = app->value_count = 9u;
  for (unsigned i = 0u; i < 9u; ++i) {
    snprintf(app->values[i].key, sizeof(app->values[i].key), "%u", 2020u - i * 10u);
    snprintf(app->values[i].title, sizeof(app->values[i].title), "%us",
             2020u - i * 10u);
  }
  app->panel[1].at = 3u;
}

static void playlist_name(MpxApp *app) {
  playlists(app);
  show_panel(app, MPX_PANEL_NAME);
  strcpy(app->panel_name, "Rainy Af");
  app->panel[app->panel_depth - 1u].focus = 19u;
}

static void message(MpxApp *app) {
  rest(app);
  mpx_app_say(app, "Your Plex server could not be reached. Multiplex keeps trying.");
}

/* The same beside a panel, which covers the foot of the page. */
static void message_panel(MpxApp *app) {
  profile_pin(app);
  mpx_app_say(app, "That PIN is not right. Try again.");
}

static void message_owner(MpxApp *app) {
  item_options(app);
  mpx_app_say(app, "That was not saved. Your Plex server does not allow this "
                   "account to do that. The server's owner can change what it "
                   "may do.");
}

static void friends_failed(MpxApp *app) {
  rest(app);
  show_panel(app, MPX_PANEL_INVITE);
  strcpy(app->panel_failed, "This list could not be loaded. Your Plex server "
                              "did not answer.");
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

/* The offline catalog has no photos, so its backdrops stand in for them. */
static void photos(MpxApp *app) {
  static const char *const names[] = {
      "Lake, Evening", "Boats", "The Long Way Down", "Summer 2019", "Ana",
      "Rain on the Harbor", "First Snow", "Kitchen", "Fjord"};
  app->libraries[0].type = MPX_ITEM_PHOTO;
  app->libraries[0].kind = MPX_MEDIA_PHOTO;
  strcpy(app->libraries[0].title, "Photos");
  mpx_nav_open_library(app, 0u);
  app->tab_mask = 1u << MPX_TAB_RECOMMENDED | 1u << MPX_TAB_LIBRARY |
                  1u << MPX_TAB_CATEGORIES;
  app->tabs_load = app->filters_load = MPX_LOAD_READY;
  press(app, MPX_BTN_R1); /* Library. */
  app->is_demo_mode = false;
  MpxList *list = &app->grid.list;
  list->total = 9u;
  list->load = MPX_LOAD_READY;
  for (uint32_t i = 0u; i < 9u; ++i) {
    MpxCatalogItem item = {.type = i == 3u   ? MPX_ITEM_PHOTO_ALBUM
                                   : i == 5u ? MPX_ITEM_MOVIE
                                             : MPX_ITEM_PHOTO,
                           .kind = MPX_MEDIA_PHOTO};
    snprintf(item.rating_key, sizeof(item.rating_key), "%u", 900u + (unsigned)i);
    strcpy(item.title, names[i]);
    strcpy(item.thumb, movie(app, i)->art);
    snprintf(item.poster, sizeof(item.poster), "/library/parts/%u/photo.jpg",
             (unsigned)i);
    mpx_list_put(list, app->grid.items, i, &item);
  }
  app->letters_load = MPX_LOAD_READY;
  press(app, MPX_BTN_RIGHT);
  rest(app);
}

/* The last of a row, whose frame must fit the screen as well. */
static void photos_last(MpxApp *app) {
  photos(app);
  press(app, MPX_BTN_RIGHT);
  press(app, MPX_BTN_RIGHT);
  rest(app);
}

/* Names under tiles over the brightest backdrop, high on the page where the tiles
 * are square or flat. */
static void all_light(MpxApp *app, MpxTileShape shape) {
  for (size_t i = 0u; i < MPX_APP_GRID_ITEMS; ++i)
    strcpy(app->grid.items[i].art, "#1199");
  app->grid.list.shape = shape;
  press(app, MPX_BTN_LEFT);
  rest(app);
  rest(app);
}

static void library_names_light(MpxApp *app) {
  library_grid(app);
  all_light(app, MPX_SHAPE_POSTER);
}

static void albums_names_light(MpxApp *app) {
  library_grid(app);
  all_light(app, MPX_SHAPE_ALBUM);
}

static void photos_names_light(MpxApp *app) {
  photos(app);
  press(app, MPX_BTN_RIGHT);
  all_light(app, MPX_SHAPE_PHOTO);
}

static void search_names_light(MpxApp *app) {
  search(app);
  for (size_t i = 0u; i < MPX_APP_SHELF_ITEMS; ++i)
    strcpy(app->shelves[1].items[i].art, "#1199");
  for (int i = 0; i < 12 && app->row < 2u; ++i)
    press(app, app->row == 0u ? MPX_BTN_RIGHT : MPX_BTN_DOWN);
  rest(app);
  rest(app);
}

/* A collection of films, or of shows, whose page has no Play. */
static void open_collection(MpxApp *app, const char *name, MpxItemType holds) {
  MpxCatalogItem of = {.type = MPX_ITEM_COLLECTION, .holds = holds};
  strcpy(of.rating_key, "1");
  mpx_copy_text(of.title, sizeof(of.title), name);
  strcpy(of.summary, "Boats, tides and the people who wait on the quay for either "
                     "of them to come back in before the winter does.");
  mpx_app_open_item(app, &of);
  app->is_demo_mode = false;
  app->grid.list.total = 6u;
  app->grid.list.load = MPX_LOAD_READY;
  for (uint32_t i = 0u; i < 6u; ++i) {
    MpxCatalogItem item = *movie(app, i);
    item.type = holds;
    mpx_list_put(&app->grid.list, app->grid.items, i, &item);
  }
  rest(app);
}

static void collection(MpxApp *app) {
  open_collection(app, "Harbor Films", MPX_ITEM_MOVIE);
}

static void collection_long(MpxApp *app) {
  open_collection(app, awkward[0], MPX_ITEM_MOVIE);
}

static void collection_shows(MpxApp *app) {
  open_collection(app, "Slow Shows", MPX_ITEM_SHOW);
}

static void list_last(MpxApp *app) {
  collection(app);
  press(app, MPX_BTN_DOWN);
  for (int i = 0; i < 5; ++i)
    press(app, MPX_BTN_RIGHT);
  rest(app);
}

static void photo(MpxApp *app) {
  photos(app);
  press(app, MPX_BTN_ACCEPT);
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
  app->detail.score[0] = app->detail.director[0] = '\0';
  app->detail.picture[0] = '\0';
  app->detail.stream_count = 0u;
  app->shelf_count = 0u;
  app->ambient[0] = app->ambient_next[0] = '\0';
  rest(app);
}

/* Somebody who is in two libraries. */
static void person(MpxApp *app) {
  MpxCatalogItem of = {.type = MPX_ITEM_PERSON};
  strcpy(of.rating_key, "actor=5");
  strcpy(of.parent_key, "1,2");
  strcpy(of.title, "Ana Reyes");
  mpx_app_open_item(app, &of);
  app->is_demo_mode = false;
  for (size_t i = 0u; i < app->shelf_count; ++i) {
    MpxShelf *shelf = &app->shelves[i];
    shelf->list.total = 5u;
    shelf->list.load = MPX_LOAD_READY;
    for (uint32_t k = 0u; k < 5u; ++k)
      mpx_list_put(&shelf->list, shelf->items, k, movie(app, k + (uint32_t)i));
  }
  rest(app);
}

/* And somebody who is in nothing, on a server with a long name. */
static void person_nothing(MpxApp *app) {
  person(app);
  strcpy(app->server_name, "The Server in the Attic of the Old House");
  while (app->shelf_count > 0u)
    mpx_nav_drop_person_shelf(app, 0u);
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

static void reach(MpxApp *app) {
  app->screen = MPX_SCREEN_REACH;
  app->ambient[0] = app->ambient_next[0] = '\0';
  mpx_copy_text(app->server_name, sizeof(app->server_name), "Living Room Plex");
  mpx_copy_text(app->profile_name, sizeof(app->profile_name), "Robin");
  app->reach = (MpxReach){.trying = true, .since_ms = app->now_ms};
}

static void reach_card(MpxApp *app, MpxReachWhy why) {
  reach(app);
  app->reach =
      (MpxReach){.why = why, .since_ms = app->now_ms, .next_ms = app->now_ms + 12000u};
}
static void reach_server(MpxApp *app) { reach_card(app, MPX_REACH_SERVER); }
static void reach_network(MpxApp *app) { reach_card(app, MPX_REACH_NETWORK); }
static void reach_error(MpxApp *app) {
  reach_card(app, MPX_REACH_ERROR);
  app->reach.trying = true;
  app->prompt_col = 1u;
}

/* Before there is a code, and then without an adapter to get one with. */
static void reach_nobody(MpxApp *app) {
  reach(app);
  app->reach.nobody = true;
}
static void reach_no_adapter(MpxApp *app) {
  reach_nobody(app);
  app->reach.why = MPX_REACH_NO_ADAPTER;
  app->reach.status = MPX_ERR_IO;
  app->reach.code = -1;
}
/* All there can be at once. */
static void reach_no_cable(MpxApp *app) {
  reach_card(app, MPX_REACH_NO_CABLE);
  app->reach.trying = app->reach.profiles = true;
  app->reach.status = MPX_ERR_IO;
  app->reach.code = -1;
}

/* The profile last used has no server, and somebody else in its Home may. */
static void reach_no_servers(MpxApp *app) {
  reach_card(app, MPX_REACH_NO_SERVERS);
  app->reach.profiles = true;
}
static void reach_no_servers_alone(MpxApp *app) {
  reach_card(app, MPX_REACH_NO_SERVERS);
}
/* Every button there can be. */
static void reach_profiles(MpxApp *app) {
  reach_card(app, MPX_REACH_SERVER);
  app->reach.profiles = true;
  app->prompt_col = 2u;
}
static void reach_profiles_sure(MpxApp *app) {
  reach_profiles(app);
  press(app, MPX_BTN_RIGHT);
  press(app, MPX_BTN_ACCEPT);
}
static void reach_profiles_open(MpxApp *app) {
  reach_no_servers(app);
  press(app, MPX_BTN_RIGHT);
  press(app, MPX_BTN_ACCEPT);
  app->request.kind = MPX_REQUEST_NONE;
  app->people_count = 2u;
  strcpy(app->people[0].name, "Maya");
  app->people[0].locked = true;
  strcpy(app->people[1].name, "Robin");
  app->people[1].chosen = true;
  rest(app);
}

static void pin_no_code(MpxApp *app) {
  app->screen = MPX_SCREEN_PIN_AUTH;
  app->ambient[0] = app->ambient_next[0] = app->pin_code[0] = '\0';
}

/* ---- Chinese, Japanese and Korean -------------------------------------------- */

typedef struct Foreign {
  const char *title, *summary;
} Foreign;

/* As the servers of people who read them have them. */
static const Foreign japanese[] = {
    {"千と千尋の神隠し",
     "10歳の少女・千尋は、引っ越しの途中で不思議な町に迷い込む。豚に変えられた"
     "両親を助けるため、彼女は「千」という名で湯婆婆の湯屋で働き始める。"},
    {"劇場版「鬼滅の刃」無限列車編",
     "炭治郎たちは、短期間で40人以上が行方不明になった無限列車に乗り込み、"
     "炎柱・煉獄杏寿郎と合流する。"},
    {"シン・ゴジラ", "東京湾に突如現れた巨大不明生物が、都心へ向けて進み始めた。"},
    {"やはり俺の青春ラブコメはまちがっている。完",
     "卒業を間近に控えた奉仕部の三人。それぞれの想いが、静かに動き出す。"},
    {"君の名は。", "山奥の町で暮らす女子高生と東京の男子高生が、夢の中で入れ替わる。"},
    {"THE FIRST SLAM DUNK", "湘北高校バスケ部が、王者・山王工業に挑む。"},
    {"ルパン三世 カリオストロの城", "偽札の謎を追うルパンは、カリオストロ公国へ向かう。"},
    {"七人の侍", "戦国時代、野武士に苦しむ百姓たちは七人の侍を雇うことにした。"}};
static const Foreign simplified[] = {
    {"卧虎藏龙", "一代大侠李慕白有退出江湖之意，托付红颜知己俞秀莲将自己的青冥剑"
                  "带到京城，作为礼物送给贝勒爷。"},
    {"让子弹飞", "民国年间，花钱捐得县长的马邦德携妻及随从走马上任，途经南国某地"
                  "时遭劫匪张麻子一伙伏击。"},
    {"流浪地球2", "太阳即将毁灭，人类在地球表面建造出巨大的推进器，寻找新的家园。"},
    {"我不是药神", "一位神油店老板，从印度带回了便宜的药，也带回了许多人的希望。"},
    {"大话西游之大圣娶亲", "至尊宝被月光宝盒带回到五百年前，遇见紫霞仙子。"},
    {"霸王别姬", "段小楼与程蝶衣是一对打小一起长大的师兄弟。"},
    {"长津湖", "1950年冬，志愿军某部穿插作战连队参加长津湖战役。"},
    {"哪吒之魔童降世", "天地灵气孕育出一颗能量巨大的混元珠。"}};
static const Foreign traditional[] = {
    {"臥虎藏龍", "一代大俠李慕白有退出江湖之意，託付紅顏知己俞秀蓮將青冥劍帶到京城，"
                  "卻在當夜遭人盜走。"},
    {"我們與惡的距離", "一場無差別殺人事件之後，被害者、加害者家屬、辯護律師與媒體人的"
                        "生活都不再相同。"},
    {"海角七號", "失意的樂團主唱回到恆春，一封寄不出去的情書改變了他的夏天。"},
    {"讓子彈飛", "民國年間，花錢捐得縣長的馬邦德攜妻走馬上任，途中遭劫匪伏擊。"},
    {"無間道", "一個是臥底警察，一個是潛入警隊的黑幫成員，兩人都在尋找對方。"},
    {"那些年，我們一起追的女孩", "柯景騰與一群好朋友，都喜歡同一個女孩沈佳宜。"},
    {"悲情城市", "1945年，基隆林家四兄弟的命運隨著時代轉折。"},
    {"大佛普拉斯", "佛像工廠的夜間警衛，意外看見老闆行車記錄器裡的祕密。"}};
static const Foreign korean[] = {
    {"기생충", "전원 백수로 살 길 막막하지만 사이는 좋은 기택 가족. 장남 기우에게 "
               "명문대생 친구가 연결시켜 준 고액 과외 자리는 모처럼 싹튼 희망이다."},
    {"이상한 변호사 우영우", "천재적인 두뇌와 자폐 스펙트럼을 동시에 가진 신입 변호사의 "
                             "대형 로펌 생존기."},
    {"올드보이", "술 좋아하고 떠들기 좋아하는 오대수는 어느 날 이유도 모른 채 갇힌다."},
    {"슬기로운 의사생활", "누군가는 태어나고 누군가는 삶을 끝내는 병원의 이야기."},
    {"부산행", "정체불명의 바이러스가 퍼지고, 부산행 KTX가 출발한다."},
    {"범죄도시 4", "괴물형사 마석도가 온라인 불법 도박 조직을 쫓는다."},
    {"오징어 게임", "456억 원의 상금이 걸린 의문의 서바이벌에 사람들이 모인다."},
    {"헤어질 결심", "산에서 벌어진 변사 사건을 수사하는 형사와 사망자의 아내."}};
/* All of them and what else shares their line. */
static const Foreign mixed[] = {
    {"鬱龍警察뷁", "鬱龍警察뷁 護衛艦 繁體驚艷 驫麤龘"},
    {"Évangélion：序", "新劇場版 Évangélion 2.0「You Can (Not) Advance」"},
    {"臥虎藏龍 / 卧虎藏龙", "同じ題名、two scripts，한 줄에."},
    {"らき☆すた", "ファイナルファンタジーⅦ、㈱、℃、♪、～、——。"},
    {"攻殻機動隊 STAND ALONE COMPLEX", "2030年。Section 9 の草薙素子。"},
    {"李小龍 1973", "Bruce Lee（李小龍）と John Saxon。"},
    {"ＢＬＥＡＣＨ 千年血戦篇", "ﾊﾝｶｸ ｶﾀｶﾅ と、全角ＡＢＣ。"},
    {"포켓몬스터 XY&Z", "지우와 피카츄, 칼로스 리그!"}};

/* Two accents on a letter, and on capitals, the tallest there are. */
static const Foreign vietnamese[] = {
    {"Mắt Biếc", "Chuyện tình đơn phương của Ngạn dành cho Hà Lan, cô bạn có đôi "
                 "mắt tuyệt đẹp, bắt đầu từ ngôi làng Đo Đo thuở ấu thơ."},
    {"ẤM ÁP Ở CUỐI ĐƯỜNG HẦM",
     "Ẩn sau những bức tường là một kho báu, Ế ẩm và Ỗ ạch, Ẵm bồng, Ặc, Ợ, Ữ."},
    {"Tôi thấy hoa vàng trên cỏ xanh",
     "Tuổi thơ nghèo khó của hai anh em Thiều và Tường ở một làng quê miền Trung."},
    {"Bố già", "Ông Sang luôn lo chuyện bao đồng của cả xóm lao động nghèo."},
    {"Những đứa trẻ trong sương", "Di, một cô bé người Mông, lớn lên giữa núi rừng."},
    {"Đất rừng phương Nam", "Cậu bé An đi tìm cha khắp miền Tây sông nước."},
    {"Lật mặt 7: Một điều ước", "Năm người con, một người mẹ và một điều ước giản dị."},
    {"Người vợ cuối cùng", "Linh gặp lại người yêu cũ ở một ngôi làng Bắc Bộ."}};
static const Foreign russian[] = {
    {"Сталкер", "Проводник ведёт Писателя и Профессора через Зону к комнате, где, "
                "говорят, исполняются самые заветные желания."},
    {"Щелкунчик и Мышиный король", "Юная Маша получает в подарок деревянную игрушку."},
    {"Ирония судьбы, или С лёгким паром!",
     "Женя Лукашин просыпается в чужом городе, в квартире на такой же улице."},
    {"Москва слезам не верит", "Три подруги приезжают покорять столицу."},
    {"Брат 2", "Данила Багров отправляется в Чикаго."},
    {"ЁЛКИ", "Одна ночь, одиннадцать городов и ЦЕЛЫЙ ЭКИПАЖ ЮЖНЫХ ЩЕДРЫХ ЙОГОВ."},
    {"Служебный роман", "Новосельцев решает приударить за своей начальницей."},
    {"Иди и смотри", "Белоруссия, 1943 год. Подросток Флёра уходит к партизанам."}};
/* Ukrainian, Belarusian, Serbian, Macedonian, Bulgarian, Kazakh, Tatar and
 * Mongolian, which have letters of their own. */
static const Foreign cyrillic[] = {
    {"Тіні забутих предків", "Їхнє кохання живе серед гір, де ґрунт і є пам’ять."},
    {"Паляванне на ліс", "Ён ідзе ў лес, і лес маўчыць. Дзе ўсе?"},
    {"Ко то тамо пева", "Љубав, Њива, Ђак, Ћуприја и Џез, једног пролећа 1941."},
    {"Пред дождот", "Ѓорѓи и Ќирил, ѕвезди над Македонија."},
    {"Козият рог", "Каракачанът и дъщеря му в планината."},
    {"Көшпенділер", "Қазақ даласының ұлы ғасыры, әңгіме мен үн, өмір һәм іңір."},
    {"Татар җыры", "Әнинең җырлары, җиңел һәм моңлы, өйдә яңгырый."},
    {"Монгол өв", "Өвөг дээдсийн түүх, үеийн үед."}};
static const Foreign greek[] = {
    {"Ο Θίασος", "Ένας θίασος περιοδεύει στην Ελλάδα από το 1939 ως το 1952, "
                 "παίζοντας την «Γκόλφω» μέσα από πολέμους και απώλειες."},
    {"Αλέξης Ζορμπάς", "Ένας Άγγλος συγγραφέας φτάνει στην Κρήτη."},
    {"Ποτέ την Κυριακή", "Η Ίλια, η ψυχή του λιμανιού του Πειραιά."},
    {"Μια αιωνιότητα και μια μέρα", "Ο ποιητής Αλέξανδρος και η τελευταία του μέρα."},
    {"ΚΥΝΟΔΟΝΤΑΣ", "Ένα ζευγάρι κρατά τα παιδιά του μακριά από τον κόσμο."},
    {"Το βλέμμα του Οδυσσέα", "Τρεις χαμένες μπομπίνες, ΰλη ΐ ϊ ϋ ώ."},
    {"Ἰλιάς", "Μῆνιν ἄειδε θεὰ Πηληϊάδεω Ἀχιλῆος, ἣ μυρί’ Ἀχαιοῖς ἄλγε’ ἔθηκε."},
    {"Στέλλα", "Μια τραγουδίστρια που δεν θέλει να παντρευτεί."}};
static const Foreign georgian[] = {
    {"მონანიება", "ქალაქის ქუჩებში ვარლამ არავიძის ცხედარი ისევ და ისევ ჩნდება, "
                  "სანამ ერთი ქალი სიმართლეს არ იტყვის."},
    {"მანდარინები", "ივო და მარგუსი მანდარინის მოსავალს აგროვებენ."},
    {"ნატვრის ხე", "სოფელი, სიყვარული და ძველი ადათი."},
    {"არაჩვეულებრივი გამოფენა", "მოქანდაკე აგული ერისთავი და მისი მარმარილო."},
    {"ᲓᲘᲓᲝᲡᲢᲐᲢᲘ", "ᲛᲗᲐᲕᲠᲣᲚᲘ და მხედრული ერთად."},
    {"ჯარისკაცის მამა", "გიორგი მახარაშვილი შვილის საძებნელად მიდის."},
    {"ფიროსმანი", "მხატვრის ცხოვრება ძველ თბილისში."},
    {"ცისფერი მთები", "ავტორს თავისი მოთხრობა გამომცემლობაში მოაქვს."}};
static const Foreign armenian[] = {
    {"Նռան գույնը", "Բանաստեղծ Սայաթ-Նովայի կյանքը՝ պատկերների, գույների և "
                    "երաժշտության միջոցով։"},
    {"Տղամարդիկ", "Չորս ընկեր Երևանում օգնում են հինգերորդին սիրո հարցում։"},
    {"Մենք ենք, մեր սարերը", "Հովիվները, ոչխարները և օրենքը։"},
    {"Հին օրերի երգը", "Պատերազմի տարիները Լենինականում։"},
    {"ՊԵՊՈ", "Ձկնորսը և վաճառականը, 1935 թ․։"},
    {"Կտոր մը երկինք", "Որբ տղան և իր ձին։"},
    {"Եռանկյունի", "Դարբնոցի հինգ վարպետները։"},
    {"Բարև, ես եմ", "Ֆիզիկոս Արտյոմի հիշողությունները։"}};
/* What titles have besides letters. */
static const Foreign symbols[] = {
    {"8½", "Naked Gun 33⅓, 9½ Weeks, ⅔ of a story, ¼ mile, ¾ time and ⅛ inch."},
    {"SPY×FAMILY", "Alien³, E=mc², 98.6°, 5′ 10″, ±1, 10 µm and ÷."},
    {"¿Quién sabe?", "¡Átame! «Le Prénom» †2020‡, ¿sí? ¡No!"},
    {"€uro £ife ¥en", "$9.99, €5, £3, ¥100, ₽20, ₴7, ₹50, ₩900, ₺4 and 5¢."},
    {"© ® ™ § ¶ №", "I ♥ Huckabees, ∞, √2, ≠, ≤ and ≥."},
    {"Əhməd harada?", "Azərbaycan, Ŋ ŋ, ẞ, Ǆ and Ɓ ɓ Ɗ ɗ Ƙ ƙ."},
    {"Rāmāyaṇa", "Mahābhārata, Kṛṣṇa, Ḥusayn and Ṭabarī."},
    {"Întâlnire în Țara Ștefan", "Cymru Ẁ Ẃ Ŵ, nǐ hǎo, nǚ and ș ț."}};

static void put_foreign(MpxCatalogItem *item, const Foreign *f) {
  mpx_copy_text(item->title, sizeof(item->title), f->title);
  mpx_copy_text(item->summary, sizeof(item->summary), f->summary);
}

static void foreign_home(MpxApp *app, const Foreign f[8], MpxCjkForm form,
                         const char *heading, const char *next) {
  for (size_t i = 0u; i < app->library_count; ++i)
    app->libraries[i].form = form;
  for (size_t s = 0u; s < 2u; ++s)
    for (uint32_t i = 0u; i < 6u; ++i)
      put_foreign(&app->home[s].items[i], &f[(i + s) % 8u]);
  mpx_copy_text(app->home[0].list.heading, sizeof(app->home[0].list.heading),
                heading);
  mpx_copy_text(app->home[1].list.heading, sizeof(app->home[1].list.heading),
                next);
  rest(app);
}

static void home_japanese(MpxApp *app) {
  foreign_home(app, japanese, MPX_CJK_FORM_JAPAN, "視聴を続ける",
               "最近追加された映画");
}

static void home_chinese(MpxApp *app) {
  foreign_home(app, simplified, MPX_CJK_FORM_CHINA, "继续观看", "最近添加的电影");
}

static void home_taiwanese(MpxApp *app) {
  foreign_home(app, traditional, MPX_CJK_FORM_TAIWAN, "繼續觀看", "最近新增的電影");
}

static void home_korean(MpxApp *app) {
  foreign_home(app, korean, MPX_CJK_FORM_JAPAN, "이어서 보기", "최근 추가된 영화");
}

static void home_mixed(MpxApp *app) {
  foreign_home(app, mixed, MPX_CJK_FORM_JAPAN, "混ぜて Mixed 섞어서", "最近 Added");
}

static void home_vietnamese(MpxApp *app) {
  foreign_home(app, vietnamese, MPX_CJK_FORM_JAPAN, "Tiếp tục xem Ộ Ặ Ỹ",
               "Phim mới thêm gần đây");
}

/* Titles, a summary and names in capitals with two accents. */
static void home_vietnamese_capitals(MpxApp *app) {
  static const Foreign capitals[8] = {
      {"ẤẦẨẪẬ ẮẰẲẴẶ ẾỀỂỄỆ", "ỐỒỔỖỘ ỚỜỞỠỢ ỨỪỬỮỰ ẢẠẺẸỈỊ ỎỌỦỤỶỴỸ gjpqy ẤẦẨẪẬ ẮẰẲẴẶ "
                            "ẾỀỂỄỆ gjpqy ỐỒỔỖỘ gjpqy ẤẦẨẪẬ"},
      {"ỐỒỔỖỘ ỚỜỞỠỢ", "ấầẩẫậ"}, {"ỨỪỬỮỰ", "ắằẳẵặ"}, {"ẾỀỂỄỆ", "ếềểễệ"},
      {"ấầẩẫậ ắằẳẵặ", "ốồổỗộ"}, {"ếềểễệ ốồổỗộ", "ớờởỡợ"},
      {"ớờởỡợ ứừửữự", "ứừửữự"}, {"ảạẻẹỉịỏọủụỷỵỹ", "đĐ ơƠ ưƯ"}};
  foreign_home(app, capitals, MPX_CJK_FORM_JAPAN, "Tiếp tục Ớ Ữ Ộ Ặ", "ẤẨẪ ẾỂỄ");
}

static void home_russian(MpxApp *app) {
  foreign_home(app, russian, MPX_CJK_FORM_JAPAN, "Продолжить просмотр",
               "Недавно добавленные фильмы");
}

static void home_cyrillic(MpxApp *app) {
  foreign_home(app, cyrillic, MPX_CJK_FORM_JAPAN, "Продовжити перегляд",
               "Жақында қосылған");
}

static void home_greek(MpxApp *app) {
  foreign_home(app, greek, MPX_CJK_FORM_JAPAN, "Συνέχεια παρακολούθησης",
               "Πρόσφατα προστέθηκαν");
}

static void home_georgian(MpxApp *app) {
  foreign_home(app, georgian, MPX_CJK_FORM_JAPAN, "ყურების გაგრძელება",
               "ახლახან დამატებული");
}

static void home_armenian(MpxApp *app) {
  foreign_home(app, armenian, MPX_CJK_FORM_JAPAN, "Շարունակել դիտումը",
               "Վերջերս ավելացված");
}

static void home_symbols(MpxApp *app) {
  foreign_home(app, symbols, MPX_CJK_FORM_JAPAN, "½ price & ⅓ off", "€5 × 2");
}

/* A Russian library, whose strip goes from one alphabet on to the other. */
static void library_russian(MpxApp *app) {
  static const char alphabet[] = "АБВГДЕЖЗИЙКЛМНОПРСТУФХЦЧШЩЭЮЯ";
  library_grid(app);
  for (uint32_t i = 0u; i < MPX_APP_GRID_ITEMS; ++i) {
    MpxCatalogItem item = *movie(app, i);
    put_foreign(&item, i % 7u == 6u ? &cyrillic[i % 8u] : &russian[i % 8u]);
    if (i % 4u == 3u)
      item.poster[0] = item.thumb[0] = item.art[0] = '\0';
    mpx_list_put(&app->grid.list, app->grid.items, i, &item);
  }
  for (size_t i = 0u; i < 29u; ++i) {
    memcpy(app->letters[27u + i].label, &alphabet[2u * i], 2u);
    app->letters[27u + i].label[2] = '\0';
    app->letters[27u + i].offset = 27u * 32u + (uint32_t)i;
  }
  app->letter_count = 56u;
  app->grid.list.focus = 1u;
  app->grid.list.scroll_from = app->grid.list.scroll_to = 0;
  rest(app);
}

static void movie_people(MpxApp *app, const Foreign *film,
                         const char *const cast[8][2], const char *director,
                         const char *heading) {
  movie_page(app);
  put_foreign(&app->item, film);
  mpx_copy_text(app->detail.director, sizeof(app->detail.director), director);
  for (uint32_t i = 0u; i < 8u; ++i) {
    mpx_copy_text(app->shelves[0].items[i].title,
                  sizeof(app->shelves[0].items[i].title), cast[i][0]);
    mpx_copy_text(app->shelves[0].items[i].subtitle,
                  sizeof(app->shelves[0].items[i].subtitle), cast[i][1]);
  }
  strcpy(app->shelves[0].list.heading, heading);
  rest(app);
}

static void movie_russian(MpxApp *app) {
  static const char *const cast[8][2] = {
      {"Александр Кайдановский", "Сталкер"}, {"Юрий Йовович", "Щукин"},
      {"щедрин", "без заглавной"},          {"Їжакевич Іван", "Дід"},
      {"Θόδωρος", "Ο ποιητής"},             {"Ձախորդ Փանոս", "Փանոս"},
      {"ვახტანგ კიკაბიძე", "მიმინო"},       {"Đặng Lê Nguyên", "Ngạn"}};
  movie_people(app, &russian[0], cast, "Режиссёр: Андрей Тарковский", "В ролях");
}

static void movie_vietnamese(MpxApp *app) {
  static const char *const cast[8][2] = {
      {"Trần Nghĩa", "Ngạn"},     {"Trúc Anh", "Hà Lan"},
      {"Đỗ Khánh Vân", "Cô Thịnh"}, {"Ưng Hoàng Phúc", "Dũng"},
      {"Ơn Thị Ế", "Bà nội"},     {"Nguyễn Thị Ánh", "Mẹ"},
      {"ưng", "Bạn"},              {"Ẩn Sĩ", "Thầy"}};
  movie_people(app, &vietnamese[0], cast, "Đạo diễn: Victor Vũ", "Diễn viên");
}

static void search_russian(MpxApp *app) {
  search(app);
  app->keys = MPX_KEYS_CYRILLIC;
  strcpy(app->query, "сталк");
  for (uint32_t i = 0u; i < 6u; ++i) {
    put_foreign(&app->shelves[0].items[i], &russian[i]);
    put_foreign(&app->shelves[1].items[i], &georgian[i]);
  }
}

static void typing(MpxApp *app, MpxKeys keys, const char *query, uint8_t key) {
  (void)mpx_app_set_screen(app, MPX_SCREEN_SEARCH);
  app->keys = keys;
  app->keys_offered = keys == MPX_KEYS_LATIN ? MPX_KEYS_CYRILLIC : keys;
  app->key_index = key;
  strcpy(app->query, query);
  if (query[0] != '\0')
    app->shelves_load = MPX_LOAD_READY;
  rest(app);
}

static void search_cyrillic(MpxApp *app) {
  typing(app, MPX_KEYS_CYRILLIC, "", 27u);
}

static void search_greek(MpxApp *app) {
  typing(app, MPX_KEYS_GREEK, "", 0u);
  search(app);
  strcpy(app->query, "θιασ");
  app->key_index = 7u;
  for (uint32_t i = 0u; i < 6u; ++i)
    put_foreign(&app->shelves[0].items[i], &greek[i]);
}

static void search_georgian(MpxApp *app) {
  typing(app, MPX_KEYS_GEORGIAN, "მონანიება", 42u);
}

static void search_armenian(MpxApp *app) {
  typing(app, MPX_KEYS_ARMENIAN, "նռան գույնը", MPX_KEY_DELETE);
}

static void search_korean(MpxApp *app) {
  typing(app, MPX_KEYS_KOREAN, "", 0u);
  search(app);
  strcpy(app->query, "기생ㅊ");
  app->key_index = 14u;
  app->composing = true;
  for (uint32_t i = 0u; i < 6u; ++i)
    put_foreign(&app->shelves[0].items[i], &korean[i]);
}

/* On the key that changes the alphabet, under a field that is full. */
static void search_alphabet(MpxApp *app) {
  typing(app, MPX_KEYS_LATIN, "the unbearable lightness of being and ш щ ю",
         MPX_KEY_ALPHABET);
}

/* A library of every language, with the strip a Japanese one has. */
static void library_foreign(MpxApp *app) {
  static const char *const kana[] = {"あ", "か", "さ", "た", "な", "は",
                                     "ま", "や", "ら", "わ", "一", "七"};
  static const Foreign *const all[] = {japanese, simplified, traditional, korean,
                                       mixed};
  library_grid(app);
  for (uint32_t i = 0u; i < MPX_APP_GRID_ITEMS; ++i) {
    MpxCatalogItem item = *movie(app, i);
    put_foreign(&item, &all[i % 5u][i / 5u % 8u]);
    if (i % 4u == 3u)
      item.poster[0] = item.thumb[0] = item.art[0] = '\0';
    mpx_list_put(&app->grid.list, app->grid.items, i, &item);
  }
  for (size_t i = 0u; i < 12u; ++i) {
    strcpy(app->letters[27u + i].label, kana[i]);
    app->letters[27u + i].offset = 27u * 32u + (uint32_t)i;
  }
  app->letter_count = 39u;
  app->grid.list.focus = 6u;
  app->grid.list.scroll_from = app->grid.list.scroll_to =
      app->tier == MPX_TIER_4 ? 1 : app->tier == MPX_TIER_3 ? 1 : 0;
  rest(app);
}

static void movie_japanese(MpxApp *app) {
  static const char *const cast[][2] = {
      {"髙橋 一生", "ハク（声）"}, {"夏木 マリ", "湯婆婆・銭婆"},
      {"菅原 文太", "釜爺"},       {"宮﨑 あおい", "リン"},
      {"周潤發", "李慕白"},        {"송강호", "기택"},
      {"章子怡", "玉嬌龍"},        {"배두나", "여경"}};
  movie_page(app);
  put_foreign(&app->item, &japanese[0]);
  mpx_copy_text(app->detail.director, sizeof(app->detail.director),
                "監督：宮﨑 駿");
  for (uint32_t i = 0u; i < 8u; ++i) {
    mpx_copy_text(app->shelves[0].items[i].title,
                  sizeof(app->shelves[0].items[i].title), cast[i][0]);
    mpx_copy_text(app->shelves[0].items[i].subtitle,
                  sizeof(app->shelves[0].items[i].subtitle), cast[i][1]);
  }
  strcpy(app->shelves[0].list.heading, "キャスト");
  rest(app);
}

static void season_japanese(MpxApp *app) {
  static const Foreign names[] = {
      {"その日、人類は思い出した",
       "巨大な壁の中で暮らす人類。百年の平和は、壁の上から覗き込む超大型巨人に"
       "よって破られる。"},
      {"残酷", "壁を破られた街で、エレンは母を失う。"}};
  season(app);
  for (uint32_t i = 0u; i < 9u; ++i) {
    put_foreign(&app->shelves[0].items[i], &names[(i + 1u) % 2u]);
    strcpy(app->shelves[0].items[i].show_title, "進撃の巨人");
  }
  rest(app);
}

static void search_foreign(MpxApp *app) {
  search(app);
  for (uint32_t i = 0u; i < 6u; ++i) {
    put_foreign(&app->shelves[0].items[i], &korean[i]);
    put_foreign(&app->shelves[1].items[i], &traditional[i]);
  }
}

static void guide_foreign(MpxApp *app) {
  static const char *const channels[] = {"NHK総合1・東京", "MBC 드라마넷",
                                         "中天新聞台", "CCTV-1 综合",
                                         "TOKYO MX", "公視台語台"};
  static const char *const shows[] = {
      "ニュースウオッチ9", "나 혼자 산다", "新聞龍捲風", "新闻联播",
      "孤独のグルメ",      "런닝맨",       "一字千金",   "今日说法"};
  guide(app);
  for (uint16_t c = 0u; c < 9u; ++c) {
    mpx_copy_text(app->guide.channels[c].title,
                  sizeof(app->guide.channels[c].title), channels[c % 6u]);
    for (uint8_t p = 0u; p < app->guide.rows[c].count; ++p) {
      MpxProgram *program = &app->guide.rows[c].programs[p];
      mpx_copy_text(program->title, sizeof(program->title),
                    shows[(c + 3u * p) % 8u]);
      mpx_copy_text(program->episode, sizeof(program->episode),
                    "第12話「帰り道」");
      mpx_copy_text(program->summary, sizeof(program->summary),
                    japanese[(c + p) % 8u].summary);
    }
  }
}

static void summary_chinese(MpxApp *app) {
  home_chinese(app);
  app->panel_item = app->home[0].items[0];
  mpx_panel_open(app, MPX_PANEL_SUMMARY);
  rest(app);
}

static void pin(MpxApp *app) {
  app->screen = MPX_SCREEN_PIN_AUTH;
  app->ambient[0] = app->ambient_next[0] = '\0';
}

const Scene scenes[] = {
    {"pin", pin},
    {"reach", reach},
    {"start", start},
    {"start-menu", start_menu},
    {"start-library", start_library},
    {"start-search", start_search},
    {"reach-server", reach_server},
    {"reach-network", reach_network},
    {"reach-error", reach_error},
    {"reach-nobody", reach_nobody},
    {"reach-no-adapter", reach_no_adapter},
    {"reach-no-cable", reach_no_cable},
    {"reach-no-servers", reach_no_servers},
    {"reach-no-servers-alone", reach_no_servers_alone},
    {"reach-profiles", reach_profiles},
    {"reach-profiles-sure", reach_profiles_sure},
    {"reach-profiles-open", reach_profiles_open},
    {"home", home},
    {"home-light", home_light},
    {"movie-light", movie_light},
    {"home-down", home_down},
    {"home-pointer", home_pointer},
    {"home-loading", home_loading},
    {"menu", menu},
    {"options", item_options},
    {"profile", profile},
    {"profile-pin", profile_pin},
    {"playback", playback},
    {"playback-quality", playback_quality},
    {"playback-language", playback_language},
    {"playback-show", playback_show},
    {"about", about},
    {"pin-refused", pin_refused},
    {"library", library_grid},
    {"library-long-name", library_long_name},
    {"library-recommended-loading", library_recommended_loading},
    {"categories-loading", categories_loading},
    {"library-letters", library_letters},
    {"library-letters-light", library_letters_light},
    {"categories", library_categories},
    {"movie", movie_page},
    {"movie-loading", movie_loading},
    {"season-loading", season_loading},
    {"movie-cast", movie_cast},
    {"season", season},
    {"season-actions", season_actions},
    {"search", search},
    {"search-loading", search_loading},
    {"search-recent", search_recent},
    {"search-browse", search_browse},
    {"search-browse-last", search_browse_last},
    {"search-start-loading", search_start_loading},
    {"guide", guide},
    {"guide-tuning", guide_tuning},
    {"room", room},
    {"player", player},
    {"player-room", player_room},
    {"player-people-button", player_people_button},
    {"player-people", player_people},
    {"player-together", player_together},
    {"player-skip", player_skip},
    {"player-skip-controls", player_skip_controls},
    {"player-settings", player_settings},
    {"player-settings-off", player_settings_off},
    {"player-subtitles", player_subtitles},
    {"player-episodes", player_episodes},
    {"player-chapters", player_chapters},
    {"player-up-next", player_up_next},
    {"album", album},
    {"album-loading", album_loading},
    {"song-list", song_list},
    {"music", music},
    {"music-long", music_long},
    {"book", book},
    {"book-chapters", book_chapters},
    {"book-speeds", book_speeds},
    {"music-failed", music_failed},
    {"music-alone", music_alone},
    {"music-alone-later", music_alone_later},
    {"music-alone-dark", music_alone_dark},
    {"home-dim", home_dim},
    {"home-dark", home_dark},
    {"player-paused-dim", player_paused_dim},
    {"music-bar", music_bar},
    {"music-bar-focus", music_bar_focus},
    {"player-failed", player_failed},
    {"player-goes-on", player_goes_on},
    {"player-goes-on-room", player_goes_on_room},
    {"player-failed-live", player_failed_live},
    {"player-failed-room", player_failed_room},
    {"media-info", media_info},
    {"media-tracks", media_tracks},
    {"sign-out", sign_out},
    {"watchlist", watchlist},
    {"playlists", playlists},
    {"playlist-name", playlist_name},
    {"filters", filters},
    {"filter-values", filter_values},
    {"message", message},
    {"message-panel", message_panel},
    {"message-owner", message_owner},
    {"friends-failed", friends_failed},
    {"pin-no-code", pin_no_code},
    {"home-empty", home_empty},
    {"home-single", home_single},
    {"library-awkward", library_awkward},
    {"library-awkward-edge", library_awkward_edge},
    {"library-letters-middle", library_letters_middle},
    {"library-empty", library_empty},
    {"library-loading", library_loading},
    {"movie-bare", movie_bare},
    {"photos", photos},
    {"photo", photo},
    {"photos-last", photos_last},
    {"library-names-light", library_names_light},
    {"albums-names-light", albums_names_light},
    {"photos-names-light", photos_names_light},
    {"search-names-light", search_names_light},
    {"list-last", list_last},
    {"collection", collection},
    {"collection-long", collection_long},
    {"collection-shows", collection_shows},
    {"season-long", season_long},
    {"person", person},
    {"person-nothing", person_nothing},
    {"search-start", search_start},
    {"search-nothing", search_nothing},
    {"guide-empty", guide_empty},
    {"guide-loading", guide_loading},
    {"guide-crowded", guide_crowded},
    {"message-long", message_long},
    {"home-japanese", home_japanese},
    {"home-chinese", home_chinese},
    {"home-taiwanese", home_taiwanese},
    {"home-korean", home_korean},
    {"home-mixed", home_mixed},
    {"home-vietnamese", home_vietnamese},
    {"home-vietnamese-capitals", home_vietnamese_capitals},
    {"home-russian", home_russian},
    {"home-cyrillic", home_cyrillic},
    {"home-greek", home_greek},
    {"home-georgian", home_georgian},
    {"home-armenian", home_armenian},
    {"home-symbols", home_symbols},
    {"library-russian", library_russian},
    {"movie-russian", movie_russian},
    {"movie-vietnamese", movie_vietnamese},
    {"search-russian", search_russian},
    {"search-cyrillic", search_cyrillic},
    {"search-greek", search_greek},
    {"search-georgian", search_georgian},
    {"search-armenian", search_armenian},
    {"search-korean", search_korean},
    {"search-alphabet", search_alphabet},
    {"library-foreign", library_foreign},
    {"movie-japanese", movie_japanese},
    {"season-japanese", season_japanese},
    {"search-foreign", search_foreign},
    {"guide-foreign", guide_foreign},
    {"summary-chinese", summary_chinese},
};
const size_t scene_count = sizeof(scenes) / sizeof(scenes[0]);
