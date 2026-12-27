#ifndef MPX_FB_PRIMS_H
#define MPX_FB_PRIMS_H

/*
 * What mpx_fb_render.c draws a frame with, in target pixels. mpx_fb_prims.c has
 * the fast versions. tests/fb_reference.c has the plain ones, a pixel at a
 * time, which say what every pixel must be.
 */

#include "mpx_fb_render.h"

typedef struct FbRectI32 {
  int32_t x0, y0, x1, y1;
} FbRectI32;

static inline FbRectI32 rect_intersect(FbRectI32 a, FbRectI32 b) {
  FbRectI32 out;
  out.x0 = a.x0 > b.x0 ? a.x0 : b.x0;
  out.y0 = a.y0 > b.y0 ? a.y0 : b.y0;
  out.x1 = a.x1 < b.x1 ? a.x1 : b.x1;
  out.y1 = a.y1 < b.y1 ? a.y1 : b.y1;
  return out;
}

void mpx_fb_clear(const MpxFbTarget *t, FbRectI32 area, MpxColor color);
void mpx_fb_round_rect(const MpxFbTarget *t, FbRectI32 rc, FbRectI32 clip,
                       MpxColor fill, MpxColor border, int32_t stroke_px,
                       int32_t radius_px);
void mpx_fb_gradient(const MpxFbTarget *t, FbRectI32 rc, FbRectI32 clip,
                     const MpxDrawCmd *cmd, int32_t radius_px);
void mpx_fb_shadow(const MpxFbTarget *t, FbRectI32 rc, FbRectI32 clip,
                   MpxColor color, int32_t radius_px, int32_t spread_px);
/* slot is NULL when there is no such texture. */
void mpx_fb_texture(const MpxFbTarget *t, FbRectI32 rc, FbRectI32 clip,
                    const MpxDrawCmd *cmd, const MpxFbTexSlot *slot,
                    const uint8_t *pixels, int32_t radius_px);
void mpx_fb_video(const MpxFbTarget *t, FbRectI32 rc, FbRectI32 clip,
                  const MpxDrawCmd *cmd, const MpxFbVideoFrame *frame,
                  int32_t radius_px);
/* One color through a row of coverage, at (x, y). It lies inside the target. */
void mpx_fb_mask_row(const MpxFbTarget *t, int32_t x, int32_t y, int32_t n,
                     MpxColor color, const uint8_t *mask);

/* The offline catalog's stand-in for artwork, u and v in 0..256. */
void mpx_fb_cinema_rgb(uint32_t tex_id, int32_t u_q8, int32_t v_q8, int32_t x,
                       int32_t y, uint8_t *r, uint8_t *g, uint8_t *b);

/* Signed distance to a rounded box in sixteenths of a pixel, below 0 inside,
 * and the coverage of a pixel that far from the edge. */
int32_t mpx_fb_round_box_q4(int32_t dx, int32_t dy, int32_t w, int32_t h,
                            int32_t radius, uint8_t corners);
uint32_t mpx_fb_isqrt(uint32_t n);
static inline uint8_t mpx_fb_coverage(int32_t d_q4) {
  if (d_q4 <= -8) {
    return 255u;
  }
  if (d_q4 >= 8) {
    return 0u;
  }
  return (uint8_t)(((8 - d_q4) * 255 + 8) / 16);
}

/* How a texture's own crop and the clipped part of its tile combine, in 1/256
 * texels. */
typedef struct FbTexSpan {
  int64_t x0, width, y0, height;
} FbTexSpan;
FbTexSpan mpx_fb_cover(const MpxDrawCmd *cmd, const MpxFbTexSlot *slot,
                       int32_t w, int32_t h);
/* Where a video frame lies in its plane, black bars left out. */
FbRectI32 mpx_fb_fit_video(FbRectI32 rc, const MpxFbVideoFrame *frame);

/* Ordered dither, -2 to 1. */
static inline int32_t mpx_fb_dither(int32_t x, int32_t y) {
  static const int8_t bayer4x4[16] = {-8, 0, -6, 2, 4,  -4, 6,  -2,
                                      -5, 3, -7, 1, 7,  -1, 5,  -3};
  return bayer4x4[((y & 3) << 2) | (x & 3)] >> 2;
}

#endif /* MPX_FB_PRIMS_H */
