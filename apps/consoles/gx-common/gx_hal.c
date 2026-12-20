/*
 * Native GX Hardware Quad, I8 Inter Font Atlas & Clean-Room MIT TEV YUV420->RGB HAL
 * Shared by Nintendo GameCube (DOL-001) and Nintendo Wii (RVL-001).
 *
 * ZERO CPU 640x480 RGBA framebuffer rasterization: every UI primitive in
 * MpxDrawList is emitted directly as GX_QUADS vertex streams into the GPU FIFO.
 */
#include "gx_hal.h"
#include "mpx_font_atlas.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <stdalign.h>
#include <string.h>

static MpxPlayerBuffer g_gx_media_buf;

/* 4 MiB of MEM1 for caller-provided RGBA8 images, separate from the baked
 * RGB565 catalog. Every 4x4 tile has a 32-byte AR plane followed by GB. */
enum { GX_UPLOAD_BYTES = 128 * 1024 };
_Alignas(32) static uint8_t g_uploads[MPX_GX_MAX_TEXTURES][GX_UPLOAD_BYTES];

#if defined(__GAMECUBE__) || defined(__WII__)
#include <gccore.h>
#include <ogc/lwp_watchdog.h>
#if defined(__GAMECUBE__)
#include <ogc/card.h>
_Alignas(32) static uint8_t g_card_workarea[CARD_WORKAREA_SIZE];
_Alignas(32) static uint8_t g_card_sector[8192];
#else
#include <network.h>
#endif
#include "gx_cinema.h"
#if defined(__WII__)
#include <wiiuse/wpad.h>
#endif

enum {
  GX_FONT_TEX_W = 512,
  GX_FONT_TEX_H = 512,
  GX_FONT_TIERS = 4
};

typedef struct GxGlyphUv {
  float u0;
  float v0;
  float u1;
  float v1;
  bool valid;
} GxGlyphUv;

_Alignas(32) static uint8_t g_gx_fifo[MPX_GX_FIFO_SIZE_BYTES];
_Alignas(32) static uint8_t g_font_i8_sheet[GX_FONT_TEX_W * GX_FONT_TEX_H];
static GxGlyphUv g_font_uvs[GX_FONT_TIERS][MPX_FONT_GLYPH_COUNT];
static GXTexObj g_font_tex;
_Alignas(32) static uint8_t g_yuv_y[320 * 240];
_Alignas(32) static uint8_t g_yuv_u[160 * 120];
_Alignas(32) static uint8_t g_yuv_v[160 * 120];
static GXTexObj g_yuv_tex[3];
static bool g_font_ready = false;

/* Two YUYV scanout buffers sized for PAL as well as NTSC. */
_Alignas(32) static uint16_t g_scanout[2][640 * 576];
static void *g_xfb[2] = {NULL, NULL};
static uint8_t g_xfb_idx = 0u;
static GXRModeObj *g_rmode = NULL;

static void gx_i8_set_pixel(uint8_t *tiled, uint32_t w, uint32_t x,
                            uint32_t y, uint8_t val) {
  uint32_t tile_x = x >> 3;
  uint32_t tile_y = y >> 2;
  uint32_t tiles_per_row = w >> 3;
  uint32_t tile_idx = tile_y * tiles_per_row + tile_x;
  uint32_t in_tile = ((y & 3u) << 3) | (x & 7u);
  tiled[(tile_idx << 5) + in_tile] = val;
}

static uint8_t gx_font_tier_slot(uint8_t requested_px) {
  if (requested_px <= 13u) {
    return 0u;
  }
  if (requested_px <= 15u) {
    return 1u;
  }
  if (requested_px <= 22u) {
    return 2u;
  }
  return 3u;
}

/*
 * Packs all 4 Tier-4 Inter Display / Inter faces (13px, 14px, 18px, 28px,
 * including the ⌘ Multiplex glyph) from .rodata into one 32-byte-aligned
 * 512x512 GX_TF_I8 tiled texture sheet for native Flipper/Hollywood GPU blits.
 */
static void gx_init_font_atlas(void) {
  static const uint8_t k_probe_px[GX_FONT_TIERS] = {12u, 14u, 18u, 28u};
  const uint8_t *alpha_src = mpx_font_atlas_pixels();
  memset(g_font_i8_sheet, 0, sizeof(g_font_i8_sheet));
  memset(g_font_uvs, 0, sizeof(g_font_uvs));

  uint32_t pen_x = 1u;
  uint32_t pen_y = 1u;
  uint32_t row_h = 0u;

  for (uint8_t f = 0u; f < GX_FONT_TIERS; ++f) {
    uint16_t scale_q8 = 256u;
    const MpxFontFace *face =
        mpx_font_atlas_select(k_probe_px[f], 1u, &scale_q8);
    (void)scale_q8;
    for (size_t gi = 0u; gi < MPX_FONT_GLYPH_COUNT; ++gi) {
      const MpxFontGlyph *g = &face->glyphs[gi];
      if (g->width == 0u || g->height == 0u) {
        continue;
      }
      if (pen_x + (uint32_t)g->width + 1u >= GX_FONT_TEX_W) {
        pen_x = 1u;
        pen_y += row_h + 1u;
        row_h = 0u;
      }
      if (pen_y + (uint32_t)g->height + 1u >= GX_FONT_TEX_H) {
        continue;
      }
      const uint8_t *src = alpha_src + g->offset;
      for (uint32_t gy = 0u; gy < g->height; ++gy) {
        for (uint32_t gx = 0u; gx < g->width; ++gx) {
          gx_i8_set_pixel(g_font_i8_sheet, GX_FONT_TEX_W, pen_x + gx,
                          pen_y + gy, src[(size_t)gy * g->width + gx]);
        }
      }
      g_font_uvs[f][gi].u0 = (float)pen_x / (float)GX_FONT_TEX_W;
      g_font_uvs[f][gi].v0 = (float)pen_y / (float)GX_FONT_TEX_H;
      g_font_uvs[f][gi].u1 =
          (float)(pen_x + (uint32_t)g->width) / (float)GX_FONT_TEX_W;
      g_font_uvs[f][gi].v1 =
          (float)(pen_y + (uint32_t)g->height) / (float)GX_FONT_TEX_H;
      g_font_uvs[f][gi].valid = true;

      pen_x += (uint32_t)g->width + 1u;
      if ((uint32_t)g->height > row_h) {
        row_h = g->height;
      }
    }
  }

  DCFlushRange(g_font_i8_sheet, sizeof(g_font_i8_sheet));
  GX_InitTexObj(&g_font_tex, g_font_i8_sheet, GX_FONT_TEX_W, GX_FONT_TEX_H,
                GX_TF_I8, GX_CLAMP, GX_CLAMP, GX_FALSE);
  GX_InitTexObjFilterMode(&g_font_tex, GX_LINEAR, GX_LINEAR);
  GX_InvalidateTexAll();
  g_font_ready = true;
}

