/*
 * Multiplex Host Reference Presenter & Tier 4 480i Degradation Gate
 *
 * Strictly a host-side software verification oracle: console runtimes submit
 * MpxDrawList GPU quads directly to GX / GS / NV2A / RSX / Xenos / deko3d /
 * piglet / DX12 without CPU framebuffer rasterization.
 */
#include "font8x12.h"
#include "mpx_app.h"
#include "mpx_core.h"
#include "mpx_hal.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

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

  /* Build raw scanlines: filter byte (0) + RGB per pixel */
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
    dst[0] = 0u; /* filter None */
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

  /* Wrap raw scanlines in valid zlib stored deflate blocks */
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
 * WCAG 2.1 Color & Luminance Helpers
 * ============================================================================ */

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

/* ============================================================================
 * Host Reference Software Oracle (Implements MpxGfxHal)
 * ============================================================================ */

typedef struct SimRaster {
  uint32_t w;
  uint32_t h;
  bool even_scanlines;
  uint32_t *fb;
  MpxRect clip_stack[MPX_MAX_CLIP_DEPTH + 1];
  int clip_top;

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
  if (r->fb == NULL) {
    return false;
  }
  r->min_text_contrast = 21.0;
  r->min_focus_contrast = 21.0;
  return true;
}

static void sim_free(SimRaster *r) {
  free(r->fb);
  r->fb = NULL;
}

