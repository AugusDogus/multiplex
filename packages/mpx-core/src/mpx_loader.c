#include "mpx_loader.h"
#include "mpx_settings.h"
#include "mpx_ui.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

enum { RETRY_MS = 5000, GUIDE_RETRY_MS = 20000, HOME_REFRESH_MS = 20000 };

void mpx_loader_start(MpxLoader *ld, MpxApp *app, const char *together_url) {
  if (ld == NULL || app == NULL)
    return;
  char together[sizeof(ld->together_url)];
  mpx_copy_text(together, sizeof(together), together_url);
  memset(ld, 0, sizeof(*ld));
  memcpy(ld->together_url, together, sizeof(together));
  app->is_demo_mode = false;
  app->authenticated = true;
  app->gone = (MpxReach){.why = MPX_REACH_FIRST};
  app->libraries_load = MPX_LOAD_WANTED;
  app->home_load = MPX_LOAD_WANTED;
  if (!app->home_shown) { /* Else it stays, and is brought up to date in place. */
    app->home_count = 0u;
    app->home_row = 0u;
  }
  app->request.kind = MPX_REQUEST_NONE;
  app->guide.load = MPX_LOAD_IDLE;
  app->guide.channel_count = 0u;
}

void mpx_loader_go_on(MpxLoader *ld, MpxApp *app) {
  app->libraries_load = MPX_LOAD_READY;
  ld->stage = MPX_HOME_HUBS;
  app->guide.load = MPX_LOAD_WANTED;
}

void mpx_loader_reset(MpxLoader *ld, MpxApp *app, const char *together_url) {
  if (ld == NULL || app == NULL)
    return;
  app->home_shown = app->home_pushed = app->home_changed = false;
  mpx_known_forget(app);
  mpx_loader_start(ld, app, together_url);
  app->shelf_count = 0u;
  app->library_count = 0u;
  app->browse_count = 0u;
  app->browse_load = MPX_LOAD_IDLE;
  app->has_live_tv = false;
  app->query[0] = '\0';
}

static bool unreachable(MpxStatus st) {
  return st == MPX_ERR_IO || st == MPX_ERR_TIMEOUT;
}

/* A name in a message, where there is room for only so much of a long one. */
typedef struct ShortName {
  char text[33];
} ShortName;
static ShortName short_name(const char *name) {
  ShortName out;
  mpx_copy_text(out.text, sizeof(out.text), name);
  return out;
}

/* What did not work, and what that leaves as it was. */
static void say_failed(const MpxPlexClient *c, MpxApp *app, MpxStatus st,
                       const char *what) {
  char said[sizeof(app->message)];
  if (st == MPX_ERR_CANCELLED || st == MPX_ERR_UNAUTHORIZED)
    return; /* Asked for, or about to become the sign-in page. */
  mpx_plex_explain(c, st, what, MPX_VIEWER_TRIES, said, sizeof(said));
  mpx_app_say(app, said);
}

static void answered(MpxApp *app) {
  if (mpx_app_gone(app))
    app->col = 0u; /* Focus was on its buttons. */
  app->gone = (MpxReach){.why = MPX_REACH_FIRST};
}

/* Says what failed once, then waits before asking again. */
static MpxStatus failed(MpxLoader *ld, const MpxPlexClient *c, MpxApp *app,
                        MpxStatus st) {
  if (st == MPX_OK)
    answered(app);
  if (st == MPX_OK || st == MPX_ERR_UNAUTHORIZED || st == MPX_ERR_CANCELLED)
    return st;
  ld->retry_ms = app->now_ms + RETRY_MS;
  app->gone = (MpxReach){
      .why = unreachable(st) ? MPX_REACH_SERVER : MPX_REACH_ERROR,
      .status = st,
      .code = (int32_t)c->last_status,
      .next_ms = ld->retry_ms};
  char said[sizeof(app->message)];
  mpx_plex_explain(c, st, "", MPX_ITSELF_TRIES, said, sizeof(said));
  mpx_app_say(app, said);
  return MPX_OK;
}

/* ---- Lists --------------------------------------------------------------- */

typedef struct Wanted {
  MpxList *list;
  MpxCatalogItem *items;
  uint32_t from, count;
} Wanted;

static bool wants_rows(const MpxApp *app, const MpxShelf *shelf,
                       uint32_t *start) {
  const MpxList *list = &shelf->list;
  if (list->source == MPX_SOURCE_NONE || list->load == MPX_LOAD_IDLE ||
      list->load == MPX_LOAD_FAILED || app->now_ms < list->retry_ms)
    return false;
  *start = 0u;
  if (list->load == MPX_LOAD_WANTED) {
    /* Reopened deep in the row: begin there. */
    uint32_t count;
    mpx_app_shelf_window(app, list, start, &count);
    return true;
  }
  uint32_t from, count;
  mpx_app_shelf_window(app, list, &from, &count);
  *start = mpx_list_missing(list, shelf->items, from, count);
  return *start < list->total;
}

static bool wants_grid(const MpxApp *app, uint32_t *start) {
  const MpxList *list = &app->grid.list;
  if (list->source == MPX_SOURCE_NONE || list->load == MPX_LOAD_IDLE ||
      list->load == MPX_LOAD_FAILED || app->now_ms < list->retry_ms)
    return false;
  if (list->again == MPX_AGAIN_OTHER) {
    *start = 0u;
    return true;
  }
  uint32_t from, count;
  mpx_app_grid_window(app, &from, &count);
  if (list->load == MPX_LOAD_WANTED) {
    *start = from;
    return true;
  }
  *start = mpx_list_missing(list, app->grid.items, from, count);
  return *start < list->total;
}

static MpxStatus load_rows(MpxLoader *ld, MpxPlexClient *c, MpxApp *app,
                           MpxList *list, MpxCatalogItem *items,
                           uint32_t start) {
  size_t count = 0u;
  uint32_t total = 0u, size = list->page;
  MpxStatus st = MPX_ERR_BUFFER_TOO_SMALL;
  /* Rows with long summaries can overflow the buffer; ask for fewer. */
  for (; size > 0u && st == MPX_ERR_BUFFER_TOO_SMALL; size /= 2u)
    st = mpx_plex_fetch_page(c, list->source, list->path, list->assume, start,
                             size, ld->rows, MPX_APP_GRID_PAGE, &count, &total);
  ld->got = (uint32_t)count;
  /* plex.tv refuses only its own list, not the sign-in to the server. */
  if (st == MPX_ERR_UNAUTHORIZED && list->source == MPX_SOURCE_DISCOVER)
    st = MPX_ERR_PROTOCOL;
  if (st == MPX_ERR_UNAUTHORIZED || st == MPX_ERR_CANCELLED)
    return st;
  const bool other = list->again == MPX_AGAIN_OTHER;
  if (st != MPX_OK && st != MPX_ERR_NOT_FOUND) {
    if (other) /* What is there would read as the answer. */
      mpx_list_renewed(app, list, items);
    list->retry_ms = app->now_ms + RETRY_MS;
    return failed(ld, c, app, st);
  }
  answered(app);
  if (other)
    mpx_list_renewed(app, list, items);
  if (count == 0u && start < total)
    total = start; /* The listing shrank, or holds nothing to show. */
  for (size_t i = 0u; i < count; ++i)
    mpx_list_put(list, items, start + (uint32_t)i, &ld->rows[i]);
  list->total = total;
  list->load = MPX_LOAD_READY;
  if (list->focus >= total)
    list->focus = total > 0u ? total - 1u : 0u;
  mpx_known_put_rows(app, list, start, ld->rows, count);
  return MPX_OK;
}

/* Reads again, in place, what a list shows from before. */
static bool rows_again(MpxLoader *ld, MpxPlexClient *c, MpxApp *app, MpxList *list,
                       MpxCatalogItem *items, uint32_t from, uint32_t count,
                       MpxStatus *st) {
  if (list->again != MPX_AGAIN_SAME || app->now_ms < list->retry_ms)
    return false;
  if (c == NULL)
    return true;
  const uint32_t at = list->again_at == UINT32_MAX ? from : list->again_at;
  *st = load_rows(ld, c, app, list, items, at);
  if (*st != MPX_OK || app->now_ms < list->retry_ms)
    return true;
  list->again_at = at + ld->got;
  if (ld->got == 0u || list->again_at >= from + count || list->again_at >= list->total)
    list->again = MPX_AGAIN_NO;
  return true;
}

/* The channels, which also say whether the menu offers Live TV. A server that
 * did not answer is asked again. */
static MpxStatus load_channels(MpxLoader *ld, MpxPlexClient *c, MpxApp *app) {
  MpxStatus st = mpx_plex_load_channels(c, &app->guide);
  if (st == MPX_ERR_CANCELLED)
    return st; /* Still wanted. */
  if (st == MPX_ERR_UNAUTHORIZED)
    return st;
  if (unreachable(st)) {
    ld->channels_retry_ms = app->now_ms + GUIDE_RETRY_MS;
  } else {
    const bool live = app->guide.channel_count > 0u;
    app->live_late = app->live_late || (live && !app->has_live_tv && app->home_shown);
    app->has_live_tv = live;
    app->menu_changed = true;
    answered(app);
    app->guide.load = st == MPX_OK ? MPX_LOAD_READY : MPX_LOAD_FAILED;
  }
  return st;
}

static MpxShelf *open_shelf(MpxShelf *shelf, const char *heading,
                            MpxTileShape shape, MpxListSource source,
                            const char *path) {
  mpx_list_init(&shelf->list, shelf->items, MPX_APP_SHELF_ITEMS,
                MPX_APP_SHELF_PAGE, shape, heading);
  mpx_copy_text(shelf->list.path, sizeof(shelf->list.path), path);
  shelf->list.source = source;
  shelf->list.load = MPX_LOAD_WANTED;
  return shelf;
}

/* ---- Home ----------------------------------------------------------------- */

/* Whether what comes or goes at that place of Home would move what the viewer sees,
 * which is the shelf with focus and a glimpse of the one under it. */
static bool home_seen(const MpxApp *app, size_t at) {
  return app->screen == MPX_SCREEN_HOME && app->home_shown &&
         at == app->home_row + 1u;
}

static bool is_rooms(const MpxShelf *shelf) {
  return shelf->items[0].slot != 0u && shelf->items[0].type == MPX_ITEM_ROOM;
}

static void remove_home(MpxApp *app, size_t index) {
  --app->home_count;
  memmove(&app->home[index], &app->home[index + 1u],
          (app->home_count - index) * sizeof(app->home[0]));
  if (app->home_row > index || app->home_row >= app->home_count)
    app->home_row = app->home_row > 0u ? (uint8_t)(app->home_row - 1u) : 0u;
}