static void gx_emit_gradient_quad(MpxRect r, MpxColor tl, MpxColor tr,
                                  MpxColor bl, MpxColor br) {
  if (r.w <= 0 || r.h <= 0) {
    return;
  }
  GX_SetNumChans(1);
  GX_SetNumTexGens(0);
  GX_SetNumTevStages(1);
  GX_SetTevOp(GX_TEVSTAGE0, GX_PASSCLR);
  GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLOR0A0);
  GX_ClearVtxDesc();
  GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
  GX_SetVtxDesc(GX_VA_CLR0, GX_DIRECT);

  GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
  GX_Position2s16(r.x, r.y);
  GX_Color4u8((uint8_t)((tl >> 24) & 0xFFu), (uint8_t)((tl >> 16) & 0xFFu),
              (uint8_t)((tl >> 8) & 0xFFu), (uint8_t)(tl & 0xFFu));
  GX_Position2s16((int16_t)(r.x + r.w), r.y);
  GX_Color4u8((uint8_t)((tr >> 24) & 0xFFu), (uint8_t)((tr >> 16) & 0xFFu),
              (uint8_t)((tr >> 8) & 0xFFu), (uint8_t)(tr & 0xFFu));
  GX_Position2s16((int16_t)(r.x + r.w), (int16_t)(r.y + r.h));
  GX_Color4u8((uint8_t)((br >> 24) & 0xFFu), (uint8_t)((br >> 16) & 0xFFu),
              (uint8_t)((br >> 8) & 0xFFu), (uint8_t)(br & 0xFFu));
  GX_Position2s16(r.x, (int16_t)(r.y + r.h));
  GX_Color4u8((uint8_t)((bl >> 24) & 0xFFu), (uint8_t)((bl >> 16) & 0xFFu),
              (uint8_t)((bl >> 8) & 0xFFu), (uint8_t)(bl & 0xFFu));
  GX_End();
}

static void gx_emit_solid_quad(MpxRect r, MpxColor rgba) {
  if ((rgba & 0xFFu) == 0u) {
    return;
  }
  gx_emit_gradient_quad(r, rgba, rgba, rgba, rgba);
}

static void gx_emit_rect_with_border(MpxRect r, MpxColor fill, MpxColor border,
                                     uint8_t stroke_px) {
  if (stroke_px == 0u || (border & 0xFFu) == 0u) {
    gx_emit_solid_quad(r, fill);
    return;
  }
  int16_t s = (int16_t)stroke_px;
  if (r.w <= s * 2 || r.h <= s * 2) {
    gx_emit_solid_quad(r, border);
    return;
  }
  MpxRect inner = {(int16_t)(r.x + s), (int16_t)(r.y + s),
                   (int16_t)(r.w - s * 2), (int16_t)(r.h - s * 2)};
  gx_emit_solid_quad(inner, fill);

  MpxRect top = {r.x, r.y, r.w, s};
  MpxRect bot = {r.x, (int16_t)(r.y + r.h - s), r.w, s};
  MpxRect left = {r.x, (int16_t)(r.y + s), s, (int16_t)(r.h - s * 2)};
  MpxRect right = {(int16_t)(r.x + r.w - s), (int16_t)(r.y + s), s,
                   (int16_t)(r.h - s * 2)};
  gx_emit_solid_quad(top, border);
  gx_emit_solid_quad(bot, border);
  gx_emit_solid_quad(left, border);
  gx_emit_solid_quad(right, border);
}

enum { GX_ART_COUNT = sizeof(gx_posters) / sizeof(gx_posters[0]) };
static GXTexObj g_posters[GX_ART_COUNT], g_backdrops[GX_ART_COUNT];
static GXTexObj g_uploaded_tex[MPX_GX_MAX_TEXTURES];
_Static_assert(sizeof(gx_posters) + sizeof(gx_backdrops) + sizeof(g_uploads)
               <= 7 * 1024 * 1024, "GX artwork exceeds its MEM1 budget");

static void gx_init_image(GXTexObj *tex, void *data, uint16_t w, uint16_t h,
                          uint32_t format) {
  GX_InitTexObj(tex, data, w, h, format, GX_CLAMP, GX_CLAMP, GX_FALSE);
  GX_InitTexObjFilterMode(tex, GX_LINEAR, GX_LINEAR);
}

static void gx_init_cinema(void) {
  DCFlushRange(gx_posters, sizeof(gx_posters));
  DCFlushRange(gx_backdrops, sizeof(gx_backdrops));
  for (size_t i = 0; i < GX_ART_COUNT; ++i) {
    gx_init_image(&g_posters[i], gx_posters[i], gx_posters_W, gx_posters_H,
                  GX_TF_RGB565);
    gx_init_image(&g_backdrops[i], gx_backdrops[i], gx_backdrops_W,
                  gx_backdrops_H, GX_TF_RGB565);
  }
  GX_InvalidateTexAll();
}

static GXTexObj *gx_find_texture(const MpxGxContext *ctx, uint32_t id) {
  for (size_t i = 0; i < MPX_GX_MAX_TEXTURES; ++i) {
    if (ctx->textures[i].in_use && ctx->textures[i].texture_id == id) {
      return &g_uploaded_tex[i];
    }
  }
  /* Demo IDs are shelf * 100 + item, with 1000 added for hero art. */
  uint32_t base = id % 1000u;
  uint32_t shelf = base / 100u;
  uint32_t item = base % 100u;
  if (id >= 2000 || shelf == 0 || shelf > GX_ART_COUNT / 6 || item == 0 || item > 6) {
    return NULL;
  }
  size_t index = (shelf - 1) * 6 + item - 1;
  return id >= 1000u ? &g_backdrops[index] : &g_posters[index];
}

static void gx_emit_cinema_texture_quad(const MpxGxContext *ctx,
                                         const MpxDrawCmd *cmd) {
  GXTexObj *tex = gx_find_texture(ctx, cmd->data.texture_quad.texture_id);
  if (tex == NULL) {
    return;
  }
  GX_LoadTexObj(tex, GX_TEXMAP0);
  GX_SetNumChans(1);
  GX_SetNumTexGens(1);
  GX_SetTexCoordGen(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
  GX_SetNumTevStages(1);
  GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0);
  GX_SetTevOp(GX_TEVSTAGE0, GX_MODULATE);
  GX_ClearVtxDesc();
  GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
  GX_SetVtxDesc(GX_VA_CLR0, GX_DIRECT);
  GX_SetVtxDesc(GX_VA_TEX0, GX_DIRECT);

  MpxRect r = cmd->rect;
  float u0 = cmd->data.texture_quad.u0_q12 / 4096.0f;
  float v0 = cmd->data.texture_quad.v0_q12 / 4096.0f;
  float u1 = cmd->data.texture_quad.u1_q12 / 4096.0f;
  float v1 = cmd->data.texture_quad.v1_q12 / 4096.0f;
  GX_Begin(GX_QUADS, GX_VTXFMT2, 4);
  GX_Position2s16(r.x, r.y);
  GX_Color1u32(cmd->color);
  GX_TexCoord2f32(u0, v0);
  GX_Position2s16((s16)(r.x + r.w), r.y);
  GX_Color1u32(cmd->color);
  GX_TexCoord2f32(u1, v0);
  GX_Position2s16((s16)(r.x + r.w), (s16)(r.y + r.h));
  GX_Color1u32(cmd->color);
  GX_TexCoord2f32(u1, v1);
  GX_Position2s16(r.x, (s16)(r.y + r.h));
  GX_Color1u32(cmd->color);
  GX_TexCoord2f32(u0, v1);
  GX_End();
}

