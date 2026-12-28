/*
 * NV2A quad renderer for the original Xbox. Clean-room MIT C11 implementation.
 */
#include "xbox_gpu.h"
#include "../shared/mpx_video_bt601.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <pbkit/pbkit.h>
#include <string.h>
#include <xboxkrnl/xboxkrnl.h>

enum {
  /* The GPU reaches the first 64 MiB, less what the kernel keeps on top. */
  GPU_MAX_ADDRESS = 0x03FFAFFF,
  GPU_ADDRESS_MASK = 0x03FFFFFF,
  GPU_PITCH_ALIGN = 64,
  /* 240x136 RGBA, the largest picture asked for, with room for row padding. */
  GPU_ART_BYTES = 160 * 1024,
  GPU_FALLBACK_BYTES = 64 * 64 * 4,
  GPU_SHEET_BYTES = MPX_DC_SHEET_W * MPX_DC_SHEET_H * 4,
  GPU_CJK_BYTES = MPX_DC_CJK_DIM * MPX_DC_CJK_DIM * 4,
  GPU_VIDEO_PITCH = (MPX_DC_VIDEO_MAX_W * 2 + 63) & ~63,
  GPU_VIDEO_BYTES = GPU_VIDEO_PITCH * MPX_DC_VIDEO_MAX_H,
  GPU_BATCH_VERTICES = 256, /* of one NV097_DRAW_ARRAYS word */
  GPU_BATCH_WORDS = 64,     /* pb_begin() allows 128 words a block */
  GPU_LINEAR_2D = 0x0001002A, /* one level, 2D, border from color, DMA A */
  GPU_CONTROL0 = 0x00110001,  /* what pbkit sets: Z and texture perspective */
  GPU_FILTER_NEAREST = 0x01012000,
  GPU_FILTER_LINEAR = 0x02022000,
  GPU_CLAMP_TO_EDGE = 0x00030303
};

typedef struct GpuVertex {
  float x, y;
  uint32_t argb;
  float u, v; /* texels: linear textures are not normalized */
} GpuVertex;
_Static_assert(sizeof(GpuVertex) == 20, "vertex stride");

enum { GPU_VERTEX_BYTES = MPX_DC_MAX_QUADS * 4 * (int)sizeof(GpuVertex) };

typedef struct GpuTexture {
  uint8_t *pixels;
  uint32_t capacity;
  uint16_t width, height, pitch;
} GpuTexture;

static struct {
  uint8_t *memory;
  GpuVertex *vertices;
  GpuTexture textures[MPX_DC_TEX_COUNT];
  uint32_t video_serial;
} g_gpu;

static uint32_t gpu_address(const void *p) {
  return (uint32_t)(uintptr_t)p & GPU_ADDRESS_MASK;
}

static void gpu_wait_idle(void) {
  while (pb_busy()) {
  }
}

static void gpu_load_shaders(void) {
  static const uint32_t program[] = {
#include "quad.vs.inl"
  };
  uint32_t *p = pb_begin();
  p = pb_push1(p, NV097_SET_TRANSFORM_PROGRAM_START, 0);
  p = pb_push1(p, NV097_SET_TRANSFORM_EXECUTION_MODE,
               NV097_SET_TRANSFORM_EXECUTION_MODE_MODE_PROGRAM |
                   NV097_SET_TRANSFORM_EXECUTION_MODE_RANGE_MODE_PRIV << 2);
  p = pb_push1(p, NV097_SET_TRANSFORM_PROGRAM_CXT_WRITE_EN, 0);
  p = pb_push1(p, NV097_SET_TRANSFORM_PROGRAM_LOAD, 0);
  pb_end(p);
  for (size_t i = 0u; i < sizeof(program) / 16u; ++i) {
    p = pb_begin();
    pb_push(p++, NV097_SET_TRANSFORM_PROGRAM, 4);
    memcpy(p, &program[i * 4u], 16u);
    pb_end(p + 4);
  }
  p = pb_begin();
#include "quad.ps.inl"
  pb_end(p);
}

