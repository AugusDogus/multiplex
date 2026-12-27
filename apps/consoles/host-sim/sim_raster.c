#define _POSIX_C_SOURCE 200809L
/*
 * Host-only software renderer for MpxDrawList and the checks every console
 * screen must pass. Consoles submit the same draw lists to their GPUs.
 */
#include "sim_raster.h"
#include "../cinema.h"
#include "mpx_font_atlas.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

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

/* ============================================================================
 * Host Reference Software Oracle (Implements MpxGfxHal)
 * ============================================================================ */


bool sim_init(SimRaster *r, uint32_t w, uint32_t h, bool even_scanlines) {
  memset(r, 0, sizeof(*r));
  r->w = w;
  r->h = h;
  r->even_scanlines = even_scanlines;
  r->fb = (uint32_t *)malloc((size_t)w * (size_t)h * sizeof(uint32_t));
  r->ui_mask = (uint8_t *)malloc((size_t)w * (size_t)h);
  r->photo_mask = (uint8_t *)calloc((size_t)w, (size_t)h);
  r->rule_mask = (uint8_t *)calloc((size_t)w, (size_t)h);
  r->dense_mask = (uint8_t *)calloc((size_t)w, (size_t)h);
  r->ink = (uint16_t *)calloc((size_t)w * (size_t)h, sizeof(*r->ink));
  if (r->fb == NULL || r->ui_mask == NULL || r->photo_mask == NULL ||
      r->rule_mask == NULL || r->dense_mask == NULL || r->ink == NULL) {
    sim_free(r);
    return false;
  }
  r->min_text_contrast = 21.0;
  r->min_focus_contrast = 21.0;
  return true;
}

void sim_free(SimRaster *r) {
  for (size_t i = 0u; i < r->tex_count; ++i) {
    free(r->tex_cache[i].pixels);
    r->tex_cache[i].pixels = NULL;
  }
  r->tex_count = 0u;
  free(r->fb);
  free(r->ui_mask);
  free(r->photo_mask);
  free(r->rule_mask);
  free(r->dense_mask);
  free(r->ink);
  r->fb = NULL;
  r->ui_mask = NULL;
  r->photo_mask = NULL;
  r->rule_mask = NULL;
  r->dense_mask = NULL;
  r->ink = NULL;
}

