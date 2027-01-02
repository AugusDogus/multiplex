#include "mpx_settings.h"
#include "mpx_ui.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* The controller: start-up, input, playback and Watch Together state, and the
 * offline catalog. Pages live in mpx_page_*.c. */

static uint64_t default_budget(MpxTier tier) {
  const uint64_t mib = UINT64_C(1024) * 1024u;
  return tier == MPX_TIER_4   ? 24u * mib
         : tier == MPX_TIER_3 ? 256u * mib
                              : 1024u * mib;
}

static const MpxQuality tier_qualities[][MPX_APP_QUALITIES] = {
    {{12000u, 1920u, 1080u},
     {8000u, 1920u, 1080u},
     {4000u, 1280u, 720u},
     {2000u, 1280u, 720u},
     {1500u, 854u, 480u}},
    {{4000u, 1280u, 720u}, {2000u, 1280u, 720u}, {1500u, 854u, 480u}},
    {{4000u, 640u, 480u}, {2000u, 640u, 480u}, {1000u, 640u, 480u}},
};

void mpx_app_set_qualities(MpxApp *app, const MpxQuality *qualities,
                           size_t count) {
  app->quality = app->quality_count = 0u;
  app->settings.quality_home = app->settings.quality_away = 0u;
  for (size_t i = 0u; i < count && i < MPX_APP_QUALITIES; ++i) {
    const MpxQuality *q = &qualities[i];
    char size[16], rate[16];
    /* "480p" would promise a small picture more than it has. */
    if (q->h >= 480u)
      (void)snprintf(size, sizeof(size), "%up", (unsigned)q->h);
    else
      (void)snprintf(size, sizeof(size), "%ux%u", (unsigned)q->w,
                     (unsigned)q->h);
    if (q->kbps < 1000u)
      (void)snprintf(rate, sizeof(rate), "%u kbps", (unsigned)q->kbps);
    else if (q->kbps % 1000u == 0u)
      (void)snprintf(rate, sizeof(rate), "%u Mbps",
                     (unsigned)(q->kbps / 1000u));
    else
      (void)snprintf(rate, sizeof(rate), "%u.%u Mbps",
                     (unsigned)(q->kbps / 1000u),
                     (unsigned)(q->kbps % 1000u / 100u));
    (void)snprintf(app->quality_labels[i], sizeof(app->quality_labels[i]),
                   "%s \xC2\xB7 %s", size, rate);
    app->qualities[i] = *q;
    app->quality_count++;
  }
}

MpxQuality mpx_app_quality(const MpxApp *app) {
  return app->qualities[app->quality];
}

MpxStatus mpx_app_init(MpxApp *app, const MpxAppConfig *cfg, uint64_t now_ms) {
  if (app == NULL)
    return MPX_ERR_INVALID_ARG;
  memset(app, 0, sizeof(*app));
  const char *device = cfg != NULL && cfg->local_device_id != NULL
                           ? cfg->local_device_id
                           : "console-01";
  mpx_copy_text(app->platform_name, sizeof(app->platform_name),
                cfg != NULL && cfg->platform_name != NULL ? cfg->platform_name
                                                          : "host-sim");
  app->tier = cfg != NULL ? cfg->tier : MPX_TIER_4;
  app->wide = cfg != NULL && cfg->wide && app->tier == MPX_TIER_4;
  app->pad = cfg != NULL ? cfg->pad : MPX_PAD_XBOX;
  const bool hd = app->tier <= MPX_TIER_2;
  mpx_app_set_qualities(app,
                        tier_qualities[hd                        ? 0
                                       : app->tier == MPX_TIER_3 ? 1
                                                                 : 2],
                        hd ? 5u : 3u);
  app->screen = app->prev_screen = MPX_SCREEN_PIN_AUTH;
  app->now_ms = app->used_ms = now_ms;
  (void)mpx_sync_init(&app->sync, device, 0u, true, 0u, now_ms,
                      mpx_drift_config_default());
  app->player_kind = MPX_MEDIA_MOVIE;
  app->player_paused = true;
  app->film_speed = app->book_speed = MPX_APP_SPEED_NORMAL;
  mpx_copy_text(app->perf.platform, sizeof(app->perf.platform),
                app->platform_name);
  app->perf.tier = app->tier;
  app->perf.mem_budget_bytes = cfg != NULL && cfg->mem_budget_bytes > 0u
                                   ? cfg->mem_budget_bytes
                                   : default_budget(app->tier);
  app->perf.active_media_kind = MPX_MEDIA_MOVIE;
  return MPX_OK;
}

uint32_t mpx_app_unix_s(const MpxApp *app) {
  int64_t now = app->unix_origin_s + (int64_t)(app->now_ms / 1000u);
  return app->unix_origin_s == 0 || now < 0 || now > (int64_t)UINT32_MAX
             ? 0u
             : (uint32_t)now;
}

void mpx_app_say(MpxApp *app, const char *message) {
  enum { MESSAGE_MS = 6000 };
  mpx_copy_text(app->message, sizeof(app->message), message);
  app->message_ms = app->now_ms + MESSAGE_MS;
}

MpxLayoutMetrics mpx_app_layout(const MpxApp *app) {
  return app->wide ? mpx_layout_wide() : mpx_layout_for_tier(app->tier);
}

size_t mpx_app_art_slots(MpxTier tier) {
  /* 32 textures is what the SD HALs hold; the offline catalog uses none. */
  return tier == MPX_TIER_4 ? 28u : MPX_APP_ART_SLOTS;
}

void mpx_app_art_reset(MpxApp *app) {
  memset(app->art, 0, sizeof(app->art));
  app->want_count = 0u;
}

/* ---- Playback ------------------------------------------------------------ */

/* A room clock this close to the end has finished: there is nothing left to
 * open, and opening it would start the title over. */
static bool room_finished(const MpxApp *app, uint64_t position_ms) {
  enum { END_SLACK_MS = 500 };
  return app->player_dur_ms > 0u &&
         position_ms + END_SLACK_MS >= app->player_dur_ms;
}

MpxSpeed mpx_app_speed_at(size_t index) {
  static const MpxSpeed speeds[MPX_APP_SPEEDS] = {
      {"0.5x", 500},   {"0.75x", 750}, {"Normal", 1000}, {"1.25x", 1250},
      {"1.5x", 1500}, {"1.75x", 1750}, {"2x", 2000}};
  return speeds[index < MPX_APP_SPEEDS ? index : MPX_APP_SPEED_NORMAL];
}

bool mpx_app_has_speeds(const MpxApp *app) {
  if (app->music_on)
    return app->player_dur_ms >= MPX_APP_LONG_TRACK_MS;
  return !app->player_in_room && app->player_kind != MPX_MEDIA_LIVE_TV;
}

