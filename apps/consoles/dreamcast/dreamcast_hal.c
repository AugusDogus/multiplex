/*
 * Sega Dreamcast PVR2 / Maple / AICA HAL on KallistiOS.
 * Clean-room MIT C11 implementation (zero malloc).
 */
#include "../shared/mpx_video_bt601.h"
#include "dreamcast_hal.h"
#include "mpx_fb_render.h"

#include <string.h>

/* Host contract builds keep the quad translator, texture bookkeeping and the
 * shared net/media/storage code, and stay honest about controller input. */
#if defined(__DREAMCAST__) && !defined(MPX_HOST_CONTRACT_CHECK)
#define MPX_DC_HW 1
#else
#define MPX_DC_HW 0
#endif

#if MPX_DC_HW
#include "dreamcast_tls.h"
#include "dreamcast_vmu.h"
#include <arch/timer.h>
#include <dc/fs_dcload.h>
#include <dc/maple.h>
#include <dc/maple/controller.h>
#include <dc/net/broadband_adapter.h>
#include <dc/net/lan_adapter.h>
#include <dc/pvr.h>
#include <dc/sound/stream.h>
#include <dc/video.h>
#include <kos/mutex.h>
#include <kos/net.h>
#include <kos/thread.h>
#include <stdatomic.h>
#include <stddef.h>
#endif

enum { DC_FALLBACK_DIM = 64 };

static MpxPlayerBuffer g_dc_media_buf;

/* Texture conversion scratch: the alpha sheet at init, then RGB565 artwork. */
static _Alignas(32) union {
  uint8_t sheet[MPX_DC_SHEET_W * MPX_DC_SHEET_H];
  uint16_t rgb565[MPX_DC_TEX_DIM_MAX * MPX_DC_TEX_DIM_MAX];
} g_dc_staging;

#if MPX_DC_HW
enum {
  /* A textured quad strip takes at most 108 bytes in the TA buffer. */
  DC_VERTEX_BUFFER_BYTES = 768 * 1024,
  DC_OPB_OVERFLOW_COUNT = 2,
  DC_AUDIO_BUFFER_BYTES = 8 * 1024, /* per channel in sound RAM */
  DC_AUDIO_POLL_MS = 10,
  DC_STICK_THRESHOLD = 48,
  DC_TRIGGER_THRESHOLD = 96
};

static MpxDcMedia g_dc_media;
static MpxDcVmuStorage g_dc_vmu;

/* One buffer is on screen while the other is written. */
static struct {
  pvr_ptr_t vram[2];
  unsigned front;
  uint32_t shown;        /* serial of the picture in the front buffer */
  bool pending;
  MpxDcVideoFrame frame; /* due this frame; its planes belong to g_dc_media */
} g_dc_video;

static pvr_ptr_t g_dc_vram[MPX_DC_TEX_COUNT];
static pvr_poly_hdr_t g_dc_headers[MPX_DC_TEX_COUNT];

/* The AICA thread is the ring's only consumer. The lock keeps it out while
 * the main thread reopens the ring or stops the stream. */
static struct {
  mutex_t lock;
  kthread_t *thread;
  snd_stream_hnd_t stream;
  bool run, playing;
  MpxPcmRingAudio *ring;
  volatile uint32_t *nonzero;
} g_dc_audio = {.lock = MUTEX_INITIALIZER, .stream = SND_STREAM_INVALID};
static _Alignas(32) int16_t g_dc_pcm[DC_AUDIO_BUFFER_BYTES / sizeof(int16_t)];

/* Translucent, drawn strictly in submission order with vertex color times
 * texel. The sheet maps 1:1 to pixels; artwork is scaled bilinearly. */
static void dc_compile_header(uint8_t slot, int format, int filter,
                              const MpxDcTexture *t) {
  pvr_poly_cxt_t cxt;
  pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, format, t->tex_w, t->tex_h,
                   g_dc_vram[slot], filter);
  cxt.gen.culling = PVR_CULLING_NONE;
  cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
  cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
  cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
  pvr_poly_compile(&g_dc_headers[slot], &cxt);
}

/* VRAM may only be reused once no queued or running scene can sample it. */
static void dc_free_vram(uint8_t slot) {
  if (g_dc_vram[slot] != NULL) {
    (void)pvr_wait_ready();
    (void)pvr_wait_render_done();
    pvr_mem_free(g_dc_vram[slot]);
    g_dc_vram[slot] = NULL;
  }
}

static void dc_store_cell(void *ctx, uint32_t cell, const uint8_t *texels) {
  (void)ctx;
  pvr_txr_load(texels,
               (uint8_t *)g_dc_vram[MPX_DC_TEX_CJK] +
                   cell * MPX_DC_CJK_CELL_BYTES,
               MPX_DC_CJK_CELL_BYTES);
}

