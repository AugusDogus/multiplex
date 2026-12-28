/* Reads the GS packets of ps2_gs.c the way the chip does, draws them, and
 * compares every page with the software renderer. Run scripts/test-host.sh. */
#include "../ps2_gs.h"
#include "../../host-sim/scenes.h"
#include "mpx_fb_render.h"
#include "../../../../packages/tokens/generated/mpx_tokens.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = MPX_DC_FB_WIDTH, H = MPX_DC_FB_HEIGHT, VRAM = 4 * 1024 * 1024 };

/* ---- The chip ------------------------------------------------------------- */

typedef struct Vertex {
  int32_t x, y; /* 12.4, less the offset */
  int32_t u, v; /* 10.4 */
  int32_t color[4];
} Vertex;

static struct {
  uint8_t memory[VRAM];
  uint64_t reg[256];
  Vertex vertex[3];
  unsigned vertices;
  uint32_t trx_at;     /* pixels of the transfer so far */
  uint32_t trx_left;   /* image qwords the open tag still brings */
  uint32_t palette[256]; /* what the last TEX0 loaded */
  uint32_t sprites, triangles, pixels, pictures;
} gs;

/* Pixels lie in pages, and in blocks of 256 bytes in a page, as the chip's do.
 * Inside a block they are in rows, which is simpler than the chip: nothing here
 * writes a block in one format and reads it in another. */
static size_t place(uint32_t block, uint32_t width, unsigned format, uint32_t x,
                    uint32_t y, unsigned *shift) {
  assert(format == 0u || format == 0x13u || format == 0x14u);
  /* A page is 8 by 4 blocks, or 4 by 8 for 4 bits, numbered back and forth. */
  const bool four = format == 0x14u;
  const uint32_t bw = format == 0u ? 8u : four ? 32u : 16u;
  const uint32_t bh = format == 0u ? 8u : 16u;
  const uint32_t across = four ? 4u : 8u, down = four ? 8u : 4u;
  const uint32_t pages = format == 0u ? width : width / 2u;
  assert(x / (bw * across) < pages);
  const uint32_t page = y / (bh * down) * pages + x / (bw * across);
  const uint32_t bx = x / bw % across, by = y / bh % down;
  uint32_t n = 0u;
  for (unsigned i = 0u; i < 3u; ++i)
    n |= (bx >> i & 1u) << (2u * i + (four ? 1u : 0u)) |
         (by >> i & 1u) << (2u * i + (four ? 0u : 1u));
  const uint32_t at = y % bh * bw + x % bw;
  const size_t byte = (size_t)(block + page * 32u + n) * 256u +
                      (format == 0u ? at * 4u : four ? at / 2u : at);
  *shift = four ? at % 2u * 4u : 0u;
  assert(byte < VRAM);
  return byte;
}

static uint32_t peek(uint32_t block, uint32_t width, unsigned format, uint32_t x,
                     uint32_t y) {
  unsigned shift;
  const size_t at = place(block, width, format, x, y, &shift);
  uint32_t word;
  if (format != 0u)
    return format == 0x13u ? gs.memory[at] : gs.memory[at] >> shift & 15u;
  memcpy(&word, gs.memory + at, 4u);
  return word;
}

static void poke(uint32_t block, uint32_t width, unsigned format, uint32_t x,
                 uint32_t y, uint32_t value) {
  unsigned shift;
  const size_t at = place(block, width, format, x, y, &shift);
  if (format == 0x14u)
    gs.memory[at] = (uint8_t)((gs.memory[at] & ~(15u << shift)) | value << shift);
  else if (format == 0x13u)
    gs.memory[at] = (uint8_t)value;
  else
    memcpy(gs.memory + at, &value, 4u);
}

static uint32_t field(uint64_t v, unsigned at, unsigned bits) {
  return (uint32_t)(v >> at & ((UINT64_C(1) << bits) - 1u));
}

/* The texel at whole coordinates, clamped, as R, G, B, A. */
static void texel(int32_t u, int32_t v, int32_t out[4]) {
  const uint64_t t = gs.reg[0x06], c = gs.reg[0x08];
  const unsigned format = field(t, 20, 6);
  int32_t max_u = (1 << field(t, 26, 4)) - 1, max_v = (1 << field(t, 30, 4)) - 1;
  if (field(c, 0, 2) == 2u)
    max_u = (int32_t)field(c, 14, 10);
  if (field(c, 2, 2) == 2u)
    max_v = (int32_t)field(c, 34, 10);
  u = u < 0 ? 0 : u > max_u ? max_u : u;
  v = v < 0 ? 0 : v > max_v ? max_v : v;
  uint32_t word = peek(field(t, 0, 14), field(t, 14, 6), format, (uint32_t)u,
                       (uint32_t)v);
  if (format != 0u)
    word = gs.palette[word];
  for (int i = 0; i < 4; ++i)
    out[i] = (int32_t)(word >> (8 * i) & 255u);
}

