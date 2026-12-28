#include "mpx_core.h"
#include "mpx_hal.h"
#define MPX_FONT_ATLAS_IMPLEMENTATION
#include "mpx_font_atlas.h"
#include "../../tokens/generated/mpx_tokens.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* ============================================================================
 * Multiplex Semantic Token Palette (Compiled DTCG Tokens via mpx_tokens.h)
 * ============================================================================ */

MpxMultiplexPalette mpx_multiplex_palette(void) {
  MpxMultiplexPalette p;
  uint32_t scrim_alpha = (uint32_t)((MPX_HERO_SCRIM_OPACITY_Q16 * 255u) >> 16);
  p.bg_canvas = MPX_COLOR_CANVAS_RGBA8;
  p.surface_card = MPX_COLOR_SURFACE2_RGBA8;
  p.surface_elevated = MPX_COLOR_SURFACE3_RGBA8;
  p.scrim_overlay =
      (MPX_COLOR_CANVAS_RGBA8 & UINT32_C(0xFFFFFF00)) | (scrim_alpha & 0xFFu);
  p.text_primary = MPX_COLOR_TEXT_PRIMARY_RGBA8;
  p.text_muted = MPX_COLOR_TEXT_SECONDARY_RGBA8;
  p.accent_focus = MPX_FOCUS_OUTLINE_RGBA8;
  p.accent_movie = MPX_COLOR_ACCENT_RGBA8;
  p.accent_tv = MPX_COLOR_HOST_RGBA8;
  p.accent_live_tv = MPX_COLOR_LIVE_RGBA8;
  p.accent_music = MPX_COLOR_SYNC_ACTIVE_RGBA8;
  p.accent_photo = MPX_COLOR_WARNING_RGBA8;
  p.border_subtle = MPX_COLOR_SURFACE4_RGBA8;
  return p;
}

const char *mpx_media_kind_label(MpxMediaKind kind) {
  switch (kind) {
  case MPX_MEDIA_MOVIE:
    return "movie";
  case MPX_MEDIA_TV:
    return "tv";
  case MPX_MEDIA_LIVE_TV:
    return "live_tv";
  case MPX_MEDIA_MUSIC:
    return "music";
  case MPX_MEDIA_PHOTO:
    return "photo";
  default:
    return "movie";
  }
}

/* ============================================================================
 * Fixed-Point Q16.16 Easing & Interpolation (256-entry DTCG mpx_ease_sample)
 * ============================================================================ */

mpx_q16_t mpx_ease_out_cubic_q16(mpx_q16_t t_q16) {
  if (t_q16 <= 0) {
    return 0;
  }
  if (t_q16 >= MPX_Q16_ONE) {
    return MPX_Q16_ONE;
  }
  uint16_t t16 =
      (uint16_t)(((uint32_t)t_q16 * (uint32_t)MPX_EASE_ONE) / (uint32_t)MPX_Q16_ONE);
  uint16_t eased = mpx_ease_sample(t16);
  return (mpx_q16_t)(((uint32_t)eased * (uint32_t)MPX_Q16_ONE + 32767u) /
                     (uint32_t)MPX_EASE_ONE);
}

int32_t mpx_lerp_i32_q16(int32_t a, int32_t b, mpx_q16_t t_q16) {
  int64_t diff = (int64_t)b - (int64_t)a;
  int64_t scaled = (diff * (int64_t)t_q16) >> 16;
  return (int32_t)((int64_t)a + scaled);
}

/* ============================================================================
 * Multiplex Tier 2 / Tier 3 / Tier 4 Safe-Area Layout Calculator
 * ============================================================================ */

static MpxRect mpx_rect_from_token(mpx_rect r) {
  MpxRect out;
  out.x = (int16_t)r.x;
  out.y = (int16_t)r.y;
  out.w = (int16_t)r.w;
  out.h = (int16_t)r.h;
  return out;
}

MpxLayoutMetrics mpx_layout_for_tier(MpxTier tier) {
  MpxLayoutMetrics m;
  memset(&m, 0, sizeof(m));
  m.tier = tier;

  const mpx_tier_caps *caps = &mpx_tier2_caps;
  bool even_scanlines = false;

  switch (tier) {
  case MPX_TIER_4:
    /* SD 480i/480p (GameCube, Wii, PS2, Original Xbox) - 5% CRT action-safe */
    caps = &mpx_tier4_caps;
    even_scanlines = true;
    break;

  case MPX_TIER_3:
    /* 720p HD (PS3, Xbox 360, Switch handheld) - 5% title-safe */
    caps = &mpx_tier3_caps;
    break;

  case MPX_TIER_2:
  case MPX_TIER_1:
  default:
    /* 1080p/4K60 logical canvas (PS4, PS5, Xbox One/X, Desktop) - 5% safe */
    caps = &mpx_tier2_caps;
    break;
  }

  m.viewport = mpx_rect_from_token(caps->logical);
  m.safe_rect = mpx_rect_from_token(caps->safe);
  if (tier == MPX_TIER_4) {
    m.safe_rect.x = (int16_t)MPX_TIER4_ACTION_SAFE_X;
    m.safe_rect.y = (int16_t)MPX_TIER4_ACTION_SAFE_Y;
    m.safe_rect.w = (int16_t)MPX_TIER4_ACTION_SAFE_W;
    m.safe_rect.h = (int16_t)MPX_TIER4_ACTION_SAFE_H;
  }
  m.poster_w = (int16_t)caps->poster_w;
  m.poster_h = (int16_t)caps->poster_h;
  m.poster_gap = (int16_t)caps->poster_gap;
  m.min_stroke_px = caps->min_stroke_px;
  m.even_scanlines = even_scanlines;

  return m;
}

