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

/* Plain words in the middle, and the ways on under them. who is said after them, or
 * is empty. focus is the button that has it, or -1. */
static void render_words(MpxUi *ui, const MpxReach *reach, const char *who,
                         const char *const *labels, size_t count, int focus,
                         MpxTouchKind kind) {
  static const char *const why[] = {
      [MPX_REACH_FIRST] = "It is taking a long time to answer.",
      [MPX_REACH_NETWORK] = "Neither it nor plex.tv answers. Check this "
                            "console's network connection.",
      [MPX_REACH_SERVER] = "It does not answer. It may be off, or on a network "
                           "this console cannot get to.",
      [MPX_REACH_ERROR] = "It answers, but only with an error. It may still be "
                          "starting."};
  const MpxApp *app = ui->app;
  char title[MPX_APP_NAME_MAX + 24], next[40], words[MPX_APP_NAME_MAX + 160];
  snprintf(title, sizeof(title),
           reach->why == MPX_REACH_FIRST ? "Waiting for %s" : "Cannot reach %s",
           server_of(app));
  const uint64_t left =
      reach->next_ms > app->now_ms ? reach->next_ms - app->now_ms : 0u;
  snprintf(next, sizeof(next), "Trying again in %u s",
           (unsigned)((left + 999u) / 1000u));
  snprintf(words, sizeof(words), "%s%s%s", why[reach->why],
           who[0] != '\0' ? " " : "", who);

  const int16_t space = mpx_ui_px(ui, 16), gap = mpx_ui_px(ui, ui->sd ? 24 : 28);
  int16_t across = (int16_t)-space;
  for (size_t i = 0u; i < count; ++i)
    across = (int16_t)(across + space +
                       mpx_ui_button_w(ui, ui->action, false, labels[i]));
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
  if (reach->trying || reach->again)
    busy_line(ui, y,
              reach->why == MPX_REACH_FIRST ? "Still trying" : "Trying again",
              MPX_COLOR_TEXT_SECONDARY_RGBA8);
  else
    mpx_ui_text(ui, (MpxRect){x, y, w, line}, next, MPX_COLOR_TEXT_SECONDARY_RGBA8,
                ui->font.body, MPX_ALIGN_CENTER);
  y = (int16_t)((y + line + gap) & ~1);
  int16_t at = (int16_t)((ui->vp.w - across) / 2);
  for (size_t i = 0u; i < count; ++i) {
    const int16_t bw =
        mpx_ui_button(ui, at, y, ui->action, NULL, labels[i], focus == (int)i,
                      i == WAY_SIGN_OUT && mpx_nav_busy(app, MPX_REQUEST_SIGN_OUT));
    mpx_ui_touch(ui, (MpxTouchTarget){.rect = {at, y, bw, ui->action},
                                      .kind = kind,
                                      .press = MPX_BTN_ACCEPT,
                                      .row = kind == MPX_TOUCH_CELL ? 1 : -1,
                                      .col = kind == MPX_TOUCH_CELL ? (int16_t)i : -1,
                                      .index = (uint8_t)i});
    at = (int16_t)(at + bw + space);
  }
}

void mpx_page_reach_render(MpxUi *ui) {
  static const MpxHint hints[] = {{MPX_HINT_CONFIRM, "Select"}};
  const char *labels[BUTTONS] = {"Try Again", "Choose Server", "Sign Out"};
  const MpxApp *app = ui->app;
  const bool named = app->profile_name[0] != '\0';
  char who[MPX_APP_NAME_MAX + 32];
  mpx_ui_ambient(ui, false);
  if (!has_words(app)) {
    snprintf(who, sizeof(who), named ? "Signed in as %s" : "Signed in",
             app->profile_name);
    render_first(ui, who);
    return;
  }
  snprintf(who, sizeof(who),
           named ? "You are still signed in as %s." : "You are still signed in.",
           app->profile_name);
  if (app->panel_sure && app->prompt_col == WAY_SIGN_OUT)
    labels[WAY_SIGN_OUT] = "Press Again"; /* It asks once more. */
  render_words(ui, &app->reach, who, labels, BUTTONS,
               app->panel_depth == 0u ? app->prompt_col : -1, MPX_TOUCH_PROMPT);
  mpx_ui_hints(ui, hints, 1u);
}