/* Makes room at index and keeps focus on the shelf it was on. */
static MpxShelf *insert_home(MpxApp *app, size_t index) {
  if (app->home_count == MPX_APP_HOME_SHELVES)
    --app->home_count;
  memmove(&app->home[index + 1u], &app->home[index],
          (app->home_count - index) * sizeof(app->home[0]));
  const bool shown = app->screen == MPX_SCREEN_HOME && app->home_shown;
  if (app->home_count > 0u && app->home_row >= index &&
      (shown || app->home_row > 0u || app->home[index + 1u].list.focus > 0u)) {
    app->home_pushed = app->home_pushed || (app->home_row == 0u && shown &&
                                            app->home[index + 1u].list.focus == 0u);
    ++app->home_row;
  }
  ++app->home_count;
  if (app->home_row >= app->home_count) /* That shelf made room. */
    app->home_row = (uint8_t)(app->home_count - 1u);
  return &app->home[index];
}

/* What a room's tile takes from the title it is for. A duration tells that it
 * has. */
static void dress_room(MpxCatalogItem *room, const MpxCatalogItem *title) {
  room->kind = title->kind;
  room->duration_ms = title->duration_ms > 0u ? title->duration_ms : 1u;
  memcpy(room->summary, title->summary, sizeof(room->summary));
  memcpy(room->poster, title->poster, sizeof(room->poster));
  memcpy(room->art, title->art, sizeof(room->art));
  /* An episode has its own still. A movie's wide picture is its backdrop. */
  memcpy(room->thumb,
         title->type == MPX_ITEM_EPISODE || title->art[0] == '\0' ? title->thumb
                                                                  : title->art,
         sizeof(room->thumb));
}

/* Loads the title of one listed room at a time. A room whose title this server
 * does not have cannot be opened here, so it goes. */
static MpxStatus load_room_title(MpxLoader *ld, MpxPlexClient *c, MpxApp *app,
                                 bool *more) {
  *more = false;
  if (app->home_count == 0u || !is_rooms(&app->home[0]))
    return MPX_OK;
  MpxShelf *shelf = &app->home[0];
  uint32_t at = 0u;
  while (at < shelf->list.total && shelf->items[at].duration_ms > 0u)
    ++at;
  if (at == shelf->list.total)
    return MPX_OK;
  *more = true;
  char path[64];
  size_t count = 0u;
  uint32_t total = 0u;
  snprintf(path, sizeof(path), "/library/metadata/%s",
           shelf->items[at].rating_key);
  MpxStatus st =
      mpx_plex_fetch_rows(c, MPX_SOURCE_SERVER, path, MPX_ITEM_UNKNOWN, 0u, 1u,
                          ld->rows, MPX_APP_GRID_PAGE, &count, &total);
  if (st == MPX_OK && count == 1u) {
    dress_room(&shelf->items[at], &ld->rows[0]);
    return MPX_OK;
  }
  if (st != MPX_OK && st != MPX_ERR_NOT_FOUND) {
    *more = false; /* Asked again with the next look for rooms. */
    return st;
  }
  for (uint32_t i = at; i + 1u < shelf->list.total; ++i)
    mpx_list_put(&shelf->list, shelf->items, i, &shelf->items[i + 1u]);
  shelf->items[--shelf->list.total].slot = 0u;
  if (shelf->list.focus > at || shelf->list.focus >= shelf->list.total)
    shelf->list.focus -= shelf->list.focus > 0u;
  if (shelf->list.total == 0u)
    remove_home(app, 0u);
  return MPX_OK;
}

static MpxStatus load_rooms(MpxLoader *ld, MpxPlexClient *c, MpxApp *app) {
  size_t count = 0u;
  MpxStatus st = mpx_plex_list_rooms(c, ld->together_url, app->rooms,
                                     MPX_APP_ROOMS, &count);
  if (st != MPX_OK)
    return st;
  app->room_total = count;
  const bool had = app->home_count > 0u && is_rooms(&app->home[0]);
  uint32_t shown = 0u, focus = had ? app->home[0].list.focus : 0u;
  /* Titles loaded for the rooms already listed are still right. */
  const size_t known = had ? app->home[0].list.total : 0u;
  for (size_t i = 0u; i < known && i < MPX_APP_ROOMS; ++i)
    ld->rows[i] = app->home[0].items[i];
  MpxShelf *shelf = NULL;
  char prefix[160];
  snprintf(prefix, sizeof(prefix), "server://%s/", c->machine_id);
  for (size_t i = 0u; i < count; ++i) {
    const MpxPlexRoom *room = &app->rooms[i];
    const char *key = strstr(room->source_uri, "/library/metadata/");
    if (strncmp(room->source_uri, prefix, strlen(prefix)) != 0 || key == NULL)
      continue;
    key += strlen("/library/metadata/");
    /* Someone else wrote this, and it becomes part of a request. */
    if (key[0] == '\0' || key[strspn(key, "0123456789")] != '\0')
      continue;
    MpxCatalogItem item = {.type = MPX_ITEM_ROOM, .episode = (uint32_t)i};
    mpx_copy_text(item.rating_key, sizeof(item.rating_key),
                  key);
    mpx_copy_text(item.title, sizeof(item.title), room->title);
    for (size_t u = 0u; u < room->user_count; ++u)
      mpx_join_text(item.subtitle, sizeof(item.subtitle),
                    room->users[u].display_name);
    mpx_join_text(item.metadata, sizeof(item.metadata), "Watch Together");
    mpx_join_text(item.metadata, sizeof(item.metadata), item.subtitle);
    for (size_t k = 0u; k < known && k < MPX_APP_ROOMS; ++k) {
      if (strcmp(ld->rows[k].rating_key, item.rating_key) != 0 ||
          ld->rows[k].duration_ms == 0u)
        continue;
      MpxCatalogItem title = ld->rows[k];
      title.type = MPX_ITEM_EPISODE; /* thumb is already the wide picture. */
      dress_room(&item, &title);
    }
    if (shelf == NULL) {
      shelf = had ? &app->home[0] : insert_home(app, 0u);
      mpx_list_init(&shelf->list, shelf->items, MPX_APP_SHELF_ITEMS,
                    MPX_APP_SHELF_PAGE, MPX_SHAPE_STILL, "Watch Together");
    }
    mpx_list_put(&shelf->list, shelf->items, shown++, &item);
  }
  if (shelf == NULL) {
    if (had)
      remove_home(app, 0u);
    return MPX_OK;
  }
  shelf->list.total = shown;
  shelf->list.load = MPX_LOAD_READY;
  shelf->list.focus = focus < shown ? focus : shown - 1u;
  return MPX_OK;
}

/* Loads a shelf's first page before it takes a place on Home, so an empty one
 * never appears. */
static MpxStatus add_home(MpxLoader *ld, MpxPlexClient *c, MpxApp *app,
                          const char *heading, MpxTileShape shape,
                          MpxListSource source, const char *path) {
  if (app->home_count == MPX_APP_HOME_SHELVES)
    return MPX_OK;
  MpxShelf *shelf =
      open_shelf(&app->home[app->home_count], heading, shape, source, path);
  MpxStatus st = load_rows(ld, c, app, &shelf->list, shelf->items, 0u);
  if (st == MPX_OK && shelf->list.load == MPX_LOAD_READY &&
      shelf->list.total > 0u)
    ++app->home_count;
  return st;
}

static const char continue_path[] = "/hubs/continueWatching/items";

static size_t find_home(const MpxApp *app, const char *path) {
  size_t i = 0u;
  while (i < app->home_count && (app->home[i].list.source != MPX_SOURCE_SERVER ||
                                 strcmp(app->home[i].list.path, path) != 0))
    ++i;
  return i;
}

/* The last shelf goes up to its place, if nobody sees that one. */
static bool move_home(MpxApp *app, size_t to) {
  const size_t last = app->home_count - 1u;
  if (to >= last)
    return true;
  if (home_seen(app, to))
    return false;
  static MpxShelf shelf;
  shelf = app->home[last];
  --app->home_count;
  *insert_home(app, to) = shelf;
  return true;
}

/* Reads a shelf again in place; what is on screen stays until it answers. */
static MpxStatus refresh_home(MpxLoader *ld, MpxPlexClient *c, MpxApp *app,
                              size_t at) {
  MpxShelf *shelf = &app->home[at];
  MpxList *list = &shelf->list;
  size_t count = 0u;
  uint32_t total = 0u, size = list->page;
  MpxStatus st = MPX_ERR_BUFFER_TOO_SMALL;
  for (; size > 0u && st == MPX_ERR_BUFFER_TOO_SMALL; size /= 2u)
    st = mpx_plex_fetch_page(c, MPX_SOURCE_SERVER, list->path, list->assume, 0u,
                             size, ld->rows, MPX_APP_GRID_PAGE, &count, &total);
  if (st != MPX_OK)
    return st;
  if (count == 0u) {
    remove_home(app, at);
    return MPX_OK;
  }
  bool same = total == list->total;
  for (size_t i = 0u; same && i < count; ++i) {
    const MpxCatalogItem *was = mpx_list_at(list, shelf->items, (uint32_t)i);
    same = was == NULL || !strcmp(was->rating_key, ld->rows[i].rating_key);
  }
  /* Further along it is still right then. */
  for (size_t i = 0u; !same && i < MPX_APP_SHELF_ITEMS; ++i)
    shelf->items[i].slot = 0u;
  for (size_t i = 0u; i < count; ++i)
    mpx_list_put(list, shelf->items, (uint32_t)i, &ld->rows[i]);
  list->total = total;
  if (list->focus >= total)
    list->focus = total - 1u;
  return MPX_OK;
}

static MpxStatus load_continue(MpxLoader *ld, MpxPlexClient *c, MpxApp *app) {
  const size_t at = find_home(app, continue_path), before = app->home_count;
  if (at < before)
    return refresh_home(ld, c, app, at);
  MpxStatus st = add_home(ld, c, app, "Continue Watching", MPX_SHAPE_STILL,
                          MPX_SOURCE_SERVER, continue_path);
  /* Its place is under the rooms. Seen, it waits for the next look. */
  if (st == MPX_OK && app->home_count > before &&
      !move_home(app, is_rooms(&app->home[0]) ? 1u : 0u))
    --app->home_count;
  return st;
}

static bool is_hub(const MpxLoader *ld, const char *path) {
  for (size_t i = 0u; i < ld->hub_count; ++i)
    if (!ld->hubs[i].resumes && !strcmp(ld->hubs[i].key, path))
      return true;
  return false;
}

/* The server's own shelves in its order, after what Home has above them. One that
 * was there before is brought up to date where it is. */
static MpxStatus load_hub(MpxLoader *ld, MpxPlexClient *c, MpxApp *app,
                          const MpxPlexHub *hub) {
  const size_t at = find_home(app, hub->key), before = app->home_count;
  if (at < before) {
    ld->place = at + 1u;
    return refresh_home(ld, c, app, at);
  }
  MpxStatus st = add_home(ld, c, app, hub->title,
                          hub->music ? MPX_SHAPE_ALBUM : MPX_SHAPE_POSTER,
                          MPX_SOURCE_SERVER, hub->key);
  if (st == MPX_OK && app->home_count > before && move_home(app, ld->place))
    ++ld->place;
  return st;
}

