#ifndef MPX_JPEG_H
#define MPX_JPEG_H

#include "mpx_core.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MpxJpegHuffman {
  uint8_t counts[16], symbols[256];
  bool defined;
} MpxJpegHuffman;

/* Scratch for one interleaved MCU, independent of source dimensions. */
typedef struct MpxJpegWorkspace {
  MpxJpegHuffman dc[4], ac[4];
  uint8_t quant[4][64];
  uint8_t blocks[6][64];
  int32_t coeff[64], rows[64];
} MpxJpegWorkspace;

/* Decode one baseline grayscale or YCbCr scan. Fit within out_w x out_h
 * preserving aspect ratio, without enlarging. Only on success are the first
 * actual_w * actual_h * 4 bytes valid, packed in RGBA order without padding. */
MpxStatus mpx_jpeg_decode_rgba(MpxJpegWorkspace *ws, const uint8_t *jpg,
                               size_t jpg_len, uint8_t *out_rgba,
                               uint32_t out_w, uint32_t out_h,
                               uint32_t *actual_w, uint32_t *actual_h);

/* The same for a picture too large to hold: at its own size, which must be
 * within max_w x max_h, from the top down. `take` gets some rows of w x h at a
 * time, always as many but for the last, and up to max_rows when that is not 0,
 * a multiple of 16. */
typedef MpxStatus (*MpxJpegStrip)(void *ctx, uint32_t w, uint32_t h, uint32_t y,
                                  uint32_t rows, const uint8_t *rgba);
MpxStatus mpx_jpeg_decode_strips(MpxJpegWorkspace *ws, const uint8_t *jpg,
                                 size_t jpg_len, uint32_t max_w, uint32_t max_h,
                                 uint8_t *strip, size_t strip_bytes,
                                 uint32_t max_rows, MpxJpegStrip take,
                                 void *ctx);

#ifdef __cplusplus
}
#endif
#endif
