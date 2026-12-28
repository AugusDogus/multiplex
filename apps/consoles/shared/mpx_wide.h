#ifndef MPX_WIDE_H
#define MPX_WIDE_H

/* Pages of 640x480 on a 16:9 TV, which stretches the console's picture. The page
 * keeps its 640 columns in the middle of 854, and what bleeds off one of its
 * sides goes on for MPX_WIDE_PAD columns to the screen's edge. */

#include "mpx_core.h"

enum { MPX_WIDE_W = 854, MPX_WIDE_PAD = 107 };

/* A circle that overhangs is whole already, and must not become an oval. */
static inline MpxRect mpx_wide_rect(const MpxDrawCmd *cmd, int16_t page_w) {
  MpxRect r = cmd->rect;
  if ((cmd->flags & MPX_DRAW_FLAG_FULL_BLEED) == 0u ||
      (cmd->flags & MPX_DRAW_FLAG_OVERHANG) != 0u)
    return r;
  if (r.x + r.w >= page_w)
    r.w = (int16_t)(r.w + MPX_WIDE_PAD);
  if (r.x <= 0) {
    r.x = (int16_t)(r.x - MPX_WIDE_PAD);
    r.w = (int16_t)(r.w + MPX_WIDE_PAD);
  }
  return r;
}

#endif
