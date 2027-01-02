#ifndef MPX_RUNNER_RECALL_H
#define MPX_RUNNER_RECALL_H

/* What was searched for, the menu and the top of Home, from one start to the next.
 * Part of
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

/* The top of Home as it was last, so that it is there from the first frame. */
static const char *const mpx_console_home_keys[] = {MPX_KV_HOME_KEY,
                                                    MPX_KV_HOME_NEXT_KEY};

static inline void mpx_console_read_home(MpxConsoleAppState *s) {
  const MpxStorageHal *storage = &s->hal->storage;
  char *text = (char *)s->plex_io; /* Nothing is asked of the network yet. */
  const size_t cap = storage->roomy ? MPX_RECALL_HOME : MPX_KV_VALUE_MAX;
  s->app.home_count = 0u;
  for (size_t i = 0u; i < 2u && storage->read_blob != NULL; ++i) {
    size_t len = 0u;
    if (storage->read_blob(storage->ctx, mpx_console_home_keys[i],
                           (uint8_t *)text, cap, &len) != MPX_OK ||
        len > cap) {
      break;
    }
    text[len] = '\0';
    mpx_home_read(&s->app, text);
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

static inline void mpx_console_remember_home(MpxConsoleAppState *s) {
  const MpxStorageHal *storage = &s->hal->storage;
  /* The answers in it have been read, and the next one is not asked for yet. */
  char *text = (char *)s->plex_io, *stored = text + MPX_RECALL_HOME + 1;
  const size_t cap = storage->roomy ? MPX_RECALL_HOME : MPX_KV_VALUE_MAX;
  for (size_t i = 0u; i < 2u; ++i) {
    const char *key = mpx_console_home_keys[i];
    const size_t len = mpx_home_write(
        &s->app, mpx_loader_home_top(&s->loader, &s->app, i), text, cap);
    size_t had = 0u;
    if (storage->read_blob(storage->ctx, key, (uint8_t *)stored, cap, &had) ==
            MPX_OK &&
        had == len && memcmp(stored, text, len) == 0) {
      continue;
    }
    MpxStatus st = len == 0u ? storage->delete_blob(storage->ctx, key)
                             : storage->write_blob(storage->ctx, key,
                                                   (const uint8_t *)text, len);
    if (len > 0u && st != MPX_OK) {
      /* A full card must not keep what does not fit from the sign-in. */
      (void)storage->delete_blob(storage->ctx, key);
    }
    printf("MPX_RECALL save=%d key=%s bytes=%u\n", (int)st, key, (unsigned)len);
  }
}

static inline void mpx_console_remember_viewer(MpxConsoleAppState *s) {
  MpxApp *app = &s->app;
  char text[MPX_RECALL_TEXT];
  if (s->hal->storage.write_blob == NULL || s->hal->storage.delete_blob == NULL ||
      mpx_console_film_moves(app)) {
    return;
  }
  const MpxStorageHal *storage = &s->hal->storage;
  const bool online = s->link == MPX_CONSOLE_LINK_ONLINE;
  /* Once it is known whether there is Live TV, or that it takes longer to say. */
  const bool asked = app->guide.load != MPX_LOAD_WANTED;
  const bool menu = app->menu_changed && online && asked &&
                    app->libraries_load == MPX_LOAD_READY;
  /* A card takes up to a second, in which the app stands still and would miss a
   * press. Home changes after every film, so it goes along with the menu, or waits
   * until the controller has been left alone. */
  const bool quiet = storage->roomy || menu ||
                     (!app->music_on &&
                      app->now_ms - app->used_ms >= MPX_CONSOLE_CARD_REST_MS);
  const bool home = app->home_changed && quiet && online &&
                    (asked || s->loader.channels_retry_ms != 0u) &&
                    app->home_load == MPX_LOAD_READY;
  if (!app->recents_changed && !menu && !home) {
    return;
  }
  if (storage->together != NULL) {
    (void)storage->together(storage->ctx, true);
  }
  if (app->recents_changed) {
    app->recents_changed = false;
    mpx_console_write_text(s, MPX_KV_RECENTS_KEY, text, mpx_recents_write(app, text));
  }
  if (menu) {
    app->menu_changed = false;
    mpx_console_write_text(s, MPX_KV_MENU_KEY, text, mpx_menu_write(app, text));
  }
  if (home) {
    app->home_changed = false;
    mpx_console_remember_home(s);
  }
  if (storage->together != NULL &&
      storage->together(storage->ctx, false) != MPX_OK) {
    /* A full card must not keep what does not fit from the sign-in. */
    (void)storage->together(storage->ctx, true);
    (void)storage->delete_blob(storage->ctx, MPX_KV_HOME_KEY);
    (void)storage->delete_blob(storage->ctx, MPX_KV_HOME_NEXT_KEY);
    (void)storage->together(storage->ctx, false);
  }
}

/* They signed out. The menu and Home go with the code that is asked for next. */
static inline void mpx_console_forget_viewer(MpxConsoleAppState *s) {
  const MpxStorageHal *storage = &s->hal->storage;
  s->app.recent_count = 0u;
  s->app.library_count = 0u;
  s->app.recents_changed = false;
  if (storage->delete_blob != NULL) {
    (void)storage->delete_blob(storage->ctx, MPX_KV_RECENTS_KEY);
  }
}

#endif
