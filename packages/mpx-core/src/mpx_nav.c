#include "mpx_ui.h"

#include <stdio.h>
#include <string.h>

/* Where focus is and where it goes: lists, the page stack, the menu and what
 * can be done with an item. */

/* ---- Lists --------------------------------------------------------------- */

void mpx_list_init(MpxList *list, MpxCatalogItem *items, uint16_t cap,
                   uint16_t page, MpxTileShape shape, const char *heading) {
  memset(list, 0, sizeof(*list));
  for (uint16_t i = 0u; i < cap; ++i)
    items[i].slot = 0u;
  list->cap = cap;
  list->page = page;
  list->shape = shape;
  mpx_copy_text(list->heading, sizeof(list->heading), heading);
}

const MpxCatalogItem *mpx_list_at(const MpxList *list,
                                  const MpxCatalogItem *items, uint32_t index) {
  if (list == NULL || list->cap == 0u)
    return NULL;
  const MpxCatalogItem *item = &items[index % list->cap];
  return item->slot == index + 1u ? item : NULL;
}

void mpx_list_put(MpxList *list, MpxCatalogItem *items, uint32_t index,
                  const MpxCatalogItem *item) {
  if (list == NULL || list->cap == 0u || item == NULL)
    return;
  MpxCatalogItem *slot = &items[index % list->cap];
  *slot = *item;
  slot->slot = index + 1u;
}

uint32_t mpx_list_missing(const MpxList *list, const MpxCatalogItem *items,
                          uint32_t from, uint32_t count) {
  uint32_t end = from + count < list->total ? from + count : list->total;
  for (uint32_t i = from; i < end; ++i)
    if (mpx_list_at(list, items, i) == NULL)
      return i;
  return list->total;
}

bool mpx_nav_has_options(const MpxCatalogItem *item) {
  if (item == NULL)
    return false;
  switch (item->type) {
  case MPX_ITEM_MOVIE:
  case MPX_ITEM_SHOW:
  case MPX_ITEM_SEASON:
  case MPX_ITEM_EPISODE:
  case MPX_ITEM_ARTIST:
  case MPX_ITEM_ALBUM:
  case MPX_ITEM_TRACK:
  case MPX_ITEM_COLLECTION:
  case MPX_ITEM_PLAYLIST:
  case MPX_ITEM_ROOM:
    return true;
  default:
    return false;
  }
}

void mpx_list_drop(MpxList *list, MpxCatalogItem *items, uint32_t index) {
  /* Close the gap in what is loaded; the rest arrives as it scrolls in. */
  for (uint32_t j = index; j + 1u < list->total; ++j) {
    const MpxCatalogItem *next = mpx_list_at(list, items, j + 1u);
    if (next == NULL) {
      items[j % list->cap].slot = 0u;
      break;
    }
    mpx_list_put(list, items, j, next);
  }
  --list->total;
  items[list->total % list->cap].slot = 0u;
  if (list->focus >= list->total && list->focus > 0u)
    list->focus = list->total - 1u;
}

unsigned mpx_item_type_number(MpxItemType type) {
  return type == MPX_ITEM_SHOW     ? 2u
         : type == MPX_ITEM_ARTIST ? 8u
         : type == MPX_ITEM_ALBUM  ? 9u
                                   : 1u;
}

int mpx_nav_grid_columns(const MpxApp *app) {
  if (app->grid.list.shape == MPX_SHAPE_ROW)
    return 1;
  if (app->grid.list.shape == MPX_SHAPE_CARD) {
    /* A library's name needs more room on SD than a category's picture. */
    const bool libraries = app->screen == MPX_SCREEN_LIBRARIES;
    return app->tier != MPX_TIER_4 ? 4 : libraries ? 2 : 3;
  }
  const int sd = (int)MPX_FRAME_GRID_COLUMNS_SD + (app->wide ? 1 : 0);
  if (app->grid.list.shape == MPX_SHAPE_PHOTO)
    return app->tier == MPX_TIER_4 ? sd - 1 : (int)MPX_FRAME_GRID_COLUMNS - 2;
  return app->tier == MPX_TIER_4 ? sd
                                 : (int)MPX_FRAME_GRID_COLUMNS;
}

static int32_t shelf_step(const MpxApp *app, const MpxList *list,
                          int32_t *room) {
  MpxLayoutMetrics m = mpx_app_layout(app);
  int32_t w = m.poster_w;
  if (list->shape == MPX_SHAPE_STILL)
    w = (int32_t)MPX_FRAME_STILL_WIDTH_PX * m.viewport.h /
        (int32_t)MPX_TIER2_LOGICAL_H;
  else if (list->shape == MPX_SHAPE_PHOTO)
    w = m.poster_w * 3 / 2;
  else if (list->shape == MPX_SHAPE_AVATAR)
    w = (int32_t)MPX_FRAME_AVATAR_PX * m.viewport.h /
        (int32_t)MPX_TIER2_LOGICAL_H;
  *room = m.safe_rect.x + m.safe_rect.w -
          (int32_t)MPX_FRAME_CONTENT_INSET_PX * m.viewport.h /
              (int32_t)MPX_TIER2_LOGICAL_H;
  if (app->screen == MPX_SCREEN_SEARCH)
    *room = *room * (app->tier == MPX_TIER_4 ? 5 : 6) / 8;
  return w + m.poster_gap;
}

void mpx_app_shelf_window(const MpxApp *app, const MpxList *list,
                          uint32_t *from, uint32_t *count) {
  int32_t room, step = shelf_step(app, list, &room);
  uint32_t first = (uint32_t)(list->scroll_to / step);
  uint32_t shown = (uint32_t)(room / step) + 2u;
  /* A window may straddle pages, and must still fit the slots. */
  uint32_t limit = (uint32_t)(list->cap - list->page);
  *from = first;
  *count = shown < limit ? shown : limit;
}

void mpx_app_grid_window(const MpxApp *app, uint32_t *from, uint32_t *count) {
  uint32_t columns = (uint32_t)mpx_nav_grid_columns(app);
  uint32_t row = (uint32_t)app->grid.list.scroll_to;
  *from = row * columns;
  *count = app->grid.list.shape == MPX_SHAPE_ROW ? 16u : 4u * columns;
  if (*count > (uint32_t)(MPX_APP_GRID_ITEMS - MPX_APP_GRID_PAGE))
    *count = MPX_APP_GRID_ITEMS - MPX_APP_GRID_PAGE;
}

void mpx_nav_step_shelf(MpxApp *app, uint8_t *row, int way) {
  *row = (uint8_t)(*row + way);
  app->shelf_ms = app->now_ms;
  app->shelf_way = (int8_t)way;
}

void mpx_nav_scroll_shelf(MpxApp *app, MpxList *list) {
  int32_t room, step = shelf_step(app, list, &room);
  int32_t whole = room / step > 1 ? room / step : 1;
  int32_t focus = (int32_t)list->focus;
  int32_t first = list->scroll_to / step;
  /* Keep a neighbour on each side while there is one. */
  if (focus > 0 && focus - 1 < first)
    first = focus - 1;
  if (focus == 0)
    first = 0;
  if (focus + 1 >= first + whole && focus > 0)
    first = focus + 2 - whole;
  if (first < 0)
    first = 0;
  if (first > focus)
    first = focus;
  if (first * step == list->scroll_to)
    return;
  list->scroll_from = list->scroll_to;
  list->scroll_to = first * step;
  list->scroll_ms = app->now_ms;
}

bool mpx_nav_move_shelf(MpxApp *app, MpxList *list, uint32_t pressed) {
  if ((pressed & MPX_BTN_LEFT) != 0u) {
    if (list->focus == 0u)
      return false;
    --list->focus;
  } else if ((pressed & MPX_BTN_RIGHT) != 0u) {
    if (list->load != MPX_LOAD_READY || list->focus + 1u >= list->total)
      return true;
    ++list->focus;
  }
  mpx_nav_scroll_shelf(app, list);
  return true;
}

