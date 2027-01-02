#ifndef MPX_RUNNER_BROWSE_H
#define MPX_RUNNER_BROWSE_H

/* The loader's requests, and reaching a server that does not answer. Part of
 * ../console_app.h. */

#include "idle.h"
#include "recall.h"

/* What may happen while the loader's next request waits. Reading a page can be
 * dropped at any time. A change to the account or the server cannot. */
static inline MpxConsoleWait mpx_console_browse_wait(const MpxApp *app) {
  switch (app->request.kind) {
  case MPX_REQUEST_NONE:
    /* Every page needs the libraries. */
    return app->libraries_load == MPX_LOAD_WANTED ? MPX_CONSOLE_WAIT_FINISH
                                                  : MPX_CONSOLE_WAIT_PAGE;
  case MPX_REQUEST_PLAY:
  case MPX_REQUEST_TUNE:
  case MPX_REQUEST_OPEN_WATCHLISTED:
  case MPX_REQUEST_ROOM_ITEM:
  case MPX_REQUEST_PROFILES:
  case MPX_REQUEST_SERVERS:
  case MPX_REQUEST_FRIENDS:
  case MPX_REQUEST_INFO:
  case MPX_REQUEST_PLAYLISTS:
  case MPX_REQUEST_VALUES:
    return MPX_CONSOLE_WAIT_PAGE;
  case MPX_REQUEST_HISTORY:
  case MPX_REQUEST_STREAM:
    return MPX_CONSOLE_WAIT_FINISH;
  case MPX_REQUEST_WATCHLIST:
  case MPX_REQUEST_PIN_LIBRARY:
  case MPX_REQUEST_PLAYLIST_ADD:
  case MPX_REQUEST_PLAYLIST_CREATE:
  case MPX_REQUEST_PLAYLIST_DELETE:
  case MPX_REQUEST_ROOM:
  case MPX_REQUEST_LEAVE_ROOM:
  case MPX_REQUEST_SWITCH_PROFILE:
  case MPX_REQUEST_SWITCH_SERVER:
  case MPX_REQUEST_INVITE:
  case MPX_REQUEST_SIGN_OUT:
    break;
  }
  return MPX_CONSOLE_WAIT_QUEUE;
}

static inline void mpx_console_browse(MpxConsoleAppState *s) {
  MpxLoaderEvent event = MPX_LOADER_NONE;
  mpx_console_wait(s, mpx_console_browse_wait(&s->app));
  s->wait_plays = true;
  const uint64_t said = s->app.message_ms;
  MpxStatus st = MPX_OK;
  /* Pictures of what is on screen come before rows that are not. */
  if (s->app.want_count > 0u && s->app.screen != MPX_SCREEN_PLAYER &&
      !s->plex.server_away && mpx_loader_may_wait(&s->loader, &s->app)) {
    event = MPX_LOADER_IDLE;
  } else {
    st = mpx_loader_step(&s->loader, &s->plex, &s->app, &event);
  }
  if (s->app.message_ms > said) {
    printf("MPX_PLEX said http=%u plex_tv=%d\n", (unsigned)s->plex.last_status,
           (int)s->plex.last_plex);
  }
  /* One that is away would keep each picture waiting, and none would be asked for
   * a second time. */
  if (st == MPX_OK && event == MPX_LOADER_IDLE && !s->plex.server_away) {
    mpx_artwork_step(&s->artwork, &s->app, &s->plex, &s->hal->gfx,
                     &s->hal->storage);
  }
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
  if (st == MPX_ERR_UNAUTHORIZED) {
    /* Whatever is playing was opened with the same token. */
    mpx_console_media_failed(s, &s->hal->media, st);
  } else if (event == MPX_LOADER_TOKEN) {
    /* Another server or profile: its token is stored under its own name. */
    s->uses_discovery = true;
    mpx_console_set_link(s, MPX_CONSOLE_LINK_ONLINE);
    /* Two of them may have the same name, by which a stored Home is known. */
    mpx_console_forget_home(s);
    printf("MPX_PLEX switched credentials_save=%d\n",
           (int)mpx_plex_save_token(&s->plex));
  } else if (event == MPX_LOADER_SIGNED_OUT) {
    if (s->hal->storage.delete_blob != NULL) {
      (void)s->hal->storage.delete_blob(s->hal->storage.ctx,
                                        MPX_KV_LAST_SERVER_KEY);
    }
    s->saved = (MpxConsoleSaved){0};
    mpx_console_forget_viewer(s);
    s->places_changed |= s->places.count > 0u;
    s->places.count = 0u;
    s->discover_after_pin = s->uses_discovery;
    st = mpx_console_request_pin(s);
    if (st != MPX_OK) {
      mpx_console_go_offline(s, st);
    }
  }
}

/* Whether plex.tv lists somebody else to go on as. Asked once the card says all it
 * has to, so that nothing waits for it. */