static bool dc_pvr_start(MpxDreamcastContext *ctx) {
  const pvr_init_params_t params = {
      .opb_sizes = {PVR_BINSIZE_0, PVR_BINSIZE_0, PVR_BINSIZE_32,
                    PVR_BINSIZE_0, PVR_BINSIZE_0},
      .vertex_buf_size = DC_VERTEX_BUFFER_BYTES,
      .autosort_disabled = 1,
      .opb_overflow_count = DC_OPB_OVERFLOW_COUNT};
  if (pvr_init(&params) < 0) {
    return false;
  }
  MpxColor bg = mpx_multiplex_palette().bg_canvas;
  pvr_set_bg_color((float)((bg >> 24) & 255u) / 255.0f,
                   (float)((bg >> 16) & 255u) / 255.0f,
                   (float)((bg >> 8) & 255u) / 255.0f);
  pvr_set_pal_format(PVR_PAL_ARGB8888);
  for (uint32_t i = 0u; i < 256u; ++i) {
    pvr_set_pal_entry(i, (i << 24) | UINT32_C(0x00FFFFFF));
  }
  for (uint32_t i = 0u; i < 16u; ++i) {
    pvr_set_pal_entry(256u + i, (i * 17u << 24) | UINT32_C(0x00FFFFFF));
  }
  g_dc_vram[MPX_DC_TEX_SHEET] = pvr_mem_malloc(sizeof(g_dc_staging.sheet));
  if (g_dc_vram[MPX_DC_TEX_SHEET] == NULL) {
    pvr_shutdown();
    return false;
  }
  pvr_txr_load_ex(g_dc_staging.sheet, g_dc_vram[MPX_DC_TEX_SHEET],
                  MPX_DC_SHEET_W, MPX_DC_SHEET_H, PVR_TXRLOAD_8BPP);
  dc_compile_header(MPX_DC_TEX_SHEET,
                    PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_8BPP_PAL(0),
                    PVR_FILTER_NONE, &ctx->quads.textures[MPX_DC_TEX_SHEET]);
  /* Without room for it, Chinese, Japanese and Korean letters are boxes. */
  g_dc_vram[MPX_DC_TEX_CJK] =
      pvr_mem_malloc(MPX_CJK_CELLS * MPX_DC_CJK_CELL_BYTES);
  if (g_dc_vram[MPX_DC_TEX_CJK] != NULL) {
    dc_compile_header(MPX_DC_TEX_CJK,
                      PVR_TXRFMT_PAL4BPP | PVR_TXRFMT_4BPP_PAL(16) |
                          PVR_TXRFMT_TWIDDLED,
                      PVR_FILTER_NONE, &ctx->quads.textures[MPX_DC_TEX_CJK]);
    ctx->quads.store_cell = dc_store_cell;
  }
  for (size_t i = 0u; i < 2u; ++i) {
    g_dc_video.vram[i] =
        pvr_mem_malloc((size_t)MPX_DC_VIDEO_TEX_W * MPX_DC_VIDEO_TEX_H * 2u);
    if (g_dc_video.vram[i] == NULL) {
      pvr_shutdown();
      return false;
    }
  }
  ctx->progressive_480p = vid_check_cable() == CT_VGA;
  return true;
}

enum {
  DC_LEVEL_ROOM = 40, /* How far a restated level can leave 0 to 255. */
  DC_LEVELS = 256 + 2 * DC_LEVEL_ROOM
};

/* The PVR expands YUV with full-range BT.601 factors, so broadcast-range
 * levels are stretched here or video would look washed out. */
static void dc_level_tables(uint8_t luma[DC_LEVELS], uint8_t chroma[DC_LEVELS],
                            bool full_range) {
  for (int32_t at = 0; at < DC_LEVELS; ++at) {
    const int32_t i = at - DC_LEVEL_ROOM;
    luma[at] = mpx_bt601_clamp(full_range ? i : ((i - 16) * 255 + 109) / 219);
    chroma[at] =
        mpx_bt601_clamp(full_range ? i : 128 + (i - 128) * 255 / 224);
  }
}

/* What U and V each add to a restated block, so that this chip's CPU only has
 * to add two numbers: 10 bits of U, 10 of V and the rest for Y, as places in the
 * level tables. */
static void dc_hd_tables(uint32_t from_u[256], uint32_t from_v[256]) {
  for (uint32_t i = 0u; i < 256u; ++i) {
    const MpxBt601Block u = mpx_bt601_from_bt709((uint8_t)i, 128u);
    const MpxBt601Block v = mpx_bt601_from_bt709(128u, (uint8_t)i);
    from_u[i] = (uint32_t)(u.u + DC_LEVEL_ROOM) |
                (uint32_t)u.v << 10 |
                (uint32_t)(u.y_add + DC_LEVEL_ROOM) << 20;
    /* 128 is in both. */
    from_v[i] = (uint32_t)v.u + ((uint32_t)v.v << 10) +
                ((uint32_t)(v.y_add + DC_LEVEL_ROOM) << 20) - 128u -
                ((128u - DC_LEVEL_ROOM) << 10);
  }
}

typedef struct DcVideoLine {
  const uint8_t *y, *u, *v;
  size_t width, pairs;
  const uint8_t *luma, *chroma; /* level tables */
} DcVideoLine;

