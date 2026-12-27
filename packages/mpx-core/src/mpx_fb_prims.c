#include "mpx_fb_prims.h"
#include "mpx_fb_simd.h"

#include <string.h>

/*
 * The renderer's primitives, fast. Every pixel is the one that
 * tests/fb_reference.c works out the long way, whatever the CPU.
 *
 * Rows are drawn in spans. What depends only on the column is worked out once
 * for all rows, what depends on a corner only near corners. Colors are blended
 * as packed words, four at a time where there are vectors, else two channels
 * at a time in one integer.
 */

enum { SPAN = 256 };

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
enum { BIG_ENDIAN_CPU = 1 };
#else
enum { BIG_ENDIAN_CPU = 0 };
#endif

/* Where the channels lie in a pixel, and the alpha byte they all get. A picture
 * to lay over a video blends alpha like a color, always from 255, and so keeps
 * how much of itself covers the video. */
typedef struct FbWords {
  uint8_t r, g, b, a;
  uint32_t opaque; /* What every pixel gets on top of, */
  uint32_t colors; /* these bits of what is drawn. */
  uint32_t whole;  /* 255 in the alpha byte. */
} FbWords;

static FbWords words_of(const MpxFbTarget *t) {
  FbWords f = {16u, 8u, 0u, 24u, UINT32_C(0xFF000000), 0u, 0u};
  if (t->format == MPX_FB_PIX_RGBA8888) {
    f = (FbWords){24u, 16u, 8u, 0u, UINT32_C(0xFF), 0u, 0u};
  } else if (t->format != MPX_FB_PIX_ARGB8888) {
    f.r = 0u;
    f.b = 16u;
    if (t->format == MPX_FB_PIX_PS2_ABGR8888) {
      f.opaque = UINT32_C(0x80000000);
    }
  }
  f.whole = UINT32_C(0xFF) << f.a;
  f.colors = ~f.whole;
  if (t->format == MPX_FB_PIX_ABGR8888_OVER_VIDEO) {
    f.opaque = 0u;
    f.colors = UINT32_MAX;
  }
  return f;
}

static inline uint32_t word(FbWords f, uint32_t r, uint32_t g, uint32_t b,
                            uint32_t a) {
  return r << f.r | g << f.g | b << f.b | a << f.a;
}

static inline uint32_t color_word(FbWords f, MpxColor c) {
  return word(f, c >> 24, c >> 16 & 0xFFu, c >> 8 & 0xFFu, 255u);
}

