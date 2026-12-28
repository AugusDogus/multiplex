/*
 * Quad list -> GS packets. Clean-room MIT C11 implementation (zero malloc).
 */
#include "ps2_gs.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <string.h>

/* GS registers. */
enum {
  GS_PRIM = 0x00,
  GS_RGBAQ = 0x01,
  GS_UV = 0x03,
  GS_XYZ2 = 0x05,
  GS_TEX0 = 0x06,
  GS_CLAMP = 0x08,
  GS_XYZ3 = 0x0D,
  GS_AD = 0x0E,
  GS_TEX1 = 0x14,
  GS_XYOFFSET = 0x18,
  GS_PRMODECONT = 0x1A,
  GS_TEXFLUSH = 0x3F,
  GS_SCISSOR = 0x40,
  GS_ALPHA = 0x42,
  GS_DTHE = 0x45,
  GS_COLCLAMP = 0x46,
  GS_TEST = 0x47,
  GS_PABE = 0x49,
  GS_FBA = 0x4A,
  GS_FRAME = 0x4C,
  GS_ZBUF = 0x4E,
  GS_BITBLTBUF = 0x50,
  GS_TRXPOS = 0x51,
  GS_TRXREG = 0x52,
  GS_TRXDIR = 0x53,
  GS_FINISH = 0x61
};

enum {
  FORMAT_32 = 0x00,
  FORMAT_8 = 0x13,
  FORMAT_4 = 0x14,

  PRIM_STRIP = 4,
  PRIM_SPRITE = 6,
  PRIM_GOURAUD = 1 << 3,
  PRIM_TEXTURED = 1 << 4,
  PRIM_BLEND = 1 << 6,
  PRIM_TEXEL_UV = 1 << 8,

  GIF_REGLIST = 1,
  GIF_IMAGE = 2,

  BLOCKS_IN_PAGE = 32,
  ORIGIN = 1024, /* of the screen, in the GS's own 4096x4096 */
  LOOPS_MAX = 0x7FFF
};

static uint64_t bits(uint64_t value, unsigned at) { return value << at; }

static bool room(MpxPs2Gs *gs, size_t qwords) {
  /* Two are kept for the end. */
  gs->full = gs->full || gs->used + qwords + 2u > MPX_PS2_GS_WORDS ||
             gs->span_count + 3u > MPX_PS2_GS_SPANS;
  return !gs->full;
}

static void push(MpxPs2Gs *gs, uint64_t lo, uint64_t hi) {
  gs->words[gs->used++] = (MpxPs2Qword){lo, hi};
}

static uint64_t tag(size_t loops, unsigned format, unsigned registers) {
  return bits(loops, 0) | bits(format, 58) | bits(registers & 15u, 60);
}

/* Register writes, each with its address. The caller made room. */
static void set(MpxPs2Gs *gs, size_t count, const uint64_t (*writes)[2]) {
  push(gs, tag(count, 0u, 1u), GS_AD);
  for (size_t i = 0u; i < count; ++i) {
    push(gs, writes[i][1], writes[i][0]);
  }
}
#define SET(gs, writes) set(gs, sizeof(writes) / sizeof((writes)[0]), writes)

static void close_span(MpxPs2Gs *gs) {
  if (gs->used > gs->span_from) {
    gs->spans[gs->span_count++] =
        (MpxPs2GsSpan){&gs->words[gs->span_from],
                       (uint32_t)(gs->used - gs->span_from)};
    gs->span_from = gs->used;
  }
}

typedef struct Place {
  uint32_t block, width; /* of the buffer, in 64 pixels */
  unsigned format;
  uint32_t x, y;
} Place;

/* What comes before a picture of w by h in this format. */
static void open_picture(MpxPs2Gs *gs, Place to, uint32_t w, uint32_t h,
                         uint32_t qwords) {
  const uint64_t writes[][2] = {
      {GS_BITBLTBUF, bits(to.block, 32) | bits(to.width, 48) |
                         bits(to.format, 56)},
      {GS_TRXPOS, bits(to.x, 32) | bits(to.y, 48)},
      {GS_TRXREG, bits(w, 0) | bits(h, 32)},
      {GS_TRXDIR, 0u}};
  SET(gs, writes);
  push(gs, tag(qwords, GIF_IMAGE, 0u), 0u);
}

