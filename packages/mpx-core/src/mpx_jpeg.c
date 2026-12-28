#include "mpx_jpeg.h"
#include <string.h>

typedef struct {
  const uint8_t *p;
  size_t left;
  unsigned byte, bits;
} Reader;

typedef struct {
  uint8_t id, quant, dc, ac;
  int32_t predictor;
} Component;

typedef struct {
  uint32_t width, height, nx, ny, restart;
  unsigned count, order[3];
  Component component[3];
} Frame;

static unsigned be16(const uint8_t *p) { return (unsigned)p[0] * 256u + p[1]; }

static const uint8_t *take(Reader *r, size_t n) {
  if (n > r->left)
    return NULL;
  const uint8_t *p = r->p;
  r->p += n;
  r->left -= n;
  return p;
}

static int marker(Reader *r) {
  if (r->left < 2 || *r->p != 0xff)
    return -1;
  while (r->left && *r->p == 0xff)
    take(r, 1);
  return r->left ? *take(r, 1) : -1;
}

static MpxStatus tables(MpxJpegWorkspace *ws, int tag, const uint8_t *p,
                        size_t n) {
  if (!n)
    return MPX_ERR_PARSE;
  while (n) {
    unsigned id = *p & 15u, type = *p++ >> 4;
    --n;
    if (id >= 4 || type > 1)
      return MPX_ERR_PARSE;
    if (tag == 0xdb) {
      if (type)
        return MPX_ERR_UNSUPPORTED;
      if (n < 64 || memchr(p, 0, 64))
        return MPX_ERR_PARSE;
      memcpy(ws->quant[id], p, 64);
      n -= 64;
      p += 64;
      continue;
    }
    if (n < 16)
      return MPX_ERR_PARSE;
    MpxJpegHuffman *h = type ? &ws->ac[id] : &ws->dc[id];
    unsigned total = 0, available = 1;
    for (unsigned i = 0; i < 16; ++i) {
      available *= 2;
      /* JPEG reserves the all-ones code for entropy padding. */
      if (p[i] >= available)
        return MPX_ERR_PARSE;
      available -= p[i];
      total += p[i];
    }
    if (!total || total > 256 || total > n - 16)
      return MPX_ERR_PARSE;
    memcpy(h->counts, p, 16);
    memcpy(h->symbols, p + 16, total);
    h->defined = true;
    p += 16 + total;
    n -= 16 + total;
  }
  return MPX_OK;
}

static MpxStatus frame_header(Frame *f, const uint8_t *p, size_t n) {
  if (f->count || n < 6 || n != 6u + 3u * p[5])
    return MPX_ERR_PARSE;
  f->height = be16(p + 1);
  f->width = be16(p + 3);
  f->count = p[5];
  if (!f->width || !f->height || !f->count)
    return MPX_ERR_PARSE;
  if (*p != 8 || (f->count != 1 && f->count != 3))
    return MPX_ERR_UNSUPPORTED;
  p += 6;
  for (unsigned i = 0; i < f->count; ++i, p += 3) {
    unsigned h = p[1] >> 4, v = p[1] & 15;
    if (!h || !v || h > 4 || v > 4 || p[2] >= 4)
      return MPX_ERR_PARSE;
    if (f->count == 3 && (h > 2 || v > 2 || (i && p[1] != 0x11)))
      return MPX_ERR_UNSUPPORTED;
    for (unsigned j = 0; j < i; ++j)
      if (f->component[j].id == p[0])
        return MPX_ERR_PARSE;
    f->component[i].id = p[0];
    f->component[i].quant = p[2];
    if (i == 0) {
      f->nx = f->count == 1 ? 1 : h;
      f->ny = f->count == 1 ? 1 : v;
    }
  }
  return MPX_OK;
}

