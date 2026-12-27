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
  if (app != NULL && input != NULL)
    mpx_touch_follow(app, input, now_ms);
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
