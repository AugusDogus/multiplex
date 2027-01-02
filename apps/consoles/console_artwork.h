#ifndef MPX_CONSOLE_ARTWORK_H
#define MPX_CONSOLE_ARTWORK_H

#include "mpx_jpeg.h"
#include "mpx_plex.h"
#include "mpx_png.h"
#include "../../packages/tokens/generated/mpx_tokens.h"
#include <stdio.h>
#include <string.h>

/* Uploads the artwork the interface asked for while drawing, one picture per
 * frame, and drops what has gone longest unseen when textures run out. */

/* The largest picture any tier asks for: a 960x540 backdrop. SD consoles ask for
 * a 240x136 one at most and define this smaller. */
#ifndef MPX_ART_RGBA_BYTES
#define MPX_ART_RGBA_BYTES (960 * 540 * 4)
#endif

/* A photo is asked for at the size of an HD screen. SD consoles hold textures of
 * up to 256 pixels and 128 KB, and all of them together 1 MB on a PS2: they get
 * one of 504x378, cut into tiles of 252x64. */
#define MPX_ART_CUTS_PHOTOS (MPX_ART_RGBA_BYTES < 1280 * 720)
enum {
  MPX_ART_PHOTO_W = 504,
  MPX_ART_PHOTO_H = 378,
  MPX_ART_TILE_W = MPX_ART_PHOTO_W / 2,
  MPX_ART_TILE_H = 64
};

typedef struct MpxConsoleArtwork {
  MpxJpegWorkspace jpeg;
  uint8_t rgba[MPX_ART_RGBA_BYTES];
#if MPX_ART_CUTS_PHOTOS
  uint8_t tile[MPX_ART_TILE_W * MPX_ART_TILE_H * 4];
#endif
  unsigned loaded, failed;
} MpxConsoleArtwork;

/* The color someone would name a picture by: each pixel counts for as much as it
 * is colorful, since a plain average of any film still is grey. */
static inline uint32_t mpx_artwork_average(const uint8_t *rgba, size_t pixels) {
  enum { GREY = 5 }; /* What one without color counts for. */
  uint64_t r = 0, g = 0, b = 0, n = 0;
  /* Every seventh pixel is plenty for one color. */
  for (size_t i = 0; i < pixels; i += 7) {
    const uint8_t *p = &rgba[i * 4];
    const uint8_t most = p[0] > p[1] ? (p[0] > p[2] ? p[0] : p[2])
                                     : (p[1] > p[2] ? p[1] : p[2]);
    const uint8_t least = p[0] < p[1] ? (p[0] < p[2] ? p[0] : p[2])
                                      : (p[1] < p[2] ? p[1] : p[2]);
    const uint32_t weight = (uint32_t)(most - least) + GREY;
    r += (uint64_t)p[0] * weight;
    g += (uint64_t)p[1] * weight;
    b += (uint64_t)p[2] * weight;
    n += weight;
  }
  return n == 0 ? 0u
                : (uint32_t)(r / n) << 24 | (uint32_t)(g / n) << 16 |
                      (uint32_t)(b / n) << 8;
}

/* Whether a logo can be read on our dark pages: a quarter of it is not dark. */
static inline bool mpx_artwork_reads(const uint8_t *rgba, size_t pixels) {
  size_t solid = 0u, light = 0u;
  for (const uint8_t *p = rgba; p < rgba + pixels * 4u; p += 4) {
    solid += p[3] > 127u;
    light += p[3] > 127u && p[0] * 2u + p[1] * 5u + p[2] > 96u * 8u;
  }
  return solid > 0u && light * 4u >= solid;
}

/* Puts a picture on a ground of one color, for renderers that keep no clear
 * pixels. */