/* ---- Pages --------------------------------------------------------------- */

static MpxShelf *shelf_init(MpxApp *app, size_t index, MpxTileShape shape,
                            const char *heading, const char *path) {
  MpxShelf *shelf = &app->shelves[index];
  mpx_list_init(&shelf->list, shelf->items, MPX_APP_SHELF_ITEMS,
                MPX_APP_SHELF_PAGE, shape, heading);
  mpx_copy_text(shelf->list.path, sizeof(shelf->list.path), path);
  shelf->list.source = MPX_SOURCE_SERVER;
  shelf->list.load = MPX_LOAD_WANTED;
  return shelf;
}

/* The usual way round, and the other. */
static const char *const sort_queries[][2] = {
    {"titleSort", "titleSort:desc"},
    {"addedAt:desc", "addedAt"},
    {"year:desc", "year"},
    {"rating:desc", "rating"}};

const char mpx_watchlist_path[] =
    "/library/sections/watchlist/all?sort=watchlistedAt:desc";

bool mpx_nav_on_watchlist(const MpxApp *app) {
  return app->screen == MPX_SCREEN_LIST &&
         app->grid.list.source == MPX_SOURCE_DISCOVER;
}

/* Covers are square, and posters are not. */
static MpxTileShape shape_of(MpxItemType type) {
  return type == MPX_ITEM_ARTIST || type == MPX_ITEM_ALBUM ||
                 type == MPX_ITEM_TRACK
             ? MPX_SHAPE_ALBUM
         : type == MPX_ITEM_PHOTO ? MPX_SHAPE_PHOTO
                                  : MPX_SHAPE_POSTER;
}

static void grid_open(MpxApp *app, const char *path, const char *heading,
                      MpxTileShape shape, MpxItemType assume) {
  MpxGrid *grid = &app->grid;
  mpx_list_init(&grid->list, grid->items, MPX_APP_GRID_ITEMS, MPX_APP_GRID_PAGE,
                shape, heading);
  mpx_copy_text(grid->list.path, sizeof(grid->list.path), path);
  grid->list.source = strcmp(path, mpx_watchlist_path) ? MPX_SOURCE_SERVER
                                                       : MPX_SOURCE_DISCOVER;
  grid->list.assume = assume;
  grid->list.load = MPX_LOAD_WANTED;
  app->play_list.load = MPX_LOAD_WANTED;
  mpx_play_list_changed(app);
}

bool mpx_app_filtered(const MpxApp *app) {
  for (size_t i = 0u; i < app->filter_count; ++i)
    if (app->filters[i].set.key[0] != '\0')
      return true;
  return false;
}

/* Whole or not at all: half a value would find something else. */
static void add_filters(const MpxApp *app, char *path, size_t cap) {
  for (size_t i = 0u; i < app->filter_count; ++i) {
    const MpxFilter *f = &app->filters[i];
    if (f->set.key[0] == '\0' ||
        strlen(path) + strlen(f->name) + strlen(f->set.key) + 3u > cap)
      continue;
    strcat(path, "&");
    strcat(path, f->name);
    strcat(path, "=");
    strcat(path, f->set.key);
  }
}

/* What every server can do, until this one says what else it can. */
static void plain_filters(MpxApp *app) {
  const MpxItemType type = app->libraries[app->library].type;
  const bool show = type == MPX_ITEM_SHOW, photos = type == MPX_ITEM_PHOTO;
  app->filter_count = 0u;
  app->filters_load = photos ? MPX_LOAD_READY : MPX_LOAD_WANTED;
  if (type == MPX_ITEM_ARTIST || photos)
    return; /* Nobody marks music as watched. */
  app->filters[0] = (MpxFilter){.title = "Unwatched", .flag = true};
  mpx_copy_text(app->filters[0].name, sizeof(app->filters[0].name),
                show ? "unwatchedLeaves" : "unwatched");
  app->filter_count = 1u;
}

/* The open library as its sort and filters have it. */
static void library_path(const MpxApp *app, char *path, size_t cap) {
  const MpxLibrary *lib = &app->libraries[app->library];
  char of_type[16] = "";
  /* Albums and photos side by side, as they lie in its folders. */
  if (lib->type != MPX_ITEM_PHOTO)
    snprintf(of_type, sizeof(of_type), "type=%u&", mpx_item_type_number(lib->type));
  snprintf(path, cap, "/library/sections/%s/all?%ssort=%s", lib->key, of_type,
           sort_queries[app->sort % (sizeof(sort_queries) / sizeof(sort_queries[0]))]
                       [app->sort_back]);
  add_filters(app, path, cap);
}

/* A listing by name has letters to jump to, and those of last time until they are
 * read again. */
static void letters_open(MpxApp *app, bool any) {
  app->letters_load = any ? MPX_LOAD_WANTED : MPX_LOAD_IDLE;
  app->letter_count = 0u;
  if (!any)
    return;
  const MpxKnownLibrary *known = mpx_known_library(app);
  memcpy(app->letters, known->letters, sizeof(app->letters));
  app->letter_count = known->letter_count;
}

static bool by_letter(const MpxApp *app) {
  return app->sort == 0u && !app->sort_back && !mpx_app_filtered(app) &&
         app->libraries[app->library].type != MPX_ITEM_PHOTO;
}

void mpx_nav_renew_grid(MpxApp *app, uint8_t chip) {
  MpxList *list = &app->grid.list;
  if (list->load != MPX_LOAD_READY || app->is_demo_mode) {
    mpx_nav_reload_grid(app);
    return;
  }
  library_path(app, list->path, sizeof(list->path));
  list->again = MPX_AGAIN_OTHER;
  list->retry_ms = 0u;
  app->letters_due = by_letter(app);
  app->chip = chip;
}

void mpx_list_renewed(MpxApp *app, MpxList *list, MpxCatalogItem *items) {
  for (uint16_t i = 0u; i < list->cap; ++i)
    items[i].slot = 0u;
  list->load = MPX_LOAD_WANTED;
  list->again = MPX_AGAIN_NO;
  list->total = list->focus = 0u;
  list->scroll_from = list->scroll_to = 0;
  letters_open(app, app->letters_due);
}

void mpx_nav_reload_grid(MpxApp *app) {
  const MpxLibrary *lib = &app->libraries[app->library];
  const MpxTileShape shape = shape_of(lib->type);
  char path[224];
  letters_open(app, false);
  switch (app->tab) {
  case MPX_TAB_LIBRARY:
    library_path(app, path, sizeof(path));
    grid_open(app, path, lib->title, shape, lib->type);
    letters_open(app, by_letter(app));
    break;
  case MPX_TAB_COLLECTIONS:
    snprintf(path, sizeof(path), "/library/sections/%s/collections", lib->key);
    grid_open(app, path, lib->title, shape, MPX_ITEM_COLLECTION);
    break;
  case MPX_TAB_PLAYLISTS:
    snprintf(path, sizeof(path), "/playlists?sectionID=%s&playlistType=%s",
             lib->key, lib->type == MPX_ITEM_ARTIST ? "audio" : "video");
    grid_open(app, path, lib->title, shape, MPX_ITEM_PLAYLIST);
    break;
  case MPX_TAB_CATEGORIES:
    snprintf(path, sizeof(path), "/library/sections/%s/categories", lib->key);
    grid_open(app, path, lib->title, MPX_SHAPE_CARD, MPX_ITEM_CATEGORY);
    break;
  default:
    break;
  }
}

void mpx_nav_set_tab(MpxApp *app, uint8_t tab) {
  app->tab = tab;
  app->col = 0u;
  app->shelf_count = 0u;
  app->shelves_load = MPX_LOAD_IDLE;
  app->shelves_again = false;
  if (tab == MPX_TAB_RECOMMENDED)
    app->shelves_load = MPX_LOAD_WANTED;
  else
    mpx_nav_reload_grid(app);
}

