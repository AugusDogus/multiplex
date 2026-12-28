#include "mpx_ui.h"

/* Touch screens. Widgets record where they were drawn and what focus on them
 * means. A tap moves focus there and presses Accept, a long one Options, and a
 * swipe moves focus as the arrows do. The rest of the interface only ever sees
 * buttons. */

enum {
  LONG_PRESS_MS = 550,
  /* Of the screen's height, in thousandths: a finger that moved less is still
   * tapping, and a swipe moves focus once per step. */
  SLOP = 28,
  STEP_X = 170,
  STEP_Y = 150
};

void mpx_ui_touch(MpxUi *ui, MpxTouchTarget target) {
  MpxTouchState *touch = &ui->app->touch;
  if (touch->count < MPX_APP_TOUCH_TARGETS)
    touch->targets[touch->count++] = target;
}

void mpx_ui_touch_only(MpxUi *ui, MpxRect sheet) {
  ui->app->touch.count = 0u;
  /* Beside the sheet closes it. On it, only its rows do anything. */
  mpx_ui_touch(ui, (MpxTouchTarget){
                       .rect = ui->vp, .press = MPX_BTN_BACK, .row = -1, .col = -1});
  mpx_ui_touch(ui, (MpxTouchTarget){.rect = sheet, .row = -1, .col = -1});
}

static const MpxTouchTarget *target_at(const MpxTouchState *touch, int16_t x,
                                       int16_t y) {
  for (size_t i = touch->count; i > 0u; --i) {
    const MpxTouchTarget *t = &touch->targets[i - 1u];
    if (x >= t->rect.x && x < t->rect.x + t->rect.w && y >= t->rect.y &&
        y < t->rect.y + t->rect.h)
      return t;
  }
  return NULL;
}

/* The player is scrubbed the way the finger goes. Pages move under it. */
static void swipe(MpxApp *app, int32_t height) {
  MpxTouchState *touch = &app->touch;
  const int32_t dx = touch->x - touch->from_x, dy = touch->y - touch->from_y;
  const int32_t far_x = dx < 0 ? -dx : dx, far_y = dy < 0 ? -dy : dy;
  if (!touch->moved && (far_x > far_y ? far_x : far_y) * 1000 < SLOP * height)
    return;
  touch->moved = true;
  const bool along = app->screen == MPX_SCREEN_PLAYER &&
                     app->panel_depth == 0u && app->hud < MPX_HUD_EPISODES;
  if (far_x >= far_y && far_x * 1000 >= STEP_X * height)
    touch->steps |= (dx < 0) != along ? MPX_BTN_RIGHT : MPX_BTN_LEFT;
  else if (far_y > far_x && far_y * 1000 >= STEP_Y * height)
    touch->steps |= dy < 0 ? MPX_BTN_DOWN : MPX_BTN_UP;
  else
    return;
  touch->from_x = touch->x;
  touch->from_y = touch->y;
}

static void tap(MpxTouchState *touch, bool is_long) {
  touch->tap = is_long ? MPX_TAP_LONG : MPX_TAP_SHORT;
  touch->tap_x = touch->from_x;
  touch->tap_y = touch->from_y;
}

void mpx_touch_follow(MpxApp *app, const MpxInputState *input,
                      uint64_t now_ms) {
  MpxTouchState *touch = &app->touch;
  if (!input->touching) {
    if (touch->down && !touch->moved && !touch->held)
      tap(touch, false);
    touch->down = false;
    return;
  }
  touch->x = input->touch_x;
  touch->y = input->touch_y;
  if (!touch->down) {
    touch->down = true;
    touch->moved = touch->held = false;
    touch->from_x = touch->x;
    touch->from_y = touch->y;
    touch->down_ms = now_ms;
    return;
  }
  if (touch->held)
    return;
  swipe(app, mpx_layout_for_tier(app->tier).viewport.h);
  if (!touch->moved && now_ms - touch->down_ms >= LONG_PRESS_MS) {
    touch->held = true;
    tap(touch, true);
  }
}

void mpx_app_touch(MpxApp *app, const MpxInputState *input, uint64_t now_ms) {
  if (app != NULL && input != NULL) {
    mpx_touch_follow(app, input, now_ms);
    (void)mpx_pointer_follow(app, input, now_ms, false);
  }
}