static void gx_emit_glyph_run(const MpxDrawList *list, const MpxDrawCmd *cmd) {
  if (!g_font_ready || cmd->data.glyph_run.text_len == 0u) {
    return;
  }
  const char *text = &list->text_arena[cmd->data.glyph_run.text_offset];
  size_t len = cmd->data.glyph_run.text_len;
  uint8_t font_px = cmd->data.glyph_run.font_size_px;
  uint8_t tier_slot = gx_font_tier_slot(font_px);

  uint16_t scale_q8 = 256u;
  const MpxFontFace *face = mpx_font_atlas_select(font_px, 1u, &scale_q8);
  (void)scale_q8;

  int32_t total_w = mpx_font_measure_text_px(text, len, font_px, 1u);
  int32_t start_x = cmd->rect.x;
  if (cmd->data.glyph_run.align == (uint8_t)MPX_ALIGN_CENTER) {
    start_x = cmd->rect.x + (cmd->rect.w - total_w) / 2;
  } else if (cmd->data.glyph_run.align == (uint8_t)MPX_ALIGN_RIGHT) {
    start_x = cmd->rect.x + cmd->rect.w - total_w;
  }
  if (start_x < cmd->rect.x) {
    start_x = cmd->rect.x;
  }

  int32_t baseline_y =
      cmd->rect.y + ((int32_t)cmd->rect.h + (int32_t)face->cap_height) / 2;
  int32_t max_x = (int32_t)cmd->rect.x + (int32_t)cmd->rect.w;
  int32_t max_y = (int32_t)cmd->rect.y + (int32_t)cmd->rect.h;

  /* First pass: count visible glyph quads for one batched GX_Begin(GX_QUADS) */
  uint16_t quad_count = 0u;
  {
    const char *p = text;
    const char *end = text + len;
    int32_t pen_x = start_x;
    while (p < end && pen_x < max_x) {
      uint32_t cp = mpx_utf8_next(&p, end);
      size_t slot = mpx_font_atlas_slot(cp);
      const MpxFontGlyph *g = &face->glyphs[slot];
      if (g->width > 0u && g->height > 0u && g_font_uvs[tier_slot][slot].valid) {
        int32_t x0 = pen_x + (int32_t)g->bearing_x;
        int32_t y0 = baseline_y + (int32_t)g->bearing_y;
        int32_t x1 = x0 + (int32_t)g->width;
        int32_t y1 = y0 + (int32_t)g->height;
        if (x1 > cmd->rect.x && x0 < max_x && y1 > cmd->rect.y && y0 < max_y) {
          quad_count++;
        }
      }
      pen_x += (int32_t)g->advance_px;
    }
  }
  if (quad_count == 0u) {
    return;
  }

  /* Configure 1-stage TEV: RGB = vertex color, Alpha = vertex alpha * I8 texel */
  GX_LoadTexObj(&g_font_tex, GX_TEXMAP0);
  GX_SetNumChans(1);
  GX_SetNumTexGens(1);
  GX_SetTexCoordGen(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
  GX_SetNumTevStages(1);
  GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0);
  GX_SetTevColorIn(GX_TEVSTAGE0, GX_CC_ZERO, GX_CC_ZERO, GX_CC_ZERO, GX_CC_RASC);
  GX_SetTevColorOp(GX_TEVSTAGE0, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE,
                   GX_TEVPREV);
  GX_SetTevAlphaIn(GX_TEVSTAGE0, GX_CA_ZERO, GX_CA_RASA, GX_CA_TEXA, GX_CA_ZERO);
  GX_SetTevAlphaOp(GX_TEVSTAGE0, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE,
                   GX_TEVPREV);

  GX_ClearVtxDesc();
  GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
  GX_SetVtxDesc(GX_VA_CLR0, GX_DIRECT);
  GX_SetVtxDesc(GX_VA_TEX0, GX_DIRECT);

  uint8_t cr = (uint8_t)((cmd->color >> 24) & 0xFFu);
  uint8_t cg = (uint8_t)((cmd->color >> 16) & 0xFFu);
  uint8_t cb = (uint8_t)((cmd->color >> 8) & 0xFFu);
  uint8_t ca = (uint8_t)(cmd->color & 0xFFu);

  GX_Begin(GX_QUADS, GX_VTXFMT2, (u16)(quad_count * 4u));
  const char *p = text;
  const char *end = text + len;
  int32_t pen_x = start_x;
  while (p < end && pen_x < max_x) {
    uint32_t cp = mpx_utf8_next(&p, end);
    size_t slot = mpx_font_atlas_slot(cp);
    const MpxFontGlyph *g = &face->glyphs[slot];
    const GxGlyphUv *uv = &g_font_uvs[tier_slot][slot];
    if (g->width > 0u && g->height > 0u && uv->valid) {
      int32_t gx0 = pen_x + (int32_t)g->bearing_x;
      int32_t gy0 = baseline_y + (int32_t)g->bearing_y;
      int32_t gx1 = gx0 + (int32_t)g->width;
      int32_t gy1 = gy0 + (int32_t)g->height;
      int32_t cx0 = gx0 < cmd->rect.x ? cmd->rect.x : gx0;
      int32_t cy0 = gy0 < cmd->rect.y ? cmd->rect.y : gy0;
      int32_t cx1 = gx1 > max_x ? max_x : gx1;
      int32_t cy1 = gy1 > max_y ? max_y : gy1;
      if (cx1 > cx0 && cy1 > cy0) {
        float inv_w = 1.0f / (float)g->width;
        float inv_h = 1.0f / (float)g->height;
        float du = uv->u1 - uv->u0;
        float dv = uv->v1 - uv->v0;
        float tu0 = uv->u0 + du * ((float)(cx0 - gx0) * inv_w);
        float tv0 = uv->v0 + dv * ((float)(cy0 - gy0) * inv_h);
        float tu1 = uv->u0 + du * ((float)(cx1 - gx0) * inv_w);
        float tv1 = uv->v0 + dv * ((float)(cy1 - gy0) * inv_h);

        GX_Position2s16((s16)cx0, (s16)cy0);
        GX_Color4u8(cr, cg, cb, ca);
        GX_TexCoord2f32(tu0, tv0);

        GX_Position2s16((s16)cx1, (s16)cy0);
        GX_Color4u8(cr, cg, cb, ca);
        GX_TexCoord2f32(tu1, tv0);

        GX_Position2s16((s16)cx1, (s16)cy1);
        GX_Color4u8(cr, cg, cb, ca);
        GX_TexCoord2f32(tu1, tv1);

        GX_Position2s16((s16)cx0, (s16)cy1);
        GX_Color4u8(cr, cg, cb, ca);
        GX_TexCoord2f32(tu0, tv1);
      }
    }
    pen_x += (int32_t)g->advance_px;
  }
  GX_End();
}

/*
 * Clean-Room MIT 8-Stage GX TEV BT.601 YUV420p -> RGB Hardware Combiner.
 * Expects Y on GX_TEXMAP0 (GX_TF_I8), U on GX_TEXMAP1 (GX_TF_I8),
 * and V on GX_TEXMAP2 (GX_TF_I8), converting directly on the GPU rasterizer
 * with zero CPU per-pixel color conversion:
 *   Y' = 1.169 * (Y - 16/255)
 *   R  = Y' + 1.600 * (V - 0.5)
 *   G  = Y' - 0.816 * (V - 0.5) - 0.392 * (U - 0.5)
 *   B  = Y' + 2.000 * (U - 0.5)
 * TEV only preserves signed values in operand D. Accumulate at half gain
 * in D, apply the chroma center offsets, then double and clamp once.
 */
