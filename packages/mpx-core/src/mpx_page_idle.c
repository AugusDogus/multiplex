#include "mpx_ui.h"

#include <stdio.h>
#include <string.h>

/* A page that nobody looks at. It burns into old televisions and plasmas, so it
 * dims, and later dims further. Behind music only the song stays, and wanders. */

enum {
  DIM_MS = 5 * 60 * 1000,
  DARK_MS = 15 * 60 * 1000,
  FADE_MS = 2000,
  DIM = 0xA0,
  DARK = 0xE0,
  /* From one side to the other and back. They do not divide each other, so the
   * way is a new one for a long time. */
  ACROSS_MS = 110 * 1000,
  DOWN_MS = 74 * 1000,
  /* Of the screen's height, in thousandths: a remote on the table trembles. */
  POINTED = 40
};

/* A film shows as much as it did, however long nobody presses anything. */
static bool film_plays(const MpxApp *app) {
  return app->screen == MPX_SCREEN_PLAYER && !app->player_paused &&
         app->player_failed == MPX_FAILURE_NONE;
}

static uint64_t idle_ms(const MpxApp *app) {
  return app->now_ms > app->used_ms ? app->now_ms - app->used_ms : 0u;
}

static bool points_elsewhere(MpxApp *app, const MpxInputState *input) {
  if (!input->pointing)
    return false;
  const int32_t dx = input->pointer_x - app->idle_x;
  const int32_t dy = input->pointer_y - app->idle_y;
  const int32_t far = POINTED * mpx_layout_for_tier(app->tier).viewport.h / 1000;
  if (dx * dx + dy * dy < far * far)
    return false;
  app->idle_x = input->pointer_x;
  app->idle_y = input->pointer_y;
  return true;
}

void mpx_idle_input(MpxApp *app, MpxInputState *input) {
  const bool pressed =
      (input->buttons_held | input->buttons_pressed) != 0u || input->touching;
  const bool used = points_elsewhere(app, input) || pressed;
  const bool asleep = idle_ms(app) >= DIM_MS;
  if (used || app->system_dims || film_plays(app))
    app->used_ms = app->now_ms;
  if (asleep && pressed)
    app->waking = true;
  if (!app->waking)
    return;
  /* The press that wakes the page does nothing else, for as long as it lasts. */
  app->waking = input->buttons_held != 0u || input->touching;
  input->buttons_held = input->buttons_pressed = 0u;
  input->stick_x = input->stick_y = 0;
  input->touching = false;
}

/* 0 to full, between two moments. */
static uint8_t between(uint64_t now, uint64_t from, uint8_t low, uint8_t high) {
  if (now <= from)
    return low;
  const uint64_t past = now - from;
  return past >= FADE_MS
             ? high
             : (uint8_t)(low + (uint64_t)(high - low) * past / FADE_MS);
}

static void cover_all(MpxUi *ui, uint8_t alpha) {
  const MpxColor c = mpx_ui_alpha(MPX_COLOR_CANVAS_RGBA8, alpha);
  if (alpha > 0u)
    mpx_ui_fade(ui, ui->vp, c, c, c, c);
}

static bool only_song(const MpxApp *app) {
  return app->music_on && !app->player_paused &&
         app->player_failed == MPX_FAILURE_NONE &&
         app->playing.rating_key[0] != '\0';
}

bool mpx_idle_replaces(const MpxApp *app) {
  return only_song(app) && idle_ms(app) >= DIM_MS + FADE_MS;
}

/* There and back again. */
static int16_t wander(uint64_t at_ms, uint32_t round_ms, int32_t room) {
  const uint32_t half = round_ms / 2u, t = (uint32_t)(at_ms % round_ms);
  const uint32_t way = t < half ? t : round_ms - t;
  return room > 0 ? (int16_t)((uint64_t)room * way / half) : 0;
}

static void song(MpxUi *ui, uint64_t shown_ms) {
  const MpxApp *app = ui->app;
  const int16_t size = ui->sd ? 120 : mpx_ui_px(ui, 320);
  const int16_t gap = ui->sd ? 16 : mpx_ui_px(ui, 40);
  const int16_t words = ui->sd ? 250 : mpx_ui_px(ui, 620);
  const int16_t line = mpx_ui_line(ui->font.body);
  const int16_t name = mpx_ui_paragraph_h(ui, words, app->playing.title,
                                          ui->font.title, 2);
  const int16_t x = (int16_t)(
      (ui->safe.x + wander(shown_ms, ACROSS_MS, ui->safe.w - size - gap - words)) &
      ~1);
  /* Not from the top, where the page had its title. */
  int16_t y = (int16_t)((ui->safe.y + wander(shown_ms + DOWN_MS / 4, DOWN_MS,
                                             ui->safe.h - size)) &
                        ~1);
  mpx_ui_cover(ui, (MpxRect){x, y, size, size}, app->playing.thumb);
  const int16_t left = (int16_t)(x + size + gap);
  const int16_t tall = (int16_t)(name + 2 * line + gap / 2);
  y = (int16_t)((y + (size - tall) / 2) & ~1);
  y = (int16_t)((y + mpx_ui_paragraph(ui, (MpxRect){left, y, words, 0},
                                      app->playing.title,
                                      MPX_COLOR_TEXT_SECONDARY_RGBA8,
                                      ui->font.title, 2)) &
                ~1);
  char text[2 * MPX_APP_SUBTITLE_MAX];
  mpx_ui_song_by(&app->playing, text, sizeof(text));
  mpx_ui_text(ui, (MpxRect){left, y, words, line}, text,
              MPX_COLOR_TEXT_TERTIARY_RGBA8, ui->font.body, MPX_ALIGN_LEFT);
  y = (int16_t)((y + line + gap / 2) & ~1);
  char at[24], of[24], both[56];
  const uint32_t dur = (uint32_t)app->player_dur_ms;
  const uint32_t pos = app->player_pos_ms > dur ? dur : (uint32_t)app->player_pos_ms;
  (void)mpx_format_clock(pos, at, sizeof(at));
  (void)mpx_format_clock(dur, of, sizeof(of));
  (void)snprintf(both, sizeof(both), "%s / %s", at, of);
  mpx_ui_text(ui, (MpxRect){left, y, words, line}, both,
              MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.body, MPX_ALIGN_LEFT);
}

void mpx_ui_idle(MpxUi *ui) {
  const MpxApp *app = ui->app;
  const uint64_t idle = idle_ms(app);
  if (idle < DIM_MS)
    return;
  if (!only_song(app)) {
    cover_all(ui, idle < DARK_MS ? between(idle, DIM_MS, 0u, DIM)
                                 : between(idle, DARK_MS, DIM, DARK));
    return;
  }
  if (idle < DIM_MS + FADE_MS) {
    cover_all(ui, between(idle, DIM_MS, 0u, 0xFFu));
    return;
  }
  cover_all(ui, 0xFFu);
  song(ui, idle - DIM_MS - FADE_MS);
  cover_all(ui, idle < DARK_MS
                    ? (uint8_t)(0xFFu - between(idle, DIM_MS + FADE_MS, 0u, 0xFFu))
                    : between(idle, DARK_MS, 0u, DIM));
}
