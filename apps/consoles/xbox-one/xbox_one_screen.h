#ifndef MPX_XBOX_ONE_SCREEN_H
#define MPX_XBOX_ONE_SCREEN_H

/*
 * The console's screen, drawn with Direct3D 11: a decoded picture, scaled and
 * converted by the graphics chip, and the interface over it.
 */
#include "mpx_fb_render.h"

#ifdef __cplusplus
#include <unknwn.h>
/* A swap chain of w x h pixels, scaled to the CoreWindow. */
HRESULT x1_screen_open(IUnknown *core_window, UINT w, UINT h);
void x1_screen_close();

extern "C" {
#endif

typedef struct X1Rect {
  int32_t x0, y0, x1, y1;
} X1Rect;

/* Takes over a changed part of the interface, whose pixels are
 * MPX_FB_PIX_ABGR8888_OVER_VIDEO. */
void x1_screen_update(const uint32_t *pixels, uint32_t stride_px, X1Rect part);
/* Shows the interface over the picture, if there is one, and waits for the
 * display. behind fills what the picture leaves open. */
void x1_screen_present(const MpxFbVideoFrame *picture_opt, X1Rect at,
                       MpxColor behind);

#ifdef __cplusplus
}
#endif

#endif /* MPX_XBOX_ONE_SCREEN_H */
