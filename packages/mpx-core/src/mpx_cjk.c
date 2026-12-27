#include "mpx_cjk.h"
#include "mpx_font_atlas.h"

#include <string.h>

/* ---- The store ------------------------------------------------------------ */

#define CJK_STR2(x) #x
#define CJK_STR(x) CJK_STR2(x)

#if defined(MPX_CJK_ARRAY) && defined(MPX_LETTERS_ARRAY)
/* A compiler without .incbin gets the files as arrays from its build. */
static const uint8_t mpx_cjk_data[] = {
#include MPX_CJK_ARRAY
};
static const uint8_t mpx_letters_data[] = {
#include MPX_LETTERS_ARRAY
};
#elif defined(__GNUC__) || defined(__clang__)
/* The files as they are, found beside this one: assemblers search no other way
 * that all of them share. */
extern const uint8_t mpx_cjk_data[], mpx_letters_data[];
#define CJK_SYMBOL(name) CJK_STR(__USER_LABEL_PREFIX__) name
#define CJK_FILE(name, file)                                                   \
  ".globl " CJK_SYMBOL(name) "\n.balign 4\n" CJK_SYMBOL(name) ":\n"             \
  ".incbin \"" __FILE__ file "\"\n"
#if defined(__ELF__)
#define CJK_SECTION ".section .rodata.mpx_cjk,\"a\"\n"
#elif defined(__APPLE__)
#define CJK_SECTION ".section __TEXT,__const\n"
#else
#define CJK_SECTION ".section .rdata,\"dr\"\n"
#endif
__asm__(CJK_SECTION CJK_FILE("mpx_cjk_data", ".bin")
            CJK_FILE("mpx_letters_data", ".letters.bin") ".text\n");
#else
#error "Define MPX_CJK_ARRAY and MPX_LETTERS_ARRAY to files with the bytes of mpx_cjk.c.bin and mpx_cjk.c.letters.bin."
#endif

/* Must match generate-cjk-outlines.py. */
enum {
  HEAD_GRID = 0,
  HEAD_GLYPHS,
  HEAD_RUNS,
  HEAD_CHINA,
  HEAD_TAIWAN,
  HEAD_OWN_CHINA,
  HEAD_OWN_TAIWAN,
  HEAD_OLDER,
  AT_RUNS,
  AT_CHINA,
  AT_TAIWAN,
  AT_OWN_CHINA,
  AT_OWN_TAIWAN,
  AT_OLDER,
  AT_CODES,
  AT_BLOCKS,
  AT_LENGTHS,
  AT_BITS
};
/* And of the other alphabets. */
enum {
  ABC_GRID = 0,
  ABC_LETTERS,
  ABC_RUNS,
  ABC_AT_RUNS,
  ABC_AT_ADVANCES,
  ABC_AT_REACHES,
  ABC_AT_CODES,
  ABC_AT_BLOCKS,
  ABC_AT_LENGTHS,
  ABC_AT_BITS
};
enum { START, H, V, LINE, CURVE, END, LIKE };
enum {
  AFTER = 0,
  START_X = 5,
  START_Y = 6,
  ALONG = 7,
  LINE_X = 11,
  LINE_Y = 12,
  TURN_X = 13,
  TURN_Y = 18,
  LEAVE_X = 38,
  LEAVE_Y = 42,
  CODES = 46,
  BACK = 999,
  LIKE_BITS = 25,
  LONGEST = 15,
  BLOCK = 32,
  /* The stored origin is this far above and left of the font's, in 1/1000 em:
   * the baseline is 1080 down. */
  BASELINE = 1080,
  ABC_BASELINE = 960
};

static uint32_t u16_of(const uint8_t *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8;
}

static uint32_t u32_of(const uint8_t *p) {
  return u16_of(p) | u16_of(p + 2u) << 16;
}

static uint32_t u16_at(size_t at) { return u16_of(&mpx_cjk_data[at]); }

static uint32_t head(unsigned field) {
  return u32_of(&mpx_cjk_data[8u + 4u * field]);
}

static uint32_t abc(unsigned field) {
  return u32_of(&mpx_letters_data[8u + 4u * field]);
}

