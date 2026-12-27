#include "mpx_fb_render.h"
#include "mpx_console_io.h"
#include "mpx_font_atlas.h"

#include <string.h>

/* ============================================================================
 * Pure-Integer Helpers (Zero <math.h>, Zero Heap Allocations)
 * ============================================================================ */

static const int8_t k_bayer4x4[16] = {
    -8, 0, -6, 2, 4, -4, 6, -2, -5, 3, -7, 1, 7, -1, 5, -3};

static uint32_t isqrt32(uint32_t n) {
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

static inline uint8_t clamp_u8_i32(int32_t v) {
  if (v <= 0) {
    return 0u;
  }
  if (v >= 255) {
    return 255u;
  }
  return (uint8_t)v;
}

static inline uint32_t pack_pixel(MpxFbPixelFormat fmt, uint8_t r, uint8_t g,
                                  uint8_t b, uint8_t a) {
  switch (fmt) {
  case MPX_FB_PIX_RGBA8888:
    return ((uint32_t)r << 24) | ((uint32_t)g << 16) | ((uint32_t)b << 8) |
           (uint32_t)a;
  case MPX_FB_PIX_ABGR8888:
    return ((uint32_t)a << 24) | ((uint32_t)b << 16) | ((uint32_t)g << 8) |
           (uint32_t)r;
  case MPX_FB_PIX_PS2_ABGR8888: {
    uint32_t ags = ((uint32_t)a + 1u) >> 1;
    if (ags > 0x80u) {
      ags = 0x80u;
    }
    return (ags << 24) | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r;
  }
  case MPX_FB_PIX_ARGB8888:
  default:
    return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) |
           (uint32_t)b;
  }
}

static inline void unpack_pixel(MpxFbPixelFormat fmt, uint32_t px, uint8_t *r,
                                uint8_t *g, uint8_t *b) {
  switch (fmt) {
  case MPX_FB_PIX_RGBA8888:
    *r = (uint8_t)((px >> 24) & 0xFFu);
    *g = (uint8_t)((px >> 16) & 0xFFu);
    *b = (uint8_t)((px >> 8) & 0xFFu);
    break;
  case MPX_FB_PIX_ABGR8888:
  case MPX_FB_PIX_PS2_ABGR8888:
    *r = (uint8_t)(px & 0xFFu);
    *g = (uint8_t)((px >> 8) & 0xFFu);
    *b = (uint8_t)((px >> 16) & 0xFFu);
    break;
  case MPX_FB_PIX_ARGB8888:
  default:
    *r = (uint8_t)((px >> 16) & 0xFFu);
    *g = (uint8_t)((px >> 8) & 0xFFu);
    *b = (uint8_t)(px & 0xFFu);
    break;
  }
}

static inline void blend_pixel(const MpxFbTarget *t, int32_t x, int32_t y,
                               uint8_t sr, uint8_t sg, uint8_t sb, uint8_t sa) {
  if (sa == 0u) {
    return;
  }
  uint32_t *dst = &t->pixels[(size_t)y * t->stride_px + (size_t)x];
  if (sa == 255u) {
    *dst = pack_pixel(t->format, sr, sg, sb, 255u);
    return;
  }
  uint8_t dr = 0u, dg = 0u, db = 0u;
  unpack_pixel(t->format, *dst, &dr, &dg, &db);
  uint32_t inv = 255u - (uint32_t)sa;
  uint8_t or_ = (uint8_t)(((uint32_t)sr * sa + (uint32_t)dr * inv + 127u) / 255u);
  uint8_t og = (uint8_t)(((uint32_t)sg * sa + (uint32_t)dg * inv + 127u) / 255u);
  uint8_t ob = (uint8_t)(((uint32_t)sb * sa + (uint32_t)db * inv + 127u) / 255u);
  *dst = pack_pixel(t->format, or_, og, ob, 255u);
}

typedef struct FbRectI32 {
  int32_t x0;
  int32_t y0;
  int32_t x1;
  int32_t y1;
} FbRectI32;

static inline FbRectI32 rect_intersect(FbRectI32 a, FbRectI32 b) {
  FbRectI32 out;
  out.x0 = a.x0 > b.x0 ? a.x0 : b.x0;
  out.y0 = a.y0 > b.y0 ? a.y0 : b.y0;
  out.x1 = a.x1 < b.x1 ? a.x1 : b.x1;
  out.y1 = a.y1 < b.y1 ? a.y1 : b.y1;
  return out;
}

static inline int32_t scale_coord(int32_t v, int32_t src_dim, int32_t dst_dim) {
  if (src_dim <= 0 || src_dim == dst_dim) {
    return v;
  }
  return (int32_t)(((int64_t)v * dst_dim + (src_dim / 2)) / src_dim);
}

static inline FbRectI32 map_rect(MpxRect rc, int32_t vw, int32_t vh, int32_t tw,
                                 int32_t th) {
  FbRectI32 out;
  out.x0 = scale_coord(rc.x, vw, tw);
  out.y0 = scale_coord(rc.y, vh, th);
  out.x1 = scale_coord((int32_t)rc.x + rc.w, vw, tw);
  out.y1 = scale_coord((int32_t)rc.y + rc.h, vh, th);
  return out;
}

/* Integer Q4 signed distance to a rounded box (16 units = 1 pixel).
 * Negative = inside, 0 = exact edge, positive = outside. */
static int32_t sdf_round_box_q4(int32_t dx, int32_t dy, int32_t w, int32_t h,
                                int32_t rad, uint8_t cmask) {
  if (rad <= 0) {
    return -16;
  }
  int32_t hw = w / 2;
  int32_t hh = h / 2;
  if (rad > hw) {
    rad = hw;
  }
  if (rad > hh) {
    rad = hh;
  }
  bool right = (dx * 2 + 1) >= w;
  bool bottom = (dy * 2 + 1) >= h;
  uint8_t bit = (!right && !bottom)   ? (uint8_t)MPX_CORNER_TL
                : (right && !bottom)  ? (uint8_t)MPX_CORNER_TR
                : (right && bottom)   ? (uint8_t)MPX_CORNER_BR
                                      : (uint8_t)MPX_CORNER_BL;
  if ((cmask & bit) == 0u) {
    return -16;
  }
  /* Pixel center in Q1 relative to box edges */
  int32_t px2 = dx * 2 + 1;
  int32_t py2 = dy * 2 + 1;
  int32_t cx2 = right ? ((w - rad) * 2) : (rad * 2);
  int32_t cy2 = bottom ? ((h - rad) * 2) : (rad * 2);
  int32_t ox2 = right ? (px2 - cx2) : (cx2 - px2);
  int32_t oy2 = bottom ? (py2 - cy2) : (cy2 - py2);
  if (ox2 <= 0 && oy2 <= 0) {
    return -16 * rad;
  }
  if (ox2 <= 0) {
    return (oy2 - rad * 2) * 8;
  }
  if (oy2 <= 0) {
    return (ox2 - rad * 2) * 8;
  }
  /* Scale by 8 -> Q4 (so ox2*8 has 16 units per pixel) */
  uint32_t ox_q4 = (uint32_t)ox2 * 8u;
  uint32_t oy_q4 = (uint32_t)oy2 * 8u;
  uint32_t dist_q4 = isqrt32(ox_q4 * ox_q4 + oy_q4 * oy_q4);
  return (int32_t)dist_q4 - rad * 16;
}

/* Convert Q4 signed distance into 0..255 anti-aliased coverage */
static inline uint8_t sdf_cov_u8(int32_t d_q4) {
  if (d_q4 <= -8) {
    return 255u;
  }
  if (d_q4 >= 8) {
    return 0u;
  }
  return (uint8_t)(((8 - d_q4) * 255 + 8) / 16);
}

/* ============================================================================
 * Primitive Rasterizers
 * ============================================================================ */

