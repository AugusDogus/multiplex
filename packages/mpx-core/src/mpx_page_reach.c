#include "mpx_ui.h"

#include <stdio.h>

/* Signed in, but the server has not answered yet. A spinner at first, then a
 * card that says so. The runner keeps trying either way. */

enum { PATIENCE_MS = 6000, BUTTONS = 3 };
typedef enum Way { WAY_AGAIN = 0, WAY_SERVER, WAY_SIGN_OUT } Way;

static bool has_card(const MpxApp *app) {
  return app->reach.why != MPX_REACH_FIRST ||
         app->now_ms - app->reach.since_ms >= PATIENCE_MS;
}

void mpx_page_reach_tick(MpxApp *app, uint32_t pressed) {
  if (!has_card(app))
    return;
  if (pressed != 0u && (pressed & MPX_BTN_ACCEPT) == 0u)
    app->panel_sure = false;
  if ((pressed & (MPX_BTN_LEFT | MPX_BTN_UP)) != 0u) {
    if (app->prompt_col > 0u)
      --app->prompt_col;
  } else if ((pressed & (MPX_BTN_RIGHT | MPX_BTN_DOWN)) != 0u) {
    if (app->prompt_col + 1u < BUTTONS)
      ++app->prompt_col;
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    if (app->prompt_col == WAY_SERVER)
      mpx_panel_open(app, MPX_PANEL_SERVERS);
    else if (app->prompt_col == WAY_SIGN_OUT && !app->panel_sure)
      app->panel_sure = true;
    else if (app->prompt_col == WAY_SIGN_OUT)
      mpx_nav_request(app, MPX_REQUEST_SIGN_OUT);
    else
      app->reach.again = !app->reach.trying;
  }
}

static const char *server_of(const MpxApp *app) {
  return app->server_name[0] != '\0' ? app->server_name : "your Plex server";
}

/* A spinner and a line, in the middle of w. */
static void busy_line(MpxUi *ui, int16_t x, int16_t y, int16_t w,
                      const char *text, MpxTextAlign align) {
  const int16_t line = mpx_ui_line(ui->font.body);
  const int16_t dot = (int16_t)(ui->font.body & ~1);
  const int16_t gap = (int16_t)(dot / 2);
  int16_t wide = mpx_ui_width(ui, text, ui->font.body);
  if (wide > w - dot - gap)
    wide = (int16_t)(w - dot - gap);
  if (align == MPX_ALIGN_CENTER)
    x = (int16_t)((x + (w - wide - dot - gap) / 2) & ~1);
  mpx_ui_spinner(ui, (MpxRect){x, (int16_t)((y + (line - dot) / 2) & ~1), dot, dot},
                 MPX_COLOR_TEXT_PRIMARY_RGBA8);
  mpx_ui_text(ui, (MpxRect){(int16_t)(x + dot + gap), y, wide, line}, text,
              MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.body, MPX_ALIGN_LEFT);
}

static void render_first(MpxUi *ui, const char *who) {
  char text[MPX_APP_NAME_MAX + 24];
  snprintf(text, sizeof(text), "Connecting to %s", server_of(ui->app));
  const int16_t line = mpx_ui_line(ui->font.body);
  const int16_t y = (int16_t)(((ui->vp.h - 2 * line) / 2) & ~1);
  busy_line(ui, ui->safe.x, y, ui->safe.w, text, MPX_ALIGN_CENTER);
  mpx_ui_text(ui, (MpxRect){ui->safe.x, (int16_t)(y + line), ui->safe.w, line},
              who, MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.caption,
              MPX_ALIGN_CENTER);
}