size_t mpx_app_speed(const MpxApp *app) {
  return !mpx_app_has_speeds(app) ? (size_t)MPX_APP_SPEED_NORMAL
         : app->music_on          ? app->book_speed
                                  : app->film_speed;
}

void mpx_app_set_speed(MpxApp *app, size_t index) {
  if (index >= MPX_APP_SPEEDS || !mpx_app_has_speeds(app))
    return;
  if (app->music_on)
    app->book_speed = (uint8_t)index;
  else
    app->film_speed = (uint8_t)index;
}

static void start_player(MpxApp *app, uint64_t from_ms) {
  const MpxCatalogItem *item = &app->playing;
  app->music_on = app->on_song = false; /* One thing plays at a time. */
  app->player_kind = item->kind;
  app->player_dur_ms = item->duration_ms;
  app->player_pos_ms = item->duration_ms > 0u && from_ms > item->duration_ms
                           ? item->duration_ms
                           : from_ms;
  app->player_paused = false;
  app->player_in_room = app->in_room;
  app->scrubbing = false;
  app->live_oldest_ms = app->live_edge_ms = app->live_behind_ms = 0u;
  /* The runner says when there is a picture. Nothing plays offline. */
  app->player_waiting = !app->is_demo_mode;
  app->player_late = false;
  app->player_failed = MPX_FAILURE_NONE;
  app->player_goes_on = false;
  app->prompt_col = 0u;
  app->stay = false;
  app->next.ended = false;
  app->marker_count = app->chapter_count = 0u;
  app->hud = MPX_HUD_BAR;
  app->hud_until_ms = app->now_ms + 4000u;
  if (app->screen != MPX_SCREEN_PLAYER) /* The next episode keeps it. */
    app->film_speed = MPX_APP_SPEED_NORMAL;
  app->prev_screen = app->screen;
  app->screen = MPX_SCREEN_PLAYER;
  app->panel_depth = 0u;
  app->menu_open = false;
  mpx_list_init(&app->episodes.list, app->episodes.items, MPX_APP_SHELF_ITEMS,
                MPX_APP_SHELF_PAGE, MPX_SHAPE_STILL, "Episodes");
  if (item->type == MPX_ITEM_EPISODE && item->parent_key[0] != '\0') {
    MpxList *list = &app->episodes.list;
    snprintf(list->path, sizeof(list->path), "/library/metadata/%s/children",
             item->parent_key);
    list->source = MPX_SOURCE_SERVER;
    list->assume = MPX_ITEM_EPISODE;
    list->load = MPX_LOAD_WANTED;
    list->focus = item->episode > 0u ? item->episode - 1u : 0u;
    mpx_nav_scroll_shelf(app, list);
  }
}

void mpx_app_play(MpxApp *app, const MpxCatalogItem *item, uint32_t from_ms) {
  if (app == NULL || item == NULL)
    return;
  uint64_t from = from_ms;
  if (from_ms == UINT32_MAX)
    from = item->view_offset_ms > 0u
               ? item->view_offset_ms
               : (uint64_t)item->duration_ms * item->progress_pct / 100u;
  /* The player returns to the lobby by itself. */
  if (app->screen != MPX_SCREEN_PLAYER && app->screen != MPX_SCREEN_ROOM)
    mpx_nav_push(app);
  if (item != &app->playing)
    app->playing = *item;
  app->stream_path[0] = '\0';
  app->live_channel = 0u;
  mpx_settings_use_quality(app);
  start_player(app, from);
}

void mpx_app_play_on(MpxApp *app, const MpxCatalogItem *item) {
  const uint8_t quality = app->quality;
  mpx_app_play(app, item, UINT32_MAX);
  app->quality = quality;
}

void mpx_app_stop_player(MpxApp *app) {
  if (app->music_on) {
    mpx_music_stop(app);
    return;
  }
  app->player_failed = MPX_FAILURE_NONE;
  app->player_goes_on = false;
  app->home_stale = true;
  app->home_refresh_ms = 0u;
  app->scrubbing = false;
  app->hud = MPX_HUD_HIDDEN;
  if (app->in_room) {
    /* Whoever closes the player is not taken along any more. */
    app->next.opening = app->next.ended = false;
    app->next.look = true;
    app->room_away = true;
    app->player_paused = true;
    app->prev_screen = app->screen;
    app->screen = MPX_SCREEN_ROOM;
    app->row = app->col = 0u;
    app->panel_depth = 0u;
    return;
  }
  if (!mpx_nav_back(app))
    (void)mpx_app_set_screen(app, MPX_SCREEN_HOME);
}

void mpx_app_fail_player(MpxApp *app, MpxPlayerFailure why) {
  if (app->screen == MPX_SCREEN_ROOM) {
    /* The title only got ready here, so nobody is asked anything yet. */
    app->player_failed = why;
    app->failed_ms = app->now_ms;
    mpx_app_say(app, "This console could not get the video ready. You are still "
                     "in the room, and it tries again by itself.");
    return;
  }
  if (app->music_on) {
    mpx_music_failed(app, why);
    return;
  }
  if (app->screen != MPX_SCREEN_PLAYER)
    return; /* The viewer had left already. */
  app->player_failed = why;
  app->player_goes_on = false;
  app->player_waiting = app->player_late = app->scrubbing = false;
  app->player_paused = app->in_room && app->sync.paused;
  app->prompt_col = 0u;
  app->hud = MPX_HUD_HIDDEN;
  app->panel_depth = 0u;
  app->home_stale = true;
}

void mpx_app_retry_player(MpxApp *app) {
  if (app->player_kind == MPX_MEDIA_LIVE_TV) {
    /* The old session is gone. The card stays until there is a new one. */
    mpx_nav_request(app, MPX_REQUEST_TUNE);
    app->request.index = app->live_channel - 1u;
    return;
  }
  if (app->in_room) {
    /* The room went on meanwhile, unless nobody in it had a picture. */
    uint64_t at = mpx_sync_projected_position_ms(&app->sync, app->now_ms);
    if (!mpx_standstill_back(&app->standstill, app->now_ms, &at) &&
        room_finished(app, at)) {
      mpx_app_stop_player(app);
      return;
    }
    app->player_pos_ms = at;
    app->player_paused = app->sync.paused;
  }
  app->player_failed = MPX_FAILURE_NONE;
  app->player_goes_on = false;
  app->player_waiting = !app->is_demo_mode;
}

