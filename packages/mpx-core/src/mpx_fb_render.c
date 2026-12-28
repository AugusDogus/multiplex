#include "mpx_fb_render.h"
#include "mpx_console_io.h"
#include "mpx_fb_prims.h"
#include "mpx_font_atlas.h"

#include <string.h>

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

static const MpxFbTexSlot *find_texture(const MpxFbRenderer *r,
                                        uint32_t tex_id) {
  for (size_t i = 0u; i < MPX_FB_MAX_TEXTURES; ++i) {
    if (r->textures[i].in_use && r->textures[i].texture_id == tex_id) {
      return &r->textures[i];
    }
  }
  return NULL;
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

static void draw_ink(const MpxFbTarget *t, const InkEntry *ink, int32_t x,
                     int32_t y, FbRectI32 vis, MpxColor color) {
  const uint8_t *rows = &g_ink_ring[ink->at % INK_BYTES];
  x += ink->bearing_x;
  y += ink->bearing_y;
  const int32_t left = x > vis.x0 ? x : vis.x0;
  const int32_t right = x + ink->width < vis.x1 ? x + ink->width : vis.x1;
  if (left >= right) {
    return;
  }
  for (int32_t row = 0; row < ink->height; ++row) {
    if (y + row < vis.y0 || y + row >= vis.y1) {
      continue;
    }
    uint8_t alpha[UINT8_MAX];
    for (int32_t i = left; i < right; ++i) {
      alpha[i - left] =
          mpx_cjk_alpha(rows, ink->stride, (size_t)(i - x), (size_t)row);
    }
    mpx_fb_mask_row(t, left, y + row, right - left, color, alpha);
  }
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

  if ((cmd->color & 0xFFu) == 0u) {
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
      if (ink != NULL) {
        draw_ink(t, ink, gx0, gy0, vis, cmd->color);
        r->glyphs_rendered++;
      }
      release_ink();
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
          const int32_t left = gx0 > vis.x0 ? gx0 : vis.x0;
          const int32_t right =
              gx0 + g->width < vis.x1 ? gx0 + g->width : vis.x1;
          if (left < right) {
            mpx_fb_mask_row(t, left, py, right - left, cmd->color,
                            gpix + (size_t)gy * g->width + (left - gx0));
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
              mpx_fb_mask_row(t, px, py, 1, cmd->color, &ga);
            }
          }
        }
      }
      r->glyphs_rendered++;
    }
    pen_x_q8 += (int32_t)g->advance_px * (int32_t)scale_q8;
  }
}

static void draw_video_plane(MpxFbRenderer *r, const MpxFbTarget *t,
                             FbRectI32 rc, FbRectI32 clip,
                             const MpxDrawCmd *cmd, int32_t radius_px) {
  if (rc.x0 >= rc.x1 || rc.y0 >= rc.y1) {
    return;
  }
  MpxFbVideoFrame frame = {0};
  const MpxFbVideoHook *hook = &r->video_hook;
  const bool have =
      hook->pull_frame != NULL &&
      hook->pull_frame(hook->ctx, r->video_position_ms, &frame) == MPX_OK &&
      frame.y_or_rgba != NULL && frame.width > 0u && frame.height > 0u;
  mpx_fb_video(t, rc, clip, cmd, have ? &frame : NULL, radius_px);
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
  const size_t pixel_bytes = bytes;
  if (r->tex_pool_align != 0u)
    bytes += (r->tex_pool_align - bytes % r->tex_pool_align) % r->tex_pool_align;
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
    memcpy(dst, rgba_pixels, pixel_bytes);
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

  slot->version = ++r->texture_changes;
  slot->in_use = true;
  slot->texture_id = texture_id;
  slot->width = dst_w;
  slot->height = dst_h;
  slot->opaque = true;
  for (size_t i = 3u; i < pixel_bytes && slot->opaque; i += 4u) {
    slot->opaque = dst[i] == 255u;
  }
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
      return MPX_OK;
    }
  }
  return MPX_ERR_NOT_FOUND;
}

#ifndef MPX_FB_REFERENCE
/* Whether a command leaves nothing of what was drawn before it in area. */
static bool covers(const MpxFbRenderer *r, const MpxDrawCmd *cmd, FbRectI32 rc,
                   FbRectI32 area) {
  if (rc.x0 > area.x0 || rc.y0 > area.y0 || rc.x1 < area.x1 ||
      rc.y1 < area.y1) {
    return false;
  }
  switch ((MpxDrawCmdType)cmd->type) {
  case MPX_DRAW_FILL_RECT:
    return cmd->stroke_px == 0u && (cmd->color & 0xFFu) == 255u;
  case MPX_DRAW_ROUND_RECT_9SLICE:
    return cmd->stroke_px == 0u && (cmd->color & 0xFFu) == 255u &&
           cmd->data.round_rect.radius_px == 0u;
  case MPX_DRAW_GRADIENT_QUAD:
    return cmd->data.gradient_quad.radius_px == 0u &&
           (cmd->data.gradient_quad.color_tl & cmd->data.gradient_quad.color_tr &
            cmd->data.gradient_quad.color_bl & cmd->data.gradient_quad.color_br &
            0xFFu) == 255u;
  case MPX_DRAW_VIDEO_PLANE:
    return cmd->data.video_plane.radius_px == 0u &&
           (cmd->data.video_plane.letterbox_color & 0xFFu) == 255u;
  case MPX_DRAW_TEXTURE_QUAD: {
    const MpxFbTexSlot *slot =
        find_texture(r, cmd->data.texture_quad.texture_id);
    return slot != NULL && slot->opaque && slot->byte_len > 0u &&
           cmd->data.texture_quad.radius_px == 0u &&
           (cmd->color & 0xFFu) == 255u;
  }
  default:
    return false;
  }
}

