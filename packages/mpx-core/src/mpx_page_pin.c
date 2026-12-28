#include "mpx_ui.h"

/* Sign-in: the code is already there when the page appears, and the runner
 * notices approval by itself. New Code is the only thing to press. */

void mpx_page_pin_tick(MpxApp *app, uint32_t pressed) {
  /* The runner asks plex.tv; offline there is nobody to ask. */
  if ((pressed & MPX_BTN_ACCEPT) != 0u)
    app->new_code = true;
}

void mpx_page_pin_render(MpxUi *ui) {
  static const MpxHint hints[] = {{MPX_HINT_CONFIRM, "New Code"}};
  MpxApp *app = ui->app;
  mpx_ui_ambient(ui, false);
  const int16_t x = ui->x, w = (int16_t)(ui->w - (ui->x - ui->safe.x));
  const int16_t title = mpx_ui_line(ui->font.display);
  const int16_t line = mpx_ui_line(ui->font.body);
  const int16_t code_h = mpx_ui_px(ui, ui->sd ? 180 : 160);
  const int16_t gap = mpx_ui_px(ui, 28);
  const int16_t place = mpx_ui_line(ui->font.title);
  /* Whose page this is. SD has no lines for it. */
  const int16_t logo = ui->sd ? 0 : mpx_ui_line(ui->font.display);
  const int16_t total = (int16_t)(logo + title + 3 * line + place + code_h +
                                  ui->action + 5 * gap);
  int16_t y = (int16_t)(((ui->vp.h - total) / 2) & ~1);
  if (y < ui->top)
    y = ui->top;
  if (logo > 0) {
    mpx_ui_text(ui, (MpxRect){x, y, w, logo}, "\u2318",
                MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.display, MPX_ALIGN_CENTER);
    y = (int16_t)(y + logo);
  }
  mpx_ui_text(ui, (MpxRect){x, y, w, title},
              ui->sd ? "Sign in with Plex" : "Welcome to Multiplex",
              MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.display, MPX_ALIGN_CENTER);
  y = (int16_t)((y + title + gap / 2) & ~1);
  mpx_ui_text(ui, (MpxRect){x, y, w, line}, "On your phone or computer, open",
              MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.body, MPX_ALIGN_CENTER);
  /* The one thing to carry to another screen, besides the code. */
  y = (int16_t)((y + line) & ~1);
  mpx_ui_text(ui, (MpxRect){x, y, w, place}, "plex.tv/link",
              MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.title, MPX_ALIGN_CENTER);
  y = (int16_t)((y + place) & ~1);
  mpx_ui_text(ui, (MpxRect){x, y, w, line}, "and enter this code",
              MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.body, MPX_ALIGN_CENTER);
  y = (int16_t)((y + line + gap) & ~1);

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

  const char *waiting = "Waiting for approval";
  const int16_t dot = (int16_t)(ui->font.body & ~1);
  int16_t text = mpx_ui_width(ui, waiting, ui->font.body);
  int16_t start = (int16_t)(x + (w - text - dot - 12) / 2);
  mpx_ui_spinner(ui, (MpxRect){start, (int16_t)((y + (line - dot) / 2) & ~1),
                               dot, dot},
                 MPX_COLOR_TEXT_PRIMARY_RGBA8);
  mpx_ui_text(ui, (MpxRect){(int16_t)(start + dot + 12), y, text, line}, waiting,
              MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.body, MPX_ALIGN_LEFT);
  y = (int16_t)((y + line + gap) & ~1);
  int16_t bw = (int16_t)(mpx_ui_width(ui, "New Code", ui->font.body) +
                         2 * ((ui->action * 2 / 5) & ~1));
  const MpxRect button = {(int16_t)(x + (w - bw) / 2), y, bw, ui->action};
  mpx_ui_touch(ui, (MpxTouchTarget){.rect = button,
                                    .press = MPX_BTN_ACCEPT,
                                    .row = -1,
                                    .col = -1});
  (void)mpx_ui_button(ui, button.x, y, ui->action, NULL, "New Code", true,
                      false);
  /* Halfway to the hints. A message about the sign-in takes the place. */
  const int16_t end = (int16_t)(y + ui->action);
  if (app->now_ms >= app->message_ms)
    mpx_ui_text(ui, (MpxRect){x, (int16_t)(((end + ui->hint_y - line) / 2) & ~1), w,
                              line},
                MPX_NOT_AFFILIATED, MPX_COLOR_TEXT_SECONDARY_RGBA8,
                ui->font.caption, MPX_ALIGN_CENTER);
  mpx_ui_hints(ui, hints, 1u);
}
