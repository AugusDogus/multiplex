/*
 * Portable MpxDrawList -> PowerVR2 quad translator.
 * Clean-room MIT C11 implementation (zero malloc).
 */
#include "dreamcast_pvr.h"

#include <string.h>

enum {
  /* One shadow corner per ratio i / DC_SHADOW_RATIOS of solid radius to the
   * whole falloff radius, each with a one-texel gap. */
  DC_SHADOW_DIM = 32,
  DC_SHADOW_RATIOS = 15,
  DC_SHADOW_PITCH = DC_SHADOW_DIM + 1,
  DC_WHITE_X = 1 + DC_SHADOW_RATIOS * DC_SHADOW_PITCH,
  DC_GLYPH_Y = DC_SHADOW_DIM + 3,
  /* 1^2 + 2^2 + ... + MPX_DC_MAX_RADIUS^2 */
  DC_CORNER_BYTES =
      MPX_DC_MAX_RADIUS * (MPX_DC_MAX_RADIUS + 1) * (2 * MPX_DC_MAX_RADIUS + 1) / 6
};

/* Q4 signed distance to a quarter circle, per radius, from the outer corner.
 * Clamped to int8_t, which covers every stroke up to 7 px. */
static int8_t g_corner_q4[DC_CORNER_BYTES];

typedef struct DcBox {
  int32_t x0, y0, x1, y1;
} DcBox;

typedef struct DcPaint {
  MpxColor tl, tr, bl, br;
  uint8_t texture;
  float u0, v0, u1, v1;
} DcPaint;

/* Coverage of the fill and the border at one pixel (0..255 each). */
typedef struct DcCoverage {
  uint8_t fill, border;
} DcCoverage;

typedef struct DcShape {
  DcBox box;
  int32_t radius, stroke;
  uint8_t corners;
} DcShape;

static uint32_t dc_isqrt(uint32_t n) {
  uint32_t res = 0u;
  uint32_t bit = UINT32_C(1) << 30;
  while (bit > n) {
    bit >>= 2;
  }
  while (bit != 0u) {
    if (n >= res + bit) {
      n -= res + bit;
      res = (res >> 1) + bit;
    } else {
      res >>= 1;
    }
    bit >>= 2;
  }
  return res;
}

static size_t dc_corner_offset(int32_t radius) {
  return (size_t)((radius - 1) * radius * (2 * radius - 1) / 6);
}

static void dc_init_corners(void) {
  for (int32_t r = 1; r <= MPX_DC_MAX_RADIUS; ++r) {
    int8_t *row = &g_corner_q4[dc_corner_offset(r)];
    for (int32_t y = 0; y < r; ++y) {
      for (int32_t x = 0; x < r; ++x) {
        uint32_t ox = (uint32_t)(2 * r - (2 * x + 1)) * 8u;
        uint32_t oy = (uint32_t)(2 * r - (2 * y + 1)) * 8u;
        int32_t d = (int32_t)dc_isqrt(ox * ox + oy * oy) - r * 16;
        row[y * r + x] = (int8_t)(d < -128 ? -128 : (d > 127 ? 127 : d));
      }
    }
  }
}

static uint8_t dc_coverage(int32_t d_q4) {
  if (d_q4 <= -8) {
    return 255u;
  }
  return d_q4 >= 8 ? 0u : (uint8_t)(((8 - d_q4) * 255 + 8) / 16);
}

uint16_t mpx_dc_texture_dim(uint16_t size) {
  uint16_t dim = 8u;
  while (dim < size && dim <= MPX_DC_TEX_DIM_MAX) {
    dim = (uint16_t)(dim * 2u);
  }
  return size == 0u || dim > MPX_DC_TEX_DIM_MAX ? 0u : dim;
}