static void draw_round_rect(const MpxFbTarget *t, FbRectI32 rc, FbRectI32 clip,
                            MpxColor fill, MpxColor border, int32_t stroke_px,
                            int32_t radius_px) {
  int32_t w = rc.x1 - rc.x0;
  int32_t h = rc.y1 - rc.y0;
  if (w <= 0 || h <= 0) {
    return;
  }
  FbRectI32 vis = rect_intersect(rc, clip);
  if (vis.x0 >= vis.x1 || vis.y0 >= vis.y1) {
    return;
  }

  uint8_t fr = (uint8_t)((fill >> 24) & 0xFFu);
  uint8_t fg = (uint8_t)((fill >> 16) & 0xFFu);
  uint8_t fb = (uint8_t)((fill >> 8) & 0xFFu);
  uint8_t fa = (uint8_t)(fill & 0xFFu);

  uint8_t br = (uint8_t)((border >> 24) & 0xFFu);
  uint8_t bg = (uint8_t)((border >> 16) & 0xFFu);
  uint8_t bb = (uint8_t)((border >> 8) & 0xFFu);
  uint8_t ba = (uint8_t)(border & 0xFFu);

  if (radius_px <= 0 && stroke_px <= 0) {
    if (fa == 0u) {
      return;
    }
    if (fa == 255u) {
      uint32_t packed = pack_pixel(t->format, fr, fg, fb, 255u);
      for (int32_t y = vis.y0; y < vis.y1; ++y) {
        uint32_t *row = &t->pixels[(size_t)y * t->stride_px];
        for (int32_t x = vis.x0; x < vis.x1; ++x) {
          row[x] = packed;
        }
      }
    } else {
      for (int32_t y = vis.y0; y < vis.y1; ++y) {
        for (int32_t x = vis.x0; x < vis.x1; ++x) {
          blend_pixel(t, x, y, fr, fg, fb, fa);
        }
      }
    }
    return;
  }

  if (radius_px <= 0 && stroke_px > 0) {
    for (int32_t y = vis.y0; y < vis.y1; ++y) {
      int32_t dy = y - rc.y0;
      bool y_edge = (dy < stroke_px) || (dy >= h - stroke_px);
      for (int32_t x = vis.x0; x < vis.x1; ++x) {
        int32_t dx = x - rc.x0;
        bool is_border = y_edge || (dx < stroke_px) || (dx >= w - stroke_px);
        if (is_border) {
          if (ba > 0u) {
            blend_pixel(t, x, y, br, bg, bb, ba);
          }
        } else if (fa > 0u) {
          blend_pixel(t, x, y, fr, fg, fb, fa);
        }
      }
    }
    return;
  }

  int32_t stroke_q4 = stroke_px * 16;
  for (int32_t y = vis.y0; y < vis.y1; ++y) {
    int32_t dy = y - rc.y0;
    bool in_y_mid = (dy >= radius_px && dy < h - radius_px);
    for (int32_t x = vis.x0; x < vis.x1; ++x) {
      int32_t dx = x - rc.x0;
      if (in_y_mid && dx >= stroke_px && dx < w - stroke_px) {
        if (fa > 0u) {
          blend_pixel(t, x, y, fr, fg, fb, fa);
        }
        continue;
      }
      int32_t d_q4 = sdf_round_box_q4(dx, dy, w, h, radius_px, MPX_CORNER_ALL);
      /* For straight edges of a rounded rect, compute edge distance for border */
      if (stroke_px > 0) {
        int32_t ex = dx < (w - 1 - dx) ? dx : (w - 1 - dx);
        int32_t ey = dy < (h - 1 - dy) ? dy : (h - 1 - dy);
        int32_t edge_q4 = -(ex < ey ? ex : ey) * 16 - 8;
        if (edge_q4 > d_q4) {
          d_q4 = edge_q4;
        }
      }
      uint8_t outer = sdf_cov_u8(d_q4);
      if (outer == 0u) {
        continue;
      }
      if (stroke_px > 0 && ba > 0u) {
        uint8_t inner = sdf_cov_u8(d_q4 + stroke_q4);
        if (inner == 255u) {
          if (fa > 0u) {
            blend_pixel(t, x, y, fr, fg, fb, fa);
          }
        } else if (inner == 0u) {
          uint8_t eff = (uint8_t)(((uint32_t)ba * outer + 127u) / 255u);
          blend_pixel(t, x, y, br, bg, bb, eff);
        } else {
          if (fa > 0u) {
            uint8_t eff_f = (uint8_t)(((uint32_t)fa * inner + 127u) / 255u);
            blend_pixel(t, x, y, fr, fg, fb, eff_f);
          }
          uint8_t bcov = (uint8_t)(outer > inner ? (outer - inner) : 0);
          uint8_t eff_b = (uint8_t)(((uint32_t)ba * bcov + 127u) / 255u);
          blend_pixel(t, x, y, br, bg, bb, eff_b);
        }
      } else if (fa > 0u) {
        uint8_t eff = (uint8_t)(((uint32_t)fa * outer + 127u) / 255u);
        blend_pixel(t, x, y, fr, fg, fb, eff);
      }
    }
  }
}

/* Large areas are drawn in short runs with one simple loop per step, which
 * compilers turn into vector code. */
enum { PIXEL_SPAN = 128 };
typedef struct PixelSpan {
  uint8_t r[PIXEL_SPAN], g[PIXEL_SPAN], b[PIXEL_SPAN], a[PIXEL_SPAN];
} PixelSpan;

/* Ignores px->a. */
static void pack_span(MpxFbPixelFormat format, const PixelSpan *px, int32_t n,
                      uint32_t *out) {
  for (int32_t i = 0; i < n; ++i) {
    out[i] = pack_pixel(format, px->r[i], px->g[i], px->b[i], 255u);
  }
}

/* blend_pixel() for a run. */
static void blend_span(MpxFbPixelFormat format, PixelSpan *px, int32_t n,
                       uint32_t *out) {
  uint8_t r[PIXEL_SPAN], g[PIXEL_SPAN], b[PIXEL_SPAN];
  uint8_t opaque = 255u;
  for (int32_t i = 0; i < n; ++i) {
    opaque &= px->a[i];
  }
  if (opaque != 255u) {
    for (int32_t i = 0; i < n; ++i) {
      unpack_pixel(format, out[i], &r[i], &g[i], &b[i]);
    }
    for (int32_t i = 0; i < n; ++i) {
      uint32_t a = px->a[i], inv = 255u - a;
      px->r[i] = (uint8_t)((px->r[i] * a + r[i] * inv + 127u) / 255u);
      px->g[i] = (uint8_t)((px->g[i] * a + g[i] * inv + 127u) / 255u);
      px->b[i] = (uint8_t)((px->b[i] * a + b[i] * inv + 127u) / 255u);
    }
  }
  pack_span(format, px, n, out);
}