void mpx_app_finish_player(MpxApp *app) {
  if (app->music_on) {
    mpx_app_step_song(app, 1);
    return;
  }
  if ((app->settings.play_one || app->stay) && !app->in_room) {
    mpx_app_stop_player(app);
    return;
  }
  const MpxCatalogItem *next = mpx_player_next(app);
  if (app->in_room && next != NULL && !app->stay && !app->settings.play_one) {
    /* Closed, so that it does not start over while the next room opens. */
    app->next.ended = true;
    mpx_app_go_on(app, false);
    return;
  }
  if (next != NULL && !app->in_room) {
    const MpxCatalogItem item = *next;
    mpx_app_play_on(app, &item);
    return;
  }
  const MpxCatalogItem last = app->playing;
  const bool room = app->in_room;
  /* The season may only be over because its last episode is. */
  const bool known = app->episodes.list.load == MPX_LOAD_READY;
  mpx_app_stop_player(app);
  if (room || !known || last.type != MPX_ITEM_EPISODE ||
      last.show_key[0] == '\0' || last.season == 0u)
    return;
  mpx_nav_request(app, MPX_REQUEST_PLAY);
  if (app->request.kind != MPX_REQUEST_PLAY)
    return;
  app->request.after_season = last.season;
  app->request.after_episode = last.episode;
  mpx_copy_text(app->request.key, sizeof(app->request.key), last.show_key);
}

/* ---- Live ---------------------------------------------------------------- */

uint64_t mpx_app_live_lag_ms(const MpxApp *app) {
  /* Every stream runs a little behind its server, and the newest moment moves
   * a segment at a time. Only a pause or a skip puts it further back. */
  enum { LEAST_MS = 3000, PAUSED_MS = 60000 };
  const uint64_t room = app->live_edge_ms > app->player_pos_ms
                            ? app->live_edge_ms - app->player_pos_ms
                            : 0u;
  return room >= LEAST_MS || app->live_behind_ms > PAUSED_MS
             ? app->live_behind_ms
             : 0u;
}

void mpx_app_live_times(const MpxApp *app, uint64_t *into_ms,
                        uint64_t *length_ms) {
  const MpxProgram *program = mpx_guide_on_air(app);
  if (program == NULL)
    return;
  const uint32_t at =
      mpx_app_unix_s(app) - (uint32_t)(mpx_app_live_lag_ms(app) / 1000u);
  *into_ms = at > program->begins_s ? (uint64_t)(at - program->begins_s) * 1000u
                                    : 0u;
  *length_ms = (uint64_t)(program->ends_s - program->begins_s) * 1000u;
}

/* ---- Watch Together ------------------------------------------------------ */

/* What follows the title of this room, for the loader to find. */
static void look_ahead(MpxApp *app) {
  app->next = (MpxGoingOn){
      .load = app->playing.type == MPX_ITEM_EPISODE ? MPX_LOAD_WANTED
                                                    : MPX_LOAD_IDLE,
      .look = true};
}

bool mpx_app_room_is_over(const MpxApp *app) {
  return app->in_room && !app->sync.paused &&
         room_finished(app, mpx_sync_projected_position_ms(&app->sync,
                                                           app->now_ms));
}

void mpx_app_go_on(MpxApp *app, bool asked) {
  MpxGoingOn *next = &app->next;
  if (!app->in_room || next->load != MPX_LOAD_READY || next->opening)
    return;
  next->asked = asked;
  next->opening = true;
  next->begun = false;
}

void mpx_app_stay(MpxApp *app) {
  app->next.opening = false;
  if (app->next.ended)
    mpx_app_stop_player(app);
}

void mpx_app_enter_next(MpxApp *app, const MpxPlexRoom *room) {
  const uint8_t quality = app->quality;
  const MpxGoingOn before = app->next;
  const MpxPlexRoom entered = *room;
  app->playing = before.item;
  look_ahead(app);
  mpx_copy_text(app->next.behind, sizeof(app->next.behind), app->room.code);
  app->next.arrival = before.arrival;
  app->next.arriving = true;
  app->room = entered;
  mpx_copy_text(app->room_code, sizeof(app->room_code), entered.code);
  app->room_linked = app->room_away = false;
  app->sync_ok = true;
  app->last_drift_ms = 0;
  app->standstill = (MpxStandstill){0};
  /* The runner takes the clock of the new room once it has joined. */
  app->sync.paused = true;
  app->sync.position_ms = 0u;
  app->stream_path[0] = '\0';
  app->live_channel = 0u;
  mpx_settings_use_quality(app);
  start_player(app, 0u);
  app->quality = quality;
  app->player_paused = true;
}

void mpx_app_open_room(MpxApp *app, const MpxCatalogItem *item,
                       const MpxPlexRoom *known) {
  if (app == NULL || item == NULL || app->in_room)
    return;
  const MpxCatalogItem picked = *item;
  mpx_nav_push(app);
  app->music_on = app->on_song = false;
  app->in_room = true;
  app->room_away = app->room_linked = app->room_host = false;
  app->room_from_ms = 0u;
  app->room_code[0] = '\0';
  app->seat_count = app->local_seat_index = 0u;
  memset(&app->room, 0, sizeof(app->room));
  app->playing = picked;
  mpx_settings_use_quality(app);
  app->player_kind = picked.kind;
  app->player_dur_ms = picked.duration_ms;
  app->player_pos_ms = 0u;
  app->player_paused = true;
  app->player_in_room = true;
  app->player_failed = MPX_FAILURE_NONE;
  app->marker_count = app->chapter_count = 0u;
  app->stream_path[0] = '\0';
  app->live_channel = 0u;
  app->sync_ok = true;
  app->last_drift_ms = 0;
  app->prev_screen = app->screen;
  app->screen = MPX_SCREEN_ROOM;
  app->row = app->col = 0u;
  app->panel_depth = 0u;
  app->menu_open = false;
  look_ahead(app);
  if (known != NULL) {
    app->room = *known;
    mpx_nav_request(app, MPX_REQUEST_ROOM_ITEM);
  } else {
    mpx_nav_request(app, MPX_REQUEST_ROOM);
  }
}

void mpx_app_leave_room(MpxApp *app) {
  if (app == NULL || !app->in_room)
    return;
  app->in_room = app->player_in_room = app->room_away = false;
  app->next = (MpxGoingOn){0};
  app->standstill = (MpxStandstill){0};
  app->room_linked = false;
  app->last_drift_ms = 0;
  app->player_paused = true;
  app->home_refresh_ms = 0u;
  if (app->request.kind == MPX_REQUEST_ROOM ||
      app->request.kind == MPX_REQUEST_ROOM_ITEM)
    app->request.kind = MPX_REQUEST_NONE;
  if (app->screen != MPX_SCREEN_ROOM && app->screen != MPX_SCREEN_PLAYER)
    return;
  if (!mpx_nav_back(app)) {
    app->screen = MPX_SCREEN_HOME;
    app->panel_depth = 0u;
  }
}

