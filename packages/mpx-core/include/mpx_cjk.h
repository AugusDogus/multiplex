#ifndef MPX_CJK_H
#define MPX_CJK_H

/*
 * Letters drawn from outlines at the size asked: Chinese, Japanese and Korean
 * (mpx_cjk.c.bin), and Greek, Cyrillic, Armenian, Georgian, rarer Latin ones and
 * symbols (mpx_cjk.c.letters.bin), both from scripts/generate-cjk-outlines.py.
 * Integers only, and no heap: a renderer keeps what it draws in a cache of its
 * own.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Added to a codepoint for the shape that China or Taiwan gives it. Without
 * either it has the Japanese one, if Japanese uses the character at all. */
enum { MPX_CJK_CHINA = 0x40000, MPX_CJK_TAIWAN = 0x50000 };

typedef enum MpxCjkForm {
  MPX_CJK_FORM_JAPAN = 0,
  MPX_CJK_FORM_CHINA,
  MPX_CJK_FORM_TAIWAN
} MpxCjkForm;

/* The largest picture of one letter, at the largest text size there is. */
enum { MPX_CJK_INK_MAX = 80 };

/* 4-bit coverage, two pixels to a byte with the left one high; rows start on a
 * byte. Bearings are from the pen on the baseline, down and right. */
typedef struct MpxCjkInk {
  uint8_t width, height;
  int8_t bearing_x, bearing_y;
  uint8_t stride;
  uint8_t rows[MPX_CJK_INK_MAX * MPX_CJK_INK_MAX / 2];
} MpxCjkInk;

/* Whether there is an outline for this codepoint, with a region or without. */
bool mpx_cjk_has(uint32_t codepoint);

/* Whether it is of East Asia, whose lines may break inside a word. */
static inline bool mpx_cjk_wide(uint32_t codepoint) {
  return codepoint >= 0x2E80u && mpx_cjk_has(codepoint);
}

/* The codepoint as a region writes it, or as it was where that is the same. */
uint32_t mpx_cjk_in(uint32_t codepoint, MpxCjkForm form);

/* The region whose shapes a text wants: Japanese if it has kana, Chinese if it
 * has a character only China or only Taiwan writes, else what was asked. */
MpxCjkForm mpx_cjk_form_of(const char *text, size_t len, MpxCjkForm otherwise);

/* Decodes one character, putting together what some file systems take apart: a
 * kana and its voicing mark, the letters of a Hangul syllable, or a letter and
 * its accents. */
uint32_t mpx_cjk_next(const char **p, const char *end);

/* Whether a line may end after one character and go on with the next. Chinese
 * and Japanese break anywhere but before closing and after opening marks.
 * Korean keeps its words whole, as Latin does. */
bool mpx_cjk_breaks(uint32_t before, uint32_t after);
/* An opening mark, which means nothing at the end of a line. */
bool mpx_cjk_opens(uint32_t codepoint);

/* How far the pen moves, beside Latin text of font_px. */
uint8_t mpx_cjk_advance(uint32_t codepoint, uint8_t font_px, bool crt);

/* How far a letter of the other alphabets goes above and below the baseline. Those
 * of East Asia fit any line, and give 0. */
void mpx_cjk_reach(uint32_t codepoint, uint8_t font_px, int32_t *up,
                   int32_t *down);

/* Draws one letter to stand beside Latin text of font_px. False without one. */
bool mpx_cjk_draw(uint32_t codepoint, uint8_t font_px, bool crt,
                  MpxCjkInk *out);

/* A sheet of small square cells for a GPU, each holding one letter at a time. A
 * cell drawn from since `safe` frames ago is never given to another letter, so
 * nothing on its way to the screen changes under it. Start from all zeros. */
enum { MPX_CJK_CELL = 32, MPX_CJK_CELLS = 256 };
typedef struct MpxCjkCell {
  uint32_t key;  /* What it holds; 0 is nothing. */
  uint32_t used; /* The last frame that drew from it. */
  uint8_t width, height;
  int8_t bearing_x, bearing_y;
  uint16_t next; /* In its chain, plus one. */
} MpxCjkCell;
typedef struct MpxCjkSheet {
  uint32_t frame, safe;
  uint32_t most, now; /* How many to draw anew in one frame, 0 for any number,
                         and how many this one has. */
  uint32_t drawn, full; /* Letters drawn anew, and turned away for want of room. */
  uint16_t chains[MPX_CJK_CELLS]; /* First cell by hash, plus one. */
  MpxCjkCell cells[MPX_CJK_CELLS];
} MpxCjkSheet;

/* Before the first letter of every frame. */
void mpx_cjk_sheet_next(MpxCjkSheet *sheet);

/* The cell holding a letter of a CRT face, or NULL when none is free. When it was
 * drawn anew, *fresh is its picture, to be copied to the cell before it shows.
 * A letter that must wait for a later frame gets a cell of no size, which is not
 * one of the sheet's. */
const MpxCjkCell *mpx_cjk_cell(MpxCjkSheet *sheet, uint32_t codepoint,
                               uint8_t font_px, const MpxCjkInk **fresh);

/* One pixel of it, 0..255. */
static inline uint8_t mpx_cjk_alpha(const uint8_t *rows, size_t stride,
                                    size_t x, size_t y) {
  const uint8_t two = rows[y * stride + (x >> 1)];
  return (uint8_t)(((x & 1u) != 0u ? two & 15u : two >> 4) * 17u);
}

#ifdef __cplusplus
}
#endif

#endif /* MPX_CJK_H */