static void gpu_attribute(uint32_t index, uint32_t type, uint32_t size,
                          uint32_t offset) {
  uint32_t *p = pb_begin();
  p = pb_push1(p, NV097_SET_VERTEX_DATA_ARRAY_FORMAT + index * 4u,
               type | size << 4 |
                   (size != 0u ? (uint32_t)sizeof(GpuVertex) << 8 : 0u));
  p = pb_push1(p, NV097_SET_VERTEX_DATA_ARRAY_OFFSET + index * 4u,
               gpu_address(g_gpu.vertices) + offset);
  pb_end(p);
}

static void gpu_set_state(void) {
  uint32_t *p = pb_begin();
  p = pb_push1(p, NV097_SET_BLEND_ENABLE, 1);
  p = pb_push1(p, NV097_SET_BLEND_FUNC_SFACTOR,
               NV097_SET_BLEND_FUNC_SFACTOR_V_SRC_ALPHA);
  p = pb_push1(p, NV097_SET_BLEND_FUNC_DFACTOR,
               NV097_SET_BLEND_FUNC_DFACTOR_V_ONE_MINUS_SRC_ALPHA);
  p = pb_push1(p, NV097_SET_BLEND_EQUATION,
               NV097_SET_BLEND_EQUATION_V_FUNC_ADD);
  p = pb_push1(p, NV097_SET_CULL_FACE_ENABLE, 0);
  p = pb_push1(p, NV097_SET_DEPTH_TEST_ENABLE, 0);
  p = pb_push1(p, NV097_SET_DEPTH_MASK, 0);
  p = pb_push1(p, NV097_SET_ALPHA_TEST_ENABLE, 0);
  p = pb_push1(p, NV097_SET_STENCIL_TEST_ENABLE, 0);
  p = pb_push1(p, NV097_SET_LIGHTING_ENABLE, 0);
  p = pb_push1(p, NV097_SET_SPECULAR_ENABLE, 0);
  p = pb_push1(p, NV097_SET_FOG_ENABLE, 0);
  p = pb_push1(p, NV097_SET_SHADE_MODEL, NV097_SET_SHADE_MODEL_SMOOTH);
  pb_end(p);
  for (uint32_t i = 0u; i < 16u; ++i) {
    gpu_attribute(i, NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_F, 0u, 0u);
  }
  gpu_attribute(0u, NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_F, 2u,
                offsetof(GpuVertex, x));
  gpu_attribute(3u, NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_UB_D3D, 4u,
                offsetof(GpuVertex, argb));
  gpu_attribute(9u, NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_F, 2u,
                offsetof(GpuVertex, u));
}

static void gpu_bind(uint8_t slot, bool wide) {
  const GpuTexture *t = &g_gpu.textures[slot];
  const bool video = slot == MPX_DC_TEX_VIDEO;
  const uint32_t color =
      video ? NV097_SET_TEXTURE_FORMAT_COLOR_LC_IMAGE_CR8YB8CB8YA8
            : NV097_SET_TEXTURE_FORMAT_COLOR_LU_IMAGE_A8R8G8B8;
  uint32_t *p = pb_begin();
  /* YUV conversion is a switch of its own and applies to every texture. */
  p = pb_push1(p, NV097_SET_CONTROL0,
               GPU_CONTROL0 |
                   (video ? NV097_SET_CONTROL0_COLOR_SPACE_CONVERT_CRYCB_TO_RGB
                          : 0));
  p = pb_push2(p, NV097_SET_TEXTURE_OFFSET, gpu_address(t->pixels),
               GPU_LINEAR_2D | color << 8);
  p = pb_push1(p, NV097_SET_TEXTURE_CONTROL1, (uint32_t)t->pitch << 16);
  p = pb_push1(p, NV097_SET_TEXTURE_IMAGE_RECT,
               (uint32_t)t->width << 16 | t->height);
  p = pb_push1(p, NV097_SET_TEXTURE_ADDRESS, GPU_CLAMP_TO_EDGE);
  p = pb_push1(p, NV097_SET_TEXTURE_CONTROL0,
               NV097_SET_TEXTURE_CONTROL0_ENABLE |
                   NV097_SET_TEXTURE_CONTROL0_MAX_LOD_CLAMP);
  /* Letters map 1:1 to pixels, unless the page is made narrower for a wide TV;
   * pictures are scaled. */
  p = pb_push1(p, NV097_SET_TEXTURE_FILTER,
               !wide && (slot == MPX_DC_TEX_SHEET || slot == MPX_DC_TEX_CJK)
                   ? GPU_FILTER_NEAREST
                   : GPU_FILTER_LINEAR);
  pb_end(p);
}

