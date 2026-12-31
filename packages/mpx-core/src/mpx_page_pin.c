#include "mpx_ui.h"

/* Sign-in: the code is already there when the page appears, and the runner
 * notices approval by itself. New Code is the only thing to press. */

void mpx_page_pin_tick(MpxApp *app, uint32_t pressed) {
  /* The runner asks plex.tv; offline there is nobody to ask. */
  if ((pressed & MPX_BTN_ACCEPT) != 0u)
    app->new_code = true;
}

void mpx_page_pin_render(MpxUi *ui) {
  static const char again[] = "Get a New Code";
  static const MpxHint hints[] = {{MPX_HINT_CONFIRM, again}};
  MpxApp *app = ui->app;
  mpx_ui_ambient(ui, false);
  const int16_t x = ui->safe.x, w = ui->safe.w;
  const int16_t title = mpx_ui_line(ui->font.display);
  const int16_t code_h = mpx_ui_px(ui, ui->sd ? 180 : 160);
  const int16_t gap = mpx_ui_px(ui, ui->sd ? 40 : 36);
  const int16_t place = mpx_ui_line(ui->font.title), line = mpx_ui_line(ui->font.body);
  const int16_t total =
      (int16_t)(2 * title + place + code_h + ui->action + 4 * gap);
  int16_t y = (int16_t)(((ui->vp.h - total) / 2) & ~1);
  mpx_ui_text(ui, (MpxRect){x, y, w, title}, "\u2318", MPX_COLOR_TEXT_PRIMARY_RGBA8,
              ui->font.display, MPX_ALIGN_CENTER);
  y = (int16_t)((y + title + gap) & ~1);
  mpx_ui_text(ui, (MpxRect){x, y, w, title}, "Welcome to Multiplex",
              MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.display, MPX_ALIGN_CENTER);
  y = (int16_t)((y + title + gap / 2) & ~1);
  mpx_ui_text(ui, (MpxRect){x, y, w, place}, "Go to plex.tv/link and enter",
              MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.title, MPX_ALIGN_CENTER);
  y = (int16_t)((y + place + gap) & ~1);

  /* One box per character, so the code reads across a room. */
  const int16_t box = (int16_t)((code_h * 4 / 5) & ~1);
  const int16_t space = (int16_t)(gap / 2);
  int16_t bx = (int16_t)(x + (w - 4 * box - 3 * space) / 2);
  for (size_t i = 0u; i < 4u; ++i) {
    MpxRect r = {bx, y, box, code_h};
    mpx_ui_fill(ui, r, mpx_ui_surface(ui, MPX_COLOR_SURFACE2_RGBA8, 0xE0u),
                ui->radius);
    char letter[2] = {app->pin_code[0] != '\0' ? app->pin_code[i] : '\0', '\0'};
    if (letter[0] != '\0')
      mpx_ui_text(ui, r, letter, MPX_COLOR_TEXT_PRIMARY_RGBA8,
                  ui->font.display, MPX_ALIGN_CENTER);
    bx = (int16_t)(bx + box + space);
  }
  y = (int16_t)((y + code_h + gap) & ~1);

  const int16_t bw = mpx_ui_button_w(ui, ui->action, false, again);
  const MpxRect button = {(int16_t)(x + (w - bw) / 2), y, bw, ui->action};
  mpx_ui_touch(ui, (MpxTouchTarget){.rect = button,
                                    .press = MPX_BTN_ACCEPT,
                                    .row = -1,
                                    .col = -1});
  (void)mpx_ui_button(ui, button.x, y, ui->action, NULL, again, true, false);
  /* Halfway to the hints. A message about the sign-in takes the place. */
  const int16_t end = (int16_t)(y + ui->action);
  if (app->now_ms >= app->message_ms)
    mpx_ui_text(ui, (MpxRect){x, (int16_t)(((end + ui->hint_y - line) / 2) & ~1), w,
                              line},
                MPX_NOT_AFFILIATED, MPX_COLOR_TEXT_SECONDARY_RGBA8,
                ui->font.caption, MPX_ALIGN_CENTER);
  mpx_ui_hints(ui, hints, 1u);
}
