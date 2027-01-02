#ifndef MPX_CONSOLE_APP_H
#define MPX_CONSOLE_APP_H

/*
 * Shared zero-malloc live app runner for every console, GameCube and Wii
 * included. Include from exactly one translation unit (the console main.c, or
 * gx_app.c). The run loop uses the static mpx_console_state; host tests may
 * drive several MpxConsoleAppState instances through start/frame/finish
 * directly.
 *
 * Boot: [Mbed TLS onto net_ctx->tls_ops] -> GET /identity (no token) -> load
 * the server-bound token -> Home. No token, or a 401, asks for a PIN. The
 * offline catalog appears only when no server answers.
 * Frame: input -> app tick -> one loader step (mpx_loader.h) -> playback and
 * /:/timeline -> Watch Together -> one artwork upload -> render -> MPX_PERF
 * every 60 frames. While a request waits, the idle hook keeps the interface
 * running: it draws, takes presses, and plays on through what is buffered. A
 * press that leaves the page calls off what was loading for it.
 *
 * Endpoints are compile-time expressions (MPX_PLEX_SERVER_URL,
 * MPX_PLEX_AUTH_URL, MPX_PLEX_TOGETHER_URL, MPX_PLEX_SYNCPLAY_URL) or the
 * server_url_opt argument. A custom MPX_PLEX_AUTH_URL is treated as a local
 * emulator, so Together and SyncPlay default to the same origin. On POSIX the
 * MPX_PLEX_AUTH_URL, MPX_PLEX_TOGETHER_URL and MPX_PLEX_SYNCPLAY_URL
 * environment variables override them at runtime. Without a server URL the runner authenticates by
 * PIN and discovers a server via plex.tv. With MPX_ENABLE_TLS, POSIX hosts
 * trust the system CA bundle and other targets the embedded roots in
 * mpx_ca_bundle.h; on POSIX MPX_CONSOLE_CA_PEM (inline PEM) or
 * MPX_CONSOLE_CA_FILE (path) replaces them. MPX_CONSOLE_EXTERNAL_TLS means the
 * platform attaches its own.
 * Define MPX_CONSOLE_STEADY_HEIGHT where the best quality is more than the
 * console can play steadily. Playback then starts with the best one of at most
 * that many lines. Someone may still pick a better one.
 * Define MPX_CONSOLE_APP_MAX_FRAMES to bound the loop for host smoke tests.
 * POSIX targets must define _POSIX_C_SOURCE before their first include.
 */
#include "runner/state.h"
#include "runner/tls.h"
#include "runner/connect.h"
#include "runner/media.h"
#include "runner/room.h"
#include "runner/idle.h"
#include "runner/browse.h"
#include "runner/away.h"

/* Minutes between the console's own clock and UTC, for the guide. A POSIX
 * host knows its zone. A console's RTC is set to local time, so the difference
 * from the server's clock is the zone. */
static inline void mpx_console_find_zone(MpxConsoleAppState *s) {
  const uint32_t unix_s = mpx_app_unix_s(&s->app);
  if (s->has_utc_offset || unix_s == 0u) {
    return;
  }
  s->has_utc_offset = true;
  int64_t minutes = 0;
#if defined(MPX_CONSOLE_POSIX) && !defined(__DREAMCAST__)
  time_t now = (time_t)unix_s;
  struct tm local, utc;
  if (localtime_r(&now, &local) != NULL && gmtime_r(&now, &utc) != NULL) {
    minutes = (local.tm_hour - utc.tm_hour) * 60 + local.tm_min - utc.tm_min;
    int days = local.tm_year != utc.tm_year ? local.tm_year - utc.tm_year
                                            : local.tm_yday - utc.tm_yday;
    minutes += (int64_t)days * 1440;
  }
#elif defined(__GAMECUBE__) || defined(__WII__) || defined(__DREAMCAST__)
  int64_t behind = (int64_t)time(NULL) - (int64_t)unix_s;
  /* Zones are whole quarter hours, at most 14 hours away. Anything else is a
   * clock nobody set. */
  minutes = (behind + (behind < 0 ? -450 : 450)) / 900 * 15;
  if (minutes < -14 * 60 || minutes > 14 * 60) {
    minutes = 0;
  }
#endif
  s->app.utc_offset_min = (int32_t)minutes;
}