static void draw_gradient_quad(const MpxFbTarget *t, FbRectI32 rc,
                               FbRectI32 clip, const MpxDrawCmd *cmd,
                               int32_t radius_px) {
  int32_t w = rc.x1 - rc.x0;
  int32_t h = rc.y1 - rc.y0;
  if (w <= 0 || h <= 0) {
    return;
  }
  FbRectI32 vis = rect_intersect(rc, clip);
  if (vis.x0 >= vis.x1 || vis.y0 >= vis.y1) {
    return;
  }

  uint32_t tl = cmd->data.gradient_quad.color_tl;
  uint32_t tr = cmd->data.gradient_quad.color_tr;
  uint32_t bl = cmd->data.gradient_quad.color_bl;
  uint32_t br = cmd->data.gradient_quad.color_br;
  uint8_t cmask = cmd->data.gradient_quad.corner_mask;
  if (cmask == 0u) {
    cmask = MPX_CORNER_ALL;
  }

  int32_t tlr = (int32_t)((tl >> 24) & 0xFFu), tlg = (int32_t)((tl >> 16) & 0xFFu),
          tlb = (int32_t)((tl >> 8) & 0xFFu), tla = (int32_t)(tl & 0xFFu);
  int32_t trr = (int32_t)((tr >> 24) & 0xFFu), trg = (int32_t)((tr >> 16) & 0xFFu),
          trb = (int32_t)((tr >> 8) & 0xFFu), tra = (int32_t)(tr & 0xFFu);
  int32_t blr = (int32_t)((bl >> 24) & 0xFFu), blg = (int32_t)((bl >> 16) & 0xFFu),
          blb = (int32_t)((bl >> 8) & 0xFFu), bla = (int32_t)(bl & 0xFFu);
  int32_t brr = (int32_t)((br >> 24) & 0xFFu), brg = (int32_t)((br >> 16) & 0xFFu),
          brb = (int32_t)((br >> 8) & 0xFFu), bra = (int32_t)(br & 0xFFu);

  int32_t wm1 = w > 1 ? (w - 1) : 1;
  int32_t hm1 = h > 1 ? (h - 1) : 1;

  for (int32_t y = vis.y0; y < vis.y1; ++y) {
    int32_t dy = y - rc.y0;
    int32_t ty = (dy * 256) / hm1;
    int32_t ity = 256 - ty;
    int32_t lr = (tlr * ity + blr * ty) >> 8;
    int32_t lg = (tlg * ity + blg * ty) >> 8;
    int32_t lb = (tlb * ity + blb * ty) >> 8;
    int32_t la = (tla * ity + bla * ty) >> 8;
    int32_t rr = (trr * ity + brr * ty) >> 8;
    int32_t rg = (trg * ity + brg * ty) >> 8;
    int32_t rb = (trb * ity + brb * ty) >> 8;
    int32_t ra = (tra * ity + bra * ty) >> 8;

    for (int32_t x = vis.x0; radius_px <= 0 && x < vis.x1; x += PIXEL_SPAN) {
      PixelSpan px;
      int32_t n = vis.x1 - x < PIXEL_SPAN ? vis.x1 - x : PIXEL_SPAN;
      int32_t across[PIXEL_SPAN];
      /* (dx * 256) / wm1, without a division per pixel. */
      int32_t tx = ((x - rc.x0) * 256) / wm1;
      int32_t rest = ((x - rc.x0) * 256) % wm1;
      for (int32_t i = 0; i < n; ++i) {
        across[i] = tx;
        for (rest += 256; rest >= wm1; rest -= wm1) {
          tx++;
        }
      }
      for (int32_t i = 0; i < n; ++i) {
        int32_t at = across[i], back = 256 - at;
        int32_t dither = k_bayer4x4[((y & 3) << 2) | ((x + i) & 3)] >> 2;
        px.r[i] = clamp_u8_i32(((lr * back + rr * at) >> 8) + dither);
        px.g[i] = clamp_u8_i32(((lg * back + rg * at) >> 8) + dither);
        px.b[i] = clamp_u8_i32(((lb * back + rb * at) >> 8) + dither);
        px.a[i] = clamp_u8_i32((la * back + ra * at) >> 8);
      }
      blend_span(t->format, &px, n,
                 &t->pixels[(size_t)y * t->stride_px + (size_t)x]);
    }
    for (int32_t x = vis.x0; radius_px > 0 && x < vis.x1; ++x) {
      int32_t dx = x - rc.x0;
      uint8_t cov =
          sdf_cov_u8(sdf_round_box_q4(dx, dy, w, h, radius_px, cmask));
      if (cov == 0u) {
        continue;
      }
      int32_t tx = (dx * 256) / wm1;
      int32_t itx = 256 - tx;
      int32_t dither = k_bayer4x4[((y & 3) << 2) | (x & 3)] >> 2;
      uint8_t cr = clamp_u8_i32(((lr * itx + rr * tx) >> 8) + dither);
      uint8_t cg = clamp_u8_i32(((lg * itx + rg * tx) >> 8) + dither);
      uint8_t cb = clamp_u8_i32(((lb * itx + rb * tx) >> 8) + dither);
      int32_t ca = (la * itx + ra * tx) >> 8;
      uint8_t eff = (uint8_t)(((uint32_t)clamp_u8_i32(ca) * cov + 127u) / 255u);
      if (eff > 0u) {
        blend_pixel(t, x, y, cr, cg, cb, eff);
      }
    }
  }
}

static void draw_shadow_rect(const MpxFbTarget *t, FbRectI32 rc, FbRectI32 clip,
                             MpxColor color, int32_t radius_px,
                             int32_t spread_px) {
  int32_t w = rc.x1 - rc.x0;
  int32_t h = rc.y1 - rc.y0;
  if (w <= 0 || h <= 0) {
    return;
  }
  FbRectI32 vis = rect_intersect(rc, clip);
  if (vis.x0 >= vis.x1 || vis.y0 >= vis.y1) {
    return;
  }
  if (spread_px < 1) {
    spread_px = 1;
  }
  int32_t iw = w - spread_px * 2;
  int32_t ih = h - spread_px * 2;
  if (iw < 2) {
    iw = 2;
  }
  if (ih < 2) {
    ih = 2;
  }

  uint8_t cr = (uint8_t)((color >> 24) & 0xFFu);
  uint8_t cg = (uint8_t)((color >> 16) & 0xFFu);
  uint8_t cb = (uint8_t)((color >> 8) & 0xFFu);
  uint8_t base_a = (uint8_t)(color & 0xFFu);
  if (base_a == 0u) {
    return;
  }

  int32_t spread_q4 = spread_px * 16;
  for (int32_t y = vis.y0; y < vis.y1; ++y) {
    int32_t dy = (y - rc.y0) - spread_px;
    for (int32_t x = vis.x0; x < vis.x1; ++x) {
      int32_t dx = (x - rc.x0) - spread_px;
      int32_t d_q4 = 0;
      if (dx >= 0 && dx < iw && dy >= 0 && dy < ih) {
        d_q4 = sdf_round_box_q4(dx, dy, iw, ih, radius_px, MPX_CORNER_ALL);
      } else {
        int32_t ox = dx < 0 ? -dx : (dx >= iw ? (dx - iw + 1) : 0);
        int32_t oy = dy < 0 ? -dy : (dy >= ih ? (dy - ih + 1) : 0);
        d_q4 = (int32_t)isqrt32((uint32_t)(ox * ox + oy * oy) * 256u);
      }
      if (d_q4 >= spread_q4) {
        continue;
      }
      int32_t t_q8 = d_q4 <= 0 ? 256 : ((spread_q4 - d_q4) * 256) / spread_q4;
      /* Smoothstep: t^2 * (3 - 2t) in Q8 */
      int32_t falloff = (t_q8 * t_q8 * (768 - 2 * t_q8)) >> 16;
      uint8_t a = (uint8_t)(((uint32_t)base_a * (uint32_t)falloff) >> 8);
      if (a > 0u) {
        blend_pixel(t, x, y, cr, cg, cb, a);
      }
    }
  }
}

/* Pure-integer cinema poster/backdrop synthesizer for demo/fallback textures */
static void cinema_fallback_rgb(uint32_t tex_id, int32_t u_q8, int32_t v_q8,
                                int32_t x, int32_t y, uint8_t *r, uint8_t *g,
                                uint8_t *b) {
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

  int32_t dither = k_bayer4x4[((y & 3) << 2) | (x & 3)] >> 2;
  *r = clamp_u8_i32(cr + dither);
  *g = clamp_u8_i32(cg + dither);
  *b = clamp_u8_i32(cb + dither);
}

static const MpxFbTexSlot *find_texture(const MpxFbRenderer *r,
                                        uint32_t tex_id) {
  for (size_t i = 0u; i < MPX_FB_MAX_TEXTURES; ++i) {
    if (r->textures[i].in_use && r->textures[i].texture_id == tex_id) {
      return &r->textures[i];
    }
  }
  return NULL;
}