static void dc_line_sd(uint32_t *row, const DcVideoLine *l) {
  const uint8_t *y = l->y, *u = l->u, *v = l->v, *ly = l->luma, *lc = l->chroma;
  for (size_t i = 0u; i < l->pairs; ++i) {
    size_t next = i * 2u + 1u < l->width ? i * 2u + 1u : i * 2u;
    row[i] = lc[u[i]] | (uint32_t)ly[y[i * 2u]] << 8 |
             (uint32_t)lc[v[i]] << 16 | (uint32_t)ly[y[next]] << 24;
  }
}

/* Restates HD colors for the PVR. A line of chroma serves two of the picture, so
 * it is only worked out for the first. */
static void dc_line_hd(uint32_t *row, const DcVideoLine *l, bool same_chroma) {
  static uint32_t uv[(MPX_DC_VIDEO_MAX_W + 1) / 2];
  static const uint8_t *luma[(MPX_DC_VIDEO_MAX_W + 1) / 2];
  static uint32_t from_u[256], from_v[256];
  if (from_u[0] == 0u)
    dc_hd_tables(from_u, from_v);
  /* Both tables start at their first level, below 0. */
  const uint8_t *chroma = l->chroma - DC_LEVEL_ROOM;
  const uint8_t *bright = l->luma - 2 * DC_LEVEL_ROOM;
  for (size_t i = 0u; !same_chroma && i < l->pairs; ++i) {
    const uint32_t b = from_u[l->u[i]] + from_v[l->v[i]];
    uv[i] = chroma[b & 1023u] | (uint32_t)chroma[b >> 10 & 1023u] << 16;
    luma[i] = bright + (b >> 20);
  }
  for (size_t i = 0u; i < l->pairs; ++i) {
    size_t next = i * 2u + 1u < l->width ? i * 2u + 1u : i * 2u;
    row[i] = uv[i] | (uint32_t)luma[i][l->y[i * 2u]] << 8 |
             (uint32_t)luma[i][l->y[next]] << 24;
  }
}

/* Interleaves 4:2:0 planes as U Y0 V Y1. The last pixel pair and row repeat
 * once so bilinear sampling never reaches unused texels. */
static void dc_upload_video(const MpxDcVideoFrame *f, pvr_ptr_t vram) {
  static _Alignas(32) uint32_t row[(MPX_DC_VIDEO_MAX_W + 32) / 2];
  static uint8_t luma[2][DC_LEVELS], chroma[2][DC_LEVELS];
  static bool ready;
  if (!ready) {
    dc_level_tables(luma[0], chroma[0], false);
    dc_level_tables(luma[1], chroma[1], true);
    ready = true;
  }
  DcVideoLine l = {.width = f->width,
                   .pairs = (f->width + 1u) / 2u,
                   .luma = luma[f->full_range] + DC_LEVEL_ROOM,
                   .chroma = chroma[f->full_range] + DC_LEVEL_ROOM};
  size_t bytes = ((l.pairs + 1u) * 4u + 31u) & ~(size_t)31u;
  for (uint32_t line = 0u; line <= f->height; ++line) {
    uint32_t src = line < f->height ? line : f->height - 1u;
    l.y = f->planes[0] + (ptrdiff_t)src * f->strides[0];
    l.u = f->planes[1] + (ptrdiff_t)(src / 2u) * f->strides[1];
    l.v = f->planes[2] + (ptrdiff_t)(src / 2u) * f->strides[2];
    if (f->bt709)
      dc_line_hd(row, &l, line % 2u != 0u || line == f->height);
    else
      dc_line_sd(row, &l);
    uint32_t edge = row[l.pairs - 1u] >> 24;
    row[l.pairs] = (row[l.pairs - 1u] & UINT32_C(0x00ff00ff)) | edge << 8 |
                   edge << 24;
    pvr_txr_load(row, (uint8_t *)vram + line * MPX_DC_VIDEO_TEX_W * 2u, bytes);
  }
}

/* Call after pvr_wait_ready(): only the previous scene can still be rendering,
 * and it samples the front buffer. */
static void dc_flip_video(MpxDreamcastContext *ctx) {
  if (!g_dc_video.pending || g_dc_video.frame.serial == g_dc_video.shown)
    return;
  g_dc_video.front ^= 1u;
  pvr_ptr_t vram = g_dc_video.vram[g_dc_video.front];
  dc_upload_video(&g_dc_video.frame, vram);
  g_dc_video.shown = g_dc_video.frame.serial;
  g_dc_vram[MPX_DC_TEX_VIDEO] = vram;
  dc_compile_header(MPX_DC_TEX_VIDEO,
                    PVR_TXRFMT_YUV422 | PVR_TXRFMT_NONTWIDDLED,
                    PVR_FILTER_BILINEAR, &ctx->quads.textures[MPX_DC_TEX_VIDEO]);
  ctx->video_uploads++;
}

/* What is being heard: sound waits in the queue, and then in sound RAM, whose
 * two halves are filled in turn. Pictures keep to it. */
static uint64_t dc_heard_ms(const MpxDreamcastContext *ctx) {
  const uint32_t delay = mpx_pcm_ring_delay_ms(&ctx->audio_ctx) +
                         DC_AUDIO_BUFFER_BYTES / 2u / sizeof(int16_t) / 48u;
  return mpx_player_heard_ms(&ctx->media_ctx, delay);
}