/* Index of a value in a sorted list, or count. */
static uint32_t find_u16(size_t at, uint32_t count, uint32_t value) {
  uint32_t low = 0u, high = count;
  while (low < high) {
    const uint32_t mid = (low + high) / 2u;
    if (u16_at(at + 2u * mid) < value)
      low = mid + 1u;
    else
      high = mid;
  }
  return low < count && u16_at(at + 2u * low) == value ? low : count;
}

/* Index of a codepoint in a list of runs, or UINT32_MAX. */
static uint32_t in_runs(const uint8_t *runs, uint32_t count, uint32_t cp) {
  uint32_t low = 0u, high = count;
  while (low < high) {
    const uint32_t mid = (low + high) / 2u;
    const uint8_t *run = &runs[8u * mid];
    const uint32_t first = u32_of(run);
    if (cp < first)
      high = mid;
    else if (cp - first >= u16_of(run + 4u))
      low = mid + 1u;
    else
      return u16_of(run + 6u) + (cp - first);
  }
  return UINT32_MAX;
}

/* Which glyph draws a codepoint, or UINT32_MAX. */
static uint32_t glyph_of(uint32_t cp) {
  const uint32_t china = head(HEAD_CHINA), taiwan = head(HEAD_TAIWAN);
  const uint32_t base = head(HEAD_GLYPHS) - china - taiwan;
  if (cp >= MPX_CJK_TAIWAN) {
    const uint32_t i =
        find_u16(head(AT_TAIWAN), taiwan, cp - (uint32_t)MPX_CJK_TAIWAN);
    return cp < MPX_CJK_TAIWAN + 0x10000u && i < taiwan ? base + china + i
                                                       : UINT32_MAX;
  }
  if (cp >= MPX_CJK_CHINA) {
    const uint32_t i =
        find_u16(head(AT_CHINA), china, cp - (uint32_t)MPX_CJK_CHINA);
    return i < china ? base + i : UINT32_MAX;
  }
  return in_runs(&mpx_cjk_data[head(AT_RUNS)], head(HEAD_RUNS), cp);
}

/* Which letter of the other alphabets a codepoint is, or UINT32_MAX. */
static uint32_t letter_of(uint32_t cp) {
  return cp < 0xA1u || cp > 0xFFFFu
             ? UINT32_MAX
             : in_runs(&mpx_letters_data[abc(ABC_AT_RUNS)], abc(ABC_RUNS), cp);
}

bool mpx_cjk_has(uint32_t cp) {
  return cp >= 0xA1u && (letter_of(cp) != UINT32_MAX ||
                         (cp >= 0x2100u && glyph_of(cp) != UINT32_MAX));
}

uint32_t mpx_cjk_in(uint32_t cp, MpxCjkForm form) {
  if (form == MPX_CJK_FORM_JAPAN || cp < 0x4E00u || cp >= 0xA000u)
    return cp;
  const uint32_t other =
      cp + (uint32_t)(form == MPX_CJK_FORM_CHINA ? MPX_CJK_CHINA
                                                 : MPX_CJK_TAIWAN);
  return glyph_of(other) != UINT32_MAX ? other : cp;
}

/* ---- Reading an outline ---------------------------------------------------- */

/* One of the two files: its bits, and where each code's table starts. */
typedef struct Store {
  const uint8_t *data;
  const uint8_t *bits;
  uint32_t codes[CODES];
} Store;

typedef struct Bits {
  const Store *store;
  size_t at; /* In bits, from the start of the store's. */
} Bits;

static uint32_t bit(Bits *b) {
  const uint32_t v = b->store->bits[b->at >> 3] >> (7u - (b->at & 7u)) & 1u;
  ++b->at;
  return v;
}

static uint32_t take(Bits *b, unsigned count) {
  uint32_t v = 0u;
  while (count-- > 0u)
    v = v << 1 | bit(b);
  return v;
}

/* Worked out once. */
static void open_store(Store *store, const uint8_t *data, uint32_t codes,
                       uint32_t bits) {
  if (store->data != NULL)
    return;
  uint32_t at = codes;
  for (unsigned c = 0u; c < CODES; ++c) {
    uint32_t symbols = 0u;
    for (unsigned n = 0u; n < LONGEST; ++n)
      symbols += u16_of(&data[at + 2u * n]);
    store->codes[c] = at;
    at += 2u * (LONGEST + symbols);
  }
  store->bits = &data[bits];
  store->data = data;
}