static void sample(int32_t u, int32_t v, int32_t out[4]) {
  if ((gs.reg[0x14] >> 5 & 1u) == 0u) {
    texel(u >> 4, v >> 4, out);
    return;
  }
  u -= 8;
  v -= 8;
  int32_t c[4][4];
  for (int i = 0; i < 4; ++i)
    texel((u >> 4) + (i & 1), (v >> 4) + (i >> 1), c[i]);
  const int32_t s = u & 15, t = v & 15;
  for (int i = 0; i < 4; ++i)
    out[i] = (c[0][i] * (16 - s) * (16 - t) + c[1][i] * s * (16 - t) +
              c[2][i] * (16 - s) * t + c[3][i] * s * t) >>
             8;
}

static void draw_pixel(int32_t x, int32_t y, int32_t u, int32_t v,
                       const int32_t color[4]) {
  const uint64_t sc = gs.reg[0x40], frame = gs.reg[0x4C], prim = gs.reg[0x00];
  if (x < (int32_t)field(sc, 0, 11) || x > (int32_t)field(sc, 16, 11) ||
      y < (int32_t)field(sc, 32, 11) || y > (int32_t)field(sc, 48, 11))
    return;
  int32_t c[4];
  memcpy(c, color, sizeof(c));
  if ((prim >> 4 & 1u) != 0u) {
    int32_t t[4];
    sample(u, v, t);
    const bool alpha = (gs.reg[0x06] >> 34 & 1u) != 0u;
    for (int i = 0; i < 4; ++i) {
      if (i == 3 && !alpha)
        break;
      c[i] = t[i] * c[i] >> 7;
      c[i] = c[i] > 255 ? 255 : c[i];
    }
  }
  const uint32_t block = field(frame, 0, 9) * 32u, width = field(frame, 16, 6);
  if ((prim >> 6 & 1u) != 0u) {
    assert(gs.reg[0x42] == (1u << 2 | 1u << 6)); /* source over */
    const uint32_t under = peek(block, width, 0u, (uint32_t)x, (uint32_t)y);
    for (int i = 0; i < 3; ++i) {
      const int32_t d = (int32_t)(under >> (8 * i) & 255u);
      c[i] = ((c[i] - d) * c[3] >> 7) + d;
      c[i] = c[i] < 0 ? 0 : c[i] > 255 ? 255 : c[i];
    }
  }
  poke(block, width, 0u, (uint32_t)x, (uint32_t)y,
       (uint32_t)c[0] | (uint32_t)c[1] << 8 | (uint32_t)c[2] << 16 |
           (uint32_t)c[3] << 24);
  ++gs.pixels;
}

static int32_t up(int32_t v) { return (v + 15) >> 4; }

static void draw_sprite(void) {
  const Vertex *a = &gs.vertex[0], *b = &gs.vertex[1];
  assert(b->x > a->x && b->y > a->y);
  for (int32_t y = up(a->y); y < up(b->y); ++y)
    for (int32_t x = up(a->x); x < up(b->x); ++x)
      draw_pixel(x, y,
                 a->u + (int32_t)((int64_t)(b->u - a->u) * (x * 16 - a->x) /
                                  (b->x - a->x)),
                 a->v + (int32_t)((int64_t)(b->v - a->v) * (y * 16 - a->y) /
                                  (b->y - a->y)),
                 b->color);
  ++gs.sprites;
}

static int64_t edge(const Vertex *a, const Vertex *b, int32_t x, int32_t y) {
  return (int64_t)(b->x - a->x) * (y - a->y) - (int64_t)(b->y - a->y) * (x - a->x);
}

/* A pixel on an edge belongs to the triangle right of it or below it. */
static bool inside(int64_t e, const Vertex *a, const Vertex *b) {
  return e > 0 || (e == 0 && (b->y < a->y || (b->y == a->y && b->x > a->x)));
}