static inline void mpx_console_find_profiles(MpxConsoleAppState *s) {
  MpxPerson people[2];
  size_t count = 0u;
  mpx_console_wait(s, MPX_CONSOLE_WAIT_REACH);
  const MpxStatus st = mpx_plex_load_profiles(&s->plex, people, 2u, &count);
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
  if (st != MPX_ERR_CANCELLED) {
    s->app.reach.profiles = st == MPX_OK && count > 1u;
  }
}

/* One try at the server the saved sign-in is for: where it was, then where
 * plex.tv says it is. Only a 401 from either gives the sign-in up. */
static inline void mpx_console_reach(MpxConsoleAppState *s) {
  MpxReach *reach = &s->app.reach;
  uint32_t patience = 0u; /* The first try is over at the usual time. */
  if (s->reach_tries > 0u) {
    patience = s->reach_tries * (uint32_t)MPX_CONSOLE_REACH_TIMEOUT_MS;
    if (patience > MPX_CONSOLE_REACH_TIMEOUT_MAX_MS) {
      patience = MPX_CONSOLE_REACH_TIMEOUT_MAX_MS;
    }
  }
  reach->again = false;
  reach->trying = true;
  mpx_console_timeout(s, patience);
  mpx_console_wait(s, MPX_CONSOLE_WAIT_REACH);
  bool plex_tv = true; /* Nothing says yet that it is away. */
  MpxStatus st = mpx_plex_confirm_server(&s->plex);
  MpxReachWhy why = s->plex.last_status != 0u && st != MPX_ERR_NOT_FOUND
                        ? MPX_REACH_ERROR
                        : MPX_REACH_SERVER;
  if (st != MPX_OK && s->uses_discovery && !mpx_console_reach_left(s)) {
    mpx_console_timeout(s, 0u);
    memcpy(s->plex.wanted_machine, s->plex.machine_id,
           sizeof(s->plex.wanted_machine));
    const MpxStatus found = mpx_plex_discover_server(&s->plex);
    s->plex.wanted_machine[0] = '\0';
    if (found == MPX_OK) {
      printf("MPX_PLEX moved credentials_save=%d\n",
             (int)mpx_plex_save_token(&s->plex));
    }
    if (found == MPX_OK || found == MPX_ERR_UNAUTHORIZED) {
      st = found;
    } else if (s->plex.no_servers) {
      why = MPX_REACH_NO_SERVERS;
    } else if (s->plex.last_status == 0u) {
      plex_tv = false;
      why = why == MPX_REACH_SERVER ? MPX_REACH_NETWORK : why;
    }
    mpx_console_timeout(s, patience);
  }
  mpx_console_wait(s, MPX_CONSOLE_WAIT_NONE);
  if (st == MPX_OK && !mpx_console_reach_left(s)) {
    st = mpx_console_open_home(s, MPX_CONSOLE_WAIT_REACH);
    why = s->plex.last_status != 0u ? MPX_REACH_ERROR : MPX_REACH_SERVER;
  }
  mpx_console_timeout(s, 0u);
  reach->trying = false;
  if (s->link == MPX_CONSOLE_LINK_ONLINE) {
    printf("MPX_PLEX reached tries=%u\n", s->reach_tries + 1u);
    return;
  }
  if (st == MPX_ERR_UNAUTHORIZED) {
    mpx_console_handle_unauthorized(s);
    return;
  }
  uint64_t rest_ms = MPX_CONSOLE_REACH_MS;
  if (!mpx_console_reach_left(s)) {
    for (unsigned i = 0u;
         i < s->reach_tries && rest_ms < MPX_CONSOLE_REACH_MAX_MS; ++i) {
      rest_ms *= 2u;
    }
    if (rest_ms > MPX_CONSOLE_REACH_MAX_MS) {
      rest_ms = MPX_CONSOLE_REACH_MAX_MS;
    }
    reach->why = why;
    ++s->reach_tries;
  }
  reach->next_ms = s->now_ms + rest_ms;
  printf("MPX_PLEX waiting=%d why=%d tries=%u next_ms=%u\n", (int)st, (int)why,
         s->reach_tries, (unsigned)rest_ms);
  if (mpx_console_reach_left(s)) {
    return;
  }
  if (plex_tv) {
    mpx_console_find_profiles(s);
  } else {
    reach->profiles = false;
  }
}

static inline void mpx_console_keep_reaching(MpxConsoleAppState *s) {
  MpxReach *reach = &s->app.reach;
  if (s->app.request.kind != MPX_REQUEST_NONE) {
    mpx_console_browse(s);
    return;
  }
  if (mpx_console_reach_paused(s)) {
    return;
  }
  if (!mpx_console_network_up(s)) {
    reach->again = false;
    reach->trying = true;
    if (s->now_ms - reach->since_ms >= MPX_CONSOLE_NETWORK_MS) {
      reach->why = MPX_REACH_NETWORK;
    }
    return;
  }
  if (reach->again || s->now_ms >= reach->next_ms) {
    mpx_console_reach(s);
  }
}

#endif
