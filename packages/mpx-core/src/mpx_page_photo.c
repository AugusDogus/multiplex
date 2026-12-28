#include "mpx_ui.h"

#include <stdio.h>
#include <string.h>

/* One photo, as large as the screen. It is the focus of the grid it was opened
 * from, so that is where Back returns to. */

enum { CAPTION_MS = 3000 };

static const MpxCatalogItem *photo_at(const MpxApp *app, uint32_t index) {
  return mpx_list_at(&app->grid.list, app->grid.items, index);
}

static void show(MpxApp *app, uint32_t index) {
  mpx_page_grid_focus(app, index);
  app->photo.caption_ms = app->now_ms + CAPTION_MS;
}

void mpx_photo_open(MpxApp *app) {
  mpx_nav_push(app);
  mpx_nav_go(app, MPX_SCREEN_PHOTO);
  show(app, app->grid.list.focus);
}

/* The next photo that way. Albums and videos can lie between them, and one that
 * has not loaded yet is taken for a photo. */
static bool step(MpxApp *app, int way) {
  const uint32_t total = app->grid.list.total;
  for (uint32_t i = app->grid.list.focus; way > 0 ? i + 1u < total : i > 0u;) {
    i = way > 0 ? i + 1u : i - 1u;
    const MpxCatalogItem *item = photo_at(app, i);
    if (item == NULL || item->type == MPX_ITEM_PHOTO) {
      show(app, i);
      return true;
    }
  }
  return false;
}

void mpx_page_photo_tick(MpxApp *app, uint32_t pressed) {
  const uint32_t before = MPX_BTN_LEFT | MPX_BTN_L1;
  const uint32_t after = MPX_BTN_RIGHT | MPX_BTN_R1;
  const MpxCatalogItem *here = photo_at(app, app->grid.list.focus);
  if ((pressed & MPX_BTN_BACK) != 0u) {
    if (app->stack_depth > 0u)
      app->stack[app->stack_depth - 1u].col = app->grid.list.focus;
    (void)mpx_nav_back(app);
  } else if ((pressed & (before | after)) != 0u) {
    app->photo.way = (pressed & after) != 0u ? 1 : -1;
    if (!step(app, app->photo.way))
      app->photo.caption_ms = app->now_ms + CAPTION_MS;
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    app->photo.caption_ms =
        app->now_ms < app->photo.caption_ms ? 0u : app->now_ms + CAPTION_MS;
  } else if (here != NULL && here->type != MPX_ITEM_PHOTO) {
    /* It loaded, and is no photo. */
    if (!step(app, app->photo.way) && !step(app, -app->photo.way))
      (void)mpx_nav_back(app);
  }
}

/* Which one it is, among the photos only. 0 while that is not known. */
static uint32_t number_of(const MpxApp *app, uint32_t *of) {
  uint32_t at = 0u;
  *of = 0u;
  for (uint32_t i = 0u; i < app->grid.list.total; ++i) {
    const MpxCatalogItem *item = photo_at(app, i);
    if (item == NULL) {
      /* A long album holds nothing else. */
      const MpxCatalogItem *here = photo_at(app, app->grid.list.focus);
      *of = here != NULL && here->parent_key[0] != '\0' ? app->grid.list.total : 0u;
      return *of > 0u ? app->grid.list.focus + 1u : 0u;
    }
    *of += item->type == MPX_ITEM_PHOTO;
    at = i == app->grid.list.focus ? *of : at;
  }
  return at;
}

/* The pieces it came in, side by side. */
static void draw(MpxUi *ui) {
  const MpxPhoto *p = &ui->app->photo;
  int32_t w = ui->vp.w, h = (int32_t)p->h * w / p->w;
  if (h > ui->vp.h) {
    h = ui->vp.h;
    w = (int32_t)p->w * h / p->h;
  }
  const int32_t x = (ui->vp.w - w) / 2, y = (ui->vp.h - h) / 2;
  uint32_t id = MPX_APP_PHOTO_FIRST_ID;
  for (int32_t top = 0; top < p->h; top += p->tile_h)
    for (int32_t left = 0; left < p->w; left += p->tile_w, ++id) {
      const int32_t right = left + p->tile_w < p->w ? left + p->tile_w : p->w;
      const int32_t low = top + p->tile_h < p->h ? top + p->tile_h : p->h;
      /* Each edge once, so that no line shows between two. */
      const int32_t x0 = x + left * w / p->w, x1 = x + right * w / p->w;
      const int32_t y0 = (y + top * h / p->h) & ~1, y1 = (y + low * h / p->h) & ~1;
      if (ui->status == MPX_OK)
        ui->status = mpx_draw_texture_quad_full_bleed(
            ui->list,
            (MpxRect){(int16_t)x0, (int16_t)y0, (int16_t)(x1 - x0),
                      (int16_t)(y1 - y0)},
            id, MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->layer);
    }
}

