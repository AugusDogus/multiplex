#ifndef MPX_RUNNER_CONNECT_H
#define MPX_RUNNER_CONNECT_H

/* Signing in, finding the server, and what is said when neither works. Part of
 * ../console_app.h. */

#include "state.h"

static inline MpxStatus mpx_console_idle(void *ctx);

/* Consoles with a decoder run it when they draw the player. */
static inline bool mpx_console_shows_film(const MpxConsoleAppState *s) {
  return s->hooks.decoder_status != NULL && s->playing_key[0] != '\0' &&
         s->app.screen == MPX_SCREEN_PLAYER;
}

static inline void mpx_console_wait(MpxConsoleAppState *s, MpxConsoleWait wait) {
  s->wait = wait;
  s->wait_plays = s->wait_segment = false;
  s->wait_page = mpx_app_page_key(&s->app);
  s->wait_since_ms = s->app.now_ms;
  const uint64_t rest_ms = mpx_console_shows_film(s)
                               ? MPX_CONSOLE_IDLE_FRAME_MS
                               : MPX_CONSOLE_IDLE_PLAYING_MS;
  if (s->player != NULL && s->player->state == MPX_PLAYER_PLAYING &&
      s->idle_draw_ms < s->app.now_ms + rest_ms) {
    s->idle_draw_ms = s->app.now_ms + rest_ms;
  }
  mpx_sock_set_idle(wait != MPX_CONSOLE_WAIT_NONE ? mpx_console_idle : NULL,
                    wait != MPX_CONSOLE_WAIT_NONE ? s : NULL);
}

static inline void mpx_console_timeout(MpxConsoleAppState *s, uint32_t ms) {
  const MpxNetHal *net = &s->hal->net;
  if (net->set_timeout != NULL) {
    net->set_timeout(net->ctx, ms);
  }
}

static inline void mpx_console_set_link(MpxConsoleAppState *s,
                                        MpxConsoleLink link) {
  s->link = link;
  s->app.reach.waiting = link == MPX_CONSOLE_LINK_WAITING;
  s->app.reach.nobody = link == MPX_CONSOLE_LINK_OFFLINE;
}

/* Nobody is signed in any more, or yet: what the menu and Home listed was theirs,
 * and so are the pictures. */
static inline void mpx_console_forget_home(MpxConsoleAppState *s) {
  static const char *const keys[] = {MPX_KV_MENU_KEY, MPX_KV_HOME_KEY,
                                     MPX_KV_HOME_NEXT_KEY};
  const MpxStorageHal *storage = &s->hal->storage;
  MpxApp *app = &s->app;
  bool any = false;
  app->menu_changed = app->home_changed = app->home_shown = false;
  app->home_count = 0u;
  mpx_known_forget(app);
  if (storage->together != NULL) {
    (void)storage->together(storage->ctx, true);
  }
  for (size_t i = 0u; i < 3u && storage->delete_blob != NULL; ++i) {
    any |= storage->delete_blob(storage->ctx, keys[i]) == MPX_OK;
  }
  if (storage->together != NULL) {
    (void)storage->together(storage->ctx, false);
  }
  if (any) {
    mpx_artwork_forget(storage);
  }
}

static inline MpxStatus mpx_console_request_pin(MpxConsoleAppState *s) {
  mpx_console_forget_home(s);
  mpx_console_wait(s, MPX_CONSOLE_WAIT_QUEUE);
  MpxStatus st = mpx_plex_pin_request(&s->plex);
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
  printf("MPX_PLEX pin_request=%d code=%s\n", (int)st,
         st == MPX_OK ? s->plex.pin_code : "-");
  if (st != MPX_OK) {
    return st;
  }
  memcpy(s->app.pin_code, s->plex.pin_code, sizeof(s->app.pin_code));
  s->app.authenticated = s->app.is_demo_mode = false;
  mpx_console_set_link(s, MPX_CONSOLE_LINK_PIN);
  s->next_pin_ms = s->now_ms + MPX_CONSOLE_PIN_POLL_MS;
  return mpx_app_set_screen(&s->app, MPX_SCREEN_PIN_AUTH);
}

/* Shows Home, which fills in as the loader runs, or the page that was opened while
 * the server was waited for. Reading the libraries here proves the token, so a
 * refused one never gets an empty Home. */
static inline MpxStatus mpx_console_open_home(MpxConsoleAppState *s,
                                              MpxConsoleWait wait) {
  const bool waited = s->link == MPX_CONSOLE_LINK_WAITING;
  if (waited) {
    mpx_loader_start(&s->loader, &s->app, s->together_url);
  } else {
    mpx_loader_reset(&s->loader, &s->app, s->together_url);
  }
  if (!waited) { /* What was kept of it is on screen. */
    mpx_app_art_reset(&s->app);
  }
  mpx_console_wait(s, wait);
  MpxStatus st = mpx_plex_load_libraries(&s->plex, &s->app);
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
  printf("MPX_PLEX catalog=%d libraries=%u\n", (int)st,
         (unsigned)s->app.library_count);
  if (st == MPX_OK) {
    mpx_console_set_link(s, MPX_CONSOLE_LINK_ONLINE);
    mpx_loader_go_on(&s->loader, &s->app);
    if (waited) {
      mpx_app_reached(&s->app);
      return MPX_OK;
    }
    return mpx_app_set_screen(&s->app, MPX_SCREEN_HOME);
  }
  s->app.authenticated = false;
  return st;
}

