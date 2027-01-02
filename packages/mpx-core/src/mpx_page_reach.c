#include "mpx_ui.h"

#include <stdio.h>

/* Signed in, but the server does not answer, in plain words. Until it is clear that
 * it does not, the app itself is there, with Home or another page taking shape. With
 * nobody signed in, the same page is there until plex.tv gives a code. The runner
 * keeps trying either way. */

enum { PATIENCE_MS = 6000 };
typedef enum Way {
  WAY_AGAIN = 0,
  WAY_SERVER,
  WAY_PROFILE,
  WAY_SIGN_OUT,
  WAYS
} Way;

static bool offers(const MpxApp *app, int way) {
  /* Without a network there is nothing a press could ask. */
  if (app->reach.nobody)
    return way == WAY_AGAIN && app->reach.why != MPX_REACH_FIRST &&
           app->reach.why < MPX_REACH_NO_ADAPTER;
  return way == WAY_SERVER    ? app->reach.why != MPX_REACH_NO_SERVERS
         : way == WAY_PROFILE ? app->reach.profiles
                              : way >= 0 && way < WAYS;
}

/* The focused button, or the first when that one has gone. Others may come and go
 * beside it. */
static int way_of(const MpxApp *app) {
  return offers(app, app->prompt_col) ? app->prompt_col : WAY_AGAIN;
}

/* All four are too wide for one row of the narrow picture. */
static bool two_rows(const MpxApp *app) {
  return app->tier == MPX_TIER_4 && !app->wide && offers(app, WAY_SERVER) &&
         offers(app, WAY_PROFILE);
}

static void move(MpxApp *app, uint32_t pressed) {
  const int way = way_of(app);
  const bool back = (pressed & (MPX_BTN_LEFT | MPX_BTN_UP)) != 0u;
  int by = back ? -1 : 1;
  if (two_rows(app)) {
    if ((pressed & (back ? MPX_BTN_LEFT : MPX_BTN_RIGHT)) == 0u)
      by *= 2;
    else if (way % 2 != (back ? 1 : 0))
      return; /* The end of its row. */
  }
  int to = way + by;
  while (to >= 0 && to < WAYS && !offers(app, to))
    to += by;
  if (offers(app, to))
    app->prompt_col = (uint8_t)to;
}

/* Over the last Home it takes more than a server that is slow. */
static bool has_words(const MpxApp *app) {
  return app->reach.why != MPX_REACH_FIRST ||
         (app->now_ms - app->reach.since_ms >= PATIENCE_MS &&
          !(app->screen == MPX_SCREEN_HOME && app->home_shown));
}

void mpx_reach_follow(MpxApp *app) {
  /* Not under a menu or a panel somebody is using. */
  if (!app->reach.waiting || !has_words(app) || app->screen == MPX_SCREEN_REACH ||
      app->menu_open || app->panel_depth > 0u)
    return;
  mpx_nav_push(app); /* Where it goes on from once the server answers. */
  app->screen = MPX_SCREEN_REACH;
  app->prompt_col = 0u;
  app->panel_sure = false;
}

void mpx_page_reach_tick(MpxApp *app, uint32_t pressed) {
  if (pressed != 0u && (pressed & MPX_BTN_ACCEPT) == 0u)
    app->panel_sure = false;
  const int way = way_of(app);
  app->prompt_col = (uint8_t)way;
  if ((pressed & (MPX_BTN_LEFT | MPX_BTN_UP | MPX_BTN_RIGHT | MPX_BTN_DOWN)) !=
      0u) {
    move(app, pressed);
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    if (way == WAY_SERVER)
      mpx_panel_open(app, MPX_PANEL_SERVERS);
    else if (way == WAY_PROFILE)
      mpx_panel_open(app, MPX_PANEL_PROFILES);
    else if (way == WAY_SIGN_OUT && !app->panel_sure)
      app->panel_sure = true;
    else if (way == WAY_SIGN_OUT)
      mpx_nav_request(app, MPX_REQUEST_SIGN_OUT);
    else
      app->reach.again = offers(app, way) && !app->reach.trying;
  }
}

static const char *server_of(const MpxApp *app) {
  if (app->reach.nobody)
    return "Plex";
  return app->server_name[0] != '\0' ? app->server_name : "your Plex server";
}