MpxSyncOutcome mpx_app_apply_remote_sync(MpxApp *app, const MpxSyncEvent *evt) {
  MpxSyncOutcome out;
  memset(&out, 0, sizeof(out));
  if (app == NULL || evt == NULL) {
    out.status = MPX_ERR_INVALID_ARG;
    return out;
  }
  /* The room's clock runs on past the end. There is nothing to seek to. */
  MpxSyncEvent bounded = *evt;
  if (app->player_dur_ms > 0u && bounded.position_ms > app->player_dur_ms)
    bounded.position_ms = app->player_dur_ms;
  out = mpx_sync_apply(&app->sync, &bounded);
  if (!out.accepted)
    return out;
  app->last_drift_ms = (int32_t)out.drift_ms;
  app->sync_ok = out.action != MPX_SYNC_ACTION_HARD_SEEK;
  if (app->screen == MPX_SCREEN_ROOM) {
    /* Someone started: everyone in the lobby goes to the player. */
    if (out.paused)
      app->room_away = false;
    else if (!app->room_away && app->playing.rating_key[0] != '\0' &&
             !room_finished(app, out.position_ms))
      start_player(app, out.position_ms);
    return out;
  }
  app->player_pos_ms = out.position_ms;
  app->player_paused = out.paused;
  return out;
}

void mpx_app_rejoin_room(MpxApp *app) {
  if (app != NULL && app->in_room && app->request.kind == MPX_REQUEST_NONE) {
    app->room_code[0] = '\0';
    app->room_linked = false;
    mpx_nav_request(app, MPX_REQUEST_ROOM);
  }
}

/* ---- History ------------------------------------------------------------- */

/* Drops the trailing " · 1h 10m left" and keeps the rest of the facts. */
static void strip_remaining_time(char *facts) {
  static const char sep[] = " \xC2\xB7 ", suffix[] = " left";
  char *tail = NULL;
  for (char *p = strstr(facts, sep); p != NULL; p = strstr(p + 1, sep))
    tail = p;
  size_t len = strlen(facts), n = sizeof(suffix) - 1u;
  if (len >= n && !strcmp(facts + len - n, suffix))
    *(tail != NULL ? tail : facts) = '\0';
}

static void mark_item(MpxCatalogItem *item, const void *change) {
  const MpxHistoryAction action = *(const MpxHistoryAction *)change;
  if (action != MPX_HISTORY_REMOVE)
    item->watched = action == MPX_HISTORY_WATCHED;
  if (mpx_item_started(item))
    strip_remaining_time(item->metadata);
  item->view_offset_ms = 0u;
  item->progress_pct = 0u;
}

static void move_item(MpxCatalogItem *item, const void *change) {
  const uint64_t at = *(const uint64_t *)change;
  if (item->duration_ms == 0u)
    return;
  if (mpx_item_started(item))
    strip_remaining_time(item->metadata);
  item->view_offset_ms = (uint32_t)at;
  item->progress_pct = (uint8_t)(at * 100u / item->duration_ms);
  char left[32];
  (void)mpx_format_remaining_time(item->duration_ms, at, left, sizeof(left));
  mpx_join_text(item->metadata, sizeof(item->metadata), left);
}

typedef void (*ItemChange)(MpxCatalogItem *item, const void *change);

/* Every copy of a title the interface holds. */
static void each_copy(MpxApp *app, const char *key, ItemChange change,
                      const void *arg) {
  MpxCatalogItem *singles[] = {&app->item, &app->panel_item, &app->playing};
  struct {
    MpxCatalogItem *items;
    size_t count;
  } lists[MPX_APP_HOME_SHELVES + MPX_APP_PAGE_SHELVES + 3u];
  size_t n = 0u;
  for (size_t i = 0u; i < 3u; ++i) {
    lists[n].items = singles[i];
    lists[n++].count = 1u;
  }
  for (size_t i = 0u; i < app->home_count; ++i) {
    lists[n].items = app->home[i].items;
    lists[n++].count = MPX_APP_SHELF_ITEMS;
  }
  for (size_t i = 0u; i < app->shelf_count; ++i) {
    lists[n].items = app->shelves[i].items;
    lists[n++].count = MPX_APP_SHELF_ITEMS;
  }
  for (size_t l = 0u; l < n; ++l)
    for (size_t i = 0u; i < lists[l].count; ++i)
      if (!strcmp(lists[l].items[i].rating_key, key))
        change(&lists[l].items[i], arg);
  for (size_t i = 0u; i < MPX_APP_GRID_ITEMS; ++i)
    if (!strcmp(app->grid.items[i].rating_key, key))
      change(&app->grid.items[i], arg);
  for (size_t i = 0u; i < MPX_APP_SHELF_ITEMS; ++i)
    if (!strcmp(app->episodes.items[i].rating_key, key))
      change(&app->episodes.items[i], arg);
  for (size_t i = 0u; i < app->known.row_cap; ++i)
    for (uint32_t r = 0u; app->known.rows[i].key != 0u && r < app->known.rows[i].count;
         ++r)
      if (!strcmp(app->known.rows[i].rows[r].rating_key, key))
        change(&app->known.rows[i].rows[r], arg);
}

static void drop_home_shelf(MpxApp *app, size_t index) {
  --app->home_count;
  memmove(&app->home[index], &app->home[index + 1u],
          (app->home_count - index) * sizeof(app->home[0]));
  if (app->home_row > index ||
      (app->home_row == index && app->home_row >= app->home_count))
    app->home_row = app->home_row > 0u ? (uint8_t)(app->home_row - 1u) : 0u;
}

void mpx_app_apply_history(MpxApp *app, const char *key,
                           MpxHistoryAction action) {
  if (app == NULL || key == NULL || key[0] == '\0' ||
      action == MPX_HISTORY_NONE)
    return;
  /* key may point into an item that is about to move. */
  char wanted[MPX_APP_KEY_MAX];
  mpx_copy_text(wanted, sizeof(wanted), key);
  each_copy(app, wanted, mark_item, &action);
  mpx_play_list_changed(app);

  for (size_t s = 0u; s < app->home_count; ++s) {
    MpxShelf *shelf = &app->home[s];
    MpxList *list = &shelf->list;
    if (strstr(list->path, "/continueWatching") == NULL)
      continue;
    for (uint32_t i = 0u; i < list->total; ++i) {
      const MpxCatalogItem *item = mpx_list_at(list, shelf->items, i);
      if (item == NULL || strcmp(item->rating_key, wanted) != 0)
        continue;
      mpx_list_drop(list, shelf->items, i);
      mpx_nav_scroll_shelf(app, list);
      app->home_changed = true;
      if (list->total == 0u)
        drop_home_shelf(app, s);
      return;
    }
  }
}

