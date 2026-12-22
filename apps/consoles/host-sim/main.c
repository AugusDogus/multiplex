#define _POSIX_C_SOURCE 200809L
/*
 * Multiplex Host Reference Presenter & Tier 4 480i Degradation Gate
 *
 * Strictly a host-side software verification oracle: console runtimes submit
 * MpxDrawList GPU quads directly to GX / GS / NV2A / RSX / Xenos / deko3d /
 * piglet / DX12 without CPU framebuffer rasterization.
 */
#include "../cinema.h"
#include "avcodec_decode.h"
#include "mpx_app.h"
#include "mpx_console_io.h"
#include "mpx_core.h"
#include "mpx_font_atlas.h"
#include "mpx_hal.h"
#include "mpx_player.h"
#include "mpx_plex.h"
#include "mpx_sock_hal.h"
#include "mpx_tls_mbedtls.h"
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
#include <sys/stat.h>
#include <time.h>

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

typedef struct SimTexture {
  uint32_t tex_id;
  bool is_video;
  uint32_t w;
  uint32_t h;
  uint32_t *pixels;
} SimTexture;

enum { SIM_TEX_CACHE_MAX = 64 };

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

/* ============================================================================
 * Live Plex Bundle Loader (Strictly Bounded TSV + Binary RGBA8888 Textures)
 * ============================================================================ */

enum {
  LIVE_BUNDLE_PATH_MAX = 512,
  LIVE_BUNDLE_LINE_MAX = 1024,
  LIVE_BUNDLE_MAX_TEX_DIM = 4096,
  LIVE_BUNDLE_MAX_LINKS = MPX_APP_LIBRARY_COUNT * MPX_APP_MAX_ITEMS_PER_SHELF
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

