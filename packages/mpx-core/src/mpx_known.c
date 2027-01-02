#include "mpx_ui.h"

#include <stdio.h>
#include <string.h>

/* What was on the pages seen last. A page that is opened again shows it at once, and
 * the loader then brings it up to date in place. */

static uint32_t key_of(const char *text, uint32_t start) {
  uint32_t hash = UINT32_C(2166136261) ^ start;
  for (; *text != '\0'; ++text)
    hash = (hash ^ (uint8_t)*text) * UINT32_C(16777619);
  return hash != 0u ? hash : 1u;
}

void mpx_known_forget(MpxApp *app) {
  MpxKnown *known = &app->known;
  for (size_t i = 0u; i < known->row_cap; ++i)
    known->rows[i].key = 0u;
  for (size_t i = 0u; i < known->page_cap; ++i)
    known->pages[i].key = 0u;
  memset(known->libraries, 0, sizeof(known->libraries));
}

/* ---- Rows ------------------------------------------------------------------ */

static MpxKnownRows *find_rows(MpxKnown *known, uint32_t key) {
  for (size_t i = 0u; i < known->row_cap; ++i)
    if (known->rows[i].key == key)
      return &known->rows[i];
  return NULL;
}

void mpx_known_put_rows(MpxApp *app, const MpxList *list, uint32_t start,
                        const MpxCatalogItem *rows, size_t count) {
  MpxKnown *known = &app->known;
  if (known->row_cap == 0u || count > MPX_APP_GRID_PAGE)
    return;
  const uint32_t key = key_of(list->path, start);
  MpxKnownRows *to = find_rows(known, key);
  for (size_t i = 0u; to == NULL || (to->key != key && i < known->row_cap); ++i)
    if (to == NULL || known->rows[i].key == 0u || known->rows[i].used < to->used)
      to = &known->rows[i];
  to->key = key;
  to->used = ++known->clock;
  to->count = (uint32_t)count;
  to->total = list->total;
  memcpy(to->rows, rows, count * sizeof(rows[0]));
}

static void recall_list(MpxApp *app, MpxList *list, MpxCatalogItem *items,
                        uint32_t from, uint32_t count) {
  if (list->source == MPX_SOURCE_NONE || list->source == MPX_SOURCE_ON_NOW ||
      (list->load != MPX_LOAD_WANTED && list->load != MPX_LOAD_READY))
    return;
  if (list->again == MPX_AGAIN_OTHER) {
    if (find_rows(&app->known, key_of(list->path, 0u)) == NULL)
      return;
    mpx_list_renewed(app, list, items);
    from = 0u;
  }
  for (;;) {
    const bool first = list->load == MPX_LOAD_WANTED;
    const uint32_t at = first ? from : mpx_list_missing(list, items, from, count);
    if (!first && at >= list->total)
      return;
    MpxKnownRows *known = find_rows(&app->known, key_of(list->path, at));
    if (known == NULL || (known->count == 0u && !first))
      return;
    known->used = ++app->known.clock;
    for (uint32_t i = 0u; i < known->count; ++i)
      mpx_list_put(list, items, at + i, &known->rows[i]);
    list->total = known->total;
    list->load = MPX_LOAD_READY;
    list->again = MPX_AGAIN_SAME;
    list->again_at = UINT32_MAX;
    if (list->focus >= list->total)
      list->focus = list->total > 0u ? list->total - 1u : 0u;
  }
}