static inline uint8_t clamp_u8(int32_t v) {
  return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

static inline uint32_t *pixel_at(const MpxFbTarget *t, int32_t x, int32_t y) {
  return &t->pixels[(size_t)y * t->stride_px + (size_t)x];
}

/* ---- Spans ---------------------------------------------------------------- */

/* (a * b + 127) / 255 for bytes. GCC 16 for the Xbox 360 crashes on a loop with
 * the division. */
static inline uint32_t mul_u8(uint32_t a, uint32_t b) {
  const uint32_t x = a * b + 128u;
  return (x + ((x - 1u) >> 8)) >> 8;
}

/* (top * a + under * (255 - a) + 127) / 255 for all four bytes. */
static inline uint32_t mix_word(uint32_t top, uint32_t under, uint32_t a) {
  const uint32_t pair = UINT32_C(0x00FF00FF), half = UINT32_C(0x007F007F);
  const uint32_t one = UINT32_C(0x00010001), inv = 255u - a;
  uint32_t lo = (top & pair) * a + (under & pair) * inv + half;
  uint32_t hi = (top >> 8 & pair) * a + (under >> 8 & pair) * inv + half;
  lo = (lo + one + (lo >> 8 & pair)) >> 8 & pair;
  hi = (hi + one + (hi >> 8 & pair)) & ~pair;
  return lo | hi;
}

static void fill(uint32_t *out, int32_t n, uint32_t value) {
#ifdef MPX_FB_SIMD
  for (; n > 0 && ((uintptr_t)out & 15u) != 0u; --n) {
    *out++ = value;
  }
  const Fb8 v = fb8_words(value);
  for (; n >= 4; n -= 4, out += 4) {
    fb8_store(out, v);
  }
#endif
  for (; n > 0; --n) {
    *out++ = value;
  }
}

/* One color, equally opaque everywhere. Its alpha byte is 255. */
static void blend_flat(uint32_t *out, int32_t n, uint32_t color, uint32_t a,
                       FbWords f) {
  if (a == 0u) {
    return;
  }
  if (a == 255u) {
    fill(out, n, (color & f.colors) | f.opaque);
    return;
  }
#ifdef MPX_FB_SIMD
  for (; n > 0 && ((uintptr_t)out & 15u) != 0u; --n, ++out) {
    *out = (mix_word(color, *out, a) & f.colors) | f.opaque;
  }
  const Fb16 top = fb16_add(
      fb16_mul(fb16_lo(fb8_words(color)), fb16_set((uint16_t)a)),
      fb16_set(127u));
  const Fb16 inv = fb16_set((uint16_t)(255u - a));
  const Fb8 colors = fb8_words(f.colors), opaque = fb8_words(f.opaque);
  for (; n >= 4; n -= 4, out += 4) {
    const Fb8 under = fb8_load(out);
    const Fb8 mixed = fb8_pack(
        fb16_div255(fb16_add(top, fb16_mul(fb16_lo(under), inv))),
        fb16_div255(fb16_add(top, fb16_mul(fb16_hi(under), inv))));
    fb8_store(out, fb8_or(fb8_and(mixed, colors), opaque));
  }
#endif
  for (; n > 0; --n, ++out) {
    *out = (mix_word(color, *out, a) & f.colors) | f.opaque;
  }
}

/* One color, with an alpha for each pixel. */
static void blend_mask(uint32_t *out, int32_t n, uint32_t color,
                       const uint8_t *alpha, FbWords f) {
  const uint32_t solid = (color & f.colors) | f.opaque;
  int32_t i = 0;
#ifdef MPX_FB_SIMD
  const Fb16 top = fb16_lo(fb8_words(color));
  const Fb8 colors = fb8_words(f.colors), opaque = fb8_words(f.opaque);
  for (; i + 4 <= n; i += 4) {
    uint32_t four;
    memcpy(&four, alpha + i, sizeof(four));
    if (four == 0u) {
      continue;
    }
    if (four == UINT32_MAX) {
      fb8_store(out + i, fb8_words(solid));
      continue;
    }
    Fb8 a = fb8_words(four);
    a = fb8_zip_lo(a, a);
    a = fb8_zip_lo(a, a);
    const Fb8 under = fb8_load(out + i);
    const Fb8 mixed = fb8_pack(fb16_mix(top, fb16_lo(under), fb16_lo(a)),
                               fb16_mix(top, fb16_hi(under), fb16_hi(a)));
    fb8_store(out + i, fb8_or(fb8_and(mixed, colors), opaque));
  }
#endif
  for (; i < n; ++i) {
    if (alpha[i] == 255u) {
      out[i] = solid;
    } else if (alpha[i] != 0u) {
      out[i] = (mix_word(color, out[i], alpha[i]) & f.colors) | f.opaque;
    }
  }
}

/* A color for each pixel, equally opaque everywhere. */
static void blend_even(uint32_t *out, int32_t n, const uint32_t *src,
                       uint32_t a, FbWords f) {
  int32_t i = 0;
  if (a == 0u) {
    return;
  }
#ifdef MPX_FB_SIMD
  const Fb16 va = fb16_set((uint16_t)a);
  const Fb8 whole = fb8_words(f.whole);
  const Fb8 colors = fb8_words(f.colors), opaque = fb8_words(f.opaque);
  for (; i + 4 <= n; i += 4) {
    Fb8 top = fb8_or(fb8_load(src + i), whole);
    if (a != 255u) {
      const Fb8 under = fb8_load(out + i);
      top = fb8_pack(fb16_mix(fb16_lo(top), fb16_lo(under), va),
                     fb16_mix(fb16_hi(top), fb16_hi(under), va));
    }
    fb8_store(out + i, fb8_or(fb8_and(top, colors), opaque));
  }
#endif
  for (; i < n; ++i) {
    const uint32_t whole = src[i] | f.whole;
    const uint32_t top = a == 255u ? whole : mix_word(whole, out[i], a);
    out[i] = (top & f.colors) | f.opaque;
  }
}

/* A color for each pixel, with its alpha in the alpha byte. */
static void blend_words(uint32_t *out, int32_t n, const uint32_t *src,
                        FbWords f) {
  int32_t i = 0;
#ifdef MPX_FB_SIMD
  if (f.a == 24u) {
    const Fb8 colors = fb8_words(f.colors), opaque = fb8_words(f.opaque);
    const Fb8 whole = fb8_words(f.whole);
    for (; i + 4 <= n; i += 4) {
      const Fb8 top = fb8_load(src + i), under = fb8_load(out + i);
      const Fb16 lo = fb16_alpha(fb16_lo(top)), hi = fb16_alpha(fb16_hi(top));
      const Fb8 color = fb8_or(top, whole);
      const Fb8 mixed = fb8_pack(fb16_mix(fb16_lo(color), fb16_lo(under), lo),
                                 fb16_mix(fb16_hi(color), fb16_hi(under), hi));
      fb8_store(out + i, fb8_or(fb8_and(mixed, colors), opaque));
    }
  }
#endif
  for (; i < n; ++i) {
    const uint32_t a = src[i] >> f.a & 0xFFu;
    if (a != 0u) {
      out[i] = (mix_word(src[i] | f.whole, out[i], a) & f.colors) | f.opaque;
    }
  }
}

/* Multiplies the alpha bytes by even, and by each pixel's coverage unless that
 * is NULL. */
static void scale_alpha(uint32_t *px, int32_t n, uint32_t even,
                        const uint8_t *coverage, FbWords f) {
  for (int32_t i = 0; i < n; ++i) {
    uint32_t a = px[i] >> f.a & 0xFFu;
    if (even != 255u) {
      a = mul_u8(a, even);
    }
    if (coverage != NULL && coverage[i] != 255u) {
      a = mul_u8(a, coverage[i]);
    }
    px[i] = (px[i] & f.colors) | a << f.a;
  }
}

/* ---- Rounded corners ------------------------------------------------------ */

uint32_t mpx_fb_isqrt(uint32_t n) {
  uint32_t res = 0u, bit = UINT32_C(1) << 30;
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

typedef struct FbBox {
  int32_t w, h, radius;
  uint8_t corners;
} FbBox;

static FbBox box(int32_t w, int32_t h, int32_t radius, uint8_t corners) {
  FbBox b = {w, h, radius, corners};
  b.radius = b.radius > w / 2 ? w / 2 : b.radius;
  b.radius = b.radius > h / 2 ? h / 2 : b.radius;
  return b;
}

static inline bool has_corner(const FbBox *b, int32_t dy) {
  return b->radius > 0 && (dy < b->radius || dy >= b->h - b->radius);
}

/* A corner pixel this far from the circle's middle, in half pixels. Only those
 * the edge runs through need the root. */
static inline uint8_t corner_coverage(int32_t ox2, int32_t oy2,
                                      int32_t radius) {
  const uint32_t x = (uint32_t)ox2 * 8u, y = (uint32_t)oy2 * 8u;
  const uint32_t square = x * x + y * y;
  const uint32_t outside = (uint32_t)radius * 16u + 8u;
  const uint32_t inside = (uint32_t)radius * 16u - 7u;
  if (square >= outside * outside) {
    return 0u;
  }
  if (square < inside * inside) {
    return 255u;
  }
  return mpx_fb_coverage((int32_t)mpx_fb_isqrt(square) - radius * 16);
}

/* Coverage of n pixels of a row from column dx on. */
static void cover_row(const FbBox *b, int32_t dy, int32_t dx, int32_t n,
                      uint8_t *out) {
  memset(out, 255, (size_t)n);
  if (!has_corner(b, dy)) {
    return;
  }
  const int32_t radius = b->radius, end = dx + n;
  const bool bottom = dy * 2 + 1 >= b->h;
  const int32_t oy2 = bottom ? dy * 2 + 1 - (b->h - radius) * 2
                             : radius * 2 - (dy * 2 + 1);
  if (oy2 <= 0) {
    return;
  }
  if ((b->corners & (bottom ? MPX_CORNER_BL : MPX_CORNER_TL)) != 0) {
    for (int32_t x = dx; x < end && x < radius; ++x) {
      const uint8_t c = corner_coverage(radius * 2 - (x * 2 + 1), oy2, radius);
      if (c == 255u) {
        break;
      }
      out[x - dx] = c;
    }
  }
  if ((b->corners & (bottom ? MPX_CORNER_BR : MPX_CORNER_TR)) != 0) {
    const int32_t from = b->w - radius;
    for (int32_t x = end - 1; x >= dx && x >= from; --x) {
      const uint8_t c = corner_coverage(x * 2 + 1 - from * 2, oy2, radius);
      if (c == 255u) {
        break;
      }
      out[x - dx] = c;
    }
  }
}

/* Integer Q4 signed distance to a rounded box (16 units = 1 pixel). */
int32_t mpx_fb_round_box_q4(int32_t dx, int32_t dy, int32_t w, int32_t h,
                            int32_t radius, uint8_t corners) {
  const FbBox b = box(w, h, radius, corners);
  if (b.radius <= 0) {
    return -16;
  }
  const bool right = dx * 2 + 1 >= w, bottom = dy * 2 + 1 >= h;
  const int bit = bottom ? (right ? MPX_CORNER_BR : MPX_CORNER_BL)
                         : (right ? MPX_CORNER_TR : MPX_CORNER_TL);
  if ((corners & bit) == 0) {
    return -16;
  }
  const int32_t rad = b.radius;
  const int32_t ox2 = right ? dx * 2 + 1 - (w - rad) * 2 : rad * 2 - (dx * 2 + 1);
  const int32_t oy2 =
      bottom ? dy * 2 + 1 - (h - rad) * 2 : rad * 2 - (dy * 2 + 1);
  if (ox2 <= 0 && oy2 <= 0) {
    return -16 * rad;
  }
  if (ox2 <= 0 || oy2 <= 0) {
    return ((ox2 > oy2 ? ox2 : oy2) - rad * 2) * 8;
  }
  const uint32_t x = (uint32_t)ox2 * 8u, y = (uint32_t)oy2 * 8u;
  return (int32_t)mpx_fb_isqrt(x * x + y * y) - rad * 16;
}

/* ---- Rectangles ----------------------------------------------------------- */

void mpx_fb_clear(const MpxFbTarget *t, FbRectI32 area, MpxColor color) {
  const FbWords f = words_of(t);
  for (int32_t y = area.y0; y < area.y1; ++y) {
    fill(pixel_at(t, area.x0, y), area.x1 - area.x0,
         (color_word(f, color) & f.colors) | f.opaque);
  }
}

/* An outline around the fill. The interface has none, so this is not fast. */
static void outlined_rect(const MpxFbTarget *t, FbRectI32 rc, FbRectI32 vis,
                          MpxColor inside, MpxColor border, int32_t stroke,
                          int32_t radius) {
  const FbWords f = words_of(t);
  const int32_t w = rc.x1 - rc.x0, h = rc.y1 - rc.y0;
  const uint32_t fa = inside & 0xFFu, ba = border & 0xFFu;
  const uint32_t fill_word = color_word(f, inside);
  const uint32_t border_word = color_word(f, border);
  for (int32_t y = vis.y0; y < vis.y1; ++y) {
    const int32_t dy = y - rc.y0;
    for (int32_t x = vis.x0; x < vis.x1; ++x) {
      const int32_t dx = x - rc.x0;
      const int32_t ex = dx < w - 1 - dx ? dx : w - 1 - dx;
      const int32_t ey = dy < h - 1 - dy ? dy : h - 1 - dy;
      const int32_t edge = ex < ey ? ex : ey;
      uint32_t outer = 255u, inner = edge < stroke ? 0u : 255u;
      if (radius > 0 && !(dy >= radius && dy < h - radius && ex >= stroke)) {
        int32_t d = mpx_fb_round_box_q4(dx, dy, w, h, radius, MPX_CORNER_ALL);
        d = -edge * 16 - 8 > d ? -edge * 16 - 8 : d;
        outer = mpx_fb_coverage(d);
        inner = ba > 0u ? mpx_fb_coverage(d + stroke * 16) : outer;
      }
      uint32_t *out = pixel_at(t, x, y);
      if (outer == 0u) {
        continue;
      }
      if (radius > 0 && ba == 0u) {
        blend_flat(out, 1, fill_word, mul_u8(fa, outer), f);
        continue;
      }
      blend_flat(out, 1, fill_word, mul_u8(fa, inner), f);
      blend_flat(out, 1, border_word,
                 mul_u8(ba, outer > inner ? outer - inner : 0u), f);
    }
  }
}

void mpx_fb_round_rect(const MpxFbTarget *t, FbRectI32 rc, FbRectI32 clip,
                       MpxColor color, MpxColor border, int32_t stroke_px,
                       int32_t radius_px) {
  const FbRectI32 vis = rect_intersect(rc, clip);
  if (vis.x0 >= vis.x1 || vis.y0 >= vis.y1) {
    return;
  }
  if (stroke_px > 0) {
    outlined_rect(t, rc, vis, color, border, stroke_px, radius_px);
    return;
  }
  const FbWords f = words_of(t);
  const uint32_t a = color & 0xFFu, top = color_word(f, color);
  const FbBox b =
      box(rc.x1 - rc.x0, rc.y1 - rc.y0, radius_px, MPX_CORNER_ALL);
  for (int32_t y = vis.y0; y < vis.y1; ++y) {
    if (!has_corner(&b, y - rc.y0)) {
      blend_flat(pixel_at(t, vis.x0, y), vis.x1 - vis.x0, top, a, f);
      continue;
    }
    for (int32_t x = vis.x0; x < vis.x1; x += SPAN) {
      const int32_t n = vis.x1 - x < SPAN ? vis.x1 - x : SPAN;
      uint8_t alpha[SPAN];
      cover_row(&b, y - rc.y0, x - rc.x0, n, alpha);
      if (a != 255u) {
        for (int32_t i = 0; i < n; ++i) {
          alpha[i] = (uint8_t)mul_u8(a, alpha[i]);
        }
      }
      blend_mask(pixel_at(t, x, y), n, top, alpha, f);
    }
  }
}

void mpx_fb_mask_row(const MpxFbTarget *t, int32_t x, int32_t y, int32_t n,
                     MpxColor color, const uint8_t *mask) {
  const FbWords f = words_of(t);
  const uint32_t a = color & 0xFFu, top = color_word(f, color);
  if (a == 255u) {
    blend_mask(pixel_at(t, x, y), n, top, mask, f);
    return;
  }
  for (int32_t at = 0; at < n; at += SPAN) {
    uint8_t alpha[SPAN];
    const int32_t part = n - at < SPAN ? n - at : SPAN;
    for (int32_t i = 0; i < part; ++i) {
      alpha[i] = (uint8_t)mul_u8(a, mask[at + i]);
    }
    blend_mask(pixel_at(t, x + at, y), part, top, alpha, f);
  }
}

/* ---- Glow ----------------------------------------------------------------- */

typedef struct FbGlow {
  int32_t w, h; /* of the box the glow surrounds */
  int32_t radius, spread;
  uint32_t alpha;
} FbGlow;

static uint8_t glow_alpha(const FbGlow *g, int32_t dx, int32_t dy) {
  const int32_t spread_q4 = g->spread * 16;
  int32_t d_q4;
  if (dx >= 0 && dx < g->w && dy >= 0 && dy < g->h) {
    d_q4 = mpx_fb_round_box_q4(dx, dy, g->w, g->h, g->radius, MPX_CORNER_ALL);
  } else {
    const int32_t ox = dx < 0 ? -dx : dx >= g->w ? dx - g->w + 1 : 0;
    const int32_t oy = dy < 0 ? -dy : dy >= g->h ? dy - g->h + 1 : 0;
    d_q4 = (int32_t)mpx_fb_isqrt((uint32_t)(ox * ox + oy * oy) * 256u);
  }
  if (d_q4 >= spread_q4) {
    return 0u;
  }
  const int32_t t_q8 =
      d_q4 <= 0 ? 256 : ((spread_q4 - d_q4) * 256) / spread_q4;
  const int32_t falloff = (t_q8 * t_q8 * (768 - 2 * t_q8)) >> 16;
  return (uint8_t)((g->alpha * (uint32_t)falloff) >> 8);
}

void mpx_fb_shadow(const MpxFbTarget *t, FbRectI32 rc, FbRectI32 clip,
                   MpxColor color, int32_t radius_px, int32_t spread_px) {
  const FbRectI32 vis = rect_intersect(rc, clip);
  if (vis.x0 >= vis.x1 || vis.y0 >= vis.y1 || (color & 0xFFu) == 0u) {
    return;
  }
  const FbWords f = words_of(t);
  const uint32_t top = color_word(f, color);
  FbGlow g = {.radius = radius_px, .spread = spread_px < 1 ? 1 : spread_px,
              .alpha = color & 0xFFu};
  g.w = rc.x1 - rc.x0 - g.spread * 2;
  g.h = rc.y1 - rc.y0 - g.spread * 2;
  g.w = g.w < 2 ? 2 : g.w;
  g.h = g.h < 2 ? 2 : g.h;
  /* It varies only this far in from each side. */
  const FbBox inner = box(g.w, g.h, radius_px < 0 ? 0 : radius_px, 0u);
  const int32_t rim = g.spread + inner.radius;
  const int32_t left = rc.x0 + rim, right = rc.x0 + g.spread + g.w - inner.radius;
  uint8_t alpha[SPAN];
  bool kept = false; /* alpha holds a row beside the straight sides. */
  const bool narrow = vis.x1 - vis.x0 <= SPAN;
  for (int32_t y = vis.y0; y < vis.y1; ++y) {
    const int32_t dy = y - rc.y0 - g.spread;
    const bool straight = dy >= inner.radius && dy < g.h - inner.radius;
    for (int32_t x = vis.x0; x < vis.x1;) {
      const int32_t dx = x - rc.x0 - g.spread;
      if (x >= left && x < right) {
        const int32_t to = right < vis.x1 ? right : vis.x1;
        if (to - x > 8 && !narrow) {
          blend_flat(pixel_at(t, x, y), to - x, top, glow_alpha(&g, dx, dy), f);
          x = to;
          continue;
        }
      }
      int32_t to = x < left && left < vis.x1 && !narrow ? left : vis.x1;
      to = to - x > SPAN ? x + SPAN : to;
      if (!(narrow && straight && kept)) {
        for (int32_t i = x; i < to; ++i) {
          const bool same = i > left && i < right && i > x;
          alpha[i - x] = same ? alpha[i - x - 1]
                              : glow_alpha(&g, i - rc.x0 - g.spread, dy);
        }
        kept = straight;
      }
      blend_mask(pixel_at(t, x, y), to - x, top, alpha, f);
      x = to;
    }
  }
}

/* ---- Gradients ------------------------------------------------------------ */

typedef struct FbChannels {
  int32_t r, g, b, a;
} FbChannels;

static FbChannels channels(MpxColor c) {
  return (FbChannels){(int32_t)(c >> 24), (int32_t)(c >> 16 & 0xFFu),
                      (int32_t)(c >> 8 & 0xFFu), (int32_t)(c & 0xFFu)};
}

/* From a to b by at / 256. */
static FbChannels between(FbChannels a, FbChannels b, int32_t at) {
  const int32_t back = 256 - at;
  return (FbChannels){(a.r * back + b.r * at) >> 8, (a.g * back + b.g * at) >> 8,
                      (a.b * back + b.b * at) >> 8, (a.a * back + b.a * at) >> 8};
}

static uint32_t dithered(FbWords f, FbChannels c, int32_t x, int32_t y) {
  const int32_t d = mpx_fb_dither(x, y);
  return word(f, clamp_u8(c.r + d), clamp_u8(c.g + d), clamp_u8(c.b + d),
              (uint32_t)c.a);
}

#ifdef MPX_FB_SIMD
/* Dither for two pixels from x on, and nothing for their alpha. */
static Fb16 dither_pair(FbWords f, int32_t x, int32_t y) {
  uint16_t lanes[8];
  const int32_t skip = BIG_ENDIAN_CPU ? 3 - f.a / 8 : f.a / 8;
  for (int32_t i = 0; i < 8; ++i) {
    lanes[i] =
        i % 4 == skip ? 0u : (uint16_t)(int16_t)mpx_fb_dither(x + i / 4, y);
  }
  return fb16_load(lanes);
}
#endif

/* ramp() for CPUs without vectors, and for the end of a row. */
static void ramp_words(uint32_t *out, int32_t n, const uint16_t *at,
                       FbChannels left, FbChannels right, int32_t x, int32_t y,
                       FbWords f) {
  const uint32_t pair = UINT32_C(0x00FF00FF);
  if (left.r == right.r && left.g == right.g && left.b == right.b) {
    /* Only the alpha changes, so the dither repeats every four pixels. */
    uint32_t colors[4];
    left.a <<= 8;
    const int32_t way = right.a - (left.a >> 8);
    for (int32_t i = 0; i < 4; ++i) {
      colors[i] = dithered(f, (FbChannels){left.r, left.g, left.b, 0}, x + i, y);
    }
    for (int32_t i = 0; i < n; ++i) {
      out[i] = colors[i & 3] | (uint32_t)((left.a + way * at[i]) >> 8) << f.a;
    }
    return;
  }
  const uint32_t from = word(f, (uint32_t)left.r, (uint32_t)left.g,
                             (uint32_t)left.b, (uint32_t)left.a);
  const uint32_t to = word(f, (uint32_t)right.r, (uint32_t)right.g,
                           (uint32_t)right.b, (uint32_t)right.a);
  const uint32_t from_lo = from & pair, from_hi = from >> 8 & pair;
  const uint32_t to_lo = to & pair, to_hi = to >> 8 & pair;
  uint32_t last = UINT32_MAX, color = 0u;
  for (int32_t i = 0; i < n; ++i) {
    if (at[i] != last) {
      last = at[i];
      const uint32_t back = 256u - last;
      color = ((from_lo * back + to_lo * last) >> 8 & pair) |
              ((from_hi * back + to_hi * last) & ~pair);
    }
    const int32_t d = mpx_fb_dither(x + i, y);
    out[i] = word(f, clamp_u8((int32_t)(color >> f.r & 0xFFu) + d),
                  clamp_u8((int32_t)(color >> f.g & 0xFFu) + d),
                  clamp_u8((int32_t)(color >> f.b & 0xFFu) + d),
                  color >> f.a & 0xFFu);
  }
}

/* n pixels across from left to right, at[i] / 256 of the way. */
static void ramp(uint32_t *out, int32_t n, const uint16_t *at, FbChannels left,
                 FbChannels right, int32_t x, int32_t y, FbWords f) {
  int32_t i = 0;
#ifdef MPX_FB_SIMD
  const Fb16 from = fb16_lo(fb8_words(word(f, (uint32_t)left.r, (uint32_t)left.g,
                                           (uint32_t)left.b, (uint32_t)left.a)));
  const Fb16 to = fb16_lo(fb8_words(word(f, (uint32_t)right.r, (uint32_t)right.g,
                                         (uint32_t)right.b, (uint32_t)right.a)));
  const Fb16 base = fb16_mul(from, fb16_set(256u)), way = fb16_sub(to, from);
  const Fb16 d0 = dither_pair(f, x, y), d1 = dither_pair(f, x + 2, y);
  for (; i + 8 <= n; i += 8) {
    const Fb16 eight = fb16_load(at + i);
    const Fb16 lo = fb16_zip_lo(eight, eight), hi = fb16_zip_hi(eight, eight);
    const Fb16 v0 = fb16_shr8(fb16_add(base, fb16_mul(way, fb16_zip_lo(lo, lo))));
    const Fb16 v1 = fb16_shr8(fb16_add(base, fb16_mul(way, fb16_zip_hi(lo, lo))));
    const Fb16 v2 = fb16_shr8(fb16_add(base, fb16_mul(way, fb16_zip_lo(hi, hi))));
    const Fb16 v3 = fb16_shr8(fb16_add(base, fb16_mul(way, fb16_zip_hi(hi, hi))));
    fb8_store(out + i, fb8_pack(fb16_add(v0, d0), fb16_add(v1, d1)));
    fb8_store(out + i + 4, fb8_pack(fb16_add(v2, d0), fb16_add(v3, d1)));
  }
#endif
  ramp_words(out + i, n - i, at + i, left, right, x + i, y, f);
}

void mpx_fb_gradient(const MpxFbTarget *t, FbRectI32 rc, FbRectI32 clip,
                     const MpxDrawCmd *cmd, int32_t radius_px) {
  const FbRectI32 vis = rect_intersect(rc, clip);
  if (vis.x0 >= vis.x1 || vis.y0 >= vis.y1) {
    return;
  }
  const FbWords f = words_of(t);
  const int32_t w = rc.x1 - rc.x0, h = rc.y1 - rc.y0;
  const FbChannels tl = channels(cmd->data.gradient_quad.color_tl);
  const FbChannels tr = channels(cmd->data.gradient_quad.color_tr);
  const FbChannels bl = channels(cmd->data.gradient_quad.color_bl);
  const FbChannels br = channels(cmd->data.gradient_quad.color_br);
  const uint8_t corners = cmd->data.gradient_quad.corner_mask;
  const FbBox b =
      box(w, h, radius_px, corners != 0u ? corners : (uint8_t)MPX_CORNER_ALL);
  /* Most fades run straight down. */
  const bool down = memcmp(&tl, &tr, sizeof(tl)) == 0 &&
                    memcmp(&bl, &br, sizeof(bl)) == 0;
  const int32_t across = w > 1 ? w - 1 : 1, along = h > 1 ? h - 1 : 1;
  for (int32_t x = vis.x0; x < vis.x1; x += SPAN) {
    const int32_t n = vis.x1 - x < SPAN ? vis.x1 - x : SPAN;
    uint16_t at[SPAN];
    uint32_t px[SPAN];
    uint8_t coverage[SPAN];
    int32_t step = ((x - rc.x0) * 256) / across;
    int32_t rest = ((x - rc.x0) * 256) % across;
    for (int32_t i = 0; !down && i < n; ++i) {
      at[i] = (uint16_t)step;
      for (rest += 256; rest >= across; rest -= across) {
        step++;
      }
    }
    for (int32_t y = vis.y0; y < vis.y1; ++y) {
      const int32_t dy = y - rc.y0, part = (dy * 256) / along;
      const FbChannels left = between(tl, bl, part);
      const FbChannels right = down ? left : between(tr, br, part);
      const bool corner = has_corner(&b, dy);
      const bool even = left.a == right.a; /* The same alpha throughout. */
      if (even && left.a == 0) {
        continue;
      }
      if (down) {
        /* The dither repeats every four pixels. */
        for (int32_t i = 0; i < 4; ++i) {
          px[i] = dithered(f, left, x + i, y);
        }
        for (int32_t i = 4; i < n; i *= 2) {
          memcpy(px + i, px, (size_t)(n - i < i ? n - i : i) * sizeof(*px));
        }
      } else {
        ramp(px, n, at, left, right, x, y, f);
      }
      uint32_t *out = pixel_at(t, x, y);
      if (corner) {
        cover_row(&b, dy, x - rc.x0, n, coverage);
        scale_alpha(px, n, 255u, coverage, f);
        blend_words(out, n, px, f);
      } else if (even) {
        blend_even(out, n, px, (uint32_t)left.a, f);
      } else {
        blend_words(out, n, px, f);
      }
    }
  }
}

/* ---- Artwork -------------------------------------------------------------- */

void mpx_fb_cinema_rgb(uint32_t tex_id, int32_t u_q8, int32_t v_q8, int32_t x,
                       int32_t y, uint8_t *r, uint8_t *g, uint8_t *b) {
  static const uint8_t k_pal[8][6] = {
      /* top_r, top_g, top_b, bot_r, bot_g, bot_b */
      {22, 34, 58, 8, 12, 22},   /* Deep Cobalt Cinema */
      {48, 24, 34, 14, 10, 14},  /* Burgundy Noir */
      {20, 44, 48, 8, 14, 18},   /* Teal Sci-Fi */
      {52, 38, 22, 16, 12, 10},  /* Warm Amber Film */
      {34, 28, 52, 12, 10, 18},  /* Indigo Dusk */
      {26, 46, 36, 10, 16, 14},  /* Emerald Mist */
      {46, 32, 30, 14, 10, 10},  /* Copper Twilight */
      {28, 36, 44, 10, 12, 16}   /* Slate Horizon */
  };
  bool is_backdrop = tex_id >= 1000u;
  uint32_t key = is_backdrop ? (tex_id - 1000u) : tex_id;
  const uint8_t *p = k_pal[key & 7u];

  int32_t iv = 256 - v_q8;
  int32_t cr = (p[0] * iv + p[3] * v_q8) >> 8;
  int32_t cg = (p[1] * iv + p[4] * v_q8) >> 8;
  int32_t cb = (p[2] * iv + p[5] * v_q8) >> 8;

  /* Subtle off-center cinema rim light bloom */
  int32_t lx = is_backdrop ? 176 : 128;
  int32_t ly = is_backdrop ? 96 : 88;
  int32_t dx = u_q8 - lx;
  int32_t dy = v_q8 - ly;
  int32_t d2 = (dx * dx + dy * dy) >> 6;
  int32_t glow = d2 < 256 ? (256 - d2) : 0;
  glow = (glow * glow) >> 8;
  cr += (glow * (p[0] + 38)) >> 8;
  cg += (glow * (p[1] + 34)) >> 8;
  cb += (glow * (p[2] + 32)) >> 8;

  /* Subtle dark vignette on poster edges */
  if (!is_backdrop) {
    int32_t vx = (u_q8 - 128);
    int32_t vy = (v_q8 - 128);
    int32_t v2 = (vx * vx + vy * vy) >> 7;
    int32_t vig = 256 - (v2 > 110 ? 110 : v2);
    cr = (cr * vig) >> 8;
    cg = (cg * vig) >> 8;
    cb = (cb * vig) >> 8;
  }

  const int32_t dither = mpx_fb_dither(x, y);
  *r = clamp_u8(cr + dither);
  *g = clamp_u8(cg + dither);
  *b = clamp_u8(cb + dither);
}

/* Aspect-preserving object-fit: cover, combined with the part of the tile that
 * a shelf's edge left over, so nothing is squashed or stretched. */
FbTexSpan mpx_fb_cover(const MpxDrawCmd *cmd, const MpxFbTexSlot *slot,
                       int32_t w, int32_t h) {
  int64_t u0 = cmd->data.texture_quad.u0_q12, u1 = cmd->data.texture_quad.u1_q12;
  int64_t v0 = cmd->data.texture_quad.v0_q12, v1 = cmd->data.texture_quad.v1_q12;
  if (u1 <= u0) {
    u0 = 0;
    u1 = 4096;
  }
  if (v1 <= v0) {
    v0 = 0;
    v1 = 4096;
  }
  const int64_t du = u1 - u0, dv = v1 - v0;
  int64_t full_w = ((int64_t)w * 4096 + du / 2) / du;
  int64_t full_h = ((int64_t)h * 4096 + dv / 2) / dv;
  full_w = full_w < 1 ? 1 : full_w;
  full_h = full_h < 1 ? 1 : full_h;
  const int64_t tw = slot->width, th = slot->height;
  int64_t cu0 = 0, cu = 4096, cv0 = 0, cv = 4096;
  if (tw * full_h > th * full_w) {
    /* Wider than the tile: keep the height, crop the sides. */
    cu = (4096 * th * full_w) / (tw * full_h);
    cu = cu < 1 ? 1 : cu;
    cu0 = (4096 - cu) / 2;
  } else if (th * full_w > tw * full_h) {
    /* Taller: crop above and below. A backdrop keeps more of its top, where
     * the faces are. */
    cv = (4096 * tw * full_h) / (th * full_w);
    cv = cv < 1 ? 1 : cv;
    cv0 = (cmd->flags & MPX_DRAW_FLAG_FULL_BLEED) != 0u
              ? ((4096 - cv) * 20) / 100
              : (4096 - cv) / 2;
  }
  const int64_t eu0 = cu0 + (cu * u0) / 4096, eu1 = cu0 + (cu * u1) / 4096;
  const int64_t ev0 = cv0 + (cv * v0) / 4096, ev1 = cv0 + (cv * v1) / 4096;
  return (FbTexSpan){(eu0 * tw * 256) / 4096, ((eu1 - eu0) * tw * 256) / 4096,
                     (ev0 * th * 256) / 4096, ((ev1 - ev0) * th * 256) / 4096};
}

/* Texels are R, G, B, A in memory. */
static inline uint32_t texel(const uint8_t *row, uint32_t x, FbWords f) {
  uint32_t p;
  memcpy(&p, row + (size_t)x * 4u, sizeof(p));
  if (BIG_ENDIAN_CPU) {
    return f.a == 24u && f.r == 16u
               ? p >> 8 | p << 24
               : word(f, p >> 24, p >> 16 & 0xFFu, p >> 8 & 0xFFu, p & 0xFFu);
  }
  if (f.a == 24u) {
    return f.r == 0u ? p
                     : (p & UINT32_C(0xFF00FF00)) | (p & 0xFFu) << 16 |
                           (p >> 16 & 0xFFu);
  }
  return word(f, p & 0xFFu, p >> 8 & 0xFFu, p >> 16 & 0xFFu, p >> 24);
}

/* The four texels around each pixel of a span, for one pair of source rows. */
typedef struct FbTexels {
  uint32_t top[2][SPAN], bottom[2][SPAN];
} FbTexels;

/* Bilinear, with weights in 1/256 that always add up to 256. */
static void sample(uint32_t *out, int32_t n, const FbTexels *q,
                   const uint16_t *fx, uint32_t fy) {
  const uint32_t pair = UINT32_C(0x00FF00FF), half = UINT32_C(0x00800080);
  int32_t i = 0;
#ifdef MPX_FB_SIMD
  const Fb16 whole = fb16_set(256u), round = fb16_set(128u);
  const Fb16 vy = fb16_set((uint16_t)fy), viy = fb16_set((uint16_t)(256u - fy));
  for (; i + 8 <= n; i += 8) {
    const Fb16 x1 = fb16_load(fx + i), x0 = fb16_sub(whole, x1);
    /* 256 * 256 does not fit a lane, but then that row is all there is. */
    const Fb16 w00 = fy == 0u ? x0 : fb16_shr8(fb16_mul(x0, viy));
    const Fb16 w10 = fy == 0u ? x1 : fb16_shr8(fb16_mul(x1, viy));
    const Fb16 w01 = fb16_shr8(fb16_mul(x0, vy));
    const Fb16 w11 = fb16_sub(whole, fb16_add(fb16_add(w00, w10), w01));
    for (int32_t k = 0; k < 2; ++k) {
      const int32_t at = i + k * 4;
      const Fb8 p00 = fb8_load(q->top[0] + at), p10 = fb8_load(q->top[1] + at);
#define FOUR(w) (k == 0 ? fb16_zip_lo(w, w) : fb16_zip_hi(w, w))
      const Fb16 a = FOUR(w00), b = FOUR(w10);
      Fb16 lo = fb16_add(fb16_mul(fb16_lo(p00), fb16_zip_lo(a, a)),
                         fb16_mul(fb16_lo(p10), fb16_zip_lo(b, b)));
      Fb16 hi = fb16_add(fb16_mul(fb16_hi(p00), fb16_zip_hi(a, a)),
                         fb16_mul(fb16_hi(p10), fb16_zip_hi(b, b)));
      if (fy != 0u) {
        const Fb8 p01 = fb8_load(q->bottom[0] + at);
        const Fb8 p11 = fb8_load(q->bottom[1] + at);
        const Fb16 c = FOUR(w01), d = FOUR(w11);
        lo = fb16_add(lo, fb16_add(fb16_mul(fb16_lo(p01), fb16_zip_lo(c, c)),
                                   fb16_mul(fb16_lo(p11), fb16_zip_lo(d, d))));
        hi = fb16_add(hi, fb16_add(fb16_mul(fb16_hi(p01), fb16_zip_hi(c, c)),
                                   fb16_mul(fb16_hi(p11), fb16_zip_hi(d, d))));
      }
#undef FOUR
      fb8_store(out + at, fb8_pack(fb16_shr8(fb16_add(lo, round)),
                                   fb16_shr8(fb16_add(hi, round))));
    }
  }
#endif
  for (; i < n; ++i) {
    const uint32_t x1 = fx[i], x0 = 256u - x1;
    const uint32_t w00 = (x0 * (256u - fy)) >> 8, w10 = (x1 * (256u - fy)) >> 8;
    const uint32_t w01 = (x0 * fy) >> 8, w11 = 256u - w00 - w10 - w01;
    const uint32_t p00 = q->top[0][i], p10 = q->top[1][i];
    const uint32_t p01 = q->bottom[0][i], p11 = q->bottom[1][i];
    const uint32_t lo = (p00 & pair) * w00 + (p10 & pair) * w10 +
                        (p01 & pair) * w01 + (p11 & pair) * w11 + half;
    const uint32_t hi = (p00 >> 8 & pair) * w00 + (p10 >> 8 & pair) * w10 +
                        (p01 >> 8 & pair) * w01 + (p11 >> 8 & pair) * w11 + half;
    out[i] = (lo >> 8 & pair) | (hi & ~pair);
  }
}

/* Artwork tinted by the command's color. White, which is what the interface
 * uses, changes nothing. */
static void tint(uint32_t *px, int32_t n, MpxColor color, FbWords f) {
  const uint32_t r = color >> 24, g = color >> 16 & 0xFFu, b = color >> 8 & 0xFFu;
  if ((r & g & b) == 255u) {
    return;
  }
  for (int32_t i = 0; i < n; ++i) {
    px[i] = word(f, mul_u8(px[i] >> f.r & 0xFFu, r),
                 mul_u8(px[i] >> f.g & 0xFFu, g),
                 mul_u8(px[i] >> f.b & 0xFFu, b),
                 px[i] >> f.a & 0xFFu);
  }
}

/* Draws px, with alpha, over what is there. */
static void put_picture(uint32_t *out, int32_t n, uint32_t *px, bool solid,
                        MpxColor color, const uint8_t *coverage, FbWords f) {
  tint(px, n, color, f);
  if (solid && coverage == NULL) {
    blend_even(out, n, px, color & 0xFFu, f);
    return;
  }
  scale_alpha(px, n, color & 0xFFu, coverage, f);
  blend_words(out, n, px, f);
}

static void cinema_picture(const MpxFbTarget *t, FbRectI32 rc, FbRectI32 vis,
                           const MpxDrawCmd *cmd, const FbBox *b, FbWords f) {
  int64_t u0 = cmd->data.texture_quad.u0_q12, u1 = cmd->data.texture_quad.u1_q12;
  int64_t v0 = cmd->data.texture_quad.v0_q12, v1 = cmd->data.texture_quad.v1_q12;
  if (u1 <= u0) {
    u0 = 0;
    u1 = 4096;
  }
  if (v1 <= v0) {
    v0 = 0;
    v1 = 4096;
  }
  for (int32_t y = vis.y0; y < vis.y1; ++y) {
    const int32_t dy = y - rc.y0;
    const int32_t v =
        (int32_t)((v0 * 256 + ((v1 - v0) * (dy * 2 + 1) * 128) / b->h) / 4096);
    for (int32_t x = vis.x0; x < vis.x1; x += SPAN) {
      const int32_t n = vis.x1 - x < SPAN ? vis.x1 - x : SPAN;
      uint32_t px[SPAN];
      uint8_t coverage[SPAN];
      for (int32_t i = 0; i < n; ++i) {
        const int32_t dx = x + i - rc.x0;
        const int32_t u = (int32_t)(
            (u0 * 256 + ((u1 - u0) * (dx * 2 + 1) * 128) / b->w) / 4096);
        uint8_t cr, cg, cb;
        mpx_fb_cinema_rgb(cmd->data.texture_quad.texture_id, u, v, x + i, y, &cr,
                          &cg, &cb);
        px[i] = word(f, cr, cg, cb, 255u);
      }
      const bool corner = has_corner(b, dy);
      if (corner) {
        cover_row(b, dy, x - rc.x0, n, coverage);
      }
      put_picture(pixel_at(t, x, y), n, px, true, cmd->color,
                  corner ? coverage : NULL, f);
    }
  }
}

void mpx_fb_texture(const MpxFbTarget *t, FbRectI32 rc, FbRectI32 clip,
                    const MpxDrawCmd *cmd, const MpxFbTexSlot *slot,
                    const uint8_t *pixels, int32_t radius_px) {
  const FbRectI32 vis = rect_intersect(rc, clip);
  if (vis.x0 >= vis.x1 || vis.y0 >= vis.y1 || (cmd->color & 0xFFu) == 0u) {
    return;
  }
  const FbWords f = words_of(t);
  const uint8_t corners = cmd->data.texture_quad.corner_mask;
  const FbBox b = box(rc.x1 - rc.x0, rc.y1 - rc.y0, radius_px,
                      corners != 0u ? corners : (uint8_t)MPX_CORNER_ALL);
  if (slot == NULL || pixels == NULL || slot->byte_len == 0u) {
    cinema_picture(t, rc, vis, cmd, &b, f);
    return;
  }
  const FbTexSpan from = mpx_fb_cover(cmd, slot, b.w, b.h);
  const int64_t max_x = ((int64_t)slot->width - 1) * 256;
  const int64_t max_y = ((int64_t)slot->height - 1) * 256;
  /* A pixel's texel is x0 + (2 dx + 1) * width / 2w, rounded down. Along a row
   * that is a constant step and a remainder, not a division each. */
  const int32_t twice = b.w * 2;
  const int32_t step = (int32_t)(from.width * 2 / twice);
  const int32_t more = (int32_t)(from.width * 2 % twice);
  for (int32_t x = vis.x0; x < vis.x1; x += SPAN) {
    const int32_t n = vis.x1 - x < SPAN ? vis.x1 - x : SPAN;
    uint16_t sx[SPAN], fx[SPAN];
    FbTexels near;
    uint32_t px[SPAN];
    uint8_t coverage[SPAN];
    const int64_t begin = (int64_t)((x - rc.x0) * 2 + 1) * from.width;
    int32_t at = (int32_t)(from.x0 + begin / twice - 128);
    int32_t rest = (int32_t)(begin % twice);
    for (int32_t i = 0; i < n; ++i) {
      const int32_t in = at < 0 ? 0 : at > max_x ? (int32_t)max_x : at;
      sx[i] = (uint16_t)(in >> 8);
      fx[i] = (uint16_t)(in & 255);
      at += step;
      rest += more;
      if (rest >= twice) {
        rest -= twice;
        at++;
      }
    }
    uint32_t have = UINT32_MAX;
    for (int32_t y = vis.y0; y < vis.y1; ++y) {
      const int32_t dy = y - rc.y0;
      int64_t cy = from.y0 + ((int64_t)(dy * 2 + 1) * from.height) / (b.h * 2) - 128;
      cy = cy < 0 ? 0 : cy > max_y ? max_y : cy;
      const uint32_t sy = (uint32_t)(cy >> 8);
      if (sy != have) {
        /* Enlarged artwork uses the same texels for several rows. */
        const uint8_t *top = pixels + (size_t)sy * slot->width * 4u;
        const uint8_t *bottom =
            sy + 1u < slot->height ? top + (size_t)slot->width * 4u : top;
        for (int32_t i = 0; i < n; ++i) {
          const uint32_t x0 = sx[i], x1 = x0 + 1u < slot->width ? x0 + 1u : x0;
          near.top[0][i] = texel(top, x0, f);
          near.top[1][i] = texel(top, x1, f);
          near.bottom[0][i] = texel(bottom, x0, f);
          near.bottom[1][i] = texel(bottom, x1, f);
        }
        have = sy;
      }
      sample(px, n, &near, fx, (uint32_t)(cy & 255));
      const bool corner = has_corner(&b, dy);
      if (corner) {
        cover_row(&b, dy, x - rc.x0, n, coverage);
      }
      put_picture(pixel_at(t, x, y), n, px, slot->opaque, cmd->color,
                  corner ? coverage : NULL, f);
    }
  }
}

/* ---- Video ---------------------------------------------------------------- */

FbRectI32 mpx_fb_fit_video(FbRectI32 rc, const MpxFbVideoFrame *frame) {
  const int32_t w = rc.x1 - rc.x0, h = rc.y1 - rc.y0;
  const bool shaped = frame->aspect_w > 0u && frame->aspect_h > 0u;
  const int32_t aspect_w = shaped ? frame->aspect_w : frame->width;
  const int32_t aspect_h = shaped ? frame->aspect_h : frame->height;
  int32_t fit_w = w, fit_h = (int32_t)(((int64_t)w * aspect_h) / aspect_w);
  if (fit_h > h) {
    fit_h = h;
    fit_w = (int32_t)(((int64_t)h * aspect_w) / aspect_h);
  }
  const int32_t x0 = rc.x0 + (w - fit_w) / 2, y0 = rc.y0 + (h - fit_h) / 2;
  return (FbRectI32){x0, y0, x0 + fit_w, y0 + fit_h};
}

/* BT.601. The luma gain is 1 + 42/256 for limited range; each chroma gain is
 * split into a whole part and one that keeps its products within 16 bits. */
static void yuv_words(uint32_t *out, int32_t n, const uint8_t *luma,
                      const uint8_t *cb, const uint8_t *cr, bool full,
                      FbWords f) {
  int32_t i = 0;
  const int32_t black = full ? 0 : 16;
#ifdef MPX_FB_SIMD
  const Fb16 k128 = fb16_set(128u), kblack = fb16_set((uint16_t)black);
  const Fb16 ky = fb16_set(full ? 0u : 42u), krv = fb16_set(full ? 103u : 153u);
  const Fb16 kgu = fb16_set((uint16_t)(full ? -88 : -100));
  const Fb16 kgv = fb16_set(full ? 73u : 48u);
  const Fb16 kbu = fb16_set((uint16_t)(full ? -58 : 4));
  Fb8 mem[4];
  mem[BIG_ENDIAN_CPU ? 3 - f.a / 8 : f.a / 8] =
      fb8_words((f.opaque >> f.a) * UINT32_C(0x01010101));
  for (; i + 16 <= n; i += 16) {
    const Fb8 y8 = fb8_load(luma + i), u8 = fb8_load(cb + i);
    const Fb8 v8 = fb8_load(cr + i);
    Fb16 r[2], g[2], b[2];
    for (int k = 0; k < 2; ++k) {
      const Fb16 y = fb16_sub(k == 0 ? fb16_lo(y8) : fb16_hi(y8), kblack);
      const Fb16 u = fb16_sub(k == 0 ? fb16_lo(u8) : fb16_hi(u8), k128);
      const Fb16 v = fb16_sub(k == 0 ? fb16_lo(v8) : fb16_hi(v8), k128);
      const Fb16 rounded = fb16_add(fb16_mul(y, ky), k128);
      r[k] = fb16_add(fb16_add(y, v),
                      fb16_sar8(fb16_add(rounded, fb16_mul(v, krv))));
      g[k] = fb16_add(fb16_sub(y, v),
                      fb16_sar8(fb16_add(rounded, fb16_add(fb16_mul(u, kgu),
                                                           fb16_mul(v, kgv)))));
      b[k] = fb16_add(fb16_add(y, fb16_add(u, u)),
                      fb16_sar8(fb16_add(rounded, fb16_mul(u, kbu))));
    }
    mem[BIG_ENDIAN_CPU ? 3 - f.r / 8 : f.r / 8] = fb8_pack(r[0], r[1]);
    mem[BIG_ENDIAN_CPU ? 3 - f.g / 8 : f.g / 8] = fb8_pack(g[0], g[1]);
    mem[BIG_ENDIAN_CPU ? 3 - f.b / 8 : f.b / 8] = fb8_pack(b[0], b[1]);
    const Fb16 lo01 = fb16_of(fb8_zip_lo(mem[0], mem[1]));
    const Fb16 hi01 = fb16_of(fb8_zip_hi(mem[0], mem[1]));
    const Fb16 lo23 = fb16_of(fb8_zip_lo(mem[2], mem[3]));
    const Fb16 hi23 = fb16_of(fb8_zip_hi(mem[2], mem[3]));
    fb8_store(out + i, fb8_of(fb16_zip_lo(lo01, lo23)));
    fb8_store(out + i + 4, fb8_of(fb16_zip_hi(lo01, lo23)));
    fb8_store(out + i + 8, fb8_of(fb16_zip_lo(hi01, hi23)));
    fb8_store(out + i + 12, fb8_of(fb16_zip_hi(hi01, hi23)));
  }
#endif
  const int32_t gain = full ? 256 : 298, rv = full ? 359 : 409;
  const int32_t gu = full ? 88 : 100, gv = full ? 183 : 208;
  const int32_t bu = full ? 454 : 516;
  int32_t was_u = -1, was_v = -1, red = 0, green = 0, blue = 0;
  for (; i < n; ++i) {
    if (cb[i] != was_u || cr[i] != was_v) {
      /* Two pixels or more share their chroma. */
      was_u = cb[i];
      was_v = cr[i];
      const int32_t u = was_u - 128, v = was_v - 128;
      red = rv * v + 128;
      green = 128 - gu * u - gv * v;
      blue = bu * u + 128;
    }
    const int32_t y = ((int32_t)luma[i] - black) * gain;
    out[i] = word(f, clamp_u8((y + red) >> 8), clamp_u8((y + green) >> 8),
                  clamp_u8((y + blue) >> 8), 0u) |
             f.opaque;
  }
}

static void video_words(uint32_t *out, int32_t n, const MpxFbVideoFrame *v,
                        uint32_t sy, const uint16_t *sx, bool same_size,
                        FbWords f) {
  const uint8_t *row = v->y_or_rgba + (size_t)sy * v->y_stride;
  if (v->format == MPX_FB_VIDEO_RGBA8888) {
    for (int32_t i = 0; i < n; ++i) {
      const uint8_t *p = row + (size_t)sx[i] * 4u;
      out[i] = word(f, p[0], p[1], p[2], 0u) | f.opaque;
    }
    return;
  }
  if (v->u_plane == NULL || v->v_plane == NULL) {
    fill(out, n, f.opaque);
    return;
  }
  const uint8_t *u = v->u_plane + (size_t)(sy >> 1) * v->uv_stride;
  const uint8_t *w = v->v_plane + (size_t)(sy >> 1) * v->uv_stride;
  uint8_t luma[SPAN], cb[SPAN], cr[SPAN];
  int32_t i = 0;
#ifdef MPX_FB_SIMD
  if (same_size && (sx[0] & 1u) == 0u) {
    for (; i + 32 <= n; i += 32) {
      const Fb8 u16s = fb8_load(u + (sx[i] >> 1));
      const Fb8 v16s = fb8_load(w + (sx[i] >> 1));
      fb8_store(cb + i, fb8_zip_lo(u16s, u16s));
      fb8_store(cb + i + 16, fb8_zip_hi(u16s, u16s));
      fb8_store(cr + i, fb8_zip_lo(v16s, v16s));
      fb8_store(cr + i + 16, fb8_zip_hi(v16s, v16s));
    }
  }
#endif
  for (; i < n; ++i) {
    cb[i] = u[sx[i] >> 1];
    cr[i] = w[sx[i] >> 1];
  }
  if (!same_size) {
    for (i = 0; i < n; ++i) {
      luma[i] = row[sx[i]];
    }
  }
  yuv_words(out, n, same_size ? row + sx[0] : luma, cb, cr, v->full_range, f);
}

/* Takes away what is there, for the video under the picture to show. */
static void hole(const MpxFbTarget *t, FbRectI32 rc, FbRectI32 vis,
                 const FbBox *b, FbWords f) {
  for (int32_t y = vis.y0; y < vis.y1; ++y) {
    if (!has_corner(b, y - rc.y0)) {
      fill(pixel_at(t, vis.x0, y), vis.x1 - vis.x0, 0u);
      continue;
    }
    for (int32_t x = vis.x0; x < vis.x1; x += SPAN) {
      const int32_t n = vis.x1 - x < SPAN ? vis.x1 - x : SPAN;
      uint8_t coverage[SPAN];
      cover_row(b, y - rc.y0, x - rc.x0, n, coverage);
      blend_mask(pixel_at(t, x, y), n, 0u, coverage, f);
    }
  }
}

void mpx_fb_video(const MpxFbTarget *t, FbRectI32 rc, FbRectI32 clip,
                  const MpxDrawCmd *cmd, const MpxFbVideoFrame *frame,
                  int32_t radius_px) {
  const FbWords f = words_of(t);
  const FbRectI32 vis = rect_intersect(rc, clip);
  if (vis.x0 >= vis.x1 || vis.y0 >= vis.y1) {
    return;
  }
  const FbBox b =
      box(rc.x1 - rc.x0, rc.y1 - rc.y0, radius_px, MPX_CORNER_ALL);
  if (t->format == MPX_FB_PIX_ABGR8888_OVER_VIDEO) {
    hole(t, rc, vis, &b, f);
    return;
  }
  const FbRectI32 to = frame != NULL ? mpx_fb_fit_video(rc, frame) : rc;
  const FbRectI32 seen = rect_intersect(to, vis);
  const bool picture = seen.x0 < seen.x1 && seen.y0 < seen.y1;
  const MpxColor bars = cmd->data.video_plane.letterbox_color;
  if (b.radius > 0 || !picture) {
    mpx_fb_round_rect(t, rc, clip, bars, 0u, 0, radius_px);
  } else {
    /* Only what the picture leaves open. */
    const FbRectI32 around[4] = {{vis.x0, vis.y0, vis.x1, seen.y0},
                                 {vis.x0, seen.y1, vis.x1, vis.y1},
                                 {vis.x0, seen.y0, seen.x0, seen.y1},
                                 {seen.x1, seen.y0, vis.x1, seen.y1}};
    for (int i = 0; i < 4; ++i) {
      mpx_fb_round_rect(t, rc, around[i], bars, 0u, 0, 0);
    }
  }
  if (!picture) {
    return;
  }
  const int32_t w = to.x1 - to.x0, h = to.y1 - to.y0;
  uint8_t coverage[SPAN];
  uint32_t px[SPAN];
  if (frame == NULL) {
    /* A dark theater while there is no picture. */
    for (int32_t y = seen.y0; y < seen.y1; ++y) {
      const int32_t v = (((y - rc.y0) * 2 + 1) * 128) / h;
      for (int32_t x = seen.x0; x < seen.x1; x += SPAN) {
        const int32_t n = seen.x1 - x < SPAN ? seen.x1 - x : SPAN;
        for (int32_t i = 0; i < n; ++i) {
          uint8_t cr, cg, cb;
          mpx_fb_cinema_rgb(1101u + cmd->data.video_plane.plane_id,
                            (((x + i - rc.x0) * 2 + 1) * 128) / w, v, x + i, y,
                            &cr, &cg, &cb);
          px[i] = word(f, cr, cg, cb, 255u);
        }
        cover_row(&b, y - rc.y0, x - rc.x0, n, coverage);
        put_picture(pixel_at(t, x, y), n, px, true, UINT32_MAX,
                    b.radius > 0 ? coverage : NULL, f);
      }
    }
    return;
  }
  for (int32_t x = seen.x0; x < seen.x1; x += SPAN) {
    const int32_t n = seen.x1 - x < SPAN ? seen.x1 - x : SPAN;
    uint16_t sx[SPAN];
    const uint64_t begin = (uint64_t)(x - to.x0) * frame->width;
    uint32_t at = (uint32_t)(begin / (uint32_t)w);
    uint32_t rest = (uint32_t)(begin % (uint32_t)w);
    for (int32_t i = 0; i < n; ++i) {
      sx[i] = (uint16_t)at;
      for (rest += frame->width; rest >= (uint32_t)w; rest -= (uint32_t)w) {
        ++at;
      }
    }
    int32_t above = -1; /* The source row of the line above. */
    for (int32_t y = seen.y0; y < seen.y1; ++y) {
      const int32_t sy = (int32_t)(((int64_t)(y - to.y0) * frame->height) / h);
      uint32_t *out = pixel_at(t, x, y);
      if (b.radius > 0) {
        video_words(px, n, frame, (uint32_t)sy, sx, false, f);
        cover_row(&b, y - rc.y0, x - rc.x0, n, coverage);
        for (int32_t i = 0; i < n; ++i) {
          blend_flat(out + i, 1, px[i], coverage[i], f);
        }
      } else if (sy == above) {
        memcpy(out, out - t->stride_px, (size_t)n * sizeof(*out));
      } else {
        video_words(out, n, frame, (uint32_t)sy, sx,
                    (int32_t)frame->width == w, f);
      }
      above = sy;
    }
  }
}