/* One number in a canonical Huffman code. */
static int32_t next(Bits *b, unsigned code) {
  const uint8_t *table = &b->store->data[b->store->codes[code]];
  uint32_t value = 0u, first = 0u, index = 0u;
  for (unsigned n = 0u; n < LONGEST; ++n) {
    const uint32_t count = u16_of(&table[2u * n]);
    value = value << 1 | bit(b);
    if (value - first < count)
      return (int16_t)u16_of(&table[2u * (LONGEST + index + value - first)]);
    index += count;
    first = (first + count) << 1;
  }
  return 0;
}

static unsigned size_of(int32_t n) {
  n = n < 0 ? -n : n;
  return n == 0 ? 0u : n < 4 ? 1u : n < 10 ? 2u : 3u;
}

/* ---- Coverage --------------------------------------------------------------
 *
 * Each edge adds the area to its right within its own pixel, and the rest to
 * the next one; a running sum along the row is then the exact coverage. */

enum { ACROSS = MPX_CJK_INK_MAX + 2 };
static int32_t g_area[MPX_CJK_INK_MAX][ACROSS];

/* How much of it this letter needs, so a small one costs little. */
static int32_t g_side;

typedef struct Pen {
  int32_t scale; /* Pixels in Q8 per grid unit, in Q8. */
  int32_t x, y;  /* Where the outline is, in grid units. */
  int32_t shift; /* Everything moved right by this, in Q8 pixels, */
  int32_t drop;  /* and down by this. */
} Pen;

static int32_t px_x(const Pen *pen, int32_t units) {
  return ((units * pen->scale + 128) >> 8) + pen->shift;
}

static int32_t px_y(const Pen *pen, int32_t units) {
  return ((units * pen->scale + 128) >> 8) + pen->drop;
}

static void edge(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
  if (y0 == y1)
    return;
  const int32_t way = y0 < y1 ? 1 : -1;
  if (way < 0) {
    int32_t t = x0;
    x0 = x1;
    x1 = t;
    t = y0;
    y0 = y1;
    y1 = t;
  }
  const int32_t most = (g_side << 8) - 1;
  if (x0 == x1) {
    /* Most edges are upright, and need no dividing. */
    const int32_t x = x0 < 0 ? 0 : x0 > most ? most : x0;
    const int32_t col = x >> 8, part = 256 - (x & 255);
    for (int32_t row = y0 < 0 ? 0 : y0 >> 8; row < g_side; ++row) {
      const int32_t from = y0 > row << 8 ? y0 : row << 8;
      const int32_t to = y1 < (row + 1) << 8 ? y1 : (row + 1) << 8;
      if (from >= to)
        break;
      const int32_t deep = (to - from) * way;
      g_area[row][col] += deep * part;
      g_area[row][col + 1] += deep * (256 - part);
    }
    return;
  }
  for (int32_t row = y0 < 0 ? 0 : y0 >> 8; row < g_side; ++row) {
    const int32_t from = y0 > row << 8 ? y0 : row << 8;
    const int32_t to = y1 < (row + 1) << 8 ? y1 : (row + 1) << 8;
    if (from >= to)
      break;
    int32_t left = x0 + (x1 - x0) * (from - y0) / (y1 - y0);
    int32_t right = x0 + (x1 - x0) * (to - y0) / (y1 - y0);
    if (left > right) {
      const int32_t t = left;
      left = right;
      right = t;
    }
    left = left < 0 ? 0 : left > most ? most : left;
    right = right < 0 ? 0 : right > most ? most : right;
    const int32_t deep = (to - from) * way;
    int32_t *area = g_area[row];
    int32_t done = 0;
    for (int32_t col = left >> 8; col <= right >> 8; ++col) {
      const int32_t a = left > col << 8 ? left : col << 8;
      const int32_t b = right < (col + 1) << 8 ? right : (col + 1) << 8;
      const int32_t upto =
          b >= right ? deep : deep * (b - left) / (right - left);
      const int32_t here = upto - done;
      const int32_t own = here * (512 - (a + b - (col << 9))) / 2;
      area[col] += own;
      area[col + 1] += here * 256 - own;
      done = upto;
    }
  }
}