static void recall_shelves(MpxApp *app) {
  for (size_t i = 0u; i < app->shelf_count; ++i) {
    MpxShelf *shelf = &app->shelves[i];
    const bool wanted = shelf->list.load == MPX_LOAD_WANTED;
    uint32_t from, count;
    mpx_app_shelf_window(app, &shelf->list, &from, &count);
    recall_list(app, &shelf->list, shelf->items, from, count);
    if (!wanted || shelf->list.load != MPX_LOAD_READY || shelf->list.total > 0u ||
        app->screen != MPX_SCREEN_DETAIL)
      continue;
    /* It had nothing, and did not stay. */
    if (shelf->list.source == MPX_SOURCE_FIRST_HUB) {
      --app->shelf_count;
      if (app->row > app->shelf_count)
        app->row = (uint8_t)app->shelf_count;
    } else if (app->item.type == MPX_ITEM_PERSON) {
      mpx_nav_drop_person_shelf(app, i--);
    }
  }
}

/* ---- Pages ----------------------------------------------------------------- */

static MpxKnownPage *page_of(MpxApp *app, const char *name, bool make) {
  MpxKnown *known = &app->known;
  const uint32_t key = key_of(name, 0u);
  MpxKnownPage *oldest = NULL;
  for (size_t i = 0u; i < known->page_cap; ++i) {
    MpxKnownPage *page = &known->pages[i];
    if (page->key == key) {
      page->used = ++known->clock;
      return page;
    }
    if (oldest == NULL || (oldest->key != 0u &&
                           (page->key == 0u || page->used < oldest->used)))
      oldest = page;
  }
  if (!make || oldest == NULL)
    return NULL;
  oldest->key = key;
  oldest->used = ++known->clock;
  oldest->shelf_count = 0u;
  return oldest;
}

/* Where the cast of a title goes: after the seasons, or the albums. */
static size_t cast_at(const MpxApp *app) {
  return app->item.type == MPX_ITEM_ARTIST || app->item.type == MPX_ITEM_SHOW ? 1u
                                                                              : 0u;
}

void mpx_item_shelves(MpxApp *app, const MpxShelf *cast) {
  if (app->item.type == MPX_ITEM_ARTIST || app->item.type == MPX_ITEM_ALBUM)
    return;
  size_t n = cast_at(app);
  MpxShelf *to = &app->shelves[n];
  const bool had = app->shelf_count > n && to->list.shape == MPX_SHAPE_AVATAR;
  const bool has = cast->list.total > 0u;
  char path[128];
  snprintf(path, sizeof(path), "/library/metadata/%s/related?count=12",
           app->item.rating_key);
  if (app->detail.again && had == has) {
    /* Nothing on the page moves for it. */
    for (uint32_t i = 0u; has && i < MPX_APP_SHELF_ITEMS; ++i)
      to->items[i] = cast->items[i];
    if (has)
      to->list.total = cast->list.total;
    if (has && to->list.focus >= to->list.total)
      to->list.focus = to->list.total - 1u;
    return;
  }
  if (has)
    *to = *cast;
  n += has;
  MpxShelf *related = &app->shelves[n];
  mpx_list_init(&related->list, related->items, MPX_APP_SHELF_ITEMS, 12u,
                MPX_SHAPE_POSTER, "Related");
  mpx_copy_text(related->list.path, sizeof(related->list.path), path);
  related->list.source = MPX_SOURCE_FIRST_HUB;
  related->list.load = MPX_LOAD_WANTED;
  app->shelf_count = n + 1u;
  if (app->row > 0u && app->row <= app->shelf_count)
    app->shelves[app->row - 1u].list.focus = app->restore_col;
}

void mpx_known_put_item(MpxApp *app, const MpxShelf *cast) {
  MpxKnownPage *page = page_of(app, app->item.rating_key, true);
  if (page == NULL)
    return;
  page->item = app->item;
  page->detail = app->detail;
  page->detail.watchlist_wanted = false;
  if (cast != NULL)
    page->cast = *cast;
}

static void recall_item(MpxApp *app) {
  const MpxKnownPage *page = page_of(app, app->item.rating_key, false);
  if (page == NULL || page->detail.load != MPX_LOAD_READY)
    return;
  /* Where it was watched to is newer in the tile it was opened from. */
  if (app->item.metadata[0] == '\0' && app->item.summary[0] == '\0')
    app->item = page->item;
  app->detail = page->detail;
  app->detail.watchlist_asked = app->detail.again = false;
  mpx_item_shelves(app, &page->cast);
  app->detail.again = true;
}

