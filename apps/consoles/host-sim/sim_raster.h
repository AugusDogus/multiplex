#ifndef MPX_SIM_RASTER_H
#define MPX_SIM_RASTER_H

#include "avcodec_decode.h"
#include "mpx_app.h"

typedef struct SimTexture {
  uint32_t tex_id;
  bool is_video;
  uint32_t w, h;
  uint32_t *pixels;
} SimTexture;

enum { SIM_TEX_CACHE_MAX = 96 };

typedef struct SimRaster {
  uint32_t w, h;
  bool even_scanlines;
  /* Real decoded H.264 picture for MPX_DRAW_VIDEO_PLANE when there is one. */
  const HostAvDecoder *live_video;
  uint32_t *fb;
  uint8_t *ui_mask; /* 1 where non-full-bleed UI commands draw */
  uint8_t *photo_mask; /* 1 where artwork uploaded from a server shows */
  uint16_t *ink;       /* Which glyph run shows here; 0 is none. */
  uint8_t *rule_mask;  /* 1 where a thin line shows, such as the guide's. */
  uint8_t *dense_mask; /* 1 around Chinese, Japanese and Korean letters. */
  MpxRect clip_stack[MPX_MAX_CLIP_DEPTH + 1];
  int clip_top;
  SimTexture tex_cache[SIM_TEX_CACHE_MAX];
  size_t tex_count;
  /* WCAG 2.1 contrast audit collected while drawing. */
  double min_text_contrast, min_focus_contrast;
  uint32_t text_checks, focus_checks, contrast_failures;
  /* Glyph runs that lose ink at an edge, come too close to another run, or
   * share pixels with a thin line. */
  uint32_t text_cut, text_crowded, text_crossed;
} SimRaster;

typedef struct GateReport {
  uint32_t overscan_ui_violations;
  uint32_t interlace_flicker_pixels;
  double min_text_contrast;
  double min_focus_contrast;
  uint32_t contrast_failures, text_faults;
  bool passed;
} GateReport;

bool sim_init(SimRaster *r, uint32_t w, uint32_t h, bool even_scanlines);
void sim_free(SimRaster *r);
MpxGfxHal sim_gfx(SimRaster *r);
MpxStatus sim_gfx_submit(void *ctx, const MpxDrawList *list);
/* The next frame takes a fresh picture from the decoder. */
void sim_forget_video(SimRaster *r);
GateReport sim_gate_480i(const SimRaster *r, MpxRect safe, const char *label);
/* Draws the list, runs the 480i gate or the HD checks, and writes the PNG. */
bool sim_check(SimRaster *r, const MpxDrawList *list, const char *label,
               const char *png_path);

#endif