static inline void mpx_artwork_ground(uint8_t *rgba, size_t pixels,
                                      uint32_t color) {
  for (uint8_t *p = rgba; p < rgba + pixels * 4u; p += 4) {
    for (int i = 0; i < 3; ++i) {
      const uint32_t under = color >> (24 - 8 * i) & 0xFFu;
      p[i] = (uint8_t)((p[i] * p[3] + under * (255u - p[3]) + 127u) / 255u);
    }
    p[3] = 255u;
  }
}

/* A free slot, or the one unseen for longest. Never one on screen. */
static inline MpxArtSlot *mpx_artwork_slot(MpxApp *app, const MpxGfxHal *gfx) {
  MpxArtSlot *best = NULL;
  size_t n = mpx_app_art_slots(app->tier);
  for (size_t i = 0; i < n; ++i) {
    MpxArtSlot *slot = &app->art[i];
    if (slot->hash == 0u)
      return slot;
    if (slot->used_frame + 2u < app->perf.frame_index &&
        (best == NULL || slot->used_frame < best->used_frame))
      best = slot;
  }
  if (best != NULL) {
    if (best->ready && gfx->destroy_texture != NULL)
      (void)gfx->destroy_texture(gfx->ctx, MPX_APP_ART_FIRST_ID +
                                               (uint32_t)(best - app->art));
    memset(best, 0, sizeof(*best));
  }
  return best;
}

/* Uploads a picture. A full texture pool gives way one unseen one at a time. */
static inline MpxStatus mpx_artwork_upload(MpxApp *app, const MpxGfxHal *gfx,
                                           const MpxArtSlot *slot, uint32_t id,
                                           uint32_t w, uint32_t h,
                                           const uint8_t *rgba) {
  for (;;) {
    const MpxStatus st = gfx->upload_texture(
        gfx->ctx, id, (uint16_t)w, (uint16_t)h, rgba, (size_t)w * h * 4u);
    if (st != MPX_ERR_CAPACITY && st != MPX_ERR_BUFFER_TOO_SMALL)
      return st;
    MpxArtSlot *freed = NULL;
    for (size_t i = 0; i < mpx_app_art_slots(app->tier); ++i) {
      MpxArtSlot *other = &app->art[i];
      if (other != slot && other->ready &&
          other->used_frame + 2u < app->perf.frame_index &&
          (freed == NULL || other->used_frame < freed->used_frame))
        freed = other;
    }
    if (freed == NULL)
      return st;
    if (gfx->destroy_texture != NULL)
      (void)gfx->destroy_texture(gfx->ctx, MPX_APP_ART_FIRST_ID +
                                               (uint32_t)(freed - app->art));
    memset(freed, 0, sizeof(*freed));
  }
}

/* A photo needs most of the memory there is, and a renderer that has little left
 * keeps a picture at half its size instead of refusing it. */
static inline void mpx_artwork_make_room(MpxApp *app, const MpxGfxHal *gfx) {
  for (size_t i = 0; i < mpx_app_art_slots(app->tier); ++i) {
    MpxArtSlot *slot = &app->art[i];
    if (slot->used_frame + 2u >= app->perf.frame_index)
      continue;
    if (slot->ready && gfx->destroy_texture != NULL)
      (void)gfx->destroy_texture(gfx->ctx, MPX_APP_ART_FIRST_ID + (uint32_t)i);
    memset(slot, 0, sizeof(*slot));
  }
}

typedef struct MpxPhotoUpload {
  MpxConsoleArtwork *art;
  MpxApp *app;
  const MpxGfxHal *gfx;
} MpxPhotoUpload;

