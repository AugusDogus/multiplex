#ifndef MPX_RUNNER_IDLE_H
#define MPX_RUNNER_IDLE_H

/* Drawing, and what goes on while a request waits. Part of ../console_app.h. */

#include "media.h"

static inline void mpx_console_draw(MpxConsoleAppState *s) {
  MpxPlatformHal *hal = s->hal;
  MpxRect vp;
  if (hal->gfx.begin_frame(hal->gfx.ctx, &vp) != MPX_OK) {
    return;
  }
  const MpxMediaPlayer *player = s->player;
  s->app.perf.buffer_health_ms =
      player->segment_end_ms > player->position_ms &&
              player->state != MPX_PLAYER_IDLE
          ? (uint32_t)(player->segment_end_ms - player->position_ms)
          : 0u;
  if (mpx_app_render(&s->app, &s->drawlist, s->frame_time_us) == MPX_OK) {
    (void)hal->gfx.submit_drawlist(hal->gfx.ctx, &s->drawlist);
  }
  (void)hal->gfx.end_frame(hal->gfx.ctx);
}

/* The last Home with its pictures, as far as this console could keep them. */
static inline void mpx_console_show_kept(MpxConsoleAppState *s) {
  if (!s->app.home_shown) {
    return;
  }
  (void)mpx_app_tick(&s->app, NULL, s->now_ms);
  mpx_console_draw(s); /* Which also says what pictures it needs. */
  if (mpx_artwork_put_kept(&s->artwork, &s->app, &s->hal->gfx, &s->hal->storage,
                           s->plex_io, sizeof(s->plex_io))) {
    mpx_console_draw(s);
  }
}

/* One look at the controller while a request waits. The answer still belongs
 * to the frame that asked, so a seek is kept for the next one. */
static inline void mpx_console_idle_tick(MpxConsoleAppState *s,
                                         const MpxInputState *input,
                                         uint64_t now_ms) {
  MpxApp *app = &s->app;
  const bool seek = app->player_seek;
  (void)mpx_app_tick(app, input, now_ms);
  if (app->player_seek && mpx_app_playing(app)) {
    s->late_seek = true;
    s->late_seek_ms = app->player_pos_ms;
    memcpy(s->late_seek_key, app->playing.rating_key,
           sizeof(s->late_seek_key));
  }
  app->player_seek = seek;
}

/* Plays what is already buffered, while another request waits or a picture is
 * decoded. It stops short of the segment's end, where the player would need the
 * network itself. */
static inline void mpx_console_play_until(MpxConsoleAppState *s,
                                          uint64_t now_ms) {
  MpxMediaPlayer *player = s->player;
  if ((s->wait != MPX_CONSOLE_WAIT_NONE && !s->wait_plays) ||
      s->playing_key[0] == '\0' || s->stall_end_ms != 0u ||
      player->state != MPX_PLAYER_PLAYING || s->app.player_paused ||
      player->playlist_url[0] == '\0' || now_ms <= s->now_ms) {
    return;
  }
  const uint64_t left = player->segment_end_ms > player->position_ms
                            ? player->segment_end_ms - player->position_ms - 1u
                            : 0u;
  uint64_t step = now_ms - s->now_ms;
  step = step > MPX_CONSOLE_MAX_STEP_MS ? MPX_CONSOLE_MAX_STEP_MS : step;
  const uint64_t most = left * 1000u / mpx_player_pace(player);
  step = step > most ? most : step;
  /* A failure shows again on the next frame, which handles it. */
  if (step > 0u) {
    (void)(s->hooks.step_media != NULL
               ? s->hooks.step_media(s->hooks.ctx, (uint32_t)step)
               : mpx_player_step(player, (uint32_t)step));
  }
  if (!s->late_seek && mpx_app_playing(&s->app)) {
    s->app.player_pos_ms = player->position_ms;
  }
  s->now_ms = now_ms;
}

static inline void mpx_console_play_on(void *ctx) {
  MpxConsoleAppState *s = ctx;
  mpx_console_play_until(
      s, (mpx_console_time_us(s) - s->clock_origin_us) / UINT64_C(1000));
}

/* The viewer has gone on from the card to something else. Before there is one, a
 * panel over the page waits along with it. */