/* ---- Somebody -------------------------------------------------------------- */

/* Where to look for what somebody is in. */
typedef struct Listing {
  const MpxLibrary *library;
  MpxItemType type;
} Listing;

static bool is_actor(const MpxCatalogItem *person) {
  return !strncmp(person->rating_key, "actor=", 6u);
}

/* Any library may have an actor, whom the server counts in all of them. A search
 * says which ones have a director. */
static bool may_know(const MpxCatalogItem *person, const MpxLibrary *library) {
  const size_t len = strlen(library->key);
  if (is_actor(person))
    return true;
  for (const char *at = person->parent_key; *at != '\0';) {
    const size_t n = strcspn(at, ",");
    if (n == len && !strncmp(at, library->key, n))
      return true;
    at += n + (at[n] == ',' ? 1u : 0u);
  }
  return false;
}

/* All of them, in order: films, shows, and then episodes, for a guest who is in
 * no film and no show as a whole. Returns how many come before the episodes. */
static size_t listings(const MpxApp *app, Listing out[2 * MPX_APP_LIBRARIES],
                       size_t *count) {
  static const MpxItemType kinds[][2] = {{MPX_ITEM_MOVIE, MPX_ITEM_MOVIE},
                                         {MPX_ITEM_SHOW, MPX_ITEM_SHOW},
                                         {MPX_ITEM_SHOW, MPX_ITEM_EPISODE}};
  size_t n = 0u, whole = 0u;
  for (size_t k = 0u; k < 3u; ++k) {
    whole = k == 2u ? n : whole;
    if (k == 2u && !is_actor(&app->item))
      break;
    for (size_t i = 0u; i < app->library_count; ++i)
      if (app->libraries[i].type == kinds[k][0] &&
          may_know(&app->item, &app->libraries[i]))
        out[n++] = (Listing){&app->libraries[i], kinds[k][1]};
  }
  *count = n;
  return whole;
}

/* The listing that shelf index shows: those without anything are passed over. */
static size_t listing_of(const MpxApp *app, size_t whole, size_t count,
                         size_t index) {
  for (size_t part = 0u; part < 2u; ++part) {
    const size_t from = part == 0u ? 0u : whole, to = part == 0u ? whole : count;
    bool any = false;
    for (size_t i = from; i < to; ++i) {
      if ((app->person_without >> i & 1u) != 0u)
        continue;
      any = true;
      if (index-- == 0u)
        return i;
    }
    if (any)
      break;
  }
  return count;
}

/* As many shelves as a page has. */
static void add_person_shelves(MpxApp *app) {
  Listing all[2 * MPX_APP_LIBRARIES];
  size_t count;
  const size_t whole = listings(app, all, &count);
  while (app->shelf_count < MPX_APP_PAGE_SHELVES) {
    const size_t at = listing_of(app, whole, count, app->shelf_count);
    if (at == count)
      break;
    const bool episodes = all[at].type == MPX_ITEM_EPISODE;
    char path[224], heading[MPX_APP_SUBTITLE_MAX];
    const char *const words[] = {
        episodes ? "Episodes" : all[at].library->title, " with ", app->item.title};
    for (size_t i = 0u, n = 0u; i < 3u; ++i, n = strlen(heading))
      mpx_copy_text(heading + n, sizeof(heading) - n, words[i]);
    snprintf(path, sizeof(path),
             "/library/sections/%s/all?type=%u&%s&sort=originallyAvailableAt:desc",
             all[at].library->key,
             episodes ? 4u : mpx_item_type_number(all[at].type),
             app->item.rating_key);
    shelf_init(app, app->shelf_count++, MPX_SHAPE_POSTER,
               heading, path)
        ->list.assume = all[at].type;
  }
  if (app->shelf_count == 0u)
    app->row = 0u;
}

static void enter_person(MpxApp *app) {
  app->detail.load = MPX_LOAD_READY;
  app->detail.watchlist_asked = true;
  app->row = 1u;
  add_person_shelves(app);
}

void mpx_nav_drop_person_shelf(MpxApp *app, size_t index) {
  Listing all[2 * MPX_APP_LIBRARIES];
  size_t count;
  const size_t whole = listings(app, all, &count);
  const size_t at = listing_of(app, whole, count, index);
  if (index >= app->shelf_count || at == count)
    return;
  app->person_without |= UINT32_C(1) << at;
  --app->shelf_count;
  memmove(&app->shelves[index], &app->shelves[index + 1u],
          (app->shelf_count - index) * sizeof(app->shelves[0]));
  /* Focus stays on its shelf, or goes to the one that takes its place. */
  if (app->row > index + 1u)
    --app->row;
  add_person_shelves(app);
  if (app->row > app->shelf_count)
    app->row = (uint8_t)app->shelf_count;
}

/* ---- Entering a page ------------------------------------------------------ */

/* Starts loading whatever the current page shows. */
static void enter(MpxApp *app) {
  char path[224];
  switch (app->screen) {
  case MPX_SCREEN_LIBRARY:
    app->tab_mask = (uint8_t)(1u << MPX_TAB_RECOMMENDED | 1u << MPX_TAB_LIBRARY |
                              mpx_known_library(app)->tab_mask);
    app->tabs_load = MPX_LOAD_WANTED;
    mpx_nav_set_tab(app, app->tab);
    break;
  case MPX_SCREEN_DETAIL:
    memset(&app->detail, 0, sizeof(app->detail));
    app->detail.load = MPX_LOAD_WANTED;
    app->shelf_count = 0u;
    if (app->item.type == MPX_ITEM_PERSON) {
      enter_person(app);
    } else if (app->item.type == MPX_ITEM_SHOW) {
      snprintf(path, sizeof(path), "/library/metadata/%s/children",
               app->item.rating_key);
      MpxShelf *seasons =
          shelf_init(app, 0u, MPX_SHAPE_POSTER, "Seasons", path);
      seasons->list.assume = MPX_ITEM_SEASON;
      app->shelf_count = 1u;
    } else if (app->item.type == MPX_ITEM_ARTIST) {
      snprintf(path, sizeof(path), "/library/metadata/%s/children",
               app->item.rating_key);
      shelf_init(app, 0u, MPX_SHAPE_ALBUM, "Albums", path)->list.assume =
          MPX_ITEM_ALBUM;
      app->shelf_count = 1u;
    }
    break;
  case MPX_SCREEN_ALBUM:
    memset(&app->detail, 0, sizeof(app->detail));
    if (app->item.type == MPX_ITEM_ALBUM)
      app->detail.load = MPX_LOAD_WANTED;
    snprintf(path, sizeof(path),
             app->item.type == MPX_ITEM_ALBUM ? "/library/metadata/%s/children"
                                              : "/playlists/%s/items",
             app->item.rating_key);
    grid_open(app, path, app->item.title, MPX_SHAPE_ROW,
              app->item.kind == MPX_MEDIA_MUSIC ? MPX_ITEM_TRACK : MPX_ITEM_MOVIE);
    break;
  case MPX_SCREEN_SEASON:
    memset(&app->detail, 0, sizeof(app->detail));
    snprintf(path, sizeof(path), "/library/metadata/%s/children",
             app->item.rating_key);
    shelf_init(app, 0u, MPX_SHAPE_STILL, app->item.title, path)->list.assume =
        MPX_ITEM_EPISODE;
    app->shelves[0].list.numbered = true;
    app->shelf_count = 1u;
    if (app->item.show_key[0] != '\0') {
      snprintf(path, sizeof(path), "/library/metadata/%s/children",
               app->item.show_key);
      shelf_init(app, 1u, MPX_SHAPE_POSTER, "Seasons", path)->list.assume =
          MPX_ITEM_SEASON;
      app->shelf_count = 2u;
    }
    break;
  case MPX_SCREEN_SEARCH:
    if (app->browse_load == MPX_LOAD_FAILED)
      app->browse_load = MPX_LOAD_IDLE;
    app->shelf_count = 0u;
    app->shelves_load =
        mpx_app_query_len(app) > 0u ? MPX_LOAD_WANTED : MPX_LOAD_IDLE;
    break;
  case MPX_SCREEN_GUIDE:
    if (app->guide.load != MPX_LOAD_READY)
      app->guide.load = MPX_LOAD_WANTED;
    break;
  default:
    break;
  }
}