static void draw_texture_quad(const MpxFbRenderer *r, const MpxFbTarget *t,
                              FbRectI32 rc, FbRectI32 clip,
                              const MpxDrawCmd *cmd, int32_t radius_px) {
  int32_t w = rc.x1 - rc.x0;
  int32_t h = rc.y1 - rc.y0;
  if (w <= 0 || h <= 0) {
    return;
  }
  FbRectI32 vis = rect_intersect(rc, clip);
  if (vis.x0 >= vis.x1 || vis.y0 >= vis.y1) {
    return;
  }

  const MpxFbTexSlot *slot = find_texture(r, cmd->data.texture_quad.texture_id);
  const uint8_t *tex_px =
      (slot != NULL && slot->byte_len > 0u && r->tex_pool != NULL)
          ? (r->tex_pool + slot->pool_offset)
          : NULL;
  uint8_t cmask = cmd->data.texture_quad.corner_mask;
  if (cmask == 0u) {
    cmask = MPX_CORNER_ALL;
  }

  uint32_t tr = (cmd->color >> 24) & 0xFFu;
  uint32_t tg = (cmd->color >> 16) & 0xFFu;
  uint32_t tb = (cmd->color >> 8) & 0xFFu;
  uint32_t ta = cmd->color & 0xFFu;
  if (ta == 0u) {
    return;
  }

  /* Compose aspect-preserving object-fit:cover with the drawlist's clipped
   * UV sub-range (u0_q12..v1_q12) so peeking/clipped cards and wide hero
   * backdrops never squash or stretch. */
  int64_t clip_u0 = cmd->data.texture_quad.u0_q12;
  int64_t clip_u1 = cmd->data.texture_quad.u1_q12;
  int64_t clip_v0 = cmd->data.texture_quad.v0_q12;
  int64_t clip_v1 = cmd->data.texture_quad.v1_q12;
  if (clip_u1 <= clip_u0) {
    clip_u0 = 0;
    clip_u1 = 4096;
  }
  if (clip_v1 <= clip_v0) {
    clip_v0 = 0;
    clip_v1 = 4096;
  }

  /* Effective texture sub-rect in texel-Q8 coordinates [0 .. tex_dim * 256]. */
  int64_t tex_x0_q8 = 0, tex_span_x_q8 = 0;
  int64_t tex_y0_q8 = 0, tex_span_y_q8 = 0;
  if (tex_px != NULL && slot->width > 0u && slot->height > 0u) {
    int64_t du = clip_u1 - clip_u0;
    int64_t dv = clip_v1 - clip_v0;
    int64_t full_w = ((int64_t)w * 4096 + du / 2) / du;
    int64_t full_h = ((int64_t)h * 4096 + dv / 2) / dv;
    if (full_w < 1) {
      full_w = 1;
    }
    if (full_h < 1) {
      full_h = 1;
    }
    int64_t tw = (int64_t)slot->width;
    int64_t th = (int64_t)slot->height;
    /* Cover range inside [0..4096] */
    int64_t cov_u0 = 0, cov_u1 = 4096;
    int64_t cov_v0 = 0, cov_v1 = 4096;
    if (tw * full_h > th * full_w) {
      /* Texture wider than destination box: keep full height, crop X. */
      int64_t vis_u = (4096 * th * full_w) / (tw * full_h);
      if (vis_u < 1) {
        vis_u = 1;
      }
      cov_u0 = (4096 - vis_u) / 2;
      cov_u1 = cov_u0 + vis_u;
    } else if (th * full_w > tw * full_h) {
      /* Texture taller than destination box: keep full width, crop Y.
       * Full-bleed hero backdrops bias toward top (20%) to keep faces framed. */
      int64_t vis_v = (4096 * tw * full_h) / (th * full_w);
      if (vis_v < 1) {
        vis_v = 1;
      }
      bool full_bleed = (cmd->flags & MPX_DRAW_FLAG_FULL_BLEED) != 0u;
      cov_v0 = full_bleed ? ((4096 - vis_v) * 20) / 100 : (4096 - vis_v) / 2;
      cov_v1 = cov_v0 + vis_v;
    }
    int64_t eff_u0 = cov_u0 + ((cov_u1 - cov_u0) * clip_u0) / 4096;
    int64_t eff_u1 = cov_u0 + ((cov_u1 - cov_u0) * clip_u1) / 4096;
    int64_t eff_v0 = cov_v0 + ((cov_v1 - cov_v0) * clip_v0) / 4096;
    int64_t eff_v1 = cov_v0 + ((cov_v1 - cov_v0) * clip_v1) / 4096;
    tex_x0_q8 = (eff_u0 * tw * 256) / 4096;
    tex_span_x_q8 = ((eff_u1 - eff_u0) * tw * 256) / 4096;
    tex_y0_q8 = (eff_v0 * th * 256) / 4096;
    tex_span_y_q8 = ((eff_v1 - eff_v0) * th * 256) / 4096;
  }

  for (int32_t y = vis.y0; y < vis.y1; ++y) {
    int32_t dy = y - rc.y0;
    int32_t v_q8 =
        (int32_t)((clip_v0 * 256 + ((clip_v1 - clip_v0) * (dy * 2 + 1) * 128) / h) /
                  4096);
    uint32_t sy0 = 0u, sy1 = 0u, fy = 0u;
    if (tex_px != NULL && slot->height > 0u) {
      int64_t cy = tex_y0_q8 + ((int64_t)(dy * 2 + 1) * tex_span_y_q8) / (h * 2) - 128;
      if (cy < 0) {
        cy = 0;
      }
      int64_t max_y = ((int64_t)slot->height - 1) * 256;
      if (cy > max_y) {
        cy = max_y;
      }
      sy0 = (uint32_t)(cy >> 8);
      sy1 = sy0 + 1u < slot->height ? sy0 + 1u : sy0;
      fy = (uint32_t)(cy & 255);
    }
    const uint8_t *row0 =
        tex_px != NULL ? tex_px + (size_t)sy0 * slot->width * 4u : NULL;
    const uint8_t *row1 =
        tex_px != NULL ? tex_px + (size_t)sy1 * slot->width * 4u : NULL;
    uint32_t ify = 256u - fy;

    for (int32_t x = vis.x0; x < vis.x1; ++x) {
      int32_t dx = x - rc.x0;
      uint8_t cov = 255u;
      if (radius_px > 0) {
        int32_t d_q4 = sdf_round_box_q4(dx, dy, w, h, radius_px, cmask);
        cov = sdf_cov_u8(d_q4);
        if (cov == 0u) {
          continue;
        }
      }
      uint8_t sr = 0u, sg = 0u, sb = 0u, sa = 255u;
      if (tex_px != NULL && slot->width > 0u) {
        int64_t cx =
            tex_x0_q8 + ((int64_t)(dx * 2 + 1) * tex_span_x_q8) / (w * 2) - 128;
        if (cx < 0) {
          cx = 0;
        }
        int64_t max_x = ((int64_t)slot->width - 1) * 256;
        if (cx > max_x) {
          cx = max_x;
        }
        uint32_t sx0 = (uint32_t)(cx >> 8);
        uint32_t sx1 = sx0 + 1u < slot->width ? sx0 + 1u : sx0;
        uint32_t fx = (uint32_t)(cx & 255);
        uint32_t ifx = 256u - fx;
        const uint8_t *p00 = row0 + (size_t)sx0 * 4u;
        const uint8_t *p10 = row0 + (size_t)sx1 * 4u;
        const uint8_t *p01 = row1 + (size_t)sx0 * 4u;
        const uint8_t *p11 = row1 + (size_t)sx1 * 4u;
        uint32_t w00 = (ifx * ify) >> 8;
        uint32_t w10 = (fx * ify) >> 8;
        uint32_t w01 = (ifx * fy) >> 8;
        uint32_t w11 = 256u - w00 - w10 - w01;
        sr = (uint8_t)((p00[0] * w00 + p10[0] * w10 + p01[0] * w01 +
                        p11[0] * w11 + 128u) >>
                       8);
        sg = (uint8_t)((p00[1] * w00 + p10[1] * w10 + p01[1] * w01 +
                        p11[1] * w11 + 128u) >>
                       8);
        sb = (uint8_t)((p00[2] * w00 + p10[2] * w10 + p01[2] * w01 +
                        p11[2] * w11 + 128u) >>
                       8);
        sa = (uint8_t)((p00[3] * w00 + p10[3] * w10 + p01[3] * w01 +
                        p11[3] * w11 + 128u) >>
                       8);
      } else {
        int32_t u_q8 = (int32_t)((clip_u0 * 256 +
                                  ((clip_u1 - clip_u0) * (dx * 2 + 1) * 128) / w) /
                                 4096);
        cinema_fallback_rgb(cmd->data.texture_quad.texture_id, u_q8, v_q8, x, y,
                            &sr, &sg, &sb);
      }
      sr = (uint8_t)((sr * tr + 127u) / 255u);
      sg = (uint8_t)((sg * tg + 127u) / 255u);
      sb = (uint8_t)((sb * tb + 127u) / 255u);
      uint32_t eff = (sa * ta + 127u) / 255u;
      eff = (eff * cov + 127u) / 255u;
      if (eff > 0u) {
        blend_pixel(t, x, y, sr, sg, sb, (uint8_t)eff);
      }
    }
  }
}