static void line_to(Pen *pen, int32_t dx, int32_t dy) {
  edge(px_x(pen, pen->x), px_y(pen, pen->y), px_x(pen, pen->x + dx),
       px_y(pen, pen->y + dy));
  pen->x += dx;
  pen->y += dy;
}

static void curve_to(Pen *pen, int32_t ax, int32_t ay, int32_t bx, int32_t by) {
  const int32_t x0 = px_x(pen, pen->x), y0 = px_y(pen, pen->y);
  const int32_t x1 = px_x(pen, pen->x + ax), y1 = px_y(pen, pen->y + ay);
  pen->x += ax + bx;
  pen->y += ay + by;
  const int32_t x2 = px_x(pen, pen->x), y2 = px_y(pen, pen->y);
  /* As many lines as keep it within an eighth of a pixel. */
  int32_t bend = x0 - 2 * x1 + x2, bend_y = y0 - 2 * y1 + y2;
  bend = bend < 0 ? -bend : bend;
  bend_y = bend_y < 0 ? -bend_y : bend_y;
  bend += bend_y;
  int32_t steps = 1;
  while (steps < 8 && bend > 128 * steps * steps)
    ++steps;
  int32_t px = x0, py = y0;
  for (int32_t i = 1; i <= steps; ++i) {
    const int32_t j = steps - i, all = steps * steps;
    const int32_t x = (x0 * j * j + 2 * x1 * i * j + x2 * i * i) / all;
    const int32_t y = (y0 * j * j + 2 * y1 * i * j + y2 * i * i) / all;
    edge(px, py, x, y);
    px = x;
    py = y;
  }
}

/* The segments of one contour, from its start back to it. */
static void contour(Bits *b, Pen *pen) {
  const int32_t from_x = pen->x, from_y = pen->y;
  int32_t last[2] = {0, 0};
  bool had[2] = {false, false};
  unsigned before = START;
  Bits other;
  for (;;) {
    int32_t kind = next(b, AFTER + before);
    if (kind == LIKE) {
      other.store = b->store;
      other.at = take(b, LIKE_BITS);
      b = &other;
      kind = next(b, AFTER + START);
    }
    if (kind == H || kind == V) {
      const unsigned way = (unsigned)(kind - H);
      int32_t n = next(b, ALONG + 2u * way + (had[way] ? 1u : 0u));
      n = n == BACK ? -last[way] : n;
      last[way] = n;
      had[way] = true;
      line_to(pen, kind == H ? n : 0, kind == H ? 0 : n);
    } else if (kind == LINE) {
      const int32_t dx = next(b, LINE_X);
      line_to(pen, dx, next(b, LINE_Y));
    } else if (kind == CURVE) {
      const int32_t ax = next(b, TURN_X + before);
      const int32_t ay = next(b, TURN_Y + 4u * before + size_of(ax));
      const int32_t bx = next(b, LEAVE_X + size_of(ax));
      const int32_t by = next(b, LEAVE_Y + size_of(ay));
      curve_to(pen, ax, ay, ax < 0 ? -bx : bx, ay < 0 ? -by : by);
    } else {
      break;
    }
    before = (unsigned)kind;
  }
  line_to(pen, from_x - pen->x, from_y - pen->y);
}

/* ---- Letters beside Latin text --------------------------------------------- */

static bool is_hangul(uint32_t cp) {
  return (cp >= 0xAC00u && cp <= 0xD7A3u) || (cp >= 0x3131u && cp < 0x318Fu);
}

/* A CRT needs more lines than its Latin letters do. */
static int32_t em_of(uint8_t font_px, bool crt) {
  return crt ? font_px + font_px / 10 : font_px;
}

/* The weight of the atlas beside it: text, headings or titles. A CRT has one. */
static uint32_t weight_of(uint8_t font_px, bool crt) {
  return crt ? 1u : font_px >= 40u ? 2u : font_px < 26u || font_px == 28u ? 0u : 1u;
}