static void gpu_draw(uint32_t first, uint32_t count) {
  while (count > 0u) {
    uint32_t *p = pb_begin();
    p = pb_push1(p, NV097_SET_BEGIN_END, NV097_SET_BEGIN_END_OP_QUADS);
    for (int i = 0; i < GPU_BATCH_WORDS / 2 && count > 0u; ++i) {
      uint32_t n = count < GPU_BATCH_VERTICES ? count : GPU_BATCH_VERTICES;
      p = pb_push1(p, NV097_DRAW_ARRAYS, (n - 1u) << 24 | first);
      first += n;
      count -= n;
    }
    p = pb_push1(p, NV097_SET_BEGIN_END, NV097_SET_BEGIN_END_OP_END);
    pb_end(p);
  }
}

static uint8_t *gpu_take(uint8_t **cursor, uint32_t bytes) {
  uint8_t *at = *cursor;
  *cursor += bytes;
  return at;
}

MpxStatus mpx_xbox_gpu_start(
    const uint8_t sheet[MPX_DC_SHEET_W * MPX_DC_SHEET_H]) {
  memset(&g_gpu, 0, sizeof(g_gpu));
  const uint32_t bytes =
      (uint32_t)GPU_VERTEX_BYTES + GPU_SHEET_BYTES + GPU_CJK_BYTES +
      GPU_VIDEO_BYTES +
      (uint32_t)MPX_DC_ART_SLOTS * GPU_ART_BYTES +
      (uint32_t)MPX_DC_FALLBACK_SLOTS * GPU_FALLBACK_BYTES;
  if (pb_init() != 0) {
    return MPX_ERR_UNSUPPORTED;
  }
  g_gpu.memory = MmAllocateContiguousMemoryEx(
      bytes, 0, GPU_MAX_ADDRESS, 0, PAGE_READWRITE | PAGE_WRITECOMBINE);
  if (g_gpu.memory == NULL) {
    pb_kill();
    return MPX_ERR_CAPACITY;
  }
  uint8_t *cursor = g_gpu.memory;
  GpuTexture *t = g_gpu.textures;
  t[MPX_DC_TEX_SHEET] = (GpuTexture){gpu_take(&cursor, GPU_SHEET_BYTES),
                                     GPU_SHEET_BYTES, MPX_DC_SHEET_W,
                                     MPX_DC_SHEET_H, MPX_DC_SHEET_W * 4};
  t[MPX_DC_TEX_CJK] = (GpuTexture){gpu_take(&cursor, GPU_CJK_BYTES),
                                   GPU_CJK_BYTES, MPX_DC_CJK_DIM,
                                   MPX_DC_CJK_DIM, MPX_DC_CJK_DIM * 4};
  for (int i = 0; i < MPX_DC_FALLBACK_SLOTS; ++i) {
    t[MPX_DC_TEX_FALLBACK + i] =
        (GpuTexture){.pixels = gpu_take(&cursor, GPU_FALLBACK_BYTES),
                     .capacity = GPU_FALLBACK_BYTES};
  }
  for (int i = 0; i < MPX_DC_ART_SLOTS; ++i) {
    t[MPX_DC_TEX_ART + i] =
        (GpuTexture){.pixels = gpu_take(&cursor, GPU_ART_BYTES),
                     .capacity = GPU_ART_BYTES};
  }
  t[MPX_DC_TEX_VIDEO] = (GpuTexture){.pixels = gpu_take(&cursor, GPU_VIDEO_BYTES),
                                     .capacity = GPU_VIDEO_BYTES,
                                     .pitch = GPU_VIDEO_PITCH};
  g_gpu.vertices = (GpuVertex *)(void *)gpu_take(&cursor, GPU_VERTEX_BYTES);
  uint32_t *out = (uint32_t *)(void *)t[MPX_DC_TEX_SHEET].pixels;
  for (size_t i = 0u; i < (size_t)MPX_DC_SHEET_W * MPX_DC_SHEET_H; ++i) {
    out[i] = (uint32_t)sheet[i] << 24 | UINT32_C(0x00FFFFFF);
  }
  gpu_load_shaders();
  pb_show_front_screen();
  return MPX_OK;
}