static uint32_t focus_on(MpxApp *app, const MpxTouchTarget *t, int16_t x) {
  switch (t->kind) {
  case MPX_TOUCH_PRESS:
  case MPX_TOUCH_CELL:
    break;
  case MPX_TOUCH_TILE:
    if (t->index >= t->list->total)
      return 0u; /* A shape that has not loaded. */
    if (t->list == &app->grid.list) {
      mpx_page_grid_focus(app, t->index);
    } else {
      t->list->focus = t->index;
      mpx_nav_scroll_shelf(app, t->list);
      for (size_t i = 0u; i < app->home_count; ++i)
        if (t->list == &app->home[i].list)
          app->home_row = (uint8_t)i;
    }
    break;
  case MPX_TOUCH_TAB:
    if (app->screen == MPX_SCREEN_SEASON)
      mpx_page_season_step(app, t->col);
    else
      mpx_page_library_step(app, t->col);
    app->row = 0u; /* The tabs. */
    return 0u;
  case MPX_TOUCH_RAIL:
    mpx_nav_open_menu(app);
    return 0u;
  case MPX_TOUCH_KEY:
    app->key_index = (uint8_t)t->index;
    break;
  case MPX_TOUCH_MENU:
    if (!app->menu_open)
      return 0u;
    app->menu_focus = (uint8_t)t->index;
    break;
  case MPX_TOUCH_PANEL:
    if (app->panel_depth == 0u)
      return 0u;
    app->panel[app->panel_depth - 1u].focus = (uint8_t)t->index;
    app->panel[app->panel_depth - 1u].at = t->index;
    break;
  case MPX_TOUCH_LETTER:
    mpx_page_grid_focus(app, t->index);
    break;
  case MPX_TOUCH_GUIDE:
    if (t->index >= app->guide.channel_count)
      return 0u;
    app->guide.focus = (uint16_t)t->index;
    app->guide.cursor_s = t->time_s;
    break;
  case MPX_TOUCH_HUD:
    app->hud = (MpxHud)t->index;
    app->hud_until_ms = app->now_ms + t->time_s * 1000u;
    break;
  case MPX_TOUCH_PROMPT:
    app->prompt_col = (uint8_t)t->index;
    break;
  case MPX_TOUCH_SONG:
    app->on_song = true;
    break;
  case MPX_TOUCH_SEEK:
    mpx_page_player_scrub(app, (uint32_t)(x - t->rect.x), (uint32_t)t->rect.w);
    return 0u;
  }
  if (t->row >= 0)
    app->row = (uint8_t)t->row;
  if (t->col >= 0)
    app->col = (uint8_t)t->col;
  return t->press;
}

uint32_t mpx_touch_take(MpxApp *app, bool only_back) {
  MpxTouchState *touch = &app->touch;
  uint32_t pressed = touch->steps;
  const int how = touch->tap;
  touch->steps = 0u;
  touch->tap = MPX_TAP_NONE;
  if (how == MPX_TAP_NONE)
    return only_back ? 0u : pressed;
  const MpxTouchTarget *t = target_at(touch, touch->tap_x, touch->tap_y);
  app->on_song = false;
  if (t == NULL || (only_back && t->press != MPX_BTN_BACK))
    return 0u;
  uint32_t press = focus_on(app, t, touch->tap_x);
  /* Options, for what has them. */
  if (how == MPX_TAP_LONG && press == MPX_BTN_ACCEPT &&
      (t->kind == MPX_TOUCH_TILE || t->kind == MPX_TOUCH_MENU))
    press = MPX_BTN_MENU;
  return pressed | press;
}

/* ---- Pointing ------------------------------------------------------------- */

enum {
  /* Of the screen's height, in thousandths. A hand is never quite still, and
   * during a film only a real swing should bring the pointer out. */
  POINTER_STEP = 8,
  POINTER_WAKE = 60,
  POINTER_WAKE_FILM = 150,
  POINTER_SIZE = 50,
  POINTER_SWING_MS = 700, /* A slower drift does not add up to a move. */
  POINTER_REST_MS = 4000, /* Put down, but still pointing at the screen. */
  POINTER_LOST_MS = 250,  /* Out of sight of the sensor bar. */
  POINTER_HUD_MS = 4000,
  EDGE_FIRST_MS = 450,
  EDGE_NEXT_MS = 650
};

static const uint32_t arrows =
    MPX_BTN_UP | MPX_BTN_DOWN | MPX_BTN_LEFT | MPX_BTN_RIGHT;

static bool film_only(const MpxApp *app) {
  return app->screen == MPX_SCREEN_PLAYER && app->hud == MPX_HUD_HIDDEN &&
         app->panel_depth == 0u && app->player_failed == MPX_FAILURE_NONE;
}

/* A tile is cut when part of it lies outside what the page shows. Which way it
 * goes on from there, or 0 for a whole one. */