static MpxStatus scan_header(Frame *f, const MpxJpegWorkspace *ws,
                             const uint8_t *p, size_t n) {
  if (!f->count || n < 4 || !*p || n != 4u + 2u * *p)
    return MPX_ERR_PARSE;
  if (*p != f->count || p[n - 3] || p[n - 2] != 63 || p[n - 1])
    return MPX_ERR_UNSUPPORTED;
  unsigned seen = 0;
  ++p;
  for (unsigned i = 0; i < f->count; ++i, p += 2) {
    unsigned j = 0;
    while (j < f->count && f->component[j].id != *p)
      ++j;
    if (j == f->count || (seen & (1u << j)))
      return MPX_ERR_PARSE;
    seen |= 1u << j;
    f->order[i] = j;
    Component *c = &f->component[j];
    c->dc = p[1] >> 4;
    c->ac = p[1] & 15;
    if (c->dc >= 4 || c->ac >= 4 || !ws->dc[c->dc].defined ||
        !ws->ac[c->ac].defined || !ws->quant[c->quant][0])
      return MPX_ERR_PARSE;
  }
  return MPX_OK;
}

static int bit(Reader *r) {
  if (!r->bits) {
    if (!r->left)
      return -1;
    r->byte = *take(r, 1);
    if (r->byte == 0xff && (!r->left || *take(r, 1) != 0))
      return -1;
    r->bits = 8;
  }
  return (int)((r->byte >> --r->bits) & 1u);
}

static int symbol(Reader *r, const MpxJpegHuffman *h) {
  unsigned index = 0, code = 0;
  for (unsigned i = 0; i < 16; ++i) {
    int b = bit(r);
    if (b < 0)
      return -1;
    code = code * 2 + (unsigned)b;
    if (code < h->counts[i])
      return h->symbols[index + code];
    index += h->counts[i];
    code -= h->counts[i];
  }
  return -1;
}

static bool receive(Reader *r, int size, int32_t *out) {
  int value = 0;
  for (int i = 0; i < size; ++i) {
    int b = bit(r);
    if (b < 0)
      return false;
    value = value * 2 + b;
  }
  if (size && value < (1 << (size - 1)))
    value -= (1 << size) - 1;
  *out = value;
  return true;
}

static uint8_t clamp_byte(int32_t v) {
  return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v;
}

/* Q14 C(k)/2 * cos((2x+1)k*pi/16). The mirrored output negates odd
 * frequencies. Keep two fractional bits between the separable passes. */
static const int16_t basis[4][8] = {
    {5793, 8035, 7568, 6811, 5793, 4551, 3135, 1598},
    {5793, 6811, 3135, -1598, -5793, -8035, -7568, -4551},
    {5793, 4551, -3135, -8035, -5793, 1598, 7568, 6811},
    {5793, 1598, -7568, -4551, 5793, 6811, -3135, -8035}};

static int32_t rounded(int64_t v, int scale) {
  return (int32_t)((v + (v < 0 ? -scale / 2 : scale / 2)) / scale);
}

static void idct(MpxJpegWorkspace *ws, uint8_t *dst) {
  for (unsigned pass = 0; pass < 2; ++pass) {
    const int32_t *src = pass ? ws->rows : ws->coeff;
    for (unsigned i = 0; i < 8; ++i, src += 8) {
      for (unsigned x = 0; x < 4; ++x) {
        int64_t even = 0, odd = 0;
        for (unsigned k = 0; k < 8; k += 2) {
          even += (int64_t)src[k] * basis[x][k];
          odd += (int64_t)src[k + 1] * basis[x][k + 1];
        }
        if (pass == 0) {
          ws->rows[x * 8 + i] = rounded(even + odd, 4096);
          ws->rows[(7 - x) * 8 + i] = rounded(even - odd, 4096);
        } else {
          dst[x * 8 + i] = clamp_byte(128 + rounded(even + odd, 65536));
          dst[(7 - x) * 8 + i] = clamp_byte(128 + rounded(even - odd, 65536));
        }
      }
    }
  }
}