static void gx_configure_tev_yuv420_bt601(void) {
  GX_SetNumChans(0);
  /* Each map needs its own automatic texcoord scale (Y is twice U/V). */
  GX_SetNumTexGens(3);
  GX_SetTexCoordGen(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
  GX_SetTexCoordGen(GX_TEXCOORD1, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
  GX_SetTexCoordGen(GX_TEXCOORD2, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
  GX_SetNumTevStages(8);
  GX_SetTevKColor(GX_KCOLOR0, (GXColor){0, 50, 0, 255});
  GX_SetTevKColor(GX_KCOLOR1, (GXColor){204, 0, 0, 16});
  GX_SetTevKColor(GX_KCOLOR2, (GXColor){0, 104, 0, 149});
  GX_SetTevKColor(GX_KCOLOR3, (GXColor){0, 0, 255, 0});
  GX_SetTevColor(GX_TEVREG1, (GXColor){0, 77, 0, 0});
  GX_SetTevColor(GX_TEVREG2, (GXColor){102, 0, 128, 0});

  /* Stages 0-1: Y' / 2 = clamp(Y - 16) * 149 / 256. */
  GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLORNULL);
  GX_SetTevKColorSel(GX_TEVSTAGE0, GX_TEV_KCSEL_K1_A);
  GX_SetTevColorIn(GX_TEVSTAGE0, GX_CC_ZERO, GX_CC_KONST, GX_CC_ONE,
                   GX_CC_TEXC);
  GX_SetTevColorOp(GX_TEVSTAGE0, GX_TEV_SUB, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE,
                   GX_TEVREG0);
  GX_SetTevOrder(GX_TEVSTAGE1, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLORNULL);
  GX_SetTevKColorSel(GX_TEVSTAGE1, GX_TEV_KCSEL_K2_A);
  GX_SetTevColorIn(GX_TEVSTAGE1, GX_CC_ZERO, GX_CC_C0, GX_CC_KONST, GX_CC_ZERO);
  GX_SetTevColorOp(GX_TEVSTAGE1, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1,
                   GX_FALSE, GX_TEVPREV);

  /* Stages 2-5: +V red, -V green, +U blue, -U green. */
  GX_SetTevOrder(GX_TEVSTAGE2, GX_TEXCOORD2, GX_TEXMAP2, GX_COLORNULL);
  GX_SetTevOrder(GX_TEVSTAGE3, GX_TEXCOORD2, GX_TEXMAP2, GX_COLORNULL);
  GX_SetTevOrder(GX_TEVSTAGE4, GX_TEXCOORD1, GX_TEXMAP1, GX_COLORNULL);
  GX_SetTevOrder(GX_TEVSTAGE5, GX_TEXCOORD1, GX_TEXMAP1, GX_COLORNULL);
  GX_SetTevKColorSel(GX_TEVSTAGE2, GX_TEV_KCSEL_K1);
  GX_SetTevKColorSel(GX_TEVSTAGE3, GX_TEV_KCSEL_K2);
  GX_SetTevKColorSel(GX_TEVSTAGE4, GX_TEV_KCSEL_K3);
  GX_SetTevKColorSel(GX_TEVSTAGE5, GX_TEV_KCSEL_K0);
  for (u8 stage = GX_TEVSTAGE2; stage <= GX_TEVSTAGE5; ++stage) {
    GX_SetTevColorIn(stage, GX_CC_ZERO, GX_CC_TEXC, GX_CC_KONST, GX_CC_CPREV);
    GX_SetTevColorOp(stage, stage & 1 ? GX_TEV_SUB : GX_TEV_ADD, GX_TB_ZERO,
                     GX_CS_SCALE_1, GX_FALSE, GX_TEVPREV);
  }

  /* Stages 6-7: subtract the combined contribution of neutral U=V=128. */
  GX_SetTevOrder(GX_TEVSTAGE6, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLORNULL);
  GX_SetTevColorIn(GX_TEVSTAGE6, GX_CC_ZERO, GX_CC_C1, GX_CC_ONE, GX_CC_CPREV);
  GX_SetTevColorOp(GX_TEVSTAGE6, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1,
                   GX_FALSE, GX_TEVPREV);
  GX_SetTevOrder(GX_TEVSTAGE7, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLORNULL);
  GX_SetTevKAlphaSel(GX_TEVSTAGE7, GX_TEV_KASEL_K0_A);
  GX_SetTevColorIn(GX_TEVSTAGE7, GX_CC_ZERO, GX_CC_C2, GX_CC_ONE, GX_CC_CPREV);
  GX_SetTevColorOp(GX_TEVSTAGE7, GX_TEV_SUB, GX_TB_ZERO, GX_CS_SCALE_2, GX_TRUE,
                   GX_TEVPREV);
  GX_SetTevAlphaIn(GX_TEVSTAGE7, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO,
                   GX_CA_KONST);
  GX_SetTevAlphaOp(GX_TEVSTAGE7, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE,
                   GX_TEVPREV);
}

static void gx_upload_i8_plane(GXTexObj *tex, uint8_t *tiled,
                               const uint8_t *src, uint16_t stride,
                               uint16_t width, uint16_t height) {
  /* Pad storage to 8x4 tiles. GX_CLAMP uses the visible dimensions. */
  uint32_t pitch = (width + 7u) & ~7u;
  uint32_t rows = (height + 3u) & ~3u;
  for (uint32_t y = 0; y < height; ++y) {
    for (uint32_t x = 0; x < width; ++x)
      gx_i8_set_pixel(tiled, pitch, x, y, src[y * stride + x]);
  }
  DCFlushRange(tiled, pitch * rows);
  gx_init_image(tex, tiled, width, height, GX_TF_I8);
}

static void gx_emit_video_quad(MpxGxContext *ctx, MpxRect r) {
  MpxGxYuv420Frame frame = {0};
  if (!ctx->decode_hook.pull_frame ||
      ctx->decode_hook.pull_frame(ctx->decode_hook.ctx, &frame) != MPX_OK ||
      !frame.y_plane || !frame.u_plane || !frame.v_plane || frame.width < 8 ||
      frame.width > 320 || frame.height < 8 || frame.height > 240 ||
      frame.y_stride < frame.width ||
      frame.uv_stride < (frame.width + 1u) / 2u) {
    gx_emit_gradient_quad(r, UINT32_C(0x10141DFF), UINT32_C(0x283244FF),
                          UINT32_C(0x0A0A0AFF), UINT32_C(0x141820FF));
    return;
  }
  /* A second plane command in one drawlist reuses the same MEM1 storage. */
  if (ctx->submitted_video_planes)
    GX_DrawDone();
  uint16_t cw = (frame.width + 1u) / 2u, ch = (frame.height + 1u) / 2u;
  gx_upload_i8_plane(&g_yuv_tex[0], g_yuv_y, frame.y_plane, frame.y_stride,
                     frame.width, frame.height);
  gx_upload_i8_plane(&g_yuv_tex[1], g_yuv_u, frame.u_plane, frame.uv_stride, cw,
                     ch);
  gx_upload_i8_plane(&g_yuv_tex[2], g_yuv_v, frame.v_plane, frame.uv_stride, cw,
                     ch);
  GX_InvalidateTexAll();
  GX_LoadTexObj(&g_yuv_tex[0], GX_TEXMAP0);
  GX_LoadTexObj(&g_yuv_tex[1], GX_TEXMAP1);
  GX_LoadTexObj(&g_yuv_tex[2], GX_TEXMAP2);
  gx_configure_tev_yuv420_bt601();
  GX_ClearVtxDesc();
  GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
  GX_SetVtxDesc(GX_VA_TEX0, GX_DIRECT);

  GX_Begin(GX_QUADS, GX_VTXFMT1, 4);
  GX_Position2s16(r.x, r.y);
  GX_TexCoord2f32(0.0f, 0.0f);
  GX_Position2s16((int16_t)(r.x + r.w), r.y);
  GX_TexCoord2f32(1.0f, 0.0f);
  GX_Position2s16((int16_t)(r.x + r.w), (int16_t)(r.y + r.h));
  GX_TexCoord2f32(1.0f, 1.0f);
  GX_Position2s16(r.x, (int16_t)(r.y + r.h));
  GX_TexCoord2f32(0.0f, 1.0f);
  GX_End();
}
#endif

static MpxStatus gx_begin_frame(void *vctx, MpxRect *out_viewport) {
  MpxGxContext *ctx = (MpxGxContext *)vctx;
  if (ctx == NULL || out_viewport == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  out_viewport->x = 0;
  out_viewport->y = 0;
  out_viewport->w = (int16_t)ctx->fb_width;
  out_viewport->h = (int16_t)ctx->fb_height;
  ctx->submitted_quads = 0u;
  ctx->submitted_video_planes = 0u;
#if defined(__GAMECUBE__) || defined(__WII__)
  GX_SetViewport(0.0f, 0.0f, (f32)g_rmode->fbWidth, (f32)g_rmode->efbHeight,
                 0.0f, 1.0f);
  GX_SetScissor(0u, 0u, g_rmode->fbWidth, g_rmode->efbHeight);
#endif
  return MPX_OK;
}

static MpxStatus gx_submit_drawlist(void *vctx, const MpxDrawList *list) {
  MpxGxContext *ctx = (MpxGxContext *)vctx;
  if (ctx == NULL || list == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxStatus vst = mpx_drawlist_validate_safe_area(list);
  if (vst != MPX_OK) {
    return vst;
  }

#if defined(__GAMECUBE__) || defined(__WII__)
  MpxRect clip_stack[MPX_MAX_CLIP_DEPTH + 1];
  int clip_top = 0;
  clip_stack[0].x = 0;
  clip_stack[0].y = 0;
  clip_stack[0].w = (int16_t)g_rmode->fbWidth;
  clip_stack[0].h = (int16_t)g_rmode->efbHeight;
#endif

  for (uint8_t layer = 0u; layer <= 31u; ++layer) {
    for (size_t i = 0u; i < list->cmd_count; ++i) {
      const MpxDrawCmd *c = &list->cmds[i];
      if (c->layer != layer) {
        continue;
      }
      switch ((MpxDrawCmdType)c->type) {
      case MPX_DRAW_FILL_RECT:
#if defined(__GAMECUBE__) || defined(__WII__)
        gx_emit_rect_with_border(c->rect, c->color,
                                 c->data.fill_rect.border_color, c->stroke_px);
#endif
        ctx->submitted_quads += 1u;
        break;
      case MPX_DRAW_ROUND_RECT_9SLICE:
#if defined(__GAMECUBE__) || defined(__WII__)
        gx_emit_rect_with_border(c->rect, c->color,
                                 c->data.round_rect.border_color, c->stroke_px);
#endif
        ctx->submitted_quads += 1u;
        break;
      case MPX_DRAW_SHADOW_RECT:
#if defined(__GAMECUBE__) || defined(__WII__)
        /* Subtle attenuated shadow quad under elevated cards on GX */
        gx_emit_solid_quad(
            c->rect,
            (c->color & UINT32_C(0xFFFFFF00)) | ((c->color & 0xFFu) >> 2));
#endif
        ctx->submitted_quads += 1u;
        break;
      case MPX_DRAW_GRADIENT_QUAD:
#if defined(__GAMECUBE__) || defined(__WII__)
        gx_emit_gradient_quad(c->rect, c->data.gradient_quad.color_tl,
                              c->data.gradient_quad.color_tr,
                              c->data.gradient_quad.color_bl,
                              c->data.gradient_quad.color_br);
#endif
        ctx->submitted_quads += 1u;
        break;
      case MPX_DRAW_TEXTURE_QUAD:
#if defined(__GAMECUBE__) || defined(__WII__)
        gx_emit_cinema_texture_quad(ctx, c);
#endif
        ctx->submitted_quads += 1u;
        break;
      case MPX_DRAW_GLYPH_RUN:
#if defined(__GAMECUBE__) || defined(__WII__)
        gx_emit_glyph_run(list, c);
#endif
        ctx->submitted_quads += 1u;
        break;
      case MPX_DRAW_VIDEO_PLANE:
#if defined(__GAMECUBE__) || defined(__WII__)
        gx_emit_video_quad(ctx, c->rect);
#endif
        ctx->submitted_video_planes += 1u;
        ctx->submitted_quads += 1u;
        break;
      case MPX_DRAW_CLIP_PUSH:
#if defined(__GAMECUBE__) || defined(__WII__)
        if (clip_top < MPX_MAX_CLIP_DEPTH) {
          clip_stack[++clip_top] = c->rect;
          GX_SetScissor((u32)c->rect.x, (u32)c->rect.y, (u32)c->rect.w,
                        (u32)c->rect.h);
        }
#endif
        break;
      case MPX_DRAW_CLIP_POP:
#if defined(__GAMECUBE__) || defined(__WII__)
        if (clip_top > 0) {
          clip_top--;
          MpxRect cr = clip_stack[clip_top];
          GX_SetScissor((u32)cr.x, (u32)cr.y, (u32)cr.w, (u32)cr.h);
        }
#endif
        break;
      }
    }
  }
  return MPX_OK;
}

static MpxStatus gx_end_frame(void *vctx) {
  MpxGxContext *ctx = (MpxGxContext *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if defined(__GAMECUBE__) || defined(__WII__)
  GX_DrawDone();
  g_xfb_idx ^= 1u;
  GX_CopyDisp(g_xfb[g_xfb_idx], GX_TRUE);
  GX_Flush();
  VIDEO_SetNextFramebuffer(g_xfb[g_xfb_idx]);
  VIDEO_Flush();
  VIDEO_WaitVSync();
#endif
  return MPX_OK;
}

static MpxStatus gx_upload_texture(void *vctx, uint32_t texture_id,
                                   uint16_t width, uint16_t height,
                                   const uint8_t *rgba_pixels,
                                   size_t byte_len) {
  MpxGxContext *ctx = (MpxGxContext *)vctx;
  if (ctx == NULL || rgba_pixels == NULL || width == 0 || height == 0 ||
      width > 1024 || height > 1024 || byte_len != (size_t)width * height * 4u) {
    return MPX_ERR_INVALID_ARG;
  }
  size_t columns = (width + 3u) / 4u;
  size_t bytes = columns * ((height + 3u) / 4u) * 64u;
  if (bytes > GX_UPLOAD_BYTES) {
    return MPX_ERR_CAPACITY;
  }
  size_t slot = MPX_GX_MAX_TEXTURES;
  for (size_t i = 0; i < MPX_GX_MAX_TEXTURES; ++i) {
    if (ctx->textures[i].in_use && ctx->textures[i].texture_id == texture_id) {
      slot = i;
      break;
    }
    if (!ctx->textures[i].in_use && slot == MPX_GX_MAX_TEXTURES) {
      slot = i;
    }
  }
  if (slot == MPX_GX_MAX_TEXTURES) {
    return MPX_ERR_CAPACITY;
  }
  uint8_t *data = g_uploads[slot];
  memset(data, 0, bytes);
  for (size_t y = 0; y < height; ++y) {
    for (size_t x = 0; x < width; ++x) {
      const uint8_t *src = rgba_pixels + (y * width + x) * 4u;
      size_t tile = (y / 4u) * columns + x / 4u;
      uint8_t *ar = data + tile * 64u + ((y % 4u) * 4u + x % 4u) * 2u;
      ar[0] = src[3];
      ar[1] = src[0];
      ar[32] = src[1];
      ar[33] = src[2];
    }
  }
#if defined(__GAMECUBE__) || defined(__WII__)
  DCFlushRange(data, bytes);
  gx_init_image(&g_uploaded_tex[slot], data, width, height, GX_TF_RGBA8);
  GX_InvalidateTexAll();
#endif
  ctx->textures[slot] = (MpxGxTexSlot){true, texture_id, width, height, data};
  return MPX_OK;
}

static MpxStatus gx_destroy_texture(void *vctx, uint32_t texture_id) {
  MpxGxContext *ctx = (MpxGxContext *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  for (size_t i = 0u; i < MPX_GX_MAX_TEXTURES; ++i) {
    if (ctx->textures[i].in_use && ctx->textures[i].texture_id == texture_id) {
      memset(&ctx->textures[i], 0, sizeof(ctx->textures[i]));
      return MPX_OK;
    }
  }
  return MPX_ERR_NOT_FOUND;
}

static MpxStatus gx_input_poll(void *vctx, MpxInputState *out_state) {
  MpxGxContext *ctx = (MpxGxContext *)vctx;
  if (ctx == NULL || out_state == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(out_state, 0, sizeof(*out_state));
#if defined(__GAMECUBE__) || defined(__WII__)
  PAD_ScanPads();
  u16 held = PAD_ButtonsHeld(0);
  s8 sx = PAD_StickX(0);
  s8 sy = PAD_StickY(0);
  uint32_t mapped = 0u;
  if ((held & PAD_BUTTON_UP) || sy > 48) mapped |= MPX_BTN_UP;
  if ((held & PAD_BUTTON_DOWN) || sy < -48) mapped |= MPX_BTN_DOWN;
  if ((held & PAD_BUTTON_LEFT) || sx < -48) mapped |= MPX_BTN_LEFT;
  if ((held & PAD_BUTTON_RIGHT) || sx > 48) mapped |= MPX_BTN_RIGHT;
  if (held & PAD_BUTTON_A) mapped |= MPX_BTN_ACCEPT;
  if (held & PAD_BUTTON_B) mapped |= MPX_BTN_BACK;
  if (held & PAD_BUTTON_START) mapped |= MPX_BTN_PLAY_PAUSE;
  if (held & PAD_BUTTON_Y) mapped |= MPX_BTN_MENU;
  if (held & PAD_TRIGGER_L) mapped |= MPX_BTN_L1;
  if (held & PAD_TRIGGER_R) mapped |= MPX_BTN_R1;
#if defined(__WII__)
  WPAD_ScanPads();
  u32 wheld = WPAD_ButtonsHeld(0);
  if (wheld & (WPAD_BUTTON_UP | WPAD_CLASSIC_BUTTON_UP)) mapped |= MPX_BTN_UP;
  if (wheld & (WPAD_BUTTON_DOWN | WPAD_CLASSIC_BUTTON_DOWN)) mapped |= MPX_BTN_DOWN;
  if (wheld & (WPAD_BUTTON_LEFT | WPAD_CLASSIC_BUTTON_LEFT)) mapped |= MPX_BTN_LEFT;
  if (wheld & (WPAD_BUTTON_RIGHT | WPAD_CLASSIC_BUTTON_RIGHT)) mapped |= MPX_BTN_RIGHT;
  if (wheld & (WPAD_BUTTON_A | WPAD_CLASSIC_BUTTON_A)) mapped |= MPX_BTN_ACCEPT;
  if (wheld & (WPAD_BUTTON_B | WPAD_CLASSIC_BUTTON_B)) mapped |= MPX_BTN_BACK;
  if (wheld & (WPAD_BUTTON_PLUS | WPAD_CLASSIC_BUTTON_PLUS)) mapped |= MPX_BTN_PLAY_PAUSE;
  if (wheld & (WPAD_BUTTON_HOME | WPAD_CLASSIC_BUTTON_HOME)) mapped |= MPX_BTN_MENU;
#endif
  out_state->buttons_held = mapped;
  out_state->buttons_pressed = mapped & ~ctx->last_buttons_held;
  ctx->last_buttons_held = mapped;
  out_state->stick_x = (int16_t)(sx * 256);
  out_state->stick_y = (int16_t)(sy * 256);
  return MPX_OK;
#else
  return MPX_ERR_UNSUPPORTED;
#endif
}

#if defined(__GAMECUBE__) || defined(__WII__)
_Alignas(32) static int16_t g_ai_dma_buf[2][1024 * 2];
static unsigned g_ai_index;
static MpxAudioHal g_ring_audio;
static MpxPcmRingAudio *g_active_audio_ctx;

/* Reserve 1 MiB for the app and 12 MiB for code, libogc and stacks. */
_Static_assert(sizeof(gx_posters) + sizeof(gx_backdrops) + sizeof(g_uploads) +
                       sizeof(g_scanout) + sizeof(g_gx_fifo) +
                       sizeof(g_font_i8_sheet) + sizeof(g_font_uvs) +
                       MPX_FONT_ATLAS_BYTES + sizeof(g_ai_dma_buf) +
                       sizeof(g_gx_media_buf) + sizeof(g_yuv_tex) +
                       sizeof(g_yuv_y) + sizeof(g_yuv_u) + sizeof(g_yuv_v) +
#if defined(__GAMECUBE__)
                       sizeof(g_card_workarea) + sizeof(g_card_sector) +
#endif
                       sizeof(MpxGxContext) <=
                   11u * 1024u * 1024u,
               "GX static buffers exceed MEM1 budget");

/* xorshift32 requires a nonzero state. Only used for WS nonces and masks. */
static MpxStatus gx_random_bytes(uint8_t *out, size_t len) {
  static uint32_t state;
  if (out == NULL && len != 0u) {
    return MPX_ERR_INVALID_ARG;
  }
  if (state == 0u) {
    state = gettick() | 1u;
  }
  while (len > 0u) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    size_t n = len < sizeof(state) ? len : sizeof(state);
    memcpy(out, &state, n);
    out += n;
    len -= n;
  }
  return MPX_OK;
}

static void gx_ai_dma_cb(void) {
  g_ai_index ^= 1u;
  int16_t *buf = g_ai_dma_buf[g_ai_index];
  size_t frames = mpx_pcm_ring_pop(g_active_audio_ctx, buf, 1024u);
  memset(buf + frames * 2u, 0, (1024u - frames) * 2u * sizeof(*buf));
  DCFlushRange(buf, sizeof(g_ai_dma_buf[0]));
  AUDIO_InitDMA((u32)buf, sizeof(g_ai_dma_buf[0]));
}

static MpxStatus gx_audio_close(void *vctx) {
  if (vctx != NULL && g_active_audio_ctx == vctx) {
    u32 level = IRQ_Disable();
    AUDIO_StopDMA();
    AUDIO_RegisterDMACallback(NULL);
    g_active_audio_ctx = NULL;
    IRQ_Restore(level);
  }
  return g_ring_audio.close(vctx);
}

static MpxStatus gx_audio_open(void *vctx, uint32_t rate, uint8_t channels) {
  if (vctx == NULL || rate != 48000u || channels != 2u) {
    return MPX_ERR_INVALID_ARG;
  }
  if (g_active_audio_ctx != NULL) {
    gx_audio_close(g_active_audio_ctx);
  }
  MpxStatus st = g_ring_audio.open_pcm(vctx, rate, channels);
  if (st != MPX_OK) {
    return st;
  }
  AUDIO_Init(NULL);
  AUDIO_SetDSPSampleRate(AI_SAMPLERATE_48KHZ);
  g_active_audio_ctx = vctx;
  g_ai_index = 0u;
  memset(g_ai_dma_buf[0], 0, sizeof(g_ai_dma_buf[0]));
  DCFlushRange(g_ai_dma_buf[0], sizeof(g_ai_dma_buf[0]));
  AUDIO_RegisterDMACallback(gx_ai_dma_cb);
  AUDIO_InitDMA((u32)g_ai_dma_buf[0], sizeof(g_ai_dma_buf[0]));
  AUDIO_StartDMA();
  return MPX_OK;
}
#endif

#if defined(__GAMECUBE__)
/* One sector per file. MPX0, big-endian uint32 length, then the payload. */
enum { GX_CARD_HEADER = 8 };
_Static_assert(GX_CARD_HEADER + MPX_KV_VALUE_MAX <= sizeof(g_card_sector),
               "KV value must fit in one card sector");

static bool gx_card_mount(void) {
  if (CARD_Init("MPX0", "00") < 0) {
    return false;
  }
  /* EXI can still report NOCARD for a few retraces during cold boot. */
  for (unsigned attempt = 0; attempt < 30; ++attempt) {
    s32 rc = CARD_Mount(CARD_SLOTA, g_card_workarea, NULL);
    if (rc != CARD_ERROR_NOCARD && rc != CARD_ERROR_BUSY) {
      return rc == CARD_ERROR_READY;
    }
    VIDEO_WaitVSync();
  }
  return false;
}

static bool gx_card_name(const char *key, char name[CARD_FILENAMELEN + 1]) {
  if (key == NULL || *key == 0) {
    return false;
  }
  size_t n = strspn(
      key, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-");
  if (key[n] != 0 || n > CARD_FILENAMELEN - 4u) {
    return false;
  }
  memcpy(name, "mpx_", 4);
  memcpy(name + 4, key, n + 1);
  return true;
}

static MpxStatus gx_card_read(void *vctx, const char *key, uint8_t *buf,
                              size_t cap, size_t *out_len) {
  MpxGxContext *ctx = vctx;
  char name[CARD_FILENAMELEN + 1];
  if (ctx == NULL || buf == NULL || out_len == NULL ||
      !gx_card_name(key, name)) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxStorageHal *ram = &ctx->ram_storage;
  MpxStatus st = ram->read_blob(ram->ctx, key, buf, cap, out_len);
  if (st != MPX_ERR_NOT_FOUND) {
    return st;
  }
  card_file file;
  s32 rc = CARD_Open(CARD_SLOTA, name, &file);
  if (rc < 0) {
    return rc == CARD_ERROR_NOFILE ? MPX_ERR_NOT_FOUND : MPX_ERR_IO;
  }
  DCInvalidateRange(g_card_sector, sizeof(g_card_sector));
  rc = CARD_Read(&file, g_card_sector, sizeof(g_card_sector), 0);
  if (CARD_Close(&file) < 0 || rc < 0) {
    return MPX_ERR_IO;
  }
  uint32_t len;
  memcpy(&len, g_card_sector + 4, sizeof(len));
  if (memcmp(g_card_sector, "MPX0", 4) || len > MPX_KV_VALUE_MAX) {
    return MPX_ERR_PARSE;
  }
  st = ram->write_blob(ram->ctx, key, g_card_sector + GX_CARD_HEADER, len);
  return st == MPX_OK ? ram->read_blob(ram->ctx, key, buf, cap, out_len) : st;
}

static MpxStatus gx_card_write(void *vctx, const char *key, const uint8_t *data,
                               size_t len) {
  MpxGxContext *ctx = vctx;
  char name[CARD_FILENAMELEN + 1];
  if (ctx == NULL || (data == NULL && len) || !gx_card_name(key, name)) {
    return MPX_ERR_INVALID_ARG;
  }
  /* Check mirror capacity before modifying the card. Publish only on success.
   */
  size_t i = 0;
  while (i < MPX_KV_SLOTS && ctx->storage_ctx.slots[i].key[0] &&
         strcmp(ctx->storage_ctx.slots[i].key, key)) {
    ++i;
  }
  if (i == MPX_KV_SLOTS || len > MPX_KV_VALUE_MAX) {
    return MPX_ERR_CAPACITY;
  }
  card_file file;
  s32 rc = CARD_Open(CARD_SLOTA, name, &file);
  if (rc == CARD_ERROR_NOFILE) {
    rc = CARD_Create(CARD_SLOTA, name, sizeof(g_card_sector), &file);
  }
  if (rc < 0) {
    return rc == CARD_ERROR_INSSPACE || rc == CARD_ERROR_NOENT
               ? MPX_ERR_CAPACITY
               : MPX_ERR_IO;
  }
  memset(g_card_sector, 0, sizeof(g_card_sector));
  memcpy(g_card_sector, "MPX0", 4);
  uint32_t size = (uint32_t)len;
  memcpy(g_card_sector + 4, &size, sizeof(size));
  if (len) {
    memcpy(g_card_sector + GX_CARD_HEADER, data, len);
  }
  DCFlushRange(g_card_sector, sizeof(g_card_sector));
  rc = CARD_Write(&file, g_card_sector, sizeof(g_card_sector), 0);
  if (CARD_Close(&file) < 0 || rc < 0) {
    return MPX_ERR_IO;
  }
  return ctx->ram_storage.write_blob(&ctx->storage_ctx, key, data, len);
}

static MpxStatus gx_card_delete(void *vctx, const char *key) {
  MpxGxContext *ctx = vctx;
  char name[CARD_FILENAMELEN + 1];
  if (ctx == NULL || !gx_card_name(key, name)) {
    return MPX_ERR_INVALID_ARG;
  }
  s32 rc = CARD_Delete(CARD_SLOTA, name);
  if (rc < 0 && rc != CARD_ERROR_NOFILE) {
    return MPX_ERR_IO;
  }
  MpxStatus st = ctx->ram_storage.delete_blob(&ctx->storage_ctx, key);
  if (st != MPX_OK && st != MPX_ERR_NOT_FOUND) {
    return st;
  }
  return rc == CARD_ERROR_NOFILE ? MPX_ERR_NOT_FOUND : MPX_OK;
}
#endif

MpxStatus mpx_gx_hal_init_network(MpxGxContext *ctx, bool use_dhcp,
                                  int max_retries) {
  if (ctx == NULL || !ctx->initialized) {
    return MPX_ERR_INVALID_ARG;
  }
#if defined(__GAMECUBE__) || defined(__WII__)
  MpxStatus st = mpx_sock_net_init_libogc(&ctx->net_ctx, use_dhcp, max_retries,
                                          ctx->local_ip, ctx->gateway_ip);
#if defined(__WII__)
  /* The IOS socket backend only populates local_ip. Query the default route. */
  if (st == MPX_OK && use_dhcp && !ctx->gateway_ip[0]) {
    char mask[16] = {0};
    if (if_config(ctx->local_ip, mask, ctx->gateway_ip, true, max_retries) <
        0) {
      ctx->gateway_ip[0] = 0;
    }
  }
#endif
  ctx->network_ready = st == MPX_OK;
  return st;
#else
  (void)use_dhcp;
  (void)max_retries;
  memcpy(ctx->local_ip, "127.0.0.1", sizeof("127.0.0.1"));
  memcpy(ctx->gateway_ip, "127.0.0.1", sizeof("127.0.0.1"));
  ctx->network_ready = true;
  return MPX_OK;
#endif
}

MpxStatus mpx_gx_hal_step_media(MpxGxContext *ctx, uint32_t delta_ms) {
  if (ctx == NULL || !ctx->initialized) {
    return MPX_ERR_INVALID_ARG;
  }
  return mpx_player_step(&ctx->media_ctx, delta_ms);
}

MpxStatus mpx_gx_hal_init(MpxGxContext *ctx, MpxGxConsoleModel model,
                          MpxPlatformHal *out_hal) {
  if (ctx == NULL || out_hal == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(ctx, 0, sizeof(*ctx));
  memset(out_hal, 0, sizeof(*out_hal));

  ctx->model = model;
  ctx->fb_width = MPX_TIER4_LOGICAL_W;
  ctx->fb_height = MPX_TIER4_LOGICAL_H;

#if defined(__GAMECUBE__) || defined(__WII__)
  SYS_STDIO_Report(true);
  VIDEO_Init();
  PAD_Init();
#if defined(__WII__)
  WPAD_Init();
#endif
  g_rmode = VIDEO_GetPreferredMode(NULL);
  ctx->progressive_480p = (g_rmode->viTVMode & VI_PROGRESSIVE) != 0;
  if (VIDEO_GetFrameBufferSize(g_rmode) > sizeof(g_scanout[0])) {
    return MPX_ERR_CAPACITY;
  }
  DCFlushRange(g_scanout, sizeof(g_scanout));
  g_xfb[0] = MEM_K0_TO_K1(g_scanout[0]);
  g_xfb[1] = MEM_K0_TO_K1(g_scanout[1]);
  VIDEO_Configure(g_rmode);
  VIDEO_SetNextFramebuffer(g_xfb[0]);
  VIDEO_SetBlack(FALSE);
  VIDEO_Flush();
  VIDEO_WaitVSync();
  if ((g_rmode->viTVMode & VI_NON_INTERLACE) != 0) {
    VIDEO_WaitVSync();
  }

  memset(g_gx_fifo, 0, sizeof(g_gx_fifo));
  GX_Init(g_gx_fifo, sizeof(g_gx_fifo));
  GXColor bg = {(uint8_t)(MPX_COLOR_CANVAS_RGBA8 >> 24),
                (uint8_t)(MPX_COLOR_CANVAS_RGBA8 >> 16),
                (uint8_t)(MPX_COLOR_CANVAS_RGBA8 >> 8), 0xFFu};
  GX_SetCopyClear(bg, GX_MAX_Z24);
  GX_SetViewport(0.0f, 0.0f, (f32)g_rmode->fbWidth, (f32)g_rmode->efbHeight,
                 0.0f, 1.0f);
  f32 yscale = GX_GetYScaleFactor(g_rmode->efbHeight, g_rmode->xfbHeight);
  u32 xfb_h = GX_SetDispCopyYScale(yscale);
  GX_SetScissor(0u, 0u, g_rmode->fbWidth, g_rmode->efbHeight);
  GX_SetDispCopySrc(0u, 0u, g_rmode->fbWidth, g_rmode->efbHeight);
  GX_SetDispCopyDst(g_rmode->fbWidth, (u16)xfb_h);
  GX_SetCopyFilter(g_rmode->aa, g_rmode->sample_pattern, GX_TRUE,
                   g_rmode->vfilter);
  GX_SetFieldMode(g_rmode->field_rendering,
                  ((g_rmode->viHeight == 2 * g_rmode->xfbHeight) ? GX_ENABLE
                                                                 : GX_DISABLE));
  GX_SetPixelFmt(GX_PF_RGB8_Z24, GX_ZC_LINEAR);
  GX_SetCullMode(GX_CULL_NONE);
  GX_SetDispCopyGamma(GX_GM_1_0);
  GX_SetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE);
  GX_SetColorUpdate(GX_TRUE);
  GX_SetAlphaUpdate(GX_TRUE);
  GX_SetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_CLEAR);
  GX_SetChanCtrl(GX_COLOR0A0, GX_DISABLE, GX_SRC_VTX, GX_SRC_VTX, 0, GX_DF_NONE,
                 GX_AF_NONE);

  GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XY, GX_S16, 0);
  GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);

  GX_SetVtxAttrFmt(GX_VTXFMT1, GX_VA_POS, GX_POS_XY, GX_S16, 0);
  GX_SetVtxAttrFmt(GX_VTXFMT1, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);

  GX_SetVtxAttrFmt(GX_VTXFMT2, GX_VA_POS, GX_POS_XY, GX_S16, 0);
  GX_SetVtxAttrFmt(GX_VTXFMT2, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
  GX_SetVtxAttrFmt(GX_VTXFMT2, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);

  Mtx mv;
  guMtxIdentity(mv);
  GX_LoadPosMtxImm(mv, GX_PNMTX0);
  GX_SetCurrentMtx(GX_PNMTX0);

  Mtx44 ortho;
  guOrtho(ortho, 0.0f, (f32)ctx->fb_height, 0.0f, (f32)ctx->fb_width, -1.0f,
          1.0f);
  GX_LoadProjectionMtx(ortho, GX_ORTHOGRAPHIC);

  gx_init_font_atlas();
  gx_init_cinema();
  GX_CopyDisp(g_xfb[0], GX_TRUE);
  GX_Flush();
#endif

  out_hal->gfx.ctx = ctx;
  out_hal->gfx.begin_frame = gx_begin_frame;
  out_hal->gfx.submit_drawlist = gx_submit_drawlist;
  out_hal->gfx.end_frame = gx_end_frame;
  out_hal->gfx.upload_texture = gx_upload_texture;
  out_hal->gfx.destroy_texture = gx_destroy_texture;

  out_hal->input.ctx = ctx;
  out_hal->input.poll = gx_input_poll;

  MpxStatus st = mpx_sock_net_init(&ctx->net_ctx, 5000u, &out_hal->net);
  if (st != MPX_OK) {
    return st;
  }
  st = mpx_pcm_ring_init(&ctx->audio_ctx, &out_hal->audio);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
#if defined(__GAMECUBE__) || defined(__WII__)
  ctx->net_ctx.random_bytes = gx_random_bytes;
  g_ring_audio = out_hal->audio;
  out_hal->audio.open_pcm = gx_audio_open;
  out_hal->audio.close = gx_audio_close;
#endif
  st = mpx_player_init(&ctx->media_ctx, out_hal->net, &out_hal->audio,
                       g_gx_media_buf.net_buf, sizeof(g_gx_media_buf.net_buf),
                       &out_hal->media);
  if (st == MPX_OK) {
    st = mpx_kv_storage_init_ram(&ctx->storage_ctx, &out_hal->storage);
  }
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
  ctx->media = out_hal->media;
#if defined(__GAMECUBE__)
  if (gx_card_mount()) {
    ctx->card_mounted = true;
    ctx->ram_storage = out_hal->storage;
    out_hal->storage =
        (MpxStorageHal){ctx, gx_card_read, gx_card_write, gx_card_delete};
  }
#endif

  ctx->initialized = true;
  return MPX_OK;
}

MpxStatus mpx_gx_hal_attach_decoder(MpxGxContext *ctx, MpxGxDecodeHook hook) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->decode_hook = hook;
  return MPX_OK;
}

MpxStatus mpx_gx_hal_shutdown(MpxGxContext *ctx) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  if (!ctx->initialized) {
    return MPX_OK;
  }
  MpxStatus st = ctx->media.close(ctx->media.ctx);
  if (ctx->audio_ctx.open) {
    MpxStatus audio_st = ctx->media_ctx.audio.close(&ctx->audio_ctx);
    if (st == MPX_OK) {
      st = audio_st;
    }
  }
  mpx_sock_net_shutdown(&ctx->net_ctx);
  ctx->network_ready = false;
#if defined(__GAMECUBE__)
  if (ctx->card_mounted) {
    if (CARD_Unmount(CARD_SLOTA) < 0 && st == MPX_OK) {
      st = MPX_ERR_IO;
    }
    ctx->card_mounted = false;
  }
#endif
  ctx->initialized = false;
  return st;
}