enum { PICTURE_QWORDS = 6 };

/* The picture stays where it is, and is read from there. */
static void send_picture(MpxPs2Gs *gs, Place to, uint32_t w, uint32_t h,
                         const void *pixels, uint32_t bytes) {
  const uint32_t qwords = (bytes + 15u) / 16u;
  if (room(gs, PICTURE_QWORDS)) {
    open_picture(gs, to, w, h, qwords);
    close_span(gs);
    gs->spans[gs->span_count++] = (MpxPs2GsSpan){pixels, qwords};
    gs->sent += 1u;
  }
}

void mpx_ps2_gs_init(MpxPs2Gs *gs) {
  memset(gs, 0, sizeof(*gs));
  gs->art_next = MPX_PS2_GS_ART_PAGE;
}

void mpx_ps2_gs_begin(MpxPs2Gs *gs, MpxPs2Qword *words) {
  gs->words = words;
  gs->used = gs->span_from = MPX_PS2_GS_HEAD;
  gs->span_count = gs->head_count = 0u;
  gs->full = gs->once = false;
  for (size_t i = 0u; i < MPX_DC_TEX_COUNT; ++i) {
    gs->held[i].used = gs->held[i].came = false;
  }
}

/* Textures of one byte or less name a color in a palette. Every color is white
 * at half of 255, which leaves the color of a quad as it is, and the alpha goes
 * to 128, which is one. */
static uint64_t palette_color(uint32_t alpha) {
  return UINT64_C(0x808080) | bits((alpha * 128u + 127u) / 255u, 24);
}

void mpx_ps2_gs_send_sheet(
    MpxPs2Gs *gs, const uint8_t sheet[MPX_DC_SHEET_W * MPX_DC_SHEET_H]) {
  enum { BLOCK = MPX_PS2_GS_PALETTE_PAGE * BLOCKS_IN_PAGE };
  send_picture(gs,
               (Place){MPX_PS2_GS_SHEET_PAGE * BLOCKS_IN_PAGE,
                       MPX_DC_SHEET_W / 64, FORMAT_8, 0u, 0u},
               MPX_DC_SHEET_W, MPX_DC_SHEET_H, sheet,
               MPX_DC_SHEET_W * MPX_DC_SHEET_H);
  if (!room(gs, 2u * PICTURE_QWORDS + 64u + 4u)) {
    return;
  }
  /* 256 colors as 16 rows of 16, where rows of 8 change places in a pattern. */
  open_picture(gs, (Place){BLOCK, 1u, FORMAT_32, 0u, 0u}, 16u, 16u, 64u);
  for (uint32_t at = 0u; at < 256u; at += 4u) {
    uint64_t color[4];
    for (uint32_t i = 0u; i < 4u; ++i) {
      const uint32_t n = at + i;
      color[i] = palette_color((n & ~0x18u) | (n & 8u) << 1 | (n & 16u) >> 1);
    }
    push(gs, color[0] | bits(color[1], 32), color[2] | bits(color[3], 32));
  }
  /* 16 colors as 2 rows of 8. */
  open_picture(gs, (Place){BLOCK + 4u, 1u, FORMAT_32, 0u, 0u}, 8u, 2u, 4u);
  for (uint32_t at = 0u; at < 16u; at += 4u) {
    push(gs, palette_color(at * 17u) | bits(palette_color((at + 1u) * 17u), 32),
         palette_color((at + 2u) * 17u) |
             bits(palette_color((at + 3u) * 17u), 32));
  }
}

/* The even bits of a place in a twiddled texture are its row. */
static uint32_t untwiddle(uint32_t at) {
  uint32_t out = 0u;
  for (unsigned i = 0u; i < 5u; ++i) {
    out |= (at >> (2u * i) & 1u) << i;
  }
  return out;
}