/* The list holding focus, or NULL when buttons or chips do. */
static MpxList *focused_list(MpxApp *app) {
  switch (app->screen) {
  case MPX_SCREEN_HOME:
    return app->home_row < mpx_app_home_rows(app) ? &app->home[app->home_row].list
                                                  : NULL;
  case MPX_SCREEN_LIBRARY:
    if (app->tab != MPX_TAB_RECOMMENDED)
      return app->row >= 2u ? &app->grid.list : NULL;
    return app->row >= 1u && app->row <= app->shelf_count
               ? &app->shelves[app->row - 1u].list
               : NULL;
  case MPX_SCREEN_LIST:
    return app->row == 0u && mpx_play_list_open(app) != NULL ? NULL
                                                             : &app->grid.list;
  case MPX_SCREEN_LIBRARIES:
  case MPX_SCREEN_PHOTO:
    return &app->grid.list;
  case MPX_SCREEN_ALBUM:
    return app->row >= 1u ? &app->grid.list : NULL;
  case MPX_SCREEN_DETAIL:
    return app->row >= 1u && app->row <= app->shelf_count
               ? &app->shelves[app->row - 1u].list
               : NULL;
  case MPX_SCREEN_SEASON:
    return &app->shelves[0].list;
  case MPX_SCREEN_SEARCH: {
    const int browse = mpx_search_browsed(app);
    return browse >= 0 ? &app->browse[browse].list
           : mpx_search_asks(app) && app->row >= 1u && app->row <= app->shelf_count
               ? &app->shelves[app->row - 1u].list
               : NULL;
  }
  default:
    return NULL;
  }
}

size_t mpx_app_home_rows(const MpxApp *app) {
  return app->home_shown || app->home_load == MPX_LOAD_READY ? app->home_count : 0u;
}

const MpxCatalogItem *mpx_app_focused_item(const MpxApp *app) {
  if (app == NULL)
    return NULL;
  if (app->screen == MPX_SCREEN_PLAYER || app->screen == MPX_SCREEN_ROOM ||
      app->screen == MPX_SCREEN_MUSIC)
    return app->playing.rating_key[0] != '\0' || app->is_demo_mode
               ? &app->playing
               : NULL;
  if (app->screen == MPX_SCREEN_DETAIL || app->screen == MPX_SCREEN_ALBUM ||
      (app->row == 0u && mpx_play_list_open(app) != NULL))
    return &app->item;
  if (app->screen == MPX_SCREEN_HOME) {
    if (app->home_row >= mpx_app_home_rows(app))
      return NULL;
    const MpxShelf *shelf = &app->home[app->home_row];
    return mpx_list_at(&shelf->list, shelf->items, shelf->list.focus);
  }
  bool grid = app->screen == MPX_SCREEN_LIST ||
              app->screen == MPX_SCREEN_PHOTO ||
              app->screen == MPX_SCREEN_LIBRARIES ||
              (app->screen == MPX_SCREEN_LIBRARY &&
               app->tab != MPX_TAB_RECOMMENDED);
  if (grid)
    return app->screen == MPX_SCREEN_LIBRARY && app->row < 2u
               ? NULL
               : mpx_list_at(&app->grid.list, app->grid.items,
                             app->grid.list.focus);
  if (app->screen == MPX_SCREEN_SEARCH && !mpx_search_asks(app)) {
    const int at = mpx_search_browsed(app);
    return at >= 0 ? mpx_list_at(&app->browse[at].list, app->browse[at].items,
                                 app->browse[at].list.focus)
                   : NULL;
  }
  size_t shelf = app->screen == MPX_SCREEN_SEASON ? 0u
                 : app->row > 0u                  ? app->row - 1u
                                                  : 0u;
  if (shelf >= app->shelf_count || app->screen == MPX_SCREEN_GUIDE ||
      (app->screen == MPX_SCREEN_SEARCH && app->row == 0u))
    return NULL;
  return mpx_list_at(&app->shelves[shelf].list, app->shelves[shelf].items,
                     app->shelves[shelf].list.focus);
}

const MpxCatalogItem *mpx_nav_shelf_item(const MpxApp *app) {
  if (app->row == 0u || app->row > app->shelf_count)
    return NULL;
  const MpxShelf *shelf = &app->shelves[app->row - 1u];
  return mpx_list_at(&shelf->list, shelf->items, shelf->list.focus);
}

void mpx_nav_push(MpxApp *app) {
  if (app->stack_depth == MPX_APP_STACK_DEPTH) {
    memmove(&app->stack[0], &app->stack[1],
            (MPX_APP_STACK_DEPTH - 1u) * sizeof(app->stack[0]));
    --app->stack_depth;
  }
  MpxPageRef *ref = &app->stack[app->stack_depth++];
  memset(ref, 0, sizeof(*ref));
  ref->screen = app->screen;
  ref->row = app->screen == MPX_SCREEN_HOME ? app->home_row : app->row;
  ref->tab = app->tab;
  ref->library = app->library;
  const MpxList *list = focused_list(app);
  ref->col = list != NULL ? list->focus : app->col;
  mpx_copy_text(ref->list_path, sizeof(ref->list_path), app->grid.list.path);
  mpx_copy_text(ref->list_heading, sizeof(ref->list_heading),
                app->grid.list.heading);
  ref->list_type = app->grid.list.assume;
  ref->item = app->item;
  ref->person_without = app->person_without;
}

static void open_libraries(MpxApp *app);

/* Whether the page's data is still what the stack entry left behind. */
static bool intact(const MpxApp *app, const MpxPageRef *ref) {
  switch (ref->screen) {
  case MPX_SCREEN_HOME:
  case MPX_SCREEN_GUIDE:
    return true;
  case MPX_SCREEN_DETAIL:
    return app->detail.load == MPX_LOAD_READY && app->shelf_count > 0u &&
           app->shelves[0].list.load != MPX_LOAD_IDLE &&
           !strcmp(app->item.rating_key, ref->item.rating_key);
  case MPX_SCREEN_SEASON:
    return app->shelf_count > 0u &&
           app->shelves[0].list.assume == MPX_ITEM_EPISODE &&
           !strcmp(app->item.rating_key, ref->item.rating_key);
  case MPX_SCREEN_LIST:
  case MPX_SCREEN_ALBUM:
    return !strcmp(app->grid.list.path, ref->list_path);
  case MPX_SCREEN_LIBRARY:
    return app->library == ref->library && app->tab == ref->tab &&
           ref->tab != MPX_TAB_RECOMMENDED &&
           !strcmp(app->grid.list.path, ref->list_path);
  default:
    return false;
  }
}

static void settle(MpxApp *app) {
  app->prev_screen = app->screen;
  app->live_late = false;
  if (app->home_pushed) /* Nobody touched Home since. */
    app->home_row = 0u;
  app->home_pushed = false;
  app->panel_depth = 0u;
  app->menu_open = false;
  app->page_opened = true;
}