void mpx_app_drop_playlist(MpxApp *app, const char *key) {
  char wanted[MPX_APP_KEY_MAX];
  mpx_copy_text(wanted, sizeof(wanted), key);
  if (mpx_play_list_open(app) != NULL && app->item.type == MPX_ITEM_PLAYLIST &&
      !strcmp(app->item.rating_key, wanted)) {
    /* Its own page has nothing to show any more. */
    app->grid.list.path[0] = '\0';
    if (!mpx_nav_back(app))
      (void)mpx_app_set_screen(app, MPX_SCREEN_HOME);
    return;
  }
  MpxList *list = &app->grid.list;
  for (uint32_t i = 0u; i < list->total; ++i) {
    const MpxCatalogItem *item = mpx_list_at(list, app->grid.items, i);
    if (item != NULL && item->type == MPX_ITEM_PLAYLIST &&
        !strcmp(item->rating_key, wanted)) {
      mpx_list_drop(list, app->grid.items, i);
      return;
    }
  }
}

void mpx_app_apply_progress(MpxApp *app, const char *key, uint64_t at_ms) {
  enum { STARTED_MS = 10000 };
  if (app == NULL || key == NULL || key[0] == '\0' || at_ms < STARTED_MS ||
      at_ms > UINT32_MAX)
    return;
  char wanted[MPX_APP_KEY_MAX];
  mpx_copy_text(wanted, sizeof(wanted), key);
  each_copy(app, wanted, move_item, &at_ms);
  mpx_play_list_changed(app);
}

/* ---- Input --------------------------------------------------------------- */

/* A list long enough to hurry through. Menus, panels and the keyboard are
 * short, and a faster repeat would only overshoot there. */
static bool long_list(const MpxApp *app) {
  if (app->menu_open || app->panel_depth > 0u)
    return false;
  switch (app->screen) {
  case MPX_SCREEN_LIBRARY:
  case MPX_SCREEN_LIST:
  case MPX_SCREEN_SEASON:
  case MPX_SCREEN_GUIDE:
    return true;
  default:
    return false;
  }
}

/* Held directions repeat, slowly at first and then faster. */
static uint32_t with_repeat(MpxApp *app, const MpxInputState *input) {
  enum {
    FIRST_MS = 420,
    NEXT_MS = 110,
    QUICK_MS = 66,
    QUICKEST_MS = 40,
    QUICK_AFTER_MS = 1500,
    QUICKEST_AFTER_MS = 3500
  };
  const uint32_t arrows =
      MPX_BTN_UP | MPX_BTN_DOWN | MPX_BTN_LEFT | MPX_BTN_RIGHT;
  uint32_t pressed = input->buttons_pressed;
  app->repeating = false;
  if ((pressed & arrows) != 0u || (input->buttons_held & arrows) == 0u) {
    app->held_since_ms = app->now_ms;
    app->repeat_ms = app->now_ms + FIRST_MS;
  } else if (app->now_ms >= app->repeat_ms) {
    const uint64_t held = app->now_ms - app->held_since_ms;
    const uint64_t pace = !long_list(app) || held < QUICK_AFTER_MS ? NEXT_MS
                          : held < QUICKEST_AFTER_MS               ? QUICK_MS
                                                                   : QUICKEST_MS;
    /* Keep the pace over frames that do not divide it, but never catch up. */
    app->repeat_ms += pace;
    if (app->repeat_ms <= app->now_ms)
      app->repeat_ms = app->now_ms + pace;
    app->repeating = true;
    pressed |= input->buttons_held & arrows;
  }
  return pressed;
}

uint32_t mpx_app_page_key(const MpxApp *app) {
  const char *const names[] = {app->item.rating_key, app->grid.list.path,
                               app->query, app->photo.path,
                               app->playing.rating_key,
                               app->stream_path};
  const uint32_t numbers[] = {
      (uint32_t)app->screen, app->stack_depth, app->library, app->tab,
      app->sort,             (uint32_t)app->request.kind,
      app->in_room};
  uint32_t hash = 2166136261u;
  for (size_t i = 0u; i < sizeof(numbers) / sizeof(numbers[0]); ++i)
    hash = (hash ^ numbers[i]) * 16777619u;
  for (size_t i = 0u; i < sizeof(names) / sizeof(names[0]); ++i) {
    for (const char *p = names[i]; *p != '\0'; ++p)
      hash = (hash ^ (uint8_t)*p) * 16777619u;
    hash = (hash ^ 0xFFu) * 16777619u;
  }
  return hash;
}

/* What stands behind a page about item: its artwork, or else its poster, cover or
 * photo. */
static const char *backdrop_of(const MpxCatalogItem *item) {
  if (item->art[0] != '\0')
    return item->art;
  return item->poster[0] != '\0' && item->type != MPX_ITEM_PHOTO ? item->poster
                                                                 : item->thumb;
}

/* A list's own picture, or that of the first title in it that has one. */
static const char *art_of_list(const MpxApp *app) {
  const MpxGrid *grid = &app->grid;
  if (*backdrop_of(&app->item) != '\0')
    return backdrop_of(&app->item);
  for (uint32_t i = 0u; i < grid->list.total && i < grid->list.cap; ++i) {
    const MpxCatalogItem *item = mpx_list_at(&grid->list, grid->items, i);
    if (item == NULL)
      break;
    if (*backdrop_of(item) != '\0')
      return backdrop_of(item);
  }
  /* Scrolled away, or still on its way. */
  return app->page_opened ? "" : app->ambient_next;
}

/* The artwork follows focus once it has rested for a moment. */
static void follow_focus(MpxApp *app) {
  enum { SETTLE_MS = 250 };
  const char *art = "";
  if (app->screen == MPX_SCREEN_GUIDE) {
    const MpxProgram *program = mpx_guide_focused(app);
    art = program != NULL ? program->art : "";
  } else {
    /* Somebody has no picture of their own but what they are in. */
    const bool person = app->screen == MPX_SCREEN_DETAIL &&
                        app->item.type == MPX_ITEM_PERSON;
    const MpxCatalogItem *item =
        person ? mpx_nav_shelf_item(app) : mpx_app_focused_item(app);
    /* With focus on a library's tabs or chips, the tile it goes back to. */
    if (item == NULL && app->screen == MPX_SCREEN_LIBRARY &&
        app->tab != MPX_TAB_RECOMMENDED)
      item = mpx_list_at(&app->grid.list, app->grid.items, app->grid.list.focus);
    if (!person && app->screen == MPX_SCREEN_DETAIL)
      art = backdrop_of(&app->item);
    else if (mpx_play_list_open(app) != NULL)
      art = art_of_list(app);
    else if (item != NULL)
      art = backdrop_of(item);
    else if (app->screen == MPX_SCREEN_SEASON)
      art = backdrop_of(&app->item); /* Until its episodes are there. */
    else if (!app->page_opened)
      art = app->ambient_next; /* Still loading, or not on an item. */
  }
  if (strcmp(art, app->ambient_next) != 0) {
    char next[MPX_APP_PATH_MAX];
    mpx_copy_text(next, sizeof(next), art);
    memcpy(app->ambient_next, next, sizeof(next));
    app->ambient_next_ms = app->now_ms;
  }
  /* A page never opens with the picture of the one before it. */
  if (app->page_opened && strcmp(app->ambient, app->ambient_next) != 0)
    app->ambient[0] = '\0';
  app->page_opened = false;
  bool first = app->ambient[0] == '\0' && app->ambient_next[0] != '\0';
  if (strcmp(app->ambient, app->ambient_next) != 0 &&
      (first || app->now_ms - app->ambient_next_ms >= SETTLE_MS)) {
    memcpy(app->ambient_last, app->ambient, sizeof(app->ambient));
    memcpy(app->ambient, app->ambient_next, sizeof(app->ambient));
    app->ambient_ms = app->now_ms;
  }
}