void mpx_page_reach_render(MpxUi *ui) {
  static const MpxHint hints[] = {{MPX_HINT_CONFIRM, "Select"}};
  static const char *const why[] = {
      [MPX_REACH_FIRST] = "It is taking a long time to answer.",
      [MPX_REACH_NETWORK] = "Neither it nor plex.tv answers. Check this "
                            "console's network connection.",
      [MPX_REACH_SERVER] = "It does not answer. It may be off, or on a network "
                           "this console cannot get to.",
      [MPX_REACH_ERROR] = "It answers, but only with an error. It may still be "
                          "starting."};
  static const char again[] = "Press Again";
  const char *labels[BUTTONS] = {"Try Again", "Choose Server", "Sign Out"};
  static const char *const icons[BUTTONS] = {MPX_ICON_AGAIN, MPX_ICON_SERVER,
                                             MPX_ICON_LEAVE};
  const MpxApp *app = ui->app;
  char who[MPX_APP_NAME_MAX + 32];
  mpx_ui_ambient(ui, false);
  if (!has_card(app)) {
    snprintf(who, sizeof(who), app->profile_name[0] != '\0' ? "Signed in as %s"
                                                            : "Signed in",
             app->profile_name);
    render_first(ui, who);
    return;
  }
  snprintf(who, sizeof(who), app->profile_name[0] != '\0'
                                 ? "You are still signed in as %s."
                                 : "You are still signed in.",
           app->profile_name);
  char title[MPX_APP_NAME_MAX + 24], next[40];
  const char *text = why[app->reach.why];
  snprintf(title, sizeof(title),
           app->reach.why == MPX_REACH_FIRST ? "Waiting for %s" : "Cannot reach %s",
           server_of(app));
  const uint64_t left = app->reach.next_ms > app->now_ms
                            ? app->reach.next_ms - app->now_ms
                            : 0u;
  snprintf(next, sizeof(next), "Trying again in %u s",
           (unsigned)((left + 999u) / 1000u));

  const int16_t pad = ui->sd ? 14 : mpx_ui_px(ui, 40);
  const int16_t space = mpx_ui_px(ui, 16);
  /* As wide as the buttons need. */
  int16_t inner = (int16_t)-space;
  for (size_t i = 0u; i < BUTTONS; ++i)
    inner = (int16_t)(inner + space +
                      mpx_ui_button_w(ui, ui->action, icons[i], labels[i]));
  /* Sign Out asks once more, in a card that keeps its width. */
  inner = (int16_t)(inner - mpx_ui_width(ui, labels[WAY_SIGN_OUT], ui->font.body) +
                    mpx_ui_width(ui, again, ui->font.body));
  if (app->panel_sure && app->prompt_col == WAY_SIGN_OUT)
    labels[WAY_SIGN_OUT] = again;
  if (inner < ui->copy_w - 2 * pad)
    inner = (int16_t)(ui->copy_w - 2 * pad);
  const int16_t w = (int16_t)((inner + 2 * pad + 1) & ~1);
  const int16_t line = mpx_ui_line(ui->font.body), gap = (int16_t)(pad / 2);
  const int16_t head = mpx_ui_paragraph_h(ui, inner, title, ui->font.title, 2);
  const int16_t reason = mpx_ui_paragraph_h(ui, inner, text, ui->font.body, 4);
  const int16_t words = (int16_t)(
      reason + mpx_ui_paragraph_h(ui, inner, who, ui->font.body, 2));
  const int16_t h = (int16_t)(
      (3 * pad + head + 2 * gap + words + line + ui->action + 1) & ~1);
  const MpxRect r = {(int16_t)(((ui->vp.w - w) / 2) & ~1),
                     (int16_t)(((ui->vp.h - h) / 2) & ~1), w, h};
  const int16_t x = (int16_t)(r.x + pad);
  int16_t y = (int16_t)((r.y + pad) & ~1);
  mpx_ui_fill(ui, r, mpx_ui_surface(ui, MPX_COLOR_SURFACE2_RGBA8, 0xF0u),
              ui->radius);
  mpx_ui_paragraph(ui, (MpxRect){x, y, inner, 0}, title,
                   MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.title, 2);
  y = (int16_t)((y + head + gap) & ~1);
  mpx_ui_paragraph(ui, (MpxRect){x, y, inner, 0}, text,
                   MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.body, 4);
  mpx_ui_paragraph(ui, (MpxRect){x, (int16_t)((y + reason) & ~1), inner, 0}, who,
                   MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.body, 2);
  y = (int16_t)((y + words + gap) & ~1);
  if (app->reach.trying || app->reach.again)
    busy_line(ui, x, y, inner,
              app->reach.why == MPX_REACH_FIRST ? "Still trying" : "Trying again",
              MPX_ALIGN_LEFT);
  else
    mpx_ui_text(ui, (MpxRect){x, y, inner, line}, next,
                MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.body, MPX_ALIGN_LEFT);
  y = (int16_t)((r.y + h - pad - ui->action) & ~1);
  int16_t at = x;
  for (size_t i = 0u; i < BUTTONS; ++i) {
    const int16_t bw =
        mpx_ui_button(ui, at, y, ui->action, icons[i], labels[i],
                      app->prompt_col == i && app->panel_depth == 0u,
                      i == WAY_SIGN_OUT && mpx_nav_busy(app, MPX_REQUEST_SIGN_OUT));
    mpx_ui_touch(ui, (MpxTouchTarget){.rect = {at, y, bw, ui->action},
                                      .kind = MPX_TOUCH_PROMPT,
                                      .press = MPX_BTN_ACCEPT,
                                      .row = -1,
                                      .col = -1,
                                      .index = (uint8_t)i});
    at = (int16_t)(at + bw + space);
  }
  mpx_ui_hints(ui, hints, 1u);
}
