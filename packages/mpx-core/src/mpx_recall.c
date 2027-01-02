#include "mpx_recall.h"
#include "mpx_font_atlas.h"
#include "mpx_ui.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* ---- Searches -------------------------------------------------------------- */

/* One number for who is signed in. */
static uint32_t profile_of(const MpxApp *app) {
  uint32_t hash = UINT32_C(2166136261);
  for (const char *p = app->profile_name; *p != '\0'; ++p)
    hash = (hash ^ (uint8_t)*p) * UINT32_C(16777619);
  return hash;
}

size_t mpx_recents(const MpxApp *app, const char *out[MPX_APP_RECENTS]) {
  const uint32_t who = profile_of(app);
  size_t n = 0u;
  for (size_t i = 0u; i < app->recent_count && n < MPX_APP_RECENTS; ++i)
    if (app->recents[i].who == who)
      out[n++] = app->recents[i].words;
  return n;
}

static void drop(MpxApp *app, size_t at) {
  --app->recent_count;
  memmove(&app->recents[at], &app->recents[at + 1u],
          (app->recent_count - at) * sizeof(app->recents[0]));
}

static bool same_words(const char *a, const char *b) {
  const char *const ends[] = {a + strlen(a), b + strlen(b)};
  while (a < ends[0] && b < ends[1])
    if (mpx_ui_capital(mpx_utf8_next(&a, ends[0])) !=
        mpx_ui_capital(mpx_utf8_next(&b, ends[1])))
      return false;
  return a == ends[0] && b == ends[1];
}

void mpx_recents_add(MpxApp *app, const char *words) {
  MpxRecent added = {.who = profile_of(app)};
  mpx_copy_text(added.words, sizeof(added.words), words + strspn(words, " "));
  size_t len = strlen(added.words);
  while (len > 0u && added.words[len - 1u] == ' ')
    added.words[--len] = '\0';
  if (len == 0u)
    return;
  size_t own = 0u;
  for (size_t i = 0u; i < app->recent_count;) {
    const MpxRecent *at = &app->recents[i];
    if (at->who == added.who &&
        (same_words(at->words, added.words) || ++own == MPX_APP_RECENTS))
      drop(app, i);
    else
      ++i;
  }
  if (app->recent_count == MPX_APP_RECENTS_KEPT)
    drop(app, MPX_APP_RECENTS_KEPT - 1u);
  memmove(&app->recents[1], &app->recents[0],
          app->recent_count * sizeof(app->recents[0]));
  app->recents[0] = added;
  ++app->recent_count;
  app->recents_changed = true;
}

void mpx_recents_clear(MpxApp *app) {
  const uint32_t who = profile_of(app);
  for (size_t i = app->recent_count; i-- > 0u;)
    if (app->recents[i].who == who)
      drop(app, i);
  app->recents_changed = true;
}

size_t mpx_recents_write(const MpxApp *app, char out[MPX_RECALL_TEXT]) {
  size_t n = 0u;
  out[0] = '\0';
  for (size_t i = 0u; i < app->recent_count; ++i) {
    const MpxRecent *at = &app->recents[i];
    if (n + strlen(at->words) + 11u > MPX_RECALL_TEXT)
      break;
    n += (size_t)snprintf(out + n, MPX_RECALL_TEXT - n, "%08" PRIx32 " %s\n",
                          at->who, at->words);
  }
  return n;
}

void mpx_recents_read(MpxApp *app, const char *text) {
  app->recent_count = 0u;
  for (; *text != '\0' && app->recent_count < MPX_APP_RECENTS_KEPT;
       text += strcspn(text, "\n"), text += *text == '\n') {
    const size_t line = strcspn(text, "\n");
    MpxRecent *to = &app->recents[app->recent_count];
    if (line < 10u || line - 9u >= sizeof(to->words) || text[8] != ' ' ||
        sscanf(text, "%8" SCNx32, &to->who) != 1)
      continue;
    memcpy(to->words, text + 9, line - 9u);
    to->words[line - 9u] = '\0';
    ++app->recent_count;
  }
}

