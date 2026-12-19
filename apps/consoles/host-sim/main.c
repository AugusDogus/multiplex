/*
 * Multiplex Host Reference Presenter & Tier 4 480i Degradation Gate
 *
 * Strictly a host-side software verification oracle: console runtimes submit
 * MpxDrawList GPU quads directly to GX / GS / NV2A / RSX / Xenos / deko3d /
 * piglet / DX12 without CPU framebuffer rasterization.
 */
#include "mpx_app.h"
#include "mpx_core.h"
#include "mpx_font_atlas.h"
#include "mpx_hal.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ============================================================================
 * Pure C11 Minimal PNG Writer (Zero External Dependencies)
 * ============================================================================ */

static uint32_t crc32_update(uint32_t crc, const uint8_t *buf, size_t len) {
  uint32_t c = crc ^ UINT32_C(0xFFFFFFFF);
  for (size_t i = 0u; i < len; ++i) {
    c ^= buf[i];
    for (int k = 0; k < 8; ++k) {
      c = (c & 1u) ? (UINT32_C(0xEDB88320) ^ (c >> 1)) : (c >> 1);
    }
  }
  return c ^ UINT32_C(0xFFFFFFFF);
}

static void write_be32(FILE *f, uint32_t v) {
  uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8),
                  (uint8_t)(v & 0xFFu)};
  fwrite(b, 1, 4, f);
}

static void write_png_chunk(FILE *f, const char type[4], const uint8_t *data,
                            uint32_t len) {
  write_be32(f, len);
  fwrite(type, 1, 4, f);
  if (len > 0u) {
    fwrite(data, 1, len, f);
  }
  uint32_t crc = crc32_update(0u, (const uint8_t *)type, 4u);
  if (len > 0u) {
    crc = crc32_update(crc, data, len);
  }
  write_be32(f, crc);
}

static bool write_rgba_png(const char *path, const uint32_t *rgba, uint32_t w,
                           uint32_t h) {
  FILE *f = fopen(path, "wb");
  if (f == NULL) {
    fprintf(stderr, "ERROR: unable to open %s for writing\n", path);
    return false;
  }

  static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
  fwrite(sig, 1, 8, f);

  uint8_t ihdr[13] = {
      (uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8),
      (uint8_t)(w & 0xFFu), (uint8_t)(h >> 24), (uint8_t)(h >> 16),
      (uint8_t)(h >> 8), (uint8_t)(h & 0xFFu),
      8, /* bit depth */
      2, /* color type: truecolor RGB */
      0, 0, 0};
  write_png_chunk(f, "IHDR", ihdr, 13u);

  size_t stride = 1u + (size_t)w * 3u;
  size_t raw_len = stride * (size_t)h;
  uint8_t *raw = (uint8_t *)malloc(raw_len);
  if (raw == NULL) {
    fclose(f);
    return false;
  }

  uint32_t s1 = 1u;
  uint32_t s2 = 0u;
  for (uint32_t y = 0u; y < h; ++y) {
    uint8_t *dst = raw + (size_t)y * stride;
    dst[0] = 0u;
    s1 = (s1 + dst[0]) % 65521u;
    s2 = (s2 + s1) % 65521u;
    for (uint32_t x = 0u; x < w; ++x) {
      uint32_t px = rgba[(size_t)y * w + x];
      uint8_t r = (uint8_t)((px >> 24) & 0xFFu);
      uint8_t g = (uint8_t)((px >> 16) & 0xFFu);
      uint8_t b = (uint8_t)((px >> 8) & 0xFFu);
      dst[1u + x * 3u + 0u] = r;
      dst[1u + x * 3u + 1u] = g;
      dst[1u + x * 3u + 2u] = b;
      s1 = (s1 + r) % 65521u;
      s2 = (s2 + s1) % 65521u;
      s1 = (s1 + g) % 65521u;
      s2 = (s2 + s1) % 65521u;
      s1 = (s1 + b) % 65521u;
      s2 = (s2 + s1) % 65521u;
    }
  }

  size_t max_blocks = (raw_len + 65534u) / 65535u;
  size_t zcap = 2u + raw_len + max_blocks * 5u + 4u;
  uint8_t *zbuf = (uint8_t *)malloc(zcap);
  if (zbuf == NULL) {
    free(raw);
    fclose(f);
    return false;
  }

  size_t zp = 0u;
  zbuf[zp++] = 0x78u;
  zbuf[zp++] = 0x01u;

  size_t off = 0u;
  while (off < raw_len) {
    size_t chunk = raw_len - off;
    if (chunk > 65535u) {
      chunk = 65535u;
    }
    bool final_blk = (off + chunk == raw_len);
    uint16_t len16 = (uint16_t)chunk;
    uint16_t nlen16 = (uint16_t)(~len16);
    zbuf[zp++] = final_blk ? 0x01u : 0x00u;
    zbuf[zp++] = (uint8_t)(len16 & 0xFFu);
    zbuf[zp++] = (uint8_t)(len16 >> 8);
    zbuf[zp++] = (uint8_t)(nlen16 & 0xFFu);
    zbuf[zp++] = (uint8_t)(nlen16 >> 8);
    memcpy(zbuf + zp, raw + off, chunk);
    zp += chunk;
    off += chunk;
  }

  uint32_t adler = (s2 << 16) | s1;
  zbuf[zp++] = (uint8_t)(adler >> 24);
  zbuf[zp++] = (uint8_t)(adler >> 16);
  zbuf[zp++] = (uint8_t)(adler >> 8);
  zbuf[zp++] = (uint8_t)(adler & 0xFFu);

  write_png_chunk(f, "IDAT", zbuf, (uint32_t)zp);
  write_png_chunk(f, "IEND", NULL, 0u);

  free(zbuf);
  free(raw);
  fclose(f);
  return true;
}

/* ============================================================================
 * Color Math, SDF Helpers & WCAG 2.1 Luminance Audit
 * ============================================================================ */

static double clamp01(double v) {
  if (v < 0.0) {
    return 0.0;
  }
  if (v > 1.0) {
    return 1.0;
  }
  return v;
}

static double smoothstep(double e0, double e1, double x) {
  double t = clamp01((x - e0) / (e1 - e0));
  return t * t * (3.0 - 2.0 * t);
}

/* 4x4 Bayer ordered dithering offset in [-0.46875, +0.46875] LSB (+/- 1/255 ramp) */
static double bayer4x4_dither(int32_t x, int32_t y) {
  static const uint8_t k_bayer4[4][4] = {
      {0u, 8u, 2u, 10u},
      {12u, 4u, 14u, 6u},
      {3u, 11u, 1u, 9u},
      {15u, 7u, 13u, 5u},
  };
  uint32_t bx = (uint32_t)x & 3u;
  uint32_t by = (uint32_t)y & 3u;
  return ((double)k_bayer4[by][bx] + 0.5) / 16.0 - 0.5;
}

static uint32_t quantize_u8_dither(double v255, double dither) {
  double s = v255 + dither + 0.5;
  if (s <= 0.0) {
    return 0u;
  }
  if (s >= 255.0) {
    return 255u;
  }
  return (uint32_t)s;
}

static uint32_t pack_rgba(double r, double g, double b, double a) {
  uint32_t ir = (uint32_t)(clamp01(r) * 255.0 + 0.5);
  uint32_t ig = (uint32_t)(clamp01(g) * 255.0 + 0.5);
  uint32_t ib = (uint32_t)(clamp01(b) * 255.0 + 0.5);
  uint32_t ia = (uint32_t)(clamp01(a) * 255.0 + 0.5);
  return (ir << 24) | (ig << 16) | (ib << 8) | ia;
}

static uint32_t pack_rgba_dither(double r, double g, double b, double a,
                                 int32_t x, int32_t y) {
  double d = bayer4x4_dither(x, y);
  uint32_t ir = quantize_u8_dither(clamp01(r) * 255.0, d);
  uint32_t ig = quantize_u8_dither(clamp01(g) * 255.0, d);
  uint32_t ib = quantize_u8_dither(clamp01(b) * 255.0, d);
  uint32_t ia = (uint32_t)(clamp01(a) * 255.0 + 0.5);
  return (ir << 24) | (ig << 16) | (ib << 8) | ia;
}

static uint32_t scale_alpha(uint32_t rgba, uint32_t alpha_scale_255) {
  uint32_t a = rgba & 0xFFu;
  uint32_t na = (a * alpha_scale_255 + 127u) / 255u;
  return (rgba & UINT32_C(0xFFFFFF00)) | na;
}

static uint32_t blend_rgba(uint32_t dst, uint32_t src) {
  uint32_t sa = src & 0xFFu;
  if (sa == 0xFFu) {
    return src;
  }
  if (sa == 0u) {
    return dst;
  }
  uint32_t sr = (src >> 24) & 0xFFu;
  uint32_t sg = (src >> 16) & 0xFFu;
  uint32_t sb = (src >> 8) & 0xFFu;
  uint32_t dr = (dst >> 24) & 0xFFu;
  uint32_t dg = (dst >> 16) & 0xFFu;
  uint32_t db = (dst >> 8) & 0xFFu;
  uint32_t inv = 255u - sa;
  uint32_t or_ = (sr * sa + dr * inv + 127u) / 255u;
  uint32_t og = (sg * sa + dg * inv + 127u) / 255u;
  uint32_t ob = (sb * sa + db * inv + 127u) / 255u;
  return (or_ << 24) | (og << 16) | (ob << 8) | 0xFFu;
}

static double srgb_to_linear(uint8_t c) {
  double v = (double)c / 255.0;
  return v <= 0.04045 ? (v / 12.92) : pow((v + 0.055) / 1.055, 2.4);
}

static double relative_luminance(uint32_t rgba) {
  double r = srgb_to_linear((uint8_t)((rgba >> 24) & 0xFFu));
  double g = srgb_to_linear((uint8_t)((rgba >> 16) & 0xFFu));
  double b = srgb_to_linear((uint8_t)((rgba >> 8) & 0xFFu));
  return 0.2126 * r + 0.7152 * g + 0.0722 * b;
}

static double contrast_ratio(uint32_t fg, uint32_t bg) {
  uint32_t comp_fg = blend_rgba(bg, fg);
  double l1 = relative_luminance(comp_fg);
  double l2 = relative_luminance(bg);
  double hi = l1 > l2 ? l1 : l2;
  double lo = l1 > l2 ? l2 : l1;
  return (hi + 0.05) / (lo + 0.05);
}

static double perceptual_luma_255(uint32_t rgba) {
  double r = (double)((rgba >> 24) & 0xFFu);
  double g = (double)((rgba >> 16) & 0xFFu);
  double b = (double)((rgba >> 8) & 0xFFu);
  return 0.2126 * r + 0.7152 * g + 0.0722 * b;
}

/* Signed distance to a rounded box with selective corner mask */
static double sdf_rounded_rect(double px, double py, double w, double h,
                               double rad, uint8_t corner_mask) {
  double hw = w * 0.5;
  double hh = h * 0.5;
  double cx = px - hw;
  double cy = py - hh;

  bool right = cx >= 0.0;
  bool bottom = cy >= 0.0;
  uint8_t bit = 0u;
  if (!right && !bottom) {
    bit = MPX_CORNER_TL;
  } else if (right && !bottom) {
    bit = MPX_CORNER_TR;
  } else if (right && bottom) {
    bit = MPX_CORNER_BR;
  } else {
    bit = MPX_CORNER_BL;
  }

  double r = ((corner_mask & bit) != 0u) ? rad : 0.0;
  if (r > hw) {
    r = hw;
  }
  if (r > hh) {
    r = hh;
  }

  double qx = fabs(cx) - (hw - r);
  double qy = fabs(cy) - (hh - r);
  double ox = qx > 0.0 ? qx : 0.0;
  double oy = qy > 0.0 ? qy : 0.0;
  double outside = sqrt(ox * ox + oy * oy);
  double inside = fmin(fmax(qx, qy), 0.0);
  return outside + inside - r;
}

/* ============================================================================
 * Painterly Cinema Poster, Backdrop & Live Video Frame Texture Synthesizer
 * ============================================================================ */

typedef struct SimTexture {
  uint32_t tex_id;
  bool is_video;
  uint32_t w;
  uint32_t h;
  uint32_t *pixels;
} SimTexture;

enum { SIM_TEX_CACHE_MAX = 64 };

typedef struct RgbF {
  double r;
  double g;
  double b;
} RgbF;

static RgbF rgb_hex(uint32_t hex) {
  RgbF c;
  c.r = (double)((hex >> 16) & 0xFFu) / 255.0;
  c.g = (double)((hex >> 8) & 0xFFu) / 255.0;
  c.b = (double)(hex & 0xFFu) / 255.0;
  return c;
}

static RgbF rgb_lerp(RgbF a, RgbF b, double t) {
  t = clamp01(t);
  RgbF out;
  out.r = a.r + (b.r - a.r) * t;
  out.g = a.g + (b.g - a.g) * t;
  out.b = a.b + (b.b - a.b) * t;
  return out;
}

static RgbF rgb_add_glow(RgbF base, RgbF glow, double strength) {
  if (strength <= 0.0) {
    return base;
  }
  RgbF out;
  out.r = clamp01(base.r + glow.r * strength);
  out.g = clamp01(base.g + glow.g * strength);
  out.b = clamp01(base.b + glow.b * strength);
  return out;
}

static double hash2d(int32_t x, int32_t y, uint32_t seed) {
  uint32_t n = ((uint32_t)x * UINT32_C(374761393) +
                (uint32_t)y * UINT32_C(668265263)) ^
               (seed * UINT32_C(2246822519));
  n = (n ^ (n >> 13)) * UINT32_C(1274126177);
  n ^= (n >> 16);
  return (double)(n & 0xFFFFu) / 65535.0;
}