static inline void mpx_console_tick(MpxConsoleAppState *s,
                                    MpxInputState input) {
  /* One press a frame, in the order they came. */
  if (s->queued_count > 0u) {
    const uint32_t oldest = s->queued_presses[0];
    --s->queued_count;
    memmove(&s->queued_presses[0], &s->queued_presses[1],
            s->queued_count * sizeof(s->queued_presses[0]));
    if (input.buttons_pressed != 0u) {
      s->queued_presses[s->queued_count++] = input.buttons_pressed;
    }
    input.buttons_pressed = oldest;
  }
  (void)mpx_app_tick(&s->app, &input, s->now_ms);
  if (s->late_seek) {
    s->late_seek = false;
    if (mpx_app_playing(&s->app) && !s->app.player_seek &&
        !strcmp(s->late_seek_key, s->app.playing.rating_key)) {
      s->app.player_pos_ms = s->late_seek_ms;
      s->app.player_seek = true;
    }
  }
  if (s->link != MPX_CONSOLE_LINK_PIN) {
    return;
  }
  if (s->app.new_code) {
    s->app.new_code = false;
    const MpxStatus st = mpx_console_request_pin(s);
    if (st != MPX_OK) {
      printf("MPX_PLEX keeping_previous_pin\n");
      mpx_console_explain(s, st, "The code on screen still works.",
                          MPX_VIEWER_TRIES);
    }
  } else if (s->now_ms >= s->next_pin_ms) {
    s->next_pin_ms = s->now_ms + MPX_CONSOLE_PIN_POLL_MS;
    mpx_console_poll_pin(s);
  }
}

/* Frees TLS. Call after the HAL shut down its socket context. */
static inline void mpx_console_app_release(MpxConsoleAppState *s) {
#ifdef MPX_CONSOLE_TLS
  if (s->tls_ready) {
    mpx_tls_mbedtls_free(&s->tls);
    s->tls_ready = false;
  }
#else
  (void)s;
#endif
}

static inline bool mpx_console_read_saved(const MpxStorageHal *storage,
                                          MpxConsoleSaved *out) {
  char text[sizeof(MpxConsoleSaved)];
  size_t len = 0u;
  *out = (MpxConsoleSaved){0};
  if (storage->read_blob == NULL ||
      storage->read_blob(storage->ctx, MPX_KV_LAST_SERVER_KEY, (uint8_t *)text,
                         sizeof(text) - 1u, &len) != MPX_OK ||
      len >= sizeof(text)) {
    return false;
  }
  text[len] = '\0';
  char *const lines[] = {out->url, out->machine, out->server, out->profile,
                         out->network};
  const size_t caps[] = {sizeof(out->url), sizeof(out->machine),
                         sizeof(out->server), sizeof(out->profile),
                         sizeof(out->network)};
  const char *at = text;
  for (size_t i = 0u; i < sizeof(lines) / sizeof(lines[0]); ++i) {
    const size_t n = strcspn(at, "\n");
    if (n >= caps[i]) {
      return false;
    }
    memcpy(lines[i], at, n);
    at += n + (at[n] != '\0' ? 1u : 0u);
  }
  return out->url[0] != '\0';
}

static inline void mpx_console_read_settings(MpxConsoleAppState *s) {
  const MpxStorageHal *storage = &s->hal->storage;
  char text[MPX_KV_VALUE_MAX + 1];
  size_t len = 0u;
  if (storage->read_blob != NULL &&
      storage->read_blob(storage->ctx, MPX_KV_SETTINGS_KEY, (uint8_t *)text,
                         sizeof(text) - 1u, &len) == MPX_OK) {
    text[len] = '\0';
    mpx_settings_read(&s->app, text);
  }
}

/* Takes up the sign-in that is stored for this server. Nothing is asked of the
 * network for that. */