  char shelf_headings[MPX_APP_LIBRARY_COUNT][32];
  bool shelf_heading_set[MPX_APP_LIBRARY_COUNT];
  MpxCatalogItem items[MPX_APP_LIBRARY_COUNT][MPX_APP_MAX_ITEMS_PER_SHELF];
  uint32_t item_backdrop_ids[MPX_APP_LIBRARY_COUNT]
                            [MPX_APP_MAX_ITEMS_PER_SHELF];
  size_t item_counts[MPX_APP_LIBRARY_COUNT];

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
  static const MpxMediaKind k_shelf_kinds[MPX_APP_LIBRARY_COUNT] = {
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
          sidx < MPX_APP_LIBRARY_COUNT) {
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
          sidx >= MPX_APP_LIBRARY_COUNT) {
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
    for (size_t s = 0u; s < MPX_APP_LIBRARY_COUNT && !room_matched; ++s) {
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
    for (size_t s = 0u; s < MPX_APP_LIBRARY_COUNT; ++s) {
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
  static const MpxMediaKind k_shelf_kinds[MPX_APP_LIBRARY_COUNT] = {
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
  for (size_t s = 0u; s < MPX_APP_LIBRARY_COUNT; ++s) {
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
    for (size_t s = 0u; s < MPX_APP_LIBRARY_COUNT && !matched; ++s) {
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
  /* Real decoded H.264 picture used for MPX_DRAW_VIDEO_PLANE when present. */
  const HostAvDecoder *live_video;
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

  if (is_video && r->live_video != NULL &&
      r->live_video->video_frames_decoded > 0u) {
    const HostAvDecoder *v = r->live_video;
    size_t n = (size_t)v->width * v->height;
    uint32_t *px = (uint32_t *)malloc(n * sizeof(uint32_t));
    if (px == NULL) {
      return NULL;
    }
    memcpy(px, v->rgba, n * sizeof(uint32_t));
    grade_live_video(px, v->width, v->height);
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
      RgbF cf = sample_bilinear_f(tex, u, v);
      put_pixel_clipped_dither(r, x, y, cf.r, cf.g, cf.b, cov * 255.0, mark_ui);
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
                         MPX_CORNER_ALL, mark_ui);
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

typedef struct GateReport {
  uint32_t overscan_ui_violations;
  uint32_t interlace_flicker_pixels;
  double min_text_contrast;
  double min_focus_contrast;
  uint32_t contrast_failures;
  bool passed;
} GateReport;

/* Only flagged video, artwork and scrims may reach past the safe area. */
static uint32_t count_overscan_ui(const SimRaster *r, MpxRect safe) {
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

static GateReport run_tier4_480i_gate(const SimRaster *r, const char *label) {
  GateReport rep;
  memset(&rep, 0, sizeof(rep));
  rep.min_text_contrast = r->min_text_contrast;
  rep.min_focus_contrast = r->min_focus_contrast;
  rep.contrast_failures = r->contrast_failures;

  const MpxRect safe = {MPX_TIER4_ACTION_SAFE_X, MPX_TIER4_ACTION_SAFE_Y,
                        MPX_TIER4_ACTION_SAFE_W, MPX_TIER4_ACTION_SAFE_H};
  rep.overscan_ui_violations = count_overscan_ui(r, safe);

  /* 480i Interlace flicker detector across entire 640x480 frame */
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
    uint32_t overscan = count_overscan_ui(raster, list->layout.safe_rect);
    ok = overscan == 0u && raster->contrast_failures == 0u;
    printf("  [HD CHECK : %-12s] %s | cmds=%zu | overscan_ui_px=%u | "
           "min_text_CR=%.2f:1 | min_focus_CR=%.2f:1\n",
           label, ok ? "PASS" : "FAIL", list->cmd_count, overscan,
           raster->min_text_contrast, raster->min_focus_contrast);
  }

  if (png_path != NULL) {
    if (!write_rgba_png(png_path, raster->fb, raster->w, raster->h)) {
      return false;
    }
    printf("  [PNG WRITE] %s (%ux%u)\n", png_path, raster->w, raster->h);
  }
  return ok;
}

/* ============================================================================
 * Live Plex / @multiplex/emulate Server Client & HLS/MPEG-TS Verification
 * ============================================================================ */

typedef struct LiveServerSession {
  MpxSockNetContext net_ctx;
  MpxPcmRingAudio audio_ctx;
  MpxKeyValueStorage storage_ctx;
  MpxMediaPlayer player;
  MpxNetHal net_hal;
  MpxAudioHal audio_hal;
  MpxStorageHal storage_hal;
  MpxMediaHal media_hal;
  MpxPlexClient plex;
  MpxCatalogShelf shelves[MPX_APP_SHELF_COUNT];
  uint8_t active_shelf;
  uint64_t ts_packets_parsed;
  uint64_t ts_video_pes;
  uint64_t ts_audio_pes;
  uint64_t ts_video_bytes;
  uint64_t ts_audio_bytes;
  uint64_t segments_fetched;
  uint64_t bytes_downloaded;
  uint64_t pcm_frames_submitted;
  uint64_t pcm_frames_dropped;
  uint64_t video_frames_decoded;
  /* Decoded AAC handed to the player vs zero fill while the ring was empty. */
  uint64_t decoded_pcm_frames;
  uint64_t underrun_silence_frames;
  uint64_t rewind_video_frames;
  uint64_t playback_pos_ms;
  uint64_t playback_dur_ms;
  char played_rating_key[16];
  char played_title[MPX_APP_TITLE_MAX];
  const char *auth_path;
  bool tls_enabled;
  bool timeline_reported;
  bool initialized;
} LiveServerSession;

static MpxPlayerBuffer g_live_player_buf;
static uint8_t g_live_plex_io_buf[65536];
static HostAvDecoder g_live_av;
#ifdef MPX_ENABLE_TLS
static MpxMbedTlsContext g_live_tls;
static MpxTlsOps g_live_tls_ops;
#endif

/* Stops networking and TLS. The decoder outlives the session so its last
 * picture can be painted into the video plane; main() frees it. */
static void live_server_shutdown(LiveServerSession *ls) {
  if (ls == NULL || !ls->initialized) {
    return;
  }
  if (ls->media_hal.close != NULL && ls->player.state != MPX_PLAYER_IDLE) {
    (void)ls->media_hal.close(ls->media_hal.ctx);
  }
  if (ls->audio_hal.close != NULL && ls->audio_ctx.open) {
    (void)ls->audio_hal.close(ls->audio_hal.ctx);
  }
  mpx_sock_net_shutdown(&ls->net_ctx);
#ifdef MPX_ENABLE_TLS
  if (ls->tls_enabled) {
    mpx_tls_mbedtls_free(&g_live_tls);
    ls->tls_enabled = false;
  }
#endif
  ls->initialized = false;
}

static bool live_server_approve_emulate_pin(LiveServerSession *ls) {
  MpxUrlParts parts;
  if (mpx_url_parse(ls->plex.server_base_url, &parts) != MPX_OK) {
    fprintf(stderr, "ERROR: unable to parse live server URL for emulate approve\n");
    return false;
  }
  if (strcmp(parts.host, "127.0.0.1") != 0 &&
      strcmp(parts.host, "localhost") != 0) {
    fprintf(stderr,
            "ERROR: --auto-approve-emulate is restricted to localhost/127.0.0.1\n");
    return false;
  }
  char url[640];
  int n = snprintf(url, sizeof(url), "%s/emulate/pins/%" PRIu64 "/approve",
                   ls->plex.server_base_url, ls->plex.pin_id);
  if (n < 0 || (size_t)n >= sizeof(url)) {
    fprintf(stderr, "ERROR: emulate approve URL too long\n");
    return false;
  }
  MpxHttpResponse resp = {0};
  MpxStatus st = ls->net_hal.http_request(
      ls->net_hal.ctx, "POST", url, "Accept: application/json\r\n", NULL, 0u,
      g_live_plex_io_buf, sizeof(g_live_plex_io_buf), &resp);
  if (st != MPX_OK || resp.status_code < 200u || resp.status_code >= 300u) {
    fprintf(stderr,
            "ERROR: POST /emulate/pins/%" PRIu64 "/approve failed (st=%d status=%u)\n",
            ls->plex.pin_id, (int)st, (unsigned)resp.status_code);
    return false;
  }
  return true;
}

static void format_live_duration(uint32_t duration_ms, char *out, size_t cap) {
  uint32_t total_min = (duration_ms + 30000u) / 60000u;
  if (total_min >= 60u) {
    snprintf(out, cap, "%uh %02um", (unsigned)(total_min / 60u),
             (unsigned)(total_min % 60u));
  } else if (total_min > 0u) {
    snprintf(out, cap, "%um", (unsigned)total_min);
  } else {
    copy_str_bounded(out, cap, "Live");
  }
}

static void enrich_live_server_app(MpxApp *app, const LiveServerSession *ls,
                                   const char *local_dev) {
  static const char *const k_kind_labels[MPX_MEDIA_PHOTO + 1] = {
      "Movie", "Series", "Live TV", "Music", "Photo"};

  memcpy(app->shelves, ls->shelves, sizeof(app->shelves));
  memset(app->shelf_focus_col, 0, sizeof(app->shelf_focus_col));
  app->active_shelf = ls->active_shelf;
  app->detail_shelf = ls->active_shelf;
  app->detail_col = 0u;
  app->authenticated = true;
  app->screen = MPX_SCREEN_HOME;
  app->prev_screen = MPX_SCREEN_HOME;
  app->home_zone = MPX_HOME_FOCUS_SHELF;
  copy_str_bounded(app->pin_code, sizeof(app->pin_code),
                   ls->plex.pin_code[0] != '\0' ? ls->plex.pin_code : "LIVE");
  app->pin_expires_sec = 300u;

  for (size_t s = 0u; s < MPX_APP_SHELF_COUNT; ++s) {
    for (size_t i = 0u; i < app->shelves[s].item_count; ++i) {
      MpxCatalogItem *it = &app->shelves[s].items[i];
      if (it->texture_id == 0u) {
        it->texture_id = (uint32_t)((s + 1u) * 100u + i + 1u);
      }
      if (it->duration_ms == 0u) {
        it->duration_ms = default_duration_for_kind(it->kind);
      }
      if (it->subtitle[0] == '\0') {
        char dur_buf[24];
        format_live_duration(it->duration_ms, dur_buf, sizeof(dur_buf));
        snprintf(it->subtitle, sizeof(it->subtitle), "%s \xC2\xB7 %s",
                 k_kind_labels[it->kind], dur_buf);
      }
      if (it->metadata[0] == '\0') {
        char dur_buf[24];
        format_live_duration(it->duration_ms, dur_buf, sizeof(dur_buf));
        snprintf(it->metadata, sizeof(it->metadata),
                 "Live Server \xC2\xB7 %s \xC2\xB7 %s \xC2\xB7 HLS",
                 k_kind_labels[it->kind], dur_buf);
      }
    }
  }

  app->player_shelf = ls->active_shelf;
  app->player_col = 0u;
  if (app->shelves[ls->active_shelf].item_count > 0u) {
    const MpxCatalogItem *feat = &app->shelves[ls->active_shelf].items[0];
    app->player_kind = feat->kind;
    app->player_dur_ms = feat->duration_ms;
    app->player_pos_ms =
        ls->playback_pos_ms > 0u ? ls->playback_pos_ms : (feat->duration_ms / 4u);
  } else {
    app->player_kind = MPX_MEDIA_MOVIE;
    app->player_dur_ms = 120000u;
    app->player_pos_ms = ls->playback_pos_ms;
  }
  app->player_paused = false;

  app->room_code[0] = '\0';
  (void)mpx_sync_init(&app->sync, local_dev, 0u, false, app->player_pos_ms,
                      app->now_ms, mpx_drift_config_default());
  app->last_drift_ms = 0;
  app->sync_ok = true;

  memset(&app->seats, 0, sizeof(app->seats));
  app->seat_count = 0u;
  app->local_seat_index = 0u;
}

/* PIN auth against the auth endpoint. With --auto-approve-emulate the local
 * emulator approves the PIN. The approved token is persisted server-bound
 * (keyed by machineIdentifier) and reloaded to prove the round trip. */
static bool live_server_pin_auth(LiveServerSession *ls,
                                 bool auto_approve_emulate) {
  MpxStatus st = mpx_plex_pin_request(&ls->plex);
  if (st != MPX_OK) {
    fprintf(stderr, "ERROR: mpx_plex_pin_request failed (%d)\n", (int)st);
    return false;
  }
  printf("  [LIVE SERVER] PIN requested | pin_id=%" PRIu64 " | code=%s\n",
         ls->plex.pin_id, ls->plex.pin_code);

  if (auto_approve_emulate) {
    if (!live_server_approve_emulate_pin(ls)) {
      return false;
    }
    printf("  [LIVE SERVER] PIN %" PRIu64 " auto-approved via emulate\n",
           ls->plex.pin_id);
  }

  int max_polls = auto_approve_emulate ? 5 : 60;
  struct timespec wait_ts = auto_approve_emulate
                                ? (struct timespec){0, 50000000L}
                                : (struct timespec){1, 0L};
  st = MPX_ERR_INCOMPLETE;
  for (int attempt = 0; attempt < max_polls; ++attempt) {
    st = mpx_plex_pin_poll(&ls->plex);
    if (st != MPX_ERR_INCOMPLETE) {
      break;
    }
    nanosleep(&wait_ts, NULL);
  }
  if (st != MPX_OK) {
    fprintf(stderr,
            "ERROR: mpx_plex_pin_poll failed (%d); the PIN was not approved "
            "in time. Approve code %s and rerun.\n",
            (int)st, ls->plex.pin_code);
    return false;
  }
  st = mpx_plex_save_token(&ls->plex);
  if (st != MPX_OK) {
    fprintf(stderr, "ERROR: mpx_plex_save_token failed (%d)\n", (int)st);
    return false;
  }
  memset(ls->plex.token, 0, sizeof(ls->plex.token));
  st = mpx_plex_load_token(&ls->plex);
  if (st != MPX_OK) {
    fprintf(stderr, "ERROR: mpx_plex_load_token after PIN failed (%d)\n",
            (int)st);
    return false;
  }
  printf("  [LIVE SERVER] auth=pin (server-bound token persisted & reloaded, "
         "redacted)\n");
  return true;
}

static bool live_server_fail(LiveServerSession *ls) {
  live_server_shutdown(ls);
  return false;
}

static bool live_server_run(LiveServerSession *ls, MpxApp *app,
                            const char *server_url, const char *token,
                            bool auto_approve_emulate) {
  memset(ls, 0, sizeof(*ls));

  MpxStatus st = mpx_sock_net_init(&ls->net_ctx, 5000u, &ls->net_hal);
  if (st != MPX_OK) {
    fprintf(stderr, "ERROR: mpx_sock_net_init failed (%d)\n", (int)st);
    return false;
  }
  ls->initialized = true;

#ifdef MPX_ENABLE_TLS
  st = mpx_tls_mbedtls_init(&g_live_tls, NULL, 0u, &g_live_tls_ops);
  if (st == MPX_OK) {
    ls->net_ctx.tls_ops = &g_live_tls_ops;
    ls->tls_enabled = true;
  } else {
    fprintf(stderr,
            "WARN: Mbed TLS init failed (%d), likely no system CA bundle. "
            "http:// and ws:// still work; https:// and wss:// will fail.\n",
            (int)st);
  }
#endif
  printf("  [LIVE SERVER] tls=%s\n",
         ls->tls_enabled ? "mbedtls (https/wss enabled)" : "disabled");

  st = mpx_pcm_ring_init(&ls->audio_ctx, &ls->audio_hal);
  if (st != MPX_OK) {
    fprintf(stderr, "ERROR: mpx_pcm_ring_init failed (%d)\n", (int)st);
    return live_server_fail(ls);
  }
  st = mpx_kv_storage_init_ram(&ls->storage_ctx, &ls->storage_hal);
  if (st != MPX_OK) {
    fprintf(stderr, "ERROR: mpx_kv_storage_init_ram failed (%d)\n", (int)st);
    return live_server_fail(ls);
  }
  st = mpx_player_init(&ls->player, ls->net_hal, &ls->audio_hal,
                       g_live_player_buf.net_buf,
                       sizeof(g_live_player_buf.net_buf), &ls->media_hal);
  if (st != MPX_OK) {
    fprintf(stderr, "ERROR: mpx_player_init failed (%d)\n", (int)st);
    return live_server_fail(ls);
  }
  st = host_av_decoder_init(&g_live_av);
  if (st == MPX_OK) {
    st = host_av_decoder_attach(&g_live_av, &ls->player);
  }
  if (st != MPX_OK) {
    fprintf(stderr,
            "ERROR: libavcodec H.264/AAC decoder setup failed (%d). Check the "
            "FFmpeg build includes the h264 and aac decoders.\n",
            (int)st);
    return live_server_fail(ls);
  }
  st = mpx_plex_init(&ls->plex, ls->net_hal, ls->storage_hal, server_url,
                     "mpx-host-sim", g_live_plex_io_buf,
                     sizeof(g_live_plex_io_buf));
  if (st != MPX_OK) {
    fprintf(stderr, "ERROR: mpx_plex_init(%s) failed (%d)\n", server_url,
            (int)st);
    return live_server_fail(ls);
  }

  /* 1. GET /identity first, without any token, to bind credentials to the
   *    server's machineIdentifier. */
  st = mpx_plex_check_identity(&ls->plex);
  if (st != MPX_OK) {
    fprintf(stderr,
            "ERROR: GET %s/identity failed (%d). Is the server reachable?\n",
            server_url, (int)st);
    return live_server_fail(ls);
  }
  printf("  [LIVE SERVER] identity OK (no token sent) | machine_id=%s | "
         "version=%s\n",
         ls->plex.machine_id, ls->plex.server_version);

  /* 2. Server-bound credentials: --token seeds the store, otherwise load. */
  if (token != NULL && token[0] != '\0') {
    if (strlen(token) >= sizeof(ls->plex.token)) {
      fprintf(stderr, "ERROR: --token exceeds maximum length\n");
      return live_server_fail(ls);
    }
    copy_str_bounded(ls->plex.token, sizeof(ls->plex.token), token);
    st = mpx_plex_save_token(&ls->plex);
    if (st != MPX_OK) {
      fprintf(stderr, "ERROR: supplied --token rejected (%d)\n", (int)st);
      return live_server_fail(ls);
    }
    memset(ls->plex.token, 0, sizeof(ls->plex.token));
  }
  st = mpx_plex_load_token(&ls->plex);
  printf("  [LIVE SERVER] credentials_load=%d (%s)\n", (int)st,
         st == MPX_OK ? "server-bound token found" : "no stored token");

  /* 3. Catalog. A 401 clears the stored token and falls back to PIN auth. */
  bool have_token = st == MPX_OK;
  ls->auth_path = "token";
  if (have_token) {
    st = mpx_plex_fetch_catalog(&ls->plex, app);
    if (st == MPX_ERR_UNAUTHORIZED) {
      printf("  [LIVE SERVER] catalog=401 -> stored token cleared, "
             "recovering via PIN\n");
      have_token = false;
      ls->auth_path = "401->pin";
    }
  } else {
    ls->auth_path = "pin";
  }
  if (!have_token) {
    if (!live_server_pin_auth(ls, auto_approve_emulate)) {
      return live_server_fail(ls);
    }
    st = mpx_plex_fetch_catalog(&ls->plex, app);
  }
  if (st != MPX_OK) {
    fprintf(stderr, "ERROR: mpx_plex_fetch_catalog failed (%d)\n", (int)st);
    return live_server_fail(ls);
  }
  printf("  [LIVE SERVER] auth=%s catalog OK\n", ls->auth_path);
  memcpy(ls->shelves, app->shelves, sizeof(ls->shelves));
  ls->active_shelf = app->active_shelf;

  size_t total_items = 0u, by_kind[MPX_MEDIA_PHOTO + 1] = {0};
  const MpxCatalogItem *play_item = mpx_app_focused_item(app);
  for (size_t s = 0u; s < MPX_APP_SHELF_COUNT; ++s) {
    const MpxCatalogShelf *shelf = &app->shelves[s];
    if (shelf->kind == MPX_MEDIA_MOVIE && shelf->item_count &&
        !by_kind[MPX_MEDIA_MOVIE])
      play_item = &shelf->items[0];
    by_kind[shelf->kind] += shelf->item_count;
    total_items += shelf->item_count;
  }

  /* 4. Open live HLS, decode real H.264 + AAC across >= 2 segments. */
  if (play_item == NULL || play_item->rating_key[0] == '\0') {
    fprintf(stderr, "ERROR: no playable catalog item found for HLS playback\n");
    return live_server_fail(ls);
  }

  copy_str_bounded(ls->played_rating_key, sizeof(ls->played_rating_key),
                   play_item->rating_key);
  copy_str_bounded(ls->played_title, sizeof(ls->played_title), play_item->title);
  ls->playback_dur_ms = play_item->duration_ms > 0u
                            ? (uint64_t)play_item->duration_ms
                            : (uint64_t)default_duration_for_kind(play_item->kind);

  st = mpx_plex_start_playback(&ls->plex, &ls->media_hal, play_item->rating_key,
                               play_item->kind, 0u);
  if (st != MPX_OK || g_live_av.error != MPX_OK) {
    fprintf(stderr,
            "ERROR: mpx_plex_start_playback(key=%s) failed (%d) decoder=%d "
            "%s\n",
            play_item->rating_key, (int)st, (int)g_live_av.error,
            g_live_av.error_detail);
    return live_server_fail(ls);
  }

  int16_t drain_pcm[2400 * 2];
  for (int pass = 0; pass < 2; ++pass) {
    /* Pass 1 rewinds to 1 s, so the decoders must flush (on_seek) and keep
     * producing pictures from the re-fetched segment. */
    uint64_t until_ms = pass == 0 ? 4500u : 3000u;
    if (pass == 1) {
      uint64_t resets = g_live_av.seek_resets;
      ls->rewind_video_frames = g_live_av.video_frames_decoded;
      st = ls->media_hal.seek_ms(ls->media_hal.ctx, 1000u);
      if (st != MPX_OK || g_live_av.seek_resets != resets + 1u ||
          g_live_av.error != MPX_OK) {
        fprintf(stderr,
                "ERROR: rewind seek to 1000 ms failed (%d) resets=%" PRIu64
                " decoder=%d %s\n",
                (int)st, g_live_av.seek_resets - resets, (int)g_live_av.error,
                g_live_av.error_detail);
        return live_server_fail(ls);
      }
    }
    for (int step = 0; step < 200 && ls->player.state == MPX_PLAYER_PLAYING &&
                       ls->player.position_ms < until_ms;
         ++step) {
      st = mpx_player_step(&ls->player, 50u);
      if (st != MPX_OK || g_live_av.error != MPX_OK) {
        fprintf(stderr,
                "ERROR: mpx_player_step failed at pass %d step %d (%d) "
                "decoder=%d %s\n",
                pass, step, (int)st, (int)g_live_av.error,
                g_live_av.error_detail);
        return live_server_fail(ls);
      }
      (void)mpx_pcm_ring_pop(&ls->audio_ctx, drain_pcm, 2400u);
    }
  }
  ls->rewind_video_frames =
      g_live_av.video_frames_decoded - ls->rewind_video_frames;

  uint64_t pos_ms = 0u;
  st = ls->media_hal.get_position_ms(ls->media_hal.ctx, &pos_ms);
  if (st != MPX_OK) {
    fprintf(stderr, "ERROR: get_position_ms failed (%d)\n", (int)st);
    return live_server_fail(ls);
  }

  ls->ts_packets_parsed = ls->player.ts.packets_parsed;
  ls->ts_video_pes = ls->player.ts.video_pes_count;
  ls->ts_audio_pes = ls->player.ts.audio_pes_count;
  ls->ts_video_bytes = ls->player.ts.video_bytes;
  ls->ts_audio_bytes = ls->player.ts.audio_bytes;
  ls->segments_fetched = ls->player.segments_fetched;
  ls->bytes_downloaded = ls->player.bytes_downloaded;
  ls->pcm_frames_submitted = ls->audio_ctx.frames_submitted;
  ls->pcm_frames_dropped = ls->audio_ctx.frames_dropped;
  ls->video_frames_decoded = ls->player.video_frames_decoded;
  ls->decoded_pcm_frames = g_live_av.decoded_pcm_frames;
  ls->underrun_silence_frames = g_live_av.underrun_silence_frames;
  ls->playback_pos_ms = pos_ms;

  if (ls->segments_fetched < 2u || ls->video_frames_decoded == 0u ||
      ls->rewind_video_frames == 0u || ls->decoded_pcm_frames == 0u ||
      g_live_av.nonzero_pcm_samples == 0u) {
    fprintf(stderr,
            "ERROR: live decode verification failed (segments=%" PRIu64
            " video_frames=%" PRIu64 " rewind_video_frames=%" PRIu64
            " decoded_pcm_frames=%" PRIu64 " underrun_silence_frames=%" PRIu64
            " nonzero_pcm=%" PRIu64 " corrupt_packets=%" PRIu64 ")\n",
            ls->segments_fetched, ls->video_frames_decoded,
            ls->rewind_video_frames, ls->decoded_pcm_frames,
            ls->underrun_silence_frames, g_live_av.nonzero_pcm_samples,
            g_live_av.corrupt_packets);
    return live_server_fail(ls);
  }

  /* 5. Timeline playing -> stopped, then close (sends transcode stop). */
  st = mpx_plex_report_timeline(&ls->plex, play_item->rating_key, "playing",
                                pos_ms, ls->playback_dur_ms);
  if (st == MPX_OK) {
    st = mpx_plex_report_timeline(&ls->plex, play_item->rating_key, "stopped",
                                  pos_ms, ls->playback_dur_ms);
  }
  if (st != MPX_OK) {
    fprintf(stderr, "ERROR: mpx_plex_report_timeline failed (%d)\n", (int)st);
    return live_server_fail(ls);
  }
  ls->timeline_reported = true;

  st = ls->media_hal.close(ls->media_hal.ctx);
  if (st != MPX_OK) {
    fprintf(stderr, "ERROR: media close failed (%d)\n", (int)st);
    return live_server_fail(ls);
  }
  live_server_shutdown(ls);

  printf("  [LIVE SERVER SUMMARY] url=%s | machine_id=%s | version=%s\n",
         ls->plex.server_base_url, ls->plex.machine_id,
         ls->plex.server_version);
  printf("  [LIVE CATALOG] total=%zu | movies=%zu | shows=%zu | livetv=%zu | "
         "music=%zu | photos=%zu\n",
         total_items, by_kind[MPX_MEDIA_MOVIE], by_kind[MPX_MEDIA_TV],
         by_kind[MPX_MEDIA_LIVE_TV], by_kind[MPX_MEDIA_MUSIC],
         by_kind[MPX_MEDIA_PHOTO]);
  printf("  [LIVE PLAYBACK] rating_key=%s | title=\"%s\" | segments=%" PRIu64
         " | bytes=%" PRIu64 " | ts_packets=%" PRIu64 " | video_pes=%" PRIu64
         " | audio_pes=%" PRIu64 " | pcm_frames=%" PRIu64
         " (dropped=%" PRIu64 ") | pos_ms=%" PRIu64 "/%" PRIu64
         " | timeline=playing,stopped | media=closed\n",
         ls->played_rating_key, ls->played_title, ls->segments_fetched,
         ls->bytes_downloaded, ls->ts_packets_parsed, ls->ts_video_pes,
         ls->ts_audio_pes, ls->pcm_frames_submitted, ls->pcm_frames_dropped,
         ls->playback_pos_ms, ls->playback_dur_ms);
  printf("  [LIVE DECODE] video_frames=%" PRIu64 " | video_size=%ux%u | "
         "last_video_pts_ms=%" PRIu64 " | distinct_rgb=%u"
         " | decoded_pcm_frames=%" PRIu64 " | underrun_silence_frames=%" PRIu64
         " | aac_frames=%" PRIu64 " | aac_rate=%u | nonzero_pcm=%" PRIu64
         " | seek_resets=%" PRIu64 " | rewind_video_frames=%" PRIu64
         " | corrupt_packets=%" PRIu64 " | segments=%" PRIu64
         " | ts_packets=%" PRIu64 "\n",
         ls->video_frames_decoded, (unsigned)g_live_av.width,
         (unsigned)g_live_av.height, g_live_av.last_video_pts_ms,
         (unsigned)host_av_decoder_distinct_rgb(&g_live_av),
         ls->decoded_pcm_frames, ls->underrun_silence_frames,
         g_live_av.audio_packets_decoded, (unsigned)g_live_av.audio_rate_hz,
         g_live_av.nonzero_pcm_samples, g_live_av.seek_resets,
         ls->rewind_video_frames, g_live_av.corrupt_packets,
         ls->segments_fetched, ls->ts_packets_parsed);
  return true;
}

static void print_usage(const char *prog) {
  fprintf(stderr,
          "Usage: %s [out_dir | --out-dir <dir>] [--live-bundle <bundle_dir>] "
          "[--live-server <url> [--token <token>] [--auto-approve-emulate]]\n"
          "  out_dir defaults to ./out and is created if missing.\n",
          prog);
}

/* mkdir -p for the PNG output directory, relative to the working directory. */
static bool ensure_out_dir(const char *path) {
  char buf[400];
  size_t n = strlen(path);
  if (n == 0u || n >= sizeof(buf)) {
    fprintf(stderr, "ERROR: output directory path must be 1..%zu bytes\n",
            sizeof(buf) - 1u);
    return false;
  }
  memcpy(buf, path, n + 1u);
  for (char *p = buf + 1;; ++p) {
    if (*p != '/' && *p != '\0') {
      continue;
    }
    char saved = *p;
    *p = '\0';
    if (mkdir(buf, 0755) != 0 && errno != EEXIST) {
      fprintf(stderr, "ERROR: cannot create output directory %s: %s\n", buf,
              strerror(errno));
      return false;
    }
    *p = saved;
    if (saved == '\0') {
      return true;
    }
  }
}

/* Turns the demo catalog's first movie into a live, partially watched one that
 * is also in Continue Watching. */
static void seed_partially_watched(MpxApp *app) {
  MpxCatalogShelf *library = &app->shelves[0];
  MpxCatalogShelf *hub = &app->shelves[MPX_APP_CONTINUE_SHELF];
  app->is_demo_mode = false;
  strcpy(library->section_key, "1");
  strcpy(library->items[0].rating_key, "101");
  library->items[0].view_offset_ms = library->items[0].duration_ms / 5u;
  *hub = *library;
  strcpy(hub->heading, "Continue Watching");
  hub->section_key[0] = '\0';
  hub->pinned = false;
}

/* All MPX_APP_DETAIL_OPTIONS at once, with Mark Unwatched focused. */
static void open_longest_detail(MpxApp *app) {
  app->active_shelf = 0u;
  app->detail_shelf = 0u;
  app->detail_col = 0u;
  app->detail_option_idx = 4u;
  (void)mpx_app_set_screen(app, MPX_SCREEN_DETAIL);
}

int main(int argc, char **argv) {
  const char *out_dir = "out";
  const char *live_bundle_dir = NULL;
  const char *live_server_url = NULL;
  const char *live_token = NULL;
  bool auto_approve_emulate = false;
  bool out_dir_set = false;

  for (int i = 1; i < argc; ++i) {
    if (strcmp(argv[i], "--live-bundle") == 0) {
      if (i + 1 >= argc) {
        fprintf(stderr, "ERROR: --live-bundle requires a directory path\n");
        return 1;
      }
      live_bundle_dir = argv[++i];
    } else if (strcmp(argv[i], "--live-server") == 0) {
      if (i + 1 >= argc) {
        fprintf(stderr, "ERROR: --live-server requires a server URL\n");
        return 1;
      }
      live_server_url = argv[++i];
    } else if (strcmp(argv[i], "--token") == 0) {
      if (i + 1 >= argc) {
        fprintf(stderr, "ERROR: --token requires a value\n");
        return 1;
      }
      live_token = argv[++i];
    } else if (strcmp(argv[i], "--auto-approve-emulate") == 0) {
      auto_approve_emulate = true;
    } else if (strcmp(argv[i], "--out-dir") == 0) {
      if (i + 1 >= argc || out_dir_set) {
        fprintf(stderr, "ERROR: --out-dir requires one directory path\n");
        return 1;
      }
      out_dir = argv[++i];
      out_dir_set = true;
    } else if (argv[i][0] == '-') {
      print_usage(argv[0]);
      return 1;
    } else if (!out_dir_set) {
      out_dir = argv[i];
      out_dir_set = true;
    } else {
      print_usage(argv[0]);
      return 1;
    }
  }

  if (live_bundle_dir != NULL && live_server_url != NULL) {
    fprintf(stderr,
            "ERROR: --live-bundle and --live-server are mutually exclusive\n");
    return 1;
  }
  if ((live_token != NULL || auto_approve_emulate) && live_server_url == NULL) {
    fprintf(stderr,
            "ERROR: --token and --auto-approve-emulate require --live-server\n");
    return 1;
  }

  if (!ensure_out_dir(out_dir)) {
    return 1;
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
  static LiveServerSession live_session;
  bool use_live_server = false;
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
  if (live_server_url != NULL) {
    if (!live_server_run(&live_session, &app, live_server_url, live_token,
                         auto_approve_emulate)) {
      sim_free(&r_t4);
      host_av_decoder_free(&g_live_av);
      return 1;
    }
    use_live_server = true;
    r_t4.live_video = &g_live_av;
    enrich_live_server_app(&app, &live_session, cfg_t4.local_device_id);
  } else if (active_bundle != NULL) {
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
  app.room_zone = MPX_ROOM_FOCUS_SYNC_PLAY;
  snprintf(path_buf, sizeof(path_buf), "%s/tier4-room.png", out_dir);
  if (!render_scene(&app, &list, &r_t4, path_buf, true, "tier4-room")) {
    all_ok = false;
  }

  if (app.is_demo_mode) {
    app.seats[2].ready = false;
    app.sync.paused = true;
    app.room_zone = MPX_ROOM_FOCUS_LEAVE;
    if (!render_scene(&app, &list, &r_t4, NULL, true, "tier4-wait")) {
      all_ok = false;
    }
    app.room_zone = MPX_ROOM_FOCUS_SYNC_PLAY;
    app.sync.paused = false;
    app.seats[2].ready = true;
  }

  /* Verify remaining Tier 4 screens through the 480i gate */
  (void)mpx_app_set_screen(&app, MPX_SCREEN_PIN_AUTH);
  snprintf(path_buf, sizeof(path_buf), "%s/tier4-pin.png", out_dir);
  if (!render_scene(&app, &list, &r_t4, path_buf, true, "tier4-pin")) {
    all_ok = false;
  }
  (void)mpx_app_set_screen(&app, MPX_SCREEN_DETAIL);
  if (!render_scene(&app, &list, &r_t4, NULL, true, "tier4-detail")) {
    all_ok = false;
  }
  (void)mpx_app_set_screen(&app, MPX_SCREEN_PLAYER);
  snprintf(path_buf, sizeof(path_buf), "%s/tier4-player.png", out_dir);
  if (!render_scene(&app, &list, &r_t4, path_buf, true, "tier4-player")) {
    all_ok = false;
  }
  if (app.is_demo_mode) {
    app.marker_count = 1;
    app.markers[0] = (MpxMarker){MPX_MARKER_INTRO, 0, 1500000};
    snprintf(path_buf, sizeof(path_buf), "%s/tier4-intro.png", out_dir);
    if (!render_scene(&app, &list, &r_t4, path_buf, true, "tier4-intro"))
      all_ok = false;
    app.markers[0].type = MPX_MARKER_CREDITS;
    if (!render_scene(&app, &list, &r_t4, NULL, true, "tier4-credits"))
      all_ok = false;

    /* Exercise a full six-tab Home and the longest live Detail menu. */
    seed_partially_watched(&app);
    app.active_shelf = MPX_APP_CONTINUE_SHELF;
    (void)mpx_app_set_screen(&app, MPX_SCREEN_HOME);
    snprintf(path_buf, sizeof(path_buf), "%s/tier4-continue.png", out_dir);
    if (!render_scene(&app, &list, &r_t4, path_buf, true, "tier4-continue"))
      all_ok = false;
    open_longest_detail(&app);
    snprintf(path_buf, sizeof(path_buf), "%s/tier4-detail.png", out_dir);
    if (!render_scene(&app, &list, &r_t4, path_buf, true, "tier4-history"))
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
  if (use_live_server) {
    r_t3.live_video = &g_live_av;
    enrich_live_server_app(&app, &live_session, cfg_t3.local_device_id);
  } else if (active_bundle != NULL) {
    apply_live_bundle_to_app(&app, active_bundle, cfg_t3.local_device_id);
  } else {
    (void)mpx_app_seed_demo(&app);
  }
  if (!render_scene(&app, &list, &r_t3, NULL, false, "tier3-home")) {
    all_ok = false;
  }
  (void)mpx_app_set_screen(&app, MPX_SCREEN_ROOM);
  if (!render_scene(&app, &list, &r_t3, NULL, false, "tier3-room")) {
    all_ok = false;
  }
  if (app.is_demo_mode) {
    seed_partially_watched(&app);
    open_longest_detail(&app);
    if (!render_scene(&app, &list, &r_t3, NULL, false, "tier3-detail"))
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
  if (use_live_server) {
    r_t2.live_video = &g_live_av;
    enrich_live_server_app(&app, &live_session, cfg_t2.local_device_id);
  } else if (active_bundle != NULL) {
    apply_live_bundle_to_app(&app, active_bundle, cfg_t2.local_device_id);
  } else {
    (void)mpx_app_seed_demo(&app);
  }
  snprintf(path_buf, sizeof(path_buf), "%s/tier2-home.png", out_dir);
  if (!render_scene(&app, &list, &r_t2, path_buf, false, "tier2-home")) {
    all_ok = false;
  }
  (void)mpx_app_set_screen(&app, MPX_SCREEN_ROOM);
  snprintf(path_buf, sizeof(path_buf), "%s/tier2-room.png", out_dir);
  if (!render_scene(&app, &list, &r_t2, path_buf, false, "tier2-room")) {
    all_ok = false;
  }
  (void)mpx_app_set_screen(&app, MPX_SCREEN_PIN_AUTH);
  snprintf(path_buf, sizeof(path_buf), "%s/tier2-pin.png", out_dir);
  if (!render_scene(&app, &list, &r_t2, path_buf, false, "tier2-pin")) {
    all_ok = false;
  }
  (void)mpx_app_set_screen(&app, MPX_SCREEN_PLAYER);
  snprintf(path_buf, sizeof(path_buf), "%s/tier2-player.png", out_dir);
  if (!render_scene(&app, &list, &r_t2, path_buf, false, "tier2-player")) {
    all_ok = false;
  }
  if (app.is_demo_mode) {
    seed_partially_watched(&app);
    open_longest_detail(&app);
    snprintf(path_buf, sizeof(path_buf), "%s/tier2-detail.png", out_dir);
    if (!render_scene(&app, &list, &r_t2, path_buf, false, "tier2-detail"))
      all_ok = false;
  }
  sim_free(&r_t2);
  host_av_decoder_free(&g_live_av);

  if (!all_ok) {
    fprintf(stderr, "\nHOST-SIM GATE FAILED!\n");
    return 1;
  }
  printf("\nALL HOST-SIM RENDERS & 480i DEGRADATION GATES PASSED.\n");
  return 0;
}