static double value_noise(double x, double y, uint32_t seed) {
  int32_t xi = (int32_t)floor(x);
  int32_t yi = (int32_t)floor(y);
  double xf = x - (double)xi;
  double yf = y - (double)yi;
  double u = xf * xf * (3.0 - 2.0 * xf);
  double v = yf * yf * (3.0 - 2.0 * yf);
  double a = hash2d(xi, yi, seed);
  double b = hash2d(xi + 1, yi, seed);
  double c = hash2d(xi, yi + 1, seed);
  double d = hash2d(xi + 1, yi + 1, seed);
  return (a + (b - a) * u) + ((c + (d - c) * u) - (a + (b - a) * u)) * v;
}

static double fbm(double x, double y, uint32_t seed) {
  double sum = 0.0;
  double amp = 0.5;
  double freq = 1.0;
  for (int i = 0; i < 4; ++i) {
    sum += value_noise(x * freq, y * freq, seed + (uint32_t)i * 19u) * amp;
    freq *= 2.05;
    amp *= 0.5;
  }
  return sum;
}

/* Separable box blur for genuine atmospheric cinema lens bokeh (float-precision) */
static void blur_texture(uint32_t *px, uint32_t w, uint32_t h, int32_t rad,
                         int passes, bool dither_output) {
  size_t total = (size_t)w * (size_t)h;
  RgbF *cur = (RgbF *)malloc(total * sizeof(RgbF));
  RgbF *tmp = (RgbF *)malloc(total * sizeof(RgbF));
  if (cur == NULL || tmp == NULL) {
    free(cur);
    free(tmp);
    return;
  }
  for (size_t i = 0u; i < total; ++i) {
    uint32_t c = px[i];
    cur[i].r = (double)((c >> 24) & 0xFFu);
    cur[i].g = (double)((c >> 16) & 0xFFu);
    cur[i].b = (double)((c >> 8) & 0xFFu);
  }
  for (int p = 0; p < passes; ++p) {
    /* Horizontal pass */
    for (uint32_t y = 0u; y < h; ++y) {
      const RgbF *row_in = cur + (size_t)y * w;
      RgbF *row_out = tmp + (size_t)y * w;
      for (uint32_t x = 0u; x < w; ++x) {
        double sr = 0.0, sg = 0.0, sb = 0.0;
        int32_t x0 = (int32_t)x - rad;
        int32_t x1 = (int32_t)x + rad;
        if (x0 < 0) {
          x0 = 0;
        }
        if (x1 >= (int32_t)w) {
          x1 = (int32_t)w - 1;
        }
        double inv = 1.0 / (double)(x1 - x0 + 1);
        for (int32_t ix = x0; ix <= x1; ++ix) {
          sr += row_in[ix].r;
          sg += row_in[ix].g;
          sb += row_in[ix].b;
        }
        row_out[x].r = sr * inv;
        row_out[x].g = sg * inv;
        row_out[x].b = sb * inv;
      }
    }
    /* Vertical pass */
    for (uint32_t y = 0u; y < h; ++y) {
      int32_t y0 = (int32_t)y - rad;
      int32_t y1 = (int32_t)y + rad;
      if (y0 < 0) {
        y0 = 0;
      }
      if (y1 >= (int32_t)h) {
        y1 = (int32_t)h - 1;
      }
      double inv = 1.0 / (double)(y1 - y0 + 1);
      RgbF *row_out = cur + (size_t)y * w;
      for (uint32_t x = 0u; x < w; ++x) {
        double sr = 0.0, sg = 0.0, sb = 0.0;
        for (int32_t iy = y0; iy <= y1; ++iy) {
          const RgbF *p_in = &tmp[(size_t)iy * w + x];
          sr += p_in->r;
          sg += p_in->g;
          sb += p_in->b;
        }
        row_out[x].r = sr * inv;
        row_out[x].g = sg * inv;
        row_out[x].b = sb * inv;
      }
    }
  }
  for (uint32_t y = 0u; y < h; ++y) {
    for (uint32_t x = 0u; x < w; ++x) {
      const RgbF *c = &cur[(size_t)y * w + x];
      double d = dither_output ? bayer4x4_dither((int32_t)x, (int32_t)y) : 0.0;
      uint32_t r = quantize_u8_dither(c->r, d);
      uint32_t g = quantize_u8_dither(c->g, d);
      uint32_t b = quantize_u8_dither(c->b, d);
      px[(size_t)y * w + x] = (r << 24) | (g << 16) | (b << 8) | 0xFFu;
    }
  }
  free(tmp);
  free(cur);
}