static inline bool mpx_console_resume(MpxConsoleAppState *s,
                                      const MpxConsoleSaved *saved) {
  if (saved->machine[0] == '\0' ||
      mpx_plex_set_endpoints(&s->plex, s->auth_url, saved->url,
                             s->syncplay_url) != MPX_OK) {
    return false;
  }
  memcpy(s->plex.machine_id, saved->machine, sizeof(s->plex.machine_id));
  const MpxStatus loaded = mpx_plex_load_token(&s->plex);
  printf("MPX_PLEX credentials_load=%d\n", (int)loaded);
  if (loaded != MPX_OK) {
    return false;
  }
  s->saved = *saved;
  if (saved->network[0] != '\0') {
    s->plex.server_local = !strcmp(saved->network, "local");
  }
  memcpy(s->plex.server_name, saved->server, sizeof(s->plex.server_name));
  memcpy(s->app.server_name, saved->server, sizeof(s->app.server_name));
  memcpy(s->app.profile_name, saved->profile, sizeof(s->app.profile_name));
  mpx_console_read_menu(s);
  mpx_console_read_home(s);
  s->app.reach = (MpxReach){.trying = true, .since_ms = s->now_ms};
  mpx_console_set_link(s, MPX_CONSOLE_LINK_WAITING);
  s->reach_tries = 0u;
  /* Home as it was, or taking shape until the server answers. */
  (void)mpx_app_set_screen(&s->app, MPX_SCREEN_HOME);
  mpx_console_show_kept(s);
  return true;
}

static inline bool mpx_console_known(const MpxConsoleAppState *s,
                                     MpxConsoleSaved *saved) {
  return mpx_console_read_saved(&s->hal->storage, saved) &&
         (s->uses_discovery || !strcmp(saved->url, s->plex.server_base_url));
}

/* The first connection without a sign-in that can be taken up, once the network is
 * there. */
static inline void mpx_console_begin(MpxConsoleAppState *s) {
  MpxConsoleSaved saved;
  const bool known = mpx_console_known(s, &saved);
  MpxStatus st = MPX_OK;
  s->begun = true;
  if (known && s->uses_discovery && saved.machine[0] == '\0' &&
      mpx_plex_set_endpoints(&s->plex, s->auth_url, saved.url,
                             s->syncplay_url) == MPX_OK) {
    /* Stored before the machine's name was: only the server can tell it. */
    s->uses_discovery = false;
    s->app.screen = MPX_SCREEN_HOME;
    st = mpx_console_connect(s);
    s->uses_discovery = true;
    s->queued_count = 0u;
    if (st == MPX_OK) {
      s->discover_after_pin = s->link == MPX_CONSOLE_LINK_PIN;
      return;
    }
  }
  if (known && s->uses_discovery) {
    st = mpx_plex_set_endpoints(&s->plex, s->auth_url, s->auth_url,
                                s->syncplay_url);
  }
  /* Something to look at while the server answers: Home taking shape where one
   * is known, else the sign-in page, which needs a code first. */
  s->app.screen = s->uses_discovery ? MPX_SCREEN_PIN_AUTH : MPX_SCREEN_HOME;
  if (st == MPX_OK) {
    st = mpx_console_connect(s);
  }
  s->queued_count = 0u;
  if (st != MPX_OK) {
    mpx_console_go_offline(s, st);
  }
}

/* Initializes the app, attaches TLS (MPX_ENABLE_TLS) and connects. With a
 * stored sign-in a server that does not answer is waited for. Without one, or
 * without a network, a page says what is missing until there is a code. Invalid
 * configuration fails early.
 *
 * Without a configured server one is found through plex.tv after a PIN. */
