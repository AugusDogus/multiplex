/* Host tests for the portable Dreamcast pieces: the VMU payload, the entropy
 * health checks and video plane layout. Run scripts/test-host.sh. */
#include "dreamcast_jitter.h"
#include "dreamcast_pvr.h"
#include "dreamcast_vmu.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static MpxDcVmuStorage store;
static MpxStorageHal hal;
static uint8_t payload[MPX_DC_VMU_BYTES + 1];

static MpxStatus put(const char *key, const char *value) {
  return hal.write_blob(hal.ctx, key, (const uint8_t *)value, strlen(value));
}

static void check_vmu(void) {
  assert(mpx_dc_vmu_storage_init(&store, &hal) == MPX_OK);
  assert(put("tok_1", "server-token") == MPX_OK);
  assert(put("acc_1", "account-token") == MPX_OK);
  assert(put(MPX_KV_LAST_SERVER_KEY, "https://a.plex.direct") == MPX_OK);

  size_t len = mpx_dc_vmu_encode(&store.ram, payload);
  static MpxKeyValueStorage loaded;
  assert(mpx_dc_vmu_decode(&loaded, payload, len) == MPX_OK);
  static uint8_t again[MPX_DC_VMU_BYTES];
  assert(mpx_dc_vmu_encode(&loaded, again) == len &&
         memcmp(again, payload, len) == 0);

  /* A damaged card yields nothing, never part of a credential. */
  for (size_t cut = 0; cut < len; ++cut)
    assert(mpx_dc_vmu_decode(&loaded, payload, cut) == MPX_ERR_PARSE &&
           loaded.slots[0].key[0] == '\0');
  assert(mpx_dc_vmu_decode(&loaded, payload, len + 1) == MPX_ERR_PARSE);
  payload[4] = 255;
  assert(mpx_dc_vmu_decode(&loaded, payload, len) == MPX_ERR_PARSE);
  payload[4] = 3;
  payload[7] = 0xff; /* value length far past the end */
  assert(mpx_dc_vmu_decode(&loaded, payload, len) == MPX_ERR_PARSE);

  /* The largest contents still fit the buffer. */
  memset(&loaded, 0, sizeof(loaded));
  for (size_t i = 0; i < MPX_KV_SLOTS; ++i) {
    memset(loaded.slots[i].key, 'a' + (int)i, MPX_KV_KEY_MAX - 1);
    loaded.slots[i].len = MPX_KV_VALUE_MAX;
  }
  assert(mpx_dc_vmu_encode(&loaded, payload) <= MPX_DC_VMU_BYTES);

  /* Signing out of the only server forgets its address too. */
  uint8_t out[64];
  size_t got;
  assert(put(MPX_KV_SETTINGS_KEY, "show never\n") == MPX_OK);
  assert(put(MPX_KV_MENU_KEY, "live 1\n1 m100 Movies\n") == MPX_OK);
  assert(put(MPX_KV_HOME_KEY, "home") == MPX_OK);
  assert(hal.delete_blob(hal.ctx, "acc_1") == MPX_OK);
  assert(hal.read_blob(hal.ctx, MPX_KV_LAST_SERVER_KEY, out, sizeof(out),
                       &got) == MPX_OK);
  assert(hal.delete_blob(hal.ctx, "tok_1") == MPX_OK);
  assert(hal.read_blob(hal.ctx, MPX_KV_LAST_SERVER_KEY, out, sizeof(out),
                       &got) == MPX_ERR_NOT_FOUND);
  assert(hal.read_blob(hal.ctx, MPX_KV_MENU_KEY, out, sizeof(out), &got) ==
         MPX_ERR_NOT_FOUND);
  assert(hal.read_blob(hal.ctx, MPX_KV_HOME_KEY, out, sizeof(out), &got) ==
         MPX_ERR_NOT_FOUND);
  /* What titles start with is not the account's. */
  assert(hal.read_blob(hal.ctx, MPX_KV_SETTINGS_KEY, out, sizeof(out), &got) ==
         MPX_OK);
  /* What is stored together waits for the last of it. */
  assert(hal.together(hal.ctx, true) == MPX_OK);
  assert(put(MPX_KV_HOME_KEY, "home") == MPX_OK && store.changed);
  assert(put(MPX_KV_HOME_NEXT_KEY, "next") == MPX_OK && store.changed);
  assert(hal.together(hal.ctx, false) == MPX_OK && !store.changed);
  /* With nothing of the viewer's own left, neither is the file. */
  assert(put("tok_1", "server-token") == MPX_OK);
  assert(put(MPX_KV_MENU_KEY, "live 0\n") == MPX_OK);
  assert(hal.delete_blob(hal.ctx, MPX_KV_SETTINGS_KEY) == MPX_OK);
  assert(hal.delete_blob(hal.ctx, "tok_1") == MPX_OK);
  (void)mpx_dc_vmu_encode(&store.ram, payload);
  assert(payload[4] == 0);
}

static uint32_t accepted(uint32_t (*sample)(uint32_t)) {
  MpxDcJitter j = {0};
  uint32_t n = 0;
  while (n < MPX_DC_JITTER_SAMPLES && mpx_dc_jitter_add(&j, sample(n)))
    ++n;
  return n;
}
static uint32_t stuck(uint32_t i) { return (void)i, 7; }
static uint32_t mostly_stuck(uint32_t i) { return i % 100 == 99 ? i : 7; }
static uint32_t varied(uint32_t i) { return i * 2654435761u >> 28; }