/* Soft studio poster synthesis per item ID */
static RgbF synth_cinema_pixel(uint32_t tex_id, bool is_video, bool is_backdrop,
                               double u, double v) {
  uint32_t base_id = is_backdrop ? (tex_id % 1000u) : tex_id;

  /* --- 1. SOLARIS DRIFT: Hero Backdrop (1101), Video Frame, and Poster (101) --- */
  if (is_video || (is_backdrop && base_id == 101u) || base_id == 101u) {
    /* Deep obsidian/graphite cosmos -> cool silver-slate mist -> crisp white eclipse */
    RgbF sky_top = rgb_hex(0x07080Bu);
    RgbF sky_mid = rgb_hex(0x13161Du);
    RgbF slate_mist = rgb_hex(0x343D4Cu);
    RgbF silver_glow = rgb_hex(0xBCC8D8u);
    RgbF corona_hi = rgb_hex(0xF8FAFCu);

    double neb = fbm(u * 3.8 + 1.2, v * 2.6 + 0.5, 101u);
    RgbF col = rgb_lerp(sky_top, sky_mid, smoothstep(0.0, 0.55, v));
    col = rgb_lerp(col, slate_mist,
                   smoothstep(0.30, 0.85, v + (neb - 0.5) * 0.25) * 0.66);

    /* Sweeping diagonal cool silver cosmic mist band */
    double band_d = fabs((v - 0.58) + (u - 0.55) * 0.28 + (neb - 0.5) * 0.16);
    double band = exp(-band_d * band_d * 24.0);
    col = rgb_add_glow(col, silver_glow, band * 0.34);

    /* Planet & eclipse position tuned per aspect */
    double aspect = (is_video || is_backdrop) ? 1.85 : 0.68;
    double px = is_backdrop ? 0.74 : (is_video ? 0.68 : 0.52);
    double py = is_backdrop ? 0.44 : (is_video ? 0.46 : 0.39);
    double pr = is_backdrop ? 0.165 : (is_video ? 0.21 : 0.24);
    double dx = (u - px) * aspect;
    double dy = (v - py);
    double dist = sqrt(dx * dx + dy * dy);

    /* Radiant crisp white & silver eclipse corona behind planet */
    double sun_dx = (u - (px - 0.04)) * aspect;
    double sun_dy = (v - (py - 0.05));
    double sun_d = sqrt(sun_dx * sun_dx + sun_dy * sun_dy);
    col = rgb_add_glow(col, silver_glow, exp(-sun_d * 2.9) * (is_backdrop ? 0.64 : 0.74));
    col = rgb_add_glow(col, corona_hi, exp(-sun_d * 8.0) * (is_backdrop ? 0.54 : 0.70));

    /* Tilted orbital ring behind/front of planet */
    double rx = dx * 0.94 + dy * 0.34;
    double ry = (-dx * 0.34 + dy * 0.94) * 3.6;
    double rdist = sqrt(rx * rx + ry * ry);
    double ring = exp(-pow((rdist - pr * 1.62) * 14.0, 2.0)) *
                  (0.55 + 0.45 * sin(rdist * 45.0));
    double disc_mask = 1.0 - smoothstep(pr - 0.008, pr + 0.008, dist);
    if (dy <= 0.02) {
      col = rgb_add_glow(col, rgb_lerp(silver_glow, corona_hi, 0.45),
                         ring * 0.62 * (1.0 - disc_mask));
    }

    /* Smooth anti-aliased dark obsidian planet disc with illuminated silver-white crescent limb */
    if (disc_mask > 0.001) {
      double edge = smoothstep(pr - 0.045, pr, dist);
      double lit_side = clamp01((-dx * 0.65 - dy * 0.75) / (pr + 1e-4));
      RgbF planet_dark = rgb_hex(0x08090Cu);
      RgbF planet_lit = rgb_lerp(slate_mist, corona_hi, lit_side * lit_side);
      double shade = pow(lit_side, 2.2) * edge;
      RgbF pcol = rgb_lerp(planet_dark, planet_lit, shade * 0.92);
      col = rgb_lerp(col, pcol, disc_mask);
    }
    if (dy > 0.0) {
      col = rgb_add_glow(col, rgb_lerp(silver_glow, corona_hi, 0.45), ring * 0.60);
    }
    /* Atmospheric crisp white rim bloom around planet silhouette */
    double rim = exp(-pow((dist - pr) * 18.0, 2.0));
    col = rgb_add_glow(col, corona_hi, rim * 0.42);

    /* Silhouetted obsidian/graphite orbital horizon ridge at bottom */
    double ridge_h = (is_video || is_backdrop)
                         ? (0.82 - 0.06 * sin(u * 5.2 + 0.8) - 0.04 * neb)
                         : (0.76 - 0.08 * sin(u * 4.5 + 1.1) - 0.05 * neb);
    if (v > ridge_h) {
      double blend_r = smoothstep(ridge_h, ridge_h + 0.025, v);
      RgbF sil = rgb_lerp(rgb_hex(0x090A0Du), rgb_hex(0x161920u),
                          exp(-(v - ridge_h) * 14.0));
      col = rgb_lerp(col, sil, blend_r);
    }

    /* Smooth silhouetted explorer spacecraft in live video preview */
    if (is_video) {
      double sx = (u - 0.28) * 1.85;
      double sy = (v - 0.56);
      double hull = fabs(sy + sx * 0.12) - 0.024 * (1.0 - clamp01(fabs(sx) * 4.2));
      double ship_m = (1.0 - smoothstep(-0.008, 0.008, hull)) *
                      (1.0 - smoothstep(0.19, 0.22, fabs(sx)));
      col = rgb_lerp(col, rgb_hex(0x0A0B0Eu), ship_m);
      double eng = sqrt((u - 0.165) * (u - 0.165) * 3.4 + (v - 0.575) * (v - 0.575));
      col = rgb_add_glow(col, rgb_hex(0xDCE8FFu), exp(-eng * 24.0) * 0.85);
    }

    /* Soft atmospheric starfield bokeh in upper sky (keep clear of top border on video) */
    double st_n = value_noise(u * 24.0, v * 16.0, 777u);
    if (st_n > 0.84 && v > 0.08 && v < 0.64 && dist > pr * 1.15) {
      double sparkle = smoothstep(0.84, 0.98, st_n) * (1.0 - v * 1.25);
      col = rgb_add_glow(col, corona_hi, sparkle * 0.56);
    }
    return col;
  }

  /* --- 2. GLASS HARBOR (102): Misty Teal Fjord & Golden Lighthouse Beam --- */
  if (base_id == 102u) {
    RgbF sky_top = rgb_hex(0x0A1B24u);
    RgbF mist = rgb_hex(0x1E4B58u);
    RgbF water = rgb_hex(0x0B222Cu);
    RgbF beam_col = rgb_hex(0xF7CF6Eu);
    double fog = fbm(u * 4.0, v * 3.0, 102u);

    RgbF col = v < 0.62
                   ? rgb_lerp(sky_top, mist, smoothstep(0.0, 0.65, v) * (0.7 + 0.3 * fog))
                   : rgb_lerp(rgb_hex(0x163A46u), water, smoothstep(0.62, 1.0, v));

    /* Sweeping lighthouse searchlight cone from (0.64, 0.34) toward upper-left */
    double lx = u - 0.64;
    double ly = v - 0.34;
    double ldist = sqrt(lx * lx + ly * ly);
    double ang = atan2(ly, lx);
    double beam1 = exp(-pow((ang + 2.75) * 4.2, 2.0)) * exp(-ldist * 1.2);
    double beam2 = exp(-pow((ang - 0.35) * 5.0, 2.0)) * exp(-ldist * 1.8);
    col = rgb_add_glow(col, beam_col, (beam1 * 0.72 + beam2 * 0.45));
    col = rgb_add_glow(col, rgb_hex(0xFFF6D6u), exp(-ldist * 14.0) * 1.1);

    /* Lighthouse tower & headland silhouette */
    if (v > 0.34 && v < 0.64) {
      double tw = 0.028 + (v - 0.34) * 0.07;
      if (fabs(u - 0.64) < tw) {
        col = rgb_hex(0x081118u);
      }
    }
    double rock = 0.64 - 0.08 * exp(-pow((u - 0.68) * 3.8, 2.0)) - 0.03 * fog;
    if (v > rock && v < 0.68) {
      col = rgb_hex(0x070E14u);
    }

    /* Shimmering golden lighthouse reflection in water */
    if (v >= 0.62) {
      double wave = sin(v * 68.0 + fog * 6.0) * 0.5 + 0.5;
      double refl = exp(-pow((u - 0.64) * 7.5, 2.0)) * (1.0 - (v - 0.62) * 1.8);
      col = rgb_add_glow(col, beam_col, refl * (0.35 + 0.45 * wave));
    }
    return col;
  }

  /* --- 3. KESTREL RUN (103): Fiery Sunset Canyon & Jet Contrails --- */
  if (base_id == 103u) {
    RgbF top = rgb_hex(0x28102Cu);
    RgbF mid = rgb_hex(0xB8322Eu);
    RgbF low = rgb_hex(0xF59F38u);
    double cl = fbm(u * 3.5, v * 4.0, 103u);

    RgbF col = v < 0.45 ? rgb_lerp(top, mid, smoothstep(0.0, 0.48, v))
                        : rgb_lerp(mid, low, smoothstep(0.42, 0.78, v));
    col = rgb_add_glow(col, rgb_hex(0xFFD984u),
                       exp(-pow(u - 0.48, 2.0) * 5.0 - pow(v - 0.64, 2.0) * 12.0) * 0.85);
    col = rgb_lerp(col, rgb_hex(0x52182Eu), (cl - 0.5) * 0.25);

    /* Twin diagonal jet contrails streaking upward */
    double c1 = fabs((v - 0.54) + (u - 0.22) * 0.68);
    double c2 = fabs((v - 0.60) + (u - 0.26) * 0.68);
    if (u > 0.12 && u < 0.88) {
      col = rgb_add_glow(col, rgb_hex(0xFFF2D6u), exp(-c1 * c1 * 2400.0) * 0.78);
      col = rgb_add_glow(col, rgb_hex(0xFFE0A8u), exp(-c2 * c2 * 2600.0) * 0.65);
    }

    /* Dramatic layered red-rock canyon mesas */
    double m1 = 0.68 - 0.14 * smoothstep(0.18, 0.28, u) * (1.0 - smoothstep(0.48, 0.56, u))
                     - 0.11 * smoothstep(0.68, 0.78, u);
    double m2 = 0.78 - 0.09 * sin(u * 7.2 + 0.4) - 0.04 * cl;
    if (v > m1) {
      col = rgb_lerp(col, rgb_hex(0x36141Cu), smoothstep(m1, m1 + 0.02, v));
    }
    if (v > m2) {
      col = rgb_lerp(col, rgb_hex(0x14090Eu), smoothstep(m2, m2 + 0.02, v));
    }
    return col;
  }

  /* --- 4. AUTUMN SIGNAL (104): Copper Forest Twilight & Radio Beacon --- */
  if (base_id == 104u) {
    RgbF sky0 = rgb_hex(0x1E1A2Eu);
    RgbF sky1 = rgb_hex(0x8E4A2Au);
    RgbF sky2 = rgb_hex(0xE09C52u);
    double mist = fbm(u * 3.0, v * 3.2, 104u);

    RgbF col = v < 0.42 ? rgb_lerp(sky0, sky1, smoothstep(0.0, 0.45, v))
                        : rgb_lerp(sky1, sky2, smoothstep(0.38, 0.72, v));
    /* Low golden setting sun */
    double sd = sqrt(pow((u - 0.36) * 0.7, 2.0) + pow(v - 0.56, 2.0));
    col = rgb_add_glow(col, rgb_hex(0xFFF0C4u), exp(-sd * 8.0) * 0.9);
    col = rgb_add_glow(col, rgb_hex(0xF5B83Du), exp(-sd * 3.0) * 0.45);

    /* Layered misty pine ridges */
    double r1 = 0.60 + 0.06 * sin(u * 5.0 + 0.5) + 0.03 * mist;
    double r2 = 0.72 - 0.05 * cos(u * 6.5) + 0.04 * mist;
    double r3 = 0.82 + 0.04 * sin(u * 9.0 + 1.2);
    if (v > r1) {
      col = rgb_lerp(col, rgb_hex(0x452422u), smoothstep(r1, r1 + 0.03, v) * 0.85);
    }
    if (v > r2) {
      col = rgb_lerp(col, rgb_hex(0x281518u), smoothstep(r2, r2 + 0.02, v) * 0.92);
    }
    /* Radio tower silhouette on right hill */
    if (v > 0.30 && v < r2 + 0.06) {
      double tw = 0.008 + (v - 0.30) * 0.045;
      if (fabs(u - 0.72) < tw) {
        col = rgb_hex(0x160D12u);
      }
    }
    double bd = sqrt(pow((u - 0.72) * 0.7, 2.0) + pow(v - 0.30, 2.0));
    col = rgb_add_glow(col, rgb_hex(0xFF6444u), exp(-bd * 18.0) * 0.95);
    if (v > r3) {
      col = rgb_lerp(col, rgb_hex(0x120B0Eu), smoothstep(r3, r3 + 0.02, v));
    }
    return col;
  }

  /* --- 5. COBALT EXPRESS (105): Midnight Alpine Viaduct & Glowing Train --- */
  if (base_id == 105u) {
    RgbF top = rgb_hex(0x091228u);
    RgbF mid = rgb_hex(0x1B3560u);
    RgbF glow = rgb_hex(0x4C79B8u);
    double n = fbm(u * 3.6, v * 3.0, 105u);

    RgbF col = rgb_lerp(top, mid, smoothstep(0.0, 0.72, v));
    col = rgb_add_glow(col, glow, (n - 0.35) * 0.35 * (1.0 - v));

    /* Snow-dusted alpine peaks */
    double peak = 0.44 + 0.14 * fabs(sin(u * 4.8 + 0.3)) - 0.05 * n;
    if (v > peak) {
      double snow = exp(-(v - peak) * 28.0);
      RgbF mtn = rgb_lerp(rgb_hex(0x111E38u), rgb_hex(0x7DA2D4u), snow * 0.55);
      col = rgb_lerp(col, mtn, smoothstep(peak, peak + 0.018, v));
    }

    /* Arched stone viaduct across middle */
    if (v > 0.62 && v < 0.84) {
      double arch_x = fmod(u * 4.5, 1.0) - 0.5;
      double arch_y = (v - 0.70) / 0.14;
      bool in_arch = (arch_y > 0.0) && (arch_x * arch_x * 6.5 + (arch_y - 1.0) * (arch_y - 1.0) < 0.92);
      if (!in_arch) {
        col = rgb_hex(0x0B1222u);
      }
    }

    /* Warm golden illuminated train windows gliding across the viaduct */
    if (v > 0.585 && v < 0.622) {
      col = rgb_hex(0x0B101Eu);
      double win = fmod(u * 16.0, 1.0);
      if (win > 0.25 && win < 0.75 && v > 0.594 && v < 0.614) {
        col = rgb_hex(0xFFD57Au);
      }
    }
    double tglow = exp(-pow((v - 0.605) * 14.0, 2.0));
    col = rgb_add_glow(col, rgb_hex(0xF5B83Du), tglow * 0.42);
    if (v > 0.84) {
      col = rgb_lerp(rgb_hex(0x081020u), rgb_hex(0x162646u),
                     exp(-pow((v - 0.84) * 6.0, 2.0)) * 0.5);
    }
    return col;
  }

  /* --- 6. NORTH STAR 77 (106): Arctic Emerald & Violet Aurora Fjord --- */
  if (base_id == 106u) {
    RgbF top = rgb_hex(0x070E20u);
    RgbF bot = rgb_hex(0x0C1E30u);
    double n = fbm(u * 4.2, v * 2.5, 106u);
    RgbF col = rgb_lerp(top, bot, smoothstep(0.0, 0.7, v));

    /* Undulating emerald-cyan & violet aurora curtains */
    double wave1 = 0.34 + 0.12 * sin(u * 6.2 + n * 2.4);
    double wave2 = 0.24 + 0.10 * cos(u * 5.0 - n * 2.0);
    double a1 = exp(-pow((v - wave1) * 7.5, 2.0)) * (0.6 + 0.4 * sin(u * 22.0 + n * 5.0));
    double a2 = exp(-pow((v - wave2) * 8.5, 2.0));
    col = rgb_add_glow(col, rgb_hex(0x3DD68Cu), a1 * 0.82);
    col = rgb_add_glow(col, rgb_hex(0x9E7BFFu), a2 * 0.55);

    /* Dark polar fjord peaks & reflected emerald sheen */
    double mtn = 0.66 - 0.12 * exp(-pow((u - 0.25) * 4.2, 2.0))
                      - 0.15 * exp(-pow((u - 0.78) * 3.8, 2.0));
    if (v > mtn && v < 0.74) {
      col = rgb_hex(0x070E18u);
    } else if (v >= 0.74) {
      double ref_a = exp(-pow((v - 0.82) * 6.0, 2.0)) * (0.5 + 0.5 * sin(v * 50.0));
      col = rgb_add_glow(rgb_hex(0x081422u), rgb_hex(0x3DD68Cu), ref_a * 0.38);
    }
    return col;
  }

  /* --- 7. TV SHOWS (201..206) & OTHER MEDIA FAMILIES (301+, 401+, 501+) --- */
  uint32_t band = base_id / 100u;
  uint32_t idx = base_id % 100u;
  double n = fbm(u * 3.5 + (double)idx * 0.7, v * 3.0 + (double)band, base_id + 11u);

  static const uint32_t k_palettes[6][3] = {
      {0x0D142Cu, 0x264478u, 0x62C8FFu}, /* 0: Orbital cyan-indigo */
      {0x28121Eu, 0x8C382Cu, 0xF0A064u}, /* 1: Red Mesa terracotta */
      {0x10122Au, 0x3D2058u, 0xE664B4u}, /* 2: Night Shift neon violet */
      {0x0E1D2Cu, 0x28485Eu, 0xF5B83Du}, /* 3: Fjord Watch slate-amber */
      {0x0E2220u, 0x244C44u, 0xE6C26Au}, /* 4: Signal Corps olive-brass */
      {0x141028u, 0x38285Eu, 0xB49CFFu}, /* 5: Citadel Nine indigo */
  };
  size_t pi = (size_t)((idx + band * 2u) % 6u);
  RgbF c0 = rgb_hex(k_palettes[pi][0]);
  RgbF c1 = rgb_hex(k_palettes[pi][1]);
  RgbF c2 = rgb_hex(k_palettes[pi][2]);

  RgbF col = rgb_lerp(c0, c1, smoothstep(0.0, 0.78, v + (n - 0.5) * 0.25));
  double gx = 0.30 + 0.40 * ((double)(idx % 3u) * 0.5);
  double gy = 0.36 + 0.14 * ((double)(idx % 2u));
  double gd = sqrt(pow((u - gx) * 0.85, 2.0) + pow(v - gy, 2.0));
  col = rgb_add_glow(col, c2, exp(-gd * 3.2) * 0.72);

  /* Architectural horizon or planetary arc silhouette for cohesive studio poster look */
  double sil_y = 0.72 + 0.08 * sin(u * (4.0 + (double)(idx % 3u)) + (double)idx) - 0.04 * n;
  if (v > sil_y) {
    col = rgb_lerp(col, rgb_hex(0x0B0C14u), smoothstep(sil_y, sil_y + 0.025, v));
  }
  return col;
}

static uint32_t *generate_cinema_texture(uint32_t tex_id, bool is_video,
                                         uint32_t w, uint32_t h,
                                         bool deflicker_480i) {
  uint32_t *buf = (uint32_t *)malloc((size_t)w * (size_t)h * sizeof(uint32_t));
  if (buf == NULL) {
    return NULL;
  }
  bool is_backdrop = (!is_video && tex_id >= 1000u);

  for (uint32_t y = 0u; y < h; ++y) {
    double v = ((double)y + 0.5) / (double)h;
    for (uint32_t x = 0u; x < w; ++x) {
      double u = ((double)x + 0.5) / (double)w;
      RgbF c = synth_cinema_pixel(tex_id, is_video, is_backdrop, u, v);
      /* Subtle cinematic vignette on posters */
      if (!is_backdrop && !is_video) {
        double vx = (u - 0.5) * 1.4;
        double vy = (v - 0.5) * 1.4;
        double vig = 1.0 - clamp01((vx * vx + vy * vy) * 0.32);
        c.r *= vig;
        c.g *= vig;
        c.b *= vig;
      }
      buf[(size_t)y * w + x] =
          is_backdrop
              ? pack_rgba_dither(c.r, c.g, c.b, 1.0, (int32_t)x, (int32_t)y)
              : pack_rgba(c.r, c.g, c.b, 1.0);
    }
  }

  /* Hero backdrop gets lush pre-blurred atmospheric cinema bokeh */
  if (is_backdrop) {
    blur_texture(buf, w, h, 7, 3, true);
  } else if (deflicker_480i) {
    /* Gentle 1px smoothing for CRT 480i deflicker parity */
    blur_texture(buf, w, h, 1, 1, false);
  }
  return buf;
}

/* ============================================================================
 * Live Plex Bundle Loader (Strictly Bounded TSV + Binary RGBA8888 Textures)
 * ============================================================================ */

enum {
  LIVE_BUNDLE_PATH_MAX = 512,
  LIVE_BUNDLE_LINE_MAX = 1024,
  LIVE_BUNDLE_MAX_TEX_DIM = 4096,
  LIVE_BUNDLE_MAX_LINKS = MPX_APP_SHELF_COUNT * MPX_APP_MAX_ITEMS_PER_SHELF
};

typedef struct LiveBackdropLink {
  uint32_t poster_tex_id;
  uint32_t backdrop_tex_id;
} LiveBackdropLink;

typedef struct LiveBundle {
  bool loaded;
  char bundle_dir[LIVE_BUNDLE_PATH_MAX];
  char server_name[64];
  char user_name[64];
  bool has_room;
  bool room_is_live;
  char room_code[MPX_APP_ROOM_CODE_MAX];
  char room_title[MPX_APP_TITLE_MAX];
  int32_t room_drift_ms;
  MpxRoomSeat room_seats[8];
  size_t room_seat_count;

  char shelf_headings[MPX_APP_SHELF_COUNT][32];
  bool shelf_heading_set[MPX_APP_SHELF_COUNT];
  MpxCatalogItem items[MPX_APP_SHELF_COUNT][MPX_APP_MAX_ITEMS_PER_SHELF];
  uint32_t item_backdrop_ids[MPX_APP_SHELF_COUNT][MPX_APP_MAX_ITEMS_PER_SHELF];
  size_t item_counts[MPX_APP_SHELF_COUNT];

  LiveBackdropLink backdrop_links[LIVE_BUNDLE_MAX_LINKS];
  size_t backdrop_link_count;
  uint32_t featured_backdrop_tex_id;
} LiveBundle;

