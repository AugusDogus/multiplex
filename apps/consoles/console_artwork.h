#ifndef MPX_CONSOLE_ARTWORK_H
#define MPX_CONSOLE_ARTWORK_H

#include "mpx_jpeg.h"
#include "mpx_plex.h"
#include <stdio.h>

/* IDs below 2000 are reserved for the offline catalog on GX. */
enum { MPX_ART_FIRST_ID = 2000, MPX_ART_POSTERS = 12 };

typedef struct MpxConsoleArtwork {
  MpxJpegWorkspace jpeg;
  uint8_t rgba[320 * 180 * 4];
  MpxCatalogItem *hero, *posters[MPX_ART_POSTERS];
  unsigned count, next, loaded, failed, previous;
  bool pending;
} MpxConsoleArtwork;

/* The catalog is replaced as a unit. Rebuild the queue on every successful
 * login, and retire the previous uploads when the graphics HAL is available. */
static inline void mpx_artwork_begin(MpxConsoleArtwork *art, MpxApp *app) {
  art->previous += art->loaded;
  art->count = art->next = art->loaded = art->failed = 0;
  art->pending = true;
  art->hero = &app->shelves[app->active_shelf].items[0];
  /* Reserve room in the existing poster budget for resumable titles. */
  for (size_t row = 0; row < MPX_APP_SHELF_COUNT; ++row) {
    size_t s = row ? row - 1 : MPX_APP_CONTINUE_SHELF;
    MpxCatalogShelf *shelf = &app->shelves[s];
    for (size_t i = 0; i < shelf->item_count && art->count < MPX_ART_POSTERS;
         ++i)
      if (shelf->items[i].thumb[0])
        art->posters[art->count++] = &shelf->items[i];
  }
}

static inline MpxStatus mpx_artwork_upload(MpxConsoleArtwork *art,
                                           MpxPlexClient *plex, MpxGfxHal *gfx,
                                           const char *path, uint32_t w,
                                           uint32_t h, uint32_t id) {
  if (!gfx->upload_texture)
    return MPX_ERR_UNSUPPORTED;
  /* Catalog parsing is complete. Reuse the client's static HTTP buffer. */
  size_t len;
  MpxStatus st = mpx_plex_fetch_artwork(plex, path, w, h, plex->io_buf,
                                        plex->io_cap, &len);
  if (st != MPX_OK)
    return st;
  st = mpx_jpeg_decode_rgba(&art->jpeg, plex->io_buf, len, art->rgba, w, h, &w,
                            &h);
  if (st != MPX_OK)
    return st;
  return gfx->upload_texture(gfx->ctx, id, (uint16_t)w, (uint16_t)h, art->rgba,
                             (size_t)w * h * 4);
}

/* One synchronous request per browsing frame. Playback and SyncPlay take
 * priority and never wait for optional artwork. */
static inline void mpx_artwork_step(MpxConsoleArtwork *art, const MpxApp *app,
                                    MpxPlexClient *plex, MpxGfxHal *gfx) {
  if (!art->pending ||
      (app->screen != MPX_SCREEN_HOME && app->screen != MPX_SCREEN_DETAIL))
    return;
  while (art->previous) {
    --art->previous;
    if (gfx->destroy_texture)
      (void)gfx->destroy_texture(gfx->ctx, MPX_ART_FIRST_ID + art->previous);
  }
  bool sd = app->tier == MPX_TIER_4;
  bool hero = art->next == 0;
  MpxCatalogItem *item = hero ? art->hero : art->posters[art->next - 1];
  const char *path = hero && item->art[0] ? item->art : item->thumb;
  if (path[0]) {
    uint32_t w = hero ? (sd ? 240 : 320) : (sd ? 96 : 128);
    uint32_t h = hero ? (sd ? 136 : 180) : (sd ? 144 : 192);
    uint32_t id = MPX_ART_FIRST_ID + art->loaded;
    if (mpx_artwork_upload(art, plex, gfx, path, w, h, id) == MPX_OK) {
      if (hero)
        item->backdrop_texture_id = id;
      else
        item->poster_texture_id = id;
      ++art->loaded;
    } else {
      ++art->failed;
    }
  }
  if (++art->next > art->count) {
    art->pending = false;
    printf("MPX_ART loaded=%u failed=%u\n", art->loaded, art->failed);
  }
}

#endif