typedef struct Page {
  MpxPageTick tick;
  MpxPageRender render;
} Page;

static Page page_of(MpxScreen screen) {
  switch (screen) {
  case MPX_SCREEN_LIBRARY:
  case MPX_SCREEN_LIST:
    return (Page){mpx_page_library_tick, mpx_page_library_render};
  case MPX_SCREEN_LIBRARIES:
    return (Page){mpx_page_libraries_tick, mpx_page_libraries_render};
  case MPX_SCREEN_DETAIL:
    return (Page){mpx_page_item_tick, mpx_page_item_render};
  case MPX_SCREEN_SEASON:
    return (Page){mpx_page_season_tick, mpx_page_season_render};
  case MPX_SCREEN_SEARCH:
    return (Page){mpx_page_search_tick, mpx_page_search_render};
  case MPX_SCREEN_GUIDE:
    return (Page){mpx_page_guide_tick, mpx_page_guide_render};
  case MPX_SCREEN_ROOM:
    return (Page){mpx_page_room_tick, mpx_page_room_render};
  case MPX_SCREEN_PLAYER:
    return (Page){NULL, mpx_page_player_render};
  case MPX_SCREEN_ALBUM:
    return (Page){mpx_page_album_tick, mpx_page_album_render};
  case MPX_SCREEN_MUSIC:
    return (Page){mpx_page_music_tick, mpx_page_music_render};
  case MPX_SCREEN_PHOTO:
    return (Page){mpx_page_photo_tick, mpx_page_photo_render};
  case MPX_SCREEN_PIN_AUTH:
    return (Page){mpx_page_pin_tick, mpx_page_pin_render};
  case MPX_SCREEN_REACH:
    return (Page){mpx_page_reach_tick, mpx_page_reach_render};
  case MPX_SCREEN_HOME:
  default:
    return (Page){mpx_page_home_tick, mpx_page_home_render};
  }
}

/* Changes with anything Down can move on a page. */
static uint32_t place_of(const MpxApp *app) {
  const int browsed = app->screen == MPX_SCREEN_SEARCH ? mpx_search_browsed(app) : -1;
  const uint32_t parts[] = {
      (uint32_t)app->screen, app->row,  app->home_row,
      app->col,              app->tab,  app->key_index,
      app->grid.list.focus,  app->guide.focus,
      app->guide.cursor_s,   app->panel_depth,
      browsed >= 0 ? app->browse[browsed].list.focus : 0u};
  uint32_t hash = 2166136261u;
  for (size_t i = 0u; i < sizeof(parts) / sizeof(parts[0]); ++i)
    hash = (hash ^ parts[i]) * 16777619u;
  return hash;
}

/* The bar, which Down leads to from the end of any page. */
static uint32_t tick_song(MpxApp *app, uint32_t pressed) {
  if (!app->on_song || pressed == 0u)
    return pressed;
  if ((pressed & MPX_BTN_ACCEPT) != 0u)
    mpx_music_open(app);
  else if ((pressed & (MPX_BTN_UP | MPX_BTN_BACK)) != 0u)
    app->on_song = false;
  return 0u;
}

MpxStatus mpx_app_tick(MpxApp *app, const MpxInputState *input,
                       uint64_t now_ms) {
  enum { LOBBY_RETRY_MS = 10000 };
  static const MpxInputState idle;
  if (app == NULL)
    return MPX_ERR_INVALID_ARG;
  uint64_t delta_ms = now_ms > app->now_ms ? now_ms - app->now_ms : 0u;
  app->now_ms = now_ms;
  app->player_seek = false;
  mpx_reach_follow(app);
  const MpxRequestKind busy = app->request.kind;
  MpxInputState now = input != NULL ? *input : idle;
  mpx_idle_input(app, &now);
  mpx_touch_follow(app, &now, now_ms);
  const bool leaving = busy == MPX_REQUEST_PLAY || busy == MPX_REQUEST_TUNE ||
                       busy == MPX_REQUEST_OPEN_WATCHLISTED;
  const uint32_t edge = mpx_pointer_follow(app, &now, now_ms, !leaving);
  if (!leaving)
    now.buttons_pressed = mpx_pointer_take(app, now.buttons_pressed);
  now.buttons_pressed |= mpx_touch_take(app, leaving);
  uint32_t pressed = with_repeat(app, &now);
  if (edge != 0u) {
    pressed |= edge;
    app->repeating = true; /* It stops at the end, and never opens the menu. */
  }
  app->held = now.buttons_held | now.buttons_pressed;
  if (pressed != 0u)
    app->message_ms = 0u;

  if (busy == MPX_REQUEST_PLAY || busy == MPX_REQUEST_TUNE ||
      busy == MPX_REQUEST_OPEN_WATCHLISTED) {
    /* About to change the page. Back calls it off; nothing else applies. */
    if ((pressed & MPX_BTN_BACK) != 0u)
      app->request.kind = MPX_REQUEST_NONE;
    pressed = 0u;
  }
  mpx_music_tick(app);
  mpx_play_list_tick(app);
  if (mpx_music_has_button(app) && (pressed & MPX_BTN_PLAY_PAUSE) != 0u) {
    mpx_app_pause_song(app);
    pressed &= ~(uint32_t)MPX_BTN_PLAY_PAUSE;
  }
  if (app->panel_depth > 0u) {
    mpx_panel_tick(app, pressed);
    pressed = 0u;
  } else if (app->menu_open) {
    mpx_nav_tick_menu(app, pressed);
    pressed = 0u;
  }
  if (app->screen == MPX_SCREEN_PLAYER)
    mpx_player_follow_room(app);
  if (app->screen == MPX_SCREEN_ROOM &&
      app->now_ms - app->failed_ms >= LOBBY_RETRY_MS)
    app->player_failed = MPX_FAILURE_NONE;
  pressed = tick_song(app, pressed);
  const uint32_t place = place_of(app);
  if (app->screen == MPX_SCREEN_MUSIC && app->player_failed == MPX_FAILURE_NONE)
    mpx_player_scrubs(app, delta_ms);
  if (app->screen == MPX_SCREEN_PLAYER)
    mpx_page_player_tick(app, pressed, delta_ms);
  else if ((pressed != 0u || app->screen == MPX_SCREEN_SEARCH) &&
           !(mpx_app_gone(app) && mpx_page_gone_tick(app, pressed)))
    page_of(app->screen).tick(app, pressed);
  if ((pressed & MPX_BTN_DOWN) != 0u && !app->repeating &&
      mpx_music_barred(app) && place == place_of(app))
    app->on_song = true;
  if (app->screen != MPX_SCREEN_PLAYER && app->screen != MPX_SCREEN_PIN_AUTH &&
      app->screen != MPX_SCREEN_REACH) {
    mpx_known_recall(app);
    follow_focus(app);
  }
  return MPX_OK;
}