static inline MpxStatus mpx_artwork_photo_strip(void *ctx, uint32_t w, uint32_t h,
                                                uint32_t y, uint32_t rows,
                                                const uint8_t *rgba) {
  const MpxPhotoUpload *up = (const MpxPhotoUpload *)ctx;
  MpxPhoto *p = &up->app->photo;
  if (y == 0u) {
    p->w = (uint16_t)w;
    p->h = (uint16_t)h;
    p->tile_h = (uint16_t)rows;
    p->tile_w = (uint16_t)w;
#if MPX_ART_CUTS_PHOTOS
    p->tile_w = (uint16_t)(w < MPX_ART_TILE_W ? w : MPX_ART_TILE_W);
#endif
  }
  for (uint32_t x = 0u; x < w; x += p->tile_w) {
    const uint32_t wide = w - x < p->tile_w ? w - x : p->tile_w;
    const uint8_t *tile = rgba;
#if MPX_ART_CUTS_PHOTOS
    if (wide < w) {
      for (uint32_t row = 0u; row < rows; ++row)
        memcpy(up->art->tile + (size_t)row * wide * 4u,
               rgba + ((size_t)row * w + x) * 4u, (size_t)wide * 4u);
      tile = up->art->tile;
    }
#endif
    if (p->tiles == MPX_APP_PHOTO_TILES)
      return MPX_ERR_CAPACITY;
    const MpxStatus st = mpx_artwork_upload(
        up->app, up->gfx, NULL, MPX_APP_PHOTO_FIRST_ID + p->tiles, wide, rows, tile);
    if (st != MPX_OK)
      return st;
    ++p->tiles;
  }
  return MPX_OK;
}

/* Brings the photo on screen, and drops the one before. False when there is
 * nothing to do for either. */
static inline bool mpx_artwork_photo(MpxConsoleArtwork *art, MpxApp *app,
                                     MpxPlexClient *plex, const MpxGfxHal *gfx) {
  MpxPhoto *p = &app->photo;
  const bool shown = app->screen == MPX_SCREEN_PHOTO;
  if (!shown && p->path[0] != '\0') {
    p->path[0] = '\0';
    p->load = MPX_LOAD_IDLE;
    p->asked_frame = app->perf.frame_index;
  }
  /* The screen may still be reading the last frame that drew it. */
  if ((p->tiles == 0u && (!shown || p->load != MPX_LOAD_WANTED)) ||
      p->load == MPX_LOAD_READY || p->asked_frame + 2u >= app->perf.frame_index)
    return shown && p->load == MPX_LOAD_WANTED;
  while (p->tiles > 0u) {
    --p->tiles;
    if (gfx->destroy_texture != NULL)
      (void)gfx->destroy_texture(gfx->ctx, MPX_APP_PHOTO_FIRST_ID + p->tiles);
  }
  if (!shown || p->load != MPX_LOAD_WANTED || p->path[0] == '\0')
    return false;
  const bool cut = MPX_ART_CUTS_PHOTOS;
  const MpxLayoutMetrics m = mpx_layout_for_tier(app->tier);
  const uint32_t w = cut ? MPX_ART_PHOTO_W : (uint32_t)m.viewport.w;
  const uint32_t h = cut ? MPX_ART_PHOTO_H : (uint32_t)m.viewport.h;
  char path[MPX_APP_PATH_MAX];
  memcpy(path, p->path, sizeof(path));
  size_t len = 0u;
  MpxStatus st = mpx_plex_fetch_photo(plex, path, w, h, plex->io_buf,
                                      plex->io_cap, &len);
  /* Drawing meanwhile may have gone on to another. */
  if (st == MPX_ERR_CANCELLED || strcmp(path, p->path) != 0)
    return true;
  MpxPhotoUpload up = {art, app, gfx};
  if (st == MPX_OK)
    mpx_artwork_make_room(app, gfx);
  if (st == MPX_OK)
    st = mpx_jpeg_decode_strips(&art->jpeg, plex->io_buf, len, w, h, art->rgba,
                                sizeof(art->rgba), cut ? MPX_ART_TILE_H : 0u,
                                mpx_artwork_photo_strip, &up);
  p->load = st == MPX_OK ? MPX_LOAD_READY : MPX_LOAD_FAILED;
  printf("MPX_PHOTO st=%d size=%ux%u tiles=%u bytes=%lu\n", (int)st, p->w, p->h,
         p->tiles, (unsigned long)len);
  return true;
}