void mpx_ps2_gs_store_cell(void *ctx, uint32_t cell, const uint8_t *texels) {
  enum { QWORDS = MPX_DC_CJK_CELL_BYTES / 16 };
  MpxPs2Gs *gs = ctx;
  if (!room(gs, PICTURE_QWORDS + QWORDS)) {
    return;
  }
  open_picture(gs,
               (Place){MPX_PS2_GS_CJK_PAGE * BLOCKS_IN_PAGE,
                       MPX_DC_CJK_DIM / 64, FORMAT_4,
                       untwiddle(cell >> 1) * MPX_CJK_CELL,
                       untwiddle(cell) * MPX_CJK_CELL},
               MPX_CJK_CELL, MPX_CJK_CELL, QWORDS);
  uint64_t half[2 * QWORDS] = {0u};
  for (uint32_t i = 0u; i < MPX_CJK_CELL * MPX_CJK_CELL; ++i) {
    const uint32_t at = mpx_dc_twiddle(i % MPX_CJK_CELL, i / MPX_CJK_CELL);
    half[i / 16u] |=
        bits(texels[at / 2u] >> (at % 2u * 4u) & 15u, i % 16u * 4u);
  }
  for (size_t i = 0u; i < QWORDS; ++i) {
    push(gs, half[2u * i], half[2u * i + 1u]);
  }
}

static uint32_t log2_up(uint32_t n) {
  uint32_t out = 0u;
  while ((UINT32_C(1) << out) < n) {
    ++out;
  }
  return out;
}

/* A place among the artwork, for which the oldest makes room. */
static uint16_t take_pages(MpxPs2Gs *gs, uint16_t pages) {
  if (gs->art_next + pages > MPX_PS2_GS_PAGES) {
    gs->art_next = MPX_PS2_GS_ART_PAGE;
  }
  const uint16_t page = gs->art_next;
  gs->art_next = (uint16_t)(page + pages);
  for (size_t i = MPX_DC_TEX_ART; i < MPX_DC_TEX_VIDEO; ++i) {
    if (gs->held[i].page < gs->art_next &&
        page < gs->held[i].page + gs->held[i].pages) {
      gs->once = gs->once || (gs->held[i].used && !gs->held[i].came);
      gs->held[i].version = 0u;
    }
  }
  return page;
}

/* Makes sure that video memory holds a picture. False leaves its quads out. */
static bool hold(MpxPs2Gs *gs, uint8_t slot, const MpxPs2GsImage *image) {
  const uint32_t across = ((uint32_t)image->width + 63u) / 64u;
  const uint32_t pages = across * (((uint32_t)image->height + 31u) / 32u);
  if (image->pixels == NULL || pages == 0u ||
      pages > MPX_PS2_GS_PAGES - MPX_PS2_GS_ART_PAGE) {
    return false;
  }
  if (gs->held[slot].version == image->version) {
    gs->held[slot].used = true;
    return true;
  }
  if (!room(gs, PICTURE_QWORDS)) {
    return false;
  }
  gs->held[slot].version = 0u;
  const uint16_t page = take_pages(gs, (uint16_t)pages);
  gs->held[slot].page = page;
  gs->held[slot].pages = (uint16_t)pages;
  gs->held[slot].version = image->version;
  gs->held[slot].used = gs->held[slot].came = true;
  send_picture(gs, (Place){page * BLOCKS_IN_PAGE, across, FORMAT_32, 0u, 0u},
               image->width, image->height, image->pixels,
               (uint32_t)image->width * image->height * 4u);
  return true;
}

enum { SMOOTH = 1 | 1 << 5 | 1 << 6 };