bool mpx_nav_back(MpxApp *app) {
  if (app->stack_depth == 0u)
    return false;
  MpxPageRef ref = app->stack[--app->stack_depth];
  /* What played there is over. */
  if (ref.screen == MPX_SCREEN_MUSIC && !app->music_on)
    return mpx_nav_back(app);
  /* The data belongs to the page being left, so only pages that never touch it
   * (the player and the lobby) can hand it back unchanged. */
  bool keep = (app->screen == MPX_SCREEN_PLAYER ||
               app->screen == MPX_SCREEN_ROOM ||
               app->screen == MPX_SCREEN_MUSIC ||
               app->screen == MPX_SCREEN_PHOTO ||
               ref.screen == MPX_SCREEN_HOME ||
               ref.screen == MPX_SCREEN_LIBRARY ||
               ref.screen == MPX_SCREEN_LIST ||
               (ref.screen == MPX_SCREEN_ALBUM &&
                ref.item.type == MPX_ITEM_PLAYLIST)) &&
              intact(app, &ref);
  settle(app);
  app->screen = ref.screen;
  if (ref.screen == MPX_SCREEN_HOME) {
    app->home_row = ref.row < app->home_count ? ref.row : 0u;
    return true;
  }
  app->row = ref.row;
  app->library = ref.library;
  app->item = ref.item;
  app->person_without = ref.person_without;
  if (!keep) {
    app->tab = ref.tab;
    enter(app);
    if (ref.screen == MPX_SCREEN_LIST)
      mpx_nav_open_list(app, ref.list_path, ref.list_heading, ref.list_type);
    if (ref.screen == MPX_SCREEN_LIBRARIES)
      open_libraries(app);
    app->row = ref.row;
  }
  app->col = ref.col > UINT8_MAX ? 0u : (uint8_t)ref.col;
  app->restore_col = ref.col;
  MpxList *list = focused_list(app);
  if (list == NULL)
    return true;
  list->focus = ref.col;
  if (list->load == MPX_LOAD_READY && list->focus >= list->total)
    list->focus = list->total > 0u ? list->total - 1u : 0u;
  if (list == &app->grid.list) {
    if (list->shape == MPX_SHAPE_ROW) {
      mpx_page_grid_focus(app, ref.col);
      return true;
    }
    int32_t row = (int32_t)ref.col / mpx_nav_grid_columns(app);
    list->scroll_from = list->scroll_to = row > 0 ? row - 1 : 0;
  } else {
    mpx_nav_scroll_shelf(app, list);
  }
  return true;
}

void mpx_nav_go(MpxApp *app, MpxScreen screen) {
  settle(app);
  app->screen = screen;
  app->row = app->col = 0u;
  app->restore_col = 0u;
  if (screen == MPX_SCREEN_SEASON)
    app->row = 1u;
  enter(app);
}

void mpx_nav_open_library(MpxApp *app, uint16_t library) {
  if (library >= app->library_count)
    return;
  app->stack_depth = 0u;
  app->library = library;
  app->sort = 0u;
  plain_filters(app);
  app->sort_back = false;
  app->tab = MPX_TAB_RECOMMENDED;
  mpx_nav_go(app, MPX_SCREEN_LIBRARY);
  app->row = 1u;
}

void mpx_nav_open_list(MpxApp *app, const char *path, const char *heading,
                       MpxItemType type) {
  char keep_path[224], keep_heading[MPX_APP_SUBTITLE_MAX];
  mpx_copy_text(keep_path, sizeof(keep_path), path);
  mpx_copy_text(keep_heading, sizeof(keep_heading), heading);
  settle(app);
  app->screen = MPX_SCREEN_LIST;
  app->row = app->col = 0u;
  app->letters_load = MPX_LOAD_IDLE;
  app->letter_count = 0u;
  grid_open(app, keep_path, keep_heading, shape_of(type), type);
}

static void open_libraries(MpxApp *app) {
  settle(app);
  app->screen = MPX_SCREEN_LIBRARIES;
  app->row = app->col = 0u;
  MpxGrid *grid = &app->grid;
  mpx_list_init(&grid->list, grid->items, MPX_APP_GRID_ITEMS, MPX_APP_GRID_PAGE,
                MPX_SHAPE_CARD, "All Libraries");
  for (size_t i = 0u; i < app->library_count; ++i) {
    MpxCatalogItem item = {.type = MPX_ITEM_CATEGORY,
                           .kind = app->libraries[i].kind};
    mpx_copy_text(item.title, sizeof(item.title), app->libraries[i].title);
    memcpy(item.art, app->libraries[i].art, sizeof(item.art));
    mpx_list_put(&grid->list, grid->items, (uint32_t)i, &item);
  }
  grid->list.total = (uint32_t)app->library_count;
  if (app->has_live_tv) {
    const MpxCatalogItem live = {.type = MPX_ITEM_CATEGORY, .title = "Live TV"};
    mpx_list_put(&grid->list, grid->items, grid->list.total++, &live);
  }
  grid->list.load = MPX_LOAD_READY;
}

MpxStatus mpx_app_set_screen(MpxApp *app, MpxScreen screen) {
  if (app == NULL)
    return MPX_ERR_INVALID_ARG;
  if (app->in_room && screen != MPX_SCREEN_ROOM && screen != MPX_SCREEN_PLAYER)
    mpx_app_leave_room(app);
  app->stack_depth = 0u;
  if (screen == MPX_SCREEN_PIN_AUTH)
    mpx_music_stop(app);
  if (screen == MPX_SCREEN_LIBRARIES)
    open_libraries(app);
  else
    mpx_nav_go(app, screen);
  return MPX_OK;
}

/* ---- The server answers --------------------------------------------------- */

void mpx_app_put_libraries(MpxApp *app, const MpxLibrary *libraries, size_t count) {
  /* Where each of those the pages know went. */
  uint16_t to[MPX_APP_LIBRARIES + 1];
  for (size_t i = 0u; i <= MPX_APP_LIBRARIES; ++i) {
    to[i] = UINT16_MAX;
    for (size_t j = 0u; i < app->library_count && j < count; ++j)
      if (!strcmp(app->libraries[i].key, libraries[j].key))
        to[i] = (uint16_t)j;
  }
  memcpy(app->libraries, libraries, count * sizeof(libraries[0]));
  app->library_count = count;
  app->menu_changed = true;
  app->browse_load = MPX_LOAD_IDLE;
  for (size_t i = 0u; i < app->stack_depth; ++i) {
    MpxPageRef *ref = &app->stack[i];
    ref->library = to[ref->library <= MPX_APP_LIBRARIES ? ref->library
                                                         : MPX_APP_LIBRARIES];
    if (ref->library != UINT16_MAX)
      continue;
    ref->library = 0u;
    if (ref->screen == MPX_SCREEN_LIBRARY)
      ref->screen = MPX_SCREEN_HOME;
  }
  const uint16_t open = to[app->library <= MPX_APP_LIBRARIES ? app->library
                                                             : MPX_APP_LIBRARIES];
  app->library = open != UINT16_MAX ? open : 0u;
  if (open == UINT16_MAX && app->screen == MPX_SCREEN_LIBRARY)
    (void)mpx_app_set_screen(app, MPX_SCREEN_HOME);
}

void mpx_app_reached(MpxApp *app) {
  const bool menu = app->menu_open;
  const uint8_t panel = app->panel_depth;
  /* Coming back to a page asks for what it shows. */
  if (app->screen != MPX_SCREEN_REACH)
    mpx_nav_push(app);
  if (!mpx_nav_back(app))
    (void)mpx_app_set_screen(app, MPX_SCREEN_HOME);
  app->menu_open = menu;
  app->panel_depth = panel;
}

/* ---- Requests ------------------------------------------------------------ */

void mpx_nav_request(MpxApp *app, MpxRequestKind kind) {
  if (app->request.kind != MPX_REQUEST_NONE)
    return;
  memset(&app->request, 0, sizeof(app->request));
  app->request.kind = kind;
}

bool mpx_nav_busy(const MpxApp *app, MpxRequestKind kind) {
  return app->request.kind == kind;
}

/* ---- Items --------------------------------------------------------------- */

