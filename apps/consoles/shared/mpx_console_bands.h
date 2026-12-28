#ifndef MPX_CONSOLE_BANDS_H
#define MPX_CONSOLE_BANDS_H

/*
 * Draws frames in horizontal bands, into memory that keeps the last frame.
 *
 * A band whose draw commands are the ones it was drawn with is left alone: most
 * frames of an interface change little or nothing, and a 24 fps film leaves
 * the picture as it is more often than not on a 60 Hz screen.
 *
 * Of a band that did change, only the columns between the first and the last
 * change are drawn. Moving focus between two posters leaves most of the page.
 *
 * A console whose graphics chip can scale video sets video_elsewhere, and draws
 * the bands marked only_video itself. Bands that also show controls are drawn
 * here, picture and all, for every picture of the film. If the chip can blend,
 * the target's format is MPX_FB_PIX_ABGR8888_OVER_VIDEO instead: the chip shows
 * the video in all bands and lays the others over it, and controls are drawn
 * only when they change.
 *
 * Several cores can share the rest. The thread that owns the frame calls
 * mpx_bands_begin(), wakes its helpers, and like them calls mpx_bands_draw().
 * Each takes the next band until none is left. The frame is complete once all
 * of them have returned. How to wake and wait is up to the console.
 */

#include "mpx_console_io.h"
#include "mpx_fb_render.h"

#include <string.h>

enum { MPX_BANDS_ROWS = 40, MPX_BANDS_MAX = 32, MPX_BANDS_COLUMNS = 16 };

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
  /* The same for each sixteenth of a band's width, and where to draw. */
  MpxBandHash column[MPX_BANDS_MAX][MPX_BANDS_COLUMNS];
  uint16_t x0[MPX_BANDS_MAX], x1[MPX_BANDS_MAX];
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
    /* Which picture the id stands for now, if any. */
    uint32_t version = 0u;
    for (size_t i = 0u; i < MPX_FB_MAX_TEXTURES; ++i) {
      const MpxFbTexSlot *slot = &bands->renderer->textures[i];
      if (slot->in_use &&
          slot->texture_id == cmd->data.texture_quad.texture_id) {
        version = slot->version;
        break;
      }
    }
    mpx_band_mix(&h, &version, sizeof(version));
  } else if (cmd->type == MPX_DRAW_VIDEO_PLANE &&
             bands->target.format != MPX_FB_PIX_ABGR8888_OVER_VIDEO) {
    mpx_band_mix(&h, &bands->video_status, sizeof(bands->video_status));
    mpx_band_mix(&h, &bands->video.pts_ms, sizeof(bands->video.pts_ms));
    mpx_band_mix(&h, &bands->video.y_or_rgba, sizeof(void *));
    /* Another quality can have the same time and memory, but not the size. */
    const MpxFbVideoFrame *v = &bands->video;
    const uint32_t shape[] = {(uint32_t)v->width << 16 | v->height,
                              (uint32_t)v->aspect_w << 16 | v->aspect_h,
                              (uint32_t)v->format << 2 |
                                  (uint32_t)v->bt709 << 1 | v->full_range};
    mpx_band_mix(&h, shape, sizeof(shape));
  }
  mpx_band_mix(&h, &copy, sizeof(copy));
  return h;
}

/* Calls each of the stale bands' columns out of date that a command reaches. A
 * band is only looked at here once it is stale, so its columns were last worked
 * out for what is on it now. */
static inline void mpx_bands_find_columns(MpxBands *bands, MpxBandHash base) {
  const MpxDrawList *list = bands->list;
  const int32_t height = (int32_t)bands->target.height;
  const int32_t width = (int32_t)bands->target.width;
  const int32_t view_h =
      list->layout.viewport.h > 0 ? list->layout.viewport.h : height;
  const int32_t view_w =
      list->layout.viewport.w > 0 ? list->layout.viewport.w : width;
  const int32_t count = (height + MPX_BANDS_ROWS - 1) / MPX_BANDS_ROWS;
  const int32_t wide = (width + MPX_BANDS_COLUMNS - 1) / MPX_BANDS_COLUMNS;
  MpxBandHash now[MPX_BANDS_MAX][MPX_BANDS_COLUMNS];
  for (int32_t i = 0; i < count; ++i) {
    for (int32_t c = 0; c < MPX_BANDS_COLUMNS; ++c) {
      now[i][c] = base;
    }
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
    const int32_t top = cmd->rect.y * height / view_h - 2;
    const int32_t bottom = (cmd->rect.y + cmd->rect.h) * height / view_h + 2;
    const int32_t left = cmd->rect.x * width / view_w - 2;
    const int32_t right = (cmd->rect.x + cmd->rect.w) * width / view_w + 2;
    MpxBandHash h = {0u, 0u};
    bool hashed = false;
    for (int32_t at = top > 0 ? top / MPX_BANDS_ROWS : 0;
         at < count && at * MPX_BANDS_ROWS < bottom; ++at) {
      if (!bands->stale[at]) {
        continue;
      }
      if (!hashed) {
        h = mpx_band_hash_command(bands, cmd);
        mpx_band_mix(&h, &clips[depth], sizeof(clips[depth]));
        hashed = true;
      }
      for (int32_t c = left > 0 ? left / wide : 0;
           c < MPX_BANDS_COLUMNS && c * wide < right; ++c) {
        mpx_band_mix(&now[at][c], &h, sizeof(h));
      }
    }
  }
  for (int32_t i = 0; i < count; ++i) {
    if (!bands->stale[i]) {
      continue;
    }
    int32_t first = MPX_BANDS_COLUMNS, last = -1;
    for (int32_t c = 0; c < MPX_BANDS_COLUMNS; ++c) {
      if (now[i][c].a != bands->column[i][c].a ||
          now[i][c].b != bands->column[i][c].b) {
        first = c < first ? c : first;
        last = c;
        bands->column[i][c] = now[i][c];
      }
    }
    if (last < 0) {
      /* The band's own hash says otherwise. Believe it. */
      first = 0;
      last = MPX_BANDS_COLUMNS - 1;
    }
    const int32_t end = (last + 1) * wide;
    bands->x0[i] = (uint16_t)(first * wide);
    bands->x1[i] = (uint16_t)(end < width ? end : width);
  }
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
  if (bands->any_stale) {
    mpx_bands_find_columns(bands, base);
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
    renderer.band_x0 = bands->x0[band];
    renderer.band_x1 = bands->x1[band];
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
