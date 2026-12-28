#ifndef MPX_VIDEO_BT601_H
#define MPX_VIDEO_BT601_H

/*
 * For graphics chips that turn YUV into RGB by themselves, and only know
 * BT.601. Restates one 2x2 block of a limited-range BT.709 picture so that the
 * chip arrives at the right colors.
 */
#include <stdint.h>

typedef struct MpxBt601Block {
  int32_t y_add; /* for all four */
  uint8_t u, v;
} MpxBt601Block;

static inline uint8_t mpx_bt601_clamp(int32_t v) {
  return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

static inline MpxBt601Block mpx_bt601_from_bt709(uint8_t u, uint8_t v) {
  const int32_t cb = u - 128, cr = v - 128;
  return (MpxBt601Block){
      .y_add = (25 * cb + 49 * cr + 128) >> 8,
      .u = mpx_bt601_clamp(u + ((-3 * cb - 28 * cr + 128) >> 8)),
      .v = mpx_bt601_clamp(v + ((-19 * cb - 4 * cr + 128) >> 8))};
}

#endif /* MPX_VIDEO_BT601_H */