/* The last command that hides all before it in area, where drawing can start.
 * 0 when there is none. */
static size_t last_cover(const MpxFbRenderer *r, const MpxFbTarget *t,
                         const MpxDrawList *list, FbRectI32 area, int32_t vw,
                         int32_t vh) {
  size_t last = 0u;
  int depth = 0;
  for (size_t i = 0u; i < list->cmd_count; ++i) {
    const MpxDrawCmd *cmd = &list->cmds[i];
    if (cmd->type == MPX_DRAW_CLIP_PUSH) {
      depth++;
    } else if (cmd->type == MPX_DRAW_CLIP_POP) {
      depth -= depth > 0;
    } else if (depth == 0 &&
               covers(r, cmd,
                      map_rect(cmd->rect, vw, vh, (int32_t)t->width,
                               (int32_t)t->height),
                      area)) {
      last = i;
    }
  }
  return last;
}
#endif

MpxStatus mpx_fb_render_drawlist(MpxFbRenderer *r, const MpxFbTarget *target,
                                 const MpxDrawList *list) {
  if (r == NULL || target == NULL || list == NULL || target->pixels == NULL ||
      target->width == 0u || target->height == 0u ||
      target->stride_px < target->width) {
    return MPX_ERR_INVALID_ARG;
  }
  const uint32_t band_y1 = r->band_y1 != 0u ? r->band_y1 : target->height;
  const uint32_t band_x1 = r->band_x1 != 0u ? r->band_x1 : target->width;
  if (band_y1 > target->height || r->band_y0 >= band_y1 ||
      band_x1 > target->width || r->band_x0 >= band_x1) {
    return MPX_ERR_INVALID_ARG;
  }

  int32_t vw = list->layout.viewport.w > 0 ? list->layout.viewport.w
                                           : (int32_t)target->width;
  int32_t vh = list->layout.viewport.h > 0 ? list->layout.viewport.h
                                           : (int32_t)target->height;

  FbRectI32 clip_stack[MPX_MAX_CLIP_DEPTH + 1];
  int clip_top = 0;
  clip_stack[0] = (FbRectI32){(int32_t)r->band_x0, (int32_t)r->band_y0,
                              (int32_t)band_x1, (int32_t)band_y1};
  size_t first = 0u;
#ifndef MPX_FB_REFERENCE
  first = last_cover(r, target, list, clip_stack[0], vw, vh);
#endif
  if (first == 0u) {
    mpx_fb_clear(target, clip_stack[0], mpx_multiplex_palette().bg_canvas);
  }

  for (size_t i = first; i < list->cmd_count; ++i) {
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
      mpx_fb_round_rect(target, rc, clip, cmd->color,
                        cmd->data.fill_rect.border_color, stroke, 0);
      break;
    case MPX_DRAW_ROUND_RECT_9SLICE: {
      int32_t rad = scale_coord(cmd->data.round_rect.radius_px, vh,
                                (int32_t)target->height);
      mpx_fb_round_rect(target, rc, clip, cmd->color,
                        cmd->data.round_rect.border_color, stroke, rad);
      break;
    }
    case MPX_DRAW_TEXTURE_QUAD: {
      int32_t rad = scale_coord(cmd->data.texture_quad.radius_px, vh,
                                (int32_t)target->height);
      const MpxFbTexSlot *slot =
          find_texture(r, cmd->data.texture_quad.texture_id);
      mpx_fb_texture(target, rc, clip, cmd, slot,
                     slot != NULL && r->tex_pool != NULL
                         ? r->tex_pool + slot->pool_offset
                         : NULL,
                     rad);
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
      mpx_fb_gradient(target, rc, clip, cmd, rad);
      break;
    }
    case MPX_DRAW_SHADOW_RECT: {
      int32_t rad = scale_coord(cmd->data.shadow_rect.radius_px, vh,
                                (int32_t)target->height);
      int32_t spread = scale_coord(cmd->data.shadow_rect.spread_px, vh,
                                   (int32_t)target->height);
      mpx_fb_shadow(target, rc, clip, cmd->color, rad, spread);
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