static bool bind(MpxPs2Gs *gs, uint8_t slot, const MpxPs2GsImage *image) {
  uint64_t tex0, tex1 = 0u, clamp = 5u; /* to the edges of the texture */
  const uint64_t modulate = 0u, palette = bits(1u, 61);
  if (slot == MPX_DC_TEX_SHEET || slot == MPX_DC_TEX_CJK) {
    const bool cjk = slot == MPX_DC_TEX_CJK;
    _Static_assert(MPX_DC_SHEET_W == 512 && MPX_DC_SHEET_H == 512 &&
                       MPX_DC_CJK_DIM == 512,
                   "both letter textures are 2^9 across and down");
    /* Letters map 1:1 to pixels, unless a wide TV has the page made narrower. */
    tex1 = gs->wide ? SMOOTH : 0u;
    tex0 = bits((cjk ? MPX_PS2_GS_CJK_PAGE : MPX_PS2_GS_SHEET_PAGE) *
                    BLOCKS_IN_PAGE,
                0) |
           bits(8u, 14) | bits(cjk ? FORMAT_4 : FORMAT_8, 20) | bits(9u, 26) |
           bits(9u, 30) | bits(1u, 34) | modulate |
           bits(MPX_PS2_GS_PALETTE_PAGE * BLOCKS_IN_PAGE + (cjk ? 4u : 0u), 37) |
           palette;
  } else {
    const bool film = slot == MPX_DC_TEX_VIDEO;
    if (film ? image->width > MPX_PS2_GS_FILM_W ||
                   image->height > MPX_PS2_GS_FILM_H
             : !hold(gs, slot, image)) {
      return false;
    }
    const uint64_t page = film ? MPX_PS2_GS_FILM_PAGE : gs->held[slot].page;
    tex0 = bits(page * BLOCKS_IN_PAGE, 0) |
           bits((image->width + 63u) / 64u, 14) | bits(FORMAT_32, 20) |
           bits(log2_up(image->width), 26) | bits(log2_up(image->height), 30) |
           modulate;
    tex1 = SMOOTH;
    clamp = 10u | bits(image->width - 1u, 14) | bits(image->height - 1u, 34);
  }
  const uint64_t writes[][2] = {{GS_TEXFLUSH, 0u},
                                {GS_TEX0, tex0},
                                {GS_TEX1, tex1},
                                {GS_CLAMP, clamp}};
  if (!room(gs, 5u)) {
    return false;
  }
  SET(gs, writes);
  return true;
}

static uint64_t color_of(uint32_t argb, bool textured) {
  const uint32_t a = ((argb >> 24) * 128u + 127u) / 255u;
  uint32_t r = argb >> 16 & 255u, g = argb >> 8 & 255u, b = argb & 255u;
  if (textured) { /* 128 leaves a picture as it is. */
    r = (r + 1u) / 2u;
    g = (g + 1u) / 2u;
    b = (b + 1u) / 2u;
  }
  return r | g << 8 | b << 16 | bits(a, 24) | bits(UINT32_C(0x3F800000), 32);
}

/* A column in sixteenths of a pixel. A wide TV stretches the frame back to where
 * the quads are. The GS asks at the corner of a pixel whether it belongs to a
 * quad. Half a pixel to the left, that is its middle, or the last one of a letter
 * would lie past it, in the next letter on the sheet. */
static int32_t column(const MpxPs2Gs *gs, int32_t x) {
  return gs->wide ? ((x + MPX_WIDE_PAD) * 16 * MPX_DC_FB_WIDTH + MPX_WIDE_W / 2) /
                            MPX_WIDE_W -
                        8
                  : x * 16;
}

/* From a column in sixteenths and a line. */
static uint64_t corner(int32_t column, int32_t y) {
  return (uint64_t)(column + ORIGIN * 16) | (uint64_t)(y + ORIGIN) << 20;
}

/* How a quad is drawn. Neighbors of one kind go into one packet. */
typedef struct Kind {
  uint8_t slot;
  bool textured, flat;
} Kind;

static Kind kind_of(const MpxDcQuad *d) {
  return (Kind){d->texture,
                d->texture != MPX_DC_TEX_SHEET || d->u0 != d->u1 ||
                    d->v0 != d->v1,
                d->argb[0] == d->argb[1] && d->argb[0] == d->argb[2] &&
                    d->argb[0] == d->argb[3]};
}

