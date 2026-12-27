#ifndef MPX_FAKE_ART_H
#define MPX_FAKE_ART_H

/* Artwork for the offline catalog, which has none: every title gets a path, and
 * a picture is made up for each one a page asks for. */

#include "mpx_app.h"
#include "mpx_fb_render.h"

#include <stdio.h>

static inline void fake_art_names(MpxCatalogItem *items, size_t n,
                                  unsigned group) {
  for (size_t i = 0u; i < n; ++i) {
    if (items[i].title[0] == '\0')
      continue;
    snprintf(items[i].poster, sizeof(items[i].poster), "/p/%u/%zu", group, i);
    snprintf(items[i].art, sizeof(items[i].art), "/a/%u/%zu", group, i);
    snprintf(items[i].thumb, sizeof(items[i].thumb), "/t/%u/%zu", group, i);
  }
}

static inline void fake_art_everywhere(MpxApp *app) {
  for (unsigned s = 0u; s < MPX_APP_HOME_SHELVES; ++s)
    fake_art_names(app->home[s].items, MPX_APP_SHELF_ITEMS, s);
  for (unsigned s = 0u; s < MPX_APP_PAGE_SHELVES; ++s)
    fake_art_names(app->shelves[s].items, MPX_APP_SHELF_ITEMS, 20u + s);
  fake_art_names(app->grid.items, MPX_APP_GRID_ITEMS, 40u);
  fake_art_names(&app->item, 1u, 60u);
  fake_art_names(app->episodes.items, MPX_APP_SHELF_ITEMS, 61u);
}

/* The picture the page wants most, as the console runner loads one per frame.
 * False when nothing is missing. */
static inline bool fake_art_step(MpxApp *app, MpxFbRenderer *renderer) {
  static uint8_t art[512 * 288 * 4];
  static uint32_t next;
  if (app->want_count == 0u)
    return false;
  const MpxArtWant want = app->wants[0];
  const size_t slots = mpx_app_art_slots(app->tier);
  size_t slot = 0u;
  while (slot < slots && app->art[slot].hash != 0u)
    ++slot;
  if (slot == slots)
    slot = next++ % slots;
  for (size_t i = 0u; i < (size_t)want.w * want.h; ++i) {
    art[i * 4u] = (uint8_t)(i * 7u + want.hash);
    art[i * 4u + 1u] = (uint8_t)(i / want.w + (want.hash >> 8));
    art[i * 4u + 2u] = (uint8_t)(i * 3u / want.w);
    art[i * 4u + 3u] = 255u;
  }
  const bool ready =
      mpx_fb_upload_texture(renderer, MPX_APP_ART_FIRST_ID + (uint32_t)slot,
                            want.w, want.h, art,
                            (size_t)want.w * want.h * 4u) == MPX_OK;
  app->art[slot] = (MpxArtSlot){.hash = want.hash, .rgb = want.hash << 8,
                                .used_frame = app->perf.frame_index,
                                .ready = ready};
  return true;
}

#endif