void mpx_xbox_gpu_stop(void) {
  if (g_gpu.memory == NULL) {
    return;
  }
  gpu_wait_idle();
  pb_show_debug_screen();
  pb_kill();
  MmFreeContiguousMemory(g_gpu.memory);
  memset(&g_gpu, 0, sizeof(g_gpu));
}

MpxStatus mpx_xbox_gpu_store(uint8_t slot, uint16_t w, uint16_t h,
                             const uint8_t *rgba) {
  if (slot == MPX_DC_TEX_SHEET || slot >= MPX_DC_TEX_VIDEO) {
    return MPX_ERR_INVALID_ARG;
  }
  GpuTexture *t = &g_gpu.textures[slot];
  const uint32_t pitch =
      ((uint32_t)w * 4u + GPU_PITCH_ALIGN - 1u) & ~(GPU_PITCH_ALIGN - 1u);
  if (pitch > UINT16_MAX || pitch * h > t->capacity) {
    return MPX_ERR_CAPACITY;
  }
  gpu_wait_idle();
  for (uint32_t y = 0u; y < h; ++y) {
    uint32_t *out = (uint32_t *)(void *)(t->pixels + y * pitch);
    for (uint32_t x = 0u; x < w; ++x, rgba += 4) {
      out[x] = UINT32_C(0xFF000000) | (uint32_t)rgba[0] << 16 |
               (uint32_t)rgba[1] << 8 | rgba[2];
    }
  }
  t->width = w;
  t->height = h;
  t->pitch = (uint16_t)pitch;
  return MPX_OK;
}

/* The even bits of a place in a twiddled texture are its row. */
static uint32_t gpu_untwiddle(uint32_t at) {
  uint32_t out = 0u;
  for (unsigned i = 0u; i < 5u; ++i) {
    out |= (at >> (2u * i) & 1u) << i;
  }
  return out;
}

/* Frames on their way to the screen never use a cell that is being given to
 * another letter, so this needs no wait. */
void mpx_xbox_gpu_store_cell(void *ctx, uint32_t cell, const uint8_t *texels) {
  (void)ctx;
  uint32_t *out =
      (uint32_t *)(void *)g_gpu.textures[MPX_DC_TEX_CJK].pixels +
      (gpu_untwiddle(cell) * MPX_DC_CJK_DIM + gpu_untwiddle(cell >> 1)) *
          MPX_CJK_CELL;
  for (uint32_t row = 0u; row < MPX_CJK_CELL; ++row, out += MPX_DC_CJK_DIM) {
    for (uint32_t col = 0u; col < MPX_CJK_CELL; ++col) {
      const uint32_t at = mpx_dc_twiddle(col, row);
      const uint32_t alpha = (texels[at >> 1] >> ((at & 1u) * 4u) & 15u) * 17u;
      out[col] = alpha << 24 | UINT32_C(0x00FFFFFF);
    }
  }
}

static inline uint32_t gpu_yuy2(uint8_t y0, uint8_t u, uint8_t y1, uint8_t v) {
  return y0 | (uint32_t)u << 8 | (uint32_t)y1 << 16 | (uint32_t)v << 24;
}