/* What the server does not list any more goes, unless somebody looks at it. */
static void drop_old_hubs(const MpxLoader *ld, MpxApp *app) {
  for (size_t i = app->home_count; i-- > 0u;) {
    const MpxList *list = &app->home[i].list;
    const bool on_screen = app->screen == MPX_SCREEN_HOME &&
                           (i == app->home_row || i == app->home_row + 1u);
    if (list->source == MPX_SOURCE_SERVER && strcmp(list->path, continue_path) &&
        !is_hub(ld, list->path) && !on_screen)
      remove_home(app, i);
  }
}

/* After the rooms and Continue Watching. */
static size_t on_now_place(const MpxApp *app) {
  size_t at = 0u;
  while (at < app->home_count &&
         (is_rooms(&app->home[at]) ||
          !strcmp(app->home[at].list.path, continue_path)))
    ++at;
  return at;
}

/* Home does not wait for the guide, so this shelf goes in once nobody sees it do
 * so. */
static bool on_now_fits(const MpxLoader *ld, const MpxApp *app) {
  return ld->on_now_due && app->guide.load == MPX_LOAD_READY &&
         !home_seen(app, on_now_place(app)) &&
         /* On a full Home the last shelf makes room, unless it is in view. */
         (app->home_count < MPX_APP_HOME_SHELVES ||
          app->home_row + 2u < MPX_APP_HOME_SHELVES);
}

static MpxStatus load_on_now(MpxLoader *ld, MpxPlexClient *c, MpxApp *app) {
  if (app->home_count == MPX_APP_HOME_SHELVES)
    --app->home_count;
  MpxShelf *shelf = &app->home[app->home_count];
  const MpxStatus st =
      mpx_plex_load_on_now(c, &app->guide, mpx_app_unix_s(app), shelf);
  if (st == MPX_ERR_CANCELLED)
    return st;
  ld->on_now_due = false;
  if (st == MPX_OK && shelf->list.total > 0u) {
    ++app->home_count;
    if (!move_home(app, on_now_place(app))) {
      --app->home_count; /* Focus moved on meanwhile. */
      ld->on_now_due = true;
    }
  }
  return st == MPX_ERR_UNAUTHORIZED ? st : MPX_OK;
}

static MpxStatus home_step(MpxLoader *ld, MpxPlexClient *c, MpxApp *app) {
  MpxStatus st = MPX_OK;
  const MpxHomeStage stage = ld->stage;
  const size_t hub = ld->hub_next;
  const bool stale = app->home_stale;
  switch (ld->stage) {
  case MPX_HOME_HUBS:
    st = mpx_plex_load_hubs(c, "/hubs", false, ld->hubs, MPX_APP_HOME_SHELVES,
                            &ld->hub_count);
    ld->hub_next = 0u;
    if (st == MPX_OK) {
      ld->stage = MPX_HOME_ROOMS;
      ld->on_now_due = true;
    }
    return st;
  case MPX_HOME_ROOMS:
    /* Rooms come from another service. Home does not wait for it. */
    st = load_rooms(ld, c, app);
    if (st == MPX_ERR_UNAUTHORIZED && ld->refreshing)
      st = MPX_OK;
    ld->stage = MPX_HOME_ROOM_TITLES;
    break;
  case MPX_HOME_ROOM_TITLES: {
    bool more;
    st = load_room_title(ld, c, app, &more);
    if (!more)
      ld->stage = ld->refreshing && !app->home_stale ? MPX_HOME_IDLE
                                                     : MPX_HOME_CONTINUE;
    break;
  }
  case MPX_HOME_CONTINUE:
    st = load_continue(ld, c, app);
    app->home_stale = false;
    app->home_changed = true;
    ld->place = on_now_place(app);
    ld->stage = ld->refreshing ? MPX_HOME_IDLE : MPX_HOME_ROWS;
    break;
  case MPX_HOME_ROWS: {
    while (ld->hub_next < ld->hub_count && ld->hubs[ld->hub_next].resumes)
      ++ld->hub_next;
    if (ld->hub_next < ld->hub_count &&
        (app->home_count < MPX_APP_HOME_SHELVES ||
         find_home(app, ld->hubs[ld->hub_next].key) < app->home_count)) {
      st = load_hub(ld, c, app, &ld->hubs[ld->hub_next++]);
    } else {
      drop_old_hubs(ld, app);
      app->home_load = MPX_LOAD_READY;
      app->home_changed = true;
      ld->stage = MPX_HOME_IDLE;
    }
    break;
  }
  case MPX_HOME_IDLE:
    break;
  }
  if (st == MPX_ERR_CANCELLED) {
    /* Another page came first. This shelf is still to come. */
    ld->stage = stage;
    ld->hub_next = hub;
    app->home_stale = stale;
    return st;
  }
  /* The first shelf and the one under it are all anybody sees at first. */
  if (app->home_load == MPX_LOAD_READY ||
      (ld->stage == MPX_HOME_ROWS && app->home_count >= 2u))
    app->home_shown = true;
  if (ld->stage == MPX_HOME_IDLE) {
    ld->refreshing = false;
    app->home_refresh_ms = app->now_ms + HOME_REFRESH_MS;
  }
  /* One missing shelf is not worth interrupting anyone for. */
  return st == MPX_ERR_UNAUTHORIZED || st == MPX_ERR_CANCELLED ? st : MPX_OK;
}

const MpxShelf *mpx_loader_home_top(const MpxLoader *ld, const MpxApp *app,
                                    size_t n) {
  size_t at = find_home(app, continue_path);
  if (at < app->home_count && n-- == 0u)
    return &app->home[at];
  for (size_t i = 0u; i < ld->hub_count; ++i) {
    at = find_home(app, ld->hubs[i].key);
    if (!ld->hubs[i].resumes && at < app->home_count && n-- == 0u)
      return &app->home[at];
  }
  return NULL;
}

/* ---- Pages ---------------------------------------------------------------- */

static MpxStatus load_tabs(MpxPlexClient *c, MpxApp *app) {
  const MpxLibrary *lib = &app->libraries[app->library];
  const struct {
    const char *format;
    MpxLibraryTab tab;
  } tabs[] = {{"/library/sections/%s/collections", MPX_TAB_COLLECTIONS},
              {lib->type == MPX_ITEM_ARTIST
                   ? "/playlists?playlistType=audio&sectionID=%s"
                   : "/playlists?playlistType=video&sectionID=%s",
               MPX_TAB_PLAYLISTS},
              {"/library/sections/%s/categories", MPX_TAB_CATEGORIES}};
  uint8_t found = 0u;
  for (size_t i = 0u; i < sizeof(tabs) / sizeof(tabs[0]); ++i) {
    char path[128];
    uint32_t total = 0u;
    if (lib->type == MPX_ITEM_PHOTO && tabs[i].tab != MPX_TAB_CATEGORIES)
      continue; /* What those hold has no page here. */
    size_t len = 0u;
    /* The one %s of each format, without a non-literal format string. */
    const char *mark = strstr(tabs[i].format, "%s");
    len = (size_t)(mark - tabs[i].format);
    snprintf(path, sizeof(path), "%.*s%s%s", (int)len, tabs[i].format, lib->key,
             mark + 2);
    MpxStatus st = mpx_plex_count_rows(c, path, &total);
    if (st == MPX_ERR_UNAUTHORIZED || st == MPX_ERR_CANCELLED)
      return st;
    if (st == MPX_OK && total > 0u)
      found |= (uint8_t)(1u << tabs[i].tab);
  }
  /* All at once, and the open one stays. */
  app->tab_mask = (uint8_t)(1u << MPX_TAB_RECOMMENDED | 1u << MPX_TAB_LIBRARY |
                            1u << app->tab | found);
  mpx_known_library(app)->tab_mask = found;
  app->tabs_load = MPX_LOAD_READY;
  return MPX_OK;
}

/* Without an answer Unwatched stays, which every server knows. */
static MpxStatus load_filters(MpxPlexClient *c, MpxApp *app) {
  const MpxLibrary *lib = &app->libraries[app->library];
  MpxFilter filters[MPX_APP_FILTERS];
  size_t count = 0u;
  const MpxStatus st = mpx_plex_load_filters(c, lib->key, lib->type, filters,
                                             MPX_APP_FILTERS, &count);
  if (st == MPX_ERR_UNAUTHORIZED || st == MPX_ERR_CANCELLED)
    return st;
  if (st == MPX_OK) {
    /* What was chosen meanwhile stays chosen. */
    for (size_t i = 0u; i < count; ++i)
      for (size_t j = 0u; j < app->filter_count; ++j)
        if (!strcmp(filters[i].name, app->filters[j].name))
          filters[i].set = app->filters[j].set;
    memcpy(app->filters, filters, count * sizeof(filters[0]));
    app->filter_count = count;
  }
  app->filters_load = MPX_LOAD_READY;
  return MPX_OK;
}

static MpxStatus load_recommended(MpxPlexClient *c, MpxApp *app) {
  const MpxLibrary *lib = &app->libraries[app->library];
  MpxPlexHub hubs[MPX_APP_PAGE_SHELVES];
  size_t count = 0u;
  char path[64];
  snprintf(path, sizeof(path), "/hubs/sections/%s", lib->key);
  MpxStatus st = mpx_plex_load_hubs(c, path, lib->type == MPX_ITEM_PHOTO, hubs,
                                    MPX_APP_PAGE_SHELVES, &count);
  if (st != MPX_OK)
    return st;
  bool same = app->shelves_again && count == app->shelf_count;
  for (size_t i = 0u; same && i < count; ++i)
    same = !strcmp(app->shelves[i].list.path, hubs[i].key) &&
           !strcmp(app->shelves[i].list.heading, hubs[i].title);
  app->shelves_again = false;
  if (same)
    return MPX_OK;
  for (size_t i = 0u; i < count; ++i) {
    MpxShelf *shelf =
        open_shelf(&app->shelves[i], hubs[i].title,
                   hubs[i].photos                                ? MPX_SHAPE_PHOTO
                   : hubs[i].music || lib->type == MPX_ITEM_ARTIST ? MPX_SHAPE_ALBUM
                   : hubs[i].resumes ? MPX_SHAPE_STILL
                                     : MPX_SHAPE_POSTER,
                   MPX_SOURCE_SERVER, hubs[i].key);
    shelf->list.assume = lib->type;
    if (i + 1u == app->row)
      shelf->list.focus = app->restore_col;
  }
  app->shelf_count = count;
  app->shelves_load = MPX_LOAD_READY;
  if (app->row > count)
    app->row = (uint8_t)count;
  mpx_known_put_recommended(app);
  return MPX_OK;
}

static MpxStatus load_item(MpxPlexClient *c, MpxApp *app) {
  static MpxShelf cast;
  const bool again = app->detail.again, wanted = app->detail.watchlist_wanted;
  cast.list.total = 0u;
  MpxStatus st = mpx_plex_load_detail(c, app->item.rating_key, &app->item,
                                      &app->detail, &cast, NULL);
  if (st != MPX_OK)
    return st;
  mpx_known_put_item(app, &cast);
  app->detail.again = again;
  app->detail.watchlist_wanted = wanted;
  mpx_item_shelves(app, &cast);
  app->detail.again = false;
  return MPX_OK;
}