/* A console with a disk keeps its pictures, each in one of so many places. What a
 * place holds begins with the hash of its picture. */
enum { MPX_ART_KEPT = 256, MPX_ART_KEPT_HEAD = 4 };
static inline void mpx_artwork_key(uint32_t hash, char out[12]) {
  snprintf(out, 12u, "art_%02x", (unsigned)(hash % MPX_ART_KEPT));
}

/* buf is as the disk has it, with the picture after MPX_ART_KEPT_HEAD. */
static inline bool mpx_artwork_kept(const MpxStorageHal *storage, uint32_t hash,
                                    uint8_t *buf, size_t cap, size_t *len) {
  char key[12];
  size_t n = 0u;
  mpx_artwork_key(hash, key);
  if (!storage->roomy ||
      storage->read_blob(storage->ctx, key, buf, cap, &n) != MPX_OK ||
      n <= MPX_ART_KEPT_HEAD || memcmp(buf, &hash, MPX_ART_KEPT_HEAD) != 0)
    return false;
  *len = n - MPX_ART_KEPT_HEAD;
  return true;
}

static inline void mpx_artwork_keep(const MpxStorageHal *storage, uint32_t hash,
                                    uint8_t *buf, size_t len) {
  char key[12];
  if (!storage->roomy)
    return;
  mpx_artwork_key(hash, key);
  memcpy(buf, &hash, MPX_ART_KEPT_HEAD);
  (void)storage->write_blob(storage->ctx, key, buf, len + MPX_ART_KEPT_HEAD);
}

static inline void mpx_artwork_drop(const MpxStorageHal *storage, uint32_t hash) {
  char key[12];
  mpx_artwork_key(hash, key);
  (void)storage->delete_blob(storage->ctx, key);
}

static inline void mpx_artwork_forget(const MpxStorageHal *storage) {
  for (uint32_t i = 0u; storage->roomy && i < MPX_ART_KEPT; ++i)
    mpx_artwork_drop(storage, i);
}

/* Decodes what st says has come for want, and uploads it. False when it is no
 * picture, which is not worth keeping. */
static inline bool mpx_artwork_put(MpxConsoleArtwork *art, MpxApp *app,
                                   const MpxGfxHal *gfx, const MpxArtWant *want,
                                   MpxStatus st, const uint8_t *data, size_t len);

/* What the frame before asked for, from the disk, before the network is up. False
 * when nothing of it is there. */
static inline bool mpx_artwork_put_kept(MpxConsoleArtwork *art, MpxApp *app,
                                        const MpxGfxHal *gfx,
                                        const MpxStorageHal *storage,
                                        uint8_t *buf, size_t cap) {
  bool any = false;
  for (size_t i = 0u; i < app->want_count && gfx->upload_texture != NULL; ++i) {
    const MpxArtWant want = app->wants[i];
    size_t len = 0u;
    if (mpx_artwork_kept(storage, want.hash, buf, cap, &len)) {
      if (!mpx_artwork_put(art, app, gfx, &want, MPX_OK, buf + MPX_ART_KEPT_HEAD,
                           len))
        mpx_artwork_drop(storage, want.hash);
      any = true;
    }
  }
  return any;
}

/* Playback takes priority: only a paused picture or the row under the controls
 * waits for artwork. Reuses the client's response buffer between its requests. */