static void sim_clear(SimRaster *r, uint32_t color) {
  size_t total = (size_t)r->w * (size_t)r->h;
  for (size_t i = 0u; i < total; ++i) {
    r->fb[i] = color;
  }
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

static MpxRect current_clip(const SimRaster *r) {
  return r->clip_stack[r->clip_top];
}

static void put_pixel_clipped(SimRaster *r, int32_t x, int32_t y,
                              uint32_t color) {
  MpxRect c = current_clip(r);
  if (x < c.x || x >= c.x + c.w || y < c.y || y >= c.y + c.h || x < 0 ||
      y < 0 || (uint32_t)x >= r->w || (uint32_t)y >= r->h) {
    return;
  }
  size_t idx = (size_t)y * r->w + (size_t)x;
  r->fb[idx] = blend_rgba(r->fb[idx], color);
}

static void draw_rect_9slice(SimRaster *r, MpxRect rc, uint32_t fill,
                             uint32_t border, uint8_t stroke_px,
                             uint16_t radius) {
  int32_t rad = radius;
  if (rad > rc.w / 2) {
    rad = rc.w / 2;
  }
  if (rad > rc.h / 2) {
    rad = rc.h / 2;
  }
  if (r->even_scanlines) {
    rad &= ~1;
  }

  for (int32_t dy = 0; dy < rc.h; ++dy) {
    /* On Tier 4 (480i), pair scanlines (2k, 2k+1) identically to avoid 1px steps */
    int32_t eff_dy = r->even_scanlines ? (dy & ~1) : dy;
    int32_t y = (int32_t)rc.y + dy;
    int32_t corner_inset = 0;
    if (rad >= 2) {
      int32_t dist_y = 0;
      if (eff_dy < rad) {
        dist_y = rad - eff_dy - 1;
      } else if (eff_dy >= rc.h - rad) {
        int32_t bot_dy = r->even_scanlines ? (eff_dy + 1) : eff_dy;
        dist_y = bot_dy - (rc.h - rad);
      }
      if (dist_y > 0) {
        double inside = (double)(rad * rad - dist_y * dist_y);
        int32_t dx_ok = inside > 0.0 ? (int32_t)sqrt(inside) : 0;
        corner_inset = rad - dx_ok;
        if (corner_inset < 0) {
          corner_inset = 0;
        }
      }
    }

    int32_t x0 = (int32_t)rc.x + corner_inset;
    int32_t x1 = (int32_t)rc.x + rc.w - corner_inset;
    for (int32_t x = x0; x < x1; ++x) {
      bool is_border = false;
      if (stroke_px > 0u) {
        int32_t s = (int32_t)stroke_px;
        if (dy < s || dy >= rc.h - s || (x - x0) < s || (x1 - 1 - x) < s) {
          is_border = true;
        }
      }
      put_pixel_clipped(r, x, y, is_border ? border : fill);
    }
  }
}

/* Procedural crisp poster/backdrop/video artwork (strictly 2-row paired on Tier 4) */
static void draw_procedural_quad(SimRaster *r, MpxRect rc, uint32_t tex_id,
                                 bool is_video) {
  /* Derive media-family base color from tex_id band */
  uint32_t base_col = MPX_COLOR_SURFACE3_RGBA8;
  uint32_t accent_col = MPX_COLOR_ACCENT_RGBA8;
  uint32_t band = (tex_id % 1000u) / 100u;
  if (is_video) {
    base_col = MPX_COLOR_SURFACE2_RGBA8;
    accent_col = MPX_COLOR_SYNC_ACTIVE_RGBA8;
  } else if (band == 1u) {
    base_col = UINT32_C(0x282038FF);
    accent_col = MPX_COLOR_ACCENT_RGBA8;
  } else if (band == 2u) {
    base_col = UINT32_C(0x1E223BFF);
    accent_col = MPX_COLOR_HOST_RGBA8;
  } else if (band == 3u) {
    base_col = UINT32_C(0x361C24FF);
    accent_col = MPX_COLOR_LIVE_RGBA8;
  } else if (band == 4u) {
    base_col = UINT32_C(0x142E28FF);
    accent_col = MPX_COLOR_SYNC_ACTIVE_RGBA8;
  } else if (band == 5u) {
    base_col = UINT32_C(0x36241AFF);
    accent_col = MPX_COLOR_WARNING_RGBA8;
  }

  uint32_t br = (base_col >> 24) & 0xFFu;
  uint32_t bg = (base_col >> 16) & 0xFFu;
  uint32_t bb = (base_col >> 8) & 0xFFu;
  uint32_t ar = (accent_col >> 24) & 0xFFu;
  uint32_t ag = (accent_col >> 16) & 0xFFu;
  uint32_t ab = (accent_col >> 8) & 0xFFu;
  uint32_t seed = (tex_id * 37u) % 64u;

  for (int32_t dy = 0; dy < rc.h; ++dy) {
    int32_t eff_dy = r->even_scanlines ? (dy & ~1) : dy;
    int32_t y = (int32_t)rc.y + dy;
    int32_t t_v = rc.h > 0 ? (eff_dy * 128) / rc.h : 0;
    for (int32_t dx = 0; dx < rc.w; ++dx) {
      int32_t x = (int32_t)rc.x + dx;
      int32_t t_h = rc.w > 0 ? (dx * 128) / rc.w : 0;
      /* Smooth gradient + subtle geometric studio stripe */
      int32_t mix = (t_v * 3 + t_h + (int32_t)seed) / 8;
      if (mix > 96) {
        mix = 96;
      }
      bool stripe = ((dx + eff_dy) % (r->even_scanlines ? 24 : 40)) < 6;
      uint32_t w_a = (uint32_t)(stripe ? (mix / 2 + 20) : (mix / 3));
      uint32_t w_b = 255u - w_a;
      uint32_t cr = (br * w_b + ar * w_a) / 255u;
      uint32_t cg = (bg * w_b + ag * w_a) / 255u;
      uint32_t cb = (bb * w_b + ab * w_a) / 255u;
      uint32_t px = (cr << 24) | (cg << 16) | (cb << 8) | 0xFFu;
      put_pixel_clipped(r, x, y, px);
    }
  }
}

static void draw_glyph_run_cmd(SimRaster *r, const MpxDrawList *list,
                               const MpxDrawCmd *cmd) {
  const char *text = &list->text_arena[cmd->data.glyph_run.text_offset];
  size_t len = cmd->data.glyph_run.text_len;
  uint8_t font_px = cmd->data.glyph_run.font_size_px;

  int32_t scale_x = 1;
  int32_t scale_y = 1;
  bool compact_8row = false;

  if (r->even_scanlines) {
    /*
     * Tier 4 (480i): Every horizontal glyph stroke MUST be >= 2 scanlines tall
     * aligned to even scanline pairs (2k, 2k+1) -> zero 480i interlace flicker!
     */
    if (font_px >= 28u) {
      scale_x = 2;
      scale_y = 2;
      compact_8row = false; /* 16x24 display */
    } else {
      scale_x = 1;
      scale_y = 2;
      compact_8row = true; /* 8x16 crisp body/title (rows 2..9 doubled) */
    }
  } else {
    /* Tier 2 / Tier 3 HD progressive */
    if (font_px >= 56u) {
      scale_x = 4;
      scale_y = 4;
    } else if (font_px >= 34u) {
      scale_x = 3;
      scale_y = 3;
    } else {
      scale_x = 2;
      scale_y = 2;
    }
  }

  int32_t glyph_w = 8 * scale_x;
  int32_t glyph_h = (compact_8row ? 8 : 12) * scale_y;
  int32_t total_w = (int32_t)len * glyph_w;

  int32_t start_x = cmd->rect.x;
  if (cmd->data.glyph_run.align == (uint8_t)MPX_ALIGN_CENTER) {
    start_x = cmd->rect.x + (cmd->rect.w - total_w) / 2;
  } else if (cmd->data.glyph_run.align == (uint8_t)MPX_ALIGN_RIGHT) {
    start_x = cmd->rect.x + cmd->rect.w - total_w;
  }
  if (start_x < cmd->rect.x) {
    start_x = cmd->rect.x;
  }
  int32_t start_y = cmd->rect.y + (cmd->rect.h - glyph_h) / 2;
  if (start_y < cmd->rect.y) {
    start_y = cmd->rect.y;
  }
  if (r->even_scanlines) {
    start_y &= ~1;
  }

  /* Sample actual background under the glyph box BEFORE drawing for WCAG audit */
  int32_t sx = cmd->rect.x + cmd->rect.w / 2;
  int32_t sy = cmd->rect.y + cmd->rect.h / 2;
  if (sx >= 0 && sy >= 0 && (uint32_t)sx < r->w && (uint32_t)sy < r->h) {
    uint32_t bg = r->fb[(size_t)sy * r->w + (size_t)sx];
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

  /* Clip glyph rendering strictly to cmd->rect intersected with active clip */
  int32_t max_x = cmd->rect.x + cmd->rect.w;
  int32_t max_y = cmd->rect.y + cmd->rect.h;
  int32_t row_start = compact_8row ? 2 : 0;
  int32_t row_count = compact_8row ? 8 : 12;

  for (size_t ci = 0u; ci < len; ++ci) {
    int32_t gx = start_x + (int32_t)ci * glyph_w;
    if (gx + glyph_w > max_x) {
      break;
    }
    unsigned char ch = (unsigned char)text[ci];
    if (ch < 32u || ch > 126u) {
      ch = '?';
    }
    const uint8_t *rows = mpx_font_8x12[ch - 32u];
    for (int32_t ry = 0; ry < row_count; ++ry) {
      uint8_t bits = rows[row_start + ry];
      if (bits == 0u) {
        continue;
      }
      for (int32_t rx = 0; rx < 8; ++rx) {
        if ((bits & (0x80u >> rx)) == 0u) {
          continue;
        }
        for (int32_t sy_i = 0; sy_i < scale_y; ++sy_i) {
          int32_t py = start_y + ry * scale_y + sy_i;
          if (py >= max_y) {
            continue;
          }
          for (int32_t sx_i = 0; sx_i < scale_x; ++sx_i) {
            int32_t px = gx + rx * scale_x + sx_i;
            if (px < max_x) {
              put_pixel_clipped(r, px, py, cmd->color);
            }
          }
        }
      }
    }
  }
}

static MpxStatus sim_gfx_submit(void *ctx, const MpxDrawList *list) {
  SimRaster *r = (SimRaster *)ctx;
  sim_clear(r, MPX_COLOR_CANVAS_RGBA8);

  /* Audit & rasterize in ascending layer order (0..31) */
  for (uint8_t layer = 0u; layer <= 31u; ++layer) {
    for (size_t i = 0u; i < list->cmd_count; ++i) {
      const MpxDrawCmd *c = &list->cmds[i];
      if (c->layer != layer) {
        continue;
      }
      switch ((MpxDrawCmdType)c->type) {
      case MPX_DRAW_FILL_RECT:
        draw_rect_9slice(r, c->rect, c->color, c->data.fill_rect.border_color,
                         c->stroke_px, 0u);
        break;
      case MPX_DRAW_ROUND_RECT_9SLICE:
        /* Focus outline contrast audit */
        if (c->data.round_rect.border_color == MPX_FOCUS_OUTLINE_RGBA8 &&
            c->stroke_px >= MPX_FOCUS_OUTLINE_WIDTH_PX) {
          double cr = contrast_ratio(c->data.round_rect.border_color, c->color);
          r->focus_checks++;
          if (cr < r->min_focus_contrast) {
            r->min_focus_contrast = cr;
          }
          if (cr < 4.5) {
            r->contrast_failures++;
            fprintf(stderr,
                    "CONTRAST FAIL (focus): border=0x%08X fill=0x%08X CR=%.2f:1\n",
                    c->data.round_rect.border_color, c->color, cr);
          }
        }
        draw_rect_9slice(r, c->rect, c->color, c->data.round_rect.border_color,
                         c->stroke_px, c->data.round_rect.radius_px);
        break;
      case MPX_DRAW_TEXTURE_QUAD:
        draw_procedural_quad(r, c->rect, c->data.texture_quad.texture_id, false);
        break;
      case MPX_DRAW_VIDEO_PLANE:
        draw_procedural_quad(r, c->rect, c->data.video_plane.plane_id, true);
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
 * Automated Tier 4 480i Degradation Gate
 * ============================================================================ */

typedef struct GateReport {
  uint32_t overscan_violations;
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

  /* 1. Title-safe rect audit: x in [24, 616), y in [18, 462) -> 592x444 */
  for (uint32_t y = 0u; y < r->h; ++y) {
    for (uint32_t x = 0u; x < r->w; ++x) {
      bool outside = (x < MPX_TIER4_SAFE_X ||
                      x >= MPX_TIER4_SAFE_X + MPX_TIER4_SAFE_W ||
                      y < MPX_TIER4_SAFE_Y ||
                      y >= MPX_TIER4_SAFE_Y + MPX_TIER4_SAFE_H);
      if (outside && r->fb[(size_t)y * r->w + x] != MPX_COLOR_CANVAS_RGBA8) {
        rep.overscan_violations++;
      }
    }
  }

  /* 2. 480i Interlace flicker detector: zero 1px isolated horizontal hairlines */
  for (uint32_t y = 1u; y + 1u < r->h; ++y) {
    for (uint32_t x = 0u; x < r->w; ++x) {
      double yc = perceptual_luma_255(r->fb[(size_t)y * r->w + x]);
      double yu = perceptual_luma_255(r->fb[(size_t)(y - 1u) * r->w + x]);
      double yd = perceptual_luma_255(r->fb[(size_t)(y + 1u) * r->w + x]);
      double du = yc - yu;
      double dd = yc - yd;
      if ((du >= 24.0 && dd >= 24.0) || (du <= -24.0 && dd <= -24.0)) {
        rep.interlace_flicker_pixels++;
      }
    }
  }

  rep.passed = (rep.overscan_violations == 0u) &&
               (rep.interlace_flicker_pixels == 0u) &&
               (rep.contrast_failures == 0u) &&
               (rep.min_text_contrast >= 4.5) &&
               (rep.min_focus_contrast >= 4.5);

  printf("  [480i GATE: %-12s] %s | overscan_px=%u | flicker_1px=%u | "
         "min_text_CR=%.2f:1 | min_focus_CR=%.2f:1\n",
         label, rep.passed ? "PASS" : "FAIL", rep.overscan_violations,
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
  const char *out_dir = argc > 1 ? argv[1] : "apps/consoles/host-sim/out";
  char path_buf[512];
  static MpxApp app;
  static MpxDrawList list;
  bool all_ok = true;

  printf("=== Multiplex Host Reference Presenter & Tier 4 480i Gate ===\n");

  /* 1. Tier 4 (640x480) - GameCube / Wii / PS2 / Original Xbox */
  SimRaster r_t4;
  if (!sim_init(&r_t4, MPX_TIER4_LOGICAL_W, MPX_TIER4_LOGICAL_H, true)) {
    return 1;
  }
  MpxAppConfig cfg_t4 = {"gamecube-host-sim", "gc-livingroom", MPX_TIER_4,
                         UINT64_C(24) * 1024u * 1024u};
  (void)mpx_app_init(&app, &cfg_t4, 1000u);
  (void)mpx_app_seed_demo(&app);

  /* Home screen (Tier 4 -> tier4-home.png) */
  snprintf(path_buf, sizeof(path_buf), "%s/tier4-home.png", out_dir);
  if (!render_scene(&app, &list, &r_t4, path_buf, true, "tier4-home")) {
    all_ok = false;
  }

  /* Watch Together Room screen (Tier 4 -> tier4-room.png) */
  (void)mpx_app_set_screen(&app, MPX_SCREEN_ROOM);
  app.room_zone = MPX_ROOM_FOCUS_REACTIONS;
  app.reaction_focus_idx = 1u; /* FIRE selected */
  snprintf(path_buf, sizeof(path_buf), "%s/tier4-room.png", out_dir);
  if (!render_scene(&app, &list, &r_t4, path_buf, true, "tier4-room")) {
    all_ok = false;
  }

  /* Verify remaining Tier 4 screens through the 480i gate (no extra PNG needed) */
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
  MpxAppConfig cfg_t3 = {"ps3-host-sim", "ps3-livingroom", MPX_TIER_3,
                         UINT64_C(256) * 1024u * 1024u};
  (void)mpx_app_init(&app, &cfg_t3, 2000u);
  (void)mpx_app_seed_demo(&app);
  if (!render_scene(&app, &list, &r_t3, NULL, false, "tier3-home")) {
    all_ok = false;
  }
  sim_free(&r_t3);

  /* 3. Tier 2 (1920x1080) - Switch Docked / PS4 / PS5 / Xbox One / One X */
  SimRaster r_t2;
  if (!sim_init(&r_t2, MPX_TIER2_LOGICAL_W, MPX_TIER2_LOGICAL_H, false)) {
    return 1;
  }
  MpxAppConfig cfg_t2 = {"ps5-host-sim", "ps5-theater", MPX_TIER_2,
                         UINT64_C(4096) * 1024u * 1024u};
  (void)mpx_app_init(&app, &cfg_t2, 3000u);
  (void)mpx_app_seed_demo(&app);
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