static void check_jitter(void) {
  assert(accepted(stuck) == MPX_DC_JITTER_REPEATS - 1);
  assert(accepted(mostly_stuck) < MPX_DC_JITTER_WINDOW);
  assert(accepted(varied) == MPX_DC_JITTER_SAMPLES);
}

/* Bounds of the picture quads for one source aspect ratio. */
static void picture(uint16_t w, uint16_t h, uint16_t aspect_w,
                    uint16_t aspect_h, int bounds[4]) {
  static MpxDcQuadList q;
  static uint8_t sheet[MPX_DC_SHEET_W * MPX_DC_SHEET_H];
  static MpxDrawList list;
  assert(mpx_dc_quads_init(&q, sheet) == MPX_OK);
  for (uint8_t i = MPX_DC_TEX_FALLBACK; i < MPX_DC_TEX_VIDEO; ++i)
    q.textures[i] = (MpxDcTexture){true, 0, 64, 64, 64, 64};
  q.textures[MPX_DC_TEX_VIDEO] = (MpxDcTexture){
      true, 0, w, h, MPX_DC_VIDEO_TEX_W, MPX_DC_VIDEO_TEX_H};
  q.video_aspect_w = aspect_w;
  q.video_aspect_h = aspect_h;
  memset(&list, 0, sizeof(list));
  list.layout.viewport =
      (MpxRect){0, 0, MPX_DC_FB_WIDTH, MPX_DC_FB_HEIGHT};
  assert(mpx_draw_video_plane_full_bleed(&list, 0, 16, 9, 0xff, 0) == MPX_OK);
  assert(mpx_dc_quads_append(&q, &list) == MPX_OK);
  bounds[0] = bounds[1] = 9999;
  bounds[2] = bounds[3] = 0;
  for (size_t i = 0; i < q.quad_count; ++i) {
    const MpxDcQuad *d = &q.quads[i];
    if (d->texture != MPX_DC_TEX_VIDEO)
      continue;
    assert(d->u1 <= (float)w / MPX_DC_VIDEO_TEX_W + 1e-5f &&
           d->v1 <= (float)h / MPX_DC_VIDEO_TEX_H + 1e-5f);
    bounds[0] = d->x0 < bounds[0] ? d->x0 : bounds[0];
    bounds[1] = d->y0 < bounds[1] ? d->y0 : bounds[1];
    bounds[2] = d->x1 > bounds[2] ? d->x1 : bounds[2];
    bounds[3] = d->y1 > bounds[3] ? d->y1 : bounds[3];
  }
}

/* What the quads of one command cover beside and on the page. */
static void covered(const MpxDrawList *list, int bounds[2]) {
  static MpxDcQuadList q;
  static uint8_t sheet[MPX_DC_SHEET_W * MPX_DC_SHEET_H];
  assert(mpx_dc_quads_init(&q, sheet) == MPX_OK);
  q.wide = true;
  assert(mpx_dc_quads_append(&q, list) == MPX_OK && q.quad_count > 0);
  bounds[0] = 9999;
  bounds[1] = -9999;
  for (size_t i = 0; i < q.quad_count; ++i) {
    bounds[0] = q.quads[i].x0 < bounds[0] ? q.quads[i].x0 : bounds[0];
    bounds[1] = q.quads[i].x1 > bounds[1] ? q.quads[i].x1 : bounds[1];
  }
}

static void check_wide(void) {
  static MpxDrawList list;
  int b[2];
  const MpxColor c = 0x123456ffu;
  memset(&list, 0, sizeof(list));
  list.layout = mpx_layout_wide();
  /* As much is safe on the right as on the left. */
  assert(list.layout.viewport.w - list.layout.safe_rect.w ==
         2 * list.layout.safe_rect.x);
  /* A shade over the whole page reaches both edges of the TV. */
  assert(mpx_draw_gradient_quad(&list, list.layout.viewport, c, c, c, c, 0,
                                MPX_CORNER_ALL, MPX_DRAW_FLAG_FULL_BLEED,
                                0) == MPX_OK);
  covered(&list, b);
  assert(b[0] == 0 && b[1] == MPX_WIDE_W);
  /* A button goes as far as is safe, beyond where a 4:3 page ends. */
  list.cmd_count = 0;
  assert(mpx_draw_round_rect(&list, (MpxRect){700, 40, 200, 100}, c, c, 0, 8, 4,
                             0) == MPX_OK);
  covered(&list, b);
  assert(b[0] == 700 &&
         b[1] == list.layout.safe_rect.x + list.layout.safe_rect.w);
}

static void check_aspect(void) {
  int b[4];
  picture(320, 180, 16, 9, b); /* letterboxed */
  assert(b[0] == 0 && b[1] == 60 && b[2] == 640 && b[3] == 420);
  picture(320, 240, 4, 3, b); /* fills the screen */
  assert(b[0] == 0 && b[1] == 0 && b[2] == 640 && b[3] == 480);
  picture(180, 240, 3, 4, b); /* pillarboxed portrait */
  assert(b[0] == 140 && b[1] == 0 && b[2] == 500 && b[3] == 480);
  picture(320, 240, 16, 9, b); /* anamorphic pixels */
  assert(b[0] == 0 && b[1] == 60 && b[2] == 640 && b[3] == 420);
}

int main(void) {
  check_vmu();
  check_jitter();
  check_aspect();
  check_wide();
  puts("dreamcast platform: PASS");
}
