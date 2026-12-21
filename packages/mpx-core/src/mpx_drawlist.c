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

MpxColor mpx_media_kind_accent(MpxMediaKind kind) {
  MpxMultiplexPalette p = mpx_multiplex_palette();
  switch (kind) {
  case MPX_MEDIA_MOVIE:
    return p.accent_movie;
  case MPX_MEDIA_TV:
    return p.accent_tv;
  case MPX_MEDIA_LIVE_TV:
    return p.accent_live_tv;
  case MPX_MEDIA_MUSIC:
    return p.accent_music;
  case MPX_MEDIA_PHOTO:
    return p.accent_photo;
  default:
    return p.accent_focus;
  }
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
  uint8_t title_px = (uint8_t)MPX_TIER2_FONT_PX_TITLE;
  uint8_t body_px = (uint8_t)MPX_TIER2_FONT_PX_BODY;
  bool even_scanlines = false;

  switch (tier) {
  case MPX_TIER_4:
    /* SD 480i/480p (GameCube, Wii, PS2, Original Xbox) - 5% CRT action-safe */
    caps = &mpx_tier4_caps;
    title_px = (uint8_t)MPX_TIER4_FONT_PX_TITLE;
    body_px = (uint8_t)MPX_TIER4_FONT_PX_BODY;
    even_scanlines = true;
    break;

  case MPX_TIER_3:
    /* 720p HD (PS3, Xbox 360, Switch handheld) - 5% title-safe */
    caps = &mpx_tier3_caps;
    title_px = (uint8_t)MPX_TIER3_FONT_PX_TITLE;
    body_px = (uint8_t)MPX_TIER3_FONT_PX_BODY;
    break;

  case MPX_TIER_2:
  case MPX_TIER_1:
  default:
    /* 1080p/4K60 logical canvas (PS4, PS5, Xbox One/X, Desktop) - 5% safe */
    caps = &mpx_tier2_caps;
    title_px = (uint8_t)MPX_TIER2_FONT_PX_TITLE;
    body_px = (uint8_t)MPX_TIER2_FONT_PX_BODY;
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
  m.posters_visible_tenths = (uint8_t)(caps->posters_per_shelf_x2 * 5u);
  m.min_stroke_px = caps->min_stroke_px;
  m.radius_px = (uint8_t)MPX_TILE_RADIUS_PX;
  m.font_title_px = title_px;
  m.font_body_px = body_px;
  m.even_scanlines = even_scanlines;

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

MpxStatus mpx_draw_texture_quad(MpxDrawList *list, MpxRect rect,
                                uint32_t texture_id, MpxColor tint,
                                uint8_t layer) {
  return emit_texture_quad_internal(list, rect, texture_id, tint, 0u,
                                    (uint8_t)MPX_DRAW_FLAG_NONE, layer);
}

MpxStatus mpx_draw_texture_quad_rounded(MpxDrawList *list, MpxRect rect,
                                        uint32_t texture_id, MpxColor tint,
                                        uint16_t radius_px, uint8_t layer) {
  return emit_texture_quad_internal(list, rect, texture_id, tint, radius_px,
                                    (uint8_t)MPX_DRAW_FLAG_NONE, layer);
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

uint8_t mpx_glyph_advance_px(MpxTier tier, uint8_t font_size_px) {
  int32_t adv = mpx_font_measure_text_px("n", 1u, font_size_px,
                                         tier == MPX_TIER_4 ? 1u : 0u);
  if (adv < 4) {
    adv = 4;
  }
  if (adv > 64) {
    adv = 64;
  }
  return (uint8_t)adv;
}

int32_t mpx_measure_text_px(MpxTier tier, const char *text,
                            uint8_t font_size_px) {
  if (text == NULL) {
    return 0;
  }
  return mpx_font_measure_text_px(text, strlen(text), font_size_px,
                                  tier == MPX_TIER_4 ? 1u : 0u);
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

  size_t len = strlen(text);
  if (len == 0u) {
    return MPX_OK;
  }
  if (list->text_used + len + 1u > MPX_DRAWLIST_TEXT_ARENA) {
    return MPX_ERR_CAPACITY;
  }

  uint16_t offset = (uint16_t)list->text_used;
  memcpy(&list->text_arena[list->text_used], text, len);
  list->text_arena[list->text_used + len] = '\0';
  list->text_used += len + 1u;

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
  uint16_t scale_q8 = 256u;
  const MpxFontFace *face =
      mpx_font_atlas_select(font_size_px, is_t4, &scale_q8);

  const char *p = text;
  const char *end = text + len;
  size_t keep_bytes = 0u;
  int32_t acc_q8 = 0;
  while (p < end) {
    const char *prev = p;
    uint32_t cp = mpx_utf8_next(&p, end);
    const MpxFontGlyph *g = &face->glyphs[mpx_font_atlas_slot(cp)];
    int32_t next_q8 = acc_q8 + (int32_t)g->advance_px * (int32_t)scale_q8;
    int32_t next_px = (next_q8 + 128) >> 8;
    if (next_px > budget) {
      break;
    }
    acc_q8 = next_q8;
    keep_bytes = (size_t)(p - text);
    (void)prev;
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

  char buf[MPX_BODY_MAX + 4];
  if (keep_bytes > MPX_BODY_MAX) {
    keep_bytes = MPX_BODY_MAX;
  }
  if (keep_bytes > 0u) {
    memcpy(buf, text, keep_bytes);
  }
  memcpy(buf + keep_bytes, k_ellip, 3u);
  buf[keep_bytes + 3u] = '\0';
  return mpx_draw_glyph_run(list, rect, buf, color, font_size_px, align, layer);
}

MpxStatus mpx_draw_video_plane_rounded(MpxDrawList *list, MpxRect rect,
                                       uint16_t plane_id, uint16_t aspect_num,
                                       uint16_t aspect_den,
                                       MpxColor letterbox_color,
                                       uint16_t radius_px, uint8_t layer) {
  if (list == NULL || aspect_den == 0u) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxRect clipped;
  if (!clamp_rect_to_safe(rect, &list->layout, &clipped)) {
    return MPX_OK;
  }
  MpxDrawCmd cmd;
  memset(&cmd, 0, sizeof(cmd));
  cmd.type = (uint8_t)MPX_DRAW_VIDEO_PLANE;
  cmd.layer = layer;
  cmd.rect = clipped;
  cmd.color = letterbox_color;
  cmd.data.video_plane.plane_id = plane_id;
  cmd.data.video_plane.aspect_num = aspect_num;
  cmd.data.video_plane.aspect_den = aspect_den;
  cmd.data.video_plane.radius_px = radius_px;
  cmd.data.video_plane.letterbox_color = letterbox_color;
  return push_cmd(list, &cmd);
}

MpxStatus mpx_draw_video_plane(MpxDrawList *list, MpxRect rect,
                               uint16_t plane_id, uint16_t aspect_num,
                               uint16_t aspect_den, MpxColor letterbox_color,
                               uint8_t layer) {
  return mpx_draw_video_plane_rounded(list, rect, plane_id, aspect_num,
                                      aspect_den, letterbox_color, 0u, layer);
}

MpxStatus mpx_draw_clip_push(MpxDrawList *list, MpxRect rect, uint8_t layer) {
  if (list == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  if (list->clip_depth >= MPX_MAX_CLIP_DEPTH) {
    return MPX_ERR_CAPACITY;
  }
  MpxRect clipped;
  if (!clamp_rect_to_safe(rect, &list->layout, &clipped)) {
    clipped = list->layout.safe_rect;
  }
  MpxDrawCmd cmd;
  memset(&cmd, 0, sizeof(cmd));
  cmd.type = (uint8_t)MPX_DRAW_CLIP_PUSH;
  cmd.layer = layer;
  cmd.rect = clipped;
  MpxStatus st = push_cmd(list, &cmd);
  if (st == MPX_OK) {
    list->clip_depth += 1u;
  }
  return st;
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

    const bool full_bleed = (c->flags & MPX_DRAW_FLAG_FULL_BLEED) != 0u;
    if (full_bleed &&
        c->type != (uint8_t)MPX_DRAW_TEXTURE_QUAD &&
        c->type != (uint8_t)MPX_DRAW_GRADIENT_QUAD) {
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
 * 6 Multiplex UI Primitives (Tile, Shelf, Hero, Sheet, Transport, Room)
 * ============================================================================ */

MpxStatus mpx_ui_emit_tile(MpxDrawList *list, MpxRect bounds,
                           const MpxTileSpec *tile, uint8_t layer) {
  if (list == NULL || tile == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxMultiplexPalette p = mpx_multiplex_palette();
  MpxColor accent = mpx_media_kind_accent(tile->media_kind);
  MpxColor border = tile->focused ? p.accent_focus : p.border_subtle;
  uint8_t stroke = tile->focused ? (uint8_t)MPX_FOCUS_OUTLINE_WIDTH_PX
                                 : list->layout.min_stroke_px;

  MpxStatus st = mpx_draw_round_rect(list, bounds, p.surface_card, border,
                                     stroke, list->layout.radius_px, 8u, layer);
  if (st != MPX_OK) {
    return st;
  }

  int16_t inset = (int16_t)normalize_stroke(stroke, &list->layout);
  int16_t art_h = (int16_t)(((bounds.h * 3) / 4) & ~1);
  MpxRect art_rect = {(int16_t)(bounds.x + inset), (int16_t)(bounds.y + inset),
                      (int16_t)(bounds.w - inset * 2),
                      (int16_t)(art_h - inset * 2)};
  st = mpx_draw_texture_quad(list, art_rect, tile->texture_id,
                             MPX_COLOR_TEXT_PRIMARY_RGBA8,
                             (uint8_t)(layer + 1u));
  if (st != MPX_OK) {
    return st;
  }

  /* Media-kind pill indicator */
  MpxRect badge_rect = {(int16_t)(bounds.x + 4), (int16_t)(bounds.y + 4),
                        (int16_t)(bounds.w > 64 ? 56 : bounds.w - 8), 16};
  st = mpx_draw_fill_rect(list, badge_rect, accent, p.bg_canvas,
                          list->layout.min_stroke_px, (uint8_t)(layer + 2u));
  if (st != MPX_OK) {
    return st;
  }

  /* Progress / Live / Audio bar */
  if (tile->progress_pct > 0u) {
    uint8_t pct = tile->progress_pct > 100u ? 100u : tile->progress_pct;
    int16_t bar_w = (int16_t)(((int32_t)(bounds.w - 8) * (int32_t)pct) / 100);
    if (bar_w >= 2) {
      MpxRect bar_rect = {(int16_t)(bounds.x + 4),
                          (int16_t)(bounds.y + art_h - 6), bar_w, 4};
      st = mpx_draw_fill_rect(list, bar_rect, accent, accent,
                              list->layout.min_stroke_px, (uint8_t)(layer + 2u));
      if (st != MPX_OK) {
        return st;
      }
    }
  }

  if (tile->title != NULL) {
    MpxRect title_rect = {(int16_t)(bounds.x + inset + 2),
                          (int16_t)(bounds.y + art_h + 2),
                          (int16_t)(bounds.w - (inset + 2) * 2), 18};
    st = mpx_draw_glyph_run_ellipsized(
        list, title_rect, tile->title, p.text_primary,
        list->layout.font_body_px, MPX_ALIGN_LEFT, (uint8_t)(layer + 2u));
    if (st != MPX_OK) {
      return st;
    }
  }

  if (tile->subtitle != NULL) {
    MpxRect sub_rect = {(int16_t)(bounds.x + inset + 2),
                        (int16_t)(bounds.y + art_h + 20),
                        (int16_t)(bounds.w - (inset + 2) * 2), 16};
    st = mpx_draw_glyph_run_ellipsized(
        list, sub_rect, tile->subtitle, p.text_muted, list->layout.font_body_px,
        MPX_ALIGN_LEFT, (uint8_t)(layer + 2u));
    if (st != MPX_OK) {
      return st;
    }
  }

  return MPX_OK;
}

MpxStatus mpx_ui_emit_shelf(MpxDrawList *list, const MpxShelfSpec *shelf,
                            uint8_t layer) {
  if (list == NULL || shelf == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxMultiplexPalette p = mpx_multiplex_palette();
  const MpxRect safe = list->layout.safe_rect;
  int16_t y_base = (int16_t)(safe.y + shelf->row_y_offset);

  if (shelf->heading != NULL) {
    MpxRect head_rect = {safe.x, y_base, safe.w, 24};
    MpxStatus st = mpx_draw_glyph_run(
        list, head_rect, shelf->heading, p.text_primary,
        list->layout.font_title_px, MPX_ALIGN_LEFT, layer);
    if (st != MPX_OK) {
      return st;
    }
  }

  MpxRect row_clip = {safe.x, (int16_t)(y_base + 28), safe.w,
                      (int16_t)(list->layout.poster_h + 4)};
  MpxStatus st = mpx_draw_clip_push(list, row_clip, layer);
  if (st != MPX_OK) {
    return st;
  }

  mpx_q16_t eased_t = mpx_ease_out_cubic_q16(shelf->scroll_t_q16);
  int32_t scroll_px =
      mpx_lerp_i32_q16(shelf->scroll_from_px, shelf->scroll_to_px, eased_t);

  int32_t step = (int32_t)list->layout.poster_w + (int32_t)list->layout.poster_gap;
  for (size_t i = 0; i < shelf->tile_count; ++i) {
    int32_t tile_x = (int32_t)safe.x + (int32_t)i * step - scroll_px;
    if (tile_x + list->layout.poster_w <= safe.x ||
        tile_x >= safe.x + safe.w) {
      continue;
    }
    MpxRect tile_rect = {(int16_t)tile_x, (int16_t)(y_base + 28),
                         list->layout.poster_w, list->layout.poster_h};
    st = mpx_ui_emit_tile(list, tile_rect, &shelf->tiles[i],
                          (uint8_t)(layer + 1u));
    if (st != MPX_OK) {
      (void)mpx_draw_clip_pop(list, layer);
      return st;
    }
  }

  return mpx_draw_clip_pop(list, layer);
}

MpxStatus mpx_ui_emit_hero(MpxDrawList *list, const MpxHeroSpec *hero,
                           uint8_t layer) {
  if (list == NULL || hero == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxMultiplexPalette p = mpx_multiplex_palette();
  const MpxRect safe = list->layout.safe_rect;
  int16_t hero_h = (int16_t)((safe.h * 45) / 100);
  MpxRect hero_rect = {safe.x, safe.y, safe.w, hero_h};

  MpxStatus st =
      mpx_draw_texture_quad(list, hero_rect, hero->backdrop_texture_id,
                            MPX_COLOR_TEXT_PRIMARY_RGBA8, layer);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_draw_fill_rect(list, hero_rect, p.scrim_overlay, p.border_subtle,
                          list->layout.min_stroke_px, (uint8_t)(layer + 1u));
  if (st != MPX_OK) {
    return st;
  }

  if (hero->title != NULL) {
    MpxRect title_rect = {(int16_t)(safe.x + 16), (int16_t)(safe.y + 18),
                          (int16_t)(safe.w - 32), 28};
    st = mpx_draw_glyph_run(list, title_rect, hero->title, p.text_primary,
                            list->layout.font_title_px, MPX_ALIGN_LEFT,
                            (uint8_t)(layer + 2u));
    if (st != MPX_OK) {
      return st;
    }
  }

  if (hero->metadata != NULL) {
    MpxRect meta_rect = {(int16_t)(safe.x + 16), (int16_t)(safe.y + 52),
                         (int16_t)(safe.w - 32), 20};
    st = mpx_draw_glyph_run(list, meta_rect, hero->metadata, p.text_muted,
                            list->layout.font_body_px, MPX_ALIGN_LEFT,
                            (uint8_t)(layer + 2u));
    if (st != MPX_OK) {
      return st;
    }
  }

  MpxColor cta_fill =
      hero->cta_focused ? mpx_media_kind_accent(hero->media_kind)
                        : p.surface_elevated;
  MpxRect cta_rect = {(int16_t)(safe.x + 16), (int16_t)(safe.y + hero_h - 44),
                      148, 32};
  st = mpx_draw_round_rect(
      list, cta_rect, cta_fill,
      hero->cta_focused ? p.text_primary : p.border_subtle,
      list->layout.min_stroke_px, list->layout.radius_px, 8u,
      (uint8_t)(layer + 2u));
  if (st != MPX_OK) {
    return st;
  }

  if (hero->cta_label != NULL) {
    MpxColor cta_text =
        hero->cta_focused ? MPX_COLOR_ON_ACCENT_RGBA8 : p.text_primary;
    st = mpx_draw_glyph_run(list, cta_rect, hero->cta_label, cta_text,
                            list->layout.font_body_px, MPX_ALIGN_CENTER,
                            (uint8_t)(layer + 3u));
  }
  return st;
}

MpxStatus mpx_ui_emit_sheet(MpxDrawList *list, const MpxSheetSpec *sheet,
                            uint8_t layer) {
  if (list == NULL || sheet == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxMultiplexPalette p = mpx_multiplex_palette();
  const MpxRect safe = list->layout.safe_rect;
  int16_t sheet_w = (int16_t)((safe.w * 60) / 100);
  int16_t sheet_h = (int16_t)((safe.h * 70) / 100);
  MpxRect panel = {(int16_t)(safe.x + (safe.w - sheet_w) / 2),
                   (int16_t)(safe.y + (safe.h - sheet_h) / 2), sheet_w,
                   sheet_h};

  MpxStatus st = mpx_draw_round_rect(
      list, panel, p.surface_elevated,
      mpx_media_kind_accent(sheet->media_kind), list->layout.min_stroke_px,
      (uint16_t)MPX_SHEET_RADIUS_PX, 8u, layer);
  if (st != MPX_OK) {
    return st;
  }

  if (sheet->title != NULL) {
    MpxRect title_rect = {(int16_t)(panel.x + 12), (int16_t)(panel.y + 12),
                          (int16_t)(panel.w - 24), 24};
    st = mpx_draw_glyph_run(list, title_rect, sheet->title, p.text_primary,
                            list->layout.font_title_px, MPX_ALIGN_LEFT,
                            (uint8_t)(layer + 1u));
    if (st != MPX_OK) {
      return st;
    }
  }

  for (size_t i = 0; i < sheet->option_count; ++i) {
    int16_t row_y = (int16_t)(panel.y + 44 + (int16_t)(i * 32u));
    if (row_y + 28 > panel.y + panel.h - 8) {
      break;
    }
    MpxRect row_rect = {(int16_t)(panel.x + 12), row_y, (int16_t)(panel.w - 24),
                        28};
    bool selected = i == sheet->selected_index;
    st = mpx_draw_round_rect(
        list, row_rect, selected ? p.accent_focus : p.surface_card,
        selected ? p.text_primary : p.border_subtle, list->layout.min_stroke_px,
        4u, 4u, (uint8_t)(layer + 1u));
    if (st != MPX_OK) {
      return st;
    }
    if (sheet->options != NULL && sheet->options[i] != NULL) {
      MpxColor row_text = selected ? MPX_COLOR_ON_ACCENT_RGBA8 : p.text_primary;
      st = mpx_draw_glyph_run(list, row_rect, sheet->options[i], row_text,
                              list->layout.font_body_px, MPX_ALIGN_LEFT,
                              (uint8_t)(layer + 2u));
      if (st != MPX_OK) {
        return st;
      }
    }
  }
  return MPX_OK;
}

MpxStatus mpx_ui_emit_transport(MpxDrawList *list,
                                const MpxTransportSpec *transport,
                                uint8_t layer) {
  if (list == NULL || transport == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxMultiplexPalette p = mpx_multiplex_palette();
  const MpxRect safe = list->layout.safe_rect;
  MpxColor accent = mpx_media_kind_accent(transport->media_kind);

  /* Hardware video / photo plane inside safe bounds */
  MpxStatus st = mpx_draw_video_plane(list, safe, transport->video_plane_id,
                                      16u, 9u, p.bg_canvas, layer);
  if (st != MPX_OK) {
    return st;
  }

  int16_t hud_h = 76;
  MpxRect hud = {safe.x, (int16_t)(safe.y + safe.h - hud_h), safe.w, hud_h};
  st = mpx_draw_round_rect(list, hud, p.scrim_overlay, p.border_subtle,
                           list->layout.min_stroke_px, list->layout.radius_px,
                           8u, (uint8_t)(layer + 1u));
  if (st != MPX_OK) {
    return st;
  }

  if (transport->title != NULL) {
    MpxRect title_rect = {(int16_t)(hud.x + 12), (int16_t)(hud.y + 8),
                          (int16_t)(hud.w - 120), 22};
    st = mpx_draw_glyph_run(list, title_rect, transport->title, p.text_primary,
                            list->layout.font_body_px, MPX_ALIGN_LEFT,
                            (uint8_t)(layer + 2u));
    if (st != MPX_OK) {
      return st;
    }
  }

  const char *state_label = transport->paused ? "PAUSED" : "PLAYING";
  if (transport->media_kind == MPX_MEDIA_LIVE_TV) {
    state_label = "LIVE";
  } else if (transport->media_kind == MPX_MEDIA_PHOTO) {
    state_label = "SLIDE";
  }
  MpxRect badge = {(int16_t)(hud.x + hud.w - 96), (int16_t)(hud.y + 8), 84, 22};
  st = mpx_draw_glyph_run(
      list, badge,
      transport->status_text != NULL ? transport->status_text : state_label,
      accent, list->layout.font_body_px, MPX_ALIGN_RIGHT,
      (uint8_t)(layer + 2u));
  if (st != MPX_OK) {
    return st;
  }

  /* Scrubber track + progress fill (stroke >= 2px) */
  MpxRect track = {(int16_t)(hud.x + 12), (int16_t)(hud.y + 44),
                   (int16_t)(hud.w - 24),
                   (int16_t)(MPX_TRANSPORT_SCRUBBER_HEIGHT_PX + 6u)};
  st = mpx_draw_fill_rect(list, track, p.surface_card, p.border_subtle,
                          list->layout.min_stroke_px, (uint8_t)(layer + 2u));
  if (st != MPX_OK) {
    return st;
  }

  if (transport->duration_ms > 0u) {
    uint64_t clamped = transport->position_ms > transport->duration_ms
                           ? transport->duration_ms
                           : transport->position_ms;
    int16_t fill_w =
        (int16_t)((clamped * (uint64_t)track.w) / transport->duration_ms);
    if (fill_w >= 2) {
      MpxRect fill_rect = {track.x, track.y, fill_w, track.h};
      st = mpx_draw_fill_rect(list, fill_rect, accent, accent,
                              list->layout.min_stroke_px,
                              (uint8_t)(layer + 3u));
    }
  }

  return st;
}

MpxStatus mpx_ui_emit_room(MpxDrawList *list, const MpxRoomSpec *room,
                           uint8_t layer) {
  if (list == NULL || room == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxMultiplexPalette p = mpx_multiplex_palette();
  const MpxRect safe = list->layout.safe_rect;
  int16_t panel_w = (int16_t)((safe.w * 38) / 100);
  MpxRect panel = {(int16_t)(safe.x + safe.w - panel_w), safe.y, panel_w,
                   safe.h};

  MpxColor status_color =
      room->synced ? mpx_media_kind_accent(room->media_kind) : p.accent_live_tv;

  MpxStatus st = mpx_draw_round_rect(list, panel, p.scrim_overlay, status_color,
                                     list->layout.min_stroke_px,
                                     list->layout.radius_px, 8u, layer);
  if (st != MPX_OK) {
    return st;
  }

  if (room->room_name != NULL) {
    MpxRect head = {(int16_t)(panel.x + 8), (int16_t)(panel.y + 8),
                    (int16_t)(panel.w - 16), 24};
    st = mpx_draw_glyph_run(list, head, room->room_name, p.text_primary,
                            list->layout.font_body_px, MPX_ALIGN_LEFT,
                            (uint8_t)(layer + 1u));
    if (st != MPX_OK) {
      return st;
    }
  }

  /* Participant presence pills */
  int16_t cursor_y = (int16_t)(panel.y + 38);
  for (size_t i = 0; i < room->participant_count && i < 4u; ++i) {
    const MpxParticipant *pt = &room->participants[i];
    MpxRect row = {(int16_t)(panel.x + 8), cursor_y, (int16_t)(panel.w - 16),
                   22};
    st = mpx_draw_fill_rect(
        list, row, p.surface_card,
        pt->is_present ? status_color : p.border_subtle,
        list->layout.min_stroke_px, (uint8_t)(layer + 1u));
    if (st != MPX_OK) {
      return st;
    }
    st = mpx_draw_glyph_run(list, row, pt->device_id, p.text_primary,
                            list->layout.font_body_px, MPX_ALIGN_LEFT,
                            (uint8_t)(layer + 2u));
    if (st != MPX_OK) {
      return st;
    }
    cursor_y = (int16_t)(cursor_y + 26);
  }

  /* Bounded chat feed + latest ephemeral reaction */
  if (room->social != NULL) {
    size_t chats = mpx_social_chat_count(room->social);
    for (size_t i = 0; i < chats && cursor_y + 24 <= panel.y + panel.h - 32;
         ++i) {
      const MpxChatMessage *msg = mpx_social_chat_at(room->social, i);
      if (msg == NULL) {
        continue;
      }
      MpxRect line = {(int16_t)(panel.x + 8), cursor_y, (int16_t)(panel.w - 16),
                      20};
      st = mpx_draw_glyph_run(list, line, msg->body, p.text_muted,
                              list->layout.font_body_px, MPX_ALIGN_LEFT,
                              (uint8_t)(layer + 2u));
      if (st != MPX_OK) {
        return st;
      }
      cursor_y = (int16_t)(cursor_y + 22);
    }

    const MpxReactionEvent *rx = mpx_social_last_reaction(room->social);
    if (rx != NULL) {
      MpxRect pill = {(int16_t)(panel.x + 8),
                      (int16_t)(panel.y + panel.h - 30),
                      (int16_t)(panel.w - 16), 24};
      st = mpx_draw_round_rect(list, pill, p.surface_elevated, status_color,
                               list->layout.min_stroke_px, 4u, 4u,
                               (uint8_t)(layer + 2u));
      if (st != MPX_OK) {
        return st;
      }
      st = mpx_draw_glyph_run(list, pill, rx->emoji, p.text_primary,
                              list->layout.font_body_px, MPX_ALIGN_CENTER,
                              (uint8_t)(layer + 3u));
      if (st != MPX_OK) {
        return st;
      }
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