MpxStatus mpx_dc_quads_init(MpxDcQuadList *q,
                            uint8_t sheet[MPX_DC_SHEET_W * MPX_DC_SHEET_H]) {
  if (q == NULL || sheet == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(q, 0, sizeof(*q));
  memset(sheet, 0, (size_t)MPX_DC_SHEET_W * MPX_DC_SHEET_H);
  dc_init_corners();

  /* Radial smoothstep falloff around the top-left texel. */
  for (int32_t ratio = 0; ratio < DC_SHADOW_RATIOS; ++ratio) {
    int32_t solid = ratio * 256 / DC_SHADOW_RATIOS;
    for (int32_t y = 0; y < DC_SHADOW_DIM; ++y) {
      for (int32_t x = 0; x < DC_SHADOW_DIM; ++x) {
        uint32_t cx = 2u * (uint32_t)x + 1u, cy = 2u * (uint32_t)y + 1u;
        int32_t d =
            (int32_t)(dc_isqrt((cx * cx + cy * cy) << 14) / DC_SHADOW_DIM);
        int32_t t = 256 - (d - solid) * 256 / (256 - solid);
        t = t < 0 ? 0 : (t > 256 ? 256 : t);
        int32_t a = (t * t * (768 - 2 * t)) >> 16;
        sheet[(y + 1) * MPX_DC_SHEET_W + 1 + ratio * DC_SHADOW_PITCH + x] =
            (uint8_t)(a > 255 ? 255 : a);
      }
    }
  }
  for (uint32_t y = 1u; y < 4u; ++y) {
    memset(&sheet[y * MPX_DC_SHEET_W + DC_WHITE_X], 255, 3u);
  }

  const uint8_t *src = mpx_font_atlas_pixels();
  uint32_t pen_x = 1u, pen_y = DC_GLYPH_Y, row_h = 0u;
  size_t face_count = 0u;
  for (unsigned px = 0u; px <= UINT8_MAX; ++px) {
    const MpxFontFace *face = mpx_font_atlas_select((uint8_t)px, 1u, NULL);
    size_t f = 0u;
    while (f < face_count && q->faces[f] != face) {
      ++f;
    }
    if (f < face_count) {
      continue;
    }
    if (face == NULL || face_count == MPX_DC_SHEET_FACES) {
      return MPX_ERR_CAPACITY;
    }
    q->faces[face_count++] = face;
    for (size_t i = 0u; i < MPX_FONT_GLYPH_COUNT; ++i) {
      const MpxFontGlyph *g = &face->glyphs[i];
      if (pen_x + g->width + 1u > MPX_DC_SHEET_W) {
        pen_x = 1u;
        pen_y += row_h + 1u;
        row_h = 0u;
      }
      if (pen_y + g->height + 1u > MPX_DC_SHEET_H) {
        return MPX_ERR_CAPACITY;
      }
      for (uint32_t y = 0u; y < g->height; ++y) {
        memcpy(&sheet[(pen_y + y) * MPX_DC_SHEET_W + pen_x],
               src + g->offset + (size_t)y * g->width, g->width);
      }
      q->glyphs[f][i] = (MpxDcGlyphPos){(uint16_t)pen_x, (uint16_t)pen_y};
      pen_x += g->width + 1u;
      row_h = g->height > row_h ? g->height : row_h;
    }
  }
  q->textures[MPX_DC_TEX_SHEET] = (MpxDcTexture){
      true, 0u, MPX_DC_SHEET_W, MPX_DC_SHEET_H, MPX_DC_SHEET_W, MPX_DC_SHEET_H};
  q->textures[MPX_DC_TEX_CJK] = (MpxDcTexture){
      true, 0u, MPX_DC_CJK_DIM, MPX_DC_CJK_DIM, MPX_DC_CJK_DIM, MPX_DC_CJK_DIM};
  /* The last frame may still be drawing while this one is put together. */
  q->cjk.safe = 1u;
  /* A new page fills in over a few frames, and none of them is late. */
  q->cjk.most = 8u;
  return MPX_OK;
}

static DcBox dc_box(MpxRect r) {
  return (DcBox){r.x, r.y, (int32_t)r.x + r.w, (int32_t)r.y + r.h};
}

static DcBox dc_intersect(DcBox a, DcBox b) {
  return (DcBox){a.x0 > b.x0 ? a.x0 : b.x0, a.y0 > b.y0 ? a.y0 : b.y0,
                 a.x1 < b.x1 ? a.x1 : b.x1, a.y1 < b.y1 ? a.y1 : b.y1};
}

static bool dc_empty(DcBox b) { return b.x0 >= b.x1 || b.y0 >= b.y1; }

static DcPaint dc_gradient(MpxColor tl, MpxColor tr, MpxColor bl, MpxColor br) {
  const float u = (DC_WHITE_X + 1.5f) / MPX_DC_SHEET_W;
  const float v = 2.5f / MPX_DC_SHEET_H;
  return (DcPaint){tl, tr, bl, br, MPX_DC_TEX_SHEET, u, v, u, v};
}

static DcPaint dc_solid(MpxColor c) { return dc_gradient(c, c, c, c); }

static MpxColor dc_lerp(MpxColor a, MpxColor b, int32_t at, int32_t extent) {
  if (a == b || at == 0) {
    return a;
  }
  MpxColor out = 0u;
  for (unsigned shift = 0u; shift < 32u; shift += 8u) {
    int32_t av = (int32_t)((a >> shift) & 255u);
    int32_t bv = (int32_t)((b >> shift) & 255u);
    int32_t v = (av * (extent - at) + bv * at + extent / 2) / extent;
    out |= (MpxColor)v << shift;
  }
  return out;
}

/* Packed RGBA8888 with extra coverage -> PVR packed ARGB8888. The shifts are
 * an exact rounded division by 255; the SH-4 divides in software. */
static uint32_t dc_argb(MpxColor c, uint32_t cov) {
  uint32_t a = (c & 255u) * cov + 128u;
  return (c >> 8) | (((a + (a >> 8)) >> 8) << 24);
}

/* Emits part of box after clipping. Colors and UVs are interpolated over the
 * whole box, so neighboring parts agree along shared edges. */
static void dc_emit(MpxDcQuadList *q, const DcPaint *p, DcBox box, DcBox part,
                    uint32_t cov, DcBox clip) {
  DcBox r = dc_intersect(part, clip);
  if (dc_empty(r) || cov == 0u ||
      ((p->tl | p->tr | p->bl | p->br) & 255u) == 0u) {
    return;
  }
  if (q->quad_count == MPX_DC_MAX_QUADS) {
    q->quads_dropped += 1u;
    return;
  }
  int32_t w = box.x1 - box.x0, h = box.y1 - box.y0;
  int32_t xs[2] = {r.x0 - box.x0, r.x1 - box.x0};
  int32_t ys[2] = {r.y0 - box.y0, r.y1 - box.y0};
  MpxDcQuad *out = &q->quads[q->quad_count++];
  out->x0 = (int16_t)r.x0;
  out->y0 = (int16_t)r.y0;
  out->x1 = (int16_t)r.x1;
  out->y1 = (int16_t)r.y1;
  out->u0 = out->u1 = p->u0;
  out->v0 = out->v1 = p->v0;
  if (p->u0 != p->u1 || p->v0 != p->v1) {
    float du = (p->u1 - p->u0) / (float)w, dv = (p->v1 - p->v0) / (float)h;
    out->u0 += du * (float)xs[0];
    out->u1 += du * (float)xs[1];
    out->v0 += dv * (float)ys[0];
    out->v1 += dv * (float)ys[1];
  }
  out->texture = p->texture;
  if (p->tl == p->tr && p->tl == p->bl && p->tl == p->br) {
    out->argb[0] = out->argb[1] = out->argb[2] = out->argb[3] =
        dc_argb(p->tl, cov);
    return;
  }
  for (int i = 0; i < 4; ++i) {
    MpxColor top = dc_lerp(p->tl, p->tr, xs[i & 1], w);
    MpxColor bottom = dc_lerp(p->bl, p->br, xs[i & 1], w);
    out->argb[i] = dc_argb(dc_lerp(top, bottom, ys[i >> 1], h), cov);
  }
}

/* Coverage at (x, y) measured from the nearest corner of the shape. */
static DcCoverage dc_corner_coverage(int32_t radius, int32_t stroke, int32_t x,
                                     int32_t y) {
  int32_t d = -(x < y ? x : y) * 16 - 8;
  if (x < radius && y < radius) {
    int32_t arc = g_corner_q4[dc_corner_offset(radius) + (size_t)(y * radius + x)];
    d = arc > d ? arc : d;
  }
  uint8_t outer = dc_coverage(d);
  if (stroke == 0) {
    return (DcCoverage){outer, 0u};
  }
  uint8_t inner = dc_coverage(d + stroke * 16);
  return (DcCoverage){inner, (uint8_t)(outer > inner ? outer - inner : 0)};
}

/* Runs of equal coverage from a vertical edge toward the center. The last run
 * extends to the center, where both halves of a row always agree. */
typedef struct DcRuns {
  size_t count;
  int32_t start[UINT8_MAX + 2];
  DcCoverage cov[UINT8_MAX + 2];
} DcRuns;

static void dc_build_runs(DcRuns *runs, int32_t radius, int32_t stroke,
                          int32_t band, int32_t half, int32_t y) {
  runs->count = 0u;
  for (int32_t x = 0; x <= band && x < half; ++x) {
    DcCoverage cov = dc_corner_coverage(radius, stroke, x, y);
    size_t n = runs->count;
    if (n == 0u || cov.fill != runs->cov[n - 1u].fill ||
        cov.border != runs->cov[n - 1u].border) {
      runs->start[n] = x;
      runs->cov[n] = cov;
      runs->count = n + 1u;
    }
  }
}

static void dc_emit_run(MpxDcQuadList *q, const DcShape *s, const DcPaint *fill,
                        const DcPaint *border, DcBox run, DcCoverage cov,
                        DcBox clip) {
  dc_emit(q, fill, s->box, run, cov.fill, clip);
  if (border != NULL) {
    dc_emit(q, border, s->box, run, cov.border, clip);
  }
}

/* left and right may be the same runs: the right half is mirrored. */
static void dc_emit_rows(MpxDcQuadList *q, const DcShape *s,
                         const DcPaint *fill, const DcPaint *border,
                         const DcRuns *left, const DcRuns *right, int32_t y0,
                         int32_t y1, DcBox clip) {
  DcBox run = {0, s->box.y0 + y0, 0, s->box.y0 + y1};
  if (run.y0 >= run.y1 || run.y1 <= clip.y0 || run.y0 >= clip.y1) {
    return;
  }
  for (size_t i = 0u; i + 1u < left->count; ++i) {
    run.x0 = s->box.x0 + left->start[i];
    run.x1 = s->box.x0 + left->start[i + 1u];
    dc_emit_run(q, s, fill, border, run, left->cov[i], clip);
  }
  for (size_t i = 0u; i + 1u < right->count; ++i) {
    run.x0 = s->box.x1 - right->start[i + 1u];
    run.x1 = s->box.x1 - right->start[i];
    dc_emit_run(q, s, fill, border, run, right->cov[i], clip);
  }
  run.x0 = s->box.x0 + left->start[left->count - 1u];
  run.x1 = s->box.x1 - right->start[right->count - 1u];
  dc_emit_run(q, s, fill, border, run, left->cov[left->count - 1u], clip);
}

/* Fills a rounded shape and its optional border as runs of equal coverage.
 * Everything between the corner bands collapses into single quads. Only
 * borderless shapes may leave corners square. */
static void dc_emit_shape(MpxDcQuadList *q, DcShape s, const DcPaint *fill,
                          const DcPaint *border, DcBox clip) {
  if (dc_empty(dc_intersect(s.box, clip))) {
    return;
  }
  int32_t w = s.box.x1 - s.box.x0, h = s.box.y1 - s.box.y0;
  int32_t limit = (w < h ? w : h) / 2;
  int32_t radius = s.radius < limit ? s.radius : limit;
  radius = radius < MPX_DC_MAX_RADIUS ? radius : MPX_DC_MAX_RADIUS;
  int32_t band = radius > s.stroke ? radius : s.stroke;
  int32_t half_w = (w + 1) / 2, half_h = (h + 1) / 2;
  static const uint8_t top_mask = MPX_CORNER_TL | MPX_CORNER_TR;
  static const uint8_t bottom_mask = MPX_CORNER_BL | MPX_CORNER_BR;
  int32_t top = s.stroke > 0 || (s.corners & top_mask) != 0u ? band : 0;
  int32_t bottom = s.stroke > 0 || (s.corners & bottom_mask) != 0u ? band : 0;
  static const DcRuns square = {.count = 1u, .cov = {{255u, 0u}}};
  static DcRuns runs;

  for (int32_t y = 0; y < band && y < half_h; ++y) {
    dc_build_runs(&runs, radius, s.stroke, band, half_w, y);
    if (y < top) {
      dc_emit_rows(q, &s, fill, border,
                   (s.corners & MPX_CORNER_TL) != 0u ? &runs : &square,
                   (s.corners & MPX_CORNER_TR) != 0u ? &runs : &square, y,
                   y + 1, clip);
    }
    if (y < bottom && h - 1 - y != y) {
      dc_emit_rows(q, &s, fill, border,
                   (s.corners & MPX_CORNER_BL) != 0u ? &runs : &square,
                   (s.corners & MPX_CORNER_BR) != 0u ? &runs : &square,
                   h - 1 - y, h - y, clip);
    }
  }
  if (top < h - bottom) {
    dc_build_runs(&runs, radius, s.stroke, band, half_w, band);
    dc_emit_rows(q, &s, fill, border, &runs, &runs, top, h - bottom, clip);
  }
}

static void dc_emit_rect(MpxDcQuadList *q, const MpxDrawCmd *cmd,
                         MpxColor border, int32_t radius, DcBox clip) {
  DcPaint fill = dc_solid(cmd->color);
  DcPaint edge = dc_solid(border);
  bool has_border = cmd->stroke_px > 0u && (border & 255u) != 0u;
  if (radius == 0 && cmd->stroke_px > 0u) {
    has_border = true; /* a square stroke always insets the fill */
  }
  DcShape s = {dc_box(cmd->rect), radius, has_border ? cmd->stroke_px : 0,
               MPX_CORNER_ALL};
  dc_emit_shape(q, s, &fill, has_border ? &edge : NULL, clip);
}

/* The draw list already expanded the rect by spread, so the falloff reaches
 * zero on an outer corner of radius + spread. */
static void dc_emit_shadow(MpxDcQuadList *q, const MpxDrawCmd *cmd,
                           DcBox clip) {
  DcBox r = dc_box(cmd->rect);
  int32_t w = r.x1 - r.x0, h = r.y1 - r.y0;
  int32_t limit = (w < h ? w : h) / 2;
  int32_t spread = cmd->data.shadow_rect.spread_px;
  spread = spread < 1 ? 1 : spread;
  int32_t outer = cmd->data.shadow_rect.radius_px + spread;
  outer = outer < limit ? outer : limit;
  if (outer < 1) {
    return;
  }
  int32_t solid = outer > spread ? outer - spread : 0;
  int32_t ratio = (solid * DC_SHADOW_RATIOS + outer / 2) / outer;
  ratio = ratio < DC_SHADOW_RATIOS ? ratio : DC_SHADOW_RATIOS - 1;
  const float mask_x = (float)(1 + ratio * DC_SHADOW_PITCH);
  const float near_u = (mask_x + 0.5f) / MPX_DC_SHEET_W;
  const float far_u = (mask_x + DC_SHADOW_DIM) / MPX_DC_SHEET_W;
  const float near_v = 1.5f / MPX_DC_SHEET_H;
  const float far_v = (float)(1 + DC_SHADOW_DIM) / MPX_DC_SHEET_H;
  const int32_t xs[4] = {r.x0, r.x0 + outer, r.x1 - outer, r.x1};
  const int32_t ys[4] = {r.y0, r.y0 + outer, r.y1 - outer, r.y1};
  const float us[4] = {far_u, near_u, near_u, far_u};
  const float vs[4] = {far_v, near_v, near_v, far_v};
  for (int i = 0; i < 9; ++i) {
    int cx = i % 3, cy = i / 3;
    DcPaint p = dc_solid(cmd->color);
    if (i != 4) {
      p.u0 = us[cx];
      p.u1 = us[cx + 1];
      p.v0 = vs[cy];
      p.v1 = vs[cy + 1];
    }
    DcBox part = {xs[cx], ys[cy], xs[cx + 1], ys[cy + 1]};
    dc_emit(q, &p, part, part, 255u, clip);
  }
}

static uint8_t dc_find_texture(const MpxDcQuadList *q, uint32_t id) {
  for (uint8_t i = MPX_DC_TEX_ART; i < MPX_DC_TEX_FALLBACK; ++i) {
    if (q->textures[i].in_use && q->textures[i].texture_id == id) {
      return i;
    }
  }
  /* Same placeholder selection as cinema_fallback_rgb in mpx_fb_render.c. */
  return (uint8_t)(MPX_DC_TEX_FALLBACK +
                   (id >= 1000u ? 8u + ((id - 1000u) & 7u) : (id & 7u)));
}

/* object-fit: cover, composed with the draw list's clipped UV sub-range.
 * Full-bleed heroes crop toward the top to keep faces framed. */
static DcPaint dc_image(const MpxDcQuadList *q, const MpxDrawCmd *cmd) {
  float u0 = cmd->data.texture_quad.u0_q12 / 4096.0f;
  float u1 = cmd->data.texture_quad.u1_q12 / 4096.0f;
  float v0 = cmd->data.texture_quad.v0_q12 / 4096.0f;
  float v1 = cmd->data.texture_quad.v1_q12 / 4096.0f;
  if (u1 <= u0) {
    u0 = 0.0f;
    u1 = 1.0f;
  }
  if (v1 <= v0) {
    v0 = 0.0f;
    v1 = 1.0f;
  }
  DcPaint p = dc_solid(cmd->color);
  p.texture = dc_find_texture(q, cmd->data.texture_quad.texture_id);
  const MpxDcTexture *t = &q->textures[p.texture];
  if (!t->in_use) {
    return dc_solid(cmd->color & ~UINT32_C(0xFF));
  }
  float span_u = 1.0f, span_v = 1.0f, off_u = 0.0f, off_v = 0.0f;
  if (p.texture < MPX_DC_TEX_FALLBACK) {
    float box = ((float)cmd->rect.w / (u1 - u0)) /
                ((float)cmd->rect.h / (v1 - v0));
    float image = (float)t->width / (float)t->height;
    if (image > box) {
      span_u = box / image;
      off_u = (1.0f - span_u) * 0.5f;
    } else {
      bool full_bleed = (cmd->flags & MPX_DRAW_FLAG_FULL_BLEED) != 0u;
      span_v = image / box;
      off_v = (1.0f - span_v) * (full_bleed ? 0.2f : 0.5f);
    }
  }
  float scale_u = (float)t->width / (float)t->tex_w;
  float scale_v = (float)t->height / (float)t->tex_h;
  p.u0 = (off_u + span_u * u0) * scale_u;
  p.u1 = (off_u + span_u * u1) * scale_u;
  p.v0 = (off_v + span_v * v0) * scale_v;
  p.v1 = (off_v + span_v * v1) * scale_v;
  return p;
}

uint32_t mpx_dc_twiddle(uint32_t x, uint32_t y) {
  uint32_t out = 0u;
  for (unsigned i = 0u; i < 10u; ++i) {
    out |= (y >> i & 1u) << (2u * i) | (x >> i & 1u) << (2u * i + 1u);
  }
  return out;
}

/* The cell of a letter, its texels in place. NULL leaves it to the box. */
static const MpxCjkCell *dc_cjk_cell(MpxDcQuadList *q, uint32_t cp, uint8_t px,
                                     uint32_t *x, uint32_t *y) {
  enum { ACROSS = MPX_DC_CJK_DIM / MPX_CJK_CELL };
  const MpxCjkInk *ink;
  if (q->store_cell == NULL) {
    return NULL;
  }
  const MpxCjkCell *cell = mpx_cjk_cell(&q->cjk, cp, px, &ink);
  if (cell == NULL || cell->key == 0u) {
    return cell; /* No room, or a later frame. */
  }
  const uint32_t index = (uint32_t)(cell - q->cjk.cells);
  *x = index % ACROSS * MPX_CJK_CELL;
  *y = index / ACROSS * MPX_CJK_CELL;
  if (ink != NULL) {
    static _Alignas(32) uint8_t texels[MPX_DC_CJK_CELL_BYTES];
    memset(texels, 0, sizeof(texels));
    for (uint32_t row = 0u; row < ink->height; ++row) {
      for (uint32_t col = 0u; col < ink->width; ++col) {
        const uint32_t at = mpx_dc_twiddle(col, row);
        const uint8_t four =
            (uint8_t)(mpx_cjk_alpha(ink->rows, ink->stride, col, row) / 17u);
        texels[at / 2u] |= (uint8_t)((at & 1u) != 0u ? four << 4 : four);
      }
    }
    q->store_cell(q->store_ctx, mpx_dc_twiddle(index % ACROSS, index / ACROSS),
                  texels);
  }
  return cell;
}

/* Tier 4 faces are always drawn 1:1, so glyph texels land on pixels. */
static void dc_emit_glyphs(MpxDcQuadList *q, const MpxDrawList *list,
                           const MpxDrawCmd *cmd, DcBox clip) {
  size_t offset = cmd->data.glyph_run.text_offset;
  size_t len = cmd->data.glyph_run.text_len;
  if (offset >= MPX_DRAWLIST_TEXT_ARENA) {
    return;
  }
  if (len > MPX_DRAWLIST_TEXT_ARENA - offset) {
    len = MPX_DRAWLIST_TEXT_ARENA - offset;
  }
  const char *text = &list->text_arena[offset];
  uint8_t px = cmd->data.glyph_run.font_size_px;
  const MpxFontFace *face = mpx_font_atlas_select(px, 1u, NULL);
  size_t f = 0u;
  while (f < MPX_DC_SHEET_FACES && q->faces[f] != face) {
    ++f;
  }
  if (f == MPX_DC_SHEET_FACES) {
    return;
  }
  DcBox box = dc_box(cmd->rect);
  DcBox vis = dc_intersect(box, clip);
  int32_t total = mpx_font_measure_text_px(text, len, px, 1u);
  int32_t pen = box.x0;
  if (cmd->data.glyph_run.align == (uint8_t)MPX_ALIGN_CENTER) {
    pen += (cmd->rect.w - total) / 2;
  } else if (cmd->data.glyph_run.align == (uint8_t)MPX_ALIGN_RIGHT) {
    pen += cmd->rect.w - total;
  }
  pen = pen < box.x0 ? box.x0 : pen;
  int32_t baseline = box.y0 +
                     (cmd->rect.h + (int32_t)face->cap_height) / 2 +
                     cmd->data.glyph_run.drop;

  const char *p = text;
  const char *end = text + len;
  DcPaint paint = dc_solid(cmd->color);
  while (p < end && pen < vis.x1) {
    const uint32_t cp = mpx_utf8_next(&p, end);
    size_t slot = mpx_font_atlas_slot(cp);
    const MpxFontGlyph *g = &face->glyphs[slot];
    MpxDcGlyphPos at = q->glyphs[f][slot];
    DcBox glyph;
    if (mpx_cjk_has(cp)) {
      const int32_t start = pen;
      uint32_t x = 0u, y = 0u;
      const MpxCjkCell *cell = dc_cjk_cell(q, cp, px, &x, &y);
      pen += mpx_cjk_advance(cp, px, true);
      if (cell != NULL) {
        glyph.x0 = start + cell->bearing_x;
        glyph.y0 = baseline + cell->bearing_y;
        glyph.x1 = glyph.x0 + cell->width;
        glyph.y1 = glyph.y0 + cell->height;
        if (dc_empty(glyph)) {
          continue;
        }
        DcPaint letter = dc_solid(cmd->color);
        letter.texture = MPX_DC_TEX_CJK;
        letter.u0 = (float)x / MPX_DC_CJK_DIM;
        letter.v0 = (float)y / MPX_DC_CJK_DIM;
        letter.u1 = (float)(x + cell->width) / MPX_DC_CJK_DIM;
        letter.v1 = (float)(y + cell->height) / MPX_DC_CJK_DIM;
        dc_emit(q, &letter, glyph, glyph, 255u, vis);
        continue;
      }
      /* The box, in the room the letter has. */
      pen -= g->advance_px;
    }
    glyph.x0 = pen + g->bearing_x;
    glyph.y0 = baseline + g->bearing_y;
    glyph.x1 = glyph.x0 + g->width;
    glyph.y1 = glyph.y0 + g->height;
    pen += g->advance_px;
    if (dc_empty(glyph)) {
      continue;
    }
    paint.u0 = (float)at.x / MPX_DC_SHEET_W;
    paint.v0 = (float)at.y / MPX_DC_SHEET_H;
    paint.u1 = (float)(at.x + g->width) / MPX_DC_SHEET_W;
    paint.v1 = (float)(at.y + g->height) / MPX_DC_SHEET_H;
    dc_emit(q, &paint, glyph, glyph, 255u, vis);
  }
}

/* The decoded picture, fitted inside the plane at its own aspect ratio. */
static void dc_emit_picture(MpxDcQuadList *q, const DcShape *plane,
                            DcBox clip) {
  const MpxDcTexture *t = &q->textures[MPX_DC_TEX_VIDEO];
  int32_t w = plane->box.x1 - plane->box.x0, h = plane->box.y1 - plane->box.y0;
  int32_t fit_w = w, fit_h = w * q->video_aspect_h / q->video_aspect_w;
  if (fit_h > h) {
    fit_h = h;
    fit_w = h * q->video_aspect_w / q->video_aspect_h;
  }
  DcShape s = *plane;
  s.box.x0 += (w - fit_w) / 2;
  s.box.y0 += (h - fit_h) / 2;
  s.box.x1 = s.box.x0 + fit_w;
  s.box.y1 = s.box.y0 + fit_h;
  /* Behind letterbox bars the picture never reaches the rounded corners. */
  s.radius = fit_w == w && fit_h == h ? plane->radius : 0;
  DcPaint picture = dc_solid(UINT32_C(0xFFFFFFFF));
  picture.texture = MPX_DC_TEX_VIDEO;
  picture.u1 = (float)t->width / (float)t->tex_w;
  picture.v1 = (float)t->height / (float)t->tex_h;
  picture.u0 = picture.v0 = 0.0f;
  dc_emit_shape(q, s, &picture, NULL, clip);
}

/* Without a picture the plane shows the same idle backdrop the software
 * renderer paints. */
static void dc_emit_video_plane(MpxDcQuadList *q, const MpxDrawCmd *cmd,
                                DcBox clip) {
  DcShape s = {dc_box(cmd->rect), cmd->data.video_plane.radius_px, 0,
               MPX_CORNER_ALL};
  DcPaint letterbox = dc_solid(cmd->data.video_plane.letterbox_color);
  dc_emit_shape(q, s, &letterbox, NULL, clip);
  if (q->textures[MPX_DC_TEX_VIDEO].in_use) {
    dc_emit_picture(q, &s, clip);
  } else {
    MpxDrawCmd idle = *cmd;
    idle.color = UINT32_C(0xFFFFFFFF);
    memset(&idle.data, 0, sizeof(idle.data));
    idle.data.texture_quad.texture_id = 1101u + cmd->data.video_plane.plane_id;
    DcPaint backdrop = dc_image(q, &idle);
    dc_emit_shape(q, s, &backdrop, NULL, clip);
  }
  q->video_planes += 1u;
}

MpxStatus mpx_dc_quads_append(MpxDcQuadList *q, const MpxDrawList *list) {
  if (q == NULL || list == NULL ||
      list->layout.viewport.w != MPX_DC_FB_WIDTH ||
      list->layout.viewport.h != MPX_DC_FB_HEIGHT) {
    return MPX_ERR_INVALID_ARG;
  }
  uint32_t dropped = q->quads_dropped;
  DcBox clips[MPX_MAX_CLIP_DEPTH + 1];
  int depth = 0;
  const int32_t pad = q->wide ? MPX_WIDE_PAD : 0;
  clips[0] = (DcBox){-pad, 0, MPX_DC_FB_WIDTH + pad, MPX_DC_FB_HEIGHT};
  for (size_t i = 0u; i < list->cmd_count; ++i) {
    MpxDrawCmd widened;
    const MpxDrawCmd *c = &list->cmds[i];
    if (q->wide) {
      widened = *c;
      widened.rect = mpx_wide_rect(c, MPX_DC_FB_WIDTH);
      c = &widened;
    }
    DcBox clip = clips[depth];
    switch ((MpxDrawCmdType)c->type) {
    case MPX_DRAW_FILL_RECT:
      dc_emit_rect(q, c, c->data.fill_rect.border_color, 0, clip);
      break;
    case MPX_DRAW_ROUND_RECT_9SLICE:
      dc_emit_rect(q, c, c->data.round_rect.border_color,
                   c->data.round_rect.radius_px, clip);
      break;
    case MPX_DRAW_TEXTURE_QUAD:
    case MPX_DRAW_GRADIENT_QUAD: {
      bool image = c->type == (uint8_t)MPX_DRAW_TEXTURE_QUAD;
      DcPaint paint =
          image ? dc_image(q, c)
                : dc_gradient(c->data.gradient_quad.color_tl,
                              c->data.gradient_quad.color_tr,
                              c->data.gradient_quad.color_bl,
                              c->data.gradient_quad.color_br);
      uint8_t corners = image ? c->data.texture_quad.corner_mask
                              : c->data.gradient_quad.corner_mask;
      DcShape s = {dc_box(c->rect),
                   image ? c->data.texture_quad.radius_px
                         : c->data.gradient_quad.radius_px,
                   0, corners != 0u ? corners : (uint8_t)MPX_CORNER_ALL};
      dc_emit_shape(q, s, &paint, NULL, clip);
      break;
    }
    case MPX_DRAW_SHADOW_RECT:
      dc_emit_shadow(q, c, clip);
      break;
    case MPX_DRAW_GLYPH_RUN:
      dc_emit_glyphs(q, list, c, clip);
      break;
    case MPX_DRAW_VIDEO_PLANE:
      dc_emit_video_plane(q, c, clip);
      break;
    case MPX_DRAW_CLIP_PUSH:
      if (depth < MPX_MAX_CLIP_DEPTH) {
        clips[++depth] = dc_intersect(clip, dc_box(c->rect));
      }
      break;
    case MPX_DRAW_CLIP_POP:
      if (depth > 0) {
        --depth;
      }
      break;
    }
  }
  return q->quads_dropped == dropped ? MPX_OK : MPX_ERR_CAPACITY;
}
