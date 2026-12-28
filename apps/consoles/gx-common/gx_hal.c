/*
 * Native GX Hardware Quad, I8 Inter Font Atlas & Clean-Room MIT TEV YUV420->RGB HAL
 * Shared by Nintendo GameCube (DOL-001) and Nintendo Wii (RVL-001).
 *
 * ZERO CPU 640x480 RGBA framebuffer rasterization: every UI primitive in
 * MpxDrawList is emitted directly as GX_QUADS vertex streams into the GPU FIFO.
 */
#include "gx_hal.h"
#include "mpx_fb_render.h"
#include "mpx_font_atlas.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <stdalign.h>
#include <stddef.h>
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
#include <ogc/isfs.h>
_Alignas(32) static uint8_t g_isfs_buf[MPX_KV_VALUE_MAX];
#endif
#include "gx_cinema.h"
#if defined(__WII__)
#include "gx_wii_pad.h"
#include <math.h>
#include <wiiuse/wpad.h>
_Static_assert(MPX_WII_2 == WPAD_BUTTON_2 && MPX_WII_UP == WPAD_BUTTON_UP &&
                   (uint32_t)MPX_WII_CLASSIC_L << 16 ==
                       WPAD_CLASSIC_BUTTON_FULL_L,
               "gx_wii_pad.h must match wpad.h");
#endif

enum { GX_FONT_TEX_W = 512, GX_FONT_TEX_H = 512, GX_CORNER_SIZE = 64 };
/* 16 by 16 cells of I4 texels, for the letters of mpx_cjk.h on screen. */
enum { GX_CJK_TEX = 512, GX_CJK_ACROSS = GX_CJK_TEX / MPX_CJK_CELL };

typedef struct GxGlyphUv {
  float u0;
  float v0;
  float u1;
  float v1;
  bool valid;
} GxGlyphUv;

_Alignas(32) static uint8_t g_gx_fifo[MPX_GX_FIFO_SIZE_BYTES];
_Alignas(32) static uint8_t g_font_i8_sheet[GX_FONT_TEX_W * GX_FONT_TEX_H];
static const MpxFontFace *g_font_faces[MPX_FONT_FACE_COUNT];
static GxGlyphUv g_font_uvs[MPX_FONT_FACE_COUNT][MPX_FONT_GLYPH_COUNT];
_Alignas(32) static uint8_t g_corner_i8_tex[GX_CORNER_SIZE * GX_CORNER_SIZE];
static GXTexObj g_corner_fill_tex;
static GXTexObj g_font_tex;
_Alignas(32) static uint8_t g_cjk_i4[GX_CJK_TEX * GX_CJK_TEX / 2];
static MpxCjkSheet g_cjk_sheet;
static GXTexObj g_cjk_tex;
static bool g_cjk_fresh; /* Texels were written since the GPU last looked. */
_Alignas(32) static uint8_t g_yuv_y[320 * 240];
_Alignas(32) static uint8_t g_yuv_u[160 * 120];
_Alignas(32) static uint8_t g_yuv_v[160 * 120];
static GXTexObj g_yuv_tex[3];
_Static_assert(MPX_DC_VIDEO_MAX_W * MPX_DC_VIDEO_MAX_H <= sizeof(g_yuv_y),
               "every picture the decoder accepts must fit its textures");

/* Two YUYV scanout buffers sized for PAL as well as NTSC. */
_Alignas(32) static uint16_t g_scanout[2][640 * 576];
static void *g_xfb[2] = {NULL, NULL};
static uint8_t g_xfb_idx = 0u;
static GXRModeObj g_rmode_storage;
static GXRModeObj *g_rmode = NULL;
static bool g_widescreen = false;
enum { GX_WIDE_W = 854, GX_WIDE_PAD = 107 };

static MpxRect gx_full_bleed_rect(const MpxGxContext *ctx,
                                  const MpxDrawCmd *cmd) {
  return g_widescreen && (cmd->flags & MPX_DRAW_FLAG_FULL_BLEED) != 0u
             ? mpx_gx_widen(cmd->rect, (int16_t)ctx->fb_width, GX_WIDE_PAD)
             : cmd->rect;
}

static void gx_set_scissor_logical(MpxRect r) {
  int32_t sx0 = r.x;
  int32_t sx1 = (int32_t)r.x + (int32_t)r.w;
  if (g_widescreen) {
    sx0 = ((sx0 + GX_WIDE_PAD) * (int32_t)g_rmode->fbWidth) / GX_WIDE_W;
    sx1 = ((sx1 + GX_WIDE_PAD) * (int32_t)g_rmode->fbWidth + GX_WIDE_W - 1) /
          GX_WIDE_W;
  }
  if (sx0 < 0) {
    sx0 = 0;
  }
  if (sx1 > (int32_t)g_rmode->fbWidth) {
    sx1 = (int32_t)g_rmode->fbWidth;
  }
  int32_t sy0 = r.y < 0 ? 0 : r.y;
  int32_t sy1 = (int32_t)r.y + (int32_t)r.h;
  if (sy1 > (int32_t)g_rmode->efbHeight) {
    sy1 = (int32_t)g_rmode->efbHeight;
  }
  if (sx1 <= sx0 || sy1 <= sy0) {
    GX_SetScissor(0u, 0u, 0u, 0u);
    return;
  }
  GX_SetScissor((u32)sx0, (u32)sy0, (u32)(sx1 - sx0), (u32)(sy1 - sy0));
}

static void gx_i8_set_pixel(uint8_t *tiled, uint32_t w, uint32_t x, uint32_t y,
                            uint8_t val) {
  uint32_t tile_x = x >> 3;
  uint32_t tile_y = y >> 2;
  uint32_t tiles_per_row = w >> 3;
  uint32_t tile_idx = tile_y * tiles_per_row + tile_x;
  uint32_t in_tile = ((y & 3u) << 3) | (x & 7u);
  tiled[(tile_idx << 5) + in_tile] = val;
}

static size_t gx_font_slot(const MpxFontFace *face) {
  size_t slot = 0;
  while (slot < MPX_FONT_FACE_COUNT && g_font_faces[slot] != NULL &&
         g_font_faces[slot] != face) {
    ++slot;
  }
  return slot;
}

/* Probe the full request domain once. Several sizes can select the same face,
 * and distinct weights can have the same nominal pixel size. */