MpxStatus mpx_app_render(MpxApp *app, MpxDrawList *list,
                         uint32_t frame_time_us) {
  if (app == NULL || list == NULL)
    return MPX_ERR_INVALID_ARG;
  app->want_count = 0u;
  MpxUi ui = mpx_ui_begin(app, list);
  if (!mpx_idle_replaces(app)) {
    if (mpx_app_gone(app))
      mpx_page_gone_render(&ui);
    else
      page_of(app->screen).render(&ui);
    mpx_ui_song(&ui);
    if (app->panel_depth == 0u)
      mpx_ui_message(&ui);
    mpx_ui_menu(&ui);
    mpx_ui_panel(&ui);
    if (app->panel_depth > 0u)
      mpx_ui_message(&ui);
    mpx_pointer_draw(&ui);
  }
  mpx_ui_idle(&ui);
  if (ui.status != MPX_OK)
    return ui.status;
  if (app->request.kind != MPX_REQUEST_NONE)
    app->request.shown = true;

  app->perf.frame_index += 1u;
  app->perf.timestamp_ms = app->now_ms;
  app->perf.frame_time_us = frame_time_us > 0u ? frame_time_us : 16667u;
  app->perf.fps_milli =
      (uint32_t)(UINT64_C(1000000000) / app->perf.frame_time_us);
  app->perf.draw_cmd_count = (uint32_t)list->cmd_count;
  app->perf.mem_used_bytes = sizeof(MpxApp) + sizeof(MpxDrawList);
  app->perf.drift_ms = app->last_drift_ms;
  const MpxCatalogItem *item = mpx_app_focused_item(app);
  app->perf.active_media_kind = mpx_app_playing(app)
                                    ? app->player_kind
                                : item != NULL ? item->kind
                                               : MPX_MEDIA_MOVIE;
  return mpx_drawlist_validate_safe_area(list);
}

MpxStatus mpx_app_format_perf_json(const MpxApp *app, char *out_buf,
                                   size_t out_cap, size_t *out_written) {
  if (app == NULL)
    return MPX_ERR_INVALID_ARG;
  return mpx_perf_format_json(&app->perf, out_buf, out_cap, out_written);
}

/* ---- Offline catalog ----------------------------------------------------- */

typedef struct Demo {
  uint16_t art; /* Built-in texture; its backdrop is 1000 higher. */
  MpxItemType type;
  uint32_t minutes;
  uint8_t progress;
  uint8_t season, episode;
  const char *title, *show, *facts, *summary;
} Demo;

static const Demo demo_movies[] = {
    {101u, MPX_ITEM_MOVIE, 128u, 38u, 0u, 0u, "Solaris Drift", "",
     "2026 \xC2\xB7 PG-13",
     "A survey crew loses its way home and finds the signal that has been "
     "guiding it was never sent by Earth."},
    {102u, MPX_ITEM_MOVIE, 107u, 0u, 0u, 0u, "Glass Harbor", "",
     "2025 \xC2\xB7 R",
     "The last keeper of a northern light starts to see ships that went down "
     "a century ago."},
    {103u, MPX_ITEM_MOVIE, 135u, 72u, 0u, 0u, "Kestrel Run", "",
     "2024 \xC2\xB7 PG-13",
     "Two rival pilots have one night to carry the same letter across a "
     "burning desert."},
    {104u, MPX_ITEM_MOVIE, 99u, 15u, 0u, 0u, "Autumn Signal", "",
     "2024 \xC2\xB7 PG",
     "A radio operator falls in love with a voice that answers a day before "
     "she speaks."},
    {105u, MPX_ITEM_MOVIE, 117u, 0u, 0u, 0u, "Cobalt Express", "",
     "2023 \xC2\xB7 PG-13",
     "The night train makes an unscheduled stop, and one passenger more gets "
     "back on than got off."},
    {106u, MPX_ITEM_MOVIE, 103u, 90u, 0u, 0u, "North Star 77", "",
     "2022 \xC2\xB7 G",
     "Four winters under the aurora with the people who keep the longest road "
     "in the world open."},
};
static const Demo demo_shows[] = {
    {201u, MPX_ITEM_EPISODE, 53u, 62u, 2u, 4u, "Cold Apogee", "Orbital Line",
     "S2 \xC2\xB7 E4 \xC2\xB7 53m",
     "With the station in eclipse, the crew votes on who gets the last of the "
     "heat."},
    {202u, MPX_ITEM_EPISODE, 46u, 20u, 1u, 8u, "Dust Devil", "Red Mesa",
     "S1 \xC2\xB7 E8 \xC2\xB7 46m",
     "A storm erases the only road out on the day the sheriff decides to "
     "leave."},
    {203u, MPX_ITEM_EPISODE, 28u, 0u, 4u, 2u, "Graveyard", "Night Shift",
     "S4 \xC2\xB7 E2 \xC2\xB7 28m",
     "The new hire insists the ward on the fourth floor is empty."},
    {204u, MPX_ITEM_EPISODE, 57u, 85u, 3u, 1u, "Winter Tide", "Fjord Watch",
     "S3 \xC2\xB7 E1 \xC2\xB7 57m",
     "A boat drifts in with its table set for four and nobody aboard."},
    {205u, MPX_ITEM_EPISODE, 43u, 0u, 1u, 3u, "Shortwave", "Signal Corps",
     "S1 \xC2\xB7 E3 \xC2\xB7 43m",
     "A coded weather report changes the course of a battle."},
    {206u, MPX_ITEM_EPISODE, 49u, 44u, 2u, 9u, "Zero Hour", "Citadel Nine",
     "S2 \xC2\xB7 E9 \xC2\xB7 49m",
     "The city's clocks stop, one district at a time."},
};