/* A spinner and a line, in the middle of the page. */
static void busy_line(MpxUi *ui, int16_t y, const char *text) {
  const MpxColor color = MPX_COLOR_TEXT_SECONDARY_RGBA8;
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

/* One row of buttons, in the middle. kind says what a tap on them does. */
static void render_buttons(MpxUi *ui, int16_t y, const char *const *labels,
                           size_t from, size_t to, int focus, MpxTouchKind kind) {
  const int16_t space = mpx_ui_px(ui, 16);
  int16_t across = (int16_t)-space;
  for (size_t i = from; i < to; ++i)
    if (labels[i] != NULL)
      across = (int16_t)(across + space +
                         mpx_ui_button_w(ui, ui->action, false, labels[i]));
  int16_t at = (int16_t)((ui->vp.w - across) / 2);
  for (size_t i = from; i < to; ++i) {
    if (labels[i] == NULL)
      continue;
    const int16_t bw = mpx_ui_button(
        ui, at, y, ui->action, NULL, labels[i], focus == (int)i,
        i == WAY_SIGN_OUT && mpx_nav_busy(ui->app, MPX_REQUEST_SIGN_OUT));
    mpx_ui_touch(ui, (MpxTouchTarget){.rect = {at, y, bw, ui->action},
                                      .kind = kind,
                                      .press = MPX_BTN_ACCEPT,
                                      .row = kind == MPX_TOUCH_CELL ? 1 : -1,
                                      .col = kind == MPX_TOUCH_CELL ? (int16_t)i : -1,
                                      .index = (uint8_t)i});
    at = (int16_t)(at + bw + space);
  }
}

/* Plain words in the middle, and the ways on under them. who is said after them, or
 * is empty. A way without a label is not offered. focus is the button that has it,
 * or -1. */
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
                          "starting.",
      [MPX_REACH_NO_SERVERS] = "This Plex account has no server yet. Add or share "
                               "one at plex.tv.",
      [MPX_REACH_UNSAFE] = "It answers, but not over a secure connection. Check "
                           "this console's date, or get a newer Multiplex.",
      [MPX_REACH_NO_ADAPTER] = "This console's network adapter does not answer. "
                               "Switch the console off, push the adapter in "
                               "firmly, then switch it on again.",
      [MPX_REACH_NO_CABLE] = "The network adapter has no connection. Check both "
                             "ends of the cable, and that the router is on.",
      [MPX_REACH_NO_ADDRESS] = "The router gives this console no address. Check "
                               "that it is on and hands out addresses (DHCP).",
      [MPX_REACH_NO_NETWORK] = "This console is not on a network. Check its network "
                               "settings, and that the router is on."};
  static const char *const named[MPX_REACH_NO_NETWORK + 1] = {
      [MPX_REACH_NO_SERVERS] = "No server to connect to",
      [MPX_REACH_NO_ADAPTER] = "No network adapter",
      [MPX_REACH_NO_CABLE] = "No network connection",
      [MPX_REACH_NO_ADDRESS] = "No network address",
      [MPX_REACH_NO_NETWORK] = "No network connection"};
  const MpxApp *app = ui->app;
  const bool first = reach->why == MPX_REACH_FIRST;
  char title[MPX_APP_NAME_MAX + 24], next[40], words[MPX_APP_NAME_MAX + 200];
  char number[40] = "";
  const char *said_why = why[reach->why];
  if (reach->nobody && first)
    said_why = "A code to sign in with comes next.";
  else if (reach->nobody && reach->why <= MPX_REACH_SERVER)
    said_why = "plex.tv does not answer. Check this console's network connection, "
               "and that the router is online.";
  if (named[reach->why] != NULL)
    mpx_copy_text(title, sizeof(title), named[reach->why]);
  else if (reach->nobody && first)
    mpx_copy_text(title, sizeof(title), "Waiting for the network");
  else
    snprintf(title, sizeof(title),
             first ? "Waiting for %s" : "Cannot reach %s", server_of(app));
  if (reach->status != MPX_OK && reach->code != 0)
    snprintf(number, sizeof(number), "Error %d (%ld)", (int)reach->status,
             (long)reach->code);
  else if (reach->status != MPX_OK)
    snprintf(number, sizeof(number), "Error %d", (int)reach->status);
  const uint64_t left =
      reach->next_ms > app->now_ms ? reach->next_ms - app->now_ms : 0u;
  snprintf(next, sizeof(next), "Trying again in %u s",
           (unsigned)((left + 999u) / 1000u));
  snprintf(words, sizeof(words), "%s%s%s", said_why,
           who[0] != '\0' ? " " : "", who);

  const int16_t gap = mpx_ui_px(ui, ui->sd ? 24 : 28);
  const size_t rows = count == WAYS && two_rows(app) ? 2u : 1u;
  const int16_t under = (int16_t)((ui->action + mpx_ui_px(ui, 16) + 1) & ~1);
  const int16_t buttons =
      (int16_t)(labels[WAY_AGAIN] == NULL ? 0 : ui->action + (rows > 1u ? under : 0));
  /* An adapter is not put in while the console is on, so it is not waited for. */
  const bool waits = reach->why != MPX_REACH_NO_ADAPTER;
  const int16_t w = ui->copy_w;
  const int16_t line = (int16_t)(waits ? mpx_ui_line(ui->font.body) : 0);
  const int16_t x = (int16_t)((ui->vp.w - w) / 2);
  const int16_t head = mpx_ui_paragraph_h(ui, w, title, ui->font.title, 2);
  const int16_t said = mpx_ui_paragraph_h(ui, w, words, ui->font.body, 5);
  const int16_t small =
      (int16_t)(number[0] != '\0' ? mpx_ui_line(ui->font.note) + gap / 2 : 0);
  int16_t y = (int16_t)(
      ((ui->vp.h - head - said - small - line - buttons - (waits ? 3 : 2) * gap) /
       2) &
      ~1);
  mpx_ui_centered(ui, (MpxRect){x, y, w, 0}, title, MPX_COLOR_TEXT_PRIMARY_RGBA8,
                  ui->font.title, 2);
  y = (int16_t)((y + head + gap) & ~1);
  mpx_ui_centered(ui, (MpxRect){x, y, w, 0}, words, MPX_COLOR_TEXT_PRIMARY_RGBA8,
                  ui->font.body, 5);
  y = (int16_t)(y + said);
  if (number[0] != '\0')
    mpx_ui_text(ui, (MpxRect){x, (int16_t)((y + gap / 2) & ~1), w,
                              mpx_ui_line(ui->font.note)},
                number, MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.note,
                MPX_ALIGN_CENTER);
  y = (int16_t)((y + small + gap) & ~1);
  if (waits && (reach->trying || reach->again))
    busy_line(ui, y,
              !first ? "Trying again" : reach->nobody ? "Connecting" : "Still trying");
  else if (waits)
    mpx_ui_text(ui, (MpxRect){x, y, w, line}, next, MPX_COLOR_TEXT_SECONDARY_RGBA8,
                ui->font.body, MPX_ALIGN_CENTER);
  y = (int16_t)((y + line + (waits ? gap : 0)) & ~1);
  for (size_t i = 0u; i < rows; ++i)
    render_buttons(ui, (int16_t)(y + (int16_t)i * under), labels, count / rows * i,
                   count / rows * (i + 1u), focus, kind);
}