static void draw_triangle(void) {
  Vertex a = gs.vertex[0], b = gs.vertex[1], c = gs.vertex[2];
  int64_t area = edge(&a, &b, c.x, c.y);
  assert(area != 0);
  if (area < 0) {
    const Vertex t = b;
    b = c;
    c = t;
    area = -area;
  }
  int32_t x0 = W, y0 = H, x1 = 0, y1 = 0;
  const Vertex *all[] = {&a, &b, &c};
  for (int i = 0; i < 3; ++i) {
    x0 = all[i]->x / 16 < x0 ? all[i]->x / 16 : x0;
    y0 = all[i]->y / 16 < y0 ? all[i]->y / 16 : y0;
    x1 = all[i]->x / 16 > x1 ? all[i]->x / 16 : x1;
    y1 = all[i]->y / 16 > y1 ? all[i]->y / 16 : y1;
  }
  for (int32_t y = y0; y <= y1; ++y)
    for (int32_t x = x0; x <= x1; ++x) {
      const int64_t wa = edge(&b, &c, x * 16, y * 16),
                    wb = edge(&c, &a, x * 16, y * 16),
                    wc = edge(&a, &b, x * 16, y * 16);
      if (!inside(wa, &b, &c) || !inside(wb, &c, &a) || !inside(wc, &a, &b))
        continue;
      int32_t color[4];
      for (int i = 0; i < 4; ++i)
        color[i] = (int32_t)((a.color[i] * wa + b.color[i] * wb +
                              c.color[i] * wc) / area);
      draw_pixel(x, y, (int32_t)((a.u * wa + b.u * wb + c.u * wc) / area),
                 (int32_t)((a.v * wa + b.v * wb + c.v * wc) / area), color);
    }
  ++gs.triangles;
}

static void add_vertex(uint64_t xyz, bool kick) {
  const unsigned type = field(gs.reg[0x00], 0, 3);
  const unsigned need = type == 6u ? 2u : 3u;
  assert(type == 6u || type == 4u);
  Vertex v = {.x = (int32_t)field(xyz, 0, 16) - (int32_t)field(gs.reg[0x18], 0, 16),
              .y = (int32_t)field(xyz, 16, 16) -
                   (int32_t)field(gs.reg[0x18], 32, 16),
              .u = (int32_t)field(gs.reg[0x03], 0, 14),
              .v = (int32_t)field(gs.reg[0x03], 16, 14)};
  for (int i = 0; i < 4; ++i)
    v.color[i] = (int32_t)(gs.reg[0x01] >> (8 * i) & 255u);
  if (gs.vertices == 3u) { /* a strip goes on */
    gs.vertex[0] = gs.vertex[1];
    gs.vertex[1] = gs.vertex[2];
    gs.vertices = 2u;
  }
  gs.vertex[gs.vertices++] = v;
  if (gs.vertices < need)
    return;
  if (type == 6u) {
    if (kick)
      draw_sprite();
    gs.vertices = 0u;
  } else if (kick) {
    draw_triangle();
  }
}

static void write_register(unsigned at, uint64_t value) {
  gs.reg[at] = value;
  switch (at) {
  case 0x00: gs.vertices = 0u; break;
  case 0x05: add_vertex(value, true); break;
  case 0x0D: add_vertex(value, false); break;
  case 0x06:
    if (field(value, 61, 3) == 1u) {
      const bool eight = field(value, 20, 6) == 0x13u;
      for (uint32_t i = 0u; i < (eight ? 256u : 16u); ++i) {
        const uint32_t n = eight ? (i & ~0x18u) | (i & 8u) << 1 | (i & 16u) >> 1 : i;
        const uint32_t across = eight ? 16u : 8u;
        gs.palette[i] =
            peek(field(value, 37, 14), 1u, 0u, n % across, n / across);
      }
    }
    break;
  case 0x53: gs.trx_at = 0u; ++gs.pictures; break;
  default: break;
  }
}

static void image(const MpxPs2Qword *q) {
  const uint64_t to = gs.reg[0x50], pos = gs.reg[0x51], size = gs.reg[0x52];
  const unsigned format = field(to, 56, 6);
  const unsigned depth = format == 0u ? 32u : format == 0x13u ? 8u : 4u;
  const uint32_t w = field(size, 0, 12), h = field(size, 32, 12);
  for (unsigned bit = 0u; bit < 128u && gs.trx_at < w * h; bit += depth) {
    const uint64_t half = bit < 64u ? q->lo : q->hi;
    poke(field(to, 32, 14), field(to, 48, 6), format,
         field(pos, 32, 11) + gs.trx_at % w, field(pos, 48, 11) + gs.trx_at / w,
         field(half, bit % 64u, depth));
    ++gs.trx_at;
  }
}

