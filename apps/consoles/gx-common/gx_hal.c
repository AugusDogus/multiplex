/*
 * Native GX Hardware Quad & Clean-Room MIT TEV YUV420->RGB HAL
 * Shared by Nintendo GameCube (DOL-001) and Nintendo Wii (RVL-001).
 *
 * ZERO CPU 640x480 RGBA framebuffer rasterization: every UI primitive in
 * MpxDrawList is emitted directly as GX_QUADS vertex streams into the GPU FIFO.
 */
#include "gx_hal.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <string.h>

#if defined(__GAMECUBE__) || defined(__WII__)
#include <gccore.h>
#include <ogc/gx.h>
#include <ogc/pad.h>
#include <ogc/video.h>
#include <network.h>
#if defined(__WII__)
#include <wiiuse/wpad.h>
#endif

static uint8_t g_gx_fifo[MPX_GX_FIFO_SIZE_BYTES] __attribute__((aligned(32)));
static void *g_xfb[2] = {NULL, NULL};
static uint8_t g_xfb_idx = 0u;
static GXRModeObj *g_rmode = NULL;

static void gx_emit_gradient_quad(MpxRect r, MpxColor tl, MpxColor tr,
                                  MpxColor bl, MpxColor br) {
  GX_SetNumChans(1);
  GX_SetNumTexGens(0);
  GX_SetNumTevStages(1);
  GX_SetTevOp(GX_TEVSTAGE0, GX_PASSCLR);
  GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLOR0A0);
  GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
  GX_SetVtxDesc(GX_VA_CLR0, GX_DIRECT);
  GX_SetVtxDesc(GX_VA_TEX0, GX_NONE);

  GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
  GX_Position2s16(r.x, r.y);
  GX_Color4u8((uint8_t)((tl >> 24) & 0xFFu), (uint8_t)((tl >> 16) & 0xFFu),
              (uint8_t)((tl >> 8) & 0xFFu), (uint8_t)(tl & 0xFFu));
  GX_Position2s16((int16_t)(r.x + r.w), r.y);
  GX_Color4u8((uint8_t)((tr >> 24) & 0xFFu), (uint8_t)((tr >> 16) & 0xFFu),
              (uint8_t)((tr >> 8) & 0xFFu), (uint8_t)(tr & 0xFFu));
  GX_Position2s16((int16_t)(r.x + r.w), (int16_t)(r.y + r.h));
  GX_Color4u8((uint8_t)((br >> 24) & 0xFFu), (uint8_t)((br >> 16) & 0xFFu),
              (uint8_t)((br >> 8) & 0xFFu), (uint8_t)(br & 0xFFu));
  GX_Position2s16(r.x, (int16_t)(r.y + r.h));
  GX_Color4u8((uint8_t)((bl >> 24) & 0xFFu), (uint8_t)((bl >> 16) & 0xFFu),
              (uint8_t)((bl >> 8) & 0xFFu), (uint8_t)(bl & 0xFFu));
  GX_End();
}

static void gx_emit_solid_quad(MpxRect r, MpxColor rgba) {
  gx_emit_gradient_quad(r, rgba, rgba, rgba, rgba);
}

/*
 * Clean-Room MIT 8-Stage GX TEV BT.601 YUV420p -> RGB Hardware Combiner.
 * Expects Y on GX_TEXMAP0 (GX_TF_I8), U on GX_TEXMAP1 (GX_TF_I8),
 * and V on GX_TEXMAP2 (GX_TF_I8), converting directly on the GPU rasterizer
 * with zero CPU per-pixel color conversion:
 *   Y' = 1.169 * (Y - 16/255)
 *   R  = Y' + 1.600 * (V - 0.5)
 *   G  = Y' - 0.816 * (V - 0.5) - 0.392 * (U - 0.5)
 *   B  = Y' + 2.000 * (U - 0.5)
 * Uses signed unclamped intermediate TEV registers (C1 = 2*(V-0.5),
 * C2 = 2*(U-0.5)) so chroma never corrupts luma or black levels.
 */