static void copy_str_bounded(char *dst, size_t cap, const char *src) {
  if (dst == NULL || cap == 0u) {
    return;
  }
  if (src == NULL) {
    dst[0] = '\0';
    return;
  }
  size_t i = 0u;
  for (; i + 1u < cap && src[i] != '\0'; ++i) {
    dst[i] = src[i];
  }
  dst[i] = '\0';
}

static bool parse_u32_strict(const char *s, uint32_t *out) {
  if (s == NULL || s[0] == '\0' || s[0] == '-') {
    return false;
  }
  errno = 0;
  char *end = NULL;
  unsigned long val = strtoul(s, &end, 10);
  if (errno != 0 || end == s || *end != '\0' || val > UINT32_MAX) {
    return false;
  }
  *out = (uint32_t)val;
  return true;
}

static bool parse_i32_strict(const char *s, int32_t *out) {
  if (s == NULL || s[0] == '\0') {
    return false;
  }
  errno = 0;
  char *end = NULL;
  long val = strtol(s, &end, 10);
  if (errno != 0 || end == s || *end != '\0' || val < INT32_MIN ||
      val > INT32_MAX) {
    return false;
  }
  *out = (int32_t)val;
  return true;
}

static size_t split_tsv_line(char *line, char **cols, size_t max_cols) {
  size_t count = 0u;
  if (max_cols == 0u) {
    return 0u;
  }
  char *p = line;
  cols[count++] = p;
  while (*p != '\0' && count < max_cols) {
    if (*p == '\t') {
      *p = '\0';
      cols[count++] = p + 1;
    }
    ++p;
  }
  return count;
}

static uint32_t default_duration_for_kind(MpxMediaKind kind) {
  switch (kind) {
  case MPX_MEDIA_MOVIE:
    return 7200000u;
  case MPX_MEDIA_TV:
    return 2700000u;
  case MPX_MEDIA_LIVE_TV:
    return 3600000u;
  case MPX_MEDIA_MUSIC:
    return 240000u;
  case MPX_MEDIA_PHOTO:
  default:
    return 6000u;
  }
}

static uint16_t parse_channel_tenths(const char *text, uint16_t fallback) {
  if (text == NULL) {
    return fallback;
  }
  const char *p = text;
  while (*p != '\0' && (*p < '0' || *p > '9')) {
    ++p;
  }
  if (*p == '\0') {
    return fallback;
  }
  uint32_t major = 0u;
  while (*p >= '0' && *p <= '9' && major < 999u) {
    major = major * 10u + (uint32_t)(*p - '0');
    ++p;
  }
  uint32_t minor = 0u;
  if (*p == '.' && p[1] >= '0' && p[1] <= '9') {
    minor = (uint32_t)(p[1] - '0');
  }
  uint32_t tenths = major * 10u + minor;
  if (tenths == 0u || tenths > 65535u) {
    return fallback;
  }
  return (uint16_t)tenths;
}

static bool live_bundle_load(LiveBundle *b, const char *bundle_dir) {
  static const MpxMediaKind k_shelf_kinds[MPX_APP_SHELF_COUNT] = {
      MPX_MEDIA_MOVIE, MPX_MEDIA_TV, MPX_MEDIA_LIVE_TV, MPX_MEDIA_MUSIC,
      MPX_MEDIA_PHOTO};

  memset(b, 0, sizeof(*b));
  if (bundle_dir == NULL || bundle_dir[0] == '\0') {
    fprintf(stderr, "ERROR: --live-bundle requires a non-empty directory\n");
    return false;
  }
  if (strlen(bundle_dir) >= sizeof(b->bundle_dir)) {
    fprintf(stderr, "ERROR: --live-bundle path exceeds %zu bytes\n",
            sizeof(b->bundle_dir) - 1u);
    return false;
  }
  copy_str_bounded(b->bundle_dir, sizeof(b->bundle_dir), bundle_dir);

  char manifest_path[LIVE_BUNDLE_PATH_MAX + 32];
  int n = snprintf(manifest_path, sizeof(manifest_path), "%s/manifest.tsv",
                   b->bundle_dir);
  if (n < 0 || (size_t)n >= sizeof(manifest_path)) {
    fprintf(stderr, "ERROR: manifest path too long\n");
    return false;
  }

  FILE *f = fopen(manifest_path, "rb");
  if (f == NULL) {
    fprintf(stderr, "ERROR: unable to open live bundle manifest: %s\n",
            manifest_path);
    return false;
  }

  char line[LIVE_BUNDLE_LINE_MAX];
  while (fgets(line, (int)sizeof(line), f) != NULL) {
    size_t len = strlen(line);
    if (len > 0u && line[len - 1u] != '\n' && !feof(f)) {
      /* Drain remainder of overlong line without unbounded allocation */
      int ch = 0;
      while ((ch = fgetc(f)) != EOF && ch != '\n') {
      }
    }
    while (len > 0u && (line[len - 1u] == '\n' || line[len - 1u] == '\r')) {
      line[--len] = '\0';
    }
    if (len == 0u || line[0] == '#') {
      continue;
    }

    char *cols[12];
    size_t ncols = split_tsv_line(line, cols, 12u);
    if (ncols == 0u) {
      continue;
    }

    if (strcmp(cols[0], "SERVER") == 0) {
      if (ncols >= 2u) {
        copy_str_bounded(b->server_name, sizeof(b->server_name), cols[1]);
      }
      if (ncols >= 3u) {
        copy_str_bounded(b->user_name, sizeof(b->user_name), cols[2]);
      }
    } else if (strcmp(cols[0], "SHELF") == 0) {
      uint32_t sidx = 0u;
      if (ncols >= 3u && parse_u32_strict(cols[1], &sidx) &&
          sidx < MPX_APP_SHELF_COUNT) {
        copy_str_bounded(b->shelf_headings[sidx],
                         sizeof(b->shelf_headings[sidx]), cols[2]);
        b->shelf_heading_set[sidx] = true;
      }
    } else if (strcmp(cols[0], "ITEM") == 0) {
      uint32_t sidx = 0u;
      uint32_t progress = 0u;
      uint32_t poster_id = 0u;
      uint32_t backdrop_id = 0u;
      if (ncols < 9u || !parse_u32_strict(cols[1], &sidx) ||
          sidx >= MPX_APP_SHELF_COUNT) {
        continue;
      }
      if (!parse_u32_strict(cols[6], &progress) ||
          !parse_u32_strict(cols[7], &poster_id) ||
          !parse_u32_strict(cols[8], &backdrop_id)) {
        continue;
      }
      size_t slot = b->item_counts[sidx];
      if (slot >= MPX_APP_MAX_ITEMS_PER_SHELF) {
        continue;
      }
      if (progress > 100u) {
        progress = 100u;
      }

      MpxCatalogItem *it = &b->items[sidx][slot];
      memset(it, 0, sizeof(*it));
      it->kind = k_shelf_kinds[sidx];
      it->texture_id = poster_id;
      it->duration_ms = default_duration_for_kind(it->kind);
      it->progress_pct = (uint8_t)progress;
      if (it->kind == MPX_MEDIA_LIVE_TV) {
        it->channel_number =
            parse_channel_tenths(cols[2], (uint16_t)(10u + slot));
      }
      copy_str_bounded(it->title, sizeof(it->title), cols[2]);
      copy_str_bounded(it->subtitle, sizeof(it->subtitle), cols[3]);
      if (cols[4][0] != '\0') {
        copy_str_bounded(it->metadata, sizeof(it->metadata), cols[4]);
      } else {
        copy_str_bounded(it->metadata, sizeof(it->metadata), cols[5]);
      }
      b->item_backdrop_ids[sidx][slot] = backdrop_id;
      b->item_counts[sidx]++;

      if (backdrop_id > 0u && b->backdrop_link_count < LIVE_BUNDLE_MAX_LINKS) {
        b->backdrop_links[b->backdrop_link_count].poster_tex_id = poster_id;
        b->backdrop_links[b->backdrop_link_count].backdrop_tex_id = backdrop_id;
        b->backdrop_link_count++;
      }
    } else if (strcmp(cols[0], "ROOM") == 0) {
      if (ncols >= 4u) {
        int32_t drift = 0;
        copy_str_bounded(b->room_code, sizeof(b->room_code), cols[1]);
        copy_str_bounded(b->room_title, sizeof(b->room_title), cols[2]);
        if (parse_i32_strict(cols[3], &drift)) {
          b->room_drift_ms = drift;
        }
        b->room_is_live = (ncols >= 5u && strcmp(cols[4], "live") == 0);
        b->has_room = true;
      }
    } else if (strcmp(cols[0], "SEAT") == 0) {
      if (ncols >= 5u && b->room_seat_count < 8u) {
        uint32_t uid = 0u;
        uint32_t can_create = 0u;
        uint32_t present = 0u;
        if (parse_u32_strict(cols[1], &uid) &&
            parse_u32_strict(cols[3], &can_create) &&
            parse_u32_strict(cols[4], &present)) {
          MpxRoomSeat *seat = &b->room_seats[b->room_seat_count];
          memset(seat, 0, sizeof(*seat));
          seat->participant.plex_user_id = uid;
          snprintf(seat->participant.device_id,
                   sizeof(seat->participant.device_id), "together-user-%u",
                   (unsigned int)uid);
          seat->participant.can_create_room = (can_create != 0u);
          seat->participant.is_present = (present != 0u);
          copy_str_bounded(seat->display_name, sizeof(seat->display_name),
                           cols[2]);
          seat->ready = (present != 0u);
          b->room_seat_count++;
        }
      }
    }
  }
  fclose(f);

  /* Pick featured backdrop texture ID (prefer ROOM title match, else first populated item) */
  bool room_matched = false;
  if (b->has_room && b->room_title[0] != '\0') {
    for (size_t s = 0u; s < MPX_APP_SHELF_COUNT && !room_matched; ++s) {
      for (size_t i = 0u; i < b->item_counts[s]; ++i) {
        if (strcmp(b->items[s][i].title, b->room_title) == 0) {
          b->featured_backdrop_tex_id = b->item_backdrop_ids[s][i] > 0u
                                            ? b->item_backdrop_ids[s][i]
                                            : (b->items[s][i].texture_id + 1000u);
          room_matched = true;
          break;
        }
      }
    }
  }
  if (!room_matched) {
    for (size_t s = 0u; s < MPX_APP_SHELF_COUNT; ++s) {
      if (b->item_counts[s] > 0u) {
        b->featured_backdrop_tex_id = b->item_backdrop_ids[s][0] > 0u
                                          ? b->item_backdrop_ids[s][0]
                                          : (b->items[s][0].texture_id + 1000u);
        break;
      }
    }
  }
  b->loaded = true;
  return true;
}