/* Decodes up to the playback position and publishes the picture that is due. */
static void dc_pull_video(MpxDreamcastContext *ctx) {
  MpxDcTexture *t = &ctx->quads.textures[MPX_DC_TEX_VIDEO];
  g_dc_video.pending =
      ctx->media != NULL && ctx->media_ctx.state != MPX_PLAYER_IDLE &&
      mpx_dc_media_pull(ctx->media, dc_heard_ms(ctx), &g_dc_video.frame) ==
          MPX_OK;
  *t = (MpxDcTexture){.in_use = g_dc_video.pending};
  if (g_dc_video.pending) {
    t->width = g_dc_video.frame.width;
    t->height = g_dc_video.frame.height;
    t->tex_w = MPX_DC_VIDEO_TEX_W;
    t->tex_h = MPX_DC_VIDEO_TEX_H;
    ctx->quads.video_aspect_w = g_dc_video.frame.aspect_w;
    ctx->quads.video_aspect_h = g_dc_video.frame.aspect_h;
  }
}

static void dc_pvr_stop(void) {
  g_dc_vram[MPX_DC_TEX_VIDEO] = NULL; /* freed with the other buffer below */
  for (uint8_t i = 0u; i < MPX_DC_TEX_COUNT; ++i) {
    dc_free_vram(i);
  }
  for (size_t i = 0u; i < 2u; ++i) {
    pvr_mem_free(g_dc_video.vram[i]);
    g_dc_video.vram[i] = NULL;
  }
  pvr_shutdown();
}

static MpxStatus dc_present(MpxDreamcastContext *ctx) {
  const MpxDcQuadList *q = &ctx->quads;
  if (pvr_wait_ready() < 0) {
    return MPX_ERR_TIMEOUT;
  }
  dc_flip_video(ctx);
  pvr_scene_begin();
  pvr_list_begin(PVR_LIST_TR_POLY);
  /* Write straight into the store queues: pvr_prim() locks per vertex. */
  pvr_dr_state_t dr;
  pvr_dr_init(&dr);
  unsigned bound = MPX_DC_TEX_COUNT;
  for (size_t i = 0u; i < q->quad_count; ++i) {
    const MpxDcQuad *quad = &q->quads[i];
    if (quad->texture != bound) {
      bound = quad->texture;
      pvr_poly_hdr_t *hdr = (pvr_poly_hdr_t *)pvr_dr_target(dr);
      *hdr = g_dc_headers[bound];
      pvr_dr_commit(hdr);
    }
    for (int c = 0; c < 4; ++c) {
      pvr_vertex_t *v = pvr_dr_target(dr);
      v->flags = c == 3 ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
      v->x = (c & 1) != 0 ? quad->x1 : quad->x0;
      v->y = (c & 2) != 0 ? quad->y1 : quad->y0;
      v->z = 1.0f;
      v->u = (c & 1) != 0 ? quad->u1 : quad->u0;
      v->v = (c & 2) != 0 ? quad->v1 : quad->v0;
      v->argb = quad->argb[c];
      v->oargb = 0u;
      pvr_dr_commit(v);
    }
  }
  pvr_dr_finish();
  pvr_list_finish();
  pvr_scene_finish();
  return MPX_OK;
}

/* Always fills the request: a short buffer would leave stale samples looping
 * in sound RAM, so an empty ring plays silence. */
static void *dc_audio_fill(snd_stream_hnd_t stream, int want, int *got) {
  (void)stream;
  MpxPcmRingAudio *ring = g_dc_audio.ring;
  size_t bytes = want > 0 ? (size_t)want : 0u;
  bytes = bytes < sizeof(g_dc_pcm) ? bytes : sizeof(g_dc_pcm);
  size_t frame = ring->channels * sizeof(int16_t);
  size_t filled =
      mpx_pcm_ring_play(ring, g_dc_pcm, bytes / frame) * ring->channels;
  uint32_t nonzero = 0u;
  for (size_t i = 0u; i < filled; ++i) {
    nonzero += g_dc_pcm[i] != 0;
  }
  *g_dc_audio.nonzero += nonzero;
  *got = (int)bytes;
  return g_dc_pcm;
}

static void *dc_audio_thread(void *arg) {
  (void)arg;
  for (bool run = true; run;) {
    mutex_lock(&g_dc_audio.lock);
    run = g_dc_audio.run;
    if (run && g_dc_audio.playing) {
      (void)snd_stream_poll(g_dc_audio.stream);
    }
    mutex_unlock(&g_dc_audio.lock);
    thd_sleep(DC_AUDIO_POLL_MS);
  }
  return NULL;
}

static bool dc_audio_start(MpxDreamcastContext *ctx) {
  if (snd_stream_init_ex(2, DC_AUDIO_BUFFER_BYTES) < 0) {
    return false;
  }
  g_dc_audio.ring = &ctx->audio_ctx;
  g_dc_audio.nonzero = &ctx->aica_nonzero;
  g_dc_audio.stream = snd_stream_alloc(dc_audio_fill, DC_AUDIO_BUFFER_BYTES);
  if (g_dc_audio.stream == SND_STREAM_INVALID) {
    snd_stream_shutdown();
    return false;
  }
  g_dc_audio.run = true;
  g_dc_audio.thread = thd_create(false, dc_audio_thread, NULL);
  if (g_dc_audio.thread == NULL) {
    snd_stream_destroy(g_dc_audio.stream);
    snd_stream_shutdown();
    return false;
  }
  return true;
}