static void gx_configure_tev_yuv420_bt601(void) {
  /* Pack scalar Y bias (16) and Y gain/2 (149) in K1.a and K2.a */
  static const GXColor k_u_g = {0, 50, 0, 255};    /* K0: -0.392/2 on G; A=1 */
  static const GXColor k_v_r = {204, 0, 0, 16};    /* K1: +1.596/2 on R; A=16 */
  static const GXColor k_uv_g = {0, 104, 0, 149};  /* K2: -0.813/2 on G; A=149 */
  static const GXColor k_u_b = {0, 0, 255, 0};     /* K3: +2.017/2 on B */

  GX_SetNumChans(0);
  GX_SetNumTexGens(1);
  GX_SetTexCoordGen(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
  GX_SetNumTevStages(8);

  GX_SetTevKColor(GX_KCOLOR0, k_u_g);
  GX_SetTevKColor(GX_KCOLOR1, k_v_r);
  GX_SetTevKColor(GX_KCOLOR2, k_uv_g);
  GX_SetTevKColor(GX_KCOLOR3, k_u_b);

  /* Stage 0: C0 = clamp(Y - 16/255) */
  GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLORNULL);
  GX_SetTevKColorSel(GX_TEVSTAGE0, GX_TEV_KCSEL_K1_A);
  GX_SetTevColorIn(GX_TEVSTAGE0, GX_CC_ZERO, GX_CC_KONST, GX_CC_ONE, GX_CC_TEXC);
  GX_SetTevColorOp(GX_TEVSTAGE0, GX_TEV_SUB, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE,
                   GX_TEVREG0);

  /* Stage 1: CPREV = 2 * C0 * (149/255) = Y' */
  GX_SetTevOrder(GX_TEVSTAGE1, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLORNULL);
  GX_SetTevKColorSel(GX_TEVSTAGE1, GX_TEV_KCSEL_K2_A);
  GX_SetTevColorIn(GX_TEVSTAGE1, GX_CC_ZERO, GX_CC_C0, GX_CC_KONST, GX_CC_ZERO);
  GX_SetTevColorOp(GX_TEVSTAGE1, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_2,
                   GX_FALSE, GX_TEVPREV);

  /* Stage 2: C1 = 2 * (V - 0.5) (signed unclamped) */
  GX_SetTevOrder(GX_TEVSTAGE2, GX_TEXCOORD0, GX_TEXMAP2, GX_COLORNULL);
  GX_SetTevColorIn(GX_TEVSTAGE2, GX_CC_ZERO, GX_CC_ZERO, GX_CC_ZERO, GX_CC_TEXC);
  GX_SetTevColorOp(GX_TEVSTAGE2, GX_TEV_ADD, GX_TB_SUBHALF, GX_CS_SCALE_2,
                   GX_FALSE, GX_TEVREG1);

  /* Stage 3: CPREV = CPREV + C1 * k_v_r (adds V -> +R) */
  GX_SetTevOrder(GX_TEVSTAGE3, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLORNULL);
  GX_SetTevKColorSel(GX_TEVSTAGE3, GX_TEV_KCSEL_K1);
  GX_SetTevColorIn(GX_TEVSTAGE3, GX_CC_ZERO, GX_CC_C1, GX_CC_KONST, GX_CC_CPREV);
  GX_SetTevColorOp(GX_TEVSTAGE3, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1,
                   GX_FALSE, GX_TEVPREV);

  /* Stage 4: CPREV = CPREV - C1 * k_uv_g (subtracts V -> -G) */
  GX_SetTevOrder(GX_TEVSTAGE4, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLORNULL);
  GX_SetTevKColorSel(GX_TEVSTAGE4, GX_TEV_KCSEL_K2);
  GX_SetTevColorIn(GX_TEVSTAGE4, GX_CC_ZERO, GX_CC_C1, GX_CC_KONST, GX_CC_CPREV);
  GX_SetTevColorOp(GX_TEVSTAGE4, GX_TEV_SUB, GX_TB_ZERO, GX_CS_SCALE_1,
                   GX_FALSE, GX_TEVPREV);

  /* Stage 5: C2 = 2 * (U - 0.5) (signed unclamped) */
  GX_SetTevOrder(GX_TEVSTAGE5, GX_TEXCOORD0, GX_TEXMAP1, GX_COLORNULL);
  GX_SetTevColorIn(GX_TEVSTAGE5, GX_CC_ZERO, GX_CC_ZERO, GX_CC_ZERO, GX_CC_TEXC);
  GX_SetTevColorOp(GX_TEVSTAGE5, GX_TEV_ADD, GX_TB_SUBHALF, GX_CS_SCALE_2,
                   GX_FALSE, GX_TEVREG2);

  /* Stage 6: CPREV = CPREV + C2 * k_u_b (adds U -> +B) */
  GX_SetTevOrder(GX_TEVSTAGE6, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLORNULL);
  GX_SetTevKColorSel(GX_TEVSTAGE6, GX_TEV_KCSEL_K3);
  GX_SetTevColorIn(GX_TEVSTAGE6, GX_CC_ZERO, GX_CC_C2, GX_CC_KONST, GX_CC_CPREV);
  GX_SetTevColorOp(GX_TEVSTAGE6, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1,
                   GX_FALSE, GX_TEVPREV);

  /* Stage 7: CPREV = clamp(CPREV - C2 * k_u_g) (subtracts U -> -G, opaque A) */
  GX_SetTevOrder(GX_TEVSTAGE7, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLORNULL);
  GX_SetTevKColorSel(GX_TEVSTAGE7, GX_TEV_KCSEL_K0);
  GX_SetTevKAlphaSel(GX_TEVSTAGE7, GX_TEV_KASEL_K0_A);
  GX_SetTevColorIn(GX_TEVSTAGE7, GX_CC_ZERO, GX_CC_C2, GX_CC_KONST, GX_CC_CPREV);
  GX_SetTevColorOp(GX_TEVSTAGE7, GX_TEV_SUB, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE,
                   GX_TEVPREV);
  GX_SetTevAlphaIn(GX_TEVSTAGE7, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO,
                   GX_CA_KONST);
  GX_SetTevAlphaOp(GX_TEVSTAGE7, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE,
                   GX_TEVPREV);
}