static void apply_live_bundle_to_app(MpxApp *app, const LiveBundle *b,
                                     const char *local_dev) {
  static const MpxMediaKind k_shelf_kinds[MPX_APP_SHELF_COUNT] = {
      MPX_MEDIA_MOVIE, MPX_MEDIA_TV, MPX_MEDIA_LIVE_TV, MPX_MEDIA_MUSIC,
      MPX_MEDIA_PHOTO};

  app->screen = MPX_SCREEN_HOME;
  app->prev_screen = MPX_SCREEN_HOME;
  copy_str_bounded(app->pin_code, sizeof(app->pin_code), "LIVE");
  app->pin_expires_sec = 300u;
  app->authenticated = true;
  app->home_zone = MPX_HOME_FOCUS_SHELF;

  uint8_t first_populated = 0u;
  bool found_populated = false;
  for (size_t s = 0u; s < MPX_APP_SHELF_COUNT; ++s) {
    app->shelves[s].kind = k_shelf_kinds[s];
    if (b->shelf_heading_set[s] && b->shelf_headings[s][0] != '\0') {
      copy_str_bounded(app->shelves[s].heading, sizeof(app->shelves[s].heading),
                       b->shelf_headings[s]);
    }
    app->shelves[s].item_count = b->item_counts[s];
    for (size_t i = 0u; i < b->item_counts[s]; ++i) {
      app->shelves[s].items[i] = b->items[s][i];
    }
    app->shelf_focus_col[s] = 0u;
    if (!found_populated && b->item_counts[s] > 0u) {
      first_populated = (uint8_t)s;
      found_populated = true;
    }
  }
  app->active_shelf = first_populated;
  app->detail_shelf = first_populated;
  app->detail_col = 0u;

  /* Pick featured movie/item for player & Watch Together room */
  uint8_t room_shelf = first_populated;
  uint8_t room_col = 0u;
  if (b->has_room && b->room_title[0] != '\0') {
    bool matched = false;
    for (size_t s = 0u; s < MPX_APP_SHELF_COUNT && !matched; ++s) {
      for (size_t i = 0u; i < app->shelves[s].item_count; ++i) {
        if (strcmp(app->shelves[s].items[i].title, b->room_title) == 0) {
          room_shelf = (uint8_t)s;
          room_col = (uint8_t)i;
          matched = true;
          break;
        }
      }
    }
  }

  app->player_shelf = room_shelf;
  app->player_col = room_col;
  if (app->shelves[room_shelf].item_count > 0u) {
    const MpxCatalogItem *feat = &app->shelves[room_shelf].items[room_col];
    app->player_kind = feat->kind;
    app->player_dur_ms = feat->duration_ms;
    app->player_pos_ms =
        ((uint64_t)feat->duration_ms *
         (feat->progress_pct > 0u ? feat->progress_pct : 38u)) /
        100u;
  } else {
    app->player_kind = MPX_MEDIA_MOVIE;
    app->player_dur_ms = 7200000u;
    app->player_pos_ms = 1420000u;
  }
  app->player_paused = false;

  /* Watch Together room: real together.plex.tv seats when live, else honest Local Room preview */
  const char *default_room_label = b->room_is_live ? "MPX" : "Local Room";
  copy_str_bounded(
      app->room_code, sizeof(app->room_code),
      (b->has_room && b->room_code[0] != '\0') ? b->room_code
                                               : default_room_label);
  int32_t drift_ms = b->has_room ? b->room_drift_ms : 0;
  (void)mpx_sync_init(&app->sync, local_dev, 12u, false, app->player_pos_ms,
                      app->now_ms, mpx_drift_config_default());
  app->last_drift_ms = drift_ms;
  app->sync_ok = (drift_ms >= -250 && drift_ms <= 250);

  memset(&app->seats, 0, sizeof(app->seats));
  app->local_seat_index = 0u;
  if (b->room_is_live && b->room_seat_count > 0u) {
    app->seat_count = b->room_seat_count;
    for (size_t i = 0u; i < b->room_seat_count && i < 8u; ++i) {
      app->seats[i] = b->room_seats[i];
    }
  } else {
    app->seat_count = 2u;
    app->seats[0].participant.plex_user_id = 101u;
    copy_str_bounded(app->seats[0].participant.device_id,
                     sizeof(app->seats[0].participant.device_id), local_dev);
    app->seats[0].participant.can_create_room = false;
    app->seats[0].participant.is_present = true;
    if (b->user_name[0] != '\0') {
      snprintf(app->seats[0].display_name, sizeof(app->seats[0].display_name),
               "%s \xC2\xB7 %s", b->user_name,
               b->room_is_live ? "Console" : "Preview");
    } else {
      copy_str_bounded(app->seats[0].display_name,
                       sizeof(app->seats[0].display_name),
                       b->room_is_live ? "You \xC2\xB7 Console"
                                       : "Local \xC2\xB7 Preview");
    }
    app->seats[0].ready = true;

    app->seats[1].participant.plex_user_id = 100u;
    copy_str_bounded(app->seats[1].participant.device_id,
                     sizeof(app->seats[1].participant.device_id),
                     "plex-pms-host");
    app->seats[1].participant.can_create_room = true;
    app->seats[1].participant.is_present = true;
    copy_str_bounded(app->seats[1].display_name,
                     sizeof(app->seats[1].display_name),
                     b->server_name[0] != '\0' ? b->server_name : "Plex PMS");
    app->seats[1].ready = true;
  }

  (void)mpx_social_init(&app->social, 16u, 8u);
  MpxChatMessage c1;
  memset(&c1, 0, sizeof(c1));
  copy_str_bounded(c1.id, sizeof(c1.id), "live-c1");
  c1.user_id = 100u;
  copy_str_bounded(c1.author, sizeof(c1.author),
                   b->server_name[0] != '\0' ? b->server_name : "Plex");
  if (b->room_is_live) {
    snprintf(c1.body, sizeof(c1.body), "together.plex.tv room ready (%zu seats)",
             app->seat_count);
  } else {
    copy_str_bounded(c1.body, sizeof(c1.body),
                     "Local Room preview (pass --room-id for live)");
  }
  c1.sent_at_ms = app->now_ms;
  (void)mpx_social_push_chat(&app->social, &c1);

  MpxChatMessage c2;
  memset(&c2, 0, sizeof(c2));
  copy_str_bounded(c2.id, sizeof(c2.id), "live-c2");
  c2.user_id = 101u;
  copy_str_bounded(c2.author, sizeof(c2.author),
                   b->user_name[0] != '\0' ? b->user_name : "You");
  copy_str_bounded(c2.body, sizeof(c2.body), "Live Plex catalog ready!");
  c2.sent_at_ms = app->now_ms;
  (void)mpx_social_push_chat(&app->social, &c2);

  MpxReactionEvent rx = {"live-r1", 101u, "POPCORN", app->now_ms};
  (void)mpx_social_push_reaction(&app->social, &rx);
  app->last_reaction_burst_ms = app->now_ms;
  copy_str_bounded(app->last_reaction_label, sizeof(app->last_reaction_label),
                   "POPCORN");
}

/* Vertical [1, 2, 1]/4 CRT 480i deflicker filter (preserves horizontal detail) */
static void deflicker_vertical_pass(uint32_t *px, uint32_t *tmp, uint32_t w,
                                    uint32_t h, uint32_t stride) {
  for (uint32_t y = 0u; y < h; ++y) {
    uint32_t yu = y >= stride ? (y - stride) : 0u;
    uint32_t yd = (y + stride < h) ? (y + stride) : (h - 1u);
    const uint32_t *ru = px + (size_t)yu * w;
    const uint32_t *rc = px + (size_t)y * w;
    const uint32_t *rd = px + (size_t)yd * w;
    uint32_t *dst = tmp + (size_t)y * w;
    for (uint32_t x = 0u; x < w; ++x) {
      uint32_t cu = ru[x];
      uint32_t cc = rc[x];
      uint32_t cd = rd[x];
      uint32_t r = (((cu >> 24) & 0xFFu) + 2u * ((cc >> 24) & 0xFFu) +
                    ((cd >> 24) & 0xFFu) + 2u) >>
                   2;
      uint32_t g = (((cu >> 16) & 0xFFu) + 2u * ((cc >> 16) & 0xFFu) +
                    ((cd >> 16) & 0xFFu) + 2u) >>
                   2;
      uint32_t b = (((cu >> 8) & 0xFFu) + 2u * ((cc >> 8) & 0xFFu) +
                    ((cd >> 8) & 0xFFu) + 2u) >>
                   2;
      dst[x] = (r << 24) | (g << 16) | (b << 8) | 0xFFu;
    }
  }
  memcpy(px, tmp, (size_t)w * (size_t)h * sizeof(uint32_t));
}

static void deflicker_texture_480i(uint32_t *px, uint32_t w, uint32_t h) {
  if (px == NULL || w == 0u || h < 2u) {
    return;
  }
  uint32_t *tmp = (uint32_t *)malloc((size_t)w * (size_t)h * sizeof(uint32_t));
  if (tmp == NULL) {
    return;
  }
  uint32_t step = (h + 159u) / 160u;
  if (step < 1u) {
    step = 1u;
  }
  /* 4-pass binomial vertical deflicker matches GX/CRT copy filter */
  for (int p = 0; p < 4; ++p) {
    deflicker_vertical_pass(px, tmp, w, h, step);
  }
  if (step > 1u) {
    deflicker_vertical_pass(px, tmp, w, h, 1u);
    deflicker_vertical_pass(px, tmp, w, h, 1u);
  }
  /* Soften the top/bottom 3 texel rows slightly toward dark canvas so bright
   * poster edges never produce 1px interlace spikes against #0A0A0A on 480i. */
  uint32_t edge_rows = (h / 45u);
  if (edge_rows < 3u) {
    edge_rows = 3u;
  }
  if (edge_rows > h / 4u) {
    edge_rows = h / 4u;
  }
  for (uint32_t row = 0u; row < edge_rows; ++row) {
    double k = 0.45 + 0.55 * ((double)row / (double)edge_rows);
    uint32_t ys[2] = {row, h - 1u - row};
    for (int side = 0; side < 2; ++side) {
      uint32_t *line = px + (size_t)ys[side] * w;
      for (uint32_t x = 0u; x < w; ++x) {
        uint32_t c = line[x];
        uint32_t r = (uint32_t)((double)((c >> 24) & 0xFFu) * k + 10.0 * (1.0 - k));
        uint32_t g = (uint32_t)((double)((c >> 16) & 0xFFu) * k + 10.0 * (1.0 - k));
        uint32_t b = (uint32_t)((double)((c >> 8) & 0xFFu) * k + 10.0 * (1.0 - k));
        line[x] = (r << 24) | (g << 16) | (b << 8) | 0xFFu;
      }
    }
  }
  free(tmp);
}

/* Cinema bokeh + editorial top/left exposure grade with 4x4 Bayer dithering */
static void grade_live_backdrop(uint32_t *px, uint32_t w, uint32_t h) {
  if (px == NULL || w == 0u || h == 0u) {
    return;
  }
  int32_t blur_rad = (int32_t)(w / 128u);
  if (blur_rad < 2) {
    blur_rad = 2;
  }
  if (blur_rad > 6) {
    blur_rad = 6;
  }
  blur_texture(px, w, h, blur_rad, 2, true);

  for (uint32_t y = 0u; y < h; ++y) {
    double v = ((double)y + 0.5) / (double)h;
    double top_gain = 0.26 + 0.62 * smoothstep(0.0, 0.42, v);
    for (uint32_t x = 0u; x < w; ++x) {
      double u = ((double)x + 0.5) / (double)w;
      double left_gain = 0.26 + 0.62 * smoothstep(0.0, 0.78, u);
      double gain = top_gain < left_gain ? top_gain : left_gain;
      double d = bayer4x4_dither((int32_t)x, (int32_t)y);
      uint32_t c = px[(size_t)y * w + x];
      uint32_t r = quantize_u8_dither((double)((c >> 24) & 0xFFu) * gain, d);
      uint32_t g = quantize_u8_dither((double)((c >> 16) & 0xFFu) * gain, d);
      uint32_t b = quantize_u8_dither((double)((c >> 8) & 0xFFu) * gain, d);
      px[(size_t)y * w + x] = (r << 24) | (g << 16) | (b << 8) | 0xFFu;
    }
  }
}

/* Gentle bottom HUD vignette on live video frames for guaranteed text legibility */
static void grade_live_video(uint32_t *px, uint32_t w, uint32_t h) {
  if (px == NULL || w == 0u || h == 0u) {
    return;
  }
  for (uint32_t y = 0u; y < h; ++y) {
    double v = ((double)y + 0.5) / (double)h;
    double gain = 1.0 - 0.62 * smoothstep(0.55, 0.95, v);
    for (uint32_t x = 0u; x < w; ++x) {
      uint32_t c = px[(size_t)y * w + x];
      uint32_t r = (uint32_t)((double)((c >> 24) & 0xFFu) * gain + 0.5);
      uint32_t g = (uint32_t)((double)((c >> 16) & 0xFFu) * gain + 0.5);
      uint32_t b = (uint32_t)((double)((c >> 8) & 0xFFu) * gain + 0.5);
      px[(size_t)y * w + x] = (r << 24) | (g << 16) | (b << 8) | 0xFFu;
    }
  }
}

static uint32_t *load_rgba_texture(const char *bundle_dir, uint32_t file_tex_id,
                                   uint32_t *out_w, uint32_t *out_h) {
  char path[LIVE_BUNDLE_PATH_MAX + 48];
  int n = snprintf(path, sizeof(path), "%s/tex_%u.rgba", bundle_dir,
                   (unsigned int)file_tex_id);
  if (n < 0 || (size_t)n >= sizeof(path)) {
    return NULL;
  }
  FILE *f = fopen(path, "rb");
  if (f == NULL) {
    return NULL;
  }

  uint8_t hdr[8];
  if (fread(hdr, 1u, 8u, f) != 8u) {
    fclose(f);
    return NULL;
  }
  uint32_t w = (uint32_t)hdr[0] | ((uint32_t)hdr[1] << 8) |
               ((uint32_t)hdr[2] << 16) | ((uint32_t)hdr[3] << 24);
  uint32_t h = (uint32_t)hdr[4] | ((uint32_t)hdr[5] << 8) |
               ((uint32_t)hdr[6] << 16) | ((uint32_t)hdr[7] << 24);
  if (w == 0u || h == 0u || w > LIVE_BUNDLE_MAX_TEX_DIM ||
      h > LIVE_BUNDLE_MAX_TEX_DIM) {
    fclose(f);
    return NULL;
  }

  size_t total_px = (size_t)w * (size_t)h;
  uint32_t *buf = (uint32_t *)malloc(total_px * sizeof(uint32_t));
  if (buf == NULL) {
    fclose(f);
    return NULL;
  }

  uint8_t chunk[4096];
  size_t filled = 0u;
  while (filled < total_px) {
    size_t want_px = total_px - filled;
    if (want_px > sizeof(chunk) / 4u) {
      want_px = sizeof(chunk) / 4u;
    }
    size_t want_bytes = want_px * 4u;
    if (fread(chunk, 1u, want_bytes, f) != want_bytes) {
      free(buf);
      fclose(f);
      return NULL;
    }
    for (size_t i = 0u; i < want_px; ++i) {
      const uint8_t *p = chunk + i * 4u;
      buf[filled + i] = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                        ((uint32_t)p[2] << 8) | (uint32_t)p[3];
    }
    filled += want_px;
  }

  fclose(f);
  *out_w = w;
  *out_h = h;
  return buf;
}

/* ============================================================================
 * Host Reference Software Oracle (Implements MpxGfxHal)
 * ============================================================================ */