bool mpx_item_started(const MpxCatalogItem *item) {
  return item != NULL && (item->view_offset_ms > 0u || item->progress_pct > 0u);
}

/* A collection or an album of photos: a header over the grid of what is in it. */
static void open_titles(MpxApp *app, const MpxCatalogItem *item,
                        MpxItemType type) {
  char path[224];
  mpx_nav_push(app);
  app->item = *item;
  (void)mpx_play_list_path(item, path, sizeof(path));
  mpx_nav_open_list(app, path, item->title, type);
  app->row = mpx_play_list_plays(app, &app->item) ? 0u : 1u;
}

static bool plays(const MpxCatalogItem *item) {
  return item->type == MPX_ITEM_MOVIE || item->type == MPX_ITEM_EPISODE;
}

/* The list a page has its focus in, with the songs there around this one. */
static void play_here(MpxApp *app) {
  const MpxList *list = focused_list(app);
  if (list == NULL)
    return;
  if (list == &app->grid.list) {
    mpx_app_play_songs(app, list, app->grid.items, list->focus);
    return;
  }
  const MpxShelf *shelf = app->screen == MPX_SCREEN_HOME
                              ? &app->home[app->home_row]
                              : &app->shelves[app->row - 1u];
  mpx_app_play_songs(app, list, shelf->items, list->focus);
}

/* The focused photo, with those around it. The page of one looks through the grid,
 * so a shelf becomes that. */
static void open_photo(MpxApp *app) {
  const MpxList *from = focused_list(app);
  if (from == NULL || from == &app->grid.list) {
    mpx_photo_open(app);
    return;
  }
  const MpxShelf *shelf = &app->shelves[app->row - 1u];
  const uint32_t focus = from->focus, total = from->total;
  char path[sizeof(from->path)];
  mpx_copy_text(path, sizeof(path), from->path);
  grid_open(app, path, from->heading, MPX_SHAPE_PHOTO, MPX_ITEM_PHOTO);
  for (uint32_t i = 0u; i < MPX_APP_SHELF_ITEMS; ++i)
    if (shelf->items[i].slot > 0u && shelf->items[i].slot <= total)
      mpx_list_put(&app->grid.list, app->grid.items, shelf->items[i].slot - 1u,
                   &shelf->items[i]);
  app->grid.list.total = total;
  app->grid.list.load = MPX_LOAD_READY;
  app->grid.list.focus = focus;
  mpx_photo_open(app);
}

void mpx_app_open_item(MpxApp *app, const MpxCatalogItem *item) {
  if (app == NULL || item == NULL)
    return;
  const MpxCatalogItem picked = *item;
  char path[224];
  switch (picked.type) {
  case MPX_ITEM_ROOM:
    if (picked.episode < app->room_total)
      mpx_app_open_room(app, &picked, &app->rooms[picked.episode]);
    return;
  case MPX_ITEM_UNKNOWN:
    return;
  case MPX_ITEM_TRACK:
    play_here(app);
    return;
  case MPX_ITEM_PERSON:
    /* Everything here with them in it. */
    if (picked.rating_key[0] == '\0')
      return;
    if (is_actor(&picked) || strchr(picked.parent_key, ',') != NULL) {
      mpx_app_open_found(app, &picked);
      return;
    }
    mpx_nav_push(app);
    snprintf(path, sizeof(path), "/library/sections/%s/all?%s", picked.parent_key,
             picked.rating_key);
    mpx_nav_open_list(app, path, picked.title, MPX_ITEM_MOVIE);
    return;
  case MPX_ITEM_CHANNEL:
    mpx_nav_push(app);
    mpx_nav_go(app, MPX_SCREEN_GUIDE);
    for (uint16_t i = 0u; i < app->guide.channel_count; ++i)
      if (!strcmp(app->guide.channels[i].title, picked.show_title))
        app->guide.focus = i;
    app->guide.cursor_s = mpx_app_unix_s(app);
    return;
  case MPX_ITEM_CATEGORY:
    if (app->screen == MPX_SCREEN_LIBRARIES) {
      const uint16_t at = (uint16_t)app->grid.list.focus;
      app->stack_depth = 0u;
      if (at < app->library_count)
        mpx_nav_open_library(app, at);
      else
        mpx_nav_go(app, MPX_SCREEN_GUIDE);
      return;
    }
    mpx_nav_push(app);
    if (app->libraries[app->library].type == MPX_ITEM_PHOTO)
      snprintf(path, sizeof(path), "/library/sections/%s/all?genre=%s",
               app->libraries[app->library].key, picked.rating_key);
    else
      snprintf(path, sizeof(path), "/library/sections/%s/all?type=%u&genre=%s",
               app->libraries[app->library].key,
               mpx_item_type_number(app->libraries[app->library].type),
               picked.rating_key);
    mpx_nav_open_list(app, path, picked.title,
                      app->libraries[app->library].type);
    return;
  case MPX_ITEM_COLLECTION:
    open_titles(app, &picked,
                picked.kind == MPX_MEDIA_MUSIC ? MPX_ITEM_ALBUM : MPX_ITEM_MOVIE);
    return;
  case MPX_ITEM_PHOTO:
    open_photo(app);
    return;
  case MPX_ITEM_PHOTO_ALBUM:
    open_titles(app, &picked, MPX_ITEM_PHOTO);
    return;
  case MPX_ITEM_MOVIE:
  case MPX_ITEM_SHOW:
  case MPX_ITEM_SEASON:
  case MPX_ITEM_EPISODE:
  case MPX_ITEM_ARTIST:
  case MPX_ITEM_ALBUM:
  case MPX_ITEM_PLAYLIST:
    break;
  }
  if (mpx_nav_on_watchlist(app)) {
    /* A watchlisted title is a Discover entry; find it on this server first. */
    mpx_nav_request(app, MPX_REQUEST_OPEN_WATCHLISTED);
    return;
  }
  mpx_app_open_found(app, &picked);
}

void mpx_app_open_found(MpxApp *app, const MpxCatalogItem *item) {
  if (app == NULL || item == NULL)
    return;
  const MpxCatalogItem picked = *item;
  mpx_nav_push(app);
  app->item = picked;
  app->person_without = 0u;
  mpx_nav_go(app, picked.type == MPX_ITEM_SEASON ? MPX_SCREEN_SEASON
                  : picked.type == MPX_ITEM_ALBUM ||
                          picked.type == MPX_ITEM_PLAYLIST
                      ? MPX_SCREEN_ALBUM
                      : MPX_SCREEN_DETAIL);
}

size_t mpx_nav_actions(const MpxApp *app, const MpxCatalogItem *item,
                       MpxItemAction out[5]) {
  size_t n = 0u;
  if (item == NULL || item->type == MPX_ITEM_UNKNOWN ||
      item->type == MPX_ITEM_PERSON)
    return 0u;
  if (mpx_play_list_plays(app, item))
    out[n++] = MPX_ACTION_PLAY;
  if (item->type == MPX_ITEM_PHOTO_ALBUM)
    return n;
  const bool list = item->type == MPX_ITEM_COLLECTION ||
                    (item->type == MPX_ITEM_PLAYLIST && app->is_demo_mode);
  if (item->kind == MPX_MEDIA_MUSIC || list || item->type == MPX_ITEM_PLAYLIST) {
    /* An artist or a collection without a text has nothing more to offer. */
    if (item->summary[0] != '\0' || (item->type != MPX_ITEM_ARTIST && !list))
      out[n++] = MPX_ACTION_MORE;
    return n;
  }
  out[n++] = MPX_ACTION_ROOM;
  if (!app->is_demo_mode)
    out[n++] = MPX_ACTION_WATCHED;
  /* It has its place before it is known whether the title is on it. */
  if (app->screen == MPX_SCREEN_DETAIL && !app->is_demo_mode &&
      (app->detail.watchlist != MPX_WATCHLIST_UNKNOWN ||
       (item->on_plex && !app->detail.watchlist_asked)))
    out[n++] = MPX_ACTION_WATCHLIST;
  if (mpx_panel_has_options(app, item, true))
    out[n++] = MPX_ACTION_MORE;
  return n;
}