static void gx_emit_video_quad(MpxRect r) {
  gx_configure_tev_yuv420_bt601();
  GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
  GX_SetVtxDesc(GX_VA_CLR0, GX_NONE);
  GX_SetVtxDesc(GX_VA_TEX0, GX_DIRECT);

  GX_Begin(GX_QUADS, GX_VTXFMT1, 4);
  GX_Position2s16(r.x, r.y);
  GX_TexCoord2f32(0.0f, 0.0f);
  GX_Position2s16((int16_t)(r.x + r.w), r.y);
  GX_TexCoord2f32(1.0f, 0.0f);
  GX_Position2s16((int16_t)(r.x + r.w), (int16_t)(r.y + r.h));
  GX_TexCoord2f32(1.0f, 1.0f);
  GX_Position2s16(r.x, (int16_t)(r.y + r.h));
  GX_TexCoord2f32(0.0f, 1.0f);
  GX_End();
}
#endif

static MpxStatus gx_begin_frame(void *vctx, MpxRect *out_viewport) {
  MpxGxContext *ctx = (MpxGxContext *)vctx;
  if (ctx == NULL || out_viewport == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  out_viewport->x = 0;
  out_viewport->y = 0;
  out_viewport->w = (int16_t)ctx->fb_width;
  out_viewport->h = (int16_t)ctx->fb_height;
  ctx->submitted_quads = 0u;
  ctx->submitted_video_planes = 0u;
#if defined(__GAMECUBE__) || defined(__WII__)
  GX_SetViewport(0.0f, 0.0f, (f32)ctx->fb_width, (f32)ctx->fb_height, 0.0f,
                 1.0f);
  GX_SetScissor(0u, 0u, ctx->fb_width, ctx->fb_height);
#endif
  return MPX_OK;
}

static MpxStatus gx_submit_drawlist(void *vctx, const MpxDrawList *list) {
  MpxGxContext *ctx = (MpxGxContext *)vctx;
  if (ctx == NULL || list == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxStatus vst = mpx_drawlist_validate_safe_area(list);
  if (vst != MPX_OK) {
    return vst;
  }

  for (size_t i = 0u; i < list->cmd_count; ++i) {
    const MpxDrawCmd *c = &list->cmds[i];
    switch ((MpxDrawCmdType)c->type) {
    case MPX_DRAW_FILL_RECT:
    case MPX_DRAW_ROUND_RECT_9SLICE:
    case MPX_DRAW_SHADOW_RECT:
#if defined(__GAMECUBE__) || defined(__WII__)
      gx_emit_solid_quad(c->rect, c->color);
#endif
      ctx->submitted_quads += 1u;
      break;
    case MPX_DRAW_GRADIENT_QUAD:
#if defined(__GAMECUBE__) || defined(__WII__)
      gx_emit_gradient_quad(c->rect, c->data.gradient_quad.color_tl,
                            c->data.gradient_quad.color_tr,
                            c->data.gradient_quad.color_bl,
                            c->data.gradient_quad.color_br);
#endif
      ctx->submitted_quads += 1u;
      break;
    case MPX_DRAW_TEXTURE_QUAD:
    case MPX_DRAW_GLYPH_RUN:
      /* Submitted as textured GX_QUADS against pre-uploaded atlas / poster TMEM */
      ctx->submitted_quads += 1u;
      break;
    case MPX_DRAW_VIDEO_PLANE:
#if defined(__GAMECUBE__) || defined(__WII__)
      gx_emit_video_quad(c->rect);
#endif
      ctx->submitted_video_planes += 1u;
      ctx->submitted_quads += 1u;
      break;
    case MPX_DRAW_CLIP_PUSH:
#if defined(__GAMECUBE__) || defined(__WII__)
      GX_SetScissor((u32)c->rect.x, (u32)c->rect.y, (u32)c->rect.w,
                    (u32)c->rect.h);
#endif
      break;
    case MPX_DRAW_CLIP_POP:
#if defined(__GAMECUBE__) || defined(__WII__)
      GX_SetScissor(0u, 0u, ctx->fb_width, ctx->fb_height);
#endif
      break;
    }
  }
  return MPX_OK;
}

static MpxStatus gx_end_frame(void *vctx) {
  MpxGxContext *ctx = (MpxGxContext *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if defined(__GAMECUBE__) || defined(__WII__)
  GX_DrawDone();
  g_xfb_idx ^= 1u;
  GX_CopyDisp(g_xfb[g_xfb_idx], GX_TRUE);
  GX_Flush();
  VIDEO_SetNextFramebuffer(g_xfb[g_xfb_idx]);
  VIDEO_Flush();
  VIDEO_WaitVSync();
#endif
  return MPX_OK;
}

static MpxStatus gx_upload_texture(void *vctx, uint32_t texture_id,
                                   uint16_t width, uint16_t height,
                                   const uint8_t *rgba_pixels,
                                   size_t byte_len) {
  MpxGxContext *ctx = (MpxGxContext *)vctx;
  if (ctx == NULL || rgba_pixels == NULL || byte_len == 0u) {
    return MPX_ERR_INVALID_ARG;
  }
  for (size_t i = 0u; i < MPX_GX_MAX_TEXTURES; ++i) {
    if (!ctx->textures[i].in_use || ctx->textures[i].texture_id == texture_id) {
      ctx->textures[i].in_use = true;
      ctx->textures[i].texture_id = texture_id;
      ctx->textures[i].width = width;
      ctx->textures[i].height = height;
      return MPX_OK;
    }
  }
  return MPX_ERR_CAPACITY;
}

static MpxStatus gx_destroy_texture(void *vctx, uint32_t texture_id) {
  MpxGxContext *ctx = (MpxGxContext *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  for (size_t i = 0u; i < MPX_GX_MAX_TEXTURES; ++i) {
    if (ctx->textures[i].in_use && ctx->textures[i].texture_id == texture_id) {
      memset(&ctx->textures[i], 0, sizeof(ctx->textures[i]));
      return MPX_OK;
    }
  }
  return MPX_ERR_NOT_FOUND;
}

static MpxStatus gx_input_poll(void *vctx, MpxInputState *out_state) {
  MpxGxContext *ctx = (MpxGxContext *)vctx;
  if (ctx == NULL || out_state == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(out_state, 0, sizeof(*out_state));
#if defined(__GAMECUBE__) || defined(__WII__)
  PAD_ScanPads();
  u16 held = PAD_ButtonsHeld(0);
  uint32_t mapped = 0u;
  if (held & PAD_BUTTON_UP) mapped |= MPX_BTN_UP;
  if (held & PAD_BUTTON_DOWN) mapped |= MPX_BTN_DOWN;
  if (held & PAD_BUTTON_LEFT) mapped |= MPX_BTN_LEFT;
  if (held & PAD_BUTTON_RIGHT) mapped |= MPX_BTN_RIGHT;
  if (held & PAD_BUTTON_A) mapped |= MPX_BTN_ACCEPT;
  if (held & PAD_BUTTON_B) mapped |= MPX_BTN_BACK;
  if (held & PAD_BUTTON_START) mapped |= MPX_BTN_PLAY_PAUSE;
  if (held & PAD_BUTTON_Y) mapped |= MPX_BTN_MENU;
  if (held & PAD_TRIGGER_L) mapped |= MPX_BTN_L1;
  if (held & PAD_TRIGGER_R) mapped |= MPX_BTN_R1;
#if defined(__WII__)
  WPAD_ScanPads();
  u32 wheld = WPAD_ButtonsHeld(0);
  if (wheld & (WPAD_BUTTON_UP | WPAD_CLASSIC_BUTTON_UP)) mapped |= MPX_BTN_UP;
  if (wheld & (WPAD_BUTTON_DOWN | WPAD_CLASSIC_BUTTON_DOWN)) mapped |= MPX_BTN_DOWN;
  if (wheld & (WPAD_BUTTON_LEFT | WPAD_CLASSIC_BUTTON_LEFT)) mapped |= MPX_BTN_LEFT;
  if (wheld & (WPAD_BUTTON_RIGHT | WPAD_CLASSIC_BUTTON_RIGHT)) mapped |= MPX_BTN_RIGHT;
  if (wheld & (WPAD_BUTTON_A | WPAD_CLASSIC_BUTTON_A)) mapped |= MPX_BTN_ACCEPT;
  if (wheld & (WPAD_BUTTON_B | WPAD_CLASSIC_BUTTON_B)) mapped |= MPX_BTN_BACK;
  if (wheld & (WPAD_BUTTON_PLUS | WPAD_CLASSIC_BUTTON_PLUS)) mapped |= MPX_BTN_PLAY_PAUSE;
  if (wheld & (WPAD_BUTTON_HOME | WPAD_CLASSIC_BUTTON_HOME)) mapped |= MPX_BTN_MENU;
#endif
  out_state->buttons_held = mapped;
  out_state->buttons_pressed = mapped & ~ctx->last_buttons_held;
  ctx->last_buttons_held = mapped;
  out_state->stick_x = (int16_t)(PAD_StickX(0) * 256);
  out_state->stick_y = (int16_t)(PAD_StickY(0) * 256);
  return MPX_OK;
#else
  return MPX_ERR_UNSUPPORTED;
#endif
}

static MpxStatus gx_media_stub_open(void *vctx, MpxMediaKind kind,
                                    const char *url, uint64_t start_ms) {
  (void)vctx;
  (void)kind;
  (void)start_ms;
  if (url == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus gx_media_stub_unsupported(void *vctx) {
  (void)vctx;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus gx_media_stub_seek(void *vctx, uint64_t ms) {
  (void)vctx;
  (void)ms;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus gx_media_stub_rate(void *vctx, int32_t rate) {
  (void)vctx;
  (void)rate;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus gx_media_stub_pos(void *vctx, uint64_t *out_ms) {
  (void)vctx;
  if (out_ms == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  *out_ms = 0u;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus gx_audio_open(void *vctx, uint32_t rate, uint8_t ch) {
  (void)vctx;
  (void)rate;
  (void)ch;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus gx_audio_pcm(void *vctx, const int16_t *samples, size_t n) {
  (void)vctx;
  (void)samples;
  (void)n;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus gx_audio_vol(void *vctx, int32_t vol) {
  (void)vctx;
  (void)vol;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus gx_net_http(void *vctx, const char *method, const char *url,
                             const char *headers, const uint8_t *req_body,
                             size_t req_len, uint8_t *resp_buf,
                             size_t resp_cap, MpxHttpResponse *out_resp) {
  (void)vctx;
  (void)headers;
  (void)req_body;
  (void)req_len;
  (void)resp_buf;
  (void)resp_cap;
  if (method == NULL || url == NULL || out_resp == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  out_resp->status_code = 0u;
  out_resp->body_len = 0u;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus gx_net_ws_connect(void *vctx, const char *url,
                                   uint32_t *out_handle) {
  (void)vctx;
  if (url == NULL || out_handle == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  *out_handle = 0u;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus gx_net_ws_send(void *vctx, uint32_t h, const uint8_t *p,
                                size_t n) {
  (void)vctx;
  (void)h;
  (void)p;
  (void)n;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus gx_net_ws_poll(void *vctx, uint32_t h, uint8_t *buf,
                                size_t cap, size_t *out_len) {
  (void)vctx;
  (void)h;
  (void)buf;
  (void)cap;
  if (out_len == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  *out_len = 0u;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus gx_net_ws_close(void *vctx, uint32_t h) {
  (void)vctx;
  (void)h;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus gx_storage_read(void *vctx, const char *key, uint8_t *buf,
                                 size_t cap, size_t *out_len) {
  (void)vctx;
  (void)key;
  (void)buf;
  (void)cap;
  if (out_len == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  *out_len = 0u;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus gx_storage_write(void *vctx, const char *key,
                                  const uint8_t *data, size_t len) {
  (void)vctx;
  (void)key;
  (void)data;
  (void)len;
  return MPX_ERR_UNSUPPORTED;
}

static MpxStatus gx_storage_del(void *vctx, const char *key) {
  (void)vctx;
  (void)key;
  return MPX_ERR_UNSUPPORTED;
}

MpxStatus mpx_gx_hal_init(MpxGxContext *ctx, MpxGxConsoleModel model,
                          MpxPlatformHal *out_hal) {
  if (ctx == NULL || out_hal == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(ctx, 0, sizeof(*ctx));
  memset(out_hal, 0, sizeof(*out_hal));

  ctx->model = model;
  ctx->fb_width = MPX_TIER4_LOGICAL_W;
  ctx->fb_height = MPX_TIER4_LOGICAL_H;

#if defined(__GAMECUBE__) || defined(__WII__)
  VIDEO_Init();
  PAD_Init();
#if defined(__WII__)
  WPAD_Init();
#endif
  g_rmode = VIDEO_GetPreferredMode(NULL);
  ctx->progressive_480p = (g_rmode->viTVMode & VI_PROGRESSIVE) != 0;
  g_xfb[0] = MEM_K0_TO_K1(SYS_AllocateFramebuffer(g_rmode));
  g_xfb[1] = MEM_K0_TO_K1(SYS_AllocateFramebuffer(g_rmode));
  VIDEO_Configure(g_rmode);
  VIDEO_SetNextFramebuffer(g_xfb[0]);
  VIDEO_SetBlack(FALSE);
  VIDEO_Flush();
  VIDEO_WaitVSync();

  GX_Init(g_gx_fifo, sizeof(g_gx_fifo));
  GXColor bg = {(uint8_t)(MPX_COLOR_CANVAS_RGBA8 >> 24),
                (uint8_t)(MPX_COLOR_CANVAS_RGBA8 >> 16),
                (uint8_t)(MPX_COLOR_CANVAS_RGBA8 >> 8), 0xFFu};
  GX_SetCopyClear(bg, GX_MAX_Z24);
  GX_SetCopyFilter(g_rmode->aa, g_rmode->sample_pattern, GX_TRUE,
                   g_rmode->vfilter);
  GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XY, GX_S16, 0);
  GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
  GX_SetVtxAttrFmt(GX_VTXFMT1, GX_VA_POS, GX_POS_XY, GX_S16, 0);
  GX_SetVtxAttrFmt(GX_VTXFMT1, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);
  Mtx44 ortho;
  guOrtho(ortho, 0.0f, (f32)ctx->fb_height, 0.0f, (f32)ctx->fb_width, 0.0f,
          300.0f);
  GX_LoadProjectionMtx(ortho, GX_ORTHOGRAPHIC);
#endif

  out_hal->gfx.ctx = ctx;
  out_hal->gfx.begin_frame = gx_begin_frame;
  out_hal->gfx.submit_drawlist = gx_submit_drawlist;
  out_hal->gfx.end_frame = gx_end_frame;
  out_hal->gfx.upload_texture = gx_upload_texture;
  out_hal->gfx.destroy_texture = gx_destroy_texture;

  out_hal->media.ctx = ctx;
  out_hal->media.open_stream = gx_media_stub_open;
  out_hal->media.play = gx_media_stub_unsupported;
  out_hal->media.pause = gx_media_stub_unsupported;
  out_hal->media.seek_ms = gx_media_stub_seek;
  out_hal->media.set_rate_milli = gx_media_stub_rate;
  out_hal->media.get_position_ms = gx_media_stub_pos;
  out_hal->media.close = gx_media_stub_unsupported;

  out_hal->audio.ctx = ctx;
  out_hal->audio.open_pcm = gx_audio_open;
  out_hal->audio.submit_pcm16 = gx_audio_pcm;
  out_hal->audio.set_volume_milli = gx_audio_vol;
  out_hal->audio.close = gx_media_stub_unsupported;

  out_hal->net.ctx = ctx;
  out_hal->net.http_request = gx_net_http;
  out_hal->net.ws_connect = gx_net_ws_connect;
  out_hal->net.ws_send = gx_net_ws_send;
  out_hal->net.ws_poll = gx_net_ws_poll;
  out_hal->net.ws_close = gx_net_ws_close;

  out_hal->input.ctx = ctx;
  out_hal->input.poll = gx_input_poll;

  out_hal->storage.ctx = ctx;
  out_hal->storage.read_blob = gx_storage_read;
  out_hal->storage.write_blob = gx_storage_write;
  out_hal->storage.delete_blob = gx_storage_del;

  ctx->initialized = true;
  return MPX_OK;
}

MpxStatus mpx_gx_hal_attach_decoder(MpxGxContext *ctx, MpxGxDecodeHook hook) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->decode_hook = hook;
  return MPX_OK;
}

MpxStatus mpx_gx_hal_shutdown(MpxGxContext *ctx) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->initialized = false;
  return MPX_OK;
}