uint8_t mpx_cjk_advance(uint32_t cp, uint8_t font_px, bool crt) {
  const uint32_t letter = letter_of(cp);
  if (letter != UINT32_MAX) {
    const uint32_t at = weight_of(font_px, crt) * abc(ABC_LETTERS) + letter;
    return (uint8_t)((mpx_letters_data[abc(ABC_AT_ADVANCES) + at] * font_px + 64) /
                     128);
  }
  const int32_t em = em_of(font_px, crt);
  int32_t share = 100;
  if (cp >= 0xFF61u && cp <= 0xFF9Fu)
    share = 50;
  else if (is_hangul(cp))
    share = 92;
  else if (cp == 0x2113u || cp == 0x2116u || cp == 0x2122u)
    share = cp == 0x2113u ? 48 : cp == 0x2116u ? 103 : 73;
  return (uint8_t)((em * share + 50) / 100);
}

void mpx_cjk_reach(uint32_t cp, uint8_t font_px, int32_t *up, int32_t *down) {
  const uint32_t letter = letter_of(cp);
  if (letter == UINT32_MAX) {
    *up = *down = 0;
    return;
  }
  const uint8_t *reaches = &mpx_letters_data[abc(ABC_AT_REACHES)];
  *up = (reaches[letter] * font_px + 127) / 128;
  *down = (reaches[abc(ABC_LETTERS) + letter] * font_px + 127) / 128;
}

/* On an interlaced screen a line much brighter or darker than both its
 * neighbours flickers. Each gives some of the difference to the closer one.
 * Latin letters allow a tenth of full contrast, and so do other alphabets. Those
 * of East Asia have too many strokes for the lines there are, and would turn
 * grey: 96 keeps them legible, in strokes too short for the eye to follow. */
enum { CALM = 96, CALM_ABC = 16 };
static void calm(uint8_t *ink, int32_t w, int32_t h, int32_t most) {
  for (int32_t x = 0; x < w; ++x) {
    /* Only from the first ink of a column to the last, and one more. */
    int32_t first = 0, last = h - 1;
    while (first < h && ink[first * w + x] == 0u)
      ++first;
    if (first == h)
      continue;
    while (ink[last * w + x] == 0u)
      --last;
    for (int pass = 0; pass < (most < CALM ? 96 : 6); ++pass) {
      bool moved = false;
      int32_t up = 0;
      for (int32_t y = first; y <= last; ++y) {
        uint8_t *at = &ink[y * w + x];
        const int32_t here = *at, down = y + 1 < h ? at[w] : 0;
        const bool peak = here > up && here > down;
        if (!peak && !(here < up && here < down)) {
          up = here;
          continue;
        }
        /* The neighbour it is closer to. */
        const bool above = peak == (up > down);
        const int32_t over =
            (above ? here - up : here - down) + (peak ? -most : most);
        if (peak ? over <= 0 : over >= 0) {
          up = here;
          continue;
        }
        const int32_t half = over / 2;
        *at = (uint8_t)(here - (over - half));
        if (above && y > 0)
          at[-w] = (uint8_t)(up + half);
        else if (!above && y + 1 < h)
          at[w] = (uint8_t)(down + half);
        up = *at;
        moved = true;
      }
      if (!moved)
        break;
      first = first > 0 ? first - 1 : 0;
      last = last + 1 < h ? last + 1 : last;
    }
  }
}