static inline MpxStatus
mpx_console_app_start(MpxConsoleAppState *s, MpxPlatformHal *hal,
                      MpxMediaPlayer *player, MpxSockNetContext *net_ctx,
                      const MpxAppConfig *cfg, const char *server_url_opt) {
  MpxConsoleHooks hooks = s != NULL ? s->hooks : (MpxConsoleHooks){0};
  if (s == NULL || hal == NULL || player == NULL || net_ctx == NULL ||
      cfg == NULL || hal->media.ctx != player || hal->net.ctx != net_ctx) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(s, 0, sizeof(*s));
  s->hooks = hooks; /* Set by the platform before starting. */
  s->player = player;
  s->sockets = net_ctx;
  player->hear_out = mpx_console_hear_out;
  player->hear_out_ctx = s;
  player->play_on = mpx_console_play_on;
  player->play_on_ctx = s;
  s->hal = hal;
  MpxStatus st = mpx_app_init(&s->app, cfg, 0u);
  s->app.system_dims = hooks.system_dims;
  s->app.known = (MpxKnown){.rows = s->known_rows,
                            .row_cap = MPX_CONSOLE_KNOWN_ROWS,
                            .pages = s->known_pages,
                            .page_cap = MPX_CONSOLE_KNOWN_PAGES};
  if (hooks.quality_count > 0u) {
    mpx_app_set_qualities(&s->app, hooks.qualities, hooks.quality_count);
  }
#ifdef MPX_CONSOLE_STEADY_HEIGHT
  while (s->app.quality + 1u < s->app.quality_count &&
         mpx_app_quality(&s->app).h > MPX_CONSOLE_STEADY_HEIGHT) {
    s->app.quality++;
  }
#endif
  s->app.settings.quality_home = s->app.settings.quality_away = s->app.quality;
  s->app.language = mpx_language_of(hooks.language);
  mpx_console_read_settings(s);
  mpx_console_read_places(s);
  mpx_console_read_recents(s);
  if (st == MPX_OK) {
    st = mpx_console_configure(s, hal, cfg, server_url_opt);
  }
  if (st != MPX_OK) {
    return st;
  }
#ifdef MPX_CONSOLE_TLS
  (void)mpx_console_attach_tls(s, net_ctx);
#endif
  s->clock_origin_us = s->last_frame_us = mpx_console_time_us(s);
  MpxConsoleSaved saved;
  if (mpx_console_known(s, &saved) && mpx_console_resume(s, &saved)) {
    s->begun = true;
    if (mpx_console_network_up(s)) {
      mpx_console_reach(s);
    }
    s->queued_count = 0u;
  } else if (mpx_console_network_up(s)) {
    mpx_console_begin(s);
  } else {
    mpx_console_wait_for_code(s);
  }
  return MPX_OK;
}

/* Keeps the server in use for the next boot, once its libraries have said who
 * is signed in. A failed write is not retried: it costs one more PIN. */
static inline void mpx_console_remember_server(MpxConsoleAppState *s) {
  if (s->link != MPX_CONSOLE_LINK_ONLINE ||
      s->app.libraries_load != MPX_LOAD_READY ||
      s->hal->storage.write_blob == NULL) {
    return;
  }
  MpxConsoleSaved now = {0};
  snprintf(now.url, sizeof(now.url), "%s", s->plex.server_base_url);
  snprintf(now.machine, sizeof(now.machine), "%s", s->plex.machine_id);
  snprintf(now.server, sizeof(now.server), "%s", s->app.server_name);
  snprintf(now.profile, sizeof(now.profile), "%s", s->app.profile_name);
  snprintf(now.network, sizeof(now.network), "%s",
           s->plex.server_local ? "local" : "remote");
  if (memcmp(&now, &s->saved, sizeof(now)) == 0) {
    return;
  }
  s->saved = now;
  char text[sizeof(now) + 5u];
  const int n = snprintf(text, sizeof(text), "%s\n%s\n%s\n%s\n%s", now.url,
                         now.machine, now.server, now.profile, now.network);
  MpxStatus st = s->hal->storage.write_blob(
      s->hal->storage.ctx, MPX_KV_LAST_SERVER_KEY, (const uint8_t *)text,
      (size_t)n);
  printf("MPX_PLEX last_server_save=%d\n", (int)st);
}

/* Keeps changed settings for the next boot. A memory card takes so long that a
 * film would stutter, so there it waits for a pause or another stream. */
static inline void mpx_console_remember_settings(MpxConsoleAppState *s) {
  const MpxStorageHal *storage = &s->hal->storage;
  MpxApp *app = &s->app;
  if (!app->settings_changed || mpx_console_film_moves(app) ||
      storage->write_blob == NULL) {
    return;
  }
  app->settings_changed = false;
  char text[MPX_SETTINGS_TEXT];
  const size_t len = mpx_settings_write(app, text);
  const MpxStatus st = storage->write_blob(
      storage->ctx, MPX_KV_SETTINGS_KEY, (const uint8_t *)text, len);
  printf("MPX_SETTINGS save=%d\n", (int)st);
  if (st != MPX_OK) {
    mpx_app_say(app, "Your settings could not be saved. They stay until this "
                     "console is switched off.");
  }
}

