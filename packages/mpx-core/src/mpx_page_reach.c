#include "mpx_ui.h"

#include <stdio.h>

/* Signed in, but the server has not answered yet. A spinner at first, then
 * plain words that say so. The runner keeps trying either way. */

enum { PATIENCE_MS = 6000, BUTTONS = 3 };
typedef enum Way { WAY_AGAIN = 0, WAY_SERVER, WAY_SIGN_OUT } Way;

static bool has_words(const MpxApp *app) {
  return app->reach.why != MPX_REACH_FIRST ||
         app->now_ms - app->reach.since_ms >= PATIENCE_MS;
}

void mpx_page_reach_tick(MpxApp *app, uint32_t pressed) {
  if (!has_words(app))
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

/* A spinner and a line, in the middle of the page. */
static void busy_line(MpxUi *ui, int16_t y, const char *text, MpxColor color) {
  const int16_t line = mpx_ui_line(ui->font.body);
  const int16_t dot = (int16_t)(ui->font.body & ~1);
  const int16_t gap = (int16_t)(dot / 2);
  int16_t wide = mpx_ui_width(ui, text, ui->font.body);
  if (wide > ui->safe.w - 2 * dot - gap)
    wide = (int16_t)(ui->safe.w - 2 * dot - gap);
  const int16_t x = (int16_t)((ui->vp.w - wide - dot - gap) / 2 & ~1);
  mpx_ui_spinner(ui, (MpxRect){x, (int16_t)((y + (line - dot) / 2) & ~1), dot, dot},
                 color);
  mpx_ui_text(ui, (MpxRect){(int16_t)(x + dot + gap), y, wide, line}, text, color,
              ui->font.body, MPX_ALIGN_LEFT);
}

/* Whose app this is, what it does, and who is signed in. */
static void render_first(MpxUi *ui, const char *who) {
  char text[MPX_APP_NAME_MAX + 24];
  snprintf(text, sizeof(text), "Connecting to %s", server_of(ui->app));
  const int16_t line = mpx_ui_line(ui->font.body), gap = mpx_ui_px(ui, 32);
  const int16_t logo = mpx_ui_line(ui->font.display);
  int16_t y = (int16_t)(((ui->vp.h - logo - ui->action - line - 2 * gap) / 2) & ~1);
  mpx_ui_text(ui, (MpxRect){ui->safe.x, y, ui->safe.w, logo}, "\u2318",
              MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.display, MPX_ALIGN_CENTER);
  y = (int16_t)((y + logo + gap) & ~1);
  int16_t w = (int16_t)(mpx_ui_width(ui, text, ui->font.body) +
                        ui->font.body * 3 / 2 + ui->action);
  w = w > ui->safe.w ? ui->safe.w : w;
  mpx_ui_fill(ui, (MpxRect){(int16_t)((ui->vp.w - w) / 2), y, w, ui->action},
              MPX_COLOR_ACCENT_RGBA8, (int16_t)(ui->action / 2));
  busy_line(ui, (int16_t)((y + (ui->action - line) / 2) & ~1), text,
            MPX_COLOR_ON_ACCENT_RGBA8);
  y = (int16_t)((y + ui->action + gap) & ~1);
  mpx_ui_text(ui, (MpxRect){ui->safe.x, y, ui->safe.w, line}, who,
              MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.body, MPX_ALIGN_CENTER);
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
  const MpxApp *app = ui->app;
  char who[MPX_APP_NAME_MAX + 32];
  mpx_ui_ambient(ui, false);
  if (!has_words(app)) {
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

  /* Plain words in the middle, and the ways on under them. Sign Out asks once more,
   * in a button that keeps its width. */
  const int16_t space = mpx_ui_px(ui, 16), gap = mpx_ui_px(ui, ui->sd ? 24 : 28);
  int16_t widths[BUTTONS], across = (int16_t)-space;
  for (size_t i = 0u; i < BUTTONS; ++i) {
    widths[i] = mpx_ui_button_w(ui, ui->action, false, labels[i]);
    across = (int16_t)(across + space + widths[i]);
  }
  if (app->panel_sure && app->prompt_col == WAY_SIGN_OUT) {
    labels[WAY_SIGN_OUT] = again;
    across = (int16_t)(across - widths[WAY_SIGN_OUT]);
    widths[WAY_SIGN_OUT] = mpx_ui_button_w(ui, ui->action, false, again);
    across = (int16_t)(across + widths[WAY_SIGN_OUT]);
  }
  char words[MPX_APP_NAME_MAX + 160];
  snprintf(words, sizeof(words), "%s %s", text, who);
  const int16_t w = ui->copy_w, line = mpx_ui_line(ui->font.body);
  const int16_t x = (int16_t)((ui->vp.w - w) / 2);
  const int16_t head = mpx_ui_paragraph_h(ui, w, title, ui->font.title, 2);
  const int16_t said = mpx_ui_paragraph_h(ui, w, words, ui->font.body, 5);
  int16_t y = (int16_t)(
      ((ui->vp.h - head - said - line - ui->action - 3 * gap) / 2) & ~1);
  mpx_ui_centered(ui, (MpxRect){x, y, w, 0}, title, MPX_COLOR_TEXT_PRIMARY_RGBA8,
                  ui->font.title, 2);
  y = (int16_t)((y + head + gap) & ~1);
  mpx_ui_centered(ui, (MpxRect){x, y, w, 0}, words, MPX_COLOR_TEXT_PRIMARY_RGBA8,
                  ui->font.body, 5);
  y = (int16_t)((y + said + gap) & ~1);
  if (app->reach.trying || app->reach.again)
    busy_line(ui, y,
              app->reach.why == MPX_REACH_FIRST ? "Still trying" : "Trying again",
              MPX_COLOR_TEXT_SECONDARY_RGBA8);
  else
    mpx_ui_text(ui, (MpxRect){x, y, w, line}, next, MPX_COLOR_TEXT_SECONDARY_RGBA8,
                ui->font.body, MPX_ALIGN_CENTER);
  y = (int16_t)((y + line + gap) & ~1);
  int16_t at = (int16_t)((ui->vp.w - across) / 2);
  for (size_t i = 0u; i < BUTTONS; ++i) {
    const int16_t bw =
        mpx_ui_button(ui, at, y, ui->action, NULL, labels[i],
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