/* Letters of mpx_cjk.h that were drawn before. Their pictures go around a ring of
 * bytes, so the oldest give way, and one that has been written over is known by
 * how far the ring has gone since. Each is used before the next is asked for. */
#if defined(__DREAMCAST__)
enum { INK_BYTES = 4 * 1024 }; /* Its own sheet draws the text. */
#elif defined(_EE) || defined(NXDK)
enum { INK_BYTES = 96 * 1024 };
#else
enum { INK_BYTES = 384 * 1024 };
#endif
enum { INK_SETS = 256, INK_WAYS = 4 };
typedef struct InkEntry {
  uint32_t key; /* 0 is empty. */
  uint32_t at;  /* Bytes ever written to the ring before it. */
  uint8_t width, height, stride;
  int8_t bearing_x, bearing_y;
} InkEntry;
static InkEntry g_inks[INK_SETS][INK_WAYS];
static uint8_t g_ink_ring[INK_BYTES];
static uint32_t g_ink_at;

/* Several cores can draw at once. This guards the letters above and what
 * mpx_cjk_draw() works in, from asking for a letter until it is drawn. The PS2
 * has one core, and no atomic exchange. */
#if defined(_EE)
static void hold_ink(void) {}
static void release_ink(void) {}
#else
static MpxAtomicUInt g_ink_held;
static void hold_ink(void) {
  while (atomic_exchange_explicit(&g_ink_held, 1u, memory_order_acquire) != 0u) {
  }
}
static void release_ink(void) {
  atomic_store_explicit(&g_ink_held, 0u, memory_order_release);
}
#endif

static bool ink_kept(const InkEntry *e, uint32_t key) {
  return e->key == key && g_ink_at - e->at <= INK_BYTES;
}

static const InkEntry *ink_of(uint32_t cp, uint8_t font_px, bool crt) {
  static MpxCjkInk ink;
  const uint32_t key = cp | (uint32_t)font_px << 20 | (crt ? 1u << 27 : 0u);
  InkEntry *set = g_inks[(key * UINT32_C(2654435761) >> 16) % INK_SETS];
  InkEntry *slot = &set[0];
  for (size_t i = 0u; i < INK_WAYS; ++i) {
    if (ink_kept(&set[i], key))
      return &set[i];
    /* The one drawn longest ago, or an empty one. */
    if (set[i].key == 0u ||
        (slot->key != 0u && g_ink_at - set[i].at > g_ink_at - slot->at))
      slot = &set[i];
  }
  if (!mpx_cjk_draw(cp, font_px, crt, &ink))
    return NULL;
  const uint32_t bytes = (uint32_t)ink.stride * ink.height;
  /* A picture is never in two pieces. */
  if (g_ink_at % INK_BYTES + bytes > INK_BYTES)
    g_ink_at += INK_BYTES - g_ink_at % INK_BYTES;
  if (g_ink_at > UINT32_MAX - 2u * INK_BYTES) {
    memset(g_inks, 0, sizeof(g_inks));
    g_ink_at = 0u;
  }
  *slot = (InkEntry){key,        g_ink_at,      ink.width,    ink.height,
                     ink.stride, ink.bearing_x, ink.bearing_y};
  memcpy(&g_ink_ring[g_ink_at % INK_BYTES], ink.rows, bytes);
  g_ink_at += bytes;
  return slot;
}