void mpx_page_photo_render(MpxUi *ui) {
  static const MpxHint hints[] = {{MPX_HINT_SHOULDERS, "Photo"},
                                  {MPX_HINT_BACK, "Back"}};
  MpxApp *app = ui->app;
  MpxPhoto *p = &app->photo;
  const MpxCatalogItem *item = photo_at(app, app->grid.list.focus);
  const char *path = item == NULL || item->type != MPX_ITEM_PHOTO ? ""
                     : item->poster[0] != '\0'                    ? item->poster
                                                                  : item->thumb;
  if (strcmp(path, p->path) != 0) {
    mpx_copy_text(p->path, sizeof(p->path), path);
    p->load = MPX_LOAD_WANTED;
    p->asked_frame = app->perf.frame_index;
  }
  if (p->load == MPX_LOAD_READY && path[0] != '\0') {
    draw(ui);
  } else if (p->load == MPX_LOAD_FAILED) {
    mpx_ui_empty(ui, "This photo could not be shown",
                 "It is still on your server. Try the next one, or come back to "
                 "it later.");
  } else {
    const int16_t size = mpx_ui_px(ui, 72);
    mpx_ui_spinner(ui,
                   (MpxRect){(int16_t)((ui->vp.w - size) / 2),
                             (int16_t)(((ui->vp.h - size) / 2) & ~1), size, size},
                   MPX_COLOR_TEXT_PRIMARY_RGBA8);
  }
  const int16_t half = (int16_t)(ui->vp.w / 2);
  mpx_ui_touch(ui, (MpxTouchTarget){.rect = {0, 0, half, ui->vp.h},
                                    .kind = MPX_TOUCH_PRESS,
                                    .press = MPX_BTN_LEFT,
                                    .row = -1,
                                    .col = -1});
  mpx_ui_touch(ui, (MpxTouchTarget){.rect = {half, 0, half, ui->vp.h},
                                    .kind = MPX_TOUCH_PRESS,
                                    .press = MPX_BTN_RIGHT,
                                    .row = -1,
                                    .col = -1});
  if (item == NULL || app->now_ms >= p->caption_ms)
    return;
  char count[32] = "";
  uint32_t of, at = number_of(app, &of);
  if (at > 0u)
    snprintf(count, sizeof(count), "%u of %u", (unsigned)at, (unsigned)of);
  const int16_t line = mpx_ui_line(ui->font.title);
  const int16_t y = (int16_t)((ui->hint_y - line - mpx_ui_px(ui, 16)) & ~1);
  const int16_t top = (int16_t)((y - 2 * line) & ~1);
  mpx_ui_fade(ui, (MpxRect){0, top, ui->vp.w, (int16_t)(ui->vp.h - top)},
              mpx_ui_alpha(MPX_COLOR_CANVAS_RGBA8, 0u),
              mpx_ui_alpha(MPX_COLOR_CANVAS_RGBA8, 0u), MPX_COLOR_CANVAS_RGBA8,
              MPX_COLOR_CANVAS_RGBA8);
  const int16_t end = mpx_ui_width(ui, count, ui->font.body);
  const int16_t x = ui->x, w = ui->w;
  mpx_ui_text(ui, (MpxRect){x, y, (int16_t)(w - end - ui->gap), line},
              item->title, MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.title,
              MPX_ALIGN_LEFT);
  mpx_ui_text(ui, (MpxRect){x, y, w, line}, count, MPX_COLOR_TEXT_SECONDARY_RGBA8,
              ui->font.body, MPX_ALIGN_RIGHT);
  mpx_ui_hints(ui, hints, 2u);
}