static uint32_t cut_towards(const MpxApp *app, const MpxTouchTarget *t) {
  const MpxRect safe = mpx_layout_for_tier(app->tier).safe_rect;
  if (t->rect.x + t->rect.w > safe.x + safe.w)
    return MPX_BTN_RIGHT;
  if (t->rect.x < safe.x)
    return MPX_BTN_LEFT;
  return t->rect.y + t->rect.h > app->touch.floor ? MPX_BTN_DOWN : 0u;
}

/* Focus on what is under the pointer, if it can take focus as it is: nothing
 * scrolls, opens or changes because the pointer passed over it. */
static bool aim(MpxApp *app) {
  if (app->screen == MPX_SCREEN_PLAYER && app->panel_depth == 0u &&
      app->player_failed == MPX_FAILURE_NONE) {
    if (app->hud == MPX_HUD_HIDDEN)
      app->hud = MPX_HUD_BAR;
    app->hud_until_ms = app->now_ms + POINTER_HUD_MS;
  }
  const MpxTouchTarget *t =
      target_at(&app->touch, app->pointer.x, app->pointer.y);
  if (t == NULL)
    return false;
  app->on_song = t->kind == MPX_TOUCH_SONG;
  switch (t->kind) {
  case MPX_TOUCH_TILE:
    if (t->index >= t->list->total || cut_towards(app, t) != 0u)
      return false;
    t->list->focus = t->index;
    if (t->row >= 0)
      app->row = (uint8_t)t->row;
    return true;
  case MPX_TOUCH_CELL:
  case MPX_TOUCH_KEY:
  case MPX_TOUCH_MENU:
  case MPX_TOUCH_PANEL:
  case MPX_TOUCH_GUIDE:
    (void)focus_on(app, t, app->pointer.x);
    return true;
  case MPX_TOUCH_PROMPT:
    if (app->hud >= MPX_HUD_BUTTONS)
      app->hud = MPX_HUD_BAR;
    (void)focus_on(app, t, app->pointer.x);
    return true;
  case MPX_TOUCH_HUD:
    if (t->press == 0u || app->hud >= MPX_HUD_EPISODES)
      return false;
    (void)focus_on(app, t, app->pointer.x);
    return true;
  case MPX_TOUCH_SONG:
    return true;
  case MPX_TOUCH_PRESS:
  case MPX_TOUCH_TAB:
  case MPX_TOUCH_RAIL:
  case MPX_TOUCH_LETTER:
  case MPX_TOUCH_SEEK:
    break;
  }
  return false;
}

/* The row at the pointer's height, seen from the side it went out of. */
static const MpxTouchTarget *row_beside(const MpxApp *app, bool right) {
  const MpxRect safe = mpx_layout_for_tier(app->tier).safe_rect;
  const int16_t inward = right ? -1 : 1;
  int16_t x = right ? (int16_t)(safe.x + safe.w - 1) : safe.x;
  for (; x >= safe.x && x < safe.x + safe.w; x = (int16_t)(x + 8 * inward)) {
    const MpxTouchTarget *t = target_at(&app->touch, x, app->pointer.y);
    if (t != NULL && (t->kind == MPX_TOUCH_TILE || t->kind == MPX_TOUCH_GUIDE))
      return t;
  }
  return NULL;
}

/* Where the list goes on from the pointer: past an edge of the page, or on a
 * tile that is cut off there. */
static uint32_t edge_at(MpxApp *app) {
  const MpxPointer *p = &app->pointer;
  const MpxRect safe = mpx_layout_for_tier(app->tier).safe_rect;
  const bool sheet = app->panel_depth > 0u || app->menu_open;
  const bool typing = app->screen == MPX_SCREEN_SEARCH && app->row == 0u;
  if (!sheet && (typing || app->screen == MPX_SCREEN_PIN_AUTH ||
                 app->screen == MPX_SCREEN_REACH ||
                 app->screen == MPX_SCREEN_ROOM ||
                 (app->screen == MPX_SCREEN_PLAYER &&
                  app->hud < MPX_HUD_EPISODES)))
    return 0u;
  if (p->y < safe.y || p->y >= safe.y + safe.h)
    return app->screen == MPX_SCREEN_PLAYER && !sheet ? 0u
           : p->y < safe.y                            ? MPX_BTN_UP
                                                      : MPX_BTN_DOWN;
  if (sheet)
    return 0u;
  const bool right = p->x >= safe.x + safe.w;
  if (right || p->x < safe.x) {
    const MpxTouchTarget *t = row_beside(app, right);
    if (t == NULL || (t->kind == MPX_TOUCH_TILE && t->list == &app->grid.list))
      return 0u;
    if (t->row >= 0)
      app->row = (uint8_t)t->row;
    return right ? MPX_BTN_RIGHT : MPX_BTN_LEFT;
  }
  const MpxTouchTarget *t = target_at(&app->touch, p->x, p->y);
  if (t == NULL || t->kind != MPX_TOUCH_TILE)
    return 0u;
  const uint32_t towards = cut_towards(app, t);
  if (towards != 0u && t->row >= 0)
    app->row = (uint8_t)t->row;
  return towards;
}