static MpxStatus load_watchlisted(MpxLoader *ld, MpxPlexClient *c,
                                  MpxApp *app) {
  const char *id = mpx_plex_discover_id(app->detail.guid);
  if (id == NULL || (app->item.type != MPX_ITEM_MOVIE &&
                     app->item.type != MPX_ITEM_SHOW)) {
    app->detail.watchlist_asked = true;
    return MPX_OK;
  }
  bool on = false;
  MpxStatus st = mpx_plex_watchlisted(c, id, &on);
  if (st == MPX_ERR_NOT_FOUND) {
    /* No state for one title: look through the list. */
    size_t count = 0u;
    uint32_t total;
    st = mpx_plex_fetch_rows(c, MPX_SOURCE_DISCOVER,
                             "/library/sections/watchlist/all",
                             MPX_ITEM_UNKNOWN, 0u, MPX_APP_GRID_PAGE, ld->rows,
                             MPX_APP_GRID_PAGE, &count, &total);
    for (size_t i = 0u; i < count; ++i)
      on = on || !strcmp(ld->rows[i].rating_key, id);
  }
  if (st == MPX_ERR_CANCELLED)
    return st;
  app->detail.watchlist_asked = true;
  if (st == MPX_OK) {
    app->detail.watchlist = on ? MPX_WATCHLIST_ON : MPX_WATCHLIST_OFF;
    mpx_known_put_item(app, NULL);
  }
  if (app->detail.watchlist_wanted && st == MPX_OK) {
    mpx_nav_request(app, MPX_REQUEST_WATCHLIST);
    app->request.on = !on;
  } else if (app->detail.watchlist_wanted) {
    say_failed(c, app, st, "Your Watchlist is unchanged.");
  }
  app->detail.watchlist_wanted = false;
  return MPX_OK; /* Without an answer the action is not offered. */
}

/* The first categories of a library on the search page. One that has none, or that
 * does not load, is left out: the page has others, and its own way to search. */
static MpxStatus load_browse(MpxLoader *ld, MpxPlexClient *c, MpxApp *app,
                             uint8_t at) {
  MpxBrowse *to = &app->browse[at];
  size_t count = 0u;
  const MpxStatus st = mpx_plex_load_browse(c, to->list.path, ld->rows, &count);
  if (st == MPX_ERR_UNAUTHORIZED || st == MPX_ERR_CANCELLED)
    return st;
  if (st == MPX_OK && count > 0u) {
    for (size_t i = 0u; i < count; ++i)
      mpx_list_put(&to->list, to->items, (uint32_t)i, &ld->rows[i]);
    to->list.total = (uint32_t)count;
    if (to->list.focus >= count)
      to->list.focus = (uint32_t)count - 1u;
    to->list.load = MPX_LOAD_READY;
    return MPX_OK;
  }
  if (st != MPX_OK && st != MPX_ERR_NOT_FOUND)
    app->browse_load = MPX_LOAD_FAILED; /* Asked again when the page next opens. */
  /* Focus goes to what takes its place, or to what is above. */
  const size_t row = mpx_search_row(app, at);
  --app->browse_count;
  memmove(to, to + 1, (app->browse_count - at) * sizeof(*to));
  if (app->row > row || (app->row == row && at == app->browse_count))
    --app->row;
  return MPX_OK;
}

/* ---- Requests ------------------------------------------------------------- */

static MpxStatus do_history(MpxPlexClient *c, MpxApp *app) {
  const MpxRequest *r = &app->request;
  MpxStatus st = r->history == MPX_HISTORY_WATCHED ? mpx_plex_scrobble(c, r->key)
                 : r->history == MPX_HISTORY_UNWATCHED
                     ? mpx_plex_unscrobble(c, r->key)
                     : mpx_plex_remove_from_continue_watching(c, r->key);
  if (st != MPX_OK) {
    say_failed(c, app, st, "That was not saved.");
    return st;
  }
  mpx_app_apply_history(app, r->key, r->history);
  if (app->panel_depth > 0u && app->panel[0].kind == MPX_PANEL_ITEM)
    app->panel_depth = 0u;
  return MPX_OK;
}

static MpxStatus do_playlist(MpxPlexClient *c, MpxApp *app) {
  const MpxRequest *r = &app->request;
  const MpxCatalogItem *item = &app->panel_item;
  char said[2 * MPX_APP_TITLE_MAX + 32], name[MPX_APP_NAME_MAX];
  MpxStatus st;
  if (r->kind == MPX_REQUEST_PLAYLIST_DELETE) {
    st = mpx_plex_delete_playlist(c, item->rating_key);
    if (st == MPX_OK) {
      mpx_app_drop_playlist(app, item->rating_key);
      app->panel_depth = 0u;
    } else {
      snprintf(said, sizeof(said), "%s was not deleted.",
               short_name(item->title).text);
      say_failed(c, app, st, said);
    }
    return st;
  }
  const bool fresh = r->kind == MPX_REQUEST_PLAYLIST_CREATE;
  mpx_copy_text(name, sizeof(name),
                fresh ? app->panel_name : app->people[r->index].name);
  st = mpx_plex_add_to_playlist(c, fresh ? NULL : app->people[r->index].key, name,
                                item->rating_key,
                                item->kind == MPX_MEDIA_MUSIC);
  if (st == MPX_OK) {
    if (fresh)
      app->tab_mask |= (uint8_t)(1u << MPX_TAB_PLAYLISTS);
    app->panel_depth = 0u;
    snprintf(said, sizeof(said), "Added %s to %s.", item->title, name);
    mpx_app_say(app, said);
  } else {
    snprintf(said, sizeof(said), fresh ? "%s was not created." : "%s is unchanged.",
             short_name(name).text);
    say_failed(c, app, st, said);
  }
  return st;
}

static MpxStatus do_pin(MpxPlexClient *c, MpxApp *app) {
  const MpxLibrary *lib = &app->libraries[app->request.index];
  MpxPlexPinnedSource source = {0};
  mpx_copy_text(source.machine_id, sizeof(source.machine_id), c->machine_id);
  mpx_copy_text(source.provider_id, sizeof(source.provider_id),
                "com.plexapp.plugins.library");
  mpx_copy_text(source.directory_id, sizeof(source.directory_id), lib->key);
  mpx_copy_text(source.title, sizeof(source.title), lib->title);
  mpx_copy_text(source.source_type, sizeof(source.source_type),
                lib->type == MPX_ITEM_SHOW ? "show" : "movie");
  MpxStatus st = mpx_plex_toggle_pinned_source(c, &source, app->request.on);
  if (st == MPX_OK)
    st = mpx_plex_load_libraries(c, app);
  if (st != MPX_OK) {
    say_failed(c, app, st, "Your pinned libraries are unchanged.");
    return st;
  }
  app->panel_depth = 0u;
  if (app->screen == MPX_SCREEN_LIBRARIES)
    (void)mpx_app_set_screen(app, MPX_SCREEN_LIBRARIES);
  return MPX_OK;
}

/* Plays a collection, a playlist, an album or an artist that is not open, or
 * whose page does not hold what it starts with. */
static MpxStatus do_play_list(MpxLoader *ld, MpxPlexClient *c, MpxApp *app) {
  MpxCatalogItem from = {.type = app->request.list};
  mpx_copy_text(from.rating_key, sizeof(from.rating_key), app->request.key);
  const MpxItemType assume = from.type == MPX_ITEM_ARTIST ||
                                     from.type == MPX_ITEM_ALBUM
                                 ? MPX_ITEM_TRACK
                                 : MPX_ITEM_MOVIE;
  char path[224];
  MpxPlayList list = {0};
  uint32_t total = 0u;
  size_t count = 0u;
  MpxStatus st = mpx_play_list_path(&from, path, sizeof(path))
                     ? MPX_OK
                     : MPX_ERR_NOT_FOUND;
  do
    st = st == MPX_OK ? mpx_plex_look_through(c, path, assume, &list, &total) : st;
  while (st == MPX_OK && list.next < total && list.next < MPX_APP_LIST_WALK &&
         !mpx_play_list_settled(&list));
  if (st == MPX_OK && list.first > 0u)
    st = mpx_plex_fetch_page(c, MPX_SOURCE_SERVER, path, assume, list.first - 1u,
                             1u, ld->rows, MPX_APP_GRID_PAGE, &count, &total);
  if (st != MPX_OK && st != MPX_ERR_NOT_FOUND) {
    say_failed(c, app, st, "Nothing was opened.");
    return st;
  }
  if (count == 0u) {
    mpx_app_say(app, "There is nothing here to play.");
    return MPX_OK;
  }
  app->request.kind = MPX_REQUEST_NONE;
  if (ld->rows[0].type == MPX_ITEM_TRACK)
    mpx_app_play_listed(app, path, total, list.first - 1u, &ld->rows[0]);
  else
    mpx_app_play(app, &ld->rows[0], UINT32_MAX);
  return MPX_OK;
}

static MpxStatus do_play(MpxPlexClient *c, MpxApp *app) {
  const bool room = app->request.in_room;
  const uint32_t season = app->request.after_season,
                 episode = app->request.after_episode;
  MpxCatalogItem next;
  MpxStatus st = mpx_plex_find_next(c, app->request.key, &next);
  /* Going on by itself, it never starts a show over. */
  if (season > 0u &&
      (st != MPX_OK || next.season < season ||
       (next.season == season && next.episode <= episode)))
    return st == MPX_ERR_UNAUTHORIZED ? st : MPX_OK;
  if (st != MPX_OK) {
    if (st == MPX_ERR_NOT_FOUND)
      mpx_app_say(app, "There is no episode here to play yet.");
    else
      say_failed(c, app, st, "Nothing was opened.");
    return st;
  }
  app->request.kind = MPX_REQUEST_NONE;
  if (room)
    mpx_app_open_room(app, &next, NULL);
  else if (season > 0u)
    mpx_app_play_on(app, &next);
  else
    mpx_app_play(app, &next, UINT32_MAX);
  return MPX_OK;
}

/* Whether a server's own reason is one for people, and not a path, an address, a
 * number of an error or something in JSON. */
static bool plain_words(const char *text) {
  return text[0] != '\0' && text[strcspn(text, "/\\{}[]<>=_:0123456789")] == '\0';
}