/* ---- The menu -------------------------------------------------------------- */

static const struct {
  char letter;
  MpxItemType type;
  MpxMediaKind kind;
} types[] = {{'m', MPX_ITEM_MOVIE, MPX_MEDIA_MOVIE},
             {'s', MPX_ITEM_SHOW, MPX_MEDIA_TV},
             {'a', MPX_ITEM_ARTIST, MPX_MEDIA_MUSIC},
             {'p', MPX_ITEM_PHOTO, MPX_MEDIA_PHOTO}};
enum { TYPES = sizeof(types) / sizeof(types[0]) };

size_t mpx_menu_write(const MpxApp *app, char out[MPX_RECALL_TEXT]) {
  size_t n = (size_t)snprintf(out, MPX_RECALL_TEXT, "live %d\n", app->has_live_tv);
  for (size_t i = 0u; i < app->library_count; ++i) {
    const MpxLibrary *lib = &app->libraries[i];
    /* What is left is shared by those still to come. */
    const size_t room = (MPX_RECALL_TEXT - 1u - n) / (app->library_count - i);
    const size_t before = strlen(lib->key) + 9u;
    char letter = 'm', title[MPX_APP_NAME_MAX];
    for (size_t t = 0u; t < TYPES; ++t)
      if (types[t].type == lib->type)
        letter = types[t].letter;
    size_t cap = room > before ? room - before : 1u;
    cap = cap < sizeof(title) ? cap : sizeof(title);
    mpx_copy_text(title, cap, lib->title);
    n += (size_t)snprintf(out + n, MPX_RECALL_TEXT - n, "%s %c%d%d%d %s\n", lib->key,
                          letter, lib->pinned, (int)lib->form, (int)lib->keys, title);
  }
  return n;
}

/* "3 m101 Films" */
static bool read_library(const char *line, size_t len, MpxLibrary *out) {
  const char *space = memchr(line, ' ', len);
  const size_t key = space != NULL ? (size_t)(space - line) : 0u;
  if (key == 0u || key >= sizeof(out->key) || len < key + 7u || space[5] != ' ')
    return false;
  const int form = space[3] - '0', keys = space[4] - '0';
  const size_t title = len - key - 6u;
  if (form < 0 || form > (int)MPX_CJK_FORM_TAIWAN || keys < 0 ||
      keys >= (int)MPX_KEYS_COUNT || title >= sizeof(out->title))
    return false;
  *out = (MpxLibrary){.pinned = space[2] == '1',
                      .form = (MpxCjkForm)form,
                      .keys = (MpxKeys)keys};
  for (size_t t = 0u; t < TYPES; ++t)
    if (types[t].letter == space[1]) {
      out->type = types[t].type;
      out->kind = types[t].kind;
    }
  memcpy(out->key, line, key);
  memcpy(out->title, space + 6, title);
  return out->type != MPX_ITEM_UNKNOWN;
}

void mpx_menu_read(MpxApp *app, const char *text) {
  app->library_count = 0u;
  app->has_live_tv = !strncmp(text, "live 1\n", 7u);
  for (text += strcspn(text, "\n"); *text == '\n';
       text += strcspn(text, "\n")) {
    ++text;
    if (app->library_count < MPX_APP_LIBRARIES &&
        read_library(text, strcspn(text, "\n"),
                     &app->libraries[app->library_count]))
      ++app->library_count;
  }
}

/* ---- The top of Home ------------------------------------------------------- */

/* Whose Home it is. */
static uint32_t home_of(const MpxApp *app) {
  uint32_t hash = profile_of(app);
  for (const char *p = app->server_name; *p != '\0'; ++p)
    hash = (hash ^ (uint8_t)*p) * UINT32_C(16777619);
  return hash;
}

/* Fields end in a tab and titles in a new line, so neither may have one. Pictures
 * nearly all lie in the same place, which goes in as one letter. */
static const char pictures[] = "/library/metadata/";