static void dc_audio_stop(void) {
  mutex_lock(&g_dc_audio.lock);
  g_dc_audio.run = false;
  mutex_unlock(&g_dc_audio.lock);
  (void)thd_join(g_dc_audio.thread, NULL);
  snd_stream_destroy(g_dc_audio.stream);
  snd_stream_shutdown();
}

/* Maple axes are -128..127 with down positive. */
static int16_t dc_axis_to_i16(int v) {
  int32_t scaled = (int32_t)v * 256;
  return (int16_t)(scaled > INT16_MAX   ? INT16_MAX
                   : scaled < INT16_MIN ? INT16_MIN
                                        : scaled);
}
#endif

/* Converts to RGB565 in a power-of-two texture. Alpha is dropped: Plex art is
 * JPEG. The right and bottom edges repeat once so bilinear sampling never
 * blends in unused texels. The old image survives any failure. */
static MpxStatus dc_store_texture(MpxDreamcastContext *ctx, uint8_t slot,
                                  uint32_t id, uint16_t w, uint16_t h,
                                  const uint8_t *rgba) {
  MpxDcTexture t = {
      true, id, w, h, mpx_dc_texture_dim(w), mpx_dc_texture_dim(h)};
  if (t.tex_w == 0u || t.tex_h == 0u) {
    return MPX_ERR_CAPACITY;
  }
#if MPX_DC_HW
  pvr_ptr_t vram = pvr_mem_malloc((size_t)t.tex_w * t.tex_h * 2u);
  if (vram == NULL) {
    return MPX_ERR_CAPACITY;
  }
#endif
  for (uint32_t y = 0u; y < t.tex_h && y <= h; ++y) {
    const uint8_t *row = rgba + (size_t)(y < h ? y : h - 1u) * w * 4u;
    uint16_t *dst = &g_dc_staging.rgb565[(size_t)y * t.tex_w];
    for (uint32_t x = 0u; x < t.tex_w && x <= w; ++x) {
      const uint8_t *p = row + (size_t)(x < w ? x : w - 1u) * 4u;
      dst[x] = (uint16_t)((((p[0] * 31u + 127u) / 255u) << 11) |
                          (((p[1] * 63u + 127u) / 255u) << 5) |
                          ((p[2] * 31u + 127u) / 255u));
    }
  }
#if MPX_DC_HW
  pvr_txr_load_ex(g_dc_staging.rgb565, vram, t.tex_w, t.tex_h,
                  PVR_TXRLOAD_16BPP);
  dc_free_vram(slot);
  g_dc_vram[slot] = vram;
  dc_compile_header(slot, PVR_TXRFMT_RGB565 | PVR_TXRFMT_TWIDDLED,
                    PVR_FILTER_BILINEAR, &t);
#endif
  ctx->quads.textures[slot] = t;
  return MPX_OK;
}

/* Bakes the placeholder art the software renderer paints for unknown ids. */
static MpxStatus dc_bake_fallback_art(MpxDreamcastContext *ctx) {
  static MpxDrawList list;
  static uint32_t pixels[DC_FALLBACK_DIM * DC_FALLBACK_DIM];
  MpxFbRenderer renderer;
  mpx_fb_renderer_init(&renderer, NULL, 0u);
  MpxFbTarget target = {pixels,          DC_FALLBACK_DIM,
                        DC_FALLBACK_DIM, DC_FALLBACK_DIM,
                        MPX_FB_PIX_ABGR8888, true};
  const MpxRect full = {0, 0, DC_FALLBACK_DIM, DC_FALLBACK_DIM};
  for (uint8_t i = 0u; i < MPX_DC_FALLBACK_SLOTS; ++i) {
    memset(&list, 0, sizeof(list));
    list.layout.viewport = full;
    list.cmd_count = 1u;
    list.cmds[0].type = (uint8_t)MPX_DRAW_TEXTURE_QUAD;
    list.cmds[0].rect = full;
    list.cmds[0].color = UINT32_C(0xFFFFFFFF);
    list.cmds[0].data.texture_quad.texture_id = i < 8u ? i : 1000u + (i - 8u);
    MpxStatus st = mpx_fb_render_drawlist(&renderer, &target, &list);
    if (st == MPX_OK) {
      st = dc_store_texture(ctx, (uint8_t)(MPX_DC_TEX_FALLBACK + i), 0u,
                            DC_FALLBACK_DIM, DC_FALLBACK_DIM,
                            (const uint8_t *)pixels);
    }
    if (st != MPX_OK) {
      return st;
    }
  }
  return MPX_OK;
}