/* Feeds everything to the chip, as DMA would. */
static void feed(const MpxPs2Gs *packets) {
  uint64_t tag_lo = 0u, tag_hi = 0u;
  uint32_t loops = 0u, at = 0u;
  bool ended = false;
  for (size_t s = 0u; s < packets->head_count + packets->span_count; ++s) {
    const MpxPs2GsSpan span = s < packets->head_count
                                  ? packets->head[s]
                                  : packets->spans[s - packets->head_count];
    assert(((uintptr_t)span.at & 15u) == 0u && span.qwords > 0u);
    for (uint32_t i = 0u; i < span.qwords; ++i) {
      MpxPs2Qword q;
      memcpy(&q, (const uint8_t *)span.at + i * 16u, 16u);
      if (loops == 0u) {
        assert(!ended);
        tag_lo = q.lo;
        tag_hi = q.hi;
        loops = field(q.lo, 0, 15);
        ended = field(q.lo, 15, 1) != 0u;
        at = 0u;
        continue;
      }
      const unsigned format = field(tag_lo, 58, 2);
      unsigned names = field(tag_lo, 60, 4);
      names = names == 0u ? 16u : names;
      if (format == 2u) {
        image(&q);
        --loops;
      } else if (format == 0u) {
        assert(names == 1u && tag_hi == 0x0Eu); /* address and data */
        write_register((unsigned)(q.hi & 255u), q.lo);
        --loops;
      } else {
        assert(format == 1u);
        for (int half = 0; half < 2 && loops > 0u; ++half) {
          write_register(field(tag_hi, 4u * at, 4), half == 0 ? q.lo : q.hi);
          if (++at == names) {
            at = 0u;
            --loops;
          }
        }
      }
    }
  }
  assert(ended && loops == 0u);
}

/* ---- The pages ------------------------------------------------------------ */

static uint8_t sheet[MPX_DC_SHEET_W * MPX_DC_SHEET_H] __attribute__((aligned(16)));
static MpxDcQuadList quads;
static MpxPs2Gs packets;
static MpxPs2Qword words[MPX_PS2_GS_WORDS];
static MpxPs2GsImage images[MPX_DC_TEX_COUNT];
static MpxDrawList list;
static MpxApp app;
static uint32_t want[W * H];
static size_t most_words;
static uint32_t most_pixels;

/* The two renderers filter images differently, so compare flat stand-ins of the
 * same shape. */
static void flatten_images(MpxDrawList *of) {
  for (size_t i = 0u; i < of->cmd_count; ++i) {
    MpxDrawCmd *c = &of->cmds[i];
    uint16_t radius;
    if (c->type == (uint8_t)MPX_DRAW_TEXTURE_QUAD)
      radius = c->data.texture_quad.radius_px;
    else if (c->type == (uint8_t)MPX_DRAW_VIDEO_PLANE)
      radius = c->data.video_plane.radius_px;
    else
      continue;
    memset(&c->data, 0, sizeof(c->data));
    c->type = (uint8_t)MPX_DRAW_GRADIENT_QUAD;
    c->data.gradient_quad.color_tl = c->data.gradient_quad.color_tr =
        c->data.gradient_quad.color_bl = c->data.gradient_quad.color_br =
            UINT32_C(0x405060FF);
    c->data.gradient_quad.radius_px = radius;
  }
}

static void draw(const MpxDrawList *of, unsigned frame) {
  unsigned frames = 0u;
  /* Letters outside the baked sheet arrive a few a frame. */
  do {
    quads.quad_count = 0u;
    mpx_cjk_sheet_next(&quads.cjk);
    mpx_ps2_gs_begin(&packets, words);
    assert(mpx_dc_quads_append(&quads, of) == MPX_OK);
    mpx_ps2_gs_draw(&packets, &quads, images);
    assert(mpx_ps2_gs_end(&packets) == MPX_OK);
    mpx_ps2_gs_aim(&packets, frame, NULL);
    gs.pixels = 0u;
    feed(&packets);
  } while (quads.cjk.now > 0u && ++frames < 60u);
  assert(frames < 60u);
  most_words = packets.used > most_words ? packets.used : most_words;
  most_pixels = gs.pixels > most_pixels ? gs.pixels : most_pixels;
}