static MpxStatus gx_init_font_atlas(void) {
  memset(g_font_faces, 0, sizeof(g_font_faces));
  const uint8_t *alpha_src = mpx_font_atlas_pixels();
  memset(g_font_i8_sheet, 0, sizeof(g_font_i8_sheet));
  memset(g_font_uvs, 0, sizeof(g_font_uvs));

  uint32_t pen_x = 1u;
  uint32_t pen_y = 1u;
  uint32_t row_h = 0u;

  for (unsigned px = 0; px <= UINT8_MAX; ++px) {
    const MpxFontFace *face = mpx_font_atlas_select((uint8_t)px, 1u, NULL);
    if (face == NULL) {
      return MPX_ERR_NOT_FOUND;
    }
    size_t f = gx_font_slot(face);
    if (f == MPX_FONT_FACE_COUNT) {
      return MPX_ERR_CAPACITY;
    }
    if (g_font_faces[f] != NULL) {
      continue;
    }
    g_font_faces[f] = face;
    for (size_t gi = 0u; gi < MPX_FONT_GLYPH_COUNT; ++gi) {
      const MpxFontGlyph *g = &face->glyphs[gi];
      if (g->width == 0u || g->height == 0u) {
        continue;
      }
      /* Each glyph owns a transparent texel on all four sides. */
      if (pen_x + g->width + 1u > GX_FONT_TEX_W) {
        pen_x = 1u;
        pen_y += row_h + 2u;
        row_h = 0u;
      }
      if (pen_y + g->height + 1u > GX_FONT_TEX_H) {
        return MPX_ERR_CAPACITY;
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

      pen_x += g->width + 2u;
      if ((uint32_t)g->height > row_h) {
        row_h = g->height;
      }
    }
  }

  DCFlushRange(g_font_i8_sheet, sizeof(g_font_i8_sheet));
  GX_InitTexObj(&g_font_tex, g_font_i8_sheet, GX_FONT_TEX_W, GX_FONT_TEX_H,
                GX_TF_I8, GX_CLAMP, GX_CLAMP, GX_FALSE);
  GX_InitTexObjFilterMode(&g_font_tex, GX_NEAR, GX_NEAR);
  memset(&g_cjk_sheet, 0, sizeof(g_cjk_sheet));
  /* A new page fills in over a few frames, and none of them is late. */
  g_cjk_sheet.most = 8u;
  GX_InitTexObj(&g_cjk_tex, g_cjk_i4, GX_CJK_TEX, GX_CJK_TEX, GX_TF_I4,
                GX_CLAMP, GX_CLAMP, GX_FALSE);
  GX_InvalidateTexAll();
  return MPX_OK;
}

static void gx_bind_alpha_mask(GXTexObj *tex) {
  /* Configure 1-stage TEV: RGB = vertex color, Alpha = vertex alpha * I8 texel
   */
  GX_LoadTexObj(tex, GX_TEXMAP0);
  GX_SetNumChans(1);
  GX_SetNumTexGens(1);
  GX_SetTexCoordGen(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
  GX_SetNumTevStages(1);
  GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0);
  GX_SetTevColorIn(GX_TEVSTAGE0, GX_CC_ZERO, GX_CC_ZERO, GX_CC_ZERO,
                   GX_CC_RASC);
  GX_SetTevColorOp(GX_TEVSTAGE0, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE,
                   GX_TEVPREV);
  GX_SetTevAlphaIn(GX_TEVSTAGE0, GX_CA_ZERO, GX_CA_RASA, GX_CA_TEXA,
                   GX_CA_ZERO);
  GX_SetTevAlphaOp(GX_TEVSTAGE0, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE,
                   GX_TEVPREV);

  GX_ClearVtxDesc();
  GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
  GX_SetVtxDesc(GX_VA_CLR0, GX_DIRECT);
  GX_SetVtxDesc(GX_VA_TEX0, GX_DIRECT);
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

static GXTexObj *gx_find_texture(const MpxGxContext *ctx, uint32_t id,
                                 uint16_t *out_w, uint16_t *out_h) {
  for (size_t i = 0; i < MPX_GX_MAX_TEXTURES; ++i) {
    if (ctx->textures[i].in_use && ctx->textures[i].texture_id == id) {
      if (out_w) {
        *out_w = ctx->textures[i].width;
      }
      if (out_h) {
        *out_h = ctx->textures[i].height;
      }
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
  if (id >= 1000u) {
    if (out_w) {
      *out_w = gx_backdrops_W;
    }
    if (out_h) {
      *out_h = gx_backdrops_H;
    }
    return &g_backdrops[index];
  }
  if (out_w) {
    *out_w = gx_posters_W;
  }
  if (out_h) {
    *out_h = gx_posters_H;
  }
  return &g_posters[index];
}

/* The circle is centered at (0,0). Keep the last row and column transparent
 * so GX_CLAMP returns zero outside the smaller circle when drawing a ring.
 * Squared distances in half-texels give a two-texel coverage ramp. */
enum { GX_RADIUS_2 = 2 * GX_CORNER_SIZE - 3 };
static void gx_init_corner(void) {
  const int inner = (GX_RADIUS_2 - 2) * (GX_RADIUS_2 - 2);
  const int outer = (GX_RADIUS_2 + 2) * (GX_RADIUS_2 + 2);
  for (int y = 0; y < GX_CORNER_SIZE; ++y) {
    for (int x = 0; x < GX_CORNER_SIZE; ++x) {
      int dx = 2 * x + 1, dy = 2 * y + 1;
      int d = dx * dx + dy * dy;
      int a = d <= inner   ? 255
              : d >= outer ? 0
                           : (outer - d) * 255 / (outer - inner);
      gx_i8_set_pixel(g_corner_i8_tex, GX_CORNER_SIZE, x, y, (uint8_t)a);
    }
  }
  DCFlushRange(g_corner_i8_tex, sizeof(g_corner_i8_tex));
  gx_init_image(&g_corner_fill_tex, g_corner_i8_tex, GX_CORNER_SIZE,
                GX_CORNER_SIZE, GX_TF_I8);
  GX_InvalidateTexAll();
}

typedef struct GxPaint {
  MpxColor tl, tr, bl, br;
  GXTexObj *image;
  float u0, v0, u1, v1;
} GxPaint;

static GxPaint gx_solid(MpxColor color) {
  return (GxPaint){.tl = color, .tr = color, .bl = color, .br = color};
}

static MpxColor gx_lerp(MpxColor a, MpxColor b, int offset, int extent) {
  if (a == b || offset == 0) {
    return a;
  }
  if (offset == extent) {
    return b;
  }
  MpxColor result = 0;
  for (unsigned shift = 0; shift < 32; shift += 8) {
    int av = (a >> shift) & 255, bv = (b >> shift) & 255;
    int v = (av * (extent - offset) + bv * offset + extent / 2) / extent;
    result |= (MpxColor)v << shift;
  }
  return result;
}

/* The second stage either samples artwork or subtracts the concentric
 * inner mask. Only the ring contributes border color, even on clear fills. */
static void gx_bind_surface(GXTexObj *image, bool ring) {
  gx_bind_alpha_mask(&g_corner_fill_tex);
  if (!image && !ring) {
    return;
  }
  GX_SetVtxDesc(GX_VA_TEX1, GX_DIRECT);
  GX_SetNumTexGens(2);
  GX_SetTexCoordGen(GX_TEXCOORD1, GX_TG_MTX2x4, GX_TG_TEX1, GX_IDENTITY);
  GX_SetNumTevStages(2);
  if (image) {
    GX_LoadTexObj(image, GX_TEXMAP1);
    GX_SetTevOrder(GX_TEVSTAGE1, GX_TEXCOORD1, GX_TEXMAP1, GX_COLOR0A0);
    GX_SetTevOp(GX_TEVSTAGE1, GX_MODULATE);
  } else {
    GX_SetTevOrder(GX_TEVSTAGE1, GX_TEXCOORD1, GX_TEXMAP0, GX_COLOR0A0);
    GX_SetTevOp(GX_TEVSTAGE1, GX_PASSCLR);
    GX_SetTevAlphaIn(GX_TEVSTAGE1, GX_CA_ZERO, GX_CA_RASA, GX_CA_TEXA,
                     GX_CA_APREV);
    GX_SetTevAlphaOp(GX_TEVSTAGE1, GX_TEV_SUB, GX_TB_ZERO, GX_CS_SCALE_1,
                     GX_TRUE, GX_TEVPREV);
  }
}

/* Coordinates are relative to the whole surface so gradient colors and
 * clipped artwork UVs agree at every shared vertex. Straight strips sample
 * the fully opaque center of the mask, and the clear edge of the hole. */
static void gx_emit_patch(MpxRect r, const GxPaint *paint, MpxRect patch,
                          uint8_t corner, float hole_scale) {
  if (patch.w <= 0 || patch.h <= 0) {
    return;
  }
  const float edge = GX_RADIUS_2 / (2.0f * GX_CORNER_SIZE);
  bool left = (corner & (MPX_CORNER_TL | MPX_CORNER_BL)) != 0;
  bool top = (corner & (MPX_CORNER_TL | MPX_CORNER_TR)) != 0;
  GX_Begin(GX_QUADS, GX_VTXFMT2, 4);
  for (int i = 0; i < 4; ++i) {
    bool right = i == 1 || i == 2;
    bool bottom = i >= 2;
    int x = patch.x + (right ? patch.w : 0);
    int y = patch.y + (bottom ? patch.h : 0);
    float u = corner && left != right ? edge : 0.0f;
    float v = corner && top != bottom ? edge : 0.0f;
    MpxColor upper = gx_lerp(paint->tl, paint->tr, x, r.w);
    MpxColor lower = gx_lerp(paint->bl, paint->br, x, r.w);
    GX_Position2s16(r.x + x, r.y + y);
    GX_Color1u32(gx_lerp(upper, lower, y, r.h));
    GX_TexCoord2f32(u, v);
    if (paint->image) {
      GX_TexCoord2f32(paint->u0 + (paint->u1 - paint->u0) * x / r.w,
                      paint->v0 + (paint->v1 - paint->v0) * y / r.h);
    } else if (hole_scale > 0.0f) {
      GX_TexCoord2f32(corner ? u * hole_scale : 1.0f,
                      corner ? v * hole_scale : 1.0f);
    }
  }
  GX_End();
}

static int gx_clamp_radius(MpxRect r, int radius) {
  int limit = (r.w < r.h ? r.w : r.h) / 2;
  return radius < limit ? radius : limit;
}

static MpxRect gx_inset(MpxRect r, int inset) {
  return (MpxRect){r.x + inset, r.y + inset, r.w - 2 * inset, r.h - 2 * inset};
}

/* A zero stroke fills the surface. Otherwise only emit the perimeter. */
static void gx_emit_surface(MpxRect r, GxPaint paint, int radius,
                            uint8_t corner_mask, int stroke) {
  if (r.w <= 0 || r.h <= 0 ||
      ((paint.tl | paint.tr | paint.bl | paint.br) & 255u) == 0) {
    return;
  }
  int rad = gx_clamp_radius(r, radius);
  int w = r.w, h = r.h;
  float hole = stroke > 0 && stroke < rad ? (float)rad / (rad - stroke) : 0.0f;
  gx_bind_surface(paint.image, hole > 0.0f);
  if (stroke == 0) {
    gx_emit_patch(r, &paint, (MpxRect){rad, 0, w - 2 * rad, h}, 0, 0);
    gx_emit_patch(r, &paint, (MpxRect){0, rad, rad, h - 2 * rad}, 0, 0);
    gx_emit_patch(r, &paint, (MpxRect){w - rad, rad, rad, h - 2 * rad}, 0, 0);
  } else {
    int s = stroke;
    int cut = rad > s ? rad : s;
    gx_emit_patch(r, &paint, (MpxRect){rad, 0, w - 2 * rad, s}, 0, hole);
    gx_emit_patch(r, &paint, (MpxRect){rad, h - s, w - 2 * rad, s}, 0, hole);
    gx_emit_patch(r, &paint, (MpxRect){0, cut, s, h - 2 * cut}, 0, hole);
    gx_emit_patch(r, &paint, (MpxRect){w - s, cut, s, h - 2 * cut}, 0, hole);
  }
  if (rad == 0) {
    return;
  }
  for (int i = 0; i < 4; ++i) {
    int x = i == 1 || i == 2 ? w - rad : 0;
    int y = i >= 2 ? h - rad : 0;
    gx_emit_patch(r, &paint, (MpxRect){x, y, rad, rad}, corner_mask & (1u << i),
                  hole);
    if (stroke > rad) {
      int gap_y = i >= 2 ? h - stroke : rad;
      gx_emit_patch(r, &paint, (MpxRect){x, gap_y, rad, stroke - rad}, 0, 0);
    }
  }
}

static void gx_emit_rect_with_border(MpxRect r, MpxColor fill, MpxColor border,
                                     uint8_t stroke_px, uint16_t radius_px) {
  int rad = gx_clamp_radius(r, radius_px);
  int s = (border & 255u) ? stroke_px : 0;
  if (2 * s >= r.w || 2 * s >= r.h) {
    gx_emit_surface(r, gx_solid(border), rad, MPX_CORNER_ALL, 0);
    return;
  }
  gx_emit_surface(gx_inset(r, s), gx_solid(fill), rad > s ? rad - s : 0,
                  MPX_CORNER_ALL, 0);
  if (s) {
    gx_emit_surface(r, gx_solid(border), rad, MPX_CORNER_ALL, s);
  }
}

static void gx_emit_shadow(const MpxDrawCmd *cmd) {
  /* The draw list has already applied the offset and expanded by spread.
   * Approximate smoothstep with nested layers, compensating for alpha that
   * earlier layers have already contributed. */
  int spread = gx_clamp_radius(cmd->rect, cmd->data.shadow_rect.spread_px);
  int steps = spread < 6 ? spread : 6;
  unsigned previous = 0;
  for (int i = 0; i <= steps; ++i) {
    int inset = steps ? i * spread / steps : 0;
    int n = steps ? 2 * steps : 1;
    int t = i == steps ? n : 2 * i + 1;
    unsigned alpha =
        (cmd->color & 255u) * t * t * (3 * n - 2 * t) / (n * n * n);
    if (alpha <= previous) {
      continue;
    }
    unsigned a =
        ((alpha - previous) * 255 + (255 - previous) / 2) / (255 - previous);
    MpxColor color = (cmd->color & UINT32_C(0xFFFFFF00)) | a;
    gx_emit_surface(gx_inset(cmd->rect, inset), gx_solid(color),
                    cmd->data.shadow_rect.radius_px + spread - inset,
                    MPX_CORNER_ALL, 0);
    previous = alpha;
  }
}

static void gx_emit_cinema_texture_quad(const MpxGxContext *ctx,
                                        const MpxDrawCmd *cmd, MpxRect rect) {
  GxPaint paint = gx_solid(cmd->color);
  uint16_t tw = 0u, th = 0u;
  paint.image =
      gx_find_texture(ctx, cmd->data.texture_quad.texture_id, &tw, &th);
  if (!paint.image) {
    return;
  }
  float clip_u0 = cmd->data.texture_quad.u0_q12 / 4096.0f;
  float clip_v0 = cmd->data.texture_quad.v0_q12 / 4096.0f;
  float clip_u1 = cmd->data.texture_quad.u1_q12 / 4096.0f;
  float clip_v1 = cmd->data.texture_quad.v1_q12 / 4096.0f;
  if (clip_u1 <= clip_u0) {
    clip_u0 = 0.0f;
    clip_u1 = 1.0f;
  }
  if (clip_v1 <= clip_v0) {
    clip_v0 = 0.0f;
    clip_v1 = 1.0f;
  }
  float cov_u0 = 0.0f, cov_u1 = 1.0f;
  float cov_v0 = 0.0f, cov_v1 = 1.0f;
  if (tw > 0u && th > 0u && rect.w > 0 && rect.h > 0) {
    float full_w = (float)rect.w / (clip_u1 - clip_u0);
    float full_h = (float)rect.h / (clip_v1 - clip_v0);
    float tex_aspect = (float)tw / (float)th;
    float box_aspect = full_w / full_h;
    if (tex_aspect > box_aspect) {
      float vis_u = box_aspect / tex_aspect;
      cov_u0 = (1.0f - vis_u) * 0.5f;
      cov_u1 = cov_u0 + vis_u;
    } else if (box_aspect > tex_aspect) {
      float vis_v = tex_aspect / box_aspect;
      bool full_bleed = (cmd->flags & MPX_DRAW_FLAG_FULL_BLEED) != 0u;
      cov_v0 = (1.0f - vis_v) * (full_bleed ? 0.20f : 0.5f);
      cov_v1 = cov_v0 + vis_v;
    }
  }
  paint.u0 = cov_u0 + (cov_u1 - cov_u0) * clip_u0;
  paint.u1 = cov_u0 + (cov_u1 - cov_u0) * clip_u1;
  paint.v0 = cov_v0 + (cov_v1 - cov_v0) * clip_v0;
  paint.v1 = cov_v0 + (cov_v1 - cov_v0) * clip_v1;
  gx_emit_surface(rect, paint, cmd->data.texture_quad.radius_px,
                  cmd->data.texture_quad.corner_mask, 0);
}

/* The cell of a letter, its texels in place. NULL leaves it to the box. */
static const MpxCjkCell *gx_cjk_cell(uint32_t cp, uint8_t font_px) {
  const MpxCjkInk *ink;
  const MpxCjkCell *cell = mpx_cjk_cell(&g_cjk_sheet, cp, font_px, &ink);
  if (cell == NULL || ink == NULL) {
    return cell;
  }
  /* I4 tiles are 8 by 8 texels in 32 bytes, so a cell is 4 rows of 4 tiles. */
  enum { TILE_ROW = GX_CJK_TEX / 8 * 32, CELL_ROW = MPX_CJK_CELL / 8 * 32 };
  const uint32_t index = (uint32_t)(cell - g_cjk_sheet.cells);
  uint8_t *base = &g_cjk_i4[index / GX_CJK_ACROSS * (MPX_CJK_CELL / 8) * TILE_ROW +
                            index % GX_CJK_ACROSS * CELL_ROW];
  for (uint32_t row = 0u; row < MPX_CJK_CELL / 8; ++row) {
    memset(base + row * TILE_ROW, 0, CELL_ROW);
  }
  for (uint32_t y = 0u; y < ink->height; ++y) {
    for (uint32_t x = 0u; x < ink->stride; ++x) {
      base[y / 8u * TILE_ROW + x / 4u * 32u + y % 8u * 4u + x % 4u] =
          ink->rows[y * ink->stride + x];
    }
  }
  for (uint32_t row = 0u; row < MPX_CJK_CELL / 8; ++row) {
    DCFlushRange(base + row * TILE_ROW, CELL_ROW);
  }
  g_cjk_fresh = true;
  return cell;
}

/* The Chinese, Japanese and Korean letters of a run, after its others. */
static void gx_emit_cjk(const MpxDrawCmd *cmd, const MpxFontFace *face,
                        uint16_t scale_q8, const char *p, const char *end,
                        int32_t pen_q8, int32_t baseline_y) {
  const uint8_t font_px = cmd->data.glyph_run.font_size_px;
  const int32_t max_x = cmd->rect.x + cmd->rect.w;
  const int32_t max_y = cmd->rect.y + cmd->rect.h;
  const uint8_t filter = g_widescreen ? GX_LINEAR : GX_NEAR;
  GX_InitTexObjFilterMode(&g_cjk_tex, filter, filter);
  if (g_cjk_fresh) {
    GX_InvalidateTexAll();
    g_cjk_fresh = false;
  }
  gx_bind_alpha_mask(&g_cjk_tex);
  while (p < end && pen_q8 < max_x * 256) {
    const uint32_t cp = mpx_utf8_next(&p, end);
    if (!mpx_cjk_has(cp)) {
      pen_q8 += face->glyphs[mpx_font_atlas_slot(cp)].advance_px * scale_q8;
      continue;
    }
    const MpxCjkCell *cell = gx_cjk_cell(cp, font_px);
    const int32_t x0 = (pen_q8 + 128) / 256 + (cell != NULL ? cell->bearing_x : 0);
    pen_q8 += 256 * mpx_cjk_advance(cp, font_px, true);
    if (cell == NULL) {
      continue;
    }
    const int32_t y0 = baseline_y + cell->bearing_y;
    const int32_t left = x0 < cmd->rect.x ? cmd->rect.x : x0;
    const int32_t top = y0 < cmd->rect.y ? cmd->rect.y : y0;
    const int32_t right = x0 + cell->width > max_x ? max_x : x0 + cell->width;
    const int32_t bottom =
        y0 + cell->height > max_y ? max_y : y0 + cell->height;
    if (left >= right || top >= bottom) {
      continue;
    }
    /* A cell of no size was left out above. */
    const uint32_t index = (uint32_t)(cell - g_cjk_sheet.cells);
    const float u = (float)(index % GX_CJK_ACROSS * MPX_CJK_CELL);
    const float v = (float)(index / GX_CJK_ACROSS * MPX_CJK_CELL);
    const float u0 = (u + (float)(left - x0)) / GX_CJK_TEX;
    const float v0 = (v + (float)(top - y0)) / GX_CJK_TEX;
    const float u1 = (u + (float)(right - x0)) / GX_CJK_TEX;
    const float v1 = (v + (float)(bottom - y0)) / GX_CJK_TEX;
    GX_Begin(GX_QUADS, GX_VTXFMT2, 4u);
    GX_Position2s16((s16)left, (s16)top);
    GX_Color1u32(cmd->color);
    GX_TexCoord2f32(u0, v0);
    GX_Position2s16((s16)right, (s16)top);
    GX_Color1u32(cmd->color);
    GX_TexCoord2f32(u1, v0);
    GX_Position2s16((s16)right, (s16)bottom);
    GX_Color1u32(cmd->color);
    GX_TexCoord2f32(u1, v1);
    GX_Position2s16((s16)left, (s16)bottom);
    GX_Color1u32(cmd->color);
    GX_TexCoord2f32(u0, v1);
    GX_End();
  }
}

/* Keep advance in Q8 until positioning each quad, matching text measurement. */
static void gx_emit_glyph_run(const MpxDrawList *list, const MpxDrawCmd *cmd) {
  size_t len = cmd->data.glyph_run.text_len;
  if (!len) {
    return;
  }
  const char *text = &list->text_arena[cmd->data.glyph_run.text_offset];
  uint8_t font_px = cmd->data.glyph_run.font_size_px;
  uint16_t scale_q8;
  const MpxFontFace *face = mpx_font_atlas_select(font_px, 1u, &scale_q8);
  size_t f = gx_font_slot(face);
  if (f == MPX_FONT_FACE_COUNT || g_font_faces[f] == NULL) {
    return;
  }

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
      cmd->rect.y + cmd->data.glyph_run.drop +
      (cmd->rect.h * 256 + face->cap_height * scale_q8 + 256) / 512;
  int32_t max_x = cmd->rect.x + cmd->rect.w;
  int32_t max_y = cmd->rect.y + cmd->rect.h;
  uint8_t filter = (scale_q8 == 256u && !g_widescreen) ? GX_NEAR : GX_LINEAR;
  GX_InitTexObjFilterMode(&g_font_tex, filter, filter);
  gx_bind_alpha_mask(&g_font_tex);

  /* Batch clipped glyphs without a separate visibility/counting pass. */
  enum { BATCH_SIZE = 32 };
  struct {
    MpxRect rect;
    float u0, v0, u1, v1;
  } batch[BATCH_SIZE];
  const char *p = text;
  const char *end = text + len;
  int32_t pen_q8 = start_x * 256;
  bool cjk = false;
  while (p < end && pen_q8 < max_x * 256) {
    unsigned count = 0;
    while (count < BATCH_SIZE && p < end && pen_q8 < max_x * 256) {
      const uint32_t cp = mpx_utf8_next(&p, end);
      size_t slot = mpx_font_atlas_slot(cp);
      if (mpx_cjk_has(cp)) {
        if (gx_cjk_cell(cp, font_px) != NULL) {
          cjk = true;
          pen_q8 += 256 * mpx_cjk_advance(cp, font_px, true);
          continue;
        }
        pen_q8 += 256 * mpx_cjk_advance(cp, font_px, true) -
                  face->glyphs[slot].advance_px * scale_q8;
      }
      const MpxFontGlyph *g = &face->glyphs[slot];
      const GxGlyphUv *uv = &g_font_uvs[f][slot];
      int32_t x = pen_q8 + g->bearing_x * scale_q8;
      int32_t y = baseline_y * 256 + g->bearing_y * scale_q8;
      pen_q8 += g->advance_px * scale_q8;
      if (!uv->valid) {
        continue;
      }
      int32_t x0 = (x + 128) >> 8;
      int32_t y0 = (y + 128) >> 8;
      int32_t x1 = (x + g->width * scale_q8 + 128) >> 8;
      int32_t y1 = (y + g->height * scale_q8 + 128) >> 8;
      int32_t left = x0 < cmd->rect.x ? cmd->rect.x : x0;
      int32_t top = y0 < cmd->rect.y ? cmd->rect.y : y0;
      int32_t right = x1 > max_x ? max_x : x1;
      int32_t bottom = y1 > max_y ? max_y : y1;
      if (left >= right || top >= bottom) {
        continue;
      }
      float du = (uv->u1 - uv->u0) / (float)(x1 - x0);
      float dv = (uv->v1 - uv->v0) / (float)(y1 - y0);
      batch[count].rect = (MpxRect){left, top, right - left, bottom - top};
      batch[count].u0 = uv->u0 + (left - x0) * du;
      batch[count].v0 = uv->v0 + (top - y0) * dv;
      batch[count].u1 = uv->u1 - (x1 - right) * du;
      batch[count].v1 = uv->v1 - (y1 - bottom) * dv;
      ++count;
    }
    if (count == 0) {
      continue;
    }
    GX_Begin(GX_QUADS, GX_VTXFMT2, (u16)(count * 4u));
    for (unsigned i = 0; i < count; ++i) {
      MpxRect r = batch[i].rect;
      GX_Position2s16(r.x, r.y);
      GX_Color1u32(cmd->color);
      GX_TexCoord2f32(batch[i].u0, batch[i].v0);
      GX_Position2s16(r.x + r.w, r.y);
      GX_Color1u32(cmd->color);
      GX_TexCoord2f32(batch[i].u1, batch[i].v0);
      GX_Position2s16(r.x + r.w, r.y + r.h);
      GX_Color1u32(cmd->color);
      GX_TexCoord2f32(batch[i].u1, batch[i].v1);
      GX_Position2s16(r.x, r.y + r.h);
      GX_Color1u32(cmd->color);
      GX_TexCoord2f32(batch[i].u0, batch[i].v1);
    }
    GX_End();
  }
  if (cjk) {
    gx_emit_cjk(cmd, face, scale_q8, text, end, start_x * 256, baseline_y);
  }
}

/* A gain of n/256 as a TEV constant, which the chip reads as c + (c >> 7). */
static u8 gx_gain(int n) { return (u8)(n > 128 ? n - 1 : n); }

/*
 * Clean-Room MIT 8-Stage GX TEV YUV420p -> RGB Hardware Combiner.
 * Expects Y on GX_TEXMAP0 (GX_TF_I8), U on GX_TEXMAP1 (GX_TF_I8),
 * and V on GX_TEXMAP2 (GX_TF_I8), converting directly on the GPU rasterizer
 * with zero CPU per-pixel color conversion, as MpxYuvGains describes.
 * TEV only preserves signed values in operand D. Accumulate at half gain
 * in D, apply the chroma center offsets, then double and clamp once. Blue takes
 * more than a constant can say, so U is added to it twice.
 */
static void gx_configure_tev_yuv420(bool bt709, bool full_range) {
  const MpxYuvGains k = mpx_yuv_gains(bt709, full_range);
  GX_SetNumChans(0);
  /* Each map needs its own automatic texcoord scale (Y is twice U/V). */
  GX_SetNumTexGens(3);
  GX_SetTexCoordGen(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
  GX_SetTexCoordGen(GX_TEXCOORD1, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
  GX_SetTexCoordGen(GX_TEXCOORD2, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
  GX_SetNumTevStages(8);
  GX_SetTevKColor(GX_KCOLOR0, (GXColor){0, gx_gain((k.gu + 1) / 2), 0, 255});
  GX_SetTevKColor(GX_KCOLOR1,
                  (GXColor){gx_gain((k.rv + 1) / 2), 0, 0, full_range ? 0 : 16});
  GX_SetTevKColor(GX_KCOLOR2, (GXColor){0, gx_gain((k.gv + 1) / 2), 0,
                                        gx_gain((k.y + 1) / 2)});
  GX_SetTevKColor(GX_KCOLOR3, (GXColor){0, 0, gx_gain((k.bu + 2) / 4), 0});
  /* What neutral U = V = 128 adds up to. */
  GX_SetTevColor(GX_TEVREG1, (GXColor){0, (u8)((k.gu + k.gv + 2) / 4), 0, 0});
  GX_SetTevColor(GX_TEVREG2, (GXColor){(u8)((k.rv + 2) / 4), 0,
                                       (u8)((k.bu + 2) / 4), 0});

  /* Stages 0-1: Y' / 2 = clamp(Y - 16) * 149 / 256, and green's offset. */
  GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLORNULL);
  GX_SetTevKColorSel(GX_TEVSTAGE0, GX_TEV_KCSEL_K1_A);
  GX_SetTevColorIn(GX_TEVSTAGE0, GX_CC_ZERO, GX_CC_KONST, GX_CC_ONE,
                   GX_CC_TEXC);
  GX_SetTevColorOp(GX_TEVSTAGE0, GX_TEV_SUB, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE,
                   GX_TEVREG0);
  GX_SetTevOrder(GX_TEVSTAGE1, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLORNULL);
  GX_SetTevKColorSel(GX_TEVSTAGE1, GX_TEV_KCSEL_K2_A);
  GX_SetTevColorIn(GX_TEVSTAGE1, GX_CC_ZERO, GX_CC_C0, GX_CC_KONST, GX_CC_C1);
  GX_SetTevColorOp(GX_TEVSTAGE1, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1,
                   GX_FALSE, GX_TEVPREV);

  /* Stages 2-6: +V red, -V green, +U blue, -U green, +U blue. */
  GX_SetTevOrder(GX_TEVSTAGE2, GX_TEXCOORD2, GX_TEXMAP2, GX_COLORNULL);
  GX_SetTevOrder(GX_TEVSTAGE3, GX_TEXCOORD2, GX_TEXMAP2, GX_COLORNULL);
  GX_SetTevOrder(GX_TEVSTAGE4, GX_TEXCOORD1, GX_TEXMAP1, GX_COLORNULL);
  GX_SetTevOrder(GX_TEVSTAGE5, GX_TEXCOORD1, GX_TEXMAP1, GX_COLORNULL);
  GX_SetTevOrder(GX_TEVSTAGE6, GX_TEXCOORD1, GX_TEXMAP1, GX_COLORNULL);
  GX_SetTevKColorSel(GX_TEVSTAGE2, GX_TEV_KCSEL_K1);
  GX_SetTevKColorSel(GX_TEVSTAGE3, GX_TEV_KCSEL_K2);
  GX_SetTevKColorSel(GX_TEVSTAGE4, GX_TEV_KCSEL_K3);
  GX_SetTevKColorSel(GX_TEVSTAGE5, GX_TEV_KCSEL_K0);
  GX_SetTevKColorSel(GX_TEVSTAGE6, GX_TEV_KCSEL_K3);
  for (u8 stage = GX_TEVSTAGE2; stage <= GX_TEVSTAGE6; ++stage) {
    GX_SetTevColorIn(stage, GX_CC_ZERO, GX_CC_TEXC, GX_CC_KONST, GX_CC_CPREV);
    GX_SetTevColorOp(stage, stage & 1 ? GX_TEV_SUB : GX_TEV_ADD, GX_TB_ZERO,
                     GX_CS_SCALE_1, GX_FALSE, GX_TEVPREV);
  }

  /* Stage 7: subtract the offsets of red and blue, and double. */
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

/* An 8x4 tile at a time. The rows and columns that pad storage to whole tiles
 * are never sampled: GX_CLAMP uses the visible size. */
static void gx_upload_i8_plane(GXTexObj *tex, uint8_t *tiled,
                               const uint8_t *src, int stride, uint16_t width,
                               uint16_t height) {
  uint8_t *out = tiled;
  for (int y = 0; y < height; y += 4) {
    for (int x = 0; x < width; x += 8) {
      const size_t take = width - x < 8 ? (size_t)(width - x) : 8u;
      for (int row = y; row < y + 4; ++row, out += 8) {
        if (row < height)
          memcpy(out, src + (ptrdiff_t)row * stride + x, take);
      }
    }
  }
  DCFlushRange(tiled, (u32)(out - tiled));
  gx_init_image(tex, tiled, width, height, GX_TF_I8);
}

/* What is being heard: sound waits in the queue, and then for the buffer of
 * 21 ms that is playing. Pictures keep to it. */
static uint64_t gx_heard_ms(const MpxGxContext *ctx) {
  const uint32_t delay = mpx_pcm_ring_delay_ms(&ctx->audio_ctx) + 21u;
  return mpx_player_heard_ms(&ctx->media_ctx, delay);
}

/* The decoded picture at its own shape, on the plane's letterbox color. */
static void gx_emit_video_quad(MpxGxContext *ctx, const MpxDrawCmd *cmd) {
  MpxRect r = gx_full_bleed_rect(ctx, cmd);
  MpxDcVideoFrame frame;
  if (ctx->decoder == NULL || ctx->media_ctx.state == MPX_PLAYER_IDLE ||
      mpx_dc_media_pull(ctx->decoder, gx_heard_ms(ctx), &frame) != MPX_OK) {
    GxPaint paint = {.tl = UINT32_C(0x10141DFF),
                     .tr = UINT32_C(0x283244FF),
                     .bl = UINT32_C(0x0A0A0AFF),
                     .br = UINT32_C(0x141820FF)};
    gx_emit_surface(r, paint, 0, 0, 0);
    return;
  }
  gx_emit_surface(r, gx_solid(cmd->data.video_plane.letterbox_color), 0, 0, 0);
  if (frame.serial != ctx->yuv_serial) {
    /* The GPU finished the last frame before it was shown, so nothing reads
     * these planes now. */
    const uint16_t cw = (frame.width + 1u) / 2u, ch = (frame.height + 1u) / 2u;
    gx_upload_i8_plane(&g_yuv_tex[0], g_yuv_y, frame.planes[0],
                       frame.strides[0], frame.width, frame.height);
    gx_upload_i8_plane(&g_yuv_tex[1], g_yuv_u, frame.planes[1],
                       frame.strides[1], cw, ch);
    gx_upload_i8_plane(&g_yuv_tex[2], g_yuv_v, frame.planes[2],
                       frame.strides[2], cw, ch);
    GX_InvalidateTexAll();
    ctx->yuv_serial = frame.serial;
    ctx->yuv_uploads++;
  }
  int32_t w = r.w, h = (int32_t)r.w * frame.aspect_h / frame.aspect_w;
  if (h > r.h) {
    h = r.h;
    w = (int32_t)r.h * frame.aspect_w / frame.aspect_h;
  }
  r = (MpxRect){(int16_t)(r.x + (r.w - w) / 2), (int16_t)(r.y + (r.h - h) / 2),
                (int16_t)w, (int16_t)h};
  GX_LoadTexObj(&g_yuv_tex[0], GX_TEXMAP0);
  GX_LoadTexObj(&g_yuv_tex[1], GX_TEXMAP1);
  GX_LoadTexObj(&g_yuv_tex[2], GX_TEXMAP2);
  gx_configure_tev_yuv420(frame.bt709, frame.full_range);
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
  ctx->yuv_quads++;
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
  /* The last frame is on screen, so only this one's letters are in use. */
  mpx_cjk_sheet_next(&g_cjk_sheet);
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
  clip_stack[0].x = g_widescreen ? (int16_t)-GX_WIDE_PAD : 0;
  clip_stack[0].y = 0;
  clip_stack[0].w =
      g_widescreen ? (int16_t)GX_WIDE_W : (int16_t)g_rmode->fbWidth;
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
        gx_emit_rect_with_border(gx_full_bleed_rect(ctx, c), c->color,
                                 c->data.fill_rect.border_color, c->stroke_px,
                                 0);
#endif
        ctx->submitted_quads += 1u;
        break;
      case MPX_DRAW_ROUND_RECT_9SLICE:
#if defined(__GAMECUBE__) || defined(__WII__)
        gx_emit_rect_with_border(c->rect, c->color,
                                 c->data.round_rect.border_color, c->stroke_px,
                                 c->data.round_rect.radius_px);
#endif
        ctx->submitted_quads += 1u;
        break;
      case MPX_DRAW_SHADOW_RECT:
#if defined(__GAMECUBE__) || defined(__WII__)
        gx_emit_shadow(c);
#endif
        ctx->submitted_quads += 1u;
        break;
      case MPX_DRAW_GRADIENT_QUAD:
#if defined(__GAMECUBE__) || defined(__WII__)
        gx_emit_surface(gx_full_bleed_rect(ctx, c),
                        (GxPaint){.tl = c->data.gradient_quad.color_tl,
                                  .tr = c->data.gradient_quad.color_tr,
                                  .bl = c->data.gradient_quad.color_bl,
                                  .br = c->data.gradient_quad.color_br},
                        c->data.gradient_quad.radius_px,
                        c->data.gradient_quad.corner_mask, 0);
#endif
        ctx->submitted_quads += 1u;
        break;
      case MPX_DRAW_TEXTURE_QUAD:
#if defined(__GAMECUBE__) || defined(__WII__)
        gx_emit_cinema_texture_quad(ctx, c, gx_full_bleed_rect(ctx, c));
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
        gx_emit_video_quad(ctx, c);
#endif
        ctx->submitted_video_planes += 1u;
        ctx->submitted_quads += 1u;
        break;
      case MPX_DRAW_CLIP_PUSH:
#if defined(__GAMECUBE__) || defined(__WII__)
        if (clip_top < MPX_MAX_CLIP_DEPTH) {
          clip_stack[++clip_top] = c->rect;
          gx_set_scissor_logical(c->rect);
        }
#endif
        break;
      case MPX_DRAW_CLIP_POP:
#if defined(__GAMECUBE__) || defined(__WII__)
        if (clip_top > 0) {
          clip_top--;
          gx_set_scissor_logical(clip_stack[clip_top]);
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
  enum { STICK = 48, TRIGGER = 100 }; /* Past the play around the center. */
  PAD_ScanPads();
  u16 held = PAD_ButtonsHeld(0);
  s8 sx = PAD_StickX(0);
  s8 sy = PAD_StickY(0);
  uint32_t mapped = 0u;
  if (held & PAD_BUTTON_UP) mapped |= MPX_BTN_UP;
  if (held & PAD_BUTTON_DOWN) mapped |= MPX_BTN_DOWN;
  if (held & PAD_BUTTON_LEFT) mapped |= MPX_BTN_LEFT;
  if (held & PAD_BUTTON_RIGHT) mapped |= MPX_BTN_RIGHT;
  if (held & PAD_BUTTON_A) mapped |= MPX_BTN_ACCEPT;
  if (held & PAD_BUTTON_B) mapped |= MPX_BTN_BACK;
  if (held & PAD_BUTTON_START) mapped |= MPX_BTN_PLAY_PAUSE;
  if (held & PAD_BUTTON_Y) mapped |= MPX_BTN_MENU;
  /* Half a press counts: the click at the bottom takes some force. */
  if (PAD_TriggerL(0) > TRIGGER) mapped |= MPX_BTN_L1;
  if (PAD_TriggerR(0) > TRIGGER) mapped |= MPX_BTN_R1;
  if (mapped != 0u || sx > STICK || sx < -STICK || sy > STICK || sy < -STICK)
    ctx->pad = MPX_PAD_GAMECUBE;
#if defined(__WII__)
  WPAD_ScanPads();
  const WPADData *remote = WPAD_Data(0);
  const MpxWiiPlugged plugged =
      remote->exp.type == WPAD_EXP_NUNCHUK   ? MPX_WII_PLUGGED_NUNCHUK
      : remote->exp.type == WPAD_EXP_CLASSIC ? MPX_WII_PLUGGED_CLASSIC
                                             : MPX_WII_PLUGGED_NONE;
  const u32 pressed = WPAD_ButtonsHeld(0);
  if (pressed != 0u)
    mapped |= mpx_wii_buttons(pressed, plugged, &ctx->pad);
  if (plugged != MPX_WII_PLUGGED_NONE) {
    const joystick_t *stick = plugged == MPX_WII_PLUGGED_NUNCHUK
                                  ? &remote->exp.nunchuk.js
                                  : &remote->exp.classic.ljs;
    const float x = 100.0f * stick->mag * sinf(stick->ang * (float)M_PI / 180.0f);
    const float y = 100.0f * stick->mag * cosf(stick->ang * (float)M_PI / 180.0f);
    if (fabsf(x) > STICK || fabsf(y) > STICK) {
      sx = (s8)(x > 100.0f ? 100.0f : x < -100.0f ? -100.0f : x);
      sy = (s8)(y > 100.0f ? 100.0f : y < -100.0f ? -100.0f : y);
      ctx->pad = plugged == MPX_WII_PLUGGED_NUNCHUK ? MPX_PAD_WII
                                                    : MPX_PAD_WII_CLASSIC;
    }
  }
#endif
#if defined(__WII__)
  /* The library smooths this, and knows where the sensor bar is. A wide screen
   * goes on beside the page's 640 columns. */
  out_state->pointing = remote->ir.valid != 0;
  out_state->pointer_x =
      (int16_t)(remote->ir.x - (g_widescreen ? GX_WIDE_PAD : 0));
  out_state->pointer_y = (int16_t)remote->ir.y;
#endif
  if (sy > STICK) mapped |= MPX_BTN_UP;
  if (sy < -STICK) mapped |= MPX_BTN_DOWN;
  if (sx < -STICK) mapped |= MPX_BTN_LEFT;
  if (sx > STICK) mapped |= MPX_BTN_RIGHT;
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
static volatile uint32_t *g_heard;

/* Reserve 4 MiB for app and codecs, 9 MiB for code, heap and stacks. */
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

static void gx_ai_dma_cb(void) {
  g_ai_index ^= 1u;
  int16_t *buf = g_ai_dma_buf[g_ai_index];
  (void)mpx_pcm_ring_play(g_active_audio_ctx, buf, 1024u);
  uint32_t heard = 0u;
  for (size_t i = 0u; i < 1024u * 2u; ++i)
    heard += buf[i] != 0;
  *g_heard += heard;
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
#elif defined(__WII__)
enum { GX_ISFS_EEXIST = -105, GX_ISFS_ENOENT = -106, GX_ISFS_NAME_MAX = 12 };

/* Wii IOS ISFS enforces a 12-character limit per path component and clears
 * /tmp on launch. Persist under /shared2/mpx/<k> (or /shared2/mpx/<k0>/<k1>
 * when len > 12 so 20-byte FNV-1a token keys fit natively). */
static bool gx_isfs_path(const char *key, char dir[ISFS_MAXPATH],
                         char path[ISFS_MAXPATH]) {
  if (key == NULL || *key == '\0') {
    return false;
  }
  size_t n = strspn(
      key, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-");
  if (key[n] != '\0' || n > GX_ISFS_NAME_MAX * 2u) {
    return false;
  }
  if (n <= GX_ISFS_NAME_MAX) {
    memcpy(dir, "/shared2/mpx", 13u);
    memcpy(path, "/shared2/mpx/", 13u);
    memcpy(path + 13u, key, n + 1u);
    return true;
  }
  size_t head = n - GX_ISFS_NAME_MAX;
  memcpy(dir, "/shared2/mpx/", 13u);
  memcpy(dir + 13u, key, head);
  dir[13u + head] = '\0';
  memcpy(path, dir, 13u + head);
  path[13u + head] = '/';
  memcpy(path + 14u + head, key + head, GX_ISFS_NAME_MAX + 1u);
  return true;
}

static MpxStatus gx_isfs_read(void *vctx, const char *key, uint8_t *buf,
                              size_t cap, size_t *out_len) {
  MpxGxContext *ctx = (MpxGxContext *)vctx;
  char dir[ISFS_MAXPATH], path[ISFS_MAXPATH];
  if (ctx == NULL || buf == NULL || out_len == NULL ||
      !gx_isfs_path(key, dir, path)) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxStorageHal *ram = &ctx->ram_storage;
  MpxStatus st = ram->read_blob(ram->ctx, key, buf, cap, out_len);
  if (st != MPX_ERR_NOT_FOUND) {
    return st;
  }
  s32 fd = ISFS_Open(path, ISFS_OPEN_READ);
  if (fd < 0) {
    return fd == GX_ISFS_ENOENT ? MPX_ERR_NOT_FOUND : MPX_ERR_IO;
  }
  DCInvalidateRange(g_isfs_buf, sizeof(g_isfs_buf));
  s32 n = ISFS_Read(fd, g_isfs_buf, (u32)sizeof(g_isfs_buf));
  (void)ISFS_Close(fd);
  if (n < 0) {
    return MPX_ERR_IO;
  }
  st = ram->write_blob(ram->ctx, key, g_isfs_buf, (size_t)n);
  return st == MPX_OK ? ram->read_blob(ram->ctx, key, buf, cap, out_len) : st;
}

static MpxStatus gx_isfs_write(void *vctx, const char *key, const uint8_t *data,
                               size_t len) {
  MpxGxContext *ctx = (MpxGxContext *)vctx;
  char dir[ISFS_MAXPATH], path[ISFS_MAXPATH];
  if (ctx == NULL || (data == NULL && len > 0u) ||
      !gx_isfs_path(key, dir, path)) {
    return MPX_ERR_INVALID_ARG;
  }
  if (len > MPX_KV_VALUE_MAX) {
    return MPX_ERR_CAPACITY;
  }
  (void)ISFS_CreateDir("/shared2/mpx", 0u, ISFS_OPEN_RW, ISFS_OPEN_RW,
                       ISFS_OPEN_RW);
  (void)ISFS_CreateDir(dir, 0u, ISFS_OPEN_RW, ISFS_OPEN_RW, ISFS_OPEN_RW);
  (void)ISFS_Delete(path);
  s32 rc = ISFS_CreateFile(path, 0u, ISFS_OPEN_RW, ISFS_OPEN_RW, ISFS_OPEN_RW);
  if (rc < 0 && rc != GX_ISFS_EEXIST) {
    return MPX_ERR_IO;
  }
  s32 fd = ISFS_Open(path, ISFS_OPEN_WRITE);
  if (fd < 0) {
    return MPX_ERR_IO;
  }
  if (len > 0u) {
    memcpy(g_isfs_buf, data, len);
    DCFlushRange(g_isfs_buf, (u32)len);
    rc = ISFS_Write(fd, g_isfs_buf, (u32)len);
  } else {
    rc = 0;
  }
  s32 cl = ISFS_Close(fd);
  if (rc < 0 || cl < 0) {
    return MPX_ERR_IO;
  }
  return ctx->ram_storage.write_blob(&ctx->storage_ctx, key, data, len);
}

static MpxStatus gx_isfs_delete(void *vctx, const char *key) {
  MpxGxContext *ctx = (MpxGxContext *)vctx;
  char dir[ISFS_MAXPATH], path[ISFS_MAXPATH];
  if (ctx == NULL || !gx_isfs_path(key, dir, path)) {
    return MPX_ERR_INVALID_ARG;
  }
  s32 rc = ISFS_Delete(path);
  if (rc < 0 && rc != GX_ISFS_ENOENT) {
    return MPX_ERR_IO;
  }
  MpxStatus st = ctx->ram_storage.delete_blob(&ctx->storage_ctx, key);
  if (st != MPX_OK && st != MPX_ERR_NOT_FOUND) {
    return st;
  }
  return rc == GX_ISFS_ENOENT ? MPX_ERR_NOT_FOUND : MPX_OK;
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
  ctx->pad = model == MPX_GX_MODEL_WII ? MPX_PAD_WII : MPX_PAD_GAMECUBE;

#if defined(__GAMECUBE__) || defined(__WII__)
  SYS_STDIO_Report(true);
  VIDEO_Init();
  PAD_Init();
#if defined(__WII__)
  WPAD_Init();
#endif
  g_rmode_storage = *VIDEO_GetPreferredMode(NULL);
  g_rmode = &g_rmode_storage;
  /* Full 704-pixel ITU-R BT.601 active scanline yields exact 4:3 (640x480)
   * on 4:3 TVs/GameCube and exact 16:9 (854x480) on widescreen Wii; our 5%
   * Tier 4 action-safe rect handles CRT overscan inside the active frame. */
  g_rmode->viWidth = 704u;
  g_rmode->viXOrigin = (VI_MAX_WIDTH_NTSC - 704u) / 2u;
  g_widescreen = false;
#if defined(__WII__)
  if (CONF_GetAspectRatio() == CONF_ASPECT_16_9) {
    g_widescreen = true;
  }
  WPAD_SetDataFormat(WPAD_CHAN_0, WPAD_FMT_BTNS_ACC_IR);
  WPAD_SetVRes(WPAD_CHAN_0, g_widescreen ? GX_WIDE_W : MPX_TIER4_LOGICAL_W,
               MPX_TIER4_LOGICAL_H);
#endif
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
  /* Tier 4 glyphs already include the CRT deflicker pass. Only filter
   * vertically when scanout actually resamples the framebuffer. */
  GX_SetCopyFilter(g_rmode->aa, g_rmode->sample_pattern,
                   xfb_h != g_rmode->efbHeight, g_rmode->vfilter);
  GX_SetFieldMode(
      g_rmode->field_rendering,
      ((g_rmode->viHeight == 2 * g_rmode->xfbHeight) ? GX_ENABLE : GX_DISABLE));
  GX_SetPixelFmt(GX_PF_RGB8_Z24, GX_ZC_LINEAR);
  GX_SetCullMode(GX_CULL_NONE);
  GX_SetDispCopyGamma(GX_GM_1_0);
  GX_SetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE);
  GX_SetColorUpdate(GX_TRUE);
  GX_SetAlphaUpdate(GX_TRUE);
  GX_SetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_CLEAR);
  GX_SetChanCtrl(GX_COLOR0A0, GX_DISABLE, GX_SRC_VTX, GX_SRC_VTX, 0, GX_DF_NONE,
                 GX_AF_NONE);

  GX_SetVtxAttrFmt(GX_VTXFMT1, GX_VA_POS, GX_POS_XY, GX_S16, 0);
  GX_SetVtxAttrFmt(GX_VTXFMT1, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);

  GX_SetVtxAttrFmt(GX_VTXFMT2, GX_VA_POS, GX_POS_XY, GX_S16, 0);
  GX_SetVtxAttrFmt(GX_VTXFMT2, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
  GX_SetVtxAttrFmt(GX_VTXFMT2, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);
  GX_SetVtxAttrFmt(GX_VTXFMT2, GX_VA_TEX1, GX_TEX_ST, GX_F32, 0);

  Mtx mv;
  guMtxIdentity(mv);
  GX_LoadPosMtxImm(mv, GX_PNMTX0);
  GX_SetCurrentMtx(GX_PNMTX0);

  Mtx44 ortho;
  if (g_widescreen) {
    guOrtho(ortho, 0.0f, (f32)ctx->fb_height, -(f32)GX_WIDE_PAD,
            (f32)(ctx->fb_width + GX_WIDE_PAD), -1.0f, 1.0f);
  } else {
    guOrtho(ortho, 0.0f, (f32)ctx->fb_height, 0.0f, (f32)ctx->fb_width, -1.0f,
            1.0f);
  }
  GX_LoadProjectionMtx(ortho, GX_ORTHOGRAPHIC);

  MpxStatus font_status = gx_init_font_atlas();
  if (font_status != MPX_OK) {
    return font_status;
  }
  gx_init_corner();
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
  g_ring_audio = out_hal->audio;
  g_heard = &ctx->heard;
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
  ctx->media_ctx.stretches_sound = true; /* gx_ai_dma_cb does. */
  ctx->media = out_hal->media;
#if defined(__GAMECUBE__)
  if (gx_card_mount()) {
    ctx->card_mounted = true;
    ctx->ram_storage = out_hal->storage;
    out_hal->storage =
        (MpxStorageHal){ctx, gx_card_read, gx_card_write, gx_card_delete};
  }
#elif defined(__WII__)
  if (ISFS_Initialize() == ISFS_OK) {
    ctx->isfs_mounted = true;
    ctx->ram_storage = out_hal->storage;
    out_hal->storage =
        (MpxStorageHal){ctx, gx_isfs_read, gx_isfs_write, gx_isfs_delete};
  }
#endif

  ctx->initialized = true;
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
#elif defined(__WII__)
  if (ctx->isfs_mounted) {
    (void)ISFS_Deinitialize();
    ctx->isfs_mounted = false;
  }
#endif
  ctx->initialized = false;
  return st;
}