/* ---- Libraries ------------------------------------------------------------- */

static void recommended_name(const MpxApp *app, char out[24]) {
  snprintf(out, 24u, "hubs/%s", app->libraries[app->library].key);
}

void mpx_known_put_recommended(MpxApp *app) {
  char name[24];
  recommended_name(app, name);
  MpxKnownPage *page = page_of(app, name, true);
  if (page == NULL)
    return;
  page->detail.load = MPX_LOAD_IDLE;
  page->shelf_count = app->shelf_count;
  for (size_t i = 0u; i < app->shelf_count; ++i) {
    const MpxList *list = &app->shelves[i].list;
    page->shelves[i].shape = list->shape;
    memcpy(page->shelves[i].heading, list->heading, sizeof(list->heading));
    memcpy(page->shelves[i].path, list->path, sizeof(list->path));
  }
}

static void recall_recommended(MpxApp *app) {
  char name[24];
  recommended_name(app, name);
  const MpxKnownPage *page = page_of(app, name, false);
  if (page == NULL || page->shelf_count == 0u)
    return;
  for (size_t i = 0u; i < page->shelf_count; ++i) {
    MpxShelf *shelf = &app->shelves[i];
    mpx_list_init(&shelf->list, shelf->items, MPX_APP_SHELF_ITEMS,
                  MPX_APP_SHELF_PAGE, page->shelves[i].shape,
                  page->shelves[i].heading);
    memcpy(shelf->list.path, page->shelves[i].path, sizeof(shelf->list.path));
    shelf->list.source = MPX_SOURCE_SERVER;
    shelf->list.assume = app->libraries[app->library].type;
    shelf->list.load = MPX_LOAD_WANTED;
    if (i + 1u == app->row)
      shelf->list.focus = app->restore_col;
  }
  app->shelf_count = page->shelf_count;
  app->shelves_load = MPX_LOAD_READY;
  app->shelves_again = true;
  if (app->row > app->shelf_count)
    app->row = (uint8_t)app->shelf_count;
}

MpxKnownLibrary *mpx_known_library(MpxApp *app) {
  const uint32_t key = key_of(app->libraries[app->library].key, 0u);
  MpxKnownLibrary *free_one = NULL;
  for (size_t i = 0u; i < MPX_APP_LIBRARIES; ++i) {
    MpxKnownLibrary *library = &app->known.libraries[i];
    if (library->key == key)
      return library;
    if (free_one == NULL && library->key == 0u)
      free_one = library;
  }
  if (free_one == NULL)
    free_one = &app->known.libraries[0];
  *free_one = (MpxKnownLibrary){.key = key};
  return free_one;
}

/* ---- The open page --------------------------------------------------------- */

void mpx_known_recall(MpxApp *app) {
  if (app->known.row_cap == 0u || app->is_demo_mode)
    return;
  bool grid = false;
  switch (app->screen) {
  case MPX_SCREEN_LIBRARY:
    if (app->tab == MPX_TAB_RECOMMENDED && app->shelves_load == MPX_LOAD_WANTED)
      recall_recommended(app);
    grid = app->tab != MPX_TAB_RECOMMENDED;
    break;
  case MPX_SCREEN_DETAIL:
    if (app->detail.load == MPX_LOAD_WANTED)
      recall_item(app);
    break;
  case MPX_SCREEN_SEASON:
    break;
  case MPX_SCREEN_LIST:
  case MPX_SCREEN_ALBUM:
    grid = true;
    break;
  default:
    return;
  }
  if (!grid) {
    recall_shelves(app);
    return;
  }
  uint32_t from, count;
  mpx_app_grid_window(app, &from, &count);
  recall_list(app, &app->grid.list, app->grid.items, from, count);
}