static inline MpxStatus mpx_console_load_catalog(MpxConsoleAppState *s) {
  MpxStatus st = mpx_console_open_home(s, MPX_CONSOLE_WAIT_QUEUE);
  if (st == MPX_ERR_UNAUTHORIZED) {
    /* The client already deleted the rejected server-bound token. */
    printf("MPX_PLEX unauthorized -> PIN recovery\n");
    s->discover_after_pin = s->uses_discovery;
    return mpx_console_request_pin(s);
  }
  return st;
}

/* Why the last request failed. */
static inline MpxConsoleFault mpx_console_fault(const MpxConsoleAppState *s,
                                                MpxStatus st) {
  const int32_t error = ((const MpxSockNetContext *)s->hal->net.ctx)->last_error;
  if (s->plex.last_status != 0u) {
    return (MpxConsoleFault){
        st != MPX_ERR_NOT_FOUND ? MPX_REACH_ERROR : MPX_REACH_SERVER, st,
        (int32_t)s->plex.last_status};
  }
  return (MpxConsoleFault){st == MPX_ERR_PROTOCOL && error != 0 ? MPX_REACH_UNSAFE
                                                                : MPX_REACH_SERVER,
                           st, error};
}

static inline void mpx_console_say_fault(MpxConsoleAppState *s,
                                         MpxConsoleFault fault) {
  MpxReach *reach = &s->app.reach;
  reach->why = fault.why;
  reach->status = fault.status;
  reach->code = fault.code;
}

/* Nobody is signed in and there is no code to show yet. */
static inline void mpx_console_wait_for_code(MpxConsoleAppState *s) {
  s->app.reach = (MpxReach){.trying = true, .since_ms = s->now_ms};
  s->app.authenticated = false;
  mpx_console_set_link(s, MPX_CONSOLE_LINK_OFFLINE);
  (void)mpx_app_set_screen(&s->app, MPX_SCREEN_REACH);
}

static inline void mpx_console_go_offline(MpxConsoleAppState *s,
                                          MpxStatus reason) {
  MpxConsoleFault fault = mpx_console_fault(s, reason);
  if (reason == MPX_ERR_NOT_FOUND && s->plex.no_servers) {
    fault = (MpxConsoleFault){.why = MPX_REACH_NO_SERVERS};
  }
  s->plex.no_servers = false;
  printf("MPX_PLEX offline=%d code=%ld\n", (int)reason, (long)fault.code);
  mpx_console_wait_for_code(s);
  mpx_console_say_fault(s, fault);
  s->app.reach.trying = false;
  s->app.reach.next_ms = s->now_ms + MPX_CONSOLE_OFFLINE_RETRY_MS;
}

static inline MpxStatus mpx_console_set_origin(char out[256], const char *env,
                                               const char *fallback) {
  const char *url = fallback;
#if defined(MPX_CONSOLE_POSIX)
  const char *value = getenv(env);
  if (value != NULL && value[0] != '\0') {
    url = value;
  }
#else
  (void)env;
#endif
  int n = snprintf(out, 256u, "%s", url);
  return n >= 0 && n < 256 ? MPX_OK : MPX_ERR_BUFFER_TOO_SMALL;
}

static inline MpxStatus mpx_console_configure(MpxConsoleAppState *s,
                                              const MpxPlatformHal *hal,
                                              const MpxAppConfig *cfg,
                                              const char *server_url_opt) {
  const char *server = server_url_opt;
#ifdef MPX_PLEX_SERVER_URL
  if (server == NULL || server[0] == '\0') {
    server = MPX_PLEX_SERVER_URL;
  }
#endif
  if (server != NULL && server[0] == '\0') {
    server = NULL;
  }
  MpxStatus st = mpx_console_set_origin(s->auth_url, "MPX_PLEX_AUTH_URL",
                                        MPX_PLEX_AUTH_URL);
  if (st == MPX_OK) {
    st = mpx_console_set_origin(s->together_url, "MPX_PLEX_TOGETHER_URL",
                                MPX_PLEX_TOGETHER_URL);
  }
  const char *base = server != NULL ? server : s->auth_url;
  if (st == MPX_OK) {
    st = mpx_console_set_origin(s->syncplay_url, "MPX_PLEX_SYNCPLAY_URL",
                                MPX_PLEX_SYNCPLAY_URL);
  }
  if (st == MPX_OK) {
    st = mpx_plex_init(&s->plex, hal->net, hal->storage, s->auth_url,
                       cfg->local_device_id, s->plex_io, sizeof(s->plex_io));
    s->plex.logos = cfg->tier != MPX_TIER_4;
  }
  if (st == MPX_OK) {
    st = mpx_plex_set_endpoints(&s->plex, s->auth_url, base,
                                s->syncplay_url);
  }
  s->uses_discovery = server == NULL;
  return st;
}

