/* Every page at every tier from fixed data: the visual oracle, and what the
 * 480i gate checks on each run. Needs no server. */
#include "../../../packages/mpx-core/src/mpx_ui.h"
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
    {"home-japanese", home_japanese},
    {"home-chinese", home_chinese},
    {"home-taiwanese", home_taiwanese},
    {"home-korean", home_korean},
    {"home-mixed", home_mixed},
    {"library-foreign", library_foreign},
    {"movie-japanese", movie_japanese},
    {"season-japanese", season_japanese},
    {"search-foreign", search_foreign},
    {"guide-foreign", guide_foreign},
    {"summary-chinese", summary_chinese},
};
const size_t scene_count = sizeof(scenes) / sizeof(scenes[0]);
