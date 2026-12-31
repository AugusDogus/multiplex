#include "mpx_ui.h"

#include <stdio.h>
#include <string.h>

/* The titles of an album, an artist, a collection or a playlist, as something to
 * play: what Play starts, how many there are and how long they take. */

static bool is_film(const MpxCatalogItem *item) {
  return item->type == MPX_ITEM_MOVIE || item->type == MPX_ITEM_EPISODE;
}

static bool is_long_song(const MpxCatalogItem *item) {
  return item->type == MPX_ITEM_TRACK &&
         item->duration_ms >= MPX_APP_LONG_TRACK_MS;
}

/* The chapter that a spoken book is at. */
static bool is_place(const MpxCatalogItem *item) {
  return is_long_song(item) && item->view_offset_ms > 0u &&
         !mpx_app_finished(MPX_MEDIA_MUSIC, item->view_offset_ms,
                           item->duration_ms);
}

void mpx_play_list_add(MpxPlayList *list, const MpxCatalogItem *item) {
  const bool plays = is_film(item) || item->type == MPX_ITEM_TRACK;
  if (list->next == 0u)
    list->all_songs = list->all_albums = list->all_play = list->all_long = true;
  ++list->next;
  list->all_songs = list->all_songs && item->type == MPX_ITEM_TRACK;
  list->all_albums = list->all_albums && item->type == MPX_ITEM_ALBUM;
  list->all_play = list->all_play && plays;
  list->all_long = list->all_long && is_long_song(item);
  list->ms += plays ? item->duration_ms : 0u;
  if (list->photo == 0u && item->type == MPX_ITEM_PHOTO)
    list->photo = list->next;
  if (list->first == 0u && plays) {
    list->first = list->next;
    list->begun = is_film(item) && mpx_item_started(item);
  }
  if (!list->at_place && is_place(item)) {
    list->first = list->next;
    list->begun = list->at_place = true;
  }
}

bool mpx_play_list_settled(const MpxPlayList *list) {
  return list->at_place || (list->first > 0u && !list->all_long);
}

void mpx_play_list_text(const MpxPlayList *list, uint32_t total, char *out,
                        size_t cap) {
  char text[32];
  /* A show gives the length of one episode, which says nothing of its list. */
  const bool timed = list->next == total && list->all_play && list->ms > 0u;
  out[0] = '\0';
  /* Plex does not tell a spoken book from music, so its length does. */
  if (!timed || !list->all_long) {
    const char *noun = list->all_songs    ? "song"
                       : list->all_albums ? "album"
                                          : "item";
    snprintf(text, sizeof(text), "%lu %s%s", (unsigned long)total, noun,
             total == 1u ? "" : "s");
    mpx_join_text(out, cap, text);
  }
  if (timed) {
    (void)mpx_format_duration(list->ms, text, sizeof(text));
    mpx_join_text(out, cap, text);
  }
}

/* ---- Of the page that is open --------------------------------------------- */

bool mpx_play_list_path(const MpxCatalogItem *item, char *path, size_t cap) {
  const char *form;
  switch (item->type) {
  case MPX_ITEM_COLLECTION:
    form = "/library/collections/%s/children";
    break;
  case MPX_ITEM_PLAYLIST:
    form = "/playlists/%s/items";
    break;
  case MPX_ITEM_ARTIST:
    form = "/library/metadata/%s/allLeaves";
    break;
  case MPX_ITEM_ALBUM:
  case MPX_ITEM_PHOTO_ALBUM:
    form = "/library/metadata/%s/children";
    break;
  default:
    return false;
  }
  snprintf(path, cap, form, item->rating_key);
  return item->rating_key[0] != '\0';
}

const MpxCatalogItem *mpx_play_list_open(const MpxApp *app) {
  char path[sizeof(app->grid.list.path)];
  return (app->screen == MPX_SCREEN_ALBUM || app->screen == MPX_SCREEN_LIST) &&
                 mpx_play_list_path(&app->item, path, sizeof(path)) &&
                 !strcmp(app->grid.list.path, path)
             ? &app->item
             : NULL;
}