static inline bool mpx_console_reach_paused(const MpxConsoleAppState *s) {
  return s->app.screen == MPX_SCREEN_REACH && s->app.panel_depth > 0u;
}
static inline bool mpx_console_reach_left(const MpxConsoleAppState *s) {
  return mpx_console_reach_paused(s) || s->app.request.kind != MPX_REQUEST_NONE;
}

/* Runs while a request waits, so that nothing ever freezes. */
static inline MpxStatus mpx_console_idle(void *ctx) {
  MpxConsoleAppState *s = ctx;
  const uint64_t now_us = mpx_console_time_us(s);
  const uint64_t now_ms = (now_us - s->clock_origin_us) / UINT64_C(1000);
  if (now_ms < s->idle_poll_ms) {
    return MPX_OK;
  }
  /* Often enough that no tap falls between two looks. */
  const bool film = s->wait_plays && mpx_console_shows_film(s);
  s->idle_poll_ms =
      now_ms + (film ? MPX_CONSOLE_IDLE_FILM_MS : MPX_CONSOLE_IDLE_FRAME_MS);
  MpxInputState input = {0};
  if (s->hal->input.poll == NULL ||
      s->hal->input.poll(s->hal->input.ctx, &input) != MPX_OK) {
    input = (MpxInputState){0};
  }
  if (s->wait == MPX_CONSOLE_WAIT_QUEUE) {
    if (input.buttons_pressed != 0u &&
        s->queued_count < MPX_CONSOLE_QUEUED_PRESSES) {
      s->queued_presses[s->queued_count++] = input.buttons_pressed;
    }
    mpx_app_touch(&s->app, &input, now_ms);
    s->app.now_ms = now_ms;
  } else {
    mpx_console_idle_tick(s, &input, now_ms);
  }
  if (s->wait == MPX_CONSOLE_WAIT_MEDIA && !s->wait_plays &&
      s->playing_key[0] != '\0' && mpx_app_playing(&s->app) &&
      now_ms - s->wait_since_ms >= MPX_CONSOLE_LATE_MS) {
    s->app.player_late = true;
  }
  /* What was just asked for waits for this request, or calls it off. */
  const bool change = mpx_console_wants_change(s);
  if (change) {
    s->app.player_waiting = true;
  }
  if (s->wait_plays) {
    mpx_console_play_until(s, now_ms);
    s->last_frame_us = now_us;
  }
  /* Some consoles draw with the CPU. The answer comes first there: unless a
   * button was pressed or a film plays on, drawing takes a third of the wait
   * at most. */
  if (now_ms >= s->idle_draw_ms || input.buttons_pressed != 0u ||
      input.touching || s->app.pointer.shown) {
    mpx_console_draw(s);
    const uint64_t done_ms =
        (mpx_console_time_us(s) - s->clock_origin_us) / UINT64_C(1000);
    uint64_t rest_ms = 2u * (done_ms - now_ms);
    if (film && rest_ms > MPX_CONSOLE_IDLE_FILM_MS) {
      rest_ms = MPX_CONSOLE_IDLE_FILM_MS;
    }
    s->idle_draw_ms = done_ms + rest_ms;
  }
  const bool left =
      (s->wait == MPX_CONSOLE_WAIT_REACH &&
       (mpx_console_reach_left(s) || s->app.reach.again)) ||
      (s->wait == MPX_CONSOLE_WAIT_PAGE &&
       mpx_app_page_key(&s->app) != s->wait_page) ||
      (s->wait == MPX_CONSOLE_WAIT_MEDIA &&
       (!mpx_console_still_wants(s, s->wait_media) ||
        (s->wait_segment && change)));
  return left ? MPX_ERR_CANCELLED : MPX_OK;
}

/* When a song or a film ends by itself, its last sound is still on its way to
 * the speakers. The server has been told by now, so there may be little left to
 * wait for. */
static inline void mpx_console_hear_out(void *ctx) {
  MpxConsoleAppState *s = ctx;
  const MpxAudioHal *audio = &s->hal->audio;
  const uint64_t until_us = mpx_console_time_us(s) +
                            (uint64_t)MPX_CONSOLE_HEAR_OUT_MS * 1000u;
  while (audio->drain != NULL && audio->drain(audio->ctx) &&
         mpx_console_time_us(s) < until_us) {
    (void)mpx_console_idle(s);
  }
}

#endif