static MpxStatus do_tune(MpxPlexClient *c, MpxApp *app) {
  const uint16_t channel = (uint16_t)app->request.index;
  char stream[sizeof(app->stream_path)], reason[96], text[160 + 32];
  MpxStatus st = mpx_plex_tune(c, &app->guide, channel, stream, sizeof(stream),
                               reason, sizeof(reason));
  if (st == MPX_ERR_CANCELLED || st == MPX_ERR_UNAUTHORIZED)
    return st;
  const MpxChannel *on = &app->guide.channels[channel];
  if (st != MPX_OK) {
    const ShortName name = short_name(on->title);
    snprintf(text, sizeof(text), "%s could not be tuned.", name.text);
    if (st != MPX_ERR_NOT_FOUND) {
      say_failed(c, app, st, text);
      return MPX_OK;
    }
    if (plain_words(reason))
      snprintf(text, sizeof(text),
               "%s could not be tuned. Your Plex server said: %s", name.text,
               reason);
    else
      snprintf(text, sizeof(text),
               "%s could not be tuned. Every tuner may be in use. Try again soon.",
               name.text);
    mpx_app_say(app, text);
    return MPX_OK;
  }
  MpxCatalogItem item = {.type = MPX_ITEM_CHANNEL, .kind = MPX_MEDIA_LIVE_TV};
  const MpxGuideRow *row = mpx_guide_row(app, channel);
  const uint32_t now = mpx_app_unix_s(app);
  mpx_copy_text(item.title, sizeof(item.title), on->title);
  for (uint8_t i = 0u; row != NULL && i < row->count; ++i) {
    const MpxProgram *program = &row->programs[i];
    if (program->begins_s > now || program->ends_s <= now)
      continue;
    mpx_copy_text(item.title, sizeof(item.title), program->title);
    memcpy(item.art, program->art, sizeof(item.art));
  }
  mpx_copy_text(item.rating_key, sizeof(item.rating_key), "live");
  mpx_join_text(item.subtitle, sizeof(item.subtitle), on->number);
  mpx_join_text(item.subtitle, sizeof(item.subtitle), on->title);
  app->request.kind = MPX_REQUEST_NONE;
  mpx_app_play(app, &item, 0u);
  mpx_copy_text(app->stream_path, sizeof(app->stream_path), stream);
  app->live_channel = (uint16_t)(channel + 1u);
  return MPX_OK;
}

static void take_room(const MpxPlexClient *c, MpxApp *app, bool created) {
  const uint64_t host = mpx_plex_room_host(&app->room);
  app->room_host = created || (host != 0u && host == c->account_id);
  mpx_plex_apply_room_users(&app->room, app, c->client_id, c->account_id);
  mpx_copy_text(app->room_code, sizeof(app->room_code), app->room.code);
}

/* ---- The next episode of a room ------------------------------------------- */

/* The first row of a listing after a number, by the rows' own numbers. */
static MpxStatus first_after(MpxLoader *ld, MpxPlexClient *c, const char *key,
                             MpxItemType type, uint32_t after,
                             MpxCatalogItem *out) {
  char path[64];
  uint32_t start = 0u, total = 0u;
  MpxStatus st;
  out->type = MPX_ITEM_UNKNOWN;
  snprintf(path, sizeof(path), "/library/metadata/%s/children", key);
  do {
    size_t count = 0u;
    uint32_t size = MPX_APP_GRID_PAGE;
    st = MPX_ERR_BUFFER_TOO_SMALL;
    for (; size > 0u && st == MPX_ERR_BUFFER_TOO_SMALL; size /= 2u)
      st = mpx_plex_fetch_page(c, MPX_SOURCE_SERVER, path, type, start, size,
                               ld->rows, MPX_APP_GRID_PAGE, &count, &total);
    for (size_t i = 0u; st == MPX_OK && i < count; ++i) {
      const MpxCatalogItem *row = &ld->rows[i];
      const bool season = type == MPX_ITEM_SEASON;
      const uint32_t at = season ? row->season : row->episode;
      if (row->type == type && at > after &&
          (out->type == MPX_ITEM_UNKNOWN ||
           at < (season ? out->season : out->episode)))
        *out = *row;
    }
    start += (uint32_t)count;
    if (count == 0u)
      break;
  } while (st == MPX_OK && start < total);
  return st == MPX_OK && out->type == MPX_ITEM_UNKNOWN ? MPX_ERR_NOT_FOUND : st;
}

/* The next in its season, else the first of the next season: what every app in
 * the room goes on with. */
static MpxStatus find_following(MpxLoader *ld, MpxPlexClient *c, MpxApp *app) {
  const MpxCatalogItem *at = &app->playing;
  if (at->parent_key[0] == '\0' || at->episode == 0u)
    return MPX_ERR_NOT_FOUND;
  MpxCatalogItem found;
  MpxStatus st = first_after(ld, c, at->parent_key, MPX_ITEM_EPISODE,
                             at->episode, &found);
  if (st == MPX_ERR_NOT_FOUND && at->show_key[0] != '\0') {
    st = first_after(ld, c, at->show_key, MPX_ITEM_SEASON, at->season, &found);
    if (st == MPX_OK) {
      const MpxCatalogItem season = found;
      st = first_after(ld, c, season.rating_key, MPX_ITEM_EPISODE, 0u, &found);
    }
  }
  if (st == MPX_OK)
    app->next.item = found;
  return st;
}

/* Everybody here but this viewer. */
static size_t members(MpxLoader *ld, MpxPlexClient *c, const MpxApp *app,
                      uint64_t *ids, size_t cap) {
  size_t count = 0u, n = 0u;
  /* Friends may have been invited since, and others have left it. */
  if (mpx_plex_room_members(c, ld->together_url, app->room.code, ids, cap,
                            &count) != MPX_OK)
    for (count = 0u; count < app->room.user_count && count < cap; ++count)
      ids[count] = app->room.users[count].plex_user_id;
  for (size_t i = 0u; i < count; ++i)
    if (ids[i] != c->account_id && ids[i] != 0u)
      ids[n++] = ids[i];
  return n;
}

static bool has_user(const MpxPlexRoom *room, uint64_t id) {
  for (size_t i = 0u; i < room->user_count; ++i)
    if (room->users[i].plex_user_id == id)
      return true;
  return room->user_count == MPX_APP_ROOM_USERS; /* It lists no more here. */
}

static MpxStatus make_next(MpxLoader *ld, MpxPlexClient *c, MpxApp *app,
                           const char *source, bool for_friends) {
  MpxGoingOn *next = &app->next;
  uint64_t ids[MPX_PLEX_MAX_INVITED], asked[MPX_PLEX_MAX_INVITED];
  const size_t count = members(ld, c, app, ids, MPX_PLEX_MAX_INVITED);
  size_t n = 0u;
  MpxStatus st = MPX_OK;
  if (for_friends)
    st = mpx_plex_load_friends(c, app->people, MPX_APP_PEOPLE,
                               &app->people_count);
  for (size_t i = 0u; i < count; ++i) {
    bool allowed = !for_friends;
    for (size_t p = 0u; !allowed && p < app->people_count; ++p)
      allowed = app->people[p].id == ids[i];
    if (allowed)
      asked[n++] = ids[i];
  }
  if (st == MPX_OK) {
    c->last_status = 0u;
    st = mpx_plex_create_room_with(c, ld->together_url, next->item.title, source,
                                   asked, n, &next->room);
  }
  if (st != MPX_OK)
    return st;
  next->left_out[0] = '\0';
  for (size_t i = 0u; i < count; ++i)
    for (size_t s = 0u; !has_user(&next->room, ids[i]) && s < app->seat_count; ++s)
      if (app->seats[s].participant.plex_user_id == ids[i])
        mpx_join_text(next->left_out, sizeof(next->left_out),
                      app->seats[s].display_name);
  return MPX_OK;
}

static void next_failed(MpxPlexClient *c, MpxApp *app, MpxStatus st) {
  mpx_app_stay(app);
  say_failed(c, app, st,
             "The next episode did not open for the room. You are still in this "
             "one.");
}

/* One request towards the room of the next episode. */
static MpxStatus open_next(MpxLoader *ld, MpxPlexClient *c, MpxApp *app,
                           MpxNextStep step) {
  MpxGoingOn *next = &app->next;
  char source[sizeof(app->room.source_uri)];
  MpxStatus st = mpx_plex_build_source_uri(c->machine_id, next->item.rating_key,
                                           source, sizeof(source));
  if (st != MPX_OK) {
    next_failed(c, app, st);
    return st;
  }
  if (step == MPX_NEXT_LOOK) {
    const MpxPlexNextRoom *seen = &ld->seen;
    st = mpx_plex_find_next_room(c, ld->together_url, &app->room, source,
                                 &ld->seen);
    if (st == MPX_ERR_CANCELLED || st == MPX_ERR_UNAUTHORIZED)
      return st;
    if (st == MPX_OK && seen->found && strcmp(next->room.code, seen->room.code)) {
      next->room = seen->room;
      next->left_out[0] = '\0';
    }
    for (size_t i = 0u; st == MPX_OK && i < seen->twin_count; ++i)
      memcpy(next->twins[i], seen->twins[i], sizeof(next->twins[i]));
    next->twin_count = st == MPX_OK ? (uint8_t)seen->twin_count : 0u;
    if (!mpx_next_looked(&next->open, st == MPX_OK, st == MPX_OK && seen->found,
                         app->now_ms))
      next_failed(c, app, st);
    return st;
  }
  st = make_next(ld, c, app, source, step == MPX_NEXT_MAKE_FOR_FRIENDS);
  if (st == MPX_OK)
    mpx_next_made(&next->open, app->now_ms);
  else if (st == MPX_ERR_CANCELLED)
    mpx_next_lost(&next->open, app->now_ms);
  else if (step == MPX_NEXT_MAKE && c->last_status >= 400u &&
           c->last_status < 500u && c->last_status != 401u &&
           c->last_status != 429u)
    mpx_next_refused(&next->open, app->now_ms);
  else if (st != MPX_ERR_UNAUTHORIZED)
    next_failed(c, app, st);
  return st;
}

/* Whether the others have gone on without this seat. */
static MpxStatus look_after_others(MpxLoader *ld, MpxPlexClient *c,
                                   MpxApp *app) {
  char source[sizeof(app->room.source_uri)];
  MpxStatus st =
      mpx_plex_build_source_uri(c->machine_id, app->next.item.rating_key, source,
                                sizeof(source));
  if (st == MPX_OK)
    st = mpx_plex_find_next_room(c, ld->together_url, &app->room, source,
                                 &ld->seen);
  if (st != MPX_OK)
    return st;
  app->next.gone = ld->seen.found && app->screen == MPX_SCREEN_ROOM;
  if (ld->seen.found && mpx_app_is_offered_next(app))
    mpx_app_go_on(app, false);
  return MPX_OK;
}