static MpxStatus dc_begin_frame(void *vctx, MpxRect *out_vp) {
  MpxDreamcastContext *ctx = (MpxDreamcastContext *)vctx;
  if (ctx == NULL || out_vp == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->quads.quad_count = 0u;
  ctx->quads.video_planes = 0u;
  mpx_cjk_sheet_next(&ctx->quads.cjk);
  *out_vp = (MpxRect){0, 0, MPX_DC_FB_WIDTH, MPX_DC_FB_HEIGHT};
  return MPX_OK;
}

static MpxStatus dc_submit_drawlist(void *vctx, const MpxDrawList *list) {
  MpxDreamcastContext *ctx = (MpxDreamcastContext *)vctx;
  if (ctx == NULL || list == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxStatus st = mpx_drawlist_validate_safe_area(list);
  if (st != MPX_OK) {
    return st;
  }
#if MPX_DC_HW
  dc_pull_video(ctx);
#endif
  return mpx_dc_quads_append(&ctx->quads, list);
}

static MpxStatus dc_end_frame(void *vctx) {
  MpxDreamcastContext *ctx = (MpxDreamcastContext *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if MPX_DC_HW
  MpxStatus st = dc_present(ctx);
  if (st != MPX_OK) {
    return st;
  }
#endif
  ctx->frames_presented += 1u;
  return MPX_OK;
}

static MpxStatus dc_upload_texture(void *vctx, uint32_t id, uint16_t w,
                                   uint16_t h, const uint8_t *rgba,
                                   size_t byte_len) {
  MpxDreamcastContext *ctx = (MpxDreamcastContext *)vctx;
  if (ctx == NULL || id == 0u || rgba == NULL || w == 0u || h == 0u ||
      byte_len / 4u / w < h) {
    return MPX_ERR_INVALID_ARG;
  }
  uint8_t slot = MPX_DC_TEX_FALLBACK;
  for (uint8_t i = MPX_DC_TEX_ART; i < MPX_DC_TEX_FALLBACK; ++i) {
    const MpxDcTexture *t = &ctx->quads.textures[i];
    if (t->in_use && t->texture_id == id) {
      slot = i;
      break;
    }
    if (!t->in_use && slot == MPX_DC_TEX_FALLBACK) {
      slot = i;
    }
  }
  return slot == MPX_DC_TEX_FALLBACK
             ? MPX_ERR_CAPACITY
             : dc_store_texture(ctx, slot, id, w, h, rgba);
}

static MpxStatus dc_destroy_texture(void *vctx, uint32_t id) {
  MpxDreamcastContext *ctx = (MpxDreamcastContext *)vctx;
  if (ctx == NULL || id == 0u) {
    return MPX_ERR_INVALID_ARG;
  }
  for (uint8_t i = MPX_DC_TEX_ART; i < MPX_DC_TEX_FALLBACK; ++i) {
    MpxDcTexture *t = &ctx->quads.textures[i];
    if (t->in_use && t->texture_id == id) {
#if MPX_DC_HW
      dc_free_vram(i);
#endif
      memset(t, 0, sizeof(*t));
      return MPX_OK;
    }
  }
  return MPX_ERR_NOT_FOUND;
}

/* The PCM ring requires its consumer to be stopped around open and close. */
static MpxStatus dc_audio_open(void *vctx, uint32_t rate, uint8_t channels) {
  MpxDreamcastContext *ctx = (MpxDreamcastContext *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if MPX_DC_HW
  mutex_lock(&g_dc_audio.lock);
  if (g_dc_audio.playing) {
    snd_stream_stop(g_dc_audio.stream);
    g_dc_audio.playing = false;
  }
#endif
  MpxStatus st =
      ctx->ring_audio.open_pcm(ctx->ring_audio.ctx, rate, channels);
#if MPX_DC_HW
  if (st == MPX_OK && ctx->audio_ready) {
    snd_stream_start(g_dc_audio.stream, rate, channels == 2u);
    g_dc_audio.playing = true;
  }
  mutex_unlock(&g_dc_audio.lock);
#endif
  return st;
}

static MpxStatus dc_audio_submit(void *vctx, const int16_t *samples,
                                 size_t frames) {
  MpxDreamcastContext *ctx = (MpxDreamcastContext *)vctx;
  return ctx == NULL ? MPX_ERR_INVALID_ARG
                     : ctx->ring_audio.submit_pcm16(ctx->ring_audio.ctx,
                                                    samples, frames);
}

static MpxStatus dc_audio_volume(void *vctx, int32_t volume_milli) {
  MpxDreamcastContext *ctx = (MpxDreamcastContext *)vctx;
  return ctx == NULL ? MPX_ERR_INVALID_ARG
                     : ctx->ring_audio.set_volume_milli(ctx->ring_audio.ctx,
                                                        volume_milli);
}

static bool dc_audio_drain(void *vctx) {
  MpxDreamcastContext *ctx = (MpxDreamcastContext *)vctx;
  return ctx != NULL && ctx->ring_audio.drain(ctx->ring_audio.ctx);
}

static MpxStatus dc_audio_close(void *vctx) {
  MpxDreamcastContext *ctx = (MpxDreamcastContext *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if MPX_DC_HW
  mutex_lock(&g_dc_audio.lock);
  if (g_dc_audio.playing) {
    snd_stream_stop(g_dc_audio.stream);
    g_dc_audio.playing = false;
  }
#endif
  MpxStatus st = ctx->ring_audio.close(ctx->ring_audio.ctx);
#if MPX_DC_HW
  mutex_unlock(&g_dc_audio.lock);
#endif
  return st;
}

static MpxStatus dc_input_poll(void *vctx, MpxInputState *out) {
  MpxDreamcastContext *ctx = (MpxDreamcastContext *)vctx;
  if (ctx == NULL || out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(out, 0, sizeof(*out));
#if MPX_DC_HW
  maple_device_t *dev = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
  const cont_state_t *pad =
      dev != NULL ? (const cont_state_t *)maple_dev_status(dev) : NULL;
  if (pad == NULL) {
    ctx->last_buttons_held = 0u;
    return MPX_OK; /* unplugged */
  }
  uint32_t b = pad->buttons;
  uint32_t held = 0u;
  if ((b & CONT_DPAD_UP) || pad->joyy < -DC_STICK_THRESHOLD)
    held |= MPX_BTN_UP;
  if ((b & CONT_DPAD_DOWN) || pad->joyy > DC_STICK_THRESHOLD)
    held |= MPX_BTN_DOWN;
  if ((b & CONT_DPAD_LEFT) || pad->joyx < -DC_STICK_THRESHOLD)
    held |= MPX_BTN_LEFT;
  if ((b & CONT_DPAD_RIGHT) || pad->joyx > DC_STICK_THRESHOLD)
    held |= MPX_BTN_RIGHT;
  if (b & CONT_A) held |= MPX_BTN_ACCEPT;
  if (b & CONT_B) held |= MPX_BTN_BACK;
  if (b & (CONT_START | CONT_X)) held |= MPX_BTN_PLAY_PAUSE;
  if (b & CONT_Y) held |= MPX_BTN_MENU;
  if (pad->ltrig > DC_TRIGGER_THRESHOLD) held |= MPX_BTN_L1;
  if (pad->rtrig > DC_TRIGGER_THRESHOLD) held |= MPX_BTN_R1;
  out->buttons_held = held;
  out->buttons_pressed = held & ~ctx->last_buttons_held;
  out->stick_x = dc_axis_to_i16(pad->joyx);
  out->stick_y = dc_axis_to_i16(-pad->joyy);
  ctx->last_buttons_held = held;
  return MPX_OK;
#else
  /* Host contract build has no Maple bus. */
  return MPX_ERR_UNSUPPORTED;
#endif
}

#if MPX_DC_HW
static MpxStatus (*g_dc_player_open)(void *, MpxMediaKind, const char *,
                                     uint64_t);
static MpxStatus (*g_dc_player_close)(void *);

/* Asks the server for a transcode this console can decode in time. */
static MpxStatus dc_media_open(void *player, MpxMediaKind kind, const char *url,
                               uint64_t start_ms) {
  static char capped[MPX_HLS_URI_MAX];
  MpxStatus st = mpx_dc_media_cap_url(url, capped, sizeof(capped));
  mpx_dc_media_reset(&g_dc_media);
  return st == MPX_OK ? g_dc_player_open(player, kind, capped, start_ms) : st;
}

static MpxStatus dc_media_close(void *player) {
  MpxStatus st = g_dc_player_close(player);
  mpx_dc_media_reset(&g_dc_media);
  return st;
}
#endif

MpxStatus mpx_dreamcast_hal_init(MpxDreamcastContext *ctx,
                                 MpxPlatformHal *out_hal) {
  if (ctx == NULL || out_hal == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(ctx, 0, sizeof(*ctx));
  memset(out_hal, 0, sizeof(*out_hal));

  MpxStatus st = mpx_dc_quads_init(&ctx->quads, g_dc_staging.sheet);
  if (st != MPX_OK) {
    return st;
  }
#if MPX_DC_HW
  if (!dc_pvr_start(ctx)) {
    return MPX_ERR_IO;
  }
#endif
  st = dc_bake_fallback_art(ctx);
  if (st == MPX_OK) {
    st = mpx_pcm_ring_init(&ctx->audio_ctx, &ctx->ring_audio);
  }
  if (st == MPX_OK) {
#if MPX_DC_HW
    st = mpx_dc_vmu_storage_init(&g_dc_vmu, &out_hal->storage);
#else
    st = mpx_kv_storage_init_ram(&ctx->storage_ctx, &out_hal->storage);
#endif
  }
  if (st == MPX_OK) {
    st = mpx_sock_net_init(&ctx->net_ctx, MPX_DC_NET_TIMEOUT_MS, &out_hal->net);
  }
  out_hal->audio = (MpxAudioHal){ctx, dc_audio_open, dc_audio_submit,
                                 dc_audio_volume, dc_audio_close,
                                 dc_audio_drain};
  if (st == MPX_OK) {
    st = mpx_player_init(&ctx->media_ctx, out_hal->net, &out_hal->audio,
                         g_dc_media_buf.net_buf,
                         sizeof(g_dc_media_buf.net_buf), &out_hal->media);
  }
  if (st != MPX_OK) {
#if MPX_DC_HW
    dc_pvr_stop();
#endif
    return st;
  }
  ctx->media_ctx.stretches_sound = true; /* dc_audio_fill does. */
#if MPX_DC_HW
  /* The runner requires media.ctx to stay the player, so only wrap. */
  g_dc_player_open = out_hal->media.open_stream;
  g_dc_player_close = out_hal->media.close;
  out_hal->media.open_stream = dc_media_open;
  out_hal->media.close = dc_media_close;
#endif
  ctx->media_hal = out_hal->media;
  ctx->audio_hal = out_hal->audio;
#if MPX_DC_HW
  ctx->audio_ready = dc_audio_start(ctx);
#endif

  out_hal->gfx = (MpxGfxHal){ctx,          dc_begin_frame,
                             dc_submit_drawlist, dc_end_frame,
                             dc_upload_texture,  dc_destroy_texture};
  out_hal->input = (MpxInputHal){ctx, dc_input_poll};
  ctx->initialized = true;
  return MPX_OK;
}

#if MPX_DC_HW
/* What the last try answered, and since when the present one goes on, or 0. */
static atomic_bool g_dc_net_up;
static atomic_int g_dc_net_fault, g_dc_net_code;
static atomic_uint g_dc_net_tried_ms;

static unsigned dc_now_ms(void) { return (unsigned)timer_ms_gettime64() | 1u; }

static bool dc_has_address(void) {
  return net_default_dev != NULL && net_default_dev->ip_addr[0] != 0u;
}

/* KallistiOS would do this before main(), with a black screen for up to a minute. */
static void *dc_network_main(void *arg) {
  enum { AGAIN_MS = 5000, LOOK_MS = 250 };
  MpxDreamcastContext *ctx = arg;
  bba_init();
  la_init();
  while (!dc_has_address()) {
    atomic_store(&g_dc_net_tried_ms, dc_now_ms());
    int answer = 0;
    if (dcload_type == DCLOAD_TYPE_IP) {
      extern void arch_init_net_dcload_ip(void);
      arch_init_net_dcload_ip(); /* Keeps the address the loader uses. */
    } else {
      answer = net_init(0); /* Waits up to ten seconds for a link, and then up to
                             * a minute for an address. */
    }
    if (net_default_dev == NULL) {
      atomic_store(&g_dc_net_tried_ms, 0u);
      atomic_store(&g_dc_net_code, answer);
      atomic_store(&g_dc_net_fault, LIST_EMPTY(net_get_if_list())
                                        ? MPX_REACH_NO_ADAPTER
                                        : MPX_REACH_NO_CABLE);
      thd_sleep(AGAIN_MS);
      continue;
    }
    while (!dc_has_address()) {
      thd_sleep(LOOK_MS); /* KallistiOS goes on asking. */
    }
  }
#ifdef MPX_DC_TLS
  ctx->tls_ready = mpx_dreamcast_tls_init(&ctx->net_ctx) == MPX_OK;
#else
  (void)ctx;
#endif
  atomic_store(&g_dc_net_up, true);
  return NULL;
}
#endif

bool mpx_dreamcast_hal_start_network(MpxDreamcastContext *ctx) {
#if MPX_DC_HW
  return thd_create(true, dc_network_main, ctx) != NULL;
#else
  return ctx != NULL; /* host contract build: OS network stack */
#endif
}

bool mpx_dreamcast_hal_network_up(MpxReachWhy *why, int32_t *code) {
#if MPX_DC_HW
  enum { ADDRESS_MS = 15000 };
  if (atomic_load(&g_dc_net_up)) {
    return true;
  }
  const unsigned since = atomic_load(&g_dc_net_tried_ms);
  if (since != 0u && dc_now_ms() - since >= ADDRESS_MS && !dc_has_address()) {
    *why = MPX_REACH_NO_ADDRESS;
    *code = 0;
  } else {
    *why = (MpxReachWhy)atomic_load(&g_dc_net_fault);
    *code = atomic_load(&g_dc_net_code);
  }
  return false;
#else
  (void)why;
  (void)code;
  return true;
#endif
}

MpxStatus mpx_dreamcast_hal_open_video_decoder(MpxDreamcastContext *ctx) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if MPX_DC_HW
  MpxStatus st =
      mpx_dc_media_attach(&g_dc_media, &ctx->media_ctx, timer_us_gettime64);
  ctx->media = st == MPX_OK ? &g_dc_media : NULL;
  return st;
#else
  return MPX_ERR_UNSUPPORTED;
#endif
}

MpxStatus mpx_dreamcast_hal_shutdown(MpxDreamcastContext *ctx) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  if (!ctx->initialized) {
    return MPX_OK;
  }
  if (ctx->media_ctx.state != MPX_PLAYER_IDLE) {
    (void)ctx->media_hal.close(ctx->media_hal.ctx);
  }
  if (ctx->audio_ctx.open) {
    (void)ctx->audio_hal.close(ctx->audio_hal.ctx);
  }
  mpx_sock_net_shutdown(&ctx->net_ctx);
#if MPX_DC_HW
#ifdef MPX_DC_TLS
  if (ctx->tls_ready) {
    mpx_dreamcast_tls_shutdown();
    ctx->tls_ready = false;
  }
#endif
  if (ctx->audio_ready) {
    dc_audio_stop();
    ctx->audio_ready = false;
  }
  dc_pvr_stop();
#endif
  ctx->initialized = false;
  return MPX_OK;
}