/* Pixels further than `by` of 255 from the software renderer's. */
static size_t compare(const MpxFbRenderer *art, const MpxDrawList *of,
                      unsigned frame, int by) {
  MpxFbRenderer plain = *art;
  const MpxFbTarget target = {want, W, H, W, MPX_FB_PIX_ABGR8888, true};
  assert(mpx_fb_render_drawlist(&plain, &target, of) == MPX_OK);
  size_t wrong = 0u;
  for (uint32_t i = 0u; i < W * H; ++i) {
    const uint32_t got = peek(frame * MPX_PS2_GS_FRAME_PAGES * 32u, 10u, 0u,
                              i % W, i / W);
    for (int c = 0; c < 24; c += 8) {
      const int diff = (int)(got >> c & 255u) - (int)(want[i] >> c & 255u);
      if (abs(diff) > by) {
        ++wrong;
        break;
      }
    }
  }
  return wrong;
}

static void open_scene(size_t at) {
  const MpxAppConfig cfg = {"ps2", "ps2", MPX_TIER_4, 1u << 25,
                            MPX_PAD_PLAYSTATION_START};
  assert(mpx_app_init(&app, &cfg, 1000u) == MPX_OK &&
         mpx_app_seed_demo(&app) == MPX_OK);
  scenes[at].open(&app);
  assert(mpx_app_render(&app, &list, 16667u) == MPX_OK);
}

static void check_pages(void) {
  static MpxFbRenderer none;
  mpx_fb_renderer_init(&none, NULL, 0u);
  size_t worst = 0u;
  for (size_t i = 0u; i < scene_count; ++i) {
    open_scene(i);
    flatten_images(&list);
    draw(&list, (unsigned)i & 1u);
    const size_t wrong = compare(&none, &list, (unsigned)i & 1u, 12);
    if (wrong * 1000u >= W * H)
      printf("ps2 gs: %s: %zu pixels differ\n", scenes[i].name, wrong);
    assert(wrong * 1000u < W * H);
    worst = wrong > worst ? wrong : worst;
  }
  printf("ps2 gs: %zu pages, at most %zu of %d pixels differ\n", scene_count,
         worst, W * H);
}

/* A picture that is smooth, so that how it is filtered hardly matters. */
static uint32_t pool[MPX_ART_POOL_SD / 4u] __attribute__((aligned(16)));
static void check_artwork(void) {
  static MpxFbRenderer art;
  static uint32_t rgba[240 * 136];
  mpx_fb_renderer_init(&art, (uint8_t *)pool, sizeof(pool));
  uint32_t sent = packets.sent, next = packets.art_next, wrapped = 0u, again = 0u;
  size_t worst = 0u, shown = 0u;
  for (size_t round = 0u; round < 2u; ++round) {
    for (size_t i = round; i < scene_count; i += 4u) {
      open_scene(i);
      /* All of it comes anew, so that video memory fills up. */
      for (size_t t = 0u; t < MPX_FB_MAX_TEXTURES; ++t)
        if (art.textures[t].in_use)
          assert(mpx_fb_destroy_texture(&art, art.textures[t].texture_id) ==
                 MPX_OK);
      for (size_t c = 0u; c < list.cmd_count; ++c) {
        const MpxDrawCmd *cmd = &list.cmds[c];
        if (cmd->type != (uint8_t)MPX_DRAW_TEXTURE_QUAD)
          continue;
        const uint32_t id = cmd->data.texture_quad.texture_id;
        const bool wide = cmd->rect.w > cmd->rect.h;
        const uint16_t w = wide ? 240u : 92u, h = wide ? 136u : 138u;
        bool have = id == 0u;
        for (size_t t = 0u; t < MPX_FB_MAX_TEXTURES; ++t)
          have = have || (art.textures[t].in_use && art.textures[t].texture_id == id);
        for (uint32_t p = 0u; p < (uint32_t)w * h && !have; ++p)
          rgba[p] = UINT32_C(0xFF000000) | (p % w * 200u / w + id * 7u % 55u) |
                    (p / w * 200u / h) << 8 | (id * 37u & 255u) << 16;
        while (!have && mpx_fb_upload_texture(&art, id, w, h, (const uint8_t *)rgba,
                                              sizeof(rgba)) != MPX_OK) {
          size_t t = 0u; /* The app would let go of one it no longer shows. */
          while (!art.textures[t].in_use)
            ++t;
          assert(mpx_fb_destroy_texture(&art, art.textures[t].texture_id) == MPX_OK);
        }
      }
      for (size_t t = 0u; t < MPX_DC_ART_SLOTS; ++t) {
        const MpxFbTexSlot *from = &art.textures[t];
        MpxDcTexture *to = &quads.textures[MPX_DC_TEX_ART + t];
        *to = (MpxDcTexture){from->in_use, from->texture_id, from->width,
                             from->height, from->width, from->height};
        images[MPX_DC_TEX_ART + t] =
            (MpxPs2GsImage){(uint8_t *)pool + from->pool_offset, from->width,
                            from->height, from->version};
      }
      for (size_t c = 0u; c < list.cmd_count; ++c)
        if (list.cmds[c].type == (uint8_t)MPX_DRAW_VIDEO_PLANE)
          goto next; /* No film here. */
      draw(&list, 0u);
      const size_t wrong = compare(&art, &list, 0u, 16);
      if (wrong * 200u >= W * H)
        printf("ps2 gs: %s with artwork: %zu pixels differ\n", scenes[i].name, wrong);
      assert(wrong * 200u < W * H);
      worst = wrong > worst ? wrong : worst;
      ++shown;
      wrapped += packets.art_next < next;
      next = packets.art_next;
      if (!packets.once) { /* The same page again, as under a film. */
        mpx_ps2_gs_aim(&packets, 1u, NULL);
        feed(&packets);
        assert(compare(&art, &list, 1u, 16) == wrong);
        ++again;
      }
    next:;
    }
  }
  assert(wrapped > 0u && again > shown / 2u);
  printf("ps2 gs: %zu pages with artwork, at most %zu pixels differ, %u pictures "
         "sent\n", shown, worst, (unsigned)(packets.sent - sent));
}