static inline MpxStatus mpx_console_connect(MpxConsoleAppState *s) {
  if (s->uses_discovery) {
    /* Tokens are bound to a machineIdentifier, so none can be loaded yet. */
    s->discover_after_pin = true;
    return mpx_console_request_pin(s);
  }
  /* Identity is unauthenticated and must precede any token access. */
  mpx_console_wait(s, MPX_CONSOLE_WAIT_QUEUE);
  MpxStatus st = mpx_plex_check_identity(&s->plex);
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
  printf("MPX_PLEX identity=%d machine=%s\n", (int)st,
         st == MPX_OK ? s->plex.machine_id : "-");
  if (st != MPX_OK) {
    return st;
  }
  MpxStatus loaded = mpx_plex_load_token(&s->plex);
  printf("MPX_PLEX credentials_load=%d\n", (int)loaded);
  return loaded == MPX_OK ? mpx_console_load_catalog(s)
                          : mpx_console_request_pin(s);
}

/* The connection or the server failed, so the same request may work later. */
static inline bool mpx_console_transient(MpxStatus st) {
  return st == MPX_ERR_TIMEOUT || st == MPX_ERR_IO || st == MPX_ERR_PROTOCOL;
}

/* The page says what is wrong with it while it is not. */
static inline bool mpx_console_network_up(MpxConsoleAppState *s) {
  MpxConsoleFault fault = {0};
  if (s->hooks.network_up == NULL || s->hooks.network_up(s->hooks.ctx, &fault)) {
    return true;
  }
  MpxReach *reach = &s->app.reach;
  reach->again = false;
  reach->trying = true;
  if (fault.why != MPX_REACH_FIRST) {
    if (fault.why != reach->why) {
      printf("MPX_NET fault=%d status=%d code=%ld\n", (int)fault.why,
             (int)fault.status, (long)fault.code);
    }
    mpx_console_say_fault(s, fault);
  }
  return false;
}

/* The server may have been switched on after the console. */
static inline void mpx_console_retry_offline(MpxConsoleAppState *s) {
  MpxReach *reach = &s->app.reach;
  if (!reach->again && s->now_ms < reach->next_ms) {
    return;
  }
  reach->again = false;
  reach->trying = true;
  mpx_console_timeout(s, MPX_CONSOLE_OFFLINE_TIMEOUT_MS);
  mpx_console_wait(s, MPX_CONSOLE_WAIT_FINISH);
  MpxStatus st = s->uses_discovery ? mpx_plex_pin_request(&s->plex)
                                   : mpx_plex_check_identity(&s->plex);
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
  mpx_console_timeout(s, 0u);
  if (st == MPX_OK) {
    st = mpx_console_connect(s);
    printf("MPX_PLEX back_online=%d link=%d\n", (int)st, (int)s->link);
  }
  if (st != MPX_OK) {
    mpx_console_go_offline(s, st);
  }
}

static inline void mpx_console_explain(MpxConsoleAppState *s, MpxStatus st,
                                       const char *what, MpxTryAgain again) {
  char said[sizeof(s->app.message)];
  mpx_plex_explain(&s->plex, st, what, again, said, sizeof(said));
  mpx_app_say(&s->app, said);
}

static inline void mpx_console_poll_pin(MpxConsoleAppState *s) {
  /* A token here means the PIN was approved, but what followed failed. */
  const bool approved = s->plex.token[0] != '\0';
  mpx_console_wait(s, MPX_CONSOLE_WAIT_QUEUE);
  MpxStatus st = approved ? MPX_OK : mpx_plex_pin_poll(&s->plex);
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
  if (mpx_console_transient(st)) {
    mpx_console_explain(s, st, "The code stays the same.", MPX_ITSELF_TRIES);
  }
  if (st == MPX_ERR_INCOMPLETE || mpx_console_transient(st)) {
    return;
  }
  if (st == MPX_ERR_NOT_FOUND) {
    /* Expired PIN: issue a new code and keep waiting. */
    if (mpx_console_request_pin(s) == MPX_OK) {
      return;
    }
  }
  if (st == MPX_OK && s->discover_after_pin) {
    mpx_console_wait(s, MPX_CONSOLE_WAIT_QUEUE);
    st = mpx_plex_discover_server(&s->plex);
    mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
    printf("MPX_PLEX discover=%d machine=%s\n", (int)st,
           st == MPX_OK ? s->plex.machine_id : "-");
    s->discover_after_pin = st != MPX_OK;
  }
  if (st == MPX_OK) {
    MpxStatus saved = mpx_plex_save_token(&s->plex);
    printf("MPX_PLEX approved credentials_save=%d\n", (int)saved);
    st = mpx_console_load_catalog(s);
  }
  /* The PIN page stays up and the next poll picks up where this one failed. */
  if (st != MPX_OK && !mpx_console_transient(st)) {
    mpx_console_go_offline(s, st);
  }
}

#endif
