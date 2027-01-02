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