MpxLayoutMetrics mpx_layout_wide(void) {
  MpxLayoutMetrics m = mpx_layout_for_tier(MPX_TIER_4);
  /* The same share of the picture is safe on each side. */
  m.safe_rect.x = (int16_t)(m.safe_rect.x * MPX_WIDE_W / m.viewport.w & ~1);
  m.safe_rect.w = (int16_t)(MPX_WIDE_W - 2 * m.safe_rect.x);
  m.viewport.w = MPX_WIDE_W;
  return m;
}

/* ============================================================================
 * Geometry Helpers (Safe-Area Clamping & Even Scanline Alignment)
 * ============================================================================ */

static int16_t snap_even_up(int16_t v) {
  return (int16_t)((v + 1) & ~1);
}

static int16_t snap_even_down(int16_t v) {
  return (int16_t)(v & ~1);
}

static bool clamp_rect_to_bounds(MpxRect in, MpxRect bounds,
                                 bool even_scanlines, MpxRect *out) {
  int32_t sx0 = bounds.x;
  int32_t sy0 = bounds.y;
  int32_t sx1 = sx0 + bounds.w;
  int32_t sy1 = sy0 + bounds.h;

  int32_t x0 = in.x;
  int32_t y0 = in.y;
  int32_t x1 = (int32_t)in.x + (int32_t)in.w;
  int32_t y1 = (int32_t)in.y + (int32_t)in.h;

  if (x0 < sx0) {
    x0 = sx0;
  }
  if (y0 < sy0) {
    y0 = sy0;
  }
  if (x1 > sx1) {
    x1 = sx1;
  }
  if (y1 > sy1) {
    y1 = sy1;
  }

  if (even_scanlines) {
    y0 = snap_even_up((int16_t)y0);
    y1 = snap_even_down((int16_t)y1);
  }

  if (x1 <= x0 || y1 <= y0) {
    return false;
  }

  out->x = (int16_t)x0;
  out->y = (int16_t)y0;
  out->w = (int16_t)(x1 - x0);
  out->h = (int16_t)(y1 - y0);
  return true;
}

static bool clamp_rect_to_safe(MpxRect in, const MpxLayoutMetrics *layout,
                               MpxRect *out) {
  return clamp_rect_to_bounds(in, layout->safe_rect, layout->even_scanlines,
                              out);
}

static uint8_t normalize_stroke(uint8_t requested,
                                const MpxLayoutMetrics *layout) {
  if (requested == 0u) {
    return 0u;
  }
  uint8_t s = requested < layout->min_stroke_px ? layout->min_stroke_px : requested;
  if (layout->even_scanlines && ((s & 1u) != 0u)) {
    s = (uint8_t)(s + 1u);
  }
  return s;
}