bool mpx_cjk_draw(uint32_t cp, uint8_t font_px, bool crt, MpxCjkInk *out) {
  static uint8_t ink[MPX_CJK_INK_MAX * MPX_CJK_INK_MAX];
  static Store stores[2];
  const uint32_t letter = letter_of(cp);
  const bool other = letter != UINT32_MAX; /* Another alphabet. */
  const uint32_t glyph =
      other ? weight_of(font_px, crt) * abc(ABC_LETTERS) + letter
      : cp >= 0x2100u ? glyph_of(cp)
                      : UINT32_MAX;
  const int32_t em = other ? font_px : em_of(font_px, crt);
  /* Room for what goes below the line, and to the left of the pen. */
  const int32_t side = other ? em * 61 / 50 : em * 6 / 5;
  const int32_t left = other ? em / 9 + 1 : 0;
  if (out == NULL || glyph == UINT32_MAX || em < 8 || side > MPX_CJK_INK_MAX)
    return false;
  Store *store = &stores[other ? 1 : 0];
  if (other)
    open_store(store, mpx_letters_data, abc(ABC_AT_CODES), abc(ABC_AT_BITS));
  else
    open_store(store, mpx_cjk_data, head(AT_CODES), head(AT_BITS));
  g_side = side;
  for (int32_t row = 0; row < side; ++row)
    memset(g_area[row], 0, (size_t)(side + 2) * sizeof(g_area[0][0]));

  const uint8_t *blocks = &store->data[other ? abc(ABC_AT_BLOCKS) : head(AT_BLOCKS)];
  const uint8_t *lengths =
      &store->data[other ? abc(ABC_AT_LENGTHS) : head(AT_LENGTHS)];
  Bits b = {store, 8u * u32_of(&blocks[4u * (glyph / BLOCK)])};
  for (uint32_t i = glyph - glyph % BLOCK; i < glyph; ++i)
    b.at += 16u * lengths[i];
  /* The font has one weight; titles get theirs from a second copy beside it. The
   * other alphabets have each weight. */
  const uint32_t weight = weight_of(font_px, crt);
  const int32_t heavier = other || crt || weight == 0u ? 0
                          : weight == 2u               ? em * 256 / 34
                                                       : em * 256 / 55;
  /* The baseline falls between two rows, never inside one. */
  const int32_t down = other ? ABC_BASELINE : BASELINE;
  const int32_t baseline = (em * down + 500) / 1000;
  Pen pen = {.scale = em * 65536 / (int32_t)(other ? abc(ABC_GRID) : head(HEAD_GRID)),
             .drop = baseline * 256 - em * 256 * down / 1000};
  const uint32_t contours = take(&b, 6u);
  int32_t x = 0, y = 0;
  for (uint32_t i = 0u; i < contours; ++i) {
    x += next(&b, START_X);
    y += next(&b, START_Y);
    Bits again = b;
    pen.x = x;
    pen.y = y;
    pen.shift = (other ? left * 256 : 128) - heavier / 2;
    contour(&b, &pen);
    if (heavier > 0) {
      pen.x = x;
      pen.y = y;
      pen.shift += heavier;
      contour(&again, &pen);
    }
  }
  int32_t x0 = side, x1 = 0, y0 = side, y1 = 0;
  for (int32_t row = 0; row < side; ++row) {
    int32_t sum = 0;
    for (int32_t col = 0; col < side; ++col) {
      sum += g_area[row][col];
      const int32_t full = sum < 0 ? -sum : sum;
      ink[row * side + col] = (uint8_t)(full >= 65280 ? 255 : full >> 8);
    }
  }
  if (crt)
    calm(ink, side, side, other ? CALM_ABC : CALM);
  for (int32_t row = 0; row < side; ++row)
    for (int32_t col = 0; col < side; ++col)
      if (ink[row * side + col] >= 9u) {
        x0 = col < x0 ? col : x0;
        x1 = col >= x1 ? col + 1 : x1;
        y0 = row < y0 ? row : y0;
        y1 = row + 1;
      }
  *out = (MpxCjkInk){0};
  if (x0 >= x1)
    return true;
  out->width = (uint8_t)(x1 - x0);
  out->height = (uint8_t)(y1 - y0);
  out->stride = (uint8_t)((x1 - x0 + 1) / 2);
  /* Dots wider than their letter would be cut off at the start of a line. */
  out->bearing_x = (int8_t)(x0 < left ? 0 : x0 - left);
  out->bearing_y = (int8_t)(y0 - baseline);
  for (int32_t row = y0; row < y1; ++row)
    for (int32_t col = x0; col < x1; ++col) {
      const uint8_t four = (uint8_t)((ink[row * side + col] + 8) / 17);
      const size_t at = (size_t)((row - y0) * out->stride + (col - x0) / 2);
      out->rows[at] |= (uint8_t)(((col - x0) & 1) != 0 ? four : four << 4);
    }
  return true;
}

/* ---- Text ------------------------------------------------------------------- */

static bool is_kana(uint32_t cp) {
  return (cp >= 0x3041u && cp <= 0x30FFu && cp != 0x30FBu) ||
         (cp >= 0x31F0u && cp < 0x3200u) || (cp >= 0xFF66u && cp <= 0xFF9Fu);
}

/* In one of the lists that tell a language. */
static bool one_of(unsigned list, uint32_t cp) {
  const uint32_t count = head(list);
  return find_u16(head(list + AT_OWN_CHINA - HEAD_OWN_CHINA), count, cp) < count;
}