/* A room on its way to its next episode, one request a time. */
static bool next_step(MpxLoader *ld, MpxPlexClient *c, MpxApp *app,
                      MpxStatus *st) {
  MpxGoingOn *next = &app->next;
  if (!app->in_room || app->room.code[0] == '\0')
    return false;
  char code[MPX_APP_ROOM_CODE_MAX];
  if (next->twin_count > 0u) {
    if (c != NULL) {
      /* Plex ends a room nobody is in any more. Until then it only stays in a
       * list. */
      memcpy(code, next->twins[--next->twin_count], sizeof(code));
      *st = mpx_plex_leave_room(c, ld->together_url, code);
      *st = *st == MPX_ERR_UNAUTHORIZED ? *st : MPX_OK;
    }
    return true;
  }
  if (next->behind[0] != '\0' && next->linked) {
    /* Everybody takes only themselves out of the room they come from. */
    if (c != NULL) {
      memcpy(code, next->behind, sizeof(code));
      *st = mpx_plex_leave_room(c, ld->together_url, code);
      if (*st != MPX_ERR_CANCELLED)
        next->behind[0] = '\0';
      if (*st != MPX_OK)
        say_failed(c, app, *st, "The room of the last episode is still in your "
                                "list.");
      *st = *st == MPX_ERR_UNAUTHORIZED ? *st : MPX_OK;
    }
    return true;
  }
  if (next->load == MPX_LOAD_WANTED) {
    if (app->now_ms < ld->retry_ms || !app->room_linked)
      return false;
    if (c != NULL) {
      *st = find_following(ld, c, app);
      next->load = *st == MPX_OK              ? MPX_LOAD_READY
                   : *st == MPX_ERR_NOT_FOUND ? MPX_LOAD_IDLE
                                              : next->load;
      *st = *st == MPX_ERR_NOT_FOUND ? MPX_OK : failed(ld, c, app, *st);
    }
    return true;
  }
  if (next->load != MPX_LOAD_READY)
    return false;
  if (next->opening) {
    if (!next->begun) {
      if (c == NULL)
        return true;
      MpxNextSeats seats;
      mpx_plex_ws_seats(c, &app->room, &seats);
      mpx_next_open(&next->open, &seats, next->asked, app->now_ms);
      mpx_next_arrive(&next->arrival, &seats);
      next->room.code[0] = next->left_out[0] = '\0';
      next->begun = true;
    }
    const MpxNextStep step = mpx_next_step(&next->open, app->now_ms);
    if (step == MPX_NEXT_WAIT)
      return false;
    if (c != NULL && step == MPX_NEXT_DONE) {
      char said[sizeof(app->message)], left_out[sizeof(next->left_out)];
      memcpy(left_out, next->left_out, sizeof(left_out));
      mpx_app_enter_next(app, &next->room);
      const uint64_t host = mpx_plex_room_host(&app->room);
      app->room_host = host != 0u && host == c->account_id;
      mpx_plex_apply_room_users(&app->room, app, c->client_id, c->account_id);
      if (left_out[0] != '\0') {
        snprintf(said, sizeof(said),
                 "%s could not be invited to this episode, because Plex did not "
                 "let you.",
                 left_out);
        mpx_app_say(app, said);
      }
    } else if (c != NULL) {
      *st = open_next(ld, c, app, step);
      *st = *st == MPX_ERR_UNAUTHORIZED ? *st : MPX_OK;
    }
    return true;
  }
  const bool lobby = app->screen == MPX_SCREEN_ROOM;
  if (!next->look || !app->room_linked)
    return false;
  if (!lobby && !mpx_app_is_offered_next(app))
    return false; /* At the end of the episode it goes on in any case. */
  if (c != NULL) {
    next->look = false;
    *st = look_after_others(ld, c, app);
    *st = *st == MPX_ERR_UNAUTHORIZED ? *st : MPX_OK;
  }
  return true;
}

static MpxStatus do_room(MpxLoader *ld, MpxPlexClient *c, MpxApp *app) {
  char source[sizeof(app->room.source_uri)];
  bool created = false;
  /* Coming back to a room after a dropped link. */
  const bool rejoins = app->room.code[0] != '\0';
  MpxStatus st = mpx_plex_build_source_uri(
      c->machine_id, app->playing.rating_key, source, sizeof(source));
  /* Without the account in this console's name, Plex's apps would not show it. */
  if (st == MPX_OK)
    (void)mpx_plex_know_account(c);
  if (st == MPX_OK && rejoins) {
    char code[MPX_APP_ROOM_CODE_MAX];
    memcpy(code, app->room.code, sizeof(code));
    st = mpx_plex_load_room(c, ld->together_url, code, &app->room);
    if (c->last_status == 403u || c->last_status == 404u)
      st = MPX_ERR_NOT_FOUND;
  }
  if ((st == MPX_OK && !rejoins) || (st == MPX_ERR_NOT_FOUND && rejoins)) {
    st = mpx_plex_discover_room_for_media(c, ld->together_url, source,
                                          &app->room);
    if (st == MPX_ERR_NOT_FOUND) {
      const bool episode = app->playing.show_title[0] != '\0';
      created = true;
      st = mpx_plex_create_room_for_media(
          c, ld->together_url,
          episode ? app->playing.show_title : app->playing.title, source,
          &app->room);
    }
  }
  if (st == MPX_OK) {
    /* The room may name it in a shorter form; everyone announces this one. */
    memcpy(app->room.source_uri, source, sizeof(source));
    take_room(c, app, created);
  } else if (st != MPX_ERR_CANCELLED && !rejoins) {
    app->request.kind = MPX_REQUEST_NONE;
    mpx_app_leave_room(app);
    say_failed(c, app, st, "The room could not be opened.");
  }
  return st;
}

static MpxStatus do_room_item(MpxPlexClient *c, MpxApp *app) {
  MpxCatalogItem item = {0};
  MpxStatus st = mpx_plex_load_detail(c, app->playing.rating_key, &item, NULL,
                                      NULL, NULL);
  if (st == MPX_OK && item.rating_key[0] != '\0') {
    (void)mpx_plex_know_account(c);
    app->playing = item;
    app->player_kind = item.kind;
    app->player_dur_ms = item.duration_ms;
    take_room(c, app, false);
  } else if (st != MPX_ERR_CANCELLED) {
    app->request.kind = MPX_REQUEST_NONE;
    mpx_app_leave_room(app);
    if (unreachable(st))
      say_failed(c, app, st, "The room could not be opened.");
    else
      mpx_app_say(app, "This server does not have what that room is watching. "
                       "Ask the host to share theirs, then join again.");
  }
  return st;
}

static MpxStatus do_stream(MpxPlexClient *c, MpxApp *app) {
  const uint32_t index = app->request.index;
  const bool subtitles = app->request.on;
  const MpxDetail *detail = &app->detail;
  const MpxStream *track =
      index < detail->stream_count ? &detail->streams[index] : NULL;
  MpxStatus st = mpx_plex_choose_track(c, app, subtitles, track);
  if (st != MPX_OK) {
    say_failed(c, app, st, "The current track keeps playing.");
    return st;
  }
  mpx_settings_picked(app);
  app->player_reopen = true;
  return MPX_OK;
}

/* Finds a server for the account token now in use, and starts over there. */
static MpxStatus rediscover(MpxLoader *ld, MpxPlexClient *c, MpxApp *app,
                            const char *machine, MpxLoaderEvent *event) {
  mpx_copy_text(c->wanted_machine, sizeof(c->wanted_machine), machine);
  MpxStatus st = mpx_plex_discover_server(c);
  c->wanted_machine[0] = '\0';
  if (st != MPX_OK)
    return st;
  char together[sizeof(ld->together_url)];
  memcpy(together, ld->together_url, sizeof(together));
  mpx_loader_reset(ld, app, together);
  mpx_app_art_reset(app);
  if (app->music_on)
    mpx_app_stop_player(app); /* It came from the other server. */
  (void)mpx_app_set_screen(app, MPX_SCREEN_HOME);
  *event = MPX_LOADER_TOKEN;
  return MPX_OK;
}

static MpxStatus do_switch(MpxLoader *ld, MpxPlexClient *c, MpxApp *app,
                           MpxLoaderEvent *event) {
  const MpxPerson person = app->people[app->request.index];
  char here[sizeof(c->machine_id)];
  memcpy(here, c->machine_id, sizeof(here));
  if (app->request.kind == MPX_REQUEST_SWITCH_SERVER) {
    MpxStatus st = rediscover(ld, c, app, person.key, event);
    const bool waits = app->reach.waiting;
    if (st == MPX_ERR_NOT_FOUND)
      mpx_app_say(app, waits ? "That server does not answer either. Check that it "
                               "is on, then try again."
                             : "That server does not answer. You are still on the "
                               "one you were using. Check that it is on, then try "
                               "again.");
    else if (st != MPX_OK)
      say_failed(c, app, st, waits ? "Your servers could not be looked up."
                                   : "You are still on the server you were using.");
    return st;
  }
  char token[sizeof(c->token)], account[sizeof(c->account_token)];
  char name[sizeof(c->account_name)];
  const uint64_t id = c->account_id;
  memcpy(token, c->token, sizeof(token));
  memcpy(account, c->account_token, sizeof(account));
  memcpy(name, c->account_name, sizeof(name));
  MpxStatus st = mpx_plex_switch_profile(c, person.key, app->request.pin);
  if (st != MPX_OK) {
    const bool wrong = c->last_status == 401 || c->last_status == 403;
    app->panel_pin[0] = '\0';
    if (wrong && app->request.pin[0] != '\0')
      mpx_app_say(app, "That PIN is not right. Try again.");
    else if (wrong)
      mpx_app_say(app, "Plex refuses that profile right now. You are still signed "
                       "in as before.");
    else
      say_failed(c, app, st, "You are still signed in as before.");
    /* A refused PIN is not a refused sign-in. */
    return st == MPX_ERR_UNAUTHORIZED ? MPX_OK : st;
  }
  /* The same server if this profile may use it, else its own. */
  st = rediscover(ld, c, app, here, event);
  if (st == MPX_ERR_NOT_FOUND)
    st = rediscover(ld, c, app, "", event);
  if (st != MPX_OK) {
    /* Everything on screen is still the old profile's, so its sign-in stays. */
    memcpy(c->token, token, sizeof(token));
    memcpy(c->account_token, account, sizeof(account));
    memcpy(c->account_name, name, sizeof(name));
    c->account_id = id;
    app->panel_pin[0] = '\0';
    if (st == MPX_ERR_NOT_FOUND && c->no_servers)
      mpx_app_say(app, "That profile has no server. You are still signed in as "
                       "before.");
    else if (st == MPX_ERR_NOT_FOUND)
      mpx_app_say(app, "None of that profile's servers answers. You are still "
                       "signed in as before.");
    else if (st == MPX_ERR_UNAUTHORIZED)
      mpx_app_say(app, "Plex refuses that profile right now. You are still signed "
                       "in as before.");
    else
      say_failed(c, app, st, "You are still signed in as before.");
  }
  return MPX_OK;
}