MpxCatalogItem mpx_play_list_head(const MpxApp *app) {
  static const char sep[] = " \xC2\xB7 ";
  MpxCatalogItem head = app->item;
  const bool ready = app->play_list.load == MPX_LOAD_READY;
  if (!ready && head.kind != MPX_MEDIA_MUSIC)
    return head;
  /* The server's own count goes, which comes last. A book is not told in songs,
   * so an album waits to be looked through. */
  if (head.leaf_count > 0u || head.type != MPX_ITEM_ALBUM) {
    char *last = head.metadata;
    for (char *at = last; (at = strstr(at, sep)) != NULL; at += sizeof(sep) - 1u)
      last = at;
    *last = '\0';
  }
  if (ready) {
    char text[64];
    mpx_play_list_text(&app->play_list.is, app->grid.list.total, text,
                       sizeof(text));
    mpx_join_text(head.metadata, sizeof(head.metadata), text);
  }
  return head;
}

bool mpx_play_list_plays(const MpxApp *app, const MpxCatalogItem *item) {
  if (item == mpx_play_list_open(app) && app->play_list.load == MPX_LOAD_READY)
    return app->play_list.is.first > 0u;
  if (item->type != MPX_ITEM_COLLECTION)
    return true;
  /* The server says what kind of titles are in it, or nothing. */
  return item->holds == MPX_ITEM_UNKNOWN || item->holds == MPX_ITEM_MOVIE ||
         item->holds == MPX_ITEM_EPISODE || item->holds == MPX_ITEM_TRACK;
}

void mpx_play_list_changed(MpxApp *app) {
  ++app->play_list.turn;
  app->play_list.stale = true;
}

void mpx_play_list_put(MpxApp *app, const MpxPlayList *is) {
  const bool opening = app->play_list.load != MPX_LOAD_READY;
  app->play_list.is = *is;
  /* An album of photos shows them, and skips its videos. */
  if (app->item.type == MPX_ITEM_PHOTO_ALBUM) {
    app->play_list.is.first = is->photo;
    app->play_list.is.begun = false;
  }
  app->play_list.load = MPX_LOAD_READY;
  app->play_list.stale = false;
  /* Play was the first thing on the page, and there is none after all. */
  if (opening && app->play_list.is.first == 0u && app->row == 0u) {
    MpxItemAction actions[5];
    app->col = 0u;
    if (app->grid.list.total > 0u ||
        mpx_nav_actions(app, &app->item, actions) == 0u)
      app->row = 1u;
  }
}

bool mpx_play_list_wants(const MpxApp *app) {
  return app->play_list.stale && app->grid.list.load == MPX_LOAD_READY &&
         mpx_play_list_open(app) != NULL;
}

void mpx_play_list_tick(MpxApp *app) {
  const MpxList *list = &app->grid.list;
  if (!mpx_play_list_wants(app) || list->total > list->cap ||
      mpx_list_missing(list, app->grid.items, 0u, list->total) < list->total)
    return;
  MpxPlayList is = {0};
  for (uint32_t i = 0u; i < list->total; ++i)
    mpx_play_list_add(&is, mpx_list_at(list, app->grid.items, i));
  mpx_play_list_put(app, &is);
}

void mpx_play_list_play(MpxApp *app, const MpxCatalogItem *item) {
  if (item == mpx_play_list_open(app) && app->play_list.load == MPX_LOAD_READY &&
      app->play_list.is.first > 0u) {
    const uint32_t first = app->play_list.is.first - 1u;
    const MpxCatalogItem *it =
        mpx_list_at(&app->grid.list, app->grid.items, first);
    if (it != NULL && it->type == MPX_ITEM_PHOTO) {
      mpx_page_grid_focus(app, first);
      mpx_photo_open(app);
      return;
    }
    if (it != NULL && it->type == MPX_ITEM_TRACK) {
      mpx_app_play_songs(app, &app->grid.list, app->grid.items, first);
      return;
    }
    if (it != NULL) {
      mpx_app_play(app, it, UINT32_MAX);
      return;
    }
  }
  if (item->rating_key[0] == '\0' || item->type == MPX_ITEM_PHOTO_ALBUM ||
      !mpx_play_list_plays(app, item))
    return;
  mpx_nav_request(app, MPX_REQUEST_PLAY);
  if (app->request.kind != MPX_REQUEST_PLAY)
    return;
  app->request.list = item->type;
  mpx_copy_text(app->request.key, sizeof(app->request.key), item->rating_key);
}
