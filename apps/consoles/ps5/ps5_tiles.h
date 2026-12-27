#ifndef MPX_PS5_TILES_H
#define MPX_PS5_TILES_H

/*
 * The PS5's display does not read rows. A picture is stored in tiles of 128 by
 * 128 pixels, 64 KiB each, one row of tiles after the other. Which bits of x and
 * y make up a pixel's place in its tile follows the graphics chip's channels.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum { MPX_PS5_TILE = 128, MPX_PS5_TILE_BYTES = 0x10000 };

static inline uint32_t mpx_ps5_tile_x(uint32_t x) {
  return (x << 2 & 0xCu) ^ (x << 5 & 0x380u) ^ (x << 4 & 0x400u) ^
         (x << 6 & 0x800u) ^ (x << 9 & 0xA000u);
}
static inline uint32_t mpx_ps5_tile_y(uint32_t y) {
  return (y << 4 & 0x70u) ^ (y << 5 & 0xF00u) ^ (y << 9 & 0x1000u) ^
         (y << 8 & 0x4000u);
}

/* Bytes that a picture of this size takes in tiles. */
static inline size_t mpx_ps5_tiled_bytes(uint32_t width, uint32_t height) {
  return (size_t)((width + MPX_PS5_TILE - 1u) / MPX_PS5_TILE) *
         ((height + MPX_PS5_TILE - 1u) / MPX_PS5_TILE) * MPX_PS5_TILE_BYTES;
}

/* Width and height are multiples of 4. Four pixels of four rows lie together, 64
 * bytes that go out at once, as uncached memory wants them. */
static inline void mpx_ps5_tile_picture(void *out, const uint32_t *in,
                                        uint32_t width, uint32_t height) {
  const size_t across = (width + MPX_PS5_TILE - 1u) / MPX_PS5_TILE;
  uint32_t column[MPX_PS5_TILE / 4];
  for (uint32_t i = 0u; i < MPX_PS5_TILE / 4; ++i) {
    column[i] = mpx_ps5_tile_x(i * 4u);
  }
  for (uint32_t y = 0u; y < height; y += 4u) {
    uint8_t *tiles = (uint8_t *)out +
                     y / MPX_PS5_TILE * across * MPX_PS5_TILE_BYTES;
    const uint32_t line = mpx_ps5_tile_y(y % MPX_PS5_TILE);
    const uint32_t *row = in + (size_t)y * width;
    for (uint32_t x = 0u; x < width; x += 4u) {
      uint8_t *to = tiles + (size_t)(x / MPX_PS5_TILE) * MPX_PS5_TILE_BYTES +
                    (line ^ column[x % MPX_PS5_TILE / 4u]);
      for (uint32_t i = 0u; i < 4u; ++i) {
        memcpy(to + i * 16u, row + (size_t)i * width + x, 16u);
      }
    }
  }
}

#endif /* MPX_PS5_TILES_H */