static bool block(Reader *r, MpxJpegWorkspace *ws, Component *c, uint8_t *dst) {
  static const uint8_t zigzag[64] = {
      0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
      12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
      35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
      58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
  int size = symbol(r, &ws->dc[c->dc]);
  int32_t value;
  if (size < 0 || size > 11 || !receive(r, size, &value))
    return false;
  c->predictor += value;
  if (c->predictor < -2048 || c->predictor > 2047)
    return false;
  const uint8_t *q = ws->quant[c->quant];
  memset(ws->coeff, 0, sizeof(ws->coeff));
  ws->coeff[0] = c->predictor * q[0];
  unsigned k = 1;
  while (k < 64) {
    int ac = symbol(r, &ws->ac[c->ac]);
    if (ac < 0)
      return false;
    if (!ac)
      break;
    if (ac == 0xf0) {
      k += 16;
      if (k > 64)
        return false;
      continue;
    }
    k += (unsigned)ac >> 4;
    size = ac & 15;
    if (k >= 64 || !size || size > 10 || !receive(r, size, &value))
      return false;
    ws->coeff[zigzag[k]] = value * q[k];
    ++k;
  }
  if (k == 1)
    memset(dst, clamp_byte(128 + rounded(ws->coeff[0], 8)), 64);
  else
    idct(ws, dst);
  return true;
}

static void pixel(const MpxJpegWorkspace *ws, const Frame *f, unsigned x,
                  unsigned y, uint8_t *dst) {
  unsigned b = y / 8 * f->nx + x / 8;
  int luma = ws->blocks[b][(y % 8) * 8 + x % 8];
  unsigned chroma = y / f->ny * 8 + x / f->nx;
  int cb = f->count == 1 ? 0 : ws->blocks[4][chroma] - 128;
  int cr = f->count == 1 ? 0 : ws->blocks[5][chroma] - 128;
  /* Full-range BT.601, Q16. */
  dst[0] = clamp_byte(luma + rounded(91881 * cr, 65536));
  dst[1] = clamp_byte(luma - rounded(22554 * cb + 46802 * cr, 65536));
  dst[2] = clamp_byte(luma + rounded(116130 * cb, 65536));
  dst[3] = 255;
}

/* Where to hand over what is decoded, instead of keeping all of it. */
typedef struct Strips {
  uint32_t rows;
  MpxJpegStrip take;
  void *ctx;
} Strips;

static MpxStatus scan(Reader *r, MpxJpegWorkspace *ws, Frame *f, uint8_t *dst,
                      uint32_t w, uint32_t h, const Strips *strips) {
  uint32_t kept = 0; /* The row at the start of dst. */
  unsigned interval = 0, rst = 0;
  uint32_t dx = 8 * f->nx, dy = 8 * f->ny;
  uint32_t oy = 0;
  for (uint32_t y = 0; y < f->height; y += dy) {
    uint32_t ox = 0;
    uint32_t bottom =
        y + dy >= f->height ? h : ((y + dy) * h + f->height - 1) / f->height;
    for (uint32_t x = 0; x < f->width; x += dx) {
      if (f->restart && interval == f->restart) {
        r->bits = 0;
        if (marker(r) != (int)(0xd0 + rst))
          return MPX_ERR_PARSE;
        rst = (rst + 1) % 8;
        interval = 0;
        for (unsigned j = 0; j < f->count; ++j)
          f->component[j].predictor = 0;
      }
      ++interval;
      for (unsigned j = 0; j < f->count; ++j) {
        unsigned i = f->order[j];
        unsigned start = i == 0 ? 0 : 3 + i;
        unsigned count = i == 0 ? f->nx * f->ny : 1;
        for (unsigned k = 0; k < count; ++k)
          if (!block(r, ws, &f->component[i], ws->blocks[start + k]))
            return MPX_ERR_PARSE;
      }
      /* Invert floor(output * source / target) at each MCU edge. */
      uint32_t right =
          x + dx >= f->width ? w : ((x + dx) * w + f->width - 1) / f->width;
      for (uint32_t v = oy; v < bottom; ++v) {
        unsigned sy = v * f->height / h - y;
        for (uint32_t u = ox; u < right; ++u)
          pixel(ws, f, u * f->width / w - x, sy, dst + ((size_t)(v - kept) * w + u) * 4);
      }
      ox = right;
    }
    oy = bottom;
    if (strips && (oy - kept == strips->rows || oy == h)) {
      MpxStatus st = strips->take(strips->ctx, w, h, kept, oy - kept, dst);
      if (st != MPX_OK)
        return st;
      kept = oy;
    }
  }
  return marker(r) == 0xd9 ? MPX_OK : MPX_ERR_PARSE;
}

static MpxStatus decode(MpxJpegWorkspace *ws, const uint8_t *jpg, size_t jpg_len,
                        uint8_t *out_rgba, uint32_t out_w, uint32_t out_h,
                        size_t strip_bytes, Strips *strips, uint32_t *actual_w,
                        uint32_t *actual_h) {
  if (!ws || !jpg || !out_rgba || !out_w || !out_h || !actual_w || !actual_h)
    return MPX_ERR_INVALID_ARG;
  *actual_w = *actual_h = 0;
  Reader r = {jpg, jpg_len, 0, 0};
  if (marker(&r) != 0xd8)
    return MPX_ERR_PARSE;
  memset(ws, 0, sizeof(*ws));
  Frame f = {0};
  for (;;) {
    int tag = marker(&r);
    if (tag <= 0 || (tag >= 0xd0 && tag <= 0xd9))
      return MPX_ERR_PARSE;
    const uint8_t *len = take(&r, 2);
    if (!len || be16(len) < 2)
      return MPX_ERR_PARSE;
    size_t n = be16(len) - 2;
    const uint8_t *p = take(&r, n);
    if (!p)
      return MPX_ERR_PARSE;
    MpxStatus st;
    switch (tag) {
    case 0xc0:
      st = frame_header(&f, p, n);
      break;
    case 0xdb:
    case 0xc4:
      st = tables(ws, tag, p, n);
      break;
    case 0xdd:
      if (n != 2)
        return MPX_ERR_PARSE;
      f.restart = be16(p);
      continue;
    case 0xda: {
      st = scan_header(&f, ws, p, n);
      if (st != MPX_OK)
        return st;
      uint32_t w = out_w < f.width ? out_w : f.width;
      uint32_t h = out_h < f.height ? out_h : f.height;
      if (w * f.height < h * f.width)
        h = (w * f.height + f.width / 2) / f.width;
      else
        w = (h * f.width + f.height / 2) / f.height;
      if (!w)
        w = 1;
      if (!h)
        h = 1;
      if (w > SIZE_MAX / 4 / h)
        return MPX_ERR_BUFFER_TOO_SMALL;
      if (strips) {
        /* Whole blocks, which are 16 rows high at most, and nothing resized. */
        const size_t rows = strip_bytes / 4 / w & ~(size_t)15;
        if (w != f.width || h != f.height || !rows)
          return MPX_ERR_BUFFER_TOO_SMALL;
        if (!strips->rows || strips->rows > rows)
          strips->rows = (uint32_t)rows;
      }
      st = scan(&r, ws, &f, out_rgba, w, h, strips);
      if (st == MPX_OK) {
        *actual_w = w;
        *actual_h = h;
      }
      return st;
    }
    default:
      if ((tag >= 0xe0 && tag <= 0xef) || tag == 0xfe)
        continue;
      return MPX_ERR_UNSUPPORTED;
    }
    if (st != MPX_OK)
      return st;
  }
}

MpxStatus mpx_jpeg_decode_rgba(MpxJpegWorkspace *ws, const uint8_t *jpg,
                               size_t jpg_len, uint8_t *out_rgba,
                               uint32_t out_w, uint32_t out_h,
                               uint32_t *actual_w, uint32_t *actual_h) {
  return decode(ws, jpg, jpg_len, out_rgba, out_w, out_h, 0, NULL, actual_w,
                actual_h);
}

MpxStatus mpx_jpeg_decode_strips(MpxJpegWorkspace *ws, const uint8_t *jpg,
                                 size_t jpg_len, uint32_t max_w, uint32_t max_h,
                                 uint8_t *strip, size_t strip_bytes,
                                 uint32_t max_rows, MpxJpegStrip take,
                                 void *ctx) {
  uint32_t w, h;
  if (!take || max_rows % 16)
    return MPX_ERR_INVALID_ARG;
  Strips strips = {max_rows, take, ctx};
  return decode(ws, jpg, jpg_len, strip, max_w, max_h, strip_bytes, &strips, &w,
                &h);
}