static bool put(char *out, size_t cap, size_t *n, const char *text, bool path) {
  const size_t skip =
      path && !strncmp(text, pictures, sizeof(pictures) - 1u) ? sizeof(pictures) - 1u : 0u;
  const size_t len = strlen(text + skip) + (skip > 0u ? 1u : 0u);
  if (*n + len + 3u > cap) /* A new line may follow. */
    return false;
  if (skip > 0u)
    out[(*n)++] = '~';
  for (const char *p = text + skip; *p != '\0'; ++p)
    out[(*n)++] = (uint8_t)*p < 0x20u ? ' ' : *p;
  out[(*n)++] = '\t';
  out[*n] = '\0';
  return true;
}

/* The one picture its tile shows. */
static const char *tile_picture(const MpxCatalogItem *item, MpxTileShape shape) {
  return shape == MPX_SHAPE_POSTER                               ? item->poster
         : shape == MPX_SHAPE_STILL && item->type != MPX_ITEM_EPISODE ? item->art
                                                                      : item->thumb;
}

static bool put_title(const MpxCatalogItem *item, MpxTileShape shape, bool whole,
                      char *out, size_t cap, size_t *n) {
  char numbers[96];
  snprintf(numbers, sizeof(numbers),
           "%d %d %" PRIu32 " %" PRIu32 " %" PRIu32 " %" PRIu32 " %" PRIu32
           " %u %d %d",
           (int)item->type, (int)item->kind, item->duration_ms, item->view_offset_ms,
           item->season, item->episode, item->leaf_count, item->progress_pct,
           item->watched, item->on_plex);
  const char *const texts[] = {numbers,          item->rating_key, item->parent_key,
                               item->show_key,   item->title,      item->show_title,
                               item->subtitle,   item->metadata,   item->rating,
                               whole ? item->summary : ""};
  const char *const paths[] = {tile_picture(item, shape), item->art, item->logo};
  const size_t before = *n;
  bool fits = true;
  for (size_t i = 0u; fits && i < sizeof(texts) / sizeof(texts[0]); ++i)
    fits = put(out, cap, n, texts[i], false);
  for (size_t i = 0u; fits && i < sizeof(paths) / sizeof(paths[0]); ++i)
    fits = put(out, cap, n, paths[i], true);
  if (!fits)
    *n = before;
  else
    out[(*n)++] = '\n';
  out[*n] = '\0';
  return fits;
}

size_t mpx_home_write(const MpxApp *app, const MpxShelf *shelf, char *out,
                      size_t cap) {
  size_t n = 0u;
  out[0] = '\0';
  if (shelf == NULL || shelf->list.total == 0u)
    return 0u;
  /* All of every title if that fits, or else only of the one with focus. */
  for (int all = 1; all >= 0; --all) {
    char head[48];
    n = 0u;
    snprintf(head, sizeof(head), "%08" PRIx32 " %d %d %" PRIu32, home_of(app),
             (int)shelf->list.shape, (int)shelf->list.assume, shelf->list.total);
    if (!put(out, cap, &n, head, false) ||
        !put(out, cap, &n, shelf->list.heading, false) ||
        !put(out, cap, &n, shelf->list.path, false) || n + 2u > cap)
      return 0u;
    out[n++] = '\n';
    out[n] = '\0';
    uint32_t i = 0u;
    for (; i < MPX_APP_SHELF_PAGE && i < shelf->list.total; ++i) {
      const MpxCatalogItem *item = mpx_list_at(&shelf->list, shelf->items, i);
      if (item == NULL ||
          !put_title(item, shelf->list.shape, all == 1 || i == 0u, out, cap, &n))
        break;
    }
    if (i == 0u)
      return 0u;
    if (i == MPX_APP_SHELF_PAGE || i == shelf->list.total)
      break;
  }
  return n;
}

/* The next field of a line, or nothing if out does not hold it. */
static void take(const char **at, char *out, size_t cap, bool path) {
  const size_t len = strcspn(*at, "\t\n");
  const bool short_path = path && (*at)[0] == '~';
  const size_t lead = short_path ? sizeof(pictures) - 1u : 0u;
  const size_t from = short_path ? 1u : 0u;
  out[0] = '\0';
  if (lead + len - from < cap) {
    memcpy(out, pictures, lead);
    memcpy(out + lead, *at + from, len - from);
    out[lead + len - from] = '\0';
  }
  *at += len + ((*at)[len] == '\t' ? 1u : 0u);
}

