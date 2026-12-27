/* Every pixel of a picture lands in its own place of its tile. */
#include "ps5_tiles.h"

#include <assert.h>
#include <stdio.h>

enum { W = 1920, H = 1080, TILES = 15 * 9 };

static uint32_t rows[W * H];
static uint32_t tiles[(size_t)TILES * MPX_PS5_TILE_BYTES / 4u];

int main(void) {
  assert(mpx_ps5_tiled_bytes(W, H) == sizeof(tiles));
  for (uint32_t i = 0u; i < W * H; ++i) {
    rows[i] = i + 1u;
  }
  mpx_ps5_tile_picture(tiles, rows, W, H);
  size_t filled = 0u;
  for (size_t i = 0u; i < sizeof(tiles) / 4u; ++i) {
    filled += tiles[i] != 0u;
  }
  assert(filled == (size_t)W * H);
  for (uint32_t y = 0u; y < H; ++y) {
    for (uint32_t x = 0u; x < W; ++x) {
      const size_t tile = (size_t)(y / 128u) * 15u + x / 128u;
      const uint32_t at = mpx_ps5_tile_x(x % 128u) ^ mpx_ps5_tile_y(y % 128u);
      assert(at < MPX_PS5_TILE_BYTES);
      assert(tiles[(tile * MPX_PS5_TILE_BYTES + at) / 4u] == rows[y * W + x]);
    }
  }
  /* The order the display reads. A wrong bit here would scramble the picture. */
  assert(mpx_ps5_tile_x(4u) == 0x80u && mpx_ps5_tile_x(32u) == 0x800u &&
         mpx_ps5_tile_x(64u) == 0x8400u && mpx_ps5_tile_y(1u) == 0x10u &&
         mpx_ps5_tile_y(8u) == 0x1100u && mpx_ps5_tile_y(64u) == 0x4800u);
  puts("ps5 tiles: PASS");
  return 0;
}