void mpx_page_reach_render(MpxUi *ui) {
  static const MpxHint hints[] = {{MPX_HINT_CONFIRM, "Select"}};
  const char *labels[WAYS] = {"Try Again", "Choose Server", "Switch Profile",
                              "Sign Out"};
  const MpxApp *app = ui->app;
  const int way = way_of(app);
  for (int i = 0; i < WAYS; ++i)
    if (!offers(app, i))
      labels[i] = NULL;
  const bool named = app->profile_name[0] != '\0';
  char who[MPX_APP_NAME_MAX + 32] = "";
  mpx_ui_ambient(ui, false);
  if (!app->reach.nobody)
    snprintf(who, sizeof(who),
             named ? "You are still signed in as %s." : "You are still signed in.",
             app->profile_name);
  if (app->panel_sure && way == WAY_SIGN_OUT)
    labels[WAY_SIGN_OUT] = "Press Again"; /* It asks once more. */
  render_words(ui, &app->reach, who, labels, WAYS,
               app->panel_depth == 0u ? way : -1, MPX_TOUCH_PROMPT);
  if (labels[WAY_AGAIN] != NULL)
    mpx_ui_hints(ui, hints, 1u);
}

/* ---- Inside the app ------------------------------------------------------- */

bool mpx_app_gone(const MpxApp *app) {
  if (app->gone.why == MPX_REACH_FIRST)
    return false;
  switch (app->screen) {
  case MPX_SCREEN_HOME:
    return mpx_app_home_rows(app) == 0u && app->home_load != MPX_LOAD_READY;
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
