#ifndef MPX_RUNNER_RECALL_H
#define MPX_RUNNER_RECALL_H

/* What was searched for, and the menu, from one start to the next. Part of
 * ../console_app.h. */

#include "mpx_recall.h"
#include "places.h"

static inline size_t mpx_console_read_text(const MpxConsoleAppState *s,
                                           const char *key,
                                           char text[MPX_KV_VALUE_MAX + 1]) {
  const MpxStorageHal *storage = &s->hal->storage;
  size_t len = 0u;
  if (storage->read_blob == NULL ||
      storage->read_blob(storage->ctx, key, (uint8_t *)text, MPX_KV_VALUE_MAX,
                         &len) != MPX_OK ||
      len > MPX_KV_VALUE_MAX) {
    len = 0u;
  }
  text[len] = '\0';
  return len;
}

static inline void mpx_console_read_recents(MpxConsoleAppState *s) {
  char text[MPX_KV_VALUE_MAX + 1];
  (void)mpx_console_read_text(s, MPX_KV_RECENTS_KEY, text);
  mpx_recents_read(&s->app, text);
}

/* The libraries as they were last, so that the menu is whole from the first frame. */
static inline void mpx_console_read_menu(MpxConsoleAppState *s) {
  char text[MPX_KV_VALUE_MAX + 1];
  if (mpx_console_read_text(s, MPX_KV_MENU_KEY, text) > 0u) {
    mpx_menu_read(&s->app, text);
  }
}

/* Nothing is written that is stored already, nor while a film would stutter. A
 * failed write is not retried. */
static inline void mpx_console_write_text(MpxConsoleAppState *s, const char *key,
                                          const char *text, size_t len) {
  const MpxStorageHal *storage = &s->hal->storage;
  char stored[MPX_KV_VALUE_MAX + 1];
  const size_t had = mpx_console_read_text(s, key, stored);
  if (had == len && memcmp(stored, text, len) == 0) {
    return;
  }
  const MpxStatus st =
      len == 0u ? storage->delete_blob(storage->ctx, key)
                : storage->write_blob(storage->ctx, key, (const uint8_t *)text, len);
  printf("MPX_RECALL save=%d key=%s bytes=%u\n", (int)st, key, (unsigned)len);
}

static inline void mpx_console_remember_viewer(MpxConsoleAppState *s) {
  MpxApp *app = &s->app;
  char text[MPX_RECALL_TEXT];
  if (s->hal->storage.write_blob == NULL || s->hal->storage.delete_blob == NULL ||
      mpx_console_film_moves(app)) {
    return;
  }
  if (app->recents_changed) {
    app->recents_changed = false;
    mpx_console_write_text(s, MPX_KV_RECENTS_KEY, text, mpx_recents_write(app, text));
  }
  /* Once it is known whether there is Live TV. */
  if (app->menu_changed && s->link == MPX_CONSOLE_LINK_ONLINE &&
      app->libraries_load == MPX_LOAD_READY && app->guide.load != MPX_LOAD_WANTED) {
    app->menu_changed = false;
    mpx_console_write_text(s, MPX_KV_MENU_KEY, text, mpx_menu_write(app, text));
  }
}

/* They signed out. */
static inline void mpx_console_forget_viewer(MpxConsoleAppState *s) {
  const MpxStorageHal *storage = &s->hal->storage;
  s->app.recent_count = 0u;
  s->app.library_count = 0u;
  s->app.recents_changed = s->app.menu_changed = false;
  if (storage->delete_blob != NULL) {
    (void)storage->delete_blob(storage->ctx, MPX_KV_RECENTS_KEY);
    (void)storage->delete_blob(storage->ctx, MPX_KV_MENU_KEY);
  }
}

#endif
