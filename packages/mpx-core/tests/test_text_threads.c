/* Several cores drawing text at once give the pixels that one core gives. The
 * threads draw pages of letters nobody has drawn before, starting with the first
 * letters of all, so they also open the font together. */
#define _POSIX_C_SOURCE 200809L
#include "mpx_cjk.h"
#include "mpx_fb_render.h"

#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

enum { W = 1280, H = 720, THREADS = 4, PAGES = 6, LINES = 18, LETTERS = 24 };

static MpxDrawList pages[PAGES], filler[3];
static uint32_t drawn[THREADS][W * H], alone[W * H];
static uint32_t sums[THREADS][PAGES][H];
static uint8_t pool[64];
static MpxFbRenderer renderer;
static pthread_barrier_t begin;

static void draw(const MpxDrawList *list, uint32_t *pixels, bool crt) {
  MpxFbRenderer own = renderer;
  const MpxFbTarget target = {pixels, W, H, W, MPX_FB_PIX_ARGB8888, crt};
  assert(mpx_fb_render_drawlist(&own, &target, list) == MPX_OK);
  assert(own.glyphs_rendered > LINES * LETTERS / 2);
}

static void sum_rows(const uint32_t *pixels, uint32_t rows[H]) {
  for (size_t y = 0u; y < H; ++y) {
    rows[y] = UINT32_C(2166136261);
    for (size_t x = 0u; x < W; ++x)
      rows[y] = (rows[y] ^ pixels[y * W + x]) * UINT32_C(16777619);
  }
}

static void *draw_pages(void *arg) {
  const size_t me = (size_t)((uint32_t(*)[W * H])arg - drawn);
  for (size_t i = 0u; i < PAGES; ++i) {
    pthread_barrier_wait(&begin);
    draw(&pages[i], drawn[me], i % 2u != 0u);
    sum_rows(drawn[me], sums[me][i]);
  }
  return NULL;
}

static size_t put(char *out, uint32_t cp) {
  if (cp < 0x800u) {
    out[0] = (char)(0xC0u | cp >> 6);
    out[1] = (char)(0x80u | (cp & 0x3Fu));
    return 2u;
  }
  out[0] = (char)(0xE0u | cp >> 12);
  out[1] = (char)(0x80u | (cp >> 6 & 0x3Fu));
  out[2] = (char)(0x80u | (cp & 0x3Fu));
  return 3u;
}

/* The next letter with an outline: Greek, Cyrillic, Armenian, Georgian and
 * Vietnamese, then kana, Chinese and Korean. */
static uint32_t next_letter(unsigned script) {
  static uint32_t at[4] = {0x370u, 0x3041u, 0x4E00u, 0xAC00u};
  do {
    at[script]++;
    if (script == 0u && at[script] == 0x1F00u)
      at[script] = 0x370u;
    if (script == 1u && at[script] == 0x3100u)
      at[script] = 0x3041u;
  } while (!mpx_cjk_has(at[script]));
  return at[script];
}

static void write_page(MpxDrawList *list, unsigned page) {
  static const uint8_t sizes[] = {16u, 24u, 32u, 40u};
  assert(mpx_drawlist_reset(list, MPX_TIER_3) == MPX_OK);
  for (unsigned line = 0u; line < LINES; ++line) {
    char text[LETTERS * 3 + 1];
    size_t len = 0u;
    for (unsigned i = 0u; i < LETTERS; ++i)
      len += put(text + len, next_letter((line + page) % 4u));
    text[len] = '\0';
    const MpxRect at = {0, (int16_t)(line * 40u), W, 40};
    assert(mpx_draw_glyph_run(list, at, text, 0xFFFFFFFFu, sizes[line / 4u % 4u],
                              MPX_ALIGN_LEFT, 0u) == MPX_OK);
  }
}

int main(void) {
  static uint32_t expected[H];
  pthread_t threads[THREADS];
  mpx_fb_renderer_init(&renderer, pool, sizeof(pool));
  for (unsigned i = 0u; i < PAGES; ++i)
    write_page(&pages[i], i);
  for (unsigned i = 0u; i < 3u; ++i)
    write_page(&filler[i], i);
  assert(pthread_barrier_init(&begin, NULL, THREADS) == 0);
  for (size_t i = 0u; i < THREADS; ++i)
    assert(pthread_create(&threads[i], NULL, draw_pages, drawn[i]) == 0);
  for (size_t i = 0u; i < THREADS; ++i)
    assert(pthread_join(threads[i], NULL) == 0);
  /* Push out what the threads kept, or a spoiled letter would be used again. */
  for (unsigned i = 0u; i < 3u; ++i)
    draw(&filler[i], alone, false);
  for (size_t i = 0u; i < PAGES; ++i) {
    draw(&pages[i], alone, i % 2u != 0u);
    sum_rows(alone, expected);
    for (size_t t = 0u; t < THREADS; ++t)
      assert(memcmp(sums[t][i], expected, sizeof(expected)) == 0);
  }
  puts("text from several threads: PASS");
  return 0;
}