MpxCjkForm mpx_cjk_form_of(const char *text, size_t len, MpxCjkForm otherwise) {
  const char *p = text, *end = text + len;
  MpxCjkForm form = otherwise;
  bool sure = false;
  while (p < end) {
    const uint32_t cp = mpx_cjk_next(&p, end);
    if (is_kana(cp) || is_hangul(cp))
      return MPX_CJK_FORM_JAPAN;
    if (sure || cp < 0x4E00u || cp >= 0xA000u)
      continue;
    if (one_of(HEAD_OWN_CHINA, cp)) {
      form = MPX_CJK_FORM_CHINA;
      sure = true;
    } else if (one_of(HEAD_OWN_TAIWAN, cp)) {
      form = MPX_CJK_FORM_TAIWAN;
      sure = true;
    } else if (form == MPX_CJK_FORM_CHINA && one_of(HEAD_OLDER, cp)) {
      form = MPX_CJK_FORM_TAIWAN; /* Not simplified, so perhaps the other. */
    }
  }
  return form;
}

uint32_t mpx_cjk_next(const char **p, const char *end) {
  enum { LEADS = 19, VOWELS = 21, TAILS = 28 };
  const uint32_t cp = mpx_utf8_next(p, end);
  const char *after = *p;
  if (cp >= 0x3046u && cp <= 0x30DBu && after < end) {
    const uint32_t mark = mpx_utf8_next(&after, end);
    const uint32_t row = cp >= 0x30A0u ? cp - 0x60u : cp;
    const bool h = row >= 0x306Fu && row <= 0x307Bu;
    /* Ka to to come in pairs, with a small tsu between, and ha to ho by three. */
    const bool voiced = (row >= 0x304Bu && row <= 0x3062u && (row & 1u) != 0u) ||
                        (row >= 0x3064u && row <= 0x3068u && (row & 1u) == 0u) ||
                        (h && (row - 0x306Fu) % 3u == 0u);
    if (mark == 0x3099u && (voiced || row == 0x3046u)) {
      *p = after;
      return voiced ? cp + 1u : cp + 0x4Eu; /* Vu came late, at the end. */
    }
    if (mark == 0x309Au && h && (row - 0x306Fu) % 3u == 0u) {
      *p = after;
      return cp + 2u;
    }
  } else if (cp >= 0x1100u && cp < 0x1100u + LEADS && after < end) {
    const uint32_t vowel = mpx_utf8_next(&after, end) - 0x1161u;
    if (vowel < VOWELS) {
      uint32_t whole = 0xAC00u + ((cp - 0x1100u) * VOWELS + vowel) * TAILS;
      *p = after;
      const uint32_t tail =
          after < end ? mpx_utf8_next(&after, end) - 0x11A7u : 0u;
      if (tail > 0u && tail < TAILS) {
        *p = after;
        whole += tail;
      }
      return whole;
    }
  }
  /* A letter and its accents, one at a time. */
  uint32_t whole = cp;
  for (after = *p; after < end && (uint8_t)*after >= 0xCCu &&
                   (uint8_t)*after <= 0xCDu;) {
    const uint32_t both = mpx_font_compose(whole, mpx_utf8_next(&after, end));
    if (both == 0u)
      break;
    whole = both;
    *p = after;
  }
  return whole;
}

static bool in_list(const uint16_t *list, size_t count, uint32_t cp) {
  for (size_t i = 0u; i < count; ++i)
    if (list[i] == cp)
      return true;
  return false;
}

bool mpx_cjk_opens(uint32_t cp) {
  static const uint16_t marks[] = {'(',    '[',    '{',    0x2018, 0x201C,
                                   0x3008, 0x300A, 0x300C, 0x300E, 0x3010,
                                   0x3014, 0x3016, 0x3018, 0x301D, 0xFF04,
                                   0xFF08, 0xFF3B, 0xFF5B, 0xFF5F, 0xFFE5};
  return in_list(marks, sizeof(marks) / sizeof(marks[0]), cp);
}