/* Interleaves 4:2:0 planes as Y0 U Y1 V, which the NV2A samples itself. */
static void gpu_copy_video(const MpxDcVideoFrame *f) {
  GpuTexture *t = &g_gpu.textures[MPX_DC_TEX_VIDEO];
  const uint32_t pairs = f->width / 2u;
  for (uint32_t line = 0u; line < f->height; ++line) {
    const uint8_t *y = f->planes[0] + (ptrdiff_t)line * f->strides[0];
    const uint8_t *u = f->planes[1] + (ptrdiff_t)(line / 2u) * f->strides[1];
    const uint8_t *v = f->planes[2] + (ptrdiff_t)(line / 2u) * f->strides[2];
    uint32_t *out = (uint32_t *)(void *)(t->pixels + line * t->pitch);
    if (!f->bt709) {
      for (uint32_t i = 0u; i < pairs; ++i) {
        out[i] = gpu_yuy2(y[i * 2u], u[i], y[i * 2u + 1u], v[i]);
      }
      continue;
    }
    for (uint32_t i = 0u; i < pairs; ++i) {
      const MpxBt601Block b = mpx_bt601_from_bt709(u[i], v[i]);
      out[i] = gpu_yuy2(mpx_bt601_clamp(y[i * 2u] + b.y_add), b.u,
                        mpx_bt601_clamp(y[i * 2u + 1u] + b.y_add), b.v);
    }
  }
  t->width = (uint16_t)(pairs * 2u);
  t->height = f->height;
}

void mpx_xbox_gpu_present(const MpxDcQuadList *q,
                          const MpxDcVideoFrame *video) {
  /* The last frame still reads the vertices and textures. */
  gpu_wait_idle();
  if (video != NULL && video->serial != g_gpu.video_serial) {
    gpu_copy_video(video);
    g_gpu.video_serial = video->serial;
  }
  GpuVertex *v = g_gpu.vertices;
  /* The TV stretches the picture back to where the quads are. */
  const float pad = q->wide ? MPX_WIDE_PAD : 0;
  const float narrow = q->wide ? (float)MPX_DC_FB_WIDTH / MPX_WIDE_W : 1.0f;
  for (size_t i = 0u; i < q->quad_count; ++i) {
    const MpxDcQuad *quad = &q->quads[i];
    const float w = q->textures[quad->texture].tex_w;
    const float h = q->textures[quad->texture].tex_h;
    const float x0 = (quad->x0 + pad) * narrow, x1 = (quad->x1 + pad) * narrow;
    const float y0 = quad->y0, y1 = quad->y1;
    const float u0 = quad->u0 * w, u1 = quad->u1 * w;
    const float v0 = quad->v0 * h, v1 = quad->v1 * h;
    *v++ = (GpuVertex){x0, y0, quad->argb[0], u0, v0};
    *v++ = (GpuVertex){x1, y0, quad->argb[1], u1, v0};
    *v++ = (GpuVertex){x1, y1, quad->argb[3], u1, v1};
    *v++ = (GpuVertex){x0, y1, quad->argb[2], u0, v1};
  }
  __asm__ volatile("sfence");

  pb_reset();
  pb_target_back_buffer();
  const MpxColor canvas = mpx_multiplex_palette().bg_canvas;
  pb_fill(0, 0, MPX_DC_FB_WIDTH, MPX_DC_FB_HEIGHT,
          UINT32_C(0xFF000000) | canvas >> 8);
  gpu_set_state();
  for (size_t i = 0u; i < q->quad_count;) {
    size_t end = i + 1u;
    while (end < q->quad_count && q->quads[end].texture == q->quads[i].texture) {
      ++end;
    }
    gpu_bind(q->quads[i].texture, q->wide);
    gpu_draw((uint32_t)i * 4u, (uint32_t)(end - i) * 4u);
    i = end;
  }
  /* Waits only when two finished frames are already queued. */
  while (pb_finished()) {
  }
}