const char *mpx_nav_action_label(const MpxApp *app, const MpxCatalogItem *item,
                                 MpxItemAction action) {
  switch (action) {
  case MPX_ACTION_PLAY:
    return (item == mpx_play_list_open(app) ? app->play_list.is.begun
                                            : mpx_item_started(item))
               ? "Resume"
               : "Play";
  case MPX_ACTION_ROOM:
    return "Watch Together";
  case MPX_ACTION_WATCHED:
    return item->watched ? "Mark Unwatched" : "Mark Watched";
  case MPX_ACTION_WATCHLIST:
    return "Watchlist";
  case MPX_ACTION_MORE:
  default:
    return "More";
  }
}

void mpx_nav_act(MpxApp *app, const MpxCatalogItem *item,
                 MpxItemAction action) {
  if (item == NULL || item->type == MPX_ITEM_UNKNOWN)
    return;
  switch (action) {
  case MPX_ACTION_PLAY:
  case MPX_ACTION_ROOM:
    if (item->type == MPX_ITEM_PHOTO) {
      mpx_app_open_item(app, item);
      return;
    }
    if (item->type == MPX_ITEM_TRACK) {
      play_here(app);
      return;
    }
    if (item->type == MPX_ITEM_ARTIST || item->type == MPX_ITEM_ALBUM ||
        item->type == MPX_ITEM_COLLECTION || item->type == MPX_ITEM_PLAYLIST ||
        item->type == MPX_ITEM_PHOTO_ALBUM) {
      mpx_play_list_play(app, item);
      return;
    }
    if (plays(item)) {
      if (action == MPX_ACTION_PLAY)
        mpx_app_play(app, item, UINT32_MAX);
      else
        mpx_app_open_room(app, item, NULL);
      return;
    }
    mpx_nav_request(app, MPX_REQUEST_PLAY);
    app->request.in_room = action == MPX_ACTION_ROOM;
    mpx_copy_text(app->request.key, sizeof(app->request.key), item->rating_key);
    return;
  case MPX_ACTION_WATCHED:
    mpx_nav_request(app, MPX_REQUEST_HISTORY);
    app->request.history =
        item->watched ? MPX_HISTORY_UNWATCHED : MPX_HISTORY_WATCHED;
    mpx_copy_text(app->request.key, sizeof(app->request.key), item->rating_key);
    return;
  case MPX_ACTION_WATCHLIST:
    if (app->detail.watchlist == MPX_WATCHLIST_UNKNOWN) {
      app->detail.watchlist_wanted = true; /* Once that is known. */
      return;
    }
    mpx_nav_request(app, MPX_REQUEST_WATCHLIST);
    app->request.on = app->detail.watchlist != MPX_WATCHLIST_ON;
    return;
  case MPX_ACTION_MORE:
    mpx_panel_options(app, item, true);
    return;
  }
}

/* ---- Menu ---------------------------------------------------------------- */

const char *mpx_nav_library_icon(MpxItemType type) {
  return type == MPX_ITEM_ARTIST  ? MPX_ICON_MUSIC
         : type == MPX_ITEM_SHOW  ? MPX_ICON_SCREEN
         : type == MPX_ITEM_PHOTO ? MPX_ICON_LIBRARY
                                  : MPX_ICON_FILM;
}

size_t mpx_nav_menu_rows(const MpxApp *app, MpxMenuRow rows[MPX_MENU_ROWS]) {
  size_t n = 0u;
  bool pinned = false, unpinned = false;
  for (size_t i = 0u; i < app->library_count; ++i) {
    pinned = pinned || app->libraries[i].pinned;
    unpinned = unpinned || !app->libraries[i].pinned;
  }
  rows[n++] = (MpxMenuRow){MPX_MENU_PROFILE, 0u,
                           app->profile_name[0] != '\0' ? app->profile_name
                                                        : "Profile",
                           MPX_ICON_PERSON};
  rows[n++] = (MpxMenuRow){MPX_MENU_SEARCH, 0u, "Search", MPX_ICON_SEARCH};
  rows[n++] = (MpxMenuRow){MPX_MENU_HOME, 0u, "Home", MPX_ICON_HOME};
  if (!app->is_demo_mode)
    rows[n++] =
        (MpxMenuRow){MPX_MENU_WATCHLIST, 0u, "Watchlist", MPX_ICON_BOOKMARK_ON};
  for (size_t i = 0u; i < app->library_count; ++i)
    if (!pinned || app->libraries[i].pinned)
      rows[n++] = (MpxMenuRow){MPX_MENU_LIBRARY, (uint16_t)i,
                               app->libraries[i].title,
                               mpx_nav_library_icon(app->libraries[i].type)};
  if (app->has_live_tv)
    rows[n++] = (MpxMenuRow){MPX_MENU_LIVE, 0u, "Live TV", MPX_ICON_TV};
  /* With nothing pinned every library is already listed. */
  if (pinned && unpinned)
    rows[n++] = (MpxMenuRow){MPX_MENU_ALL, 0u, "All Libraries", MPX_ICON_GRID};
  if (app->music_on)
    rows[n++] = (MpxMenuRow){MPX_MENU_SONG, 0u, "Now Playing", MPX_ICON_PLAYING};
  return n;
}

size_t mpx_nav_menu_here(const MpxApp *app) {
  MpxMenuRow rows[MPX_MENU_ROWS];
  size_t n = mpx_nav_menu_rows(app, rows), other = 0u;
  /* A page opened from another belongs to the one at the bottom. */
  MpxScreen screen = app->screen;
  uint16_t library = app->library;
  const char *list = app->grid.list.path;
  if (app->stack_depth > 0u) {
    screen = app->stack[0].screen;
    library = app->stack[0].library;
    list = app->stack[0].list_path;
  }
  for (size_t i = 0u; i < n; ++i) {
    /* A library that is not in the menu is one of all of them. */
    if (rows[i].kind == MPX_MENU_HOME ||
        (rows[i].kind == MPX_MENU_ALL && screen == MPX_SCREEN_LIBRARY))
      other = i;
    if ((rows[i].kind == MPX_MENU_SEARCH && screen == MPX_SCREEN_SEARCH) ||
        (rows[i].kind == MPX_MENU_WATCHLIST && screen == MPX_SCREEN_LIST &&
         !strcmp(list, mpx_watchlist_path)) ||
        (rows[i].kind == MPX_MENU_LIVE && screen == MPX_SCREEN_GUIDE) ||
        (rows[i].kind == MPX_MENU_ALL && screen == MPX_SCREEN_LIBRARIES) ||
        (rows[i].kind == MPX_MENU_LIBRARY && screen == MPX_SCREEN_LIBRARY &&
         rows[i].library == library))
      return i;
  }
  return other;
}

void mpx_nav_open_menu(MpxApp *app) {
  /* Holding Left runs to the start of a row and stops there. */
  if (app->repeating)
    return;
  app->menu_open = true;
  app->live_late = false;
  app->panel_ms = app->now_ms;
  app->menu_focus = (uint8_t)mpx_nav_menu_here(app);
}

