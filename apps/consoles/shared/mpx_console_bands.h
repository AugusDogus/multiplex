#ifndef MPX_CONSOLE_BANDS_H
#define MPX_CONSOLE_BANDS_H

/*
 * Draws frames in horizontal bands, into memory that keeps the last frame.
 *
 * A band whose draw commands are the ones it was drawn with is left alone: most
 * frames of an interface change little or nothing, and a 24 fps film leaves
 * the picture as it is more often than not on a 60 Hz screen.
 *
 * A console whose graphics chip can scale video sets video_elsewhere, and draws
 * the bands marked only_video itself. Controls over the picture still need
 * blending, so bands that show both are drawn here.
 *
 * Several cores can share the rest. The thread that owns the frame calls
 * mpx_bands_begin(), wakes its helpers, and like them calls mpx_bands_draw().
 * Each takes the next band until none is left. The frame is complete once all
 * of them have returned. How to wake and wait is up to the console.
 */

#include "mpx_console_io.h"
#include "mpx_fb_render.h"

#include <string.h>

enum { MPX_BANDS_ROWS = 40, MPX_BANDS_MAX = 32 };

/* Two unrelated 32-bit hashes. The PS2 has no 64-bit multiply. */
typedef struct MpxBandHash {
  uint32_t a, b;
} MpxBandHash;

/* Zeroed at first, then kept from frame to frame. */
typedef struct MpxBands {
  MpxFbRenderer *renderer;
  const MpxDrawList *list;
  MpxFbTarget target;
  /* Decoding is not shared, so the picture is fetched once, up front. */
  MpxFbVideoFrame video;
  MpxStatus video_status;
  MpxAtomicUInt next;
  MpxBandHash drawn[MPX_BANDS_MAX]; /* what each band shows */
  bool stale[MPX_BANDS_MAX];        /* and whether that is out of date */
  bool any_stale;
  bool video_elsewhere;
  bool only_video[MPX_BANDS_MAX];
} MpxBands;

static inline void mpx_band_mix(MpxBandHash *h, const void *data, size_t len) {
  const uint8_t *bytes = data;
  for (size_t i = 0u; i < len; i += 4u) {
    uint32_t word = 0u;
    memcpy(&word, bytes + i, len - i < 4u ? len - i : 4u);
    h->a = (h->a ^ word) * UINT32_C(16777619);
    h->b = (h->b + word) * UINT32_C(2654435761);
    h->b ^= h->b >> 15;
  }
}

/* Everything that decides what a command draws, apart from the clip. */
static inline MpxBandHash mpx_band_hash_command(const MpxBands *bands,
                                                const MpxDrawCmd *cmd) {
  MpxBandHash h = {UINT32_C(2166136261), 1u};
  MpxDrawCmd copy = *cmd;
  if (cmd->type == MPX_DRAW_GLYPH_RUN) {
    /* The same words may lie elsewhere in the arena. */
    size_t at = cmd->data.glyph_run.text_offset;
    size_t len = cmd->data.glyph_run.text_len;
    if (at < MPX_DRAWLIST_TEXT_ARENA) {
      len = len < MPX_DRAWLIST_TEXT_ARENA - at ? len
                                               : MPX_DRAWLIST_TEXT_ARENA - at;
      mpx_band_mix(&h, bands->list->text_arena + at, len);
    }
    copy.data.glyph_run.text_offset = 0u;
  } else if (cmd->type == MPX_DRAW_TEXTURE_QUAD) {
    mpx_band_mix(&h, &bands->renderer->texture_changes, sizeof(uint32_t));
  } else if (cmd->type == MPX_DRAW_VIDEO_PLANE) {
    mpx_band_mix(&h, &bands->video_status, sizeof(bands->video_status));
    mpx_band_mix(&h, &bands->video.pts_ms, sizeof(bands->video.pts_ms));
    mpx_band_mix(&h, &bands->video.y_or_rgba, sizeof(void *));
    /* Another quality can have the same time and memory, but not the size. */
    const MpxFbVideoFrame *v = &bands->video;
    const uint32_t shape[] = {(uint32_t)v->width << 16 | v->height,
                              (uint32_t)v->aspect_w << 16 | v->aspect_h,
                              (uint32_t)v->format << 1 | v->full_range};
    mpx_band_mix(&h, shape, sizeof(shape));
  }
  mpx_band_mix(&h, &copy, sizeof(copy));
  return h;
}