static inline void mpx_console_app_frame(MpxConsoleAppState *s,
                                         MpxPlatformHal *hal,
                                         const MpxAppConfig *cfg,
                                         MpxInputState input, uint64_t now_us) {
  (void)cfg; /* Kept for entry-point compatibility. */
  s->hal = hal;
  uint64_t elapsed_us =
      now_us > s->last_frame_us ? now_us - s->last_frame_us : 0u;
  s->last_frame_us = now_us > s->last_frame_us ? now_us : s->last_frame_us;
  s->frame_time_us =
      elapsed_us > UINT32_MAX ? UINT32_MAX : (uint32_t)elapsed_us;
  uint64_t now_ms = (s->last_frame_us - s->clock_origin_us) / UINT64_C(1000);
  uint64_t delta_ms = now_ms - s->now_ms;
  s->now_ms = now_ms;
  uint32_t step_ms = delta_ms > MPX_CONSOLE_MAX_STEP_MS
                         ? (uint32_t)MPX_CONSOLE_MAX_STEP_MS
                         : (uint32_t)delta_ms;

  mpx_console_tick(s, input);
  if (s->link == MPX_CONSOLE_LINK_OFFLINE && mpx_console_network_up(s)) {
    if (s->begun) {
      mpx_console_retry_offline(s);
    } else {
      mpx_console_begin(s);
    }
  }
  if (s->link == MPX_CONSOLE_LINK_WAITING) {
    mpx_console_keep_reaching(s);
  }
  mpx_console_remember_server(s);
  mpx_console_remember_settings(s);
  if (s->link == MPX_CONSOLE_LINK_ONLINE) {
    mpx_console_update_media(s, &hal->media, step_ms);
  }
  if (s->link == MPX_CONSOLE_LINK_ONLINE) {
    mpx_console_update_room(s, &hal->media);
  }
  if (s->link == MPX_CONSOLE_LINK_ONLINE) {
    mpx_console_look_for_server(s);
    mpx_console_go_on(s);
    if (!mpx_console_tell_place(s)) {
      mpx_console_browse(s);
      mpx_console_find_zone(s);
    }
  }
  mpx_console_remember_places(s);
  mpx_console_remember_viewer(s);
  mpx_console_retry_stop(s, false);
  mpx_console_draw(s);
  char perf_buf[384];
  if (s->app.perf.frame_index % 60u == 0u &&
      mpx_app_format_perf_json(&s->app, perf_buf, sizeof(perf_buf), NULL) ==
          MPX_OK) {
    printf("%s\n", perf_buf);
  }
}

/* Stops media (retrying a failed transcode stop once more) and hangs up in the
 * room, whose seat the viewer keeps. Call before the HAL shuts down its network stack. */
static inline void mpx_console_app_finish(MpxConsoleAppState *s,
                                          MpxPlatformHal *hal) {
  if (s->playing_key[0] != '\0') {
    (void)mpx_console_stop_media(s, &hal->media, MPX_OK);
  }
  mpx_console_retry_stop(s, true);
  s->app.player_paused = true; /* No film is left to disturb. */
  mpx_console_remember_settings(s);
  mpx_console_remember_places(s);
  mpx_console_remember_viewer(s);
  mpx_console_close_room(s, false);
  printf("MPX_CONSOLE exit link=%d screen=%d frames=%" PRIu64 "\n",
         (int)s->link, (int)s->app.screen, s->app.perf.frame_index);
}

static inline int mpx_console_app_run(MpxPlatformHal *hal,
                                      MpxMediaPlayer *player,
                                      MpxSockNetContext *net_ctx,
                                      const MpxAppConfig *cfg,
                                      const char *server_url_opt) {
  MpxConsoleAppState *s = &mpx_console_state;
  if (mpx_console_app_start(s, hal, player, net_ctx, cfg, server_url_opt) !=
      MPX_OK) {
    return 1;
  }
#ifdef MPX_CONSOLE_APP_MAX_FRAMES
  for (uint64_t frame = 0u; frame < (uint64_t)(MPX_CONSOLE_APP_MAX_FRAMES);
       ++frame) {
#else
  for (;;) {
#endif
    MpxInputState input = {0};
    if (hal->input.poll(hal->input.ctx, &input) != MPX_OK) {
      memset(&input, 0, sizeof(input));
    }
    mpx_console_app_frame(s, hal, cfg, input, mpx_console_time_us(s));
  }
#ifdef MPX_CONSOLE_APP_MAX_FRAMES
  mpx_console_app_finish(s, hal);
  return 0;
#endif
}

#endif /* MPX_CONSOLE_APP_H */