static bool same_kind(Kind a, Kind b) {
  return a.textured == b.textured && a.flat == b.flat &&
         (!a.textured || a.slot == b.slot);
}

/* Register values, two to a qword. */
typedef struct List {
  MpxPs2Gs *gs;
  uint64_t half;
  bool odd;
} List;

static void put(List *l, uint64_t value) {
  if (l->odd) {
    push(l->gs, l->half, value);
  }
  l->half = value;
  l->odd = !l->odd;
}

/* Letters are white at half of 255, so their color stays whole. */
static bool halves(Kind k) {
  return k.textured && k.slot != MPX_DC_TEX_SHEET && k.slot != MPX_DC_TEX_CJK;
}

/* By way of int32_t, as the EE turns floats into wider numbers in software. */
static uint64_t sixteenths(float texels) {
  return (uint32_t)(int32_t)(texels * 16.0f + 0.5f);
}

static void put_quad(List *l, const MpxDcQuad *d, Kind k, float w, float h) {
  const int32_t x[2] = {column(l->gs, d->x0), column(l->gs, d->x1)};
  uint64_t u[2] = {0u}, v[2] = {0u};
  if (k.textured) {
    /* The GS asks at the corner of a pixel, but its middle is meant. column()
     * has seen to that across a wide TV. */
    const float u0 = d->u0 * w, u1 = d->u1 * w, v0 = d->v0 * h, v1 = d->v1 * h;
    const float du =
        l->gs->wide ? 0.0f : (u1 - u0) * 0.5f / (float)(d->x1 - d->x0);
    const float dv = (v1 - v0) * 0.5f / (float)(d->y1 - d->y0);
    u[0] = sixteenths(u0 + du);
    u[1] = sixteenths(u1 + du);
    v[0] = bits(sixteenths(v0 + dv), 16);
    v[1] = bits(sixteenths(v1 + dv), 16);
  }
  if (k.flat) {
    put(l, color_of(d->argb[0], halves(k)));
  }
  for (unsigned i = 0u; i < 4u; ++i) {
    if (k.flat && i != 0u && i != 3u) {
      continue; /* Two corners make a rectangle. */
    }
    if (!k.flat) {
      put(l, color_of(d->argb[i], halves(k)));
    }
    if (k.textured) {
      put(l, u[i & 1u] | v[i >> 1]);
    }
    put(l, corner(x[i & 1u], i > 1u ? d->y1 : d->y0));
  }
}

/* Quads of one kind, from the first of n. */
static void put_run(MpxPs2Gs *gs, const MpxDcQuad *d, size_t n, Kind k,
                    const MpxDcTexture *t) {
  /* The first two corners of a strip draw nothing, so it leaves the last one. */
  uint64_t names = 0u;
  unsigned count = 0u;
#define NAME(reg) names |= bits(reg, 4u * count++)
  if (k.flat) {
    NAME(GS_RGBAQ);
  }
  for (unsigned i = 0u; i < (k.flat ? 2u : 4u); ++i) {
    if (!k.flat) {
      NAME(GS_RGBAQ);
    }
    if (k.textured) {
      NAME(GS_UV);
    }
    NAME(!k.flat && i < 2u ? GS_XYZ3 : GS_XYZ2);
  }
#undef NAME
  const uint64_t prim =
      (k.flat ? PRIM_SPRITE : PRIM_STRIP | PRIM_GOURAUD) | PRIM_BLEND |
      (k.textured ? PRIM_TEXTURED | PRIM_TEXEL_UV : 0);
  while (n > 0u) {
    size_t now = n < LOOPS_MAX ? n : LOOPS_MAX;
    if (!room(gs, 3u + (now * count + 1u) / 2u)) {
      return;
    }
    const uint64_t writes[][2] = {{GS_PRIM, prim}};
    SET(gs, writes);
    push(gs, tag(now, GIF_REGLIST, count), names);
    List l = {.gs = gs};
    for (size_t i = 0u; i < now; ++i) {
      put_quad(&l, &d[i], k, t->tex_w, t->tex_h);
    }
    if (l.odd) {
      put(&l, 0u);
    }
    d += now;
    n -= now;
  }
}