static MpxStatus run_request(MpxLoader *ld, MpxPlexClient *c, MpxApp *app,
                             MpxLoaderEvent *event) {
  const MpxRequestKind kind = app->request.kind;
  MpxStatus st = MPX_OK;
  switch (kind) {
  case MPX_REQUEST_HISTORY:
    st = do_history(c, app);
    break;
  case MPX_REQUEST_WATCHLIST: {
    const char *id = mpx_plex_discover_id(app->detail.guid);
    st = mpx_plex_set_watchlisted(c, id, app->request.on);
    if (st == MPX_OK) {
      app->detail.watchlist =
          app->request.on ? MPX_WATCHLIST_ON : MPX_WATCHLIST_OFF;
      mpx_known_put_item(app, NULL);
      /* Its own page may be the one Back leads to. */
      if (app->grid.list.source == MPX_SOURCE_DISCOVER) {
        app->grid.list.again = MPX_AGAIN_SAME;
        app->grid.list.again_at = UINT32_MAX;
      }
    } else
      say_failed(c, app, st, "Your Watchlist is unchanged.");
    break;
  }
  case MPX_REQUEST_PIN_LIBRARY:
    st = do_pin(c, app);
    break;
  case MPX_REQUEST_PLAY:
    st = app->request.list != MPX_ITEM_UNKNOWN ? do_play_list(ld, c, app)
                                               : do_play(c, app);
    break;
  case MPX_REQUEST_TUNE:
    st = do_tune(c, app);
    break;
  case MPX_REQUEST_OPEN_WATCHLISTED: {
    const MpxCatalogItem *entry = mpx_app_focused_item(app);
    MpxCatalogItem found;
    st = entry != NULL ? mpx_plex_find_watchlisted(c, entry, &found)
                       : MPX_ERR_INVALID_ARG;
    if (st == MPX_OK) {
      app->request.kind = MPX_REQUEST_NONE;
      mpx_app_open_found(app, &found);
    } else if (st == MPX_ERR_NOT_FOUND) {
      mpx_app_say(app, "That title is not on this server. It stays on your "
                       "Watchlist.");
    } else {
      say_failed(c, app, st, "Nothing was opened.");
    }
    break;
  }
  case MPX_REQUEST_ROOM:
    st = do_room(ld, c, app);
    break;
  case MPX_REQUEST_ROOM_ITEM:
    st = do_room_item(c, app);
    break;
  case MPX_REQUEST_LEAVE_ROOM:
    st = mpx_plex_leave_room(c, ld->together_url, app->request.key);
    if (st != MPX_OK) {
      say_failed(c, app, st, "You are still in the room.");
      break;
    }
    app->panel_depth = 0u;
    app->home_refresh_ms = 0u;
    mpx_app_say(app, "You left the room.");
    break;
  case MPX_REQUEST_STREAM:
    st = do_stream(c, app);
    break;
  case MPX_REQUEST_VALUES: {
    size_t count = 0u;
    st = mpx_plex_load_values(c, &app->filters[app->panel_filter],
                              app->request.index, app->values, MPX_APP_VALUES,
                              &count, &app->value_total);
    app->value_first = app->request.index;
    app->value_count = (uint32_t)count;
    break;
  }
  case MPX_REQUEST_PLAYLISTS:
    st = mpx_plex_load_playlists(c, app->panel_item.kind == MPX_MEDIA_MUSIC,
                                 app->people, MPX_APP_PEOPLE,
                                 &app->people_count);
    break;
  case MPX_REQUEST_PLAYLIST_ADD:
  case MPX_REQUEST_PLAYLIST_CREATE:
  case MPX_REQUEST_PLAYLIST_DELETE:
    st = do_playlist(c, app);
    break;
  case MPX_REQUEST_INFO:
    st = mpx_plex_load_info(c, app->request.key, app->info, MPX_APP_INFO_ROWS,
                            &app->info_count);
    break;
  case MPX_REQUEST_PROFILES:
    /* After a start without the server nobody has asked yet whose mark to show. */
    st = mpx_plex_know_account(c);
    if (!unreachable(st) && st != MPX_ERR_CANCELLED)
      st = mpx_plex_load_profiles(c, app->people, MPX_APP_PEOPLE,
                                  &app->people_count);
    break;
  case MPX_REQUEST_SERVERS:
    st = mpx_plex_load_servers(c, app->people, MPX_APP_PEOPLE,
                               &app->people_count);
    break;
  case MPX_REQUEST_FRIENDS:
    st = mpx_plex_load_friends(c, app->people, MPX_APP_PEOPLE,
                               &app->people_count);
    for (size_t i = 0u; i < app->people_count; ++i)
      for (size_t u = 0u; u < app->room.user_count; ++u)
        if (app->people[i].id == app->room.users[u].plex_user_id)
          app->people[i].chosen = true;
    break;
  case MPX_REQUEST_INVITE: {
    MpxPerson *friend_ = &app->people[app->request.index];
    st = mpx_plex_invite(c, ld->together_url, app->room.code, friend_->id);
    if (st == MPX_OK)
      friend_->chosen = true;
    else
      say_failed(c, app, st, "That invitation was not sent.");
    break;
  }
  case MPX_REQUEST_SWITCH_PROFILE:
  case MPX_REQUEST_SWITCH_SERVER:
    st = do_switch(ld, c, app, event);
    break;
  case MPX_REQUEST_SIGN_OUT:
    (void)mpx_plex_clear_token(c);
    *event = MPX_LOADER_SIGNED_OUT;
    break;
  case MPX_REQUEST_NONE:
    break;
  }
  if ((kind == MPX_REQUEST_PROFILES || kind == MPX_REQUEST_SERVERS ||
       kind == MPX_REQUEST_FRIENDS || kind == MPX_REQUEST_INFO ||
       kind == MPX_REQUEST_PLAYLISTS || kind == MPX_REQUEST_VALUES) &&
      st != MPX_OK && st != MPX_ERR_CANCELLED) {
    static const char what[] = "This list could not be loaded.";
    mpx_plex_explain(c, st, what, MPX_VIEWER_TRIES, app->panel_failed,
                     sizeof(app->panel_failed));
    /* Said in its place, or beside what it has. */
    if (kind == MPX_REQUEST_VALUES
            ? app->value_count > 0u
            : mpx_app_panel_labels(app, NULL, 0u) > 0u)
      say_failed(c, app, st, what);
  }
  /* Whatever happened has been shown. The next one is the viewer's to ask. */
  if (app->request.kind == kind)
    app->request.kind = MPX_REQUEST_NONE;
  return st == MPX_ERR_UNAUTHORIZED ? st : MPX_OK;
}

/* ---- Steps ---------------------------------------------------------------- */

/* One more answer of a list that is longer than the page keeps. */
static MpxStatus walk_list(MpxLoader *ld, MpxPlexClient *c, MpxApp *app) {
  const MpxList *list = &app->grid.list;
  if (ld->walk_turn != app->play_list.turn) {
    ld->walk_turn = app->play_list.turn;
    ld->walk = (MpxPlayList){0};
  }
  uint32_t total = 0u;
  const MpxStatus st =
      mpx_plex_look_through(c, list->path, list->assume, &ld->walk, &total);
  if (st == MPX_OK &&
      (ld->walk.next >= total || ld->walk.next >= MPX_APP_LIST_WALK))
    mpx_play_list_put(app, &ld->walk);
  return st;
}

/* What the page needs next. Runs it when c is set; otherwise only says
 * whether there is anything. */
static bool page_step(MpxLoader *ld, MpxPlexClient *c, MpxApp *app,
                      MpxStatus *st) {
  uint32_t start = 0u;
  switch (app->screen) {
  case MPX_SCREEN_HOME:
    /* The focused shelf first, then the one under it. */
    for (size_t i = app->home_row;
         i < mpx_app_home_rows(app) && i < app->home_row + 2u; ++i)
      if (wants_rows(app, &app->home[i], &start)) {
        MpxShelf *shelf = &app->home[i];
        if (c != NULL)
          *st = load_rows(ld, c, app, &shelf->list, shelf->items, start);
        return true;
      }
    return false;
  case MPX_SCREEN_LIBRARY:
    if (app->tab == MPX_TAB_RECOMMENDED) {
      if (app->shelves_load == MPX_LOAD_WANTED) {
        if (c != NULL)
          *st = failed(ld, c, app, load_recommended(c, app));
        return true;
      }
      /* The focused shelf first, then the one under it. */
      size_t row = app->row > 0u ? app->row - 1u : 0u;
      for (size_t i = row; i < app->shelf_count && i < row + 2u; ++i)
        if (wants_rows(app, &app->shelves[i], &start)) {
          MpxShelf *shelf = &app->shelves[i];
          if (c != NULL)
            *st = load_rows(ld, c, app, &shelf->list, shelf->items, start);
          return true;
        }
    } else if (wants_grid(app, &start)) {
      if (c != NULL)
        *st = load_rows(ld, c, app, &app->grid.list, app->grid.items, start);
      return true;
    }
    if (app->tabs_load == MPX_LOAD_WANTED) {
      if (c != NULL)
        *st = failed(ld, c, app, load_tabs(c, app));
      return true;
    }
    if (app->filters_load == MPX_LOAD_WANTED) {
      if (c != NULL)
        *st = failed(ld, c, app, load_filters(c, app));
      return true;
    }
    if (app->letters_load == MPX_LOAD_WANTED) {
      const MpxLibrary *lib = &app->libraries[app->library];
      if (c != NULL) {
        MpxLetter letters[MPX_APP_LETTERS];
        size_t letter_count = 0u;
        *st = mpx_plex_load_letters(c, lib->key, lib->type, letters,
                                    MPX_APP_LETTERS, &letter_count);
        if (*st != MPX_ERR_CANCELLED)
          app->letters_load = *st == MPX_OK ? MPX_LOAD_READY : MPX_LOAD_FAILED;
        if (*st == MPX_OK) {
          memcpy(app->letters, letters, sizeof(letters));
          app->letter_count = letter_count;
          MpxKnownLibrary *known = mpx_known_library(app);
          memcpy(known->letters, app->letters, sizeof(known->letters));
          known->letter_count = app->letter_count;
        }
        *st = *st == MPX_ERR_UNAUTHORIZED ? *st : MPX_OK;
      }
      return true;
    }
    return false;
  case MPX_SCREEN_ALBUM:
  case MPX_SCREEN_LIST:
  case MPX_SCREEN_PHOTO:
    if (wants_grid(app, &start)) {
      if (c != NULL)
        *st = load_rows(ld, c, app, &app->grid.list, app->grid.items, start);
      return true;
    }
    if (mpx_play_list_wants(app)) {
      if (c != NULL)
        *st = failed(ld, c, app, walk_list(ld, c, app));
      return true;
    }
    if (app->screen != MPX_SCREEN_ALBUM || app->detail.load != MPX_LOAD_WANTED)
      return false;
    /* A tile, or a song's own options, say less about the album. */
    if (c != NULL)
      *st = failed(ld, c, app, load_item(c, app));
    return true;
  case MPX_SCREEN_DETAIL:
    if (app->detail.load == MPX_LOAD_WANTED) {
      if (c != NULL)
        *st = failed(ld, c, app, load_item(c, app));
      return true;
    }
    break;
  case MPX_SCREEN_SEARCH:
    for (uint8_t i = 0u; i < app->browse_count && mpx_app_query_len(app) == 0u; ++i)
      if (app->browse[i].list.load == MPX_LOAD_WANTED) {
        if (c != NULL)
          *st = load_browse(ld, c, app, i);
        return true;
      }
    /* Still typing: the pause after the last letter asks. */
    if (app->shelves_load != MPX_LOAD_WANTED || app->search_due_ms != 0u)
      return false;
    if (c != NULL) {
      *st = mpx_plex_search(c, app);
      if (*st == MPX_OK) {
        app->shelves_load = MPX_LOAD_READY;
        /* Back from a result, to the one it was opened from. */
        if (app->row > 0u && app->restore_col > 0u) {
          MpxList *list = &app->shelves[app->row - 1u].list;
          if (app->restore_col < list->total)
            list->focus = app->restore_col;
          app->restore_col = 0u;
        }
      } else if (*st != MPX_ERR_CANCELLED) {
        /* What is listed answers an earlier query. */
        app->shelf_count = 0u;
        app->row = 0u;
      }
      *st = failed(ld, c, app, *st);
    }
    return true;
  case MPX_SCREEN_GUIDE: {
    MpxGuide *guide = &app->guide;
    if (guide->load == MPX_LOAD_WANTED) {
      if (c != NULL) {
        *st = load_channels(ld, c, app);
        *st = unreachable(*st) || *st == MPX_ERR_UNAUTHORIZED
                  ? failed(ld, c, app, *st)
                  : MPX_OK;
      }
      return true;
    }
    if (guide->load != MPX_LOAD_READY || guide->window_s == 0u)
      return false;
    /* Outward from the focused channel. */
    for (int i = 0; i < MPX_APP_GUIDE_SHOWN; ++i) {
      int at = (int)guide->focus + i - (i > 0 ? 1 : 0);
      if (i == 1)
        at = (int)guide->focus - 1;
      if (at < 0 || at >= (int)guide->channel_count)
        continue;
      const MpxGuideRow *loaded = mpx_guide_row(app, (uint16_t)at);
      if (loaded != NULL &&
          (loaded->retry_ms == 0u || app->now_ms < loaded->retry_ms))
        continue;
      if (c != NULL) {
        MpxGuideRow *row = &guide->rows[(size_t)at % MPX_APP_GUIDE_ROWS];
        *st = mpx_plex_load_programs(c, guide, (uint16_t)at, row);
        /* Later than the others, so that one bad channel does not hold them
         * up. */
        if (*st == MPX_ERR_CANCELLED)
          row->channel = 0u;
        else if (*st != MPX_OK)
          row->retry_ms = app->now_ms + GUIDE_RETRY_MS;
        *st = unreachable(*st) || *st == MPX_ERR_UNAUTHORIZED
                  ? failed(ld, c, app, *st)
                  : MPX_OK;
      }
      return true;
    }
    return false;
  }
  case MPX_SCREEN_PLAYER:
    if (!wants_rows(app, &app->episodes, &start))
      return false;
    if (c != NULL)
      *st = load_rows(ld, c, app, &app->episodes.list, app->episodes.items,
                      start);
    return true;
  default:
    return false;
  }
  return false;
}