static uint32_t shown_at(int32_t x, int32_t y) {
  return peek(0u, 10u, 0u, (uint32_t)x, (uint32_t)y) & 0xFFFFFFu;
}

static void send_sheet(const uint8_t *of) {
  mpx_ps2_gs_begin(&packets, words);
  mpx_ps2_gs_send_sheet(&packets, of);
  assert(mpx_ps2_gs_end(&packets) == MPX_OK);
  feed(&packets);
}

/* What a page leaves open shows the canvas, not the frame before. */
static void check_cleared(void) {
  const MpxColor canvas = mpx_multiplex_palette().bg_canvas;
  const uint32_t blank = (canvas >> 24 & 255u) | (canvas >> 8 & 0xFF00u) |
                         (canvas << 8 & 0xFF0000u);
  open_scene(0u);
  draw(&list, 0u);
  quads.quad_count = 0u;
  mpx_ps2_gs_begin(&packets, words);
  mpx_ps2_gs_draw(&packets, &quads, images);
  assert(mpx_ps2_gs_end(&packets) == MPX_OK);
  mpx_ps2_gs_aim(&packets, 0u, NULL);
  feed(&packets);
  for (int32_t p = 0; p < W * H; ++p)
    assert(shown_at(p % W, p / W) == blank);
}

/* The letters in quads.quads, with this sheet. */
static void draw_letters(const uint8_t *of, uint32_t out[W * H]) {
  send_sheet(of);
  mpx_ps2_gs_begin(&packets, words);
  mpx_ps2_gs_draw(&packets, &quads, images);
  assert(mpx_ps2_gs_end(&packets) == MPX_OK);
  mpx_ps2_gs_aim(&packets, 0u, NULL);
  feed(&packets);
  for (int32_t p = 0; p < W * H; ++p)
    out[p] = shown_at(p % W, p / W);
}

/* Drawn narrower, a letter still shows nothing of its neighbors on the sheet:
 * every second one looks the same without the others. */