static bool read_title(const char *at, MpxTileShape shape, MpxCatalogItem *out) {
  int type, kind, watched, on_plex;
  unsigned pct;
  *out = (MpxCatalogItem){0};
  if (sscanf(at, "%d %d %" SCNu32 " %" SCNu32 " %" SCNu32 " %" SCNu32 " %" SCNu32
                 " %u %d %d",
             &type, &kind, &out->duration_ms, &out->view_offset_ms, &out->season,
             &out->episode, &out->leaf_count, &pct, &watched, &on_plex) != 10 ||
      type <= (int)MPX_ITEM_UNKNOWN || type > (int)MPX_ITEM_PHOTO_ALBUM ||
      kind < 0 || kind > (int)MPX_MEDIA_PHOTO || pct > 100u)
    return false;
  out->type = (MpxItemType)type;
  out->kind = (MpxMediaKind)kind;
  out->progress_pct = (uint8_t)pct;
  out->watched = watched == 1;
  out->on_plex = on_plex == 1;
  char numbers[96], picture[MPX_APP_PATH_MAX];
  take(&at, numbers, sizeof(numbers), false);
  take(&at, out->rating_key, sizeof(out->rating_key), false);
  take(&at, out->parent_key, sizeof(out->parent_key), false);
  take(&at, out->show_key, sizeof(out->show_key), false);
  take(&at, out->title, sizeof(out->title), false);
  take(&at, out->show_title, sizeof(out->show_title), false);
  take(&at, out->subtitle, sizeof(out->subtitle), false);
  take(&at, out->metadata, sizeof(out->metadata), false);
  take(&at, out->rating, sizeof(out->rating), false);
  take(&at, out->summary, sizeof(out->summary), false);
  take(&at, picture, sizeof(picture), true);
  take(&at, out->art, sizeof(out->art), true);
  take(&at, out->logo, sizeof(out->logo), true);
  memcpy(shape == MPX_SHAPE_POSTER ? out->poster : out->thumb, picture,
         sizeof(picture));
  return out->rating_key[0] != '\0' && out->title[0] != '\0';
}

void mpx_home_read(MpxApp *app, const char *text) {
  uint32_t who, total;
  int shape, assume;
  if (app->home_count >= MPX_APP_HOME_SHELVES ||
      sscanf(text, "%8" SCNx32 " %d %d %" SCNu32, &who, &shape, &assume, &total) != 4 ||
      who != home_of(app) || total == 0u || shape < 0 || shape > (int)MPX_SHAPE_ALBUM ||
      assume < 0 || assume > (int)MPX_ITEM_PHOTO_ALBUM)
    return;
  MpxShelf *shelf = &app->home[app->home_count];
  char head[48], heading[MPX_APP_SUBTITLE_MAX];
  take(&text, head, sizeof(head), false);
  take(&text, heading, sizeof(heading), false);
  mpx_list_init(&shelf->list, shelf->items, MPX_APP_SHELF_ITEMS,
                MPX_APP_SHELF_PAGE, (MpxTileShape)shape, heading);
  take(&text, shelf->list.path, sizeof(shelf->list.path), false);
  uint32_t n = 0u;
  for (; *text == '\n' && n < total; text += strcspn(text, "\n")) {
    MpxCatalogItem item;
    if (*++text == '\0' || n == MPX_APP_SHELF_ITEMS ||
        !read_title(text, (MpxTileShape)shape, &item))
      break;
    mpx_list_put(&shelf->list, shelf->items, n++, &item);
  }
  if (n == 0u || shelf->list.path[0] != '/')
    return;
  shelf->list.source = MPX_SOURCE_SERVER;
  shelf->list.assume = (MpxItemType)assume;
  shelf->list.load = MPX_LOAD_READY;
  shelf->list.total = total;
  ++app->home_count;
  app->home_shown = true;
}