static void sim_clear(SimRaster *r, uint32_t color) {
  size_t total = (size_t)r->w * (size_t)r->h;
  for (size_t i = 0u; i < total; ++i) {
    r->fb[i] = color;
  }
  memset(r->ui_mask, 0, total);
  memset(r->photo_mask, 0, total);
  memset(r->rule_mask, 0, total);
  memset(r->dense_mask, 0, total);
  memset(r->ink, 0, total * sizeof(*r->ink));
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
  r->text_cut = r->text_crowded = r->text_crossed = 0u;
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

  if (is_video && r->live_video != NULL &&
      r->live_video->video_frames_decoded > 0u) {
    const HostAvDecoder *v = r->live_video;
    size_t n = (size_t)v->width * v->height;
    uint32_t *px = (uint32_t *)malloc(n * sizeof(uint32_t));
    if (px == NULL) {
      return NULL;
    }
    memcpy(px, v->rgba, n * sizeof(uint32_t));
    if (r->even_scanlines) {
      deflicker_texture_480i(px, v->width, v->height);
    }
    SimTexture *slot = &r->tex_cache[r->tex_count++];
    slot->tex_id = tex_id;
    slot->is_video = true;
    slot->w = v->width;
    slot->h = v->height;
    slot->pixels = px;
    return slot;
  }

  bool is_backdrop = (!is_video && tex_id >= 1000u);
  uint32_t tw = (is_backdrop || is_video) ? 320u : 180u;
  uint32_t th = (is_backdrop || is_video) ? 180u : 270u;
  if (r->even_scanlines && !is_video) {
    /* The size SD consoles upload: scaling a larger picture down would undo
     * its vertical filter. */
    tw = is_backdrop ? 240u : 112u;
    th = is_backdrop ? 136u : 168u;
  }
  uint32_t *px =
      generate_cinema_texture(tex_id, is_video, tw, th, r->even_scanlines);
  if (px == NULL) {
    return NULL;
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

static MpxRect current_clip(const SimRaster *r) {
  return r->clip_stack[r->clip_top];
}

/* Something solid went over whatever was here. */
static void cover_pixel(SimRaster *r, size_t idx) {
  r->photo_mask[idx] = 0u;
  r->rule_mask[idx] = 0u;
  r->dense_mask[idx] = 0u;
  r->ink[idx] = 0u;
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
  if ((color & 0xFFu) > 0xF0u) {
    cover_pixel(r, idx);
  }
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

/* A filled shape. One thin enough to be a line is remembered, since a line
 * through words reads as struck out, whichever of the two is on top. */
static void draw_fill_cmd(SimRaster *r, const MpxDrawCmd *cmd, uint32_t border,
                          uint16_t radius) {
  enum { THIN = 4, FAINT = 0x40 };
  const MpxRect rc = cmd->rect, c = current_clip(r);
  const bool line = (rc.w <= THIN || rc.h <= THIN) &&
                    (cmd->color & 0xFFu) > FAINT;
  const int32_t x0 = rc.x > c.x ? rc.x : c.x, y0 = rc.y > c.y ? rc.y : c.y;
  const int32_t x1 = rc.x + rc.w < c.x + c.w ? rc.x + rc.w : c.x + c.w;
  const int32_t y1 = rc.y + rc.h < c.y + c.h ? rc.y + rc.h : c.y + c.h;
  bool crossed = false;
  for (int32_t y = y0; line && y < y1; ++y) {
    for (int32_t x = x0; x < x1; ++x) {
      crossed = crossed || r->ink[(size_t)y * r->w + (size_t)x] != 0u;
    }
  }
  draw_rect_aa(r, rc, cmd->color, border, cmd->stroke_px, radius,
               (cmd->flags & MPX_DRAW_FLAG_FULL_BLEED) == 0u);
  for (int32_t y = y0; line && y < y1; ++y) {
    for (int32_t x = x0; x < x1; ++x) {
      r->rule_mask[(size_t)y * r->w + (size_t)x] = 1u;
    }
  }
  if (crossed) {
    ++r->text_crossed;
    fprintf(stderr, "TEXT FAIL (line over text): %dx%d at %d,%d\n", rc.w, rc.h,
            rc.x, rc.y);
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
  if (sa > 240.0) {
    cover_pixel(r, idx);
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
      double a = base_a * falloff;
      if (a > 0.25) {
        /* Float alpha + 4x4 Bayer output dither: no stepped shadow contours */
        put_pixel_clipped_dither(r, x, y, (double)((rgb >> 24) & 0xFFu),
                                 (double)((rgb >> 16) & 0xFFu),
                                 (double)((rgb >> 8) & 0xFFu), a, true);
      }
    }
  }
}

/* Bilinear-sampled texture quad with anti-aliased rounded corners */
static RgbF sample_bilinear_f(const SimTexture *tex, double u, double v,
                              double *alpha) {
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
  *alpha = (c00 & 0xFFu) * w00 + (c10 & 0xFFu) * w10 + (c01 & 0xFFu) * w01 +
           (c11 & 0xFFu) * w11;
  return out;
}

static void draw_textured_quad_cmd(SimRaster *r, MpxRect rc, uint32_t tex_id,
                                   bool is_video, uint16_t u0_q12,
                                   uint16_t v0_q12, uint16_t u1_q12,
                                   uint16_t v1_q12, uint16_t radius,
                                   uint8_t corner_mask, uint8_t alpha,
                                   bool mark_ui) {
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

  /* Aspect-preserving cover crop, as in mpx_fb_render.c draw_texture_quad:
   * full-bleed artwork (not UI) keeps the top 20% bias, the rest is centered. */
  double full_w = (double)rc.w / (u1 - u0);
  double full_h = (double)rc.h / (v1 - v0);
  double fill = ((double)tex->w * full_h) / ((double)tex->h * full_w);
  if (fill > 1.0) {
    double span = 1.0 / fill;
    double start = (1.0 - span) * 0.5;
    u0 = start + span * u0;
    u1 = start + span * u1;
  } else {
    double start = (1.0 - fill) * (mark_ui ? 0.5 : 0.2);
    v0 = start + fill * v0;
    v1 = start + fill * v1;
  }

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
      /* Float bilinear sample + 4x4 Bayer output dither on every textured
       * quad (backdrops AND posters) so upscaled gradients never band. */
      double own;
      RgbF cf = sample_bilinear_f(tex, u, v, &own);
      put_pixel_clipped_dither(r, x, y, cf.r, cf.g, cf.b, cov * own * alpha / 255.0,
                               mark_ui);
      if (!is_video && tex_id >= MPX_APP_ART_FIRST_ID && x >= 0 && y >= 0 &&
          (uint32_t)x < r->w && (uint32_t)y < r->h) {
        r->photo_mask[(size_t)y * r->w + (size_t)x] = 1u;
      }
    }
  }
}

/* Letterboxes the decoded picture inside its plane, as in mpx_fb_render.c
 * draw_video_plane: the picture's own dimensions decide the fit. */
static void draw_video_plane_cmd(SimRaster *r, const MpxDrawCmd *cmd) {
  const uint32_t plane_id = cmd->data.video_plane.plane_id;
  const SimTexture *tex = sim_get_texture(r, plane_id, true);
  if (tex == NULL) {
    return;
  }
  const MpxRect rc = cmd->rect;
  const bool mark_ui = (cmd->flags & MPX_DRAW_FLAG_FULL_BLEED) == 0u;
  uint16_t radius = cmd->data.video_plane.radius_px;
  draw_rect_aa(r, rc, cmd->data.video_plane.letterbox_color, 0u, 0u, radius,
               mark_ui);

  int32_t fit_w = rc.w;
  int32_t fit_h = (int32_t)(((int64_t)rc.w * tex->h) / tex->w);
  if (fit_h > rc.h) {
    fit_h = rc.h;
    fit_w = (int32_t)(((int64_t)rc.h * tex->w) / tex->h);
  }
  if (fit_w != rc.w || fit_h != rc.h) {
    radius = 0u; /* The bars, not the picture, meet the rounded corners. */
  }
  MpxRect fit = {(int16_t)(rc.x + (rc.w - fit_w) / 2),
                 (int16_t)(rc.y + (rc.h - fit_h) / 2), (int16_t)fit_w,
                 (int16_t)fit_h};
  draw_textured_quad_cmd(r, fit, plane_id, true, 0u, 0u, 4096u, 4096u, radius,
                         MPX_CORNER_ALL, 255u, mark_ui);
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

typedef struct InkFaults {
  bool cut, crowded, crossed;
} InkFaults;

/* One pixel of a glyph, and what is wrong with where it falls. */
static void put_ink(SimRaster *r, MpxRect box, int32_t x, int32_t y,
                    uint32_t color, uint8_t alpha, uint16_t run,
                    InkFaults *faults) {
  /* AIR is the least space between two runs before they read as one. */
  enum { SOLID = 0x60, AIR = 4 };
  const MpxRect c = current_clip(r);
  const bool inside = x >= box.x && x < box.x + box.w && y >= box.y &&
                      y < box.y + box.h && x >= c.x && x < c.x + c.w &&
                      y >= c.y && y < c.y + c.h;
  if (!inside) {
    faults->cut = faults->cut || alpha > SOLID;
    return;
  }
  const size_t idx = (size_t)y * r->w + (size_t)x;
  if (alpha > SOLID) {
    faults->crossed = faults->crossed || r->rule_mask[idx] != 0u;
    for (int32_t ny = y - 1; ny <= y + 1; ++ny) {
      for (int32_t nx = x - AIR; nx <= x + AIR; ++nx) {
        if (nx < 0 || ny < 0 || (uint32_t)nx >= r->w || (uint32_t)ny >= r->h) {
          continue;
        }
        const uint16_t other = r->ink[(size_t)ny * r->w + (size_t)nx];
        faults->crowded = faults->crowded || (other != 0u && other != run);
      }
    }
  }
  put_pixel_clipped(r, x, y, scale_alpha(color, alpha), true);
  if (alpha > SOLID) {
    r->ink[idx] = run;
  }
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
      cmd->rect.y + cmd->data.glyph_run.drop +
      (int32_t)floor(((double)cmd->rect.h + cap_h) * 0.5 + 0.5);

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

  const char *p = text;
  const char *end = text + len;
  double pen_x = (double)start_x;
  const uint16_t run = (uint16_t)(cmd - list->cmds + 1);
  InkFaults faults = {0};

  while (p < end) {
    uint32_t cp = mpx_utf8_next(&p, end);
    if (mpx_cjk_has(cp)) {
      static MpxCjkInk ink;
      const int32_t x = (int32_t)floor(pen_x + 0.5);
      pen_x += mpx_cjk_advance(cp, font_px, is_t4 != 0u);
      if (!mpx_cjk_draw(cp, font_px, is_t4 != 0u, &ink)) {
        continue;
      }
      const int32_t x0 = x + ink.bearing_x, y0 = baseline_y + ink.bearing_y;
      for (int32_t gy = 0; gy < ink.height; ++gy) {
        for (int32_t gx = 0; gx < ink.width; ++gx) {
          uint8_t a =
              mpx_cjk_alpha(ink.rows, ink.stride, (size_t)gx, (size_t)gy);
          if (a > 0u) {
            put_ink(r, cmd->rect, x0 + gx, y0 + gy, cmd->color, a, run,
                    &faults);
          }
        }
      }
      for (int32_t my = y0 - 1; my <= y0 + ink.height; ++my) {
        for (int32_t mx = x0; mx < x0 + ink.width; ++mx) {
          if (mx >= 0 && my >= 0 && mx < (int32_t)r->w && my < (int32_t)r->h) {
            r->dense_mask[(size_t)my * r->w + (size_t)mx] = 1u;
          }
        }
      }
      continue;
    }
    const MpxFontGlyph *g = &face->glyphs[mpx_font_atlas_slot(cp)];

    if (g->width > 0u && g->height > 0u) {
      const uint8_t *gpix = atlas + g->offset;
      if (scale_q8 == 256u) {
        /* 1:1 native anti-aliased glyph blit */
        int32_t gx0 = (int32_t)floor(pen_x + 0.5) + (int32_t)g->bearing_x;
        int32_t gy0 = baseline_y + (int32_t)g->bearing_y;
        for (uint8_t gy = 0u; gy < g->height; ++gy) {
          for (uint8_t gx = 0u; gx < g->width; ++gx) {
            uint8_t a = gpix[(size_t)gy * g->width + gx];
            if (a > 0u) {
              put_ink(r, cmd->rect, gx0 + (int32_t)gx, gy0 + (int32_t)gy,
                      cmd->color, a, run, &faults);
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
          double sy = ((double)py + 0.5 - gy0_f) / scale - 0.5;
          for (int32_t ox = 0; ox < out_w; ++ox) {
            int32_t px = ix0 + ox;
            double sx = ((double)px + 0.5 - gx0_f) / scale - 0.5;
            uint8_t a = sample_glyph_alpha_bilinear(gpix, g->width, g->height,
                                                    sx, sy);
            if (a > 0u) {
              put_ink(r, cmd->rect, px, py, cmd->color, a, run, &faults);
            }
          }
        }
      }
    }
    pen_x += (double)g->advance_px * scale;
  }
  r->text_cut += faults.cut;
  r->text_crowded += faults.crowded;
  r->text_crossed += faults.crossed;
  if (faults.cut || faults.crowded || faults.crossed) {
    fprintf(stderr, "TEXT FAIL (%s%s%s): \"%s\" in %d,%d %dx%d\n",
            faults.cut ? "cut" : "", faults.crowded ? " crowded" : "",
            faults.crossed ? " crossed" : "", text, cmd->rect.x, cmd->rect.y,
            cmd->rect.w, cmd->rect.h);
  }
}

MpxStatus sim_gfx_submit(void *ctx, const MpxDrawList *list) {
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
        draw_fill_cmd(r, c, c->data.fill_rect.border_color, 0u);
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
        draw_fill_cmd(r, c, c->data.round_rect.border_color,
                      c->data.round_rect.radius_px);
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
            (uint8_t)c->color, (c->flags & MPX_DRAW_FLAG_FULL_BLEED) == 0u);
        break;
      case MPX_DRAW_VIDEO_PLANE:
        draw_video_plane_cmd(r, c);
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


/* Only flagged video, artwork and scrims may reach past the safe area. */
static uint32_t sim_count_overscan(const SimRaster *r, MpxRect safe) {
  uint32_t count = 0;
  for (uint32_t y = 0; y < r->h; ++y) {
    for (uint32_t x = 0; x < r->w; ++x) {
      bool outside = x < (uint32_t)safe.x || x >= (uint32_t)(safe.x + safe.w) ||
                     y < (uint32_t)safe.y || y >= (uint32_t)(safe.y + safe.h);
      if (outside && r->ui_mask[(size_t)y * r->w + x] != 0u) {
        ++count;
      }
    }
  }
  return count;
}

GateReport sim_gate_480i(const SimRaster *r, const char *label) {
  GateReport rep;
  memset(&rep, 0, sizeof(rep));
  rep.min_text_contrast = r->min_text_contrast;
  rep.min_focus_contrast = r->min_focus_contrast;
  rep.contrast_failures = r->contrast_failures;
  rep.text_faults = r->text_cut + r->text_crowded + r->text_crossed;

  const MpxRect safe = {MPX_TIER4_ACTION_SAFE_X, MPX_TIER4_ACTION_SAFE_Y,
                        MPX_TIER4_ACTION_SAFE_W, MPX_TIER4_ACTION_SAFE_H};
  rep.overscan_ui_violations = sim_count_overscan(r, safe);

  /* 480i Interlace flicker detector across entire 640x480 frame */
  for (uint32_t y = 1u; y + 1u < r->h; ++y) {
    for (uint32_t x = 0u; x < r->w; ++x) {
      /* Detail inside a server's photograph is not the interface's. Built-in
       * art is never exempt, so the offline scenes check every line. */
      const uint8_t *photo = &r->photo_mask[(size_t)y * r->w + x];
      if (photo[0] != 0u || photo[-(ptrdiff_t)r->w] != 0u ||
          photo[r->w] != 0u) {
        continue;
      }
      double yc = perceptual_luma_255(r->fb[(size_t)y * r->w + x]);
      double yu = perceptual_luma_255(r->fb[(size_t)(y - 1u) * r->w + x]);
      double yd = perceptual_luma_255(r->fb[(size_t)(y + 1u) * r->w + x]);
      double du = yc - yu;
      double dd = yc - yd;
      /* Characters of a dozen strokes in twenty lines cannot be this calm and
       * still be read (see CALM in mpx_cjk.c). They are held to less. */
      const double limit =
          r->dense_mask[(size_t)y * r->w + x] != 0u ? 112.0 : 24.0;
      if ((du >= limit && dd >= limit) || (du <= -limit && dd <= -limit)) {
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
               (rep.contrast_failures == 0u) && (rep.text_faults == 0u) &&
               (rep.min_text_contrast >= 4.5) &&
               (rep.min_focus_contrast >= 4.5);

  return rep;
}

/* ---- Uploaded artwork ----------------------------------------------------- */

static void drop_texture(SimRaster *r, uint32_t id) {
  for (size_t i = 0u; i < r->tex_count; ++i) {
    if (r->tex_cache[i].tex_id != id || r->tex_cache[i].is_video)
      continue;
    free(r->tex_cache[i].pixels);
    r->tex_cache[i] = r->tex_cache[--r->tex_count];
    return;
  }
}

static MpxStatus sim_upload(void *ctx, uint32_t id, uint16_t w, uint16_t h,
                            const uint8_t *rgba, size_t len) {
  SimRaster *r = ctx;
  if (rgba == NULL || len != (size_t)w * h * 4u)
    return MPX_ERR_INVALID_ARG;
  drop_texture(r, id);
  if (r->tex_count >= SIM_TEX_CACHE_MAX)
    return MPX_ERR_CAPACITY;
  uint32_t *px = malloc((size_t)w * h * sizeof(*px));
  if (px == NULL)
    return MPX_ERR_CAPACITY;
  for (size_t i = 0u; i < (size_t)w * h; ++i)
    px[i] = (uint32_t)rgba[i * 4u] << 24 | (uint32_t)rgba[i * 4u + 1u] << 16 |
            (uint32_t)rgba[i * 4u + 2u] << 8 | rgba[i * 4u + 3u];
  if (r->even_scanlines)
    deflicker_texture_480i(px, w, h);
  r->tex_cache[r->tex_count++] =
      (SimTexture){.tex_id = id, .w = w, .h = h, .pixels = px};
  return MPX_OK;
}

static MpxStatus sim_destroy(void *ctx, uint32_t id) {
  drop_texture(ctx, id);
  return MPX_OK;
}

static MpxStatus sim_begin(void *ctx, MpxRect *viewport) {
  const SimRaster *r = ctx;
  *viewport = (MpxRect){0, 0, (int16_t)r->w, (int16_t)r->h};
  return MPX_OK;
}

static MpxStatus sim_end(void *ctx) {
  (void)ctx;
  return MPX_OK;
}

MpxGfxHal sim_gfx(SimRaster *r) {
  return (MpxGfxHal){r, sim_begin, sim_gfx_submit, sim_end, sim_upload,
                     sim_destroy};
}

void sim_forget_video(SimRaster *r) {
  for (size_t i = 0u; i < r->tex_count; ++i)
    if (r->tex_cache[i].is_video) {
      free(r->tex_cache[i].pixels);
      r->tex_cache[i--] = r->tex_cache[--r->tex_count];
    }
}

bool sim_check(SimRaster *r, const MpxDrawList *list, const char *label,
               const char *png_path) {
  bool ok;
  if (sim_gfx_submit(r, list) != MPX_OK)
    return false;
  if (r->even_scanlines) {
    GateReport rep = sim_gate_480i(r, label);
    ok = rep.passed;
    printf("  [480i GATE: %-18s] %s | cmds=%zu | overscan_ui_px=%u | "
           "flicker_1px=%u | text_faults=%u | min_text_CR=%.2f:1\n",
           label, ok ? "PASS" : "FAIL", list->cmd_count,
           rep.overscan_ui_violations, rep.interlace_flicker_pixels,
           rep.text_faults, rep.min_text_contrast);
  } else {
    uint32_t overscan = sim_count_overscan(r, list->layout.safe_rect);
    uint32_t faults = r->text_cut + r->text_crowded + r->text_crossed;
    ok = overscan == 0u && r->contrast_failures == 0u && faults == 0u;
    printf("  [HD CHECK : %-18s] %s | cmds=%zu | overscan_ui_px=%u | "
           "text_faults=%u | min_text_CR=%.2f:1\n",
           label, ok ? "PASS" : "FAIL", list->cmd_count, overscan, faults,
           r->min_text_contrast);
  }
  if (png_path != NULL && !write_rgba_png(png_path, r->fb, r->w, r->h))
    return false;
  return ok;
}