/* Closing marks, small kana and long vowels: they belong to what is before. */
static bool closes(uint32_t cp) {
  static const uint16_t marks[] = {
      '!',    '%',    ')',    ',',    '.',    ':',    ';',    '?',    ']',
      '}',    0x00B7, 0x2019, 0x201D, 0x2025, 0x2026, 0x3001, 0x3002, 0x3005,
      0x3009, 0x300B, 0x300D, 0x300F, 0x3011, 0x3015, 0x3017, 0x3019, 0x301C,
      0x301F, 0x303B, 0x3041, 0x3043, 0x3045, 0x3047, 0x3049, 0x3063, 0x3083,
      0x3085, 0x3087, 0x308E, 0x3095, 0x3096, 0x309B, 0x309C, 0x309D, 0x309E,
      0x30A1, 0x30A3, 0x30A5, 0x30A7, 0x30A9, 0x30C3, 0x30E3, 0x30E5, 0x30E7,
      0x30EE, 0x30F5, 0x30F6, 0x30FB, 0x30FC, 0x30FD, 0x30FE, 0xFF01, 0xFF05,
      0xFF09, 0xFF0C, 0xFF0E, 0xFF1A, 0xFF1B, 0xFF1F, 0xFF3D, 0xFF5D, 0xFF5E,
      0xFF60};
  return in_list(marks, sizeof(marks) / sizeof(marks[0]), cp) ||
         (cp >= 0x31F0u && cp < 0x3200u);
}

bool mpx_cjk_breaks(uint32_t before, uint32_t after) {
  if (closes(after) || mpx_cjk_opens(before) || before == ' ' || after == ' ')
    return false;
  const bool a = before >= 0x2E80u && !is_hangul(before);
  const bool b = after >= 0x2E80u && !is_hangul(after);
  return (a || b) && (mpx_cjk_has(before) || mpx_cjk_has(after));
}

/* ---- A sheet of cells -------------------------------------------------------- */

void mpx_cjk_sheet_next(MpxCjkSheet *sheet) {
  ++sheet->frame;
  sheet->now = 0u;
}

const MpxCjkCell *mpx_cjk_cell(MpxCjkSheet *sheet, uint32_t cp, uint8_t font_px,
                               const MpxCjkInk **fresh) {
  static MpxCjkInk ink;
  /* Codepoints need 19 bits. */
  const uint32_t key = cp | (uint32_t)font_px << 20;
  uint16_t *chain = &sheet->chains[(key * UINT32_C(2654435761) >> 16) %
                                   (uint32_t)MPX_CJK_CELLS];
  *fresh = NULL;
  for (uint16_t i = *chain; i != 0u; i = sheet->cells[i - 1u].next) {
    MpxCjkCell *cell = &sheet->cells[i - 1u];
    if (cell->key == key) {
      cell->used = sheet->frame;
      return cell;
    }
  }
  static const MpxCjkCell later; /* No size, so nothing to draw yet. */
  if (sheet->most != 0u && sheet->now == sheet->most)
    return &later;
  uint16_t best = 0u;
  for (uint16_t i = 1u; i <= MPX_CJK_CELLS; ++i) {
    const MpxCjkCell *cell = &sheet->cells[i - 1u];
    if (cell->key == 0u) {
      best = i;
      break;
    }
    if (cell->used + sheet->safe < sheet->frame &&
        (best == 0u || cell->used < sheet->cells[best - 1u].used))
      best = i;
  }
  if (best == 0u || !mpx_cjk_draw(cp, font_px, true, &ink) ||
      ink.width > MPX_CJK_CELL) {
    ++sheet->full;
    return NULL;
  }
  /* A rare letter with a mark above and a tail is a line taller. */
  if (ink.height > MPX_CJK_CELL)
    ink.height = MPX_CJK_CELL;
  MpxCjkCell *cell = &sheet->cells[best - 1u];
  if (cell->key != 0u) {
    uint16_t *link = &sheet->chains[(cell->key * UINT32_C(2654435761) >> 16) %
                                    (uint32_t)MPX_CJK_CELLS];
    while (*link != best)
      link = &sheet->cells[*link - 1u].next;
    *link = cell->next;
  }
  *cell = (MpxCjkCell){key,           sheet->frame,  ink.width, ink.height,
                       ink.bearing_x, ink.bearing_y, *chain};
  *chain = best;
  ++sheet->drawn;
  ++sheet->now;
  *fresh = &ink;
  return cell;
}
