#ifndef MPX_PS2_GS_H
#define MPX_PS2_GS_H

/*
 * Turns the shared quad list (../dreamcast/dreamcast_pvr.h) into what the
 * Graphics Synthesizer reads: GIF packets, and pictures for its 4 MB of video
 * memory. Portable, without the PS2 SDK, so test_console_hals.c can read the
 * packets back and compare the result with the software renderer.
 *
 * Video memory, in pages of 8 KB:
 *
 *   two frames of 640x480, 32 bit     300
 *   letters (8 bit) and their palettes 33
 *   letters of mpx_cjk.h (4 bit)       16
 *   the film, 32 bit                   24
 *   artwork                           139
 *
 * What is sent for a frame is a head, with the next picture of a film, and a page.
 * The page can be sent again as it is, so a film costs little more than its
 * pictures.
 *
 * More artwork than fits stays in main memory and is sent again when a frame
 * needs it. The GS does everything in order, so a picture can be replaced in the
 * middle of a frame, after the quads that used it.
 */
#include "../dreamcast/dreamcast_pvr.h"

enum {
  /* The largest picture the decoder accepts (MPX_CODEC_MAX_W and _H). */
  MPX_PS2_GS_FILM_W = 256,
  MPX_PS2_GS_FILM_H = 192,

  MPX_PS2_GS_PAGES = 512,
  MPX_PS2_GS_FRAME_PAGES = (MPX_DC_FB_WIDTH / 64) * (MPX_DC_FB_HEIGHT / 32),
  MPX_PS2_GS_SHEET_PAGE = 2 * MPX_PS2_GS_FRAME_PAGES,
  MPX_PS2_GS_PALETTE_PAGE = MPX_PS2_GS_SHEET_PAGE + 32,
  MPX_PS2_GS_CJK_PAGE = MPX_PS2_GS_PALETTE_PAGE + 1,
  MPX_PS2_GS_FILM_PAGE = MPX_PS2_GS_CJK_PAGE + 16,
  MPX_PS2_GS_ART_PAGE =
      MPX_PS2_GS_FILM_PAGE + (MPX_PS2_GS_FILM_W / 64) * (MPX_PS2_GS_FILM_H / 32),

  /* Of one frame, 16 bytes each. The busiest page needs a bit over half. */
  MPX_PS2_GS_WORDS = 20480,
  MPX_PS2_GS_HEAD = 32, /* of those, for the head */
  MPX_PS2_GS_SPANS = 256
};

typedef struct MpxPs2Qword {
  _Alignas(16) uint64_t lo;
  uint64_t hi;
} MpxPs2Qword;

/* A piece of memory to send, in order. */
typedef struct MpxPs2GsSpan {
  const void *at;
  uint32_t qwords;
} MpxPs2GsSpan;

/* A picture in main memory: R, G, B and a byte that is ignored for each pixel,
 * rows without gaps, starting on 16 bytes. */
typedef struct MpxPs2GsImage {
  const void *pixels;
  uint16_t width, height;
  uint32_t version; /* Changes with the pixels. Never 0. */
} MpxPs2GsImage;

typedef struct MpxPs2Gs {
  MpxPs2Qword *words;
  size_t used, span_from;
  /* What to send: the head, then the page. */
  MpxPs2GsSpan head[2], spans[MPX_PS2_GS_SPANS];
  size_t head_count, span_count;
  bool full; /* Something did not fit. */
  bool wide; /* MpxDcQuadList.wide, while its quads are drawn. */
  bool once; /* A picture made room for another after it was used, so the page
              * cannot be sent again as it is. */
  /* What video memory holds of each texture. Version 0 is nothing. */
  struct {
    uint32_t version;
    uint16_t page, pages;
    bool used, came; /* By and with this page. */
  } held[MPX_DC_TEX_COUNT];
  uint16_t art_next;
  uint32_t sent; /* Pictures sent so far. */
} MpxPs2Gs;

void mpx_ps2_gs_init(MpxPs2Gs *gs);

/* Starts a page in MPX_PS2_GS_WORDS words. They, and the images, have to stay as
 * they are until the GS has read the spans for the last time. */
void mpx_ps2_gs_begin(MpxPs2Gs *gs, MpxPs2Qword *words);

/* Letters and shadows, for good. */
void mpx_ps2_gs_send_sheet(MpxPs2Gs *gs,
                           const uint8_t sheet[MPX_DC_SHEET_W * MPX_DC_SHEET_H]);

/* MpxDcQuadList.store_cell, with an MpxPs2Gs between begin and end. */
void mpx_ps2_gs_store_cell(void *gs, uint32_t cell, const uint8_t *texels);

/* Draws the quads. images are the slots of MpxDcQuadList.textures; those of the
 * letters are not used, and of a film only the size matters. */
void mpx_ps2_gs_draw(MpxPs2Gs *gs, const MpxDcQuadList *q,
                     const MpxPs2GsImage images[MPX_DC_TEX_COUNT]);

/* Closes the page. MPX_ERR_CAPACITY says that part of it is missing. */
MpxStatus mpx_ps2_gs_end(MpxPs2Gs *gs);

/* Has the page drawn to frame 0 or 1, on the canvas color, after sending the
 * picture of a film, unless that is NULL. */
void mpx_ps2_gs_aim(MpxPs2Gs *gs, unsigned frame, const MpxPs2GsImage *film);

#endif /* MPX_PS2_GS_H */
