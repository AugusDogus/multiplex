#ifndef MPX_GALLERY_H
#define MPX_GALLERY_H

/*
 * Draws host-sim's reference scenes with the console's own renderer, one per
 * press of Accept, to compare with host-sim/out/tier4-*.png. Built instead of
 * the app with GALLERY=1. Include after console_app.h.
 */
#include "../host-sim/scenes.h"

static inline void mpx_gallery(MpxPlatformHal *hal, const MpxAppConfig *cfg) {
  static MpxApp app;
  static MpxDrawList list;
  enum { READY = 40 }; /* Rare letters arrive a few a frame. */
  /* The bright, plain backdrop of cinema.h. */
  enum { LIGHT_ID = 1199, LIGHT_W = 64, LIGHT_H = 36 };
  static uint8_t light[LIGHT_W * LIGHT_H * 4];
  for (size_t i = 0u; i < sizeof(light); i += 4u) {
    light[i] = 0xF2u;
    light[i + 1u] = 0xF0u;
    light[i + 2u] = 0xEAu;
    light[i + 3u] = 0xFFu;
  }
  (void)hal->gfx.upload_texture(hal->gfx.ctx, LIGHT_ID, LIGHT_W, LIGHT_H, light,
                                sizeof(light));
  for (size_t i = 0u; i < scene_count; ++i) {
    if (mpx_app_init(&app, cfg, 1000u) != MPX_OK ||
        mpx_app_seed_demo(&app) != MPX_OK)
      return;
    scenes[i].open(&app);
    for (unsigned frame = 0u, next = 0u; next == 0u; ++frame) {
      MpxRect viewport;
      MpxInputState input = {0};
      if (hal->gfx.begin_frame(hal->gfx.ctx, &viewport) == MPX_OK) {
        if (mpx_app_render(&app, &list, 16667u) == MPX_OK)
          (void)hal->gfx.submit_drawlist(hal->gfx.ctx, &list);
        (void)hal->gfx.end_frame(hal->gfx.ctx);
      }
      if (frame == READY)
        printf("MPX_SCENE %s\n", scenes[i].name);
      if (hal->input.poll(hal->input.ctx, &input) == MPX_OK && frame > READY)
        next = input.buttons_pressed & MPX_BTN_ACCEPT;
    }
  }
  printf("MPX_SCENE end\n");
  for (;;) {
    MpxRect viewport;
    (void)hal->gfx.begin_frame(hal->gfx.ctx, &viewport);
    (void)hal->gfx.end_frame(hal->gfx.ctx);
  }
}

#endif