/* One step at a time, slow enough to stop at the right one. */
static uint32_t edge_step(MpxApp *app, uint64_t now_ms) {
  MpxPointer *p = &app->pointer;
  const uint32_t edge = edge_at(app);
  if (edge != p->edge) {
    p->edge = edge;
    p->edge_ms = now_ms + EDGE_FIRST_MS;
    return 0u;
  }
  if (edge == 0u || now_ms < p->edge_ms)
    return 0u;
  p->edge_ms = now_ms + EDGE_NEXT_MS;
  return edge;
}

static void pointer_from(MpxPointer *p, uint64_t now_ms) {
  p->tracked = true;
  p->from_x = p->x;
  p->from_y = p->y;
  p->moved_ms = now_ms;
}

uint32_t mpx_pointer_follow(MpxApp *app, const MpxInputState *input,
                            uint64_t now_ms, bool aims) {
  MpxPointer *p = &app->pointer;
  if (((input->buttons_held | input->buttons_pressed) & arrows) != 0u) {
    p->shown = p->tracked = false;
    p->edge = 0u;
  }
  if (!input->pointing) {
    p->tracked = false;
    if (p->shown && now_ms - p->seen_ms > POINTER_LOST_MS)
      p->shown = false;
    return 0u;
  }
  p->seen_ms = now_ms;
  p->x = input->pointer_x;
  p->y = input->pointer_y;
  if (!p->tracked) {
    pointer_from(p, now_ms);
    return 0u;
  }
  const int32_t height = mpx_layout_for_tier(app->tier).viewport.h;
  const int32_t dx = p->x - p->from_x, dy = p->y - p->from_y;
  const int32_t least = p->shown          ? POINTER_STEP
                        : film_only(app) ? POINTER_WAKE_FILM
                                         : POINTER_WAKE;
  const int32_t far = least * height / 1000;
  const bool moved = dx * dx + dy * dy >= far * far;
  if (moved && (aims || !p->shown)) {
    p->shown = true;
    pointer_from(p, now_ms);
    if (aims)
      p->on_focus = aim(app);
  } else if (!p->shown) {
    if (now_ms - p->moved_ms > POINTER_SWING_MS)
      pointer_from(p, now_ms);
  } else if (!moved && p->edge == 0u &&
             now_ms - p->moved_ms > POINTER_REST_MS) {
    p->shown = false;
    pointer_from(p, now_ms);
  }
  return p->shown && aims ? edge_step(app, now_ms) : 0u;
}

uint32_t mpx_pointer_take(MpxApp *app, uint32_t pressed) {
  const MpxPointer *p = &app->pointer;
  /* A presses what is lit up, even if the page has moved a little under the
   * pointer since: a button grows when it takes focus. */
  if (!p->shown || p->on_focus || (pressed & MPX_BTN_ACCEPT) == 0u)
    return pressed;
  const MpxTouchTarget *t = target_at(&app->touch, p->x, p->y);
  const bool picture = app->screen == MPX_SCREEN_PLAYER &&
                       app->panel_depth == 0u &&
                       (t == NULL || (t->kind == MPX_TOUCH_HUD && t->press == 0u));
  if (picture) /* As without a pointer: it pauses. */
    return pressed;
  app->touch.tap = MPX_TAP_SHORT;
  app->touch.tap_x = p->x;
  app->touch.tap_y = p->y;
  return pressed & ~(uint32_t)MPX_BTN_ACCEPT;
}

void mpx_pointer_draw(MpxUi *ui) {
  const MpxPointer *p = &ui->app->pointer;
  if (!p->shown || ui->status != MPX_OK)
    return;
  const int16_t size = (int16_t)((ui->vp.h * POINTER_SIZE / 1000 + 3) & ~3);
  ui->status = mpx_draw_pointer(ui->list, p->x, p->y, size,
                                MPX_COLOR_TEXT_PRIMARY_RGBA8,
                                MPX_COLOR_CANVAS_RGBA8, 31u);
}

size_t mpx_pointer_first(const MpxApp *app, uint16_t *kept, size_t derived,
                         size_t focus, size_t fit, size_t n) {
  size_t first = derived;
  if (app->pointer.shown) {
    first = *kept;
    if (focus < first)
      first = focus;
    else if (focus >= first + fit)
      first = focus + 1u - fit;
    if (first + fit > n)
      first = n > fit ? n - fit : 0u;
  }
  *kept = (uint16_t)first;
  return first;
}