static inline void mpx_artwork_step(MpxConsoleArtwork *art, MpxApp *app,
                                    MpxPlexClient *plex, const MpxGfxHal *gfx,
                                    const MpxStorageHal *storage) {
  if (gfx->upload_texture != NULL && mpx_artwork_photo(art, app, plex, gfx))
    return;
  if (app->want_count == 0u || gfx->upload_texture == NULL ||
      (app->screen == MPX_SCREEN_PLAYER && app->hud < MPX_HUD_EPISODES))
    return;
  /* Drawing another frame while this waits rewrites the list. */
  const MpxArtWant want = app->wants[0];
  app->want_count = 0u;
  uint8_t *data = plex->io_buf + MPX_ART_KEPT_HEAD;
  size_t len = 0u;
  MpxStatus st = (size_t)want.w * want.h * 4u > sizeof(art->rgba) ? MPX_ERR_CAPACITY
                                                                  : MPX_OK;
  const bool kept = st == MPX_OK && mpx_artwork_kept(storage, want.hash, plex->io_buf,
                                                    plex->io_cap, &len);
  if (st == MPX_OK && !kept)
    st = mpx_plex_fetch_artwork(plex, want.path, want.form, want.w, want.h, data,
                                plex->io_cap - MPX_ART_KEPT_HEAD, &len);
  if (st == MPX_ERR_CANCELLED)
    return;
  const bool whole = mpx_artwork_put(art, app, gfx, &want, st, data, len);
  if (whole && !kept)
    mpx_artwork_keep(storage, want.hash, plex->io_buf, len);
  else if (!whole && kept)
    mpx_artwork_drop(storage, want.hash);
}

static inline bool mpx_artwork_put(MpxConsoleArtwork *art, MpxApp *app,
                                   const MpxGfxHal *gfx, const MpxArtWant *asked,
                                   MpxStatus st, const uint8_t *data, size_t len) {
  const MpxArtWant want = *asked;
  uint32_t w = 0u, h = 0u;
  bool dark = false, clear = false, whole = false;
  if (st == MPX_OK && (want.form == MPX_ART_TITLE || want.form == MPX_ART_CHANNEL)) {
    st = mpx_png_decode_rgba(data, len, art->rgba, sizeof(art->rgba),
                             want.w, want.h, &w, &h);
    whole = st == MPX_OK;
    const size_t pixels = st == MPX_OK ? (size_t)w * h : 0u;
    for (size_t i = 0u; i < pixels && !clear; ++i)
      clear = art->rgba[i * 4u + 3u] < 128u;
    /* A dark square is a logo with its own ground. */
    dark = pixels > 0u && (clear || want.form == MPX_ART_TITLE) &&
           !mpx_artwork_reads(art->rgba, pixels);
    if (dark && want.form == MPX_ART_TITLE)
      st = MPX_ERR_UNSUPPORTED;
    if (st == MPX_OK && app->tier == MPX_TIER_4)
      mpx_artwork_ground(art->rgba, pixels,
                         dark ? MPX_COLOR_TEXT_PRIMARY_RGBA8
                              : MPX_COLOR_SURFACE2_RGBA8);
  } else if (st == MPX_OK) {
    st = mpx_jpeg_decode_rgba(&art->jpeg, data, len, art->rgba, want.w,
                              want.h, &w, &h);
    whole = st == MPX_OK;
  }
  MpxArtSlot *slot = mpx_artwork_slot(app, gfx);
  if (slot == NULL)
    return whole;
  if (st == MPX_OK) {
    st = mpx_artwork_upload(app, gfx, slot,
                            MPX_APP_ART_FIRST_ID + (uint32_t)(slot - app->art), w,
                            h, art->rgba);
  }
  /* A picture that failed is remembered, so it is not asked for every frame. */
  slot->hash = want.hash;
  slot->ready = st == MPX_OK;
  slot->dark = dark;
  slot->clear = clear;
  slot->w = (uint16_t)w;
  slot->h = (uint16_t)h;
  slot->ready_ms = app->now_ms;
  slot->rgb = slot->ready ? mpx_artwork_average(art->rgba, (size_t)w * h) : 0u;
  slot->used_frame = app->perf.frame_index;
  ++*(slot->ready ? &art->loaded : &art->failed);
  printf("MPX_ART loaded=%u failed=%u\n", art->loaded, art->failed);
  return whole;
}

#endif