static MpxCatalogItem demo_item(const Demo *demo) {
  MpxCatalogItem item = {.type = demo->type,
                         .kind = demo->type == MPX_ITEM_EPISODE
                                     ? MPX_MEDIA_TV
                                     : MPX_MEDIA_MOVIE,
                         .duration_ms = demo->minutes * 60000u,
                         .progress_pct = demo->progress,
                         .season = demo->season,
                         .episode = demo->episode};
  mpx_copy_text(item.title, sizeof(item.title), demo->title);
  mpx_copy_text(item.show_title, sizeof(item.show_title), demo->show);
  mpx_copy_text(item.summary, sizeof(item.summary), demo->summary);
  mpx_copy_text(item.metadata, sizeof(item.metadata), demo->facts);
  char time[32];
  if (demo->type == MPX_ITEM_EPISODE) {
    (void)mpx_format_episode_code(demo->season, demo->episode, item.subtitle,
                                  sizeof(item.subtitle));
  } else {
    /* The year, and after the dot who it is for. */
    mpx_copy_text(item.subtitle, 5u, demo->facts);
    mpx_copy_text(item.metadata, 5u, demo->facts);
    mpx_copy_text(item.rating, sizeof(item.rating), demo->facts + 8);
    (void)mpx_format_duration(item.duration_ms, time, sizeof(time));
    if (demo->progress == 0u)
      mpx_join_text(item.metadata, sizeof(item.metadata), time);
  }
  if (demo->progress > 0u) {
    (void)mpx_format_remaining_time(
        item.duration_ms,
        (uint64_t)item.duration_ms * demo->progress / 100u, time, sizeof(time));
    mpx_join_text(item.metadata, sizeof(item.metadata), time);
  }
  snprintf(item.poster, sizeof(item.poster), "#%u", (unsigned)demo->art);
  snprintf(item.thumb, sizeof(item.thumb), "#%u", (unsigned)demo->art + 1000u);
  snprintf(item.art, sizeof(item.art), "#%u", (unsigned)demo->art + 1000u);
  return item;
}

static void demo_shelf(MpxShelf *shelf, const char *heading, MpxTileShape shape,
                       const Demo *rows, size_t count) {
  mpx_list_init(&shelf->list, shelf->items, MPX_APP_SHELF_ITEMS,
                MPX_APP_SHELF_PAGE, shape, heading);
  for (size_t i = 0u; i < count; ++i) {
    MpxCatalogItem item = demo_item(&rows[i]);
    mpx_list_put(&shelf->list, shelf->items, (uint32_t)i, &item);
  }
  shelf->list.total = (uint32_t)count;
  shelf->list.load = MPX_LOAD_READY;
}

static void demo_seat(MpxApp *app, const char *device, const char *name,
                      bool present, bool ready) {
  MpxRoomSeat *seat = &app->seats[app->seat_count++];
  memset(seat, 0, sizeof(*seat));
  seat->participant.plex_user_id = 100u + app->seat_count;
  seat->participant.is_present = present;
  seat->participant.can_create_room = present;
  seat->ready = ready;
  mpx_copy_text(seat->participant.device_id,
                sizeof(seat->participant.device_id), device);
  mpx_copy_text(seat->display_name, sizeof(seat->display_name), name);
}

MpxStatus mpx_app_seed_demo(MpxApp *app) {
  if (app == NULL)
    return MPX_ERR_INVALID_ARG;
  char device[MPX_DEVICE_ID_MAX];
  mpx_copy_text(device, sizeof(device), app->sync.local_device_id);
  app->screen = app->prev_screen = MPX_SCREEN_HOME;
  app->stack_depth = app->panel_depth = 0u;
  app->menu_open = app->in_room = app->music_on = app->on_song = false;
  app->request.kind = MPX_REQUEST_NONE;
  app->authenticated = app->is_demo_mode = true;
  mpx_copy_text(app->pin_code, sizeof(app->pin_code), "K7M4");
  mpx_copy_text(app->profile_name, sizeof(app->profile_name), "Augie");
  mpx_copy_text(app->server_name, sizeof(app->server_name), "Offline Demo");

  static const MpxLibrary libraries[] = {{.key = "1",
                                          .title = "Movies",
                                          .type = MPX_ITEM_MOVIE,
                                          .kind = MPX_MEDIA_MOVIE,
                                          .pinned = true,
                                          .art = "#1102"},
                                         {.key = "2",
                                          .title = "TV Shows",
                                          .type = MPX_ITEM_SHOW,
                                          .kind = MPX_MEDIA_TV,
                                          .pinned = true,
                                          .art = "#1201"}};
  memcpy(app->libraries, libraries, sizeof(libraries));
  app->library_count = sizeof(libraries) / sizeof(libraries[0]);
  app->has_live_tv = false;
  app->libraries_load = app->home_load = MPX_LOAD_READY;

  enum { MOVIES = sizeof(demo_movies) / sizeof(demo_movies[0]) };
  Demo started[3] = {demo_movies[0], demo_shows[0], demo_movies[2]};
  demo_shelf(&app->home[0], "Continue Watching", MPX_SHAPE_STILL, started, 3u);
  demo_shelf(&app->home[1], "Recently Added Movies", MPX_SHAPE_POSTER,
             demo_movies, MOVIES);
  demo_shelf(&app->home[2], "Recently Added TV", MPX_SHAPE_POSTER, demo_shows,
             sizeof(demo_shows) / sizeof(demo_shows[0]));
  app->home_count = 3u;
  app->home_shown = true;
  app->home_row = 0u;

  app->playing = demo_item(&demo_movies[0]);
  app->item = app->playing;
  app->player_kind = MPX_MEDIA_MOVIE;
  app->player_pos_ms = 1420000u;
  app->player_dur_ms = app->playing.duration_ms;
  app->player_paused = false;
  app->hud = MPX_HUD_BAR;
  app->hud_until_ms = UINT64_MAX;

  (void)mpx_sync_init(&app->sync, device, 12u, false, app->player_pos_ms,
                      app->now_ms, mpx_drift_config_default());
  app->last_drift_ms = 12;
  app->sync_ok = true;
  app->room_host = true;
  app->seat_count = app->local_seat_index = 0u;
  demo_seat(app, device, "You", true, true);
  demo_seat(app, "rune-desktop-01", "Augie", true, true);
  demo_seat(app, "tvos-livingroom", "Maya", true, true);
  demo_seat(app, "demo-web-04", "Kai", false, false);
  return MPX_OK;
}