static void check_letters_alone(void) {
  static uint8_t half[sizeof(sheet)] __attribute__((aligned(16)));
  static uint32_t alone[W * H], among[W * H];
  enum { CELL = 41, ROW = 40 };
  for (size_t f = 0u; f < MPX_DC_SHEET_FACES && quads.faces[f] != NULL; ++f) {
    for (size_t turn = 0u; turn < 2u; ++turn) {
      memcpy(half, sheet, sizeof(half));
      for (size_t slot = 0u, n = 0u; slot < MPX_FONT_GLYPH_COUNT; ++slot) {
        const MpxFontGlyph *g = &quads.faces[f]->glyphs[slot];
        const MpxDcGlyphPos at = quads.glyphs[f][slot];
        if (g->width == 0u || n++ % 2u == turn)
          continue;
        for (uint32_t y = 0u; y < g->height; ++y)
          memset(&half[(at.y + y) * (size_t)MPX_DC_SHEET_W + at.x], 0, g->width);
      }
      quads.quad_count = 0u;
      for (size_t slot = 0u, n = 0u; slot < MPX_FONT_GLYPH_COUNT; ++slot) {
        const MpxFontGlyph *g = &quads.faces[f]->glyphs[slot];
        const MpxDcGlyphPos at = quads.glyphs[f][slot];
        if (g->width == 0u || g->height == 0u || n++ % 2u != turn)
          continue;
        assert(g->width <= CELL && g->height <= ROW);
        /* An odd step, so that letters fall on the pixels in every way. */
        const size_t cell = quads.quad_count;
        const int16_t x = (int16_t)(cell % (W / CELL) * CELL);
        const int16_t y = (int16_t)(cell / (W / CELL) % (H / ROW) * ROW);
        MpxDcQuad *d = &quads.quads[quads.quad_count++];
        *d = (MpxDcQuad){.x0 = x,
                         .y0 = y,
                         .x1 = (int16_t)(x + g->width),
                         .y1 = (int16_t)(y + g->height),
                         .u0 = (float)at.x / MPX_DC_SHEET_W,
                         .v0 = (float)at.y / MPX_DC_SHEET_H,
                         .u1 = (float)(at.x + g->width) / MPX_DC_SHEET_W,
                         .v1 = (float)(at.y + g->height) / MPX_DC_SHEET_H,
                         .argb = {~0u, ~0u, ~0u, ~0u},
                         .texture = MPX_DC_TEX_SHEET};
        if (quads.quad_count == (size_t)(W / CELL) * (H / ROW) ||
            slot + 2u >= MPX_FONT_GLYPH_COUNT) {
          draw_letters(half, alone);
          draw_letters(sheet, among);
          assert(memcmp(alone, among, sizeof(alone)) == 0);
          quads.quad_count = 0u;
        }
      }
      assert(quads.quad_count == 0u);
    }
  }
}

/* For a 16:9 TV the page is drawn narrower, with room beside it. */
static void check_wide(void) {
  const MpxColor back = 0x102030FFu, box = 0xC08040FFu;
  quads.wide = true;
  open_scene(0u);
  list.cmd_count = 0u;
  list.clip_depth = 0u;
  assert(mpx_draw_gradient_quad(&list, (MpxRect){0, 0, W, H}, back, back, back,
                                back, 0u, MPX_CORNER_ALL,
                                MPX_DRAW_FLAG_FULL_BLEED, 0u) == MPX_OK);
  assert(mpx_draw_fill_rect(&list, (MpxRect){107, 100, 427, 100}, box, box, 0u,
                            1u) == MPX_OK);
  draw(&list, 0u);
  /* 107 columns beside the page and 107 on it are 160 of the frame's, and the
   * box's 427 are 320. */
  assert(shown_at(0, 150) == 0x302010u && shown_at(W - 1, 150) == 0x302010u);
  assert(shown_at(159, 150) == 0x302010u && shown_at(161, 150) == 0x4080C0u);
  assert(shown_at(479, 150) == 0x4080C0u && shown_at(481, 150) == 0x302010u);
  for (size_t i = 0u; i < scene_count; ++i) {
    open_scene(i);
    draw(&list, 0u);
    const char *into = getenv("MPX_WIDE_OUT");
    char path[512];
    if (into == NULL)
      continue;
    snprintf(path, sizeof(path), "%s/%s.ppm", into, scenes[i].name);
    FILE *f = fopen(path, "wb");
    assert(f != NULL && fprintf(f, "P6 %d %d 255\n", W, H) > 0);
    for (int32_t p = 0; p < W * H; ++p) {
      const uint32_t c = shown_at(p % W, p / W);
      const uint8_t rgb[3] = {(uint8_t)c, (uint8_t)(c >> 8), (uint8_t)(c >> 16)};
      assert(fwrite(rgb, 3u, 1u, f) == 1u);
    }
    fclose(f);
  }
  check_letters_alone();
  quads.wide = false;
}