/* The song that plays, if it is not there yet, and those around it. */
static bool songs_step(MpxLoader *ld, MpxPlexClient *c, MpxApp *app,
                       MpxStatus *st) {
  MpxList *list = &app->songs.list;
  uint32_t from, count;
  if (!app->music_on || list->source == MPX_SOURCE_NONE ||
      app->now_ms < list->retry_ms)
    return false;
  mpx_app_song_window(app, &from, &count);
  if (list->load == MPX_LOAD_READY)
    from = mpx_list_missing(list, app->songs.items, from, count);
  if (list->load == MPX_LOAD_READY && from >= list->total)
    return false;
  if (c != NULL)
    *st = load_rows(ld, c, app, list, app->songs.items, from);
  return true;
}

/* The shelves of an item or season page, after what is above them. */
static bool shelves_step(MpxLoader *ld, MpxPlexClient *c, MpxApp *app,
                         MpxStatus *st) {
  if (app->screen != MPX_SCREEN_DETAIL && app->screen != MPX_SCREEN_SEASON)
    return false;
  for (size_t i = 0u; i < app->shelf_count; ++i) {
    uint32_t start;
    MpxShelf *shelf = &app->shelves[i];
    if (!wants_rows(app, shelf, &start))
      continue;
    if (c != NULL) {
      *st = load_rows(ld, c, app, &shelf->list, shelf->items, start);
      /* Nothing related: the row goes, and focus with it to the one above. */
      if (*st == MPX_OK && shelf->list.source == MPX_SOURCE_FIRST_HUB &&
          shelf->list.total == 0u) {
        --app->shelf_count;
        if (app->row > app->shelf_count)
          app->row = (uint8_t)app->shelf_count;
      }
      if (*st == MPX_OK && app->screen == MPX_SCREEN_DETAIL &&
          app->item.type == MPX_ITEM_PERSON &&
          shelf->list.load == MPX_LOAD_READY && shelf->list.total == 0u)
        mpx_nav_drop_person_shelf(app, i);
    }
    return true;
  }
  if (app->screen == MPX_SCREEN_DETAIL && app->detail.load == MPX_LOAD_READY &&
      !app->detail.watchlist_asked) {
    if (c != NULL)
      *st = load_watchlisted(ld, c, app);
    return true;
  }
  return false;
}

/* A page that opened with what it had last time is brought up to date. */
static bool again_step(MpxLoader *ld, MpxPlexClient *c, MpxApp *app,
                       MpxStatus *st) {
  const bool library = app->screen == MPX_SCREEN_LIBRARY;
  const bool shelves = app->screen == MPX_SCREEN_DETAIL ||
                       app->screen == MPX_SCREEN_SEASON ||
                       (library && app->tab == MPX_TAB_RECOMMENDED);
  uint32_t from, count;
  if (app->screen == MPX_SCREEN_DETAIL && app->detail.again) {
    if (c != NULL)
      *st = failed(ld, c, app, load_item(c, app));
    return true;
  }
  if (shelves && library && app->shelves_again) {
    if (c != NULL)
      *st = failed(ld, c, app, load_recommended(c, app));
    return true;
  }
  for (size_t i = 0u; shelves && i < app->shelf_count; ++i) {
    MpxShelf *shelf = &app->shelves[i];
    mpx_app_shelf_window(app, &shelf->list, &from, &count);
    if (rows_again(ld, c, app, &shelf->list, shelf->items, from, count, st))
      return true;
  }
  if (!(library && !shelves) && app->screen != MPX_SCREEN_LIST &&
      app->screen != MPX_SCREEN_ALBUM)
    return false;
  mpx_app_grid_window(app, &from, &count);
  return rows_again(ld, c, app, &app->grid.list, app->grid.items, from, count, st);
}

static bool step(MpxLoader *ld, MpxPlexClient *c, MpxApp *app, MpxStatus *st,
                 MpxLoaderEvent *event) {
  if (app->request.kind != MPX_REQUEST_NONE) {
    if (c != NULL && app->request.shown)
      *st = run_request(ld, c, app, event);
    return true;
  }
  if (next_step(ld, c, app, st))
    return true;
  if (app->now_ms < ld->retry_ms)
    return false;
  if (app->libraries_load == MPX_LOAD_WANTED) {
    if (c != NULL) {
      *st = mpx_plex_load_libraries(c, app);
      if (*st == MPX_OK)
        mpx_loader_go_on(ld, app);
      *st = failed(ld, c, app, *st);
    }
    return true;
  }
  if (songs_step(ld, c, app, st) || page_step(ld, c, app, st) ||
      shelves_step(ld, c, app, st) || again_step(ld, c, app, st))
    return true;
  if (app->screen == MPX_SCREEN_PLAYER || app->screen == MPX_SCREEN_ROOM)
    return false;
  if (ld->stage != MPX_HOME_IDLE) {
    if (c != NULL)
      *st = failed(ld, c, app, home_step(ld, c, app));
    return true;
  }
  if (app->guide.load == MPX_LOAD_WANTED &&
      app->now_ms >= ld->channels_retry_ms) {
    if (c != NULL) {
      *st = load_channels(ld, c, app);
      *st = *st == MPX_ERR_UNAUTHORIZED ? *st : MPX_OK;
    }
    return true;
  }
  if (on_now_fits(ld, app)) {
    if (c != NULL)
      *st = load_on_now(ld, c, app);
    return true;
  }
  if (app->screen == MPX_SCREEN_HOME && app->home_load == MPX_LOAD_READY &&
      app->now_ms >= app->home_refresh_ms) {
    if (c != NULL) {
      ld->refreshing = true;
      ld->stage = MPX_HOME_ROOMS;
      *st = home_step(ld, c, app);
    }
    return true;
  }
  return false;
}

MpxStatus mpx_loader_step(MpxLoader *ld, MpxPlexClient *c, MpxApp *app,
                          MpxLoaderEvent *out_event) {
  if (ld == NULL || c == NULL || app == NULL || out_event == NULL)
    return MPX_ERR_INVALID_ARG;
  *out_event = MPX_LOADER_NONE;
  if (app->is_demo_mode) {
    app->request.kind = MPX_REQUEST_NONE;
    *out_event = MPX_LOADER_IDLE;
    return MPX_OK;
  }
  if (app->gone.again) {
    /* Try Again does not wait. */
    app->gone.again = false;
    ld->retry_ms = ld->channels_retry_ms = 0u;
    app->grid.list.retry_ms = 0u;
    for (size_t i = 0u; i < app->shelf_count; ++i)
      app->shelves[i].list.retry_ms = 0u;
  }
  app->gone.trying = app->gone.why != MPX_REACH_FIRST && app->now_ms >= ld->retry_ms;
  MpxStatus st = MPX_OK;
  if (!step(ld, c, app, &st, out_event))
    *out_event = MPX_LOADER_IDLE;
  app->gone.trying = false;
  if (c->date_unix_s != 0u) {
    app->unix_origin_s =
        (int64_t)c->date_unix_s - (int64_t)(app->now_ms / 1000u);
    c->date_unix_s = 0u;
  }
  return st == MPX_ERR_CANCELLED ? MPX_OK : st;
}

bool mpx_loader_wants(const MpxLoader *ld, const MpxApp *app) {
  if (ld == NULL || app == NULL || app->is_demo_mode)
    return false;
  /* step only reads when it has no client. */
  if (app->request.kind != MPX_REQUEST_NONE)
    return true;
  return app->libraries_load == MPX_LOAD_WANTED || ld->stage != MPX_HOME_IDLE;
}

bool mpx_loader_may_wait(MpxLoader *ld, MpxApp *app) {
  MpxStatus st = MPX_OK;
  return !app->is_demo_mode && app->request.kind == MPX_REQUEST_NONE &&
         app->libraries_load != MPX_LOAD_WANTED &&
         (app->screen != MPX_SCREEN_HOME || app->home_shown) &&
         !next_step(ld, NULL, app, &st) && !songs_step(ld, NULL, app, &st) &&
         !page_step(ld, NULL, app, &st) && !shelves_step(ld, NULL, app, &st);
}