static inline void mpx_bands_find_stale(MpxBands *bands) {
  const MpxDrawList *list = bands->list;
  const int32_t height = (int32_t)bands->target.height;
  const int32_t view =
      list->layout.viewport.h > 0 ? list->layout.viewport.h : height;
  const int32_t count = (height + MPX_BANDS_ROWS - 1) / MPX_BANDS_ROWS;
  MpxBandHash base = {UINT32_C(2166136261), 1u}, now[MPX_BANDS_MAX];
  mpx_band_mix(&base, &bands->target.pixels, sizeof(void *));
  mpx_band_mix(&base, &bands->target.width, sizeof(uint32_t));
  mpx_band_mix(&base, &list->layout.viewport, sizeof(MpxRect));
  unsigned touched[MPX_BANDS_MAX] = {0u};
  for (int32_t i = 0; i < count; ++i) {
    now[i] = base;
    bands->only_video[i] = false;
  }
  MpxBandHash clips[MPX_MAX_CLIP_DEPTH + 1] = {{0u, 0u}};
  int depth = 0;
  for (size_t i = 0u; i < list->cmd_count; ++i) {
    const MpxDrawCmd *cmd = &list->cmds[i];
    if (cmd->type == MPX_DRAW_CLIP_POP) {
      depth -= depth > 0;
      continue;
    }
    if (cmd->type == MPX_DRAW_CLIP_PUSH) {
      if (depth < MPX_MAX_CLIP_DEPTH) {
        clips[depth + 1] = clips[depth];
        mpx_band_mix(&clips[++depth], &cmd->rect, sizeof(cmd->rect));
      }
      continue;
    }
    MpxBandHash h = mpx_band_hash_command(bands, cmd);
    mpx_band_mix(&h, &clips[depth], sizeof(clips[depth]));
    /* A command never draws outside its rectangle. Allow for rounding. */
    int32_t top = cmd->rect.y * height / view - 2;
    int32_t bottom = (cmd->rect.y + cmd->rect.h) * height / view + 2;
    int32_t first = top > 0 ? top / MPX_BANDS_ROWS : 0;
    for (int32_t at = first; at < count && at * MPX_BANDS_ROWS < bottom; ++at) {
      mpx_band_mix(&now[at], &h, sizeof(h));
      bands->only_video[at] = touched[at]++ == 0u && depth == 0 &&
                              cmd->type == MPX_DRAW_VIDEO_PLANE &&
                              cmd->data.video_plane.radius_px == 0u;
    }
  }
  bands->any_stale = false;
  for (int32_t i = 0; i < count; ++i) {
    bands->stale[i] =
        (now[i].a != bands->drawn[i].a || now[i].b != bands->drawn[i].b) &&
        !(bands->video_elsewhere && bands->only_video[i]);
    bands->any_stale = bands->any_stale || bands->stale[i];
    bands->drawn[i] = now[i];
  }
}

static inline MpxStatus mpx_bands_begin(MpxBands *bands,
                                        MpxFbRenderer *renderer,
                                        const MpxFbTarget *target,
                                        const MpxDrawList *list) {
  if (target->height > MPX_BANDS_MAX * MPX_BANDS_ROWS) {
    return MPX_ERR_CAPACITY;
  }
  bands->renderer = renderer;
  bands->list = list;
  bands->target = *target;
  bands->video = (MpxFbVideoFrame){0};
  bands->video_status = MPX_ERR_NOT_FOUND;
  const MpxFbVideoHook *hook = &renderer->video_hook;
  for (size_t i = 0u; i < list->cmd_count && hook->pull_frame != NULL; ++i) {
    if (list->cmds[i].type == MPX_DRAW_VIDEO_PLANE) {
      bands->video_status = hook->pull_frame(
          hook->ctx, renderer->video_position_ms, &bands->video);
      break;
    }
  }
  mpx_bands_find_stale(bands);
  atomic_store_explicit(&bands->next, 0u, memory_order_release);
  return MPX_OK;
}

static inline MpxStatus mpx_bands_video(void *ctx, uint64_t position_ms,
                                        MpxFbVideoFrame *out) {
  const MpxBands *bands = ctx;
  (void)position_ms;
  *out = bands->video;
  return bands->video_status;
}

static inline MpxStatus mpx_bands_draw(MpxBands *bands) {
  if (!bands->any_stale) {
    return MPX_OK;
  }
  /* Drawing keeps counters in the renderer. The artwork is only read. */
  MpxFbRenderer renderer = *bands->renderer;
  renderer.video_hook = (MpxFbVideoHook){bands, mpx_bands_video};
  const uint32_t height = bands->target.height;
  for (;;) {
    const uint32_t band =
        atomic_fetch_add_explicit(&bands->next, 1u, memory_order_relaxed);
    const uint32_t y0 = band * MPX_BANDS_ROWS;
    if (y0 >= height) {
      return MPX_OK;
    }
    if (!bands->stale[band]) {
      continue;
    }
    renderer.band_y0 = y0;
    renderer.band_y1 =
        y0 + MPX_BANDS_ROWS < height ? y0 + MPX_BANDS_ROWS : height;
    MpxStatus st =
        mpx_fb_render_drawlist(&renderer, &bands->target, bands->list);
    if (st != MPX_OK) {
      return st;
    }
  }
}

/* For a console without helpers. */
static inline MpxStatus mpx_bands_draw_alone(MpxBands *bands,
                                             MpxFbRenderer *renderer,
                                             const MpxFbTarget *target,
                                             const MpxDrawList *list) {
  MpxStatus st = mpx_bands_begin(bands, renderer, target, list);
  return st == MPX_OK ? mpx_bands_draw(bands) : st;
}

#endif /* MPX_CONSOLE_BANDS_H */