/* More than fits is left out from the end on, and what is sent stays whole. */
static void check_overfull(void) {
  open_scene(0u);
  flatten_images(&list);
  draw(&list, 0u);
  while (quads.quad_count < MPX_DC_MAX_QUADS) { /* The largest kind there is. */
    MpxDcQuad *d = &quads.quads[quads.quad_count++];
    *d = (MpxDcQuad){.x0 = 600, .y0 = 440, .x1 = 604, .y1 = 444, .u1 = 0.1f,
                     .v1 = 0.1f, .texture = MPX_DC_TEX_SHEET};
    for (uint32_t i = 0u; i < 4u; ++i)
      d->argb[i] = quads.quad_count * 4u + i;
  }
  mpx_ps2_gs_begin(&packets, words);
  mpx_ps2_gs_draw(&packets, &quads, images);
  assert(mpx_ps2_gs_end(&packets) == MPX_ERR_CAPACITY &&
         packets.used <= MPX_PS2_GS_WORDS);
  mpx_ps2_gs_aim(&packets, 0u, NULL);
  feed(&packets);
  /* The page itself came first, and is there. */
  static MpxFbRenderer none;
  mpx_fb_renderer_init(&none, NULL, 0u);
  assert(compare(&none, &list, 0u, 12) < W * H / 100u);
}

static MpxStatus show_film(void *ctx, uint64_t position_ms,
                           MpxFbVideoFrame *out) {
  (void)position_ms;
  *out = *(const MpxFbVideoFrame *)ctx;
  return MPX_OK;
}

/* A film under the controls: the page is built once, and drawn again as it is
 * for each picture, to one frame and the other. */
static void check_film(void) {
  static uint32_t film[MPX_PS2_GS_FILM_W * MPX_PS2_GS_FILM_H]
      __attribute__((aligned(16)));
  static uint32_t rgba[MPX_PS2_GS_FILM_W * MPX_PS2_GS_FILM_H];
  enum { FW = 256, FH = 144 };
  size_t at = 0u;
  while (strcmp(scenes[at].name, "player-skip-controls") != 0)
    ++at;
  open_scene(at);
  for (size_t t = MPX_DC_TEX_ART; t < MPX_DC_TEX_FALLBACK; ++t)
    quads.textures[t].in_use = false;
  quads.textures[MPX_DC_TEX_VIDEO] = (MpxDcTexture){true, 0u, FW, FH, FW, FH};
  quads.video_aspect_w = 16u;
  quads.video_aspect_h = 9u;
  images[MPX_DC_TEX_VIDEO] = (MpxPs2GsImage){film, FW, FH, 1u};
  draw(&list, 0u);
  static MpxFbRenderer plain;
  mpx_fb_renderer_init(&plain, NULL, 0u);
  MpxFbVideoFrame shown = {.format = MPX_FB_VIDEO_RGBA8888,
                           .y_or_rgba = (const uint8_t *)rgba,
                           .width = FW, .height = FH, .y_stride = FW * 4u,
                           .aspect_w = 16u, .aspect_h = 9u};
  mpx_fb_renderer_set_video_hook(&plain, (MpxFbVideoHook){&shown, show_film});
  const size_t page = packets.used;
  for (uint32_t n = 1u; n < 5u; ++n) {
    for (uint32_t i = 0u; i < FW * FH; ++i)
      film[i] = rgba[i] = UINT32_C(0xFF000000) | (i % FW * n / 5u) |
                          (i / FW + n * 20u) << 8 | (n * 50u) << 16;
    mpx_ps2_gs_aim(&packets, n & 1u, &images[MPX_DC_TEX_VIDEO]);
    feed(&packets);
    const size_t wrong = compare(&plain, &list, n & 1u, 12);
    printf("ps2 gs: picture %u of a film: %zu pixels differ\n", (unsigned)n,
           wrong);
    assert(wrong * 1000u < W * H && packets.used == page);
  }
}

int main(void) {
  assert(mpx_dc_quads_init(&quads, sheet) == MPX_OK);
  mpx_ps2_gs_init(&packets);
  quads.store_cell = mpx_ps2_gs_store_cell;
  quads.store_ctx = &packets;
  mpx_ps2_gs_begin(&packets, words);
  mpx_ps2_gs_send_sheet(&packets, sheet);
  assert(mpx_ps2_gs_end(&packets) == MPX_OK);
  feed(&packets);
  check_pages();
  check_artwork();
  check_film();
  check_cleared();
  check_wide();
  check_overfull();
  printf("ps2 gs: PASS (%zu words and %u pixels in the busiest frame)\n",
         most_words, (unsigned)most_pixels);
  return 0;
}