typedef struct SimRaster {
  uint32_t w;
  uint32_t h;
  bool even_scanlines;
  const LiveBundle *live_bundle;
  uint32_t *fb;
  uint8_t *ui_mask; /* 1 where non-full-bleed UI commands draw */
  MpxRect clip_stack[MPX_MAX_CLIP_DEPTH + 1];
  int clip_top;

  SimTexture tex_cache[SIM_TEX_CACHE_MAX];
  size_t tex_count;

  /* Live WCAG 2.1 contrast audit collected while submitting drawlist */
  double min_text_contrast;
  double min_focus_contrast;
  uint32_t text_checks;
  uint32_t focus_checks;
  uint32_t contrast_failures;
} SimRaster;

static bool sim_init(SimRaster *r, uint32_t w, uint32_t h, bool even_scanlines) {
  memset(r, 0, sizeof(*r));
  r->w = w;
  r->h = h;
  r->even_scanlines = even_scanlines;
  r->fb = (uint32_t *)malloc((size_t)w * (size_t)h * sizeof(uint32_t));
  r->ui_mask = (uint8_t *)malloc((size_t)w * (size_t)h);
  if (r->fb == NULL || r->ui_mask == NULL) {
    free(r->fb);
    free(r->ui_mask);
    r->fb = NULL;
    r->ui_mask = NULL;
    return false;
  }
  r->min_text_contrast = 21.0;
  r->min_focus_contrast = 21.0;
  return true;
}

static void sim_free(SimRaster *r) {
  for (size_t i = 0u; i < r->tex_count; ++i) {
    free(r->tex_cache[i].pixels);
    r->tex_cache[i].pixels = NULL;
  }
  r->tex_count = 0u;
  free(r->fb);
  free(r->ui_mask);
  r->fb = NULL;
  r->ui_mask = NULL;
}

static void sim_clear(SimRaster *r, uint32_t color) {
  size_t total = (size_t)r->w * (size_t)r->h;
  for (size_t i = 0u; i < total; ++i) {
    r->fb[i] = color;
  }
  memset(r->ui_mask, 0, total);
  r->clip_top = 0;
  r->clip_stack[0].x = 0;
  r->clip_stack[0].y = 0;
  r->clip_stack[0].w = (int16_t)r->w;
  r->clip_stack[0].h = (int16_t)r->h;
  r->min_text_contrast = 21.0;
  r->min_focus_contrast = 21.0;
  r->text_checks = 0u;
  r->focus_checks = 0u;
  r->contrast_failures = 0u;
}

static const SimTexture *sim_get_texture(SimRaster *r, uint32_t tex_id,
                                         bool is_video) {
  for (size_t i = 0u; i < r->tex_count; ++i) {
    if (r->tex_cache[i].tex_id == tex_id &&
        r->tex_cache[i].is_video == is_video) {
      return &r->tex_cache[i];
    }
  }
  if (r->tex_count >= SIM_TEX_CACHE_MAX) {
    return &r->tex_cache[0];
  }

  /* Live bundle texture lookup before falling back to procedural cinema art */
  if (r->live_bundle != NULL && r->live_bundle->loaded) {
    const LiveBundle *b = r->live_bundle;
    uint32_t primary_id = tex_id;
    uint32_t fallback_id = tex_id;
    bool is_backdrop_req = (!is_video && tex_id >= 1000u);

    if (is_video) {
      if (b->featured_backdrop_tex_id > 0u) {
        primary_id = b->featured_backdrop_tex_id;
      }
    } else {
      bool mapped = false;
      for (size_t i = 0u; i < b->backdrop_link_count; ++i) {
        if (b->backdrop_links[i].poster_tex_id + 1000u == tex_id &&
            b->backdrop_links[i].backdrop_tex_id > 0u) {
          primary_id = b->backdrop_links[i].backdrop_tex_id;
          is_backdrop_req = true;
          mapped = true;
          break;
        }
      }
      if (!mapped && tex_id == 1101u && b->featured_backdrop_tex_id > 0u) {
        primary_id = b->featured_backdrop_tex_id;
        is_backdrop_req = true;
      }
    }

    uint32_t tw = 0u;
    uint32_t th = 0u;
    uint32_t *px = load_rgba_texture(b->bundle_dir, primary_id, &tw, &th);
    if (px == NULL && fallback_id != primary_id) {
      px = load_rgba_texture(b->bundle_dir, fallback_id, &tw, &th);
    }
    if (px != NULL) {
      if (is_backdrop_req) {
        grade_live_backdrop(px, tw, th);
      } else if (is_video) {
        grade_live_video(px, tw, th);
      }
      if (r->even_scanlines) {
        deflicker_texture_480i(px, tw, th);
      }
      SimTexture *slot = &r->tex_cache[r->tex_count++];
      slot->tex_id = tex_id;
      slot->is_video = is_video;
      slot->w = tw;
      slot->h = th;
      slot->pixels = px;
      return slot;
    }
  }

  bool is_backdrop = (!is_video && tex_id >= 1000u);
  uint32_t tw = (is_backdrop || is_video) ? 320u : 180u;
  uint32_t th = (is_backdrop || is_video) ? 180u : 270u;
  uint32_t *px =
      generate_cinema_texture(tex_id, is_video, tw, th, r->even_scanlines);
  if (px == NULL) {
    return NULL;
  }
  SimTexture *slot = &r->tex_cache[r->tex_count++];
  slot->tex_id = tex_id;
  slot->is_video = is_video;
  slot->w = tw;
  slot->h = th;
  slot->pixels = px;
  return slot;
}

static MpxRect current_clip(const SimRaster *r) {
  return r->clip_stack[r->clip_top];
}

static void put_pixel_clipped(SimRaster *r, int32_t x, int32_t y,
                              uint32_t color, bool mark_ui) {
  if ((color & 0xFFu) == 0u) {
    return;
  }
  MpxRect c = current_clip(r);
  if (x < c.x || x >= c.x + c.w || y < c.y || y >= c.y + c.h || x < 0 ||
      y < 0 || (uint32_t)x >= r->w || (uint32_t)y >= r->h) {
    return;
  }
  size_t idx = (size_t)y * r->w + (size_t)x;
  r->fb[idx] = blend_rgba(r->fb[idx], color);
  if (mark_ui) {
    r->ui_mask[idx] = 1u;
  }
}

/* Smooth anti-aliased rounded rectangle / capsule pill / circle */
static void draw_rect_aa(SimRaster *r, MpxRect rc, uint32_t fill,
                         uint32_t border, uint8_t stroke_px, uint16_t radius,
                         bool mark_ui) {
  double w = (double)rc.w;
  double h = (double)rc.h;
  double rad = (double)radius;
  double stroke = (double)stroke_px;

  for (int32_t dy = 0; dy < rc.h; ++dy) {
    int32_t y = (int32_t)rc.y + dy;
    double py = (double)dy + 0.5;
    for (int32_t dx = 0; dx < rc.w; ++dx) {
      int32_t x = (int32_t)rc.x + dx;
      double px = (double)dx + 0.5;

      double d = sdf_rounded_rect(px, py, w, h, rad, MPX_CORNER_ALL);
      double outer_cov = clamp01(0.5 - d);
      if (outer_cov <= 0.002) {
        continue;
      }

      if (stroke > 0.0) {
        double inner_cov = clamp01(0.5 - (d + stroke));
        if (inner_cov >= 0.998) {
          put_pixel_clipped(r, x, y, fill, mark_ui);
        } else if (inner_cov <= 0.002) {
          uint32_t bc = scale_alpha(border, (uint32_t)(outer_cov * 255.0 + 0.5));
          put_pixel_clipped(r, x, y, bc, mark_ui);
        } else {
          /* Anti-aliased seam between border and fill */
          uint32_t fc = scale_alpha(fill, (uint32_t)(inner_cov * 255.0 + 0.5));
          uint32_t bc =
              scale_alpha(border, (uint32_t)((outer_cov - inner_cov) * 255.0 + 0.5));
          put_pixel_clipped(r, x, y, fc, mark_ui);
          put_pixel_clipped(r, x, y, bc, mark_ui);
        }
      } else {
        uint32_t fc = scale_alpha(fill, (uint32_t)(outer_cov * 255.0 + 0.5));
        put_pixel_clipped(r, x, y, fc, mark_ui);
      }
    }
  }
}

static void put_pixel_clipped_dither(SimRaster *r, int32_t x, int32_t y,
                                     double sr, double sg, double sb,
                                     double sa, bool mark_ui) {
  if (sa <= 0.0) {
    return;
  }
  MpxRect c = current_clip(r);
  if (x < c.x || x >= c.x + c.w || y < c.y || y >= c.y + c.h || x < 0 ||
      y < 0 || (uint32_t)x >= r->w || (uint32_t)y >= r->h) {
    return;
  }
  size_t idx = (size_t)y * r->w + (size_t)x;
  double d = bayer4x4_dither(x, y);
  double out_r, out_g, out_b;
  if (sa >= 254.999) {
    out_r = sr;
    out_g = sg;
    out_b = sb;
  } else {
    uint32_t dst = r->fb[idx];
    double dr = (double)((dst >> 24) & 0xFFu);
    double dg = (double)((dst >> 16) & 0xFFu);
    double db = (double)((dst >> 8) & 0xFFu);
    double a = sa / 255.0;
    double inv = 1.0 - a;
    out_r = sr * a + dr * inv;
    out_g = sg * a + dg * inv;
    out_b = sb * a + db * inv;
  }
  uint32_t qr = quantize_u8_dither(out_r, d);
  uint32_t qg = quantize_u8_dither(out_g, d);
  uint32_t qb = quantize_u8_dither(out_b, d);
  r->fb[idx] = (qr << 24) | (qg << 16) | (qb << 8) | 0xFFu;
  if (mark_ui) {
    r->ui_mask[idx] = 1u;
  }
}

/* 4-corner hardware gradient quad with 4x4 Bayer ordered dithering */
static void draw_gradient_quad_cmd(SimRaster *r, const MpxDrawCmd *cmd) {
  MpxRect rc = cmd->rect;
  bool mark_ui = (cmd->flags & MPX_DRAW_FLAG_FULL_BLEED) == 0u;
  uint32_t tl = cmd->data.gradient_quad.color_tl;
  uint32_t tr = cmd->data.gradient_quad.color_tr;
  uint32_t bl = cmd->data.gradient_quad.color_bl;
  uint32_t br = cmd->data.gradient_quad.color_br;
  double rad = (double)cmd->data.gradient_quad.radius_px;
  uint8_t cmask = cmd->data.gradient_quad.corner_mask;
  if (cmask == 0u) {
    cmask = MPX_CORNER_ALL;
  }

  double tlr = (double)((tl >> 24) & 0xFFu), tlg = (double)((tl >> 16) & 0xFFu),
         tlb = (double)((tl >> 8) & 0xFFu), tla = (double)(tl & 0xFFu);
  double trr = (double)((tr >> 24) & 0xFFu), trg = (double)((tr >> 16) & 0xFFu),
         trb = (double)((tr >> 8) & 0xFFu), tra = (double)(tr & 0xFFu);
  double blr = (double)((bl >> 24) & 0xFFu), blg = (double)((bl >> 16) & 0xFFu),
         blb = (double)((bl >> 8) & 0xFFu), bla = (double)(bl & 0xFFu);
  double brr = (double)((br >> 24) & 0xFFu), brg = (double)((br >> 16) & 0xFFu),
         brb = (double)((br >> 8) & 0xFFu), bra = (double)(br & 0xFFu);

  double inv_w = rc.w > 1 ? 1.0 / (double)(rc.w - 1) : 0.0;
  double inv_h = rc.h > 1 ? 1.0 / (double)(rc.h - 1) : 0.0;

  for (int32_t dy = 0; dy < rc.h; ++dy) {
    int32_t y = (int32_t)rc.y + dy;
    double ty = (double)dy * inv_h;
    double py = (double)dy + 0.5;
    for (int32_t dx = 0; dx < rc.w; ++dx) {
      int32_t x = (int32_t)rc.x + dx;
      double tx = (double)dx * inv_w;

      double cov = 1.0;
      if (rad > 0.5) {
        double d = sdf_rounded_rect((double)dx + 0.5, py, (double)rc.w,
                                    (double)rc.h, rad, cmask);
        cov = clamp01(0.5 - d);
        if (cov <= 0.002) {
          continue;
        }
      }

      double w00 = (1.0 - tx) * (1.0 - ty);
      double w10 = tx * (1.0 - ty);
      double w01 = (1.0 - tx) * ty;
      double w11 = tx * ty;

      double cr = tlr * w00 + trr * w10 + blr * w01 + brr * w11;
      double cg = tlg * w00 + trg * w10 + blg * w01 + brg * w11;
      double cb = tlb * w00 + trb * w10 + blb * w01 + brb * w11;
      double ca = (tla * w00 + tra * w10 + bla * w01 + bra * w11) * cov;
      if (ca > 0.001) {
        put_pixel_clipped_dither(r, x, y, cr, cg, cb, ca, mark_ui);
      }
    }
  }
}

/* Soft multi-ring SDF feathered drop shadow / ambient glow */
static void draw_shadow_rect_cmd(SimRaster *r, const MpxDrawCmd *cmd) {
  MpxRect rc = cmd->rect;
  double spread = (double)cmd->data.shadow_rect.spread_px;
  if (spread < 1.0) {
    spread = 1.0;
  }
  double inner_w = (double)rc.w - spread * 2.0;
  double inner_h = (double)rc.h - spread * 2.0;
  if (inner_w < 2.0) {
    inner_w = 2.0;
  }
  if (inner_h < 2.0) {
    inner_h = 2.0;
  }
  double rad = (double)cmd->data.shadow_rect.radius_px;
  double base_a = (double)(cmd->color & 0xFFu);
  uint32_t rgb = cmd->color & UINT32_C(0xFFFFFF00);

  for (int32_t dy = 0; dy < rc.h; ++dy) {
    int32_t y = (int32_t)rc.y + dy;
    double py = (double)dy + 0.5 - spread;
    for (int32_t dx = 0; dx < rc.w; ++dx) {
      int32_t x = (int32_t)rc.x + dx;
      double px = (double)dx + 0.5 - spread;
      double d = sdf_rounded_rect(px, py, inner_w, inner_h, rad, MPX_CORNER_ALL);
      double t = 1.0 - clamp01(d / spread);
      double falloff = t * t * (3.0 - 2.0 * t);
      uint32_t a = (uint32_t)(base_a * falloff + 0.5);
      if (a > 0u) {
        put_pixel_clipped(r, x, y, rgb | a, true);
      }
    }
  }
}

