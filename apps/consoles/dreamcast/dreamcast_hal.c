/*
 * Sega Dreamcast PVR2 / Maple / AICA HAL on KallistiOS.
 * Clean-room MIT C11 implementation (zero malloc).
 */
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
#include <dc/maple.h>
#include <dc/maple/controller.h>
#include <dc/pvr.h>
#include <dc/sound/stream.h>
#include <dc/video.h>
#include <kos/mutex.h>
#include <kos/net.h>
#include <kos/thread.h>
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
  DC_AUDIO_BUFFER_BYTES = 16 * 1024, /* per channel in sound RAM */
  DC_AUDIO_POLL_MS = 10,
  DC_STICK_THRESHOLD = 48,
  DC_TRIGGER_THRESHOLD = 96
};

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
  ctx->progressive_480p = vid_check_cable() == CT_VGA;
  return true;
}

static void dc_pvr_stop(void) {
  for (uint8_t i = 0u; i < MPX_DC_TEX_COUNT; ++i) {
    dc_free_vram(i);
  }
  pvr_shutdown();
}

static MpxStatus dc_present(const MpxDcQuadList *q) {
  if (pvr_wait_ready() < 0) {
    return MPX_ERR_TIMEOUT;
  }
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
      mpx_pcm_ring_pop(ring, g_dc_pcm, bytes / frame) * ring->channels;
  memset(g_dc_pcm + filled, 0, bytes - filled * sizeof(int16_t));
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
  *out_vp = (MpxRect){0, 0, MPX_DC_FB_WIDTH, MPX_DC_FB_HEIGHT};
  return MPX_OK;
}

static MpxStatus dc_submit_drawlist(void *vctx, const MpxDrawList *list) {
  MpxDreamcastContext *ctx = (MpxDreamcastContext *)vctx;
  if (ctx == NULL || list == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxStatus st = mpx_drawlist_validate_safe_area(list);
  return st == MPX_OK ? mpx_dc_quads_append(&ctx->quads, list) : st;
}

static MpxStatus dc_end_frame(void *vctx) {
  MpxDreamcastContext *ctx = (MpxDreamcastContext *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if MPX_DC_HW
  MpxStatus st = dc_present(&ctx->quads);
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
    st = mpx_kv_storage_init_ram(&ctx->storage_ctx, &out_hal->storage);
  }
  if (st == MPX_OK) {
    st = mpx_sock_net_init(&ctx->net_ctx, 5000u, &out_hal->net);
  }
  out_hal->audio = (MpxAudioHal){ctx, dc_audio_open, dc_audio_submit,
                                 dc_audio_volume, dc_audio_close};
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
  ctx->media_hal = out_hal->media;
  ctx->audio_hal = out_hal->audio;
#if MPX_DC_HW
  /* KOS_INIT_FLAGS(INIT_NET) already probed the adapter and ran DHCP. */
  ctx->network_ready =
      net_default_dev != NULL && net_default_dev->ip_addr[0] != 0u;
  ctx->audio_ready = dc_audio_start(ctx);
#endif

  out_hal->gfx = (MpxGfxHal){ctx,          dc_begin_frame,
                             dc_submit_drawlist, dc_end_frame,
                             dc_upload_texture,  dc_destroy_texture};
  out_hal->input = (MpxInputHal){ctx, dc_input_poll};
  ctx->initialized = true;
  return MPX_OK;
}

MpxStatus mpx_dreamcast_hal_open_video_decoder(MpxDreamcastContext *ctx) {
  return ctx == NULL ? MPX_ERR_INVALID_ARG : MPX_ERR_UNSUPPORTED;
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
  if (ctx->audio_ready) {
    dc_audio_stop();
    ctx->audio_ready = false;
  }
  dc_pvr_stop();
#endif
  ctx->initialized = false;
  return MPX_OK;
}