void mpx_ps2_gs_draw(MpxPs2Gs *gs, const MpxDcQuadList *q,
                     const MpxPs2GsImage images[MPX_DC_TEX_COUNT]) {
  gs->wide = q->wide;
  uint8_t bound = MPX_DC_TEX_COUNT;
  bool usable = false;
  for (size_t i = 0u; i < q->quad_count;) {
    const Kind k = kind_of(&q->quads[i]);
    size_t end = i + 1u;
    while (end < q->quad_count && same_kind(k, kind_of(&q->quads[end]))) {
      ++end;
    }
    if (k.textured && k.slot != bound) {
      usable = bind(gs, k.slot, &images[k.slot]);
      bound = k.slot;
    }
    if (!k.textured || usable) {
      put_run(gs, &q->quads[i], end - i, k, &q->textures[k.slot]);
    }
    i = end;
  }
}

MpxStatus mpx_ps2_gs_end(MpxPs2Gs *gs) {
  /* The GS says when it has come this far. There is always room. */
  push(gs, tag(1u, 0u, 1u) | bits(1u, 15), GS_AD);
  push(gs, 0u, GS_FINISH);
  close_span(gs);
  return gs->full ? MPX_ERR_CAPACITY : MPX_OK;
}

void mpx_ps2_gs_aim(MpxPs2Gs *gs, unsigned frame, const MpxPs2GsImage *film) {
  enum { W = MPX_DC_FB_WIDTH, H = MPX_DC_FB_HEIGHT };
  const MpxColor canvas = mpx_multiplex_palette().bg_canvas;
  const uint64_t start[][2] = {
      {GS_FRAME, bits(frame * MPX_PS2_GS_FRAME_PAGES, 0) | bits(W / 64, 16)},
      {GS_ZBUF, bits(1u, 32)}, /* depth is never written, */
      {GS_TEST, bits(1u, 16) | bits(1u, 17)}, /* and always passes */
      {GS_XYOFFSET, bits(ORIGIN * 16u, 0) | bits(ORIGIN * 16u, 32)},
      {GS_SCISSOR, bits(W - 1, 16) | bits((uint64_t)H - 1u, 48)},
      {GS_PRMODECONT, 1u},
      {GS_COLCLAMP, 1u},
      {GS_DTHE, 0u},
      {GS_PABE, 0u},
      {GS_FBA, 0u},
      /* screen + (color - screen) * alpha */
      {GS_ALPHA, bits(1u, 2) | bits(1u, 6)},
      {GS_PRIM, PRIM_SPRITE},
      {GS_RGBAQ, color_of(UINT32_C(0xFF000000) | canvas >> 8, false)},
      {GS_XYZ2, corner(0, 0)},
      {GS_XYZ2, corner(W * 16, H)}};
  _Static_assert(1u + sizeof(start) / sizeof(start[0]) + PICTURE_QWORDS <=
                     MPX_PS2_GS_HEAD,
                 "the head fits");
  const size_t page_used = gs->used;
  gs->used = 0u;
  SET(gs, start);
  gs->head_count = 1u;
  if (film != NULL && film->width <= MPX_PS2_GS_FILM_W &&
      film->height <= MPX_PS2_GS_FILM_H) {
    const uint32_t qwords =
        ((uint32_t)film->width * film->height * 4u + 15u) / 16u;
    open_picture(gs,
                 (Place){MPX_PS2_GS_FILM_PAGE * BLOCKS_IN_PAGE,
                         (film->width + 63u) / 64u, FORMAT_32, 0u, 0u},
                 film->width, film->height, qwords);
    gs->head[gs->head_count++] = (MpxPs2GsSpan){film->pixels, qwords};
  }
  gs->head[0] = (MpxPs2GsSpan){gs->words, (uint32_t)gs->used};
  gs->used = page_used;
}
