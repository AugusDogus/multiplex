#include "../cinema.h"
#include <stdio.h>

/* One 4x4 RGB565 tile fills a 32-byte GX cache line. The PowerPC compiler
 * writes these 16-bit literals in native big-endian order. */
static void bake(const char *name, unsigned w, unsigned h, bool backdrop) {
  printf("enum { %s_W = %u, %s_H = %u };\n", name, w, name, h);
  printf("_Alignas(32) static uint16_t %s[][%u] = {\n", name, w * h);
  for (unsigned shelf = 1; shelf <= 5; ++shelf) {
    for (unsigned item = 1; item <= 6; ++item) {
      unsigned id = shelf * 100 + item;
      puts("{");
      for (unsigned y = 0; y < h; y += 4) {
        for (unsigned x = 0; x < w; x += 4) {
          for (unsigned i = 0; i < 16; ++i) {
            double u = (x + i % 4 + 0.5) / w;
            double v = (y + i / 4 + 0.5) / h;
            /* Crop the 1.85:1 orbital scene to fit the wider hero quad. */
            if (backdrop && id == 101) {
              v = 0.5 + (v - 0.5) * 1.85 * h / w;
            }
            double bias = 0.5 + bayer4x4_dither((int32_t)(i % 4), (int32_t)(i / 4));
            RgbF c = synth_cinema_pixel(id, false, backdrop, u, v);
            unsigned r = (unsigned)(clamp01(c.r) * 31 + bias);
            unsigned g = (unsigned)(clamp01(c.g) * 63 + bias);
            unsigned b = (unsigned)(clamp01(c.b) * 31 + bias);
            printf("%u,", (r << 11) | (g << 5) | b);
          }
          putchar('\n');
        }
      }
      puts("},");
    }
  }
  puts("};");
}

int main(void) {
  bake("gx_posters", 112, 168, false);
  bake("gx_backdrops", 256, 112, true);
  return fflush(stdout) == 0 && !ferror(stdout) ? 0 : 1;
}