static void draw_glyph_run(MpxFbRenderer *r, const MpxFbTarget *t,
                           const MpxDrawList *list, const MpxDrawCmd *cmd,
                           int32_t vw, int32_t vh, FbRectI32 clip) {
  if (cmd->data.glyph_run.text_offset >= MPX_DRAWLIST_TEXT_ARENA) {
    return;
  }
  const char *text = &list->text_arena[cmd->data.glyph_run.text_offset];
  size_t max_len = MPX_DRAWLIST_TEXT_ARENA - cmd->data.glyph_run.text_offset;
  size_t len = cmd->data.glyph_run.text_len;
  if (len > max_len) {
    len = max_len;
  }
  if (len == 0u) {
    return;
  }

  FbRectI32 rc = map_rect(cmd->rect, vw, vh, (int32_t)t->width,
                          (int32_t)t->height);
  FbRectI32 vis = rect_intersect(rc, clip);
  if (vis.x0 >= vis.x1 || vis.y0 >= vis.y1) {
    return;
  }

  uint8_t font_px = cmd->data.glyph_run.font_size_px;
  if (vh > 0 && vh != (int32_t)t->height) {
    int32_t scaled = scale_coord(font_px, vh, (int32_t)t->height);
    font_px = (uint8_t)(scaled < 10 ? 10 : (scaled > 120 ? 120 : scaled));
  }
  uint8_t is_t4 = t->even_scanlines ? 1u : 0u;
  uint16_t scale_q8 = 256u;
  const MpxFontFace *face = mpx_font_atlas_select(font_px, is_t4, &scale_q8);
  const uint8_t *atlas = mpx_font_atlas_pixels();

  int32_t total_w = mpx_font_measure_text_px(text, len, font_px, is_t4);
  int32_t start_x = rc.x0;
  if (cmd->data.glyph_run.align == (uint8_t)MPX_ALIGN_CENTER) {
    start_x = rc.x0 + ((rc.x1 - rc.x0) - total_w) / 2;
  } else if (cmd->data.glyph_run.align == (uint8_t)MPX_ALIGN_RIGHT) {
    start_x = rc.x1 - total_w;
  }
  if (start_x < rc.x0) {
    start_x = rc.x0;
  }

  int32_t cap_h = ((int32_t)face->cap_height * (int32_t)scale_q8 + 128) >> 8;
  int32_t baseline_y =
      rc.y0 + ((rc.y1 - rc.y0) + cap_h) / 2 +
      scale_coord(cmd->data.glyph_run.drop, vh, (int32_t)t->height);

  uint8_t fg_r = (uint8_t)((cmd->color >> 24) & 0xFFu);
  uint8_t fg_g = (uint8_t)((cmd->color >> 16) & 0xFFu);
  uint8_t fg_b = (uint8_t)((cmd->color >> 8) & 0xFFu);
  uint8_t fg_a = (uint8_t)(cmd->color & 0xFFu);
  if (fg_a == 0u) {
    return;
  }

  const char *p = text;
  const char *end = text + len;
  int32_t pen_x_q8 = start_x * 256;

  while (p < end) {
    uint32_t cp = mpx_utf8_next(&p, end);
    if (mpx_cjk_has(cp)) {
      const int32_t gx0 = (pen_x_q8 + 128) / 256, gy0 = baseline_y;
      pen_x_q8 += 256 * mpx_cjk_advance(cp, font_px, is_t4 != 0u);
      hold_ink();
      const InkEntry *ink = ink_of(cp, font_px, is_t4 != 0u);
      if (ink == NULL) {
        release_ink();
        continue;
      }
      const uint8_t *rows = &g_ink_ring[ink->at % INK_BYTES];
      for (int32_t gy = 0; gy < ink->height; ++gy) {
        const int32_t py = gy0 + ink->bearing_y + gy;
        for (int32_t gx = 0; gx < ink->width; ++gx) {
          const int32_t px = gx0 + ink->bearing_x + gx;
          if (py < vis.y0 || py >= vis.y1 || px < vis.x0 || px >= vis.x1)
            continue;
          const uint8_t ga =
              mpx_cjk_alpha(rows, ink->stride, (size_t)gx, (size_t)gy);
          blend_pixel(t, px, py, fg_r, fg_g, fg_b,
                      (uint8_t)(((uint32_t)fg_a * ga + 127u) / 255u));
        }
      }
      release_ink();
      r->glyphs_rendered++;
      continue;
    }
    const MpxFontGlyph *g = &face->glyphs[mpx_font_atlas_slot(cp)];
    if (g->width > 0u && g->height > 0u) {
      const uint8_t *gpix = atlas + g->offset;
      if (scale_q8 == 256u) {
        int32_t gx0 = ((pen_x_q8 + 128) / 256) + (int32_t)g->bearing_x;
        int32_t gy0 = baseline_y + (int32_t)g->bearing_y;
        for (uint8_t gy = 0u; gy < g->height; ++gy) {
          int32_t py = gy0 + (int32_t)gy;
          if (py < vis.y0 || py >= vis.y1) {
            continue;
          }
          const uint8_t *grow = gpix + (size_t)gy * g->width;
          for (uint8_t gx = 0u; gx < g->width; ++gx) {
            int32_t px = gx0 + (int32_t)gx;
            if (px < vis.x0 || px >= vis.x1) {
              continue;
            }
            uint8_t ga = grow[gx];
            if (ga > 0u) {
              uint8_t eff = (uint8_t)(((uint32_t)fg_a * ga + 127u) / 255u);
              blend_pixel(t, px, py, fg_r, fg_g, fg_b, eff);
            }
          }
        }
      } else {
        int32_t gx0_q8 = pen_x_q8 + (int32_t)g->bearing_x * (int32_t)scale_q8;
        int32_t gy0_q8 =
            baseline_y * 256 + (int32_t)g->bearing_y * (int32_t)scale_q8;
        int32_t out_w = ((int32_t)g->width * (int32_t)scale_q8 + 255) / 256;
        int32_t out_h = ((int32_t)g->height * (int32_t)scale_q8 + 255) / 256;
        int32_t ix0 = gx0_q8 >= 0 ? (gx0_q8 / 256) : -((255 - gx0_q8) / 256);
        int32_t iy0 = gy0_q8 >= 0 ? (gy0_q8 / 256) : -((255 - gy0_q8) / 256);
        for (int32_t oy = 0; oy < out_h; ++oy) {
          int32_t py = iy0 + oy;
          if (py < vis.y0 || py >= vis.y1) {
            continue;
          }
          int32_t sy_q8 = (int32_t)(((int64_t)(py * 256 + 128 - gy0_q8) * 256) /
                                    (int32_t)scale_q8) -
                          128;
          int32_t y0 = sy_q8 >= 0 ? (sy_q8 / 256) : -((255 - sy_q8) / 256);
          int32_t fy = sy_q8 - y0 * 256;
          for (int32_t ox = 0; ox < out_w; ++ox) {
            int32_t px = ix0 + ox;
            if (px < vis.x0 || px >= vis.x1) {
              continue;
            }
            int32_t sx_q8 =
                (int32_t)(((int64_t)(px * 256 + 128 - gx0_q8) * 256) /
                          (int32_t)scale_q8) -
                128;
            int32_t x0 = sx_q8 >= 0 ? (sx_q8 / 256) : -((255 - sx_q8) / 256);
            int32_t fx = sx_q8 - x0 * 256;
            uint32_t a00 = (x0 >= 0 && y0 >= 0 && x0 < g->width && y0 < g->height)
                               ? gpix[(size_t)y0 * g->width + (size_t)x0]
                               : 0u;
            uint32_t a10 = (x0 + 1 >= 0 && y0 >= 0 && x0 + 1 < g->width && y0 < g->height)
                               ? gpix[(size_t)y0 * g->width + (size_t)(x0 + 1)]
                               : 0u;
            uint32_t a01 = (x0 >= 0 && y0 + 1 >= 0 && x0 < g->width && y0 + 1 < g->height)
                               ? gpix[(size_t)(y0 + 1) * g->width + (size_t)x0]
                               : 0u;
            uint32_t a11 = (x0 + 1 >= 0 && y0 + 1 >= 0 && x0 + 1 < g->width &&
                            y0 + 1 < g->height)
                               ? gpix[(size_t)(y0 + 1) * g->width + (size_t)(x0 + 1)]
                               : 0u;
            uint32_t top = a00 * (uint32_t)(256 - fx) + a10 * (uint32_t)fx;
            uint32_t bot = a01 * (uint32_t)(256 - fx) + a11 * (uint32_t)fx;
            uint8_t ga = (uint8_t)((top * (uint32_t)(256 - fy) + bot * (uint32_t)fy + 32768u) >> 16);
            if (ga > 0u) {
              uint8_t eff = (uint8_t)(((uint32_t)fg_a * ga + 127u) / 255u);
              blend_pixel(t, px, py, fg_r, fg_g, fg_b, eff);
            }
          }
        }
      }
      r->glyphs_rendered++;
    }
    pen_x_q8 += (int32_t)g->advance_px * (int32_t)scale_q8;
  }
}

/* Reads the next n screen pixels of a source row as RGB. *sx and *rest hold
 * the source column between calls. */
static void read_video_span(const MpxFbVideoFrame *vf, uint32_t sy,
                            uint32_t span, uint32_t *sx, uint32_t *rest,
                            int32_t n, PixelSpan *out) {
  uint8_t luma[PIXEL_SPAN], cb[PIXEL_SPAN], cr[PIXEL_SPAN];
  const uint8_t *row = vf->y_or_rgba + (size_t)sy * vf->y_stride;
  const bool rgba = vf->format == MPX_FB_VIDEO_RGBA8888;
  const bool colour = vf->u_plane != NULL && vf->v_plane != NULL;
  const uint8_t *u = colour ? vf->u_plane + (size_t)(sy >> 1) * vf->uv_stride
                            : NULL;
  const uint8_t *v = colour ? vf->v_plane + (size_t)(sy >> 1) * vf->uv_stride
                            : NULL;
  for (int32_t i = 0; i < n; ++i) {
    uint32_t at = *sx < vf->width ? *sx : (uint32_t)vf->width - 1u;
    if (rgba) {
      out->r[i] = row[at * 4u];
      out->g[i] = row[at * 4u + 1u];
      out->b[i] = row[at * 4u + 2u];
    } else {
      luma[i] = row[at];
      cb[i] = colour ? u[at >> 1] : 128u;
      cr[i] = colour ? v[at >> 1] : 128u;
    }
    for (*rest += vf->width; *rest >= span; *rest -= span) {
      ++*sx;
    }
  }
  if (rgba) {
    return;
  }
  /* BT.601 in 8.8 fixed point. */
  const int32_t black = vf->full_range ? 0 : 16;
  const int32_t gain = vf->full_range ? 256 : 298;
  const int32_t rv = vf->full_range ? 359 : 409;
  const int32_t gu = vf->full_range ? 88 : 100;
  const int32_t gv = vf->full_range ? 183 : 208;
  const int32_t bu = vf->full_range ? 454 : 516;
  for (int32_t i = 0; i < n; ++i) {
    int32_t c = ((int32_t)luma[i] - black) * gain + 128;
    int32_t d = (int32_t)cb[i] - 128;
    int32_t e = (int32_t)cr[i] - 128;
    out->r[i] = clamp_u8_i32((c + rv * e) >> 8);
    out->g[i] = clamp_u8_i32((c - gu * d - gv * e) >> 8);
    out->b[i] = clamp_u8_i32((c + bu * d) >> 8);
  }
}