/* Bilinear-sampled texture quad with anti-aliased rounded corners */
static RgbF sample_bilinear_f(const SimTexture *tex, double u, double v) {
  double fx = clamp01(u) * (double)(tex->w - 1u);
  double fy = clamp01(v) * (double)(tex->h - 1u);
  uint32_t x0 = (uint32_t)fx;
  uint32_t y0 = (uint32_t)fy;
  uint32_t x1 = x0 + 1u < tex->w ? x0 + 1u : x0;
  uint32_t y1 = y0 + 1u < tex->h ? y0 + 1u : y0;
  double tx = fx - (double)x0;
  double ty = fy - (double)y0;

  uint32_t c00 = tex->pixels[(size_t)y0 * tex->w + x0];
  uint32_t c10 = tex->pixels[(size_t)y0 * tex->w + x1];
  uint32_t c01 = tex->pixels[(size_t)y1 * tex->w + x0];
  uint32_t c11 = tex->pixels[(size_t)y1 * tex->w + x1];

  double w00 = (1.0 - tx) * (1.0 - ty);
  double w10 = tx * (1.0 - ty);
  double w01 = (1.0 - tx) * ty;
  double w11 = tx * ty;

  RgbF out;
  out.r = ((c00 >> 24) & 0xFFu) * w00 + ((c10 >> 24) & 0xFFu) * w10 +
          ((c01 >> 24) & 0xFFu) * w01 + ((c11 >> 24) & 0xFFu) * w11;
  out.g = ((c00 >> 16) & 0xFFu) * w00 + ((c10 >> 16) & 0xFFu) * w10 +
          ((c01 >> 16) & 0xFFu) * w01 + ((c11 >> 16) & 0xFFu) * w11;
  out.b = ((c00 >> 8) & 0xFFu) * w00 + ((c10 >> 8) & 0xFFu) * w10 +
          ((c01 >> 8) & 0xFFu) * w01 + ((c11 >> 8) & 0xFFu) * w11;
  return out;
}

static uint32_t sample_bilinear(const SimTexture *tex, double u, double v) {
  RgbF c = sample_bilinear_f(tex, u, v);
  uint32_t r = (uint32_t)(c.r + 0.5);
  uint32_t g = (uint32_t)(c.g + 0.5);
  uint32_t b = (uint32_t)(c.b + 0.5);
  return (r << 24) | (g << 16) | (b << 8) | 0xFFu;
}

static void draw_textured_quad_cmd(SimRaster *r, MpxRect rc, uint32_t tex_id,
                                   bool is_video, uint16_t u0_q12,
                                   uint16_t v0_q12, uint16_t u1_q12,
                                   uint16_t v1_q12, uint16_t radius,
                                   uint8_t corner_mask, bool mark_ui) {
  const SimTexture *tex = sim_get_texture(r, tex_id, is_video);
  if (tex == NULL) {
    return;
  }
  double u0 = (double)u0_q12 / 4096.0;
  double u1 = (double)u1_q12 / 4096.0;
  double v0 = (double)v0_q12 / 4096.0;
  double v1 = (double)v1_q12 / 4096.0;
  double rad = (double)radius;
  uint8_t cmask = corner_mask == 0u ? (uint8_t)MPX_CORNER_ALL : corner_mask;

  for (int32_t dy = 0; dy < rc.h; ++dy) {
    int32_t y = (int32_t)rc.y + dy;
    double py = (double)dy + 0.5;
    double v = v0 + (v1 - v0) * (py / (double)rc.h);
    for (int32_t dx = 0; dx < rc.w; ++dx) {
      int32_t x = (int32_t)rc.x + dx;
      double px = (double)dx + 0.5;
      double cov = 1.0;
      if (rad > 0.5) {
        double d = sdf_rounded_rect(px, py, (double)rc.w, (double)rc.h, rad,
                                    cmask);
        cov = clamp01(0.5 - d);
        if (cov <= 0.002) {
          continue;
        }
      }
      double u = u0 + (u1 - u0) * (px / (double)rc.w);
      if (!mark_ui) {
        RgbF cf = sample_bilinear_f(tex, u, v);
        put_pixel_clipped_dither(r, x, y, cf.r, cf.g, cf.b, cov * 255.0, false);
      } else {
        uint32_t col = sample_bilinear(tex, u, v);
        if (cov < 0.998) {
          col = scale_alpha(col, (uint32_t)(cov * 255.0 + 0.5));
        }
        put_pixel_clipped(r, x, y, col, true);
      }
    }
  }
}

/* ============================================================================
 * Anti-Aliased Proportional Inter Display / Inter Font Atlas Renderer
 * ============================================================================ */

static uint8_t sample_glyph_alpha_bilinear(const uint8_t *pixels, uint32_t gw,
                                           uint32_t gh, double sx, double sy) {
  if (sx < -0.5 || sy < -0.5 || sx > (double)gw - 0.5 || sy > (double)gh - 0.5) {
    return 0u;
  }
  int32_t x0 = (int32_t)floor(sx);
  int32_t y0 = (int32_t)floor(sy);
  double tx = sx - (double)x0;
  double ty = sy - (double)y0;

  double a00 = (x0 >= 0 && y0 >= 0 && (uint32_t)x0 < gw && (uint32_t)y0 < gh)
                   ? (double)pixels[(size_t)y0 * gw + (size_t)x0]
                   : 0.0;
  double a10 = (x0 + 1 >= 0 && y0 >= 0 && (uint32_t)(x0 + 1) < gw && (uint32_t)y0 < gh)
                   ? (double)pixels[(size_t)y0 * gw + (size_t)(x0 + 1)]
                   : 0.0;
  double a01 = (x0 >= 0 && y0 + 1 >= 0 && (uint32_t)x0 < gw && (uint32_t)(y0 + 1) < gh)
                   ? (double)pixels[(size_t)(y0 + 1) * gw + (size_t)x0]
                   : 0.0;
  double a11 = (x0 + 1 >= 0 && y0 + 1 >= 0 && (uint32_t)(x0 + 1) < gw && (uint32_t)(y0 + 1) < gh)
                   ? (double)pixels[(size_t)(y0 + 1) * gw + (size_t)(x0 + 1)]
                   : 0.0;

  double v = a00 * (1.0 - tx) * (1.0 - ty) + a10 * tx * (1.0 - ty) +
             a01 * (1.0 - tx) * ty + a11 * tx * ty;
  /* Mild contrast curve keeps upscaled display glyphs razor sharp */
  double norm = clamp01(v / 255.0);
  double sharp = smoothstep(0.08, 0.92, norm);
  return (uint8_t)(sharp * 255.0 + 0.5);
}

static void draw_glyph_run_cmd(SimRaster *r, const MpxDrawList *list,
                               const MpxDrawCmd *cmd) {
  const char *text = &list->text_arena[cmd->data.glyph_run.text_offset];
  size_t len = cmd->data.glyph_run.text_len;
  uint8_t font_px = cmd->data.glyph_run.font_size_px;
  uint8_t is_t4 = r->even_scanlines ? 1u : 0u;

  uint16_t scale_q8 = 256u;
  const MpxFontFace *face = mpx_font_atlas_select(font_px, is_t4, &scale_q8);
  const uint8_t *atlas = mpx_font_atlas_pixels();
  double scale = (double)scale_q8 / 256.0;

  int32_t total_w = mpx_font_measure_text_px(text, len, font_px, is_t4);
  int32_t start_x = cmd->rect.x;
  if (cmd->data.glyph_run.align == (uint8_t)MPX_ALIGN_CENTER) {
    start_x = cmd->rect.x + (cmd->rect.w - total_w) / 2;
  } else if (cmd->data.glyph_run.align == (uint8_t)MPX_ALIGN_RIGHT) {
    start_x = cmd->rect.x + cmd->rect.w - total_w;
  }
  if (start_x < cmd->rect.x) {
    start_x = cmd->rect.x;
  }

  /* Optical vertical centering using face cap_height */
  double cap_h = (double)face->cap_height * scale;
  int32_t baseline_y =
      cmd->rect.y + (int32_t)floor(((double)cmd->rect.h + cap_h) * 0.5 + 0.5);

  /* Sample actual background behind text center BEFORE drawing for WCAG audit */
  int32_t sample_x = start_x + (total_w < cmd->rect.w ? total_w : cmd->rect.w) / 2;
  int32_t sample_y = baseline_y - (int32_t)(cap_h * 0.5);
  if (sample_x >= 0 && sample_y >= 0 && (uint32_t)sample_x < r->w &&
      (uint32_t)sample_y < r->h) {
    uint32_t bg = r->fb[(size_t)sample_y * r->w + (size_t)sample_x];
    double cr = contrast_ratio(cmd->color, bg);
    r->text_checks++;
    if (cr < r->min_text_contrast) {
      r->min_text_contrast = cr;
    }
    if (cr < 4.5) {
      r->contrast_failures++;
      fprintf(stderr,
              "CONTRAST FAIL (text): \"%s\" fg=0x%08X bg=0x%08X CR=%.2f:1 (<4.5:1)\n",
              text, cmd->color, bg, cr);
    }
  }

  int32_t max_x = cmd->rect.x + cmd->rect.w;
  int32_t max_y = cmd->rect.y + cmd->rect.h;
  const char *p = text;
  const char *end = text + len;
  double pen_x = (double)start_x;

  while (p < end) {
    uint32_t cp = mpx_utf8_next(&p, end);
    const MpxFontGlyph *g = &face->glyphs[mpx_font_atlas_slot(cp)];

    if (g->width > 0u && g->height > 0u) {
      const uint8_t *gpix = atlas + g->offset;
      if (scale_q8 == 256u) {
        /* 1:1 native anti-aliased glyph blit */
        int32_t gx0 = (int32_t)floor(pen_x + 0.5) + (int32_t)g->bearing_x;
        int32_t gy0 = baseline_y + (int32_t)g->bearing_y;
        for (uint8_t gy = 0u; gy < g->height; ++gy) {
          int32_t py = gy0 + (int32_t)gy;
          if (py < cmd->rect.y || py >= max_y) {
            continue;
          }
          for (uint8_t gx = 0u; gx < g->width; ++gx) {
            int32_t px = gx0 + (int32_t)gx;
            if (px < cmd->rect.x || px >= max_x) {
              continue;
            }
            uint8_t a = gpix[(size_t)gy * g->width + gx];
            if (a > 0u) {
              put_pixel_clipped(r, px, py, scale_alpha(cmd->color, a), true);
            }
          }
        }
      } else {
        /* Smooth bilinear-upscaled HD display glyph */
        double gx0_f = pen_x + (double)g->bearing_x * scale;
        double gy0_f = (double)baseline_y + (double)g->bearing_y * scale;
        int32_t out_w = (int32_t)ceil((double)g->width * scale);
        int32_t out_h = (int32_t)ceil((double)g->height * scale);
        int32_t ix0 = (int32_t)floor(gx0_f);
        int32_t iy0 = (int32_t)floor(gy0_f);
        for (int32_t oy = 0; oy < out_h; ++oy) {
          int32_t py = iy0 + oy;
          if (py < cmd->rect.y || py >= max_y) {
            continue;
          }
          double sy = ((double)py + 0.5 - gy0_f) / scale - 0.5;
          for (int32_t ox = 0; ox < out_w; ++ox) {
            int32_t px = ix0 + ox;
            if (px < cmd->rect.x || px >= max_x) {
              continue;
            }
            double sx = ((double)px + 0.5 - gx0_f) / scale - 0.5;
            uint8_t a = sample_glyph_alpha_bilinear(gpix, g->width, g->height,
                                                    sx, sy);
            if (a > 0u) {
              put_pixel_clipped(r, px, py, scale_alpha(cmd->color, a), true);
            }
          }
        }
      }
    }

    pen_x += (double)g->advance_px * scale;
    if ((int32_t)pen_x >= max_x) {
      break;
    }
  }
}