void mpx_nav_tick_menu(MpxApp *app, uint32_t pressed) {
  MpxMenuRow rows[MPX_MENU_ROWS];
  size_t n = mpx_nav_menu_rows(app, rows);
  if (app->menu_focus >= n)
    app->menu_focus = (uint8_t)(n - 1u);
  if ((pressed & (MPX_BTN_BACK | MPX_BTN_RIGHT)) != 0u) {
    app->menu_open = false;
  } else if ((pressed & MPX_BTN_UP) != 0u) {
    if (app->menu_focus > 0u)
      --app->menu_focus;
  } else if ((pressed & MPX_BTN_DOWN) != 0u) {
    if (app->menu_focus + 1u < n)
      ++app->menu_focus;
  } else if ((pressed & MPX_BTN_MENU) != 0u &&
             rows[app->menu_focus].kind == MPX_MENU_LIBRARY) {
    app->panel_library = rows[app->menu_focus].library;
    mpx_panel_open(app, MPX_PANEL_LIBRARY);
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    MpxMenuRow row = rows[app->menu_focus];
    if (row.kind != MPX_MENU_PROFILE && row.kind != MPX_MENU_SONG)
      app->stack_depth = 0u;
    switch (row.kind) {
    case MPX_MENU_PROFILE:
      mpx_panel_open(app, MPX_PANEL_PROFILE);
      break;
    case MPX_MENU_SEARCH:
      app->query[0] = '\0';
      mpx_page_search_open(app);
      mpx_nav_go(app, MPX_SCREEN_SEARCH);
      break;
    case MPX_MENU_HOME:
      mpx_nav_go(app, MPX_SCREEN_HOME);
      break;
    case MPX_MENU_WATCHLIST:
      mpx_nav_open_list(app, mpx_watchlist_path, "Watchlist", MPX_ITEM_MOVIE);
      break;
    case MPX_MENU_LIBRARY:
      mpx_nav_open_library(app, row.library);
      break;
    case MPX_MENU_LIVE:
      mpx_nav_go(app, MPX_SCREEN_GUIDE);
      break;
    case MPX_MENU_ALL:
      open_libraries(app);
      break;
    case MPX_MENU_SONG:
      app->menu_open = false;
      mpx_music_open(app);
      break;
    }
  }
}

/* Where the menu's rows go. The rail shows the icons of the same rows in the same
 * places, so opening it moves nothing. */
typedef struct MenuRows {
  MpxMenuRow rows[MPX_MENU_ROWS];
  size_t n, first, shown, here;
  int16_t top;
} MenuRows;

static void menu_rows(const MpxUi *ui, MenuRows *m) {
  const MpxApp *app = ui->app;
  m->n = mpx_nav_menu_rows(app, m->rows);
  for (size_t i = 0u; app->live_late && i < m->n; ++i)
    if (m->rows[i].kind == MPX_MENU_LIVE) {
      --m->n;
      memmove(&m->rows[i], &m->rows[i + 1u], (m->n - i) * sizeof(m->rows[0]));
    }
  m->here = mpx_nav_menu_here(app);
  const int16_t inset = ui->safe.x < ui->hint_h ? ui->safe.x : ui->hint_h;
  const size_t fit = (size_t)((ui->vp.h - 2 * inset) / ui->menu_row);
  const size_t at = app->menu_open ? app->menu_focus : m->here;
  m->shown = m->n < fit ? m->n : fit;
  m->first = at + 2u > fit ? at + 2u - fit : 0u;
  if (m->first + m->shown > m->n)
    m->first = m->n - m->shown;
  m->top = (int16_t)(((ui->vp.h - (int16_t)m->shown * ui->menu_row) / 2) & ~1);
}

static MpxRect menu_row(const MpxUi *ui, const MenuRows *m, size_t i) {
  const int16_t gap = ui->sd ? 2 : 4;
  return (MpxRect){ui->rail_x,
                   (int16_t)(m->top + (int16_t)(i - m->first) * ui->menu_row +
                             gap / 2),
                   ui->rail, (int16_t)(ui->menu_row - gap)};
}

static void menu_icon(MpxUi *ui, MpxRect r, const MpxMenuRow *row,
                      MpxColor color) {
  if (row->kind == MPX_MENU_PROFILE && !ui->sd &&
      ui->app->profile_name[0] != '\0') {
    /* Whoever is watching. */
    const int16_t size = (int16_t)((ui->rail * 5 / 6) & ~1);
    mpx_ui_avatar(ui,
                  (MpxRect){(int16_t)(r.x + (r.w - size) / 2),
                            (int16_t)((r.y + (r.h - size) / 2) & ~1), size, size},
                  ui->app->profile_name);
    return;
  }
  mpx_ui_icon(ui, r, row->icon, color);
}

void mpx_ui_rail(MpxUi *ui) {
  mpx_ui_touch(ui, (MpxTouchTarget){
                       .rect = {0, 0, (int16_t)(ui->rail_x + ui->rail), ui->vp.h},
                       .kind = MPX_TOUCH_RAIL,
                       .row = -1,
                       .col = -1});
  MenuRows m;
  menu_rows(ui, &m);
  for (size_t i = m.first; i < m.first + m.shown; ++i) {
    const MpxRect r = menu_row(ui, &m, i);
    const bool here = i == m.here;
    /* On SD the disc's edge and the icon inside it would share scanlines, so
     * brightness alone marks the place. */
    if (here && !ui->sd)
      mpx_ui_fill(ui,
                  (MpxRect){r.x, (int16_t)((r.y + (r.h - ui->rail) / 2) & ~1),
                            ui->rail, ui->rail},
                  mpx_ui_surface(ui, MPX_COLOR_SURFACE4_RGBA8, 0xFFu),
                  (int16_t)(ui->rail / 2));
    menu_icon(ui, r, &m.rows[i],
              here     ? MPX_COLOR_TEXT_PRIMARY_RGBA8
              : ui->sd ? MPX_COLOR_TEXT_TERTIARY_RGBA8
                       : MPX_COLOR_TEXT_SECONDARY_RGBA8);
  }
}

void mpx_ui_menu(MpxUi *ui) {
  const MpxApp *app = ui->app;
  if (!app->menu_open)
    return;
  ui->layer = 6u;
  const MpxColor dim = mpx_ui_alpha(MPX_COLOR_CANVAS_RGBA8, 0xC0u);
  mpx_ui_fade(ui, ui->vp, dim, dim, dim, dim);
  const int16_t right = (int16_t)(ui->safe.x + ui->menu_w);
  MpxRect sheet = {0, 0, right, ui->vp.h};
  mpx_ui_touch_only(ui, sheet);
  const MpxColor face = mpx_ui_surface(ui, MPX_COLOR_SURFACE1_RGBA8, 0xFFu);
  mpx_ui_fade(ui, sheet, face, face, face, face);
  MenuRows m;
  menu_rows(ui, &m);
  const int16_t inset = ui->sd ? 6 : mpx_ui_px(ui, 16);
  for (size_t i = m.first; i < m.first + m.shown; ++i) {
    const MpxRect icon = menu_row(ui, &m, i);
    const int16_t air = ui->sd ? 4 : mpx_ui_px(ui, 12);
    const MpxRect r = {(int16_t)(icon.x - (ui->sd ? 0 : air)), icon.y,
                       (int16_t)(right - inset - icon.x + (ui->sd ? 0 : air)),
                       icon.h};
    mpx_ui_touch(ui, (MpxTouchTarget){.rect = r,
                                      .kind = MPX_TOUCH_MENU,
                                      .press = MPX_BTN_ACCEPT,
                                      .row = -1,
                                      .col = -1,
                                      .index = (uint32_t)i});
    const bool focus = i == app->menu_focus;
    if (focus)
      mpx_ui_fill(ui, r, MPX_COLOR_ACCENT_RGBA8, ui->radius);
    else if (i == m.here)
      mpx_ui_fill(ui, r, MPX_COLOR_SURFACE3_RGBA8, ui->radius);
    const MpxColor ink =
        focus ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8;
    menu_icon(ui, icon, &m.rows[i], ink);
    const int16_t x = (int16_t)(icon.x + icon.w + 2 * air);
    mpx_ui_text(ui, (MpxRect){x, r.y, (int16_t)(r.x + r.w - air - x), r.h},
                m.rows[i].label, ink, ui->font.body, MPX_ALIGN_LEFT);
  }
}