static void draw_video_plane(MpxFbRenderer *r, const MpxFbTarget *t,
                             FbRectI32 rc, FbRectI32 clip,
                             const MpxDrawCmd *cmd, int32_t radius_px) {
  int32_t w = rc.x1 - rc.x0;
  int32_t h = rc.y1 - rc.y0;
  if (w <= 0 || h <= 0) {
    return;
  }
  draw_round_rect(t, rc, clip, cmd->data.video_plane.letterbox_color, 0u, 0,
                  radius_px);

  MpxFbVideoFrame vf;
  memset(&vf, 0, sizeof(vf));
  bool have_frame =
      (r->video_hook.pull_frame != NULL &&
       r->video_hook.pull_frame(r->video_hook.ctx, r->video_position_ms, &vf) ==
           MPX_OK &&
       vf.y_or_rgba != NULL && vf.width > 0u && vf.height > 0u);

  if (!have_frame) {
    /* Subtle dark cinema theater backdrop when player is idle/buffering */
    FbRectI32 vis = rect_intersect(rc, clip);
    for (int32_t y = vis.y0; y < vis.y1; ++y) {
      int32_t dy = y - rc.y0;
      int32_t v_q8 = ((dy * 2 + 1) * 128) / h;
      for (int32_t x = vis.x0; x < vis.x1; ++x) {
        int32_t dx = x - rc.x0;
        uint8_t cov = 255u;
        if (radius_px > 0) {
          cov = sdf_cov_u8(
              sdf_round_box_q4(dx, dy, w, h, radius_px, MPX_CORNER_ALL));
          if (cov == 0u) {
            continue;
          }
        }
        uint8_t cr = 0u, cg = 0u, cb = 0u;
        int32_t u_q8 = ((dx * 2 + 1) * 128) / w;
        cinema_fallback_rgb(1101u + cmd->data.video_plane.plane_id, u_q8, v_q8,
                            x, y, &cr, &cg, &cb);
        blend_pixel(t, x, y, cr, cg, cb, cov);
      }
    }
    r->video_planes_rendered++;
    return;
  }

  /* Aspect-fit decoded picture inside rc */
  bool shaped = vf.aspect_w > 0u && vf.aspect_h > 0u;
  int32_t aspect_w = shaped ? vf.aspect_w : vf.width;
  int32_t aspect_h = shaped ? vf.aspect_h : vf.height;
  int32_t fit_w = w;
  int32_t fit_h = (int32_t)(((int64_t)w * aspect_h) / aspect_w);
  if (fit_h > h) {
    fit_h = h;
    fit_w = (int32_t)(((int64_t)h * aspect_w) / aspect_h);
  }
  if (fit_w <= 0 || fit_h <= 0) {
    return;
  }
  FbRectI32 dst = {rc.x0 + (w - fit_w) / 2, rc.y0 + (h - fit_h) / 2,
                   rc.x0 + (w - fit_w) / 2 + fit_w,
                   rc.y0 + (h - fit_h) / 2 + fit_h};
  FbRectI32 vis = rect_intersect(dst, clip);
  if (vis.x0 >= vis.x1 || vis.y0 >= vis.y1) {
    return;
  }

  int32_t above_sy = -1; /* source row of the line above */
  for (int32_t y = vis.y0; y < vis.y1; ++y) {
    int32_t dy = y - dst.y0;
    int32_t sy = (int32_t)(((int64_t)dy * vf.height) / fit_h);
    if (sy >= vf.height) {
      sy = vf.height - 1;
    }
    uint32_t *out = &t->pixels[(size_t)y * t->stride_px + (size_t)vis.x0];
    if (radius_px <= 0 && sy == above_sy) {
      memcpy(out, out - t->stride_px,
             (size_t)(vis.x1 - vis.x0) * sizeof(*out));
      continue;
    }
    above_sy = sy;
    /* column / fit_w is the source column. A division per pixel would cost
     * more than the colour conversion. */
    uint32_t span = (uint32_t)fit_w;
    uint64_t column = (uint64_t)(vis.x0 - dst.x0) * vf.width;
    uint32_t sx = (uint32_t)(column / span);
    uint32_t rest = (uint32_t)(column % span);
    for (int32_t x = vis.x0; x < vis.x1;) {
      PixelSpan px;
      int32_t n = vis.x1 - x < PIXEL_SPAN ? vis.x1 - x : PIXEL_SPAN;
      read_video_span(&vf, (uint32_t)sy, span, &sx, &rest, n, &px);
      if (radius_px <= 0) {
        pack_span(t->format, &px, n, out + (x - vis.x0));
        x += n;
        continue;
      }
      for (int32_t i = 0; i < n; ++i, ++x) {
        blend_pixel(t, x, y, px.r[i], px.g[i], px.b[i],
                    sdf_cov_u8(sdf_round_box_q4(x - rc.x0, y - rc.y0, w, h,
                                                radius_px, MPX_CORNER_ALL)));
      }
    }
  }
  r->video_planes_rendered++;
}

/* ============================================================================
 * Public API
 * ============================================================================ */

void mpx_fb_renderer_init(MpxFbRenderer *r, uint8_t *tex_pool_opt,
                          size_t tex_pool_cap) {
  if (r == NULL) {
    return;
  }
  memset(r, 0, sizeof(*r));
  r->tex_pool = tex_pool_opt;
  r->tex_pool_cap = tex_pool_opt != NULL ? tex_pool_cap : 0u;
}

void mpx_fb_renderer_set_video_hook(MpxFbRenderer *r, MpxFbVideoHook hook) {
  if (r != NULL) {
    r->video_hook = hook;
  }
}

void mpx_fb_renderer_set_video_position_ms(MpxFbRenderer *r,
                                           uint64_t position_ms) {
  if (r != NULL) {
    r->video_position_ms = position_ms;
  }
}