static MpxStatus sim_gfx_submit(void *ctx, const MpxDrawList *list) {
  SimRaster *r = (SimRaster *)ctx;
  sim_clear(r, MPX_COLOR_CANVAS_RGBA8);

  for (uint8_t layer = 0u; layer <= 31u; ++layer) {
    for (size_t i = 0u; i < list->cmd_count; ++i) {
      const MpxDrawCmd *c = &list->cmds[i];
      if (c->layer != layer) {
        continue;
      }
      switch ((MpxDrawCmdType)c->type) {
      case MPX_DRAW_FILL_RECT:
        draw_rect_aa(r, c->rect, c->color, c->data.fill_rect.border_color,
                     c->stroke_px, 0u, true);
        break;
      case MPX_DRAW_ROUND_RECT_9SLICE:
        if (c->data.round_rect.border_color == MPX_FOCUS_OUTLINE_RGBA8 &&
            (c->stroke_px >= list->layout.min_stroke_px ||
             c->color == MPX_FOCUS_OUTLINE_RGBA8)) {
          uint32_t bg_ref = c->color == MPX_FOCUS_OUTLINE_RGBA8
                                ? MPX_COLOR_CANVAS_RGBA8
                                : c->color;
          double cr = contrast_ratio(c->data.round_rect.border_color, bg_ref);
          r->focus_checks++;
          if (cr < r->min_focus_contrast) {
            r->min_focus_contrast = cr;
          }
          if (cr < 4.5) {
            r->contrast_failures++;
            fprintf(stderr,
                    "CONTRAST FAIL (focus): border=0x%08X bg=0x%08X CR=%.2f:1\n",
                    c->data.round_rect.border_color, bg_ref, cr);
          }
        }
        draw_rect_aa(r, c->rect, c->color, c->data.round_rect.border_color,
                     c->stroke_px, c->data.round_rect.radius_px, true);
        break;
      case MPX_DRAW_GRADIENT_QUAD:
        draw_gradient_quad_cmd(r, c);
        break;
      case MPX_DRAW_SHADOW_RECT:
        draw_shadow_rect_cmd(r, c);
        break;
      case MPX_DRAW_TEXTURE_QUAD:
        draw_textured_quad_cmd(
            r, c->rect, c->data.texture_quad.texture_id, false,
            c->data.texture_quad.u0_q12, c->data.texture_quad.v0_q12,
            c->data.texture_quad.u1_q12, c->data.texture_quad.v1_q12,
            c->data.texture_quad.radius_px, c->data.texture_quad.corner_mask,
            (c->flags & MPX_DRAW_FLAG_FULL_BLEED) == 0u);
        break;
      case MPX_DRAW_VIDEO_PLANE:
        draw_textured_quad_cmd(r, c->rect, c->data.video_plane.plane_id, true,
                               0u, 0u, 4096u, 4096u,
                               c->data.video_plane.radius_px, MPX_CORNER_ALL,
                               true);
        break;
      case MPX_DRAW_GLYPH_RUN:
        draw_glyph_run_cmd(r, list, c);
        break;
      case MPX_DRAW_CLIP_PUSH:
        if (r->clip_top < MPX_MAX_CLIP_DEPTH) {
          r->clip_stack[++r->clip_top] = c->rect;
        }
        break;
      case MPX_DRAW_CLIP_POP:
        if (r->clip_top > 0) {
          r->clip_top--;
        }
        break;
      }
    }
  }
  return MPX_OK;
}

/* ============================================================================
 * Automated Tier 4 480i Degradation Gate (Honest UI Safe-Area + Flicker + WCAG)
 * ============================================================================ */

typedef struct GateReport {
  uint32_t overscan_ui_violations;
  uint32_t interlace_flicker_pixels;
  double min_text_contrast;
  double min_focus_contrast;
  uint32_t contrast_failures;
  bool passed;
} GateReport;

static GateReport run_tier4_480i_gate(const SimRaster *r, const char *label) {
  GateReport rep;
  memset(&rep, 0, sizeof(rep));
  rep.min_text_contrast = r->min_text_contrast;
  rep.min_focus_contrast = r->min_focus_contrast;
  rep.contrast_failures = r->contrast_failures;

  /*
   * 1. Title-safe UI rect audit: x in [24, 616), y in [18, 462) -> 592x444.
   *    Full-bleed blurred backdrop & scrims intentionally bleed edge-to-edge,
   *    while 100% of interactive UI chrome, text, buttons, shadows & cards
   *    MUST stay strictly inside 592x444 (overscan_ui_px == 0).
   */
  for (uint32_t y = 0u; y < r->h; ++y) {
    for (uint32_t x = 0u; x < r->w; ++x) {
      bool outside = (x < MPX_TIER4_SAFE_X ||
                      x >= MPX_TIER4_SAFE_X + MPX_TIER4_SAFE_W ||
                      y < MPX_TIER4_SAFE_Y ||
                      y >= MPX_TIER4_SAFE_Y + MPX_TIER4_SAFE_H);
      if (outside && r->ui_mask[(size_t)y * r->w + x] != 0u) {
        rep.overscan_ui_violations++;
      }
    }
  }

  /* 2. 480i Interlace flicker detector across entire 640x480 frame */
  for (uint32_t y = 1u; y + 1u < r->h; ++y) {
    for (uint32_t x = 0u; x < r->w; ++x) {
      double yc = perceptual_luma_255(r->fb[(size_t)y * r->w + x]);
      double yu = perceptual_luma_255(r->fb[(size_t)(y - 1u) * r->w + x]);
      double yd = perceptual_luma_255(r->fb[(size_t)(y + 1u) * r->w + x]);
      double du = yc - yu;
      double dd = yc - yd;
      if ((du >= 24.0 && dd >= 24.0) || (du <= -24.0 && dd <= -24.0)) {
        if (rep.interlace_flicker_pixels < 6u) {
          fprintf(stderr, "    [flicker %s] (%u,%u) u=%.1f c=%.1f d=%.1f\n",
                  label, x, y, yu, yc, yd);
        }
        rep.interlace_flicker_pixels++;
      }
    }
  }

  rep.passed = (rep.overscan_ui_violations == 0u) &&
               (rep.interlace_flicker_pixels == 0u) &&
               (rep.contrast_failures == 0u) &&
               (rep.min_text_contrast >= 4.5) &&
               (rep.min_focus_contrast >= 4.5);

  printf("  [480i GATE: %-12s] %s | overscan_ui_px=%u | flicker_1px=%u | "
         "min_text_CR=%.2f:1 | min_focus_CR=%.2f:1\n",
         label, rep.passed ? "PASS" : "FAIL", rep.overscan_ui_violations,
         rep.interlace_flicker_pixels, rep.min_text_contrast,
         rep.min_focus_contrast);
  return rep;
}

static bool render_scene(MpxApp *app, MpxDrawList *list, SimRaster *raster,
                         const char *png_path, bool run_480i_gate,
                         const char *label) {
  MpxStatus st = mpx_app_render(app, list, 16667u);
  if (st != MPX_OK) {
    fprintf(stderr, "ERROR: mpx_app_render(%s) failed with status %d\n", label,
            (int)st);
    return false;
  }
  st = sim_gfx_submit(raster, list);
  if (st != MPX_OK) {
    fprintf(stderr, "ERROR: sim_gfx_submit(%s) failed\n", label);
    return false;
  }

  char perf_line[512];
  size_t perf_len = 0u;
  if (mpx_app_format_perf_json(app, perf_line, sizeof(perf_line), &perf_len) ==
      MPX_OK) {
    printf("  %s\n", perf_line);
  }

  bool ok = true;
  if (run_480i_gate) {
    GateReport rep = run_tier4_480i_gate(raster, label);
    if (!rep.passed) {
      ok = false;
    }
  } else {
    printf("  [HD CHECK : %-12s] %s | cmds=%zu | min_text_CR=%.2f:1 | "
           "min_focus_CR=%.2f:1\n",
           label, raster->contrast_failures == 0u ? "PASS" : "FAIL",
           list->cmd_count, raster->min_text_contrast,
           raster->min_focus_contrast);
    if (raster->contrast_failures != 0u) {
      ok = false;
    }
  }

  if (png_path != NULL) {
    if (!write_rgba_png(png_path, raster->fb, raster->w, raster->h)) {
      return false;
    }
    printf("  [PNG WRITE] %s (%ux%u)\n", png_path, raster->w, raster->h);
  }
  return ok;
}

int main(int argc, char **argv) {
  const char *out_dir = "apps/consoles/host-sim/out";
  const char *live_bundle_dir = NULL;
  bool out_dir_set = false;

  for (int i = 1; i < argc; ++i) {
    if (strcmp(argv[i], "--live-bundle") == 0) {
      if (i + 1 >= argc) {
        fprintf(stderr, "ERROR: --live-bundle requires a directory path\n");
        return 1;
      }
      live_bundle_dir = argv[++i];
    } else if (argv[i][0] == '-') {
      fprintf(stderr,
              "Usage: %s [out_dir] [--live-bundle <bundle_dir>]\n", argv[0]);
      return 1;
    } else if (!out_dir_set) {
      out_dir = argv[i];
      out_dir_set = true;
    } else {
      fprintf(stderr,
              "Usage: %s [out_dir] [--live-bundle <bundle_dir>]\n", argv[0]);
      return 1;
    }
  }

  static LiveBundle live_bundle;
  const LiveBundle *active_bundle = NULL;
  if (live_bundle_dir != NULL) {
    if (!live_bundle_load(&live_bundle, live_bundle_dir)) {
      return 1;
    }
    active_bundle = &live_bundle;
  }

  char path_buf[512];
  static MpxApp app;
  static MpxDrawList list;
  bool all_ok = true;

  printf("=== Multiplex Host Reference Presenter & Tier 4 480i Gate ===\n");
  if (active_bundle != NULL) {
    printf("  [LIVE BUNDLE] server=%s user=%s dir=%s\n",
           active_bundle->server_name[0] != '\0' ? active_bundle->server_name
                                                 : "(unknown)",
           active_bundle->user_name[0] != '\0' ? active_bundle->user_name
                                               : "(unknown)",
           active_bundle->bundle_dir);
  }

  /* 1. Tier 4 (640x480) - GameCube / Wii / PS2 / Original Xbox */
  SimRaster r_t4;
  if (!sim_init(&r_t4, MPX_TIER4_LOGICAL_W, MPX_TIER4_LOGICAL_H, true)) {
    return 1;
  }
  r_t4.live_bundle = active_bundle;
  MpxAppConfig cfg_t4 = {"gamecube-host-sim", "gc-livingroom", MPX_TIER_4,
                         UINT64_C(24) * 1024u * 1024u};
  (void)mpx_app_init(&app, &cfg_t4, 1000u);
  if (active_bundle != NULL) {
    apply_live_bundle_to_app(&app, active_bundle, cfg_t4.local_device_id);
  } else {
    (void)mpx_app_seed_demo(&app);
  }

  /* Home screen (Tier 4 -> tier4-home.png) */
  snprintf(path_buf, sizeof(path_buf), "%s/tier4-home.png", out_dir);
  if (!render_scene(&app, &list, &r_t4, path_buf, true, "tier4-home")) {
    all_ok = false;
  }

  /* Watch Together Room screen (Tier 4 -> tier4-room.png) */
  (void)mpx_app_set_screen(&app, MPX_SCREEN_ROOM);
  app.room_zone = MPX_ROOM_FOCUS_REACTIONS;
  app.reaction_focus_idx = 1u; /* Fire selected */
  snprintf(path_buf, sizeof(path_buf), "%s/tier4-room.png", out_dir);
  if (!render_scene(&app, &list, &r_t4, path_buf, true, "tier4-room")) {
    all_ok = false;
  }

  /* Verify remaining Tier 4 screens through the 480i gate */
  (void)mpx_app_set_screen(&app, MPX_SCREEN_PIN_AUTH);
  if (!render_scene(&app, &list, &r_t4, NULL, true, "tier4-pin")) {
    all_ok = false;
  }
  (void)mpx_app_set_screen(&app, MPX_SCREEN_DETAIL);
  if (!render_scene(&app, &list, &r_t4, NULL, true, "tier4-detail")) {
    all_ok = false;
  }
  (void)mpx_app_set_screen(&app, MPX_SCREEN_PLAYER);
  if (!render_scene(&app, &list, &r_t4, NULL, true, "tier4-player")) {
    all_ok = false;
  }
  sim_free(&r_t4);

  /* 2. Tier 3 (1280x720) - PS3 / Xbox 360 / Switch Handheld */
  SimRaster r_t3;
  if (!sim_init(&r_t3, MPX_TIER3_LOGICAL_W, MPX_TIER3_LOGICAL_H, false)) {
    return 1;
  }
  r_t3.live_bundle = active_bundle;
  MpxAppConfig cfg_t3 = {"ps3-host-sim", "ps3-livingroom", MPX_TIER_3,
                         UINT64_C(256) * 1024u * 1024u};
  (void)mpx_app_init(&app, &cfg_t3, 2000u);
  if (active_bundle != NULL) {
    apply_live_bundle_to_app(&app, active_bundle, cfg_t3.local_device_id);
  } else {
    (void)mpx_app_seed_demo(&app);
  }
  if (!render_scene(&app, &list, &r_t3, NULL, false, "tier3-home")) {
    all_ok = false;
  }
  sim_free(&r_t3);

  /* 3. Tier 2 (1920x1080) - Switch Docked / PS4 / PS5 / Xbox One / One X */
  SimRaster r_t2;
  if (!sim_init(&r_t2, MPX_TIER2_LOGICAL_W, MPX_TIER2_LOGICAL_H, false)) {
    return 1;
  }
  r_t2.live_bundle = active_bundle;
  MpxAppConfig cfg_t2 = {"ps5-host-sim", "ps5-theater", MPX_TIER_2,
                         UINT64_C(4096) * 1024u * 1024u};
  (void)mpx_app_init(&app, &cfg_t2, 3000u);
  if (active_bundle != NULL) {
    apply_live_bundle_to_app(&app, active_bundle, cfg_t2.local_device_id);
  } else {
    (void)mpx_app_seed_demo(&app);
  }
  snprintf(path_buf, sizeof(path_buf), "%s/tier2-home.png", out_dir);
  if (!render_scene(&app, &list, &r_t2, path_buf, false, "tier2-home")) {
    all_ok = false;
  }
  sim_free(&r_t2);

  if (!all_ok) {
    fprintf(stderr, "\nHOST-SIM GATE FAILED!\n");
    return 1;
  }
  printf("\nALL HOST-SIM RENDERS & 480i DEGRADATION GATES PASSED.\n");
  return 0;
}
