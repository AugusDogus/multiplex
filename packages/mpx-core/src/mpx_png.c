#include "mpx_png.h"
#include <string.h>

/* The compressed bytes, which IDAT chunks may cut anywhere. */
typedef struct {
  const uint8_t *p, *end;
  size_t chunk; /* Left of this one. */
  uint32_t bits;
  unsigned held;
  bool bad;
} Input;

typedef struct {
  uint16_t counts[16], symbols[288];
} Huffman;

typedef struct {
  uint8_t *out;
  size_t len, cap;
} Output;

static uint32_t be32(const uint8_t *p) {
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* A chunk is its length, a name, the bytes and a checksum. */
static bool chunk_fits(const uint8_t *p, const uint8_t *end) {
  return (size_t)(end - p) >= 12u && be32(p) <= (size_t)(end - p) - 12u;
}

static unsigned next_byte(Input *in) {
  while (in->chunk == 0u) {
    const uint8_t *header = in->p + 4;
    if ((size_t)(in->end - in->p) < 4u || !chunk_fits(header, in->end) ||
        memcmp(header + 4, "IDAT", 4)) {
      in->bad = true;
      return 0u;
    }
    in->chunk = be32(header);
    in->p = header + 8;
  }
  --in->chunk;
  return *in->p++;
}

static uint32_t take_bits(Input *in, unsigned n) {
  while (in->held < n) {
    in->bits |= (uint32_t)next_byte(in) << in->held;
    in->held += 8u;
  }
  const uint32_t value = in->bits & ((UINT32_C(1) << n) - 1u);
  in->bits >>= n;
  in->held -= n;
  return value;
}

/* False when more codes are given than there are. */
static bool build(Huffman *h, const uint8_t *lengths, unsigned n) {
  uint16_t at[16];
  int left = 1;
  memset(h->counts, 0, sizeof(h->counts));
  for (unsigned i = 0u; i < n; ++i)
    ++h->counts[lengths[i]];
  h->counts[0] = 0u;
  at[0] = at[1] = 0u;
  for (unsigned i = 1u; i < 16u; ++i) {
    left = left * 2 - h->counts[i];
    if (left < 0)
      return false;
    if (i < 15u)
      at[i + 1u] = (uint16_t)(at[i] + h->counts[i]);
  }
  for (unsigned i = 0u; i < n; ++i)
    if (lengths[i] != 0u)
      h->symbols[at[lengths[i]]++] = (uint16_t)i;
  return true;
}

static unsigned decode(Input *in, const Huffman *h) {
  int code = 0, first = 0, index = 0;
  for (unsigned i = 1u; i < 16u; ++i) {
    code |= (int)take_bits(in, 1u);
    const int count = h->counts[i];
    if (code - count < first)
      return h->symbols[index + (code - first)];
    index += count;
    first = (first + count) * 2;
    code *= 2;
  }
  in->bad = true;
  return 0u;
}

static bool stored(Input *in, Output *o) {
  in->bits = 0u;
  in->held = 0u;
  const uint32_t n = take_bits(in, 16u), check = take_bits(in, 16u);
  if (in->bad || (n ^ check) != 0xFFFFu || n > o->cap - o->len)
    return false;
  for (uint32_t i = 0u; i < n; ++i)
    o->out[o->len++] = (uint8_t)next_byte(in);
  return !in->bad;
}

static bool compressed(Input *in, Output *o, const Huffman *lengths,
                       const Huffman *distances) {
  static const uint16_t base[] = {3,  4,  5,  6,  7,  8,  9,  10,  11,  13,
                                  15, 17, 19, 23, 27, 31, 35, 43,  51,  59,
                                  67, 83, 99, 115, 131, 163, 195, 227, 258};
  static const uint8_t extra[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                  2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
  static const uint16_t far_base[] = {
      1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
      193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
  for (;;) {
    const unsigned symbol = decode(in, lengths);
    if (in->bad)
      return false;
    if (symbol == 256u)
      return true;
    if (symbol < 256u) {
      if (o->len == o->cap)
        return false;
      o->out[o->len++] = (uint8_t)symbol;
      continue;
    }
    if (symbol > 285u)
      return false;
    const size_t n = base[symbol - 257u] + take_bits(in, extra[symbol - 257u]);
    const unsigned d = decode(in, distances);
    if (in->bad || d > 29u)
      return false;
    const size_t back = far_base[d] + take_bits(in, d < 4u ? 0u : d / 2u - 1u);
    if (in->bad || back > o->len || n > o->cap - o->len)
      return false;
    for (size_t i = 0u; i < n; ++i, ++o->len)
      o->out[o->len] = o->out[o->len - back];
  }
}

static bool tables(Input *in, unsigned kind, Huffman *lengths,
                   Huffman *distances) {
  uint8_t sizes[320];
  if (kind == 1u) {
    for (unsigned i = 0u; i < 288u; ++i)
      sizes[i] = i < 144u ? 8u : i < 256u ? 9u : i < 280u ? 7u : 8u;
    memset(&sizes[288], 5, 30u);
    return build(lengths, sizes, 288u) && build(distances, &sizes[288], 30u);
  }
  static const uint8_t order[] = {16, 17, 18, 0, 8,  7, 9,  6, 10, 5,
                                  11, 4,  12, 3, 13, 2, 14, 1, 15};
  const unsigned literals = take_bits(in, 5u) + 257u,
                 far = take_bits(in, 5u) + 1u, codes = take_bits(in, 4u) + 4u;
  if (in->bad || literals > 286u || far > 30u)
    return false;
  memset(sizes, 0, 19u);
  for (unsigned i = 0u; i < codes; ++i)
    sizes[order[i]] = (uint8_t)take_bits(in, 3u);
  if (!build(lengths, sizes, 19u))
    return false;
  for (unsigned i = 0u; i < literals + far;) {
    const unsigned symbol = decode(in, lengths);
    if (in->bad)
      return false;
    if (symbol < 16u) {
      sizes[i++] = (uint8_t)symbol;
      continue;
    }
    if (symbol == 16u && i == 0u)
      return false;
    const uint8_t value = symbol == 16u ? sizes[i - 1u] : 0u;
    unsigned again = symbol == 16u   ? 3u + take_bits(in, 2u)
                     : symbol == 17u ? 3u + take_bits(in, 3u)
                                     : 11u + take_bits(in, 7u);
    if (again > literals + far - i)
      return false;
    while (again-- > 0u)
      sizes[i++] = value;
  }
  return !in->bad && build(lengths, sizes, literals) &&
         build(distances, &sizes[literals], far);
}

static bool inflate(Input *in, Output *o) {
  /* Deflate with a window of 32 KB at most, and no preset dictionary. */
  uint32_t header = take_bits(in, 8u) << 8;
  header |= take_bits(in, 8u);
  if (in->bad || (header >> 8 & 15u) != 8u || (header & 0x20u) != 0u ||
      header % 31u != 0u)
    return false;
  Huffman lengths, distances;
  bool last = false;
  while (!last) {
    last = take_bits(in, 1u) != 0u;
    const unsigned kind = take_bits(in, 2u);
    if (in->bad || kind == 3u ||
        !(kind == 0u ? stored(in, o)
                     : tables(in, kind, &lengths, &distances) &&
                           compressed(in, o, &lengths, &distances)))
      return false;
  }
  return o->len == o->cap;
}

static uint8_t nearest(int left, int up, int corner) {
  const int guess = left + up - corner;
  const int a = guess > left ? guess - left : left - guess;
  const int b = guess > up ? guess - up : up - guess;
  const int c = guess > corner ? guess - corner : corner - guess;
  return (uint8_t)(a <= b && a <= c ? left : b <= c ? up : corner);
}

/* Each row begins with how its bytes differ from the ones around them. */
static bool unfilter(uint8_t *raw, size_t row, uint32_t height, size_t step) {
  for (uint32_t y = 0u; y < height; ++y) {
    uint8_t *at = raw + y * (row + 1u) + 1u;
    const uint8_t filter = at[-1];
    if (filter > 4u)
      return false;
    for (size_t x = 0u; x < row; ++x) {
      const int left = x >= step ? at[x - step] : 0;
      const int up = y > 0u ? at[(ptrdiff_t)x - (ptrdiff_t)row - 1] : 0;
      const int corner =
          y > 0u && x >= step
              ? at[(ptrdiff_t)x - (ptrdiff_t)row - 1 - (ptrdiff_t)step]
              : 0;
      at[x] = (uint8_t)(at[x] + (filter == 1u   ? left
                                 : filter == 2u ? up
                                 : filter == 3u ? (left + up) / 2
                                 : filter == 4u ? nearest(left, up, corner)
                                                : 0));
    }
  }
  return true;
}

MpxStatus mpx_png_decode_rgba(const uint8_t *png, size_t png_len,
                              uint8_t *out_rgba, size_t out_cap, uint32_t max_w,
                              uint32_t max_h, uint32_t *width,
                              uint32_t *height) {
  static const uint8_t signature[] = {137, 80, 78, 71, 13, 10, 26, 10};
  if (png == NULL || out_rgba == NULL || width == NULL || height == NULL)
    return MPX_ERR_INVALID_ARG;
  const uint8_t *p = png + 8, *end = png + png_len;
  if (png_len < 33u || memcmp(png, signature, 8u) || be32(p) != 13u ||
      memcmp(p + 4, "IHDR", 4))
    return MPX_ERR_PARSE;
  const uint32_t w = be32(p + 8), h = be32(p + 12);
  const unsigned depth = p[16], type = p[17];
  /* Grey, color, palette, grey and alpha, color and alpha. */
  const unsigned channels = type == 0u || type == 3u ? 1u
                            : type == 2u             ? 3u
                            : type == 4u             ? 2u
                            : type == 6u             ? 4u
                                                     : 0u;
  if (w == 0u || h == 0u || channels == 0u || p[18] != 0u || p[19] != 0u)
    return MPX_ERR_PARSE;
  if (p[20] != 0u || !(depth == 8u || (type == 3u && (depth == 1u || depth == 2u ||
                                                     depth == 4u))))
    return MPX_ERR_UNSUPPORTED;
  if (w > max_w || h > max_h || w > 0xFFFFu || h > 0xFFFFu ||
      ((size_t)w * 4u + 1u) > out_cap / h)
    return MPX_ERR_CAPACITY;

  const uint8_t *colors = NULL, *alphas = NULL;
  uint32_t color_count = 0u, alpha_count = 0u;
  for (p += 25; ; p += 12u + be32(p)) {
    if (!chunk_fits(p, end))
      return MPX_ERR_PARSE;
    if (!memcmp(p + 4, "IDAT", 4))
      break;
    if (!memcmp(p + 4, "PLTE", 4)) {
      colors = p + 8;
      color_count = be32(p) / 3u;
    } else if (!memcmp(p + 4, "tRNS", 4) && type == 3u) {
      alphas = p + 8;
      alpha_count = be32(p);
    }
  }
  if (type == 3u && colors == NULL)
    return MPX_ERR_PARSE;

  /* Unpacked at the end of the buffer, so that the pixels, made from the first
   * on, never reach a byte that is still to be read. */
  const size_t row = ((size_t)w * channels * depth + 7u) / 8u;
  const size_t size = (row + 1u) * h;
  uint8_t *raw = out_rgba + (out_cap - size);
  Input in = {.p = p + 8, .end = end, .chunk = be32(p)};
  Output o = {.out = raw, .cap = size};
  if (!inflate(&in, &o) ||
      !unfilter(raw, row, h, channels * depth < 8u ? 1u : channels))
    return MPX_ERR_PARSE;
  uint8_t *to = out_rgba;
  for (uint32_t y = 0u; y < h; ++y) {
    const uint8_t *from = raw + y * (row + 1u) + 1u;
    for (uint32_t x = 0u; x < w; ++x, to += 4) {
      uint8_t px[4] = {0u, 0u, 0u, 255u};
      if (type == 3u) {
        const unsigned shift = 8u - depth - x * depth % 8u;
        const uint32_t i = (uint32_t)(from[x * depth / 8u] >> shift) &
                           ((1u << depth) - 1u);
        if (i >= color_count)
          return MPX_ERR_PARSE;
        memcpy(px, &colors[i * 3u], 3u);
        px[3] = i < alpha_count ? alphas[i] : 255u;
      } else {
        const uint8_t *s = &from[x * channels];
        const bool grey = channels < 3u;
        px[0] = s[0];
        px[1] = grey ? s[0] : s[1];
        px[2] = grey ? s[0] : s[2];
        if (channels == 2u || channels == 4u)
          px[3] = s[channels - 1u];
      }
      memcpy(to, px, 4u);
    }
  }
  *width = w;
  *height = h;
  return MPX_OK;
}