MpxStatus mpx_fb_upload_texture(MpxFbRenderer *r, uint32_t texture_id,
                                uint16_t width, uint16_t height,
                                const uint8_t *rgba_pixels, size_t byte_len) {
  if (r == NULL || texture_id == 0u || width == 0u || height == 0u ||
      rgba_pixels == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  if (width > SIZE_MAX / 4u / height)
    return MPX_ERR_INVALID_ARG;
  size_t required = (size_t)width * (size_t)height * 4u;
  if (byte_len < required) {
    return MPX_ERR_INVALID_ARG;
  }

  size_t slot_idx = MPX_FB_MAX_TEXTURES;
  for (size_t i = 0u; i < MPX_FB_MAX_TEXTURES; ++i) {
    if (r->textures[i].in_use && r->textures[i].texture_id == texture_id) {
      slot_idx = i;
      break;
    }
    if (!r->textures[i].in_use && slot_idx == MPX_FB_MAX_TEXTURES) {
      slot_idx = i;
    }
  }
  if (slot_idx == MPX_FB_MAX_TEXTURES) {
    return MPX_ERR_CAPACITY;
  }

  MpxFbTexSlot *slot = &r->textures[slot_idx];
  /* A hero and posters have different footprints. Keep the live data
   * packed so all slots share the full pool without fixed-size slices. */
  size_t available = r->tex_pool_cap - r->tex_pool_used + slot->byte_len;
  uint16_t dst_w = width, dst_h = height;
  while ((size_t)dst_w * dst_h * 4u > available && dst_w > 1u && dst_h > 1u) {
    dst_w = (uint16_t)((dst_w + 1u) >> 1);
    dst_h = (uint16_t)((dst_h + 1u) >> 1);
  }
  size_t bytes = (size_t)dst_w * dst_h * 4u;
  if (bytes > available || bytes > UINT32_MAX ||
      r->tex_pool_used - slot->byte_len > UINT32_MAX - bytes)
    return MPX_ERR_CAPACITY;
  if (slot->in_use)
    (void)mpx_fb_destroy_texture(r, texture_id);
  slot->pool_offset = (uint32_t)r->tex_pool_used;
  slot->byte_len = (uint32_t)bytes;
  uint8_t *dst = r->tex_pool + slot->pool_offset;
  r->tex_pool_used += bytes;
  if (dst_w == width && dst_h == height) {
    memcpy(dst, rgba_pixels, bytes);
  } else {
    for (uint16_t y = 0u; y < dst_h; ++y) {
      uint32_t sy = ((uint32_t)y * height) / dst_h;
      for (uint16_t x = 0u; x < dst_w; ++x) {
        uint32_t sx = ((uint32_t)x * width) / dst_w;
        memcpy(dst + ((size_t)y * dst_w + x) * 4u,
               rgba_pixels + ((size_t)sy * width + sx) * 4u, 4u);
      }
    }
  }

  r->texture_changes++;
  slot->in_use = true;
  slot->texture_id = texture_id;
  slot->width = dst_w;
  slot->height = dst_h;
  slot->avg_rgba = ((uint32_t)rgba_pixels[0] << 24) |
                   ((uint32_t)rgba_pixels[1] << 16) |
                   ((uint32_t)rgba_pixels[2] << 8) | rgba_pixels[3];
  return MPX_OK;
}

MpxStatus mpx_fb_destroy_texture(MpxFbRenderer *r, uint32_t texture_id) {
  if (r == NULL || texture_id == 0u) {
    return MPX_ERR_INVALID_ARG;
  }
  for (size_t i = 0u; i < MPX_FB_MAX_TEXTURES; ++i) {
    if (r->textures[i].in_use && r->textures[i].texture_id == texture_id) {
      size_t offset = r->textures[i].pool_offset;
      uint32_t bytes = r->textures[i].byte_len;
      r->tex_pool_used -= bytes;
      memmove(r->tex_pool + offset, r->tex_pool + offset + bytes,
              r->tex_pool_used - offset);
      for (size_t j = 0; j < MPX_FB_MAX_TEXTURES; ++j) {
        if (r->textures[j].pool_offset > offset)
          r->textures[j].pool_offset -= bytes;
      }
      memset(&r->textures[i], 0, sizeof(r->textures[i]));
      r->texture_changes++;
      return MPX_OK;
    }
  }
  return MPX_ERR_NOT_FOUND;
}

MpxStatus mpx_fb_render_drawlist(MpxFbRenderer *r, const MpxFbTarget *target,
                                 const MpxDrawList *list) {
  if (r == NULL || target == NULL || list == NULL || target->pixels == NULL ||
      target->width == 0u || target->height == 0u ||
      target->stride_px < target->width) {
    return MPX_ERR_INVALID_ARG;
  }
  const uint32_t band_y1 = r->band_y1 != 0u ? r->band_y1 : target->height;
  if (band_y1 > target->height || r->band_y0 >= band_y1) {
    return MPX_ERR_INVALID_ARG;
  }

  /* Clear canvas to Multiplex canonical background color */
  uint32_t bg = mpx_multiplex_palette().bg_canvas;
  uint32_t clear_px = pack_pixel(
      target->format, (uint8_t)((bg >> 24) & 0xFFu),
      (uint8_t)((bg >> 16) & 0xFFu), (uint8_t)((bg >> 8) & 0xFFu), 255u);
  for (uint32_t y = r->band_y0; y < band_y1; ++y) {
    uint32_t *row = &target->pixels[(size_t)y * target->stride_px];
    for (uint32_t x = 0u; x < target->width; ++x) {
      row[x] = clear_px;
    }
  }

  int32_t vw = list->layout.viewport.w > 0 ? list->layout.viewport.w
                                           : (int32_t)target->width;
  int32_t vh = list->layout.viewport.h > 0 ? list->layout.viewport.h
                                           : (int32_t)target->height;

  FbRectI32 clip_stack[MPX_MAX_CLIP_DEPTH + 1];
  int clip_top = 0;
  clip_stack[0] = (FbRectI32){0, (int32_t)r->band_y0,
                              (int32_t)target->width, (int32_t)band_y1};

  for (size_t i = 0u; i < list->cmd_count; ++i) {
    const MpxDrawCmd *cmd = &list->cmds[i];
    FbRectI32 clip = clip_stack[clip_top];
    FbRectI32 rc = map_rect(cmd->rect, vw, vh, (int32_t)target->width,
                            (int32_t)target->height);
    int32_t stroke = scale_coord(cmd->stroke_px, vh, (int32_t)target->height);
    if (cmd->stroke_px > 0u && stroke < 1) {
      stroke = 1;
    }

    switch ((MpxDrawCmdType)cmd->type) {
    case MPX_DRAW_CLIP_PUSH:
      if (clip_top < MPX_MAX_CLIP_DEPTH) {
        clip_top++;
        clip_stack[clip_top] = rect_intersect(clip, rc);
      }
      break;
    case MPX_DRAW_CLIP_POP:
      if (clip_top > 0) {
        clip_top--;
      }
      break;
    case MPX_DRAW_FILL_RECT:
      draw_round_rect(target, rc, clip, cmd->color,
                      cmd->data.fill_rect.border_color, stroke, 0);
      break;
    case MPX_DRAW_ROUND_RECT_9SLICE: {
      int32_t rad = scale_coord(cmd->data.round_rect.radius_px, vh,
                                (int32_t)target->height);
      draw_round_rect(target, rc, clip, cmd->color,
                      cmd->data.round_rect.border_color, stroke, rad);
      break;
    }
    case MPX_DRAW_TEXTURE_QUAD: {
      int32_t rad = scale_coord(cmd->data.texture_quad.radius_px, vh,
                                (int32_t)target->height);
      draw_texture_quad(r, target, rc, clip, cmd, rad);
      break;
    }
    case MPX_DRAW_GLYPH_RUN:
      draw_glyph_run(r, target, list, cmd, vw, vh, clip);
      break;
    case MPX_DRAW_VIDEO_PLANE: {
      int32_t rad = scale_coord(cmd->data.video_plane.radius_px, vh,
                                (int32_t)target->height);
      draw_video_plane(r, target, rc, clip, cmd, rad);
      break;
    }
    case MPX_DRAW_GRADIENT_QUAD: {
      int32_t rad = scale_coord(cmd->data.gradient_quad.radius_px, vh,
                                (int32_t)target->height);
      draw_gradient_quad(target, rc, clip, cmd, rad);
      break;
    }
    case MPX_DRAW_SHADOW_RECT: {
      int32_t rad = scale_coord(cmd->data.shadow_rect.radius_px, vh,
                                (int32_t)target->height);
      int32_t spread = scale_coord(cmd->data.shadow_rect.spread_px, vh,
                                   (int32_t)target->height);
      draw_shadow_rect(target, rc, clip, cmd->color, rad, spread);
      break;
    }
    default:
      break;
    }
    r->cmds_rendered++;
  }

  r->frames_rendered++;
  return MPX_OK;
}
