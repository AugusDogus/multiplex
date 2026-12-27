#ifndef MPX_CONSOLE_ARTWORK_H
#define MPX_CONSOLE_ARTWORK_H

#include "mpx_jpeg.h"
#include "mpx_plex.h"
#include "mpx_png.h"
#include <stdio.h>
#include <string.h>

/* Uploads the artwork the interface asked for while drawing, one picture per
 * frame, and drops what has gone longest unseen when textures run out. */

/* The largest picture any tier asks for: a 960x540 backdrop. SD consoles ask for
 * a 240x136 one at most and define this smaller. */
#ifndef MPX_ART_RGBA_BYTES
#define MPX_ART_RGBA_BYTES (960 * 540 * 4)
#endif

typedef struct MpxConsoleArtwork {
  MpxJpegWorkspace jpeg;
  uint8_t rgba[MPX_ART_RGBA_BYTES];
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

/* Playback takes priority: only a paused picture or the row under the controls
 * waits for artwork. Reuses the client's response buffer between its requests. */
static inline void mpx_artwork_step(MpxConsoleArtwork *art, MpxApp *app,
                                    MpxPlexClient *plex, const MpxGfxHal *gfx) {
  if (app->want_count == 0u || gfx->upload_texture == NULL ||
      (app->screen == MPX_SCREEN_PLAYER && app->hud < MPX_HUD_EPISODES))
    return;
  /* Drawing another frame while this waits rewrites the list. */
  const MpxArtWant want = app->wants[0];
  app->want_count = 0u;
  uint32_t w = 0u, h = 0u;
  size_t len = 0u;
  MpxStatus st = (size_t)want.w * want.h * 4u > sizeof(art->rgba)
                     ? MPX_ERR_CAPACITY
                     : mpx_plex_fetch_artwork(plex, want.path, want.logo, want.w,
                                              want.h, plex->io_buf, plex->io_cap,
                                              &len);
  if (st == MPX_ERR_CANCELLED)
    return;
  if (st == MPX_OK && want.logo) {
    st = mpx_png_decode_rgba(plex->io_buf, len, art->rgba, sizeof(art->rgba),
                             want.w, want.h, &w, &h);
    if (st == MPX_OK && !mpx_artwork_reads(art->rgba, (size_t)w * h))
      st = MPX_ERR_UNSUPPORTED;
  } else if (st == MPX_OK)
    st = mpx_jpeg_decode_rgba(&art->jpeg, plex->io_buf, len, art->rgba, want.w,
                              want.h, &w, &h);
  MpxArtSlot *slot = mpx_artwork_slot(app, gfx);
  if (slot == NULL)
    return;
  /* A full texture pool gives way one unseen picture at a time. */
  while (st == MPX_OK) {
    uint32_t id = MPX_APP_ART_FIRST_ID + (uint32_t)(slot - app->art);
    st = gfx->upload_texture(gfx->ctx, id, (uint16_t)w, (uint16_t)h, art->rgba,
                             (size_t)w * h * 4u);
    if (st != MPX_ERR_CAPACITY && st != MPX_ERR_BUFFER_TOO_SMALL)
      break;
    slot->hash = UINT32_MAX;
    slot->used_frame = app->perf.frame_index;
    MpxArtSlot *freed = NULL;
    for (size_t i = 0; i < mpx_app_art_slots(app->tier); ++i) {
      MpxArtSlot *other = &app->art[i];
      if (other != slot && other->ready &&
          other->used_frame + 2u < app->perf.frame_index &&
          (freed == NULL || other->used_frame < freed->used_frame))
        freed = other;
    }
    if (freed == NULL)
      break;
    if (gfx->destroy_texture != NULL)
      (void)gfx->destroy_texture(gfx->ctx, MPX_APP_ART_FIRST_ID +
                                               (uint32_t)(freed - app->art));
    memset(freed, 0, sizeof(*freed));
    st = MPX_OK;
  }
  /* A picture that failed is remembered, so it is not asked for every frame. */
  slot->hash = want.hash;
  slot->ready = st == MPX_OK;
  slot->w = (uint16_t)w;
  slot->h = (uint16_t)h;
  slot->ready_ms = app->now_ms;
  slot->rgb = slot->ready ? mpx_artwork_average(art->rgba, (size_t)w * h) : 0u;
  slot->used_frame = app->perf.frame_index;
  ++*(slot->ready ? &art->loaded : &art->failed);
  printf("MPX_ART loaded=%u failed=%u\n", art->loaded, art->failed);
}

#endif
