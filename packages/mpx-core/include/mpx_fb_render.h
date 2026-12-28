#ifndef MPX_FB_RENDER_H
#define MPX_FB_RENDER_H

/*
 * Multiplex Zero-Malloc Pure-C11 Software Framebuffer DrawList Renderer
 *
 * Renders every MpxDrawCmdType (FILL_RECT, ROUND_RECT_9SLICE, TEXTURE_QUAD,
 * GLYPH_RUN via Inter mpx_font_atlas.h, VIDEO_PLANE via YUV420p/RGBA8,
 * CLIP_PUSH/POP, GRADIENT_QUAD with 4x4 Bayer dithering, SHADOW_RECT) directly
 * into any console's linear framebuffer (GS CT32, NV2A XVideo, RSX XRGB8,
 * Xenos, Switch NWindow RGBA8, PS4/PS5 VideoOut BGRA8, Win32/GDK DIB).
 *
 * Strictly zero heap allocations (passes nm -u audit) and zero <math.h>
 * dependency so every bare-metal and console SDK builds cleanly.
 */

#include "mpx_core.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum MpxFbPixelFormat {
  MPX_FB_PIX_RGBA8888 = 0,     /* uint32 word: (R<<24)|(G<<16)|(B<<8)|A */
  MPX_FB_PIX_ABGR8888 = 1,     /* uint32 word: (A<<24)|(B<<16)|(G<<8)|R (LE R,G,B,A) */
  MPX_FB_PIX_ARGB8888 = 2,     /* uint32 word: (A<<24)|(R<<16)|(G<<8)|B (LE B,G,R,A / BE A,R,G,B) */
  MPX_FB_PIX_PS2_ABGR8888 = 3, /* PS2 GS PSMCT32: (A_GS<<24)|(B<<16)|(G<<8)|R, A_GS=0..0x80 */
  /* MPX_FB_PIX_ABGR8888 to lay over a video that something else shows: the
   * video is a hole, and what is drawn on it leaves it to shine through.
   * shown = picture + video * (255 - A) / 255 */
  MPX_FB_PIX_ABGR8888_OVER_VIDEO = 4
} MpxFbPixelFormat;

typedef struct MpxFbTarget {
  uint32_t *pixels;
  uint32_t width;
  uint32_t height;
  uint32_t stride_px;
  MpxFbPixelFormat format;
  bool even_scanlines;
} MpxFbTarget;

typedef enum MpxFbVideoFormat {
  MPX_FB_VIDEO_YUV420P = 0,
  MPX_FB_VIDEO_RGBA8888 = 1
} MpxFbVideoFormat;

typedef struct MpxFbVideoFrame {
  MpxFbVideoFormat format;
  const uint8_t *y_or_rgba;
  const uint8_t *u_plane;
  const uint8_t *v_plane;
  uint16_t width;
  uint16_t height;
  uint16_t y_stride;
  uint16_t uv_stride;
  uint16_t aspect_w; /* Display shape. 0 means square pixels. */
  uint16_t aspect_h;
  bool full_range;
  bool bt709; /* HD colors, else BT.601 */
  uint64_t pts_ms;
} MpxFbVideoFrame;

/* What to multiply by, in 1/256:
 *   R = y * (Y - 16) + rv * (V - 128)
 *   G = y * (Y - 16) - gu * (U - 128) - gv * (V - 128)
 *   B = y * (Y - 16) + bu * (U - 128)
 * Full range has 0 instead of 16. */
typedef struct MpxYuvGains {
  int16_t y, rv, gu, gv, bu;
} MpxYuvGains;

static inline MpxYuvGains mpx_yuv_gains(bool bt709, bool full_range) {
  static const MpxYuvGains gains[2][2] = {
      {{298, 409, 100, 208, 516}, {256, 359, 88, 183, 454}},
      {{298, 459, 55, 136, 541}, {256, 403, 48, 120, 475}}};
  return gains[bt709][full_range];
}

typedef struct MpxFbVideoHook {
  void *ctx;
  MpxStatus (*pull_frame)(void *ctx, uint64_t position_ms,
                          MpxFbVideoFrame *out_frame);
} MpxFbVideoHook;

enum {
  MPX_FB_MAX_TEXTURES = 48,
  /* Texture memory for the artwork of one page and some to spare, at 480p,
   * 720p and 1080p (test_mpx_app.c measures it). */
  MPX_ART_POOL_SD = 1024 * 1024,
  MPX_ART_POOL_HD = 8 * 1024 * 1024,
  MPX_ART_POOL_FHD = 16 * 1024 * 1024
};

typedef struct MpxFbTexSlot {
  bool in_use;
  bool opaque; /* Every pixel. */
  uint32_t version; /* Which upload it was: an id can get another picture. */
  uint32_t texture_id;
  uint16_t width;
  uint16_t height;
  uint32_t pool_offset;
  uint32_t byte_len;
  uint32_t avg_rgba;
} MpxFbTexSlot;

typedef struct MpxFbRenderer {
  MpxFbTexSlot textures[MPX_FB_MAX_TEXTURES];
  uint8_t *tex_pool;
  size_t tex_pool_cap, tex_pool_used;
  /* Every picture takes a multiple of this in the pool. 0 is no more than it
   * needs. */
  uint32_t tex_pool_align;
  MpxFbVideoHook video_hook;
  uint64_t video_position_ms;
  /* Draws only these rows, so several cores can share a frame, each with a
   * renderer of its own. The bands of a frame add up to exactly the whole one.
   * band_y1 0 means every row, and band_x1 0 every column. */
  uint32_t band_y0, band_y1, band_x0, band_x1;
  uint32_t texture_changes; /* Uploads so far. */
  uint32_t frames_rendered;
  uint32_t cmds_rendered;
  uint32_t glyphs_rendered;
  uint32_t video_planes_rendered;
} MpxFbRenderer;

void mpx_fb_renderer_init(MpxFbRenderer *r, uint8_t *tex_pool_opt,
                          size_t tex_pool_cap);

void mpx_fb_renderer_set_video_hook(MpxFbRenderer *r, MpxFbVideoHook hook);

void mpx_fb_renderer_set_video_position_ms(MpxFbRenderer *r,
                                           uint64_t position_ms);

MpxStatus mpx_fb_upload_texture(MpxFbRenderer *r, uint32_t texture_id,
                                uint16_t width, uint16_t height,
                                const uint8_t *rgba_pixels, size_t byte_len);

MpxStatus mpx_fb_destroy_texture(MpxFbRenderer *r, uint32_t texture_id);

MpxStatus mpx_fb_render_drawlist(MpxFbRenderer *r, const MpxFbTarget *target,
                                 const MpxDrawList *list);

#ifdef __cplusplus
}
#endif

#endif /* MPX_FB_RENDER_H */