static MpxStatus push_cmd(MpxDrawList *list, const MpxDrawCmd *cmd) {
  if (list == NULL || cmd == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  if (list->cmd_count >= MPX_DRAWLIST_MAX_CMDS) {
    return MPX_ERR_CAPACITY;
  }
  list->cmds[list->cmd_count++] = *cmd;
  return MPX_OK;
}

/* ============================================================================
 * Hardware GPU Draw-List Primitives
 * ============================================================================ */

MpxStatus mpx_drawlist_reset(MpxDrawList *list, MpxTier tier) {
  if (list == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  list->layout = mpx_layout_for_tier(tier);
  list->cmd_count = 0;
  list->text_used = 0;
  list->clip_depth = 0;
  return MPX_OK;
}

MpxStatus mpx_draw_fill_rect(MpxDrawList *list, MpxRect rect, MpxColor fill,
                             MpxColor border, uint8_t stroke_px,
                             uint8_t layer) {
  if (list == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxRect clipped;
  if (!clamp_rect_to_safe(rect, &list->layout, &clipped)) {
    return MPX_OK;
  }
  MpxDrawCmd cmd;
  memset(&cmd, 0, sizeof(cmd));
  cmd.type = (uint8_t)MPX_DRAW_FILL_RECT;
  cmd.layer = layer;
  cmd.stroke_px = normalize_stroke(stroke_px, &list->layout);
  cmd.rect = clipped;
  cmd.color = fill;
  cmd.data.fill_rect.border_color = border;
  return push_cmd(list, &cmd);
}

MpxStatus mpx_draw_round_rect(MpxDrawList *list, MpxRect rect, MpxColor fill,
                              MpxColor border, uint8_t stroke_px,
                              uint16_t radius_px, uint16_t slice_px,
                              uint8_t layer) {
  if (list == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxRect clipped;
  if (!clamp_rect_to_safe(rect, &list->layout, &clipped)) {
    return MPX_OK;
  }
  MpxDrawCmd cmd;
  memset(&cmd, 0, sizeof(cmd));
  cmd.type = (uint8_t)MPX_DRAW_ROUND_RECT_9SLICE;
  cmd.layer = layer;
  cmd.stroke_px = normalize_stroke(stroke_px, &list->layout);
  cmd.rect = clipped;
  cmd.color = fill;
  cmd.data.round_rect.border_color = border;
  cmd.data.round_rect.radius_px = radius_px;
  cmd.data.round_rect.slice_px = slice_px;
  return push_cmd(list, &cmd);
}

static MpxStatus emit_texture_quad_internal(MpxDrawList *list, MpxRect rect,
                                            uint32_t texture_id, MpxColor tint,
                                            uint16_t radius_px, uint8_t flags,
                                            uint8_t layer) {
  if (list == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  const bool full_bleed = (flags & MPX_DRAW_FLAG_FULL_BLEED) != 0u;
  MpxRect bounds = full_bleed ? list->layout.viewport : list->layout.safe_rect;
  MpxRect clipped;
  if (!clamp_rect_to_bounds(rect, bounds, list->layout.even_scanlines,
                            &clipped)) {
    return MPX_OK;
  }

  /* Adjust UV edges proportionally if clipping occurred (e.g. 0.5 peek tile). */
  uint16_t u0 = 0u;
  uint16_t u1 = 4096u;
  uint16_t v0 = 0u;
  uint16_t v1 = 4096u;
  uint8_t corner_mask = (uint8_t)MPX_CORNER_ALL;
  if (rect.w > 0) {
    int32_t left_cut = (int32_t)clipped.x - (int32_t)rect.x;
    int32_t right_end = left_cut + (int32_t)clipped.w;
    u0 = (uint16_t)((left_cut * 4096) / rect.w);
    u1 = (uint16_t)((right_end * 4096) / rect.w);
    if (left_cut > 0) {
      corner_mask &= (uint8_t)~(MPX_CORNER_TL | MPX_CORNER_BL);
    }
    if (right_end < rect.w) {
      corner_mask &= (uint8_t)~(MPX_CORNER_TR | MPX_CORNER_BR);
    }
  }
  if (rect.h > 0) {
    int32_t top_cut = (int32_t)clipped.y - (int32_t)rect.y;
    int32_t bot_end = top_cut + (int32_t)clipped.h;
    v0 = (uint16_t)((top_cut * 4096) / rect.h);
    v1 = (uint16_t)((bot_end * 4096) / rect.h);
    if (top_cut > 0) {
      corner_mask &= (uint8_t)~(MPX_CORNER_TL | MPX_CORNER_TR);
    }
    if (bot_end < rect.h) {
      corner_mask &= (uint8_t)~(MPX_CORNER_BL | MPX_CORNER_BR);
    }
  }

  MpxDrawCmd cmd;
  memset(&cmd, 0, sizeof(cmd));
  cmd.type = (uint8_t)MPX_DRAW_TEXTURE_QUAD;
  cmd.layer = layer;
  cmd.flags = full_bleed ? (uint8_t)MPX_DRAW_FLAG_FULL_BLEED
                         : (uint8_t)MPX_DRAW_FLAG_NONE;
  cmd.rect = clipped;
  cmd.color = tint;
  cmd.data.texture_quad.texture_id = texture_id;
  cmd.data.texture_quad.u0_q12 = u0;
  cmd.data.texture_quad.v0_q12 = v0;
  cmd.data.texture_quad.u1_q12 = u1;
  cmd.data.texture_quad.v1_q12 = v1;
  cmd.data.texture_quad.radius_px = radius_px;
  cmd.data.texture_quad.corner_mask = corner_mask;
  return push_cmd(list, &cmd);
}

MpxStatus mpx_draw_texture_quad_rounded(MpxDrawList *list, MpxRect rect,
                                        uint32_t texture_id, MpxColor tint,
                                        uint16_t radius_px, uint8_t layer) {
  return emit_texture_quad_internal(list, rect, texture_id, tint, radius_px,
                                    (uint8_t)MPX_DRAW_FLAG_NONE, layer);
}

MpxStatus mpx_draw_texture_quad_rounded_bleed(MpxDrawList *list, MpxRect rect,
                                              uint32_t texture_id,
                                              MpxColor tint, uint16_t radius_px,
                                              uint8_t layer) {
  return emit_texture_quad_internal(list, rect, texture_id, tint, radius_px,
                                    (uint8_t)MPX_DRAW_FLAG_FULL_BLEED, layer);
}

MpxStatus mpx_draw_circle_overhang(MpxDrawList *list, MpxRect rect,
                                   uint32_t texture_id, MpxColor color,
                                   uint8_t layer) {
  if (list == NULL)
    return MPX_ERR_INVALID_ARG;
  if (rect.w <= 0 || rect.h <= 0 ||
      rect.x >= list->layout.viewport.x + list->layout.viewport.w)
    return MPX_OK;
  MpxDrawCmd cmd;
  memset(&cmd, 0, sizeof(cmd));
  cmd.layer = layer;
  cmd.flags = (uint8_t)(MPX_DRAW_FLAG_FULL_BLEED | MPX_DRAW_FLAG_OVERHANG);
  cmd.rect = rect;
  cmd.color = color;
  if (texture_id == 0u) {
    cmd.type = (uint8_t)MPX_DRAW_ROUND_RECT_9SLICE;
    cmd.data.round_rect.border_color = color;
    cmd.data.round_rect.radius_px = (uint16_t)(rect.w / 2);
  } else {
    cmd.type = (uint8_t)MPX_DRAW_TEXTURE_QUAD;
    cmd.data.texture_quad.texture_id = texture_id;
    cmd.data.texture_quad.u1_q12 = cmd.data.texture_quad.v1_q12 = 4096u;
    cmd.data.texture_quad.radius_px = (uint16_t)(rect.w / 2);
    cmd.data.texture_quad.corner_mask = (uint8_t)MPX_CORNER_ALL;
  }
  return push_cmd(list, &cmd);
}

MpxStatus mpx_draw_texture_quad_full_bleed(MpxDrawList *list, MpxRect rect,
                                           uint32_t texture_id, MpxColor tint,
                                           uint8_t layer) {
  return emit_texture_quad_internal(list, rect, texture_id, tint, 0u,
                                    (uint8_t)MPX_DRAW_FLAG_FULL_BLEED, layer);
}

MpxStatus mpx_draw_gradient_quad(MpxDrawList *list, MpxRect rect,
                                 MpxColor color_tl, MpxColor color_tr,
                                 MpxColor color_bl, MpxColor color_br,
                                 uint16_t radius_px, uint8_t corner_mask,
                                 uint8_t flags, uint8_t layer) {
  if (list == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  const bool full_bleed = (flags & MPX_DRAW_FLAG_FULL_BLEED) != 0u;
  MpxRect bounds = full_bleed ? list->layout.viewport : list->layout.safe_rect;
  MpxRect clipped;
  if (!clamp_rect_to_bounds(rect, bounds, list->layout.even_scanlines,
                            &clipped)) {
    return MPX_OK;
  }

  uint8_t eff_mask = corner_mask == 0u ? (uint8_t)MPX_CORNER_ALL : corner_mask;
  if (clipped.x > rect.x) {
    eff_mask &= (uint8_t)~(MPX_CORNER_TL | MPX_CORNER_BL);
  }
  if ((int32_t)clipped.x + (int32_t)clipped.w < (int32_t)rect.x + (int32_t)rect.w) {
    eff_mask &= (uint8_t)~(MPX_CORNER_TR | MPX_CORNER_BR);
  }
  if (clipped.y > rect.y) {
    eff_mask &= (uint8_t)~(MPX_CORNER_TL | MPX_CORNER_TR);
  }
  if ((int32_t)clipped.y + (int32_t)clipped.h < (int32_t)rect.y + (int32_t)rect.h) {
    eff_mask &= (uint8_t)~(MPX_CORNER_BL | MPX_CORNER_BR);
  }

  MpxDrawCmd cmd;
  memset(&cmd, 0, sizeof(cmd));
  cmd.type = (uint8_t)MPX_DRAW_GRADIENT_QUAD;
  cmd.layer = layer;
  cmd.flags = full_bleed ? (uint8_t)MPX_DRAW_FLAG_FULL_BLEED
                         : (uint8_t)MPX_DRAW_FLAG_NONE;
  cmd.rect = clipped;
  cmd.color = color_tl;
  cmd.data.gradient_quad.color_tl = color_tl;
  cmd.data.gradient_quad.color_tr = color_tr;
  cmd.data.gradient_quad.color_bl = color_bl;
  cmd.data.gradient_quad.color_br = color_br;
  cmd.data.gradient_quad.radius_px = radius_px;
  cmd.data.gradient_quad.corner_mask = eff_mask;
  return push_cmd(list, &cmd);
}

MpxStatus mpx_draw_shadow_rect(MpxDrawList *list, MpxRect rect, MpxColor color,
                               uint16_t radius_px, uint16_t spread_px,
                               int8_t offset_x, int8_t offset_y,
                               uint8_t layer) {
  if (list == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  int32_t sp = (int32_t)spread_px;
  MpxRect expanded;
  expanded.x = (int16_t)((int32_t)rect.x - sp + (int32_t)offset_x);
  expanded.y = (int16_t)((int32_t)rect.y - sp + (int32_t)offset_y);
  expanded.w = (int16_t)((int32_t)rect.w + sp * 2);
  expanded.h = (int16_t)((int32_t)rect.h + sp * 2);

  MpxRect clipped;
  if (!clamp_rect_to_safe(expanded, &list->layout, &clipped)) {
    return MPX_OK;
  }
  MpxDrawCmd cmd;
  memset(&cmd, 0, sizeof(cmd));
  cmd.type = (uint8_t)MPX_DRAW_SHADOW_RECT;
  cmd.layer = layer;
  cmd.flags = (uint8_t)MPX_DRAW_FLAG_NONE;
  cmd.rect = clipped;
  cmd.color = color;
  cmd.data.shadow_rect.radius_px = radius_px;
  cmd.data.shadow_rect.spread_px = spread_px;
  cmd.data.shadow_rect.offset_x = offset_x;
  cmd.data.shadow_rect.offset_y = offset_y;
  return push_cmd(list, &cmd);
}

int32_t mpx_measure_text_px(MpxTier tier, const char *text,
                            uint8_t font_size_px) {
  if (text == NULL) {
    return 0;
  }
  return mpx_font_measure_text_px(text, strlen(text), font_size_px,
                                  tier == MPX_TIER_4 ? 1u : 0u);
}

/* Writes a text as the glyphs that draw it, so no renderer needs to know about
 * accents or other alphabets. Returns the length, or cap when it does not fit. */
static size_t spell_text(const char *text, MpxCjkForm form, char *out,
                         size_t cap) {
  const char *p = text, *end = text + strlen(text);
  form = mpx_cjk_form_of(text, strlen(text), form);
  size_t n = 0u;
  while (p < end) {
    uint32_t glyphs[MPX_FONT_SPELLING_MAX];
    const size_t count = mpx_font_spell(mpx_cjk_next(&p, end), glyphs);
    for (size_t i = 0u; i < count; ++i) {
      const uint32_t cp = mpx_cjk_in(glyphs[i], form);
      /* The space after a picture that is left out has nothing to follow. */
      if (cp == ' ' && n == 0u && text[0] != ' ')
        continue;
      if (n + 5u > cap)
        return cap;
      if (cp < 0x80u) {
        out[n++] = (char)cp;
      } else if (cp < 0x800u) {
        out[n++] = (char)(0xC0u | cp >> 6);
        out[n++] = (char)(0x80u | (cp & 0x3Fu));
      } else {
        if (cp < 0x10000u) {
          out[n++] = (char)(0xE0u | cp >> 12);
        } else {
          out[n++] = (char)(0xF0u | cp >> 18);
          out[n++] = (char)(0x80u | (cp >> 12 & 0x3Fu));
        }
        out[n++] = (char)(0x80u | (cp >> 6 & 0x3Fu));
        out[n++] = (char)(0x80u | (cp & 0x3Fu));
      }
    }
  }
  return n;
}

/* Gives letters that reach out of their line the room for it, above and below,
 * and returns how far the text then sits below the middle, so that it stays level
 * with others. Only where the safe area ends does it move. */
static int8_t make_room(const MpxLayoutMetrics *layout, const char *text,
                        size_t len, uint8_t font_size_px, MpxRect *r) {
  int32_t over, under;
  if (len == 0u || (uint8_t)text[0] == 0xEEu)
    return 0; /* An icon, centered on its box. */
  mpx_font_outgrows(text, len, font_size_px, layout->tier == MPX_TIER_4 ? 1u : 0u,
                    r->h, &over, &under);
  over = over > 0 ? over : 0;
  under = under > 0 ? under : 0;
  if (layout->even_scanlines) {
    over = (over + 1) & ~1;
    under = (under + 1) & ~1;
  }
  over += (over + under) & 1; /* The middle is on a pixel. */
  const MpxRect safe = layout->safe_rect;
  const int32_t above = r->y - safe.y;
  const int32_t below = safe.y + safe.h - r->y - r->h;
  if (above + below < over + under)
    return 0; /* Taller than the screen. */
  const int32_t moved = under > below ? below - under
                        : over > above ? over - above
                                       : 0;
  r->y = (int16_t)(r->y + moved - over);
  r->h = (int16_t)(r->h + over + under);
  return (int8_t)((over - under) / 2);
}

MpxStatus mpx_draw_glyph_run(MpxDrawList *list, MpxRect rect, const char *text,
                             MpxColor color, uint8_t font_size_px,
                             MpxTextAlign align, uint8_t layer) {
  if (list == NULL || text == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxRect clipped;
  if (!clamp_rect_to_safe(rect, &list->layout, &clipped)) {
    return MPX_OK;
  }

  const size_t room = MPX_DRAWLIST_TEXT_ARENA - list->text_used;
  const size_t len =
      spell_text(text, list->cjk_form, &list->text_arena[list->text_used], room);
  if (len == room) {
    return MPX_ERR_CAPACITY;
  }
  if (len == 0u) {
    return MPX_OK;
  }

  uint16_t offset = (uint16_t)list->text_used;
  list->text_arena[list->text_used + len] = '\0';
  list->text_used += len + 1u;

  const int8_t drop = make_room(&list->layout, &list->text_arena[offset], len,
                                font_size_px, &clipped);

  MpxDrawCmd cmd;
  memset(&cmd, 0, sizeof(cmd));
  cmd.type = (uint8_t)MPX_DRAW_GLYPH_RUN;
  cmd.layer = layer;
  cmd.rect = clipped;
  cmd.color = color;
  cmd.data.glyph_run.text_offset = offset;
  cmd.data.glyph_run.text_len = (uint16_t)len;
  cmd.data.glyph_run.font_size_px = font_size_px;
  cmd.data.glyph_run.align = (uint8_t)align;
  cmd.data.glyph_run.drop = drop;
  return push_cmd(list, &cmd);
}

MpxStatus mpx_draw_glyph_run_ellipsized(MpxDrawList *list, MpxRect rect,
                                        const char *text, MpxColor color,
                                        uint8_t font_size_px,
                                        MpxTextAlign align, uint8_t layer) {
  if (list == NULL || text == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxRect clipped;
  if (!clamp_rect_to_safe(rect, &list->layout, &clipped)) {
    return MPX_OK;
  }
  size_t len = strlen(text);
  if (len == 0u) {
    return MPX_OK;
  }

  const uint8_t is_t4 = list->layout.tier == MPX_TIER_4 ? 1u : 0u;
  int32_t full_w = mpx_font_measure_text_px(text, len, font_size_px, is_t4);
  if (full_w <= (int32_t)clipped.w) {
    return mpx_draw_glyph_run(list, rect, text, color, font_size_px, align,
                              layer);
  }

  /* Measure single Unicode ellipsis glyph '…' (UTF-8: 0xE2 0x80 0xA6) */
  static const char k_ellip[4] = "\xE2\x80\xA6";
  int32_t ellip_w = mpx_font_measure_text_px(k_ellip, 3u, font_size_px, is_t4);
  if (ellip_w > (int32_t)clipped.w) {
    return MPX_OK;
  }

  int32_t budget = (int32_t)clipped.w - ellip_w;
  const char *p = text;
  const char *end = text + len;
  size_t keep_bytes = 0u;
  int32_t used = 0;
  while (p < end) {
    const char *from = p;
    const uint32_t cp = mpx_cjk_next(&p, end);
    used += mpx_font_measure_text_px(from, (size_t)(p - from), font_size_px,
                                     is_t4);
    if (used > budget) {
      break;
    }
    /* An opening bracket before an ellipsis opens nothing. */
    if (!mpx_cjk_opens(cp))
      keep_bytes = (size_t)(p - text);
  }

  while (keep_bytes > 0u &&
         (text[keep_bytes - 1u] == ' ' || text[keep_bytes - 1u] == '|' ||
          text[keep_bytes - 1u] == '-')) {
    keep_bytes--;
  }
  /* Also avoid dangling UTF-8 middle dot (0xC2 0xB7) before ellipsis */
  if (keep_bytes >= 2u && (unsigned char)text[keep_bytes - 2u] == 0xC2u &&
      (unsigned char)text[keep_bytes - 1u] == 0xB7u) {
    keep_bytes -= 2u;
    while (keep_bytes > 0u && text[keep_bytes - 1u] == ' ') {
      keep_bytes--;
    }
  }

  char buf[MPX_TEXT_LINE_MAX + 4];
  if (keep_bytes > MPX_TEXT_LINE_MAX) {
    keep_bytes = MPX_TEXT_LINE_MAX;
  }
  if (keep_bytes > 0u) {
    memcpy(buf, text, keep_bytes);
  }
  memcpy(buf + keep_bytes, k_ellip, 3u);
  buf[keep_bytes + 3u] = '\0';
  return mpx_draw_glyph_run(list, rect, buf, color, font_size_px, align, layer);
}

static MpxStatus emit_video_plane(MpxDrawList *list, MpxRect rect,
                                  uint16_t plane_id, uint16_t aspect_num,
                                  uint16_t aspect_den, MpxColor letterbox_color,
                                  uint16_t radius_px, uint8_t flags,
                                  uint8_t layer) {
  if (list == NULL || aspect_den == 0u) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxRect clipped;
  if (flags & MPX_DRAW_FLAG_FULL_BLEED) {
    clipped = list->layout.viewport;
  } else if (!clamp_rect_to_safe(rect, &list->layout, &clipped)) {
    return MPX_OK;
  }
  MpxDrawCmd cmd;
  memset(&cmd, 0, sizeof(cmd));
  cmd.type = (uint8_t)MPX_DRAW_VIDEO_PLANE;
  cmd.layer = layer;
  cmd.flags = flags;
  cmd.rect = clipped;
  cmd.color = letterbox_color;
  cmd.data.video_plane.plane_id = plane_id;
  cmd.data.video_plane.aspect_num = aspect_num;
  cmd.data.video_plane.aspect_den = aspect_den;
  cmd.data.video_plane.radius_px = radius_px;
  cmd.data.video_plane.letterbox_color = letterbox_color;
  return push_cmd(list, &cmd);
}

MpxStatus mpx_draw_video_plane_full_bleed(MpxDrawList *list, uint16_t plane_id,
                                          uint16_t aspect_num,
                                          uint16_t aspect_den,
                                          MpxColor letterbox_color,
                                          uint8_t layer) {
  return emit_video_plane(list, (MpxRect){0}, plane_id, aspect_num, aspect_den,
                          letterbox_color, 0u, MPX_DRAW_FLAG_FULL_BLEED, layer);
}

static MpxStatus push_clip(MpxDrawList *list, MpxRect rect, bool bleed,
                           uint8_t layer) {
  if (list == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  if (list->clip_depth >= MPX_MAX_CLIP_DEPTH) {
    return MPX_ERR_CAPACITY;
  }
  const MpxRect bounds = bleed ? list->layout.viewport : list->layout.safe_rect;
  MpxRect clipped;
  if (!clamp_rect_to_bounds(rect, bounds, list->layout.even_scanlines,
                            &clipped)) {
    clipped = bounds;
  }
  MpxDrawCmd cmd;
  memset(&cmd, 0, sizeof(cmd));
  cmd.type = (uint8_t)MPX_DRAW_CLIP_PUSH;
  cmd.flags = bleed ? (uint8_t)MPX_DRAW_FLAG_FULL_BLEED
                    : (uint8_t)MPX_DRAW_FLAG_NONE;
  cmd.layer = layer;
  cmd.rect = clipped;
  MpxStatus st = push_cmd(list, &cmd);
  if (st == MPX_OK) {
    list->clip_depth += 1u;
  }
  return st;
}

MpxStatus mpx_draw_clip_push(MpxDrawList *list, MpxRect rect, uint8_t layer) {
  return push_clip(list, rect, false, layer);
}

MpxStatus mpx_draw_clip_push_bleed(MpxDrawList *list, MpxRect rect,
                                   uint8_t layer) {
  return push_clip(list, rect, true, layer);
}

MpxStatus mpx_draw_clip_pop(MpxDrawList *list, uint8_t layer) {
  if (list == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  if (list->clip_depth == 0u) {
    return MPX_ERR_UNBALANCED_CLIP;
  }
  MpxDrawCmd cmd;
  memset(&cmd, 0, sizeof(cmd));
  cmd.type = (uint8_t)MPX_DRAW_CLIP_POP;
  cmd.layer = layer;
  cmd.rect = list->layout.safe_rect;
  MpxStatus st = push_cmd(list, &cmd);
  if (st == MPX_OK) {
    list->clip_depth -= 1u;
  }
  return st;
}

MpxStatus mpx_draw_pointer(MpxDrawList *list, int16_t x, int16_t y,
                           int16_t size, MpxColor color, MpxColor rim,
                           uint8_t layer) {
  if (list == NULL || size < 12) {
    return MPX_ERR_INVALID_ARG;
  }
  /* Four lines of rim: on a CRT a thinner one would flicker. */
  for (int inset = 0; inset <= 4; inset += 4) {
    MpxDrawCmd cmd;
    memset(&cmd, 0, sizeof(cmd));
    const int16_t d = (int16_t)(size - 2 * inset);
    const MpxColor c = inset == 0 ? rim : color;
    cmd.type = (uint8_t)MPX_DRAW_GRADIENT_QUAD;
    cmd.layer = layer;
    cmd.flags = (uint8_t)MPX_DRAW_FLAG_ANYWHERE;
    cmd.rect = (MpxRect){(int16_t)(x - d / 2), (int16_t)((y & ~1) - d / 2), d, d};
    cmd.color = c;
    cmd.data.gradient_quad.color_tl = cmd.data.gradient_quad.color_tr = c;
    cmd.data.gradient_quad.color_bl = cmd.data.gradient_quad.color_br = c;
    cmd.data.gradient_quad.radius_px = (uint16_t)(d / 2);
    cmd.data.gradient_quad.corner_mask = (uint8_t)MPX_CORNER_ALL;
    MpxStatus st = push_cmd(list, &cmd);
    if (st != MPX_OK) {
      return st;
    }
  }
  return MPX_OK;
}

MpxStatus mpx_drawlist_validate_safe_area(const MpxDrawList *list) {
  if (list == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  if (list->clip_depth != 0u) {
    return MPX_ERR_UNBALANCED_CLIP;
  }

  const MpxRect safe = list->layout.safe_rect;
  const MpxRect vp = list->layout.viewport;

  for (size_t i = 0; i < list->cmd_count; ++i) {
    const MpxDrawCmd *c = &list->cmds[i];
    if (c->type == (uint8_t)MPX_DRAW_CLIP_POP) {
      continue;
    }

    if ((c->flags & MPX_DRAW_FLAG_ANYWHERE) != 0u) {
      if (c->type != (uint8_t)MPX_DRAW_GRADIENT_QUAD || c->rect.w <= 0 ||
          c->rect.h <= 0)
        return MPX_ERR_OUT_OF_SAFE_AREA;
      continue;
    }

    const bool full_bleed = (c->flags & MPX_DRAW_FLAG_FULL_BLEED) != 0u;
    if ((c->flags & MPX_DRAW_FLAG_OVERHANG) != 0u) {
      if (c->rect.x < vp.x || c->rect.x >= vp.x + vp.w || c->rect.y < vp.y ||
          c->rect.y + c->rect.h > vp.y + vp.h)
        return MPX_ERR_OUT_OF_SAFE_AREA;
      continue;
    }
    if (full_bleed &&
        c->type != (uint8_t)MPX_DRAW_TEXTURE_QUAD &&
        c->type != (uint8_t)MPX_DRAW_GRADIENT_QUAD &&
        c->type != (uint8_t)MPX_DRAW_CLIP_PUSH &&
        c->type != (uint8_t)MPX_DRAW_VIDEO_PLANE) {
      return MPX_ERR_OUT_OF_SAFE_AREA;
    }

    const MpxRect limit = full_bleed ? vp : safe;
    int32_t lx0 = limit.x;
    int32_t ly0 = limit.y;
    int32_t lx1 = lx0 + limit.w;
    int32_t ly1 = ly0 + limit.h;

    int32_t x0 = c->rect.x;
    int32_t y0 = c->rect.y;
    int32_t x1 = x0 + c->rect.w;
    int32_t y1 = y0 + c->rect.h;

    if (c->rect.w <= 0 || c->rect.h <= 0 || x0 < lx0 || y0 < ly0 || x1 > lx1 ||
        y1 > ly1) {
      return MPX_ERR_OUT_OF_SAFE_AREA;
    }
    if (c->stroke_px > 0u && c->stroke_px < list->layout.min_stroke_px) {
      return MPX_ERR_INVALID_STROKE;
    }
    if (list->layout.even_scanlines &&
        ((c->rect.y & 1) != 0 || (c->rect.h & 1) != 0)) {
      return MPX_ERR_OUT_OF_SAFE_AREA;
    }
  }
  return MPX_OK;
}

/* ============================================================================
 * MPX_PERF Single-Line JSON Serializer for `motel` Ingestion (Zero Malloc)
 * ============================================================================ */

MpxStatus mpx_perf_format_json(const MpxPerfFrame *frame, char *out_buf,
                               size_t out_cap, size_t *out_written) {
  if (frame == NULL || out_buf == NULL || out_cap == 0u) {
    return MPX_ERR_INVALID_ARG;
  }

  int written = snprintf(
      out_buf, out_cap,
      "MPX_PERF {\"platform\":\"%s\",\"tier\":\"tier%u\","
      "\"frameIndex\":%" PRIu64 ",\"timestampMs\":%" PRIu64 ","
      "\"fpsMilli\":%" PRIu32 ",\"frameTimeUs\":%" PRIu32 ","
      "\"drawCmdCount\":%" PRIu32 ",\"memUsedBytes\":%" PRIu64 ","
      "\"memBudgetBytes\":%" PRIu64 ",\"driftMs\":%" PRId32 ","
      "\"bufferHealthMs\":%" PRIu32 ",\"droppedFrames\":%" PRIu32 ","
      "\"activeMediaKind\":\"%s\"}",
      frame->platform, (unsigned int)frame->tier, frame->frame_index,
      frame->timestamp_ms, frame->fps_milli, frame->frame_time_us,
      frame->draw_cmd_count, frame->mem_used_bytes, frame->mem_budget_bytes,
      frame->drift_ms, frame->buffer_health_ms, frame->dropped_frames,
      mpx_media_kind_label(frame->active_media_kind));

  if (written < 0 || (size_t)written >= out_cap) {
    return MPX_ERR_BUFFER_TOO_SMALL;
  }
  if (out_written != NULL) {
    *out_written = (size_t)written;
  }
  return MPX_OK;
}