/* ---- Inside the app ------------------------------------------------------- */

bool mpx_app_gone(const MpxApp *app) {
  if (app->gone.why == MPX_REACH_FIRST)
    return false;
  switch (app->screen) {
  case MPX_SCREEN_HOME:
    return app->home_count == 0u && app->home_load != MPX_LOAD_READY;
  case MPX_SCREEN_LIBRARY:
    if (app->tab != MPX_TAB_RECOMMENDED)
      return app->grid.list.load != MPX_LOAD_READY;
    if (app->shelves_load == MPX_LOAD_READY && app->shelf_count == 0u)
      return false; /* It is empty, and says so. */
    for (size_t i = 0u; i < app->shelf_count; ++i)
      if (app->shelves[i].list.load == MPX_LOAD_READY)
        return false;
    return true;
  case MPX_SCREEN_LIST:
  case MPX_SCREEN_ALBUM:
    return app->grid.list.load != MPX_LOAD_READY;
  case MPX_SCREEN_SEASON:
    return app->shelf_count > 0u && app->shelves[0].list.load != MPX_LOAD_READY;
  case MPX_SCREEN_GUIDE:
    return app->guide.load == MPX_LOAD_WANTED;
  default:
    return false;
  }
}

bool mpx_page_gone_tick(MpxApp *app, uint32_t pressed) {
  const bool tabs = app->screen == MPX_SCREEN_LIBRARY;
  if (tabs && app->row == 0u)
    return false;
  if ((pressed & MPX_BTN_UP) != 0u) {
    if (tabs)
      app->row = 0u;
  } else if ((pressed & MPX_BTN_LEFT) != 0u) {
    if (app->col > 0u)
      app->col = 0u;
    else
      mpx_nav_open_menu(app);
  } else if ((pressed & MPX_BTN_RIGHT) != 0u) {
    app->col = 1u;
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    if (app->col == WAY_SERVER)
      mpx_panel_open(app, MPX_PANEL_SERVERS);
    else
      app->gone.again = !app->gone.trying;
  } else {
    /* Leaving the page, or going to another tab. */
    return (pressed & (MPX_BTN_BACK | MPX_BTN_L1 | MPX_BTN_R1)) == 0u;
  }
  return true;
}

void mpx_page_gone_render(MpxUi *ui) {
  static const char *const labels[] = {"Try Again", "Choose Server"};
  static const MpxHint hints[] = {{MPX_HINT_CONFIRM, "Select"},
                                  {MPX_HINT_BACK, "Back"}};
  const MpxApp *app = ui->app;
  const bool tabs = app->screen == MPX_SCREEN_LIBRARY;
  mpx_ui_ambient(ui, false);
  if (tabs)
    mpx_ui_library_tabs(ui);
  else if (app->screen == MPX_SCREEN_LIST || app->screen == MPX_SCREEN_ALBUM)
    mpx_ui_text(ui, (MpxRect){ui->x, ui->head_y, ui->w, mpx_ui_line(ui->font.title)},
                app->grid.list.heading, MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.title,
                MPX_ALIGN_LEFT);
  const bool on = app->panel_depth == 0u && !app->menu_open && !app->on_song &&
                  !(tabs && app->row == 0u);
  render_words(ui, &app->gone, "", labels, 2u,
               !on ? -1 : app->col > 0u ? 1 : 0, MPX_TOUCH_CELL);
  mpx_ui_rail(ui);
  mpx_ui_hints(ui, hints, 2u);
}
