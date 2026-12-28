#ifndef MPX_DREAMCAST_PVR_H
#define MPX_DREAMCAST_PVR_H

/*
 * Portable MpxDrawList -> PowerVR2 quad translator (zero malloc, no KOS).
 *
 * The PVR has no pixel-accurate scissor (tile clipping is 32x32) and one
 * texture per polygon, so every quad is clipped here, and rounded corners are
 * emitted as per-row runs whose vertex alpha carries the exact anti-aliased
 * coverage of mpx_fb_render.c. Quads stay in submission order: the HAL sends
 * them as one presorted translucent list.
 */

#include "../shared/mpx_wide.h"
#include "mpx_core.h"
#include "mpx_font_atlas.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
  MPX_DC_FB_WIDTH = 640,
  MPX_DC_FB_HEIGHT = 480,
  MPX_DC_MAX_QUADS = 6144,
  MPX_DC_MAX_RADIUS = 60, /* A face in the cast row, with its outline. */
  /* 8-bit alpha sheet: glyphs, the shadow falloff and one opaque texel. */
  MPX_DC_SHEET_W = 512,
  MPX_DC_SHEET_H = 512,
  MPX_DC_SHEET_FACES = 3,
  /* Texture slots: the sheet, uploaded artwork, then placeholder art. */
  MPX_DC_TEX_SHEET = 0,
  MPX_DC_TEX_ART = 1,
  MPX_DC_ART_SLOTS = 32,
  MPX_DC_TEX_FALLBACK = MPX_DC_TEX_ART + MPX_DC_ART_SLOTS,
  /* mpx_fb_render.c placeholder palettes: 8 posters, then 8 backdrops. */
  MPX_DC_FALLBACK_SLOTS = 16,
  MPX_DC_TEX_VIDEO = MPX_DC_TEX_FALLBACK + MPX_DC_FALLBACK_SLOTS,
  /* 16 by 16 cells of 4-bit alpha, for the letters of mpx_cjk.h on screen. */
  MPX_DC_TEX_CJK = MPX_DC_TEX_VIDEO + 1,
  MPX_DC_CJK_DIM = 512,
  MPX_DC_CJK_CELL_BYTES = MPX_CJK_CELL * MPX_CJK_CELL / 2,
  MPX_DC_TEX_COUNT = MPX_DC_TEX_CJK + 1,
  MPX_DC_TEX_DIM_MAX = 256,
  /* The decoded picture sits in the top-left corner of this texture. */
  MPX_DC_VIDEO_TEX_W = 512,
  MPX_DC_VIDEO_TEX_H = 256
};

/* Exclusive x1/y1, normalized UVs, ARGB8888 corners in TL, TR, BL, BR order. */
typedef struct MpxDcQuad {
  int16_t x0, y0, x1, y1;
  float u0, v0, u1, v1;
  uint32_t argb[4];
  uint8_t texture;
} MpxDcQuad;

/* The image fills the top-left width x height of a tex_w x tex_h texture. */
typedef struct MpxDcTexture {
  bool in_use;
  uint32_t texture_id;
  uint16_t width, height, tex_w, tex_h;
} MpxDcTexture;

typedef struct MpxDcGlyphPos {
  uint16_t x, y;
} MpxDcGlyphPos;

/* Puts the twiddled texels of one cell in the texture, at cell times
 * MPX_DC_CJK_CELL_BYTES: a cell is one piece of a twiddled texture. */
typedef void (*MpxDcStoreCell)(void *ctx, uint32_t cell, const uint8_t *texels);

typedef struct MpxDcQuadList {
  MpxCjkSheet cjk;
  MpxDcStoreCell store_cell; /* NULL draws boxes. */
  void *store_ctx;
  MpxDcTexture textures[MPX_DC_TEX_COUNT];
  const MpxFontFace *faces[MPX_DC_SHEET_FACES];
  MpxDcGlyphPos glyphs[MPX_DC_SHEET_FACES][MPX_FONT_GLYPH_COUNT];
  uint32_t quads_dropped;
  uint32_t video_planes;
  uint16_t video_aspect_w, video_aspect_h; /* of the picture in TEX_VIDEO */
  bool wide; /* A 16:9 TV: quads go from -MPX_WIDE_PAD to 640 + MPX_WIDE_PAD. */
  size_t quad_count;
  MpxDcQuad quads[MPX_DC_MAX_QUADS];
} MpxDcQuadList;

/* Resets the translator and paints the alpha sheet. */
MpxStatus mpx_dc_quads_init(MpxDcQuadList *q,
                            uint8_t sheet[MPX_DC_SHEET_W * MPX_DC_SHEET_H]);

/* A cell's place in the texture, and where a pixel of it is among its texels, in
 * the order the PVR keeps them. */
uint32_t mpx_dc_twiddle(uint32_t x, uint32_t y);

/* Smallest valid PVR texture dimension (8..256) holding size, or 0. */
uint16_t mpx_dc_texture_dim(uint16_t size);

/* Appends the draw list. MPX_ERR_CAPACITY means quads were dropped. */
MpxStatus mpx_dc_quads_append(MpxDcQuadList *q, const MpxDrawList *list);

#ifdef __cplusplus
}
#endif

#endif /* MPX_DREAMCAST_PVR_H */
