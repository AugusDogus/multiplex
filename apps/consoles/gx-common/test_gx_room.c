/* Drive the private GX frame loop with a scripted Together and SyncPlay HAL. */
#define _POSIX_C_SOURCE 200809L
#include "gx_app.c"
#include <assert.h>

static const char *rooms, *frame;
static unsigned requests, leaves, connections, claims, file_sets, lists, readies;
static char claim[256];
static char last_ready[128];
static bool disconnect_next;

static MpxStatus request(void *ctx, const char *method, const char *url,
                         const char *headers, const uint8_t *body, size_t len,
                         uint8_t *buf, size_t cap, MpxHttpResponse *resp) {
  (void)ctx;
  (void)headers;
  ++requests;
  if (strstr(url, "/transcode/universal/") || strstr(url, "/metadata/42")) {
    /* Nothing opens in this test; media state is set by hand. */
    *resp = (MpxHttpResponse){.status_code = 404};
    return MPX_OK;
  }
  if (!strcmp(method, "DELETE")) {
    assert(!body && !len && !strcmp(url, "https://together.plex.tv/rooms/B"));
    ++leaves;
    *resp = (MpxHttpResponse){.status_code = 204};
    return MPX_OK;
  }
  assert(!strcmp(method, "GET") && !body && !len);
  static const char one[] = "https://together.plex.tv/rooms/";
  if (!strncmp(url, one, strlen(one))) {
    /* A room to come back to, unless it has ended meanwhile. */
    char code[16];
    snprintf(code, sizeof(code), "\"code\":\"%s\"", url + strlen(one));
    const char *listed = strchr(rooms, '[') + 1;
    const size_t n = strlen(listed) - strlen("]}");
    const bool is_there = strstr(listed, code) != NULL;
    assert(n <= cap);
    memcpy(buf, listed, n);
    *resp = (MpxHttpResponse){.status_code = is_there ? 200 : 404,
                              .body_len = is_there ? n : 0u};
    return MPX_OK;
  }
  assert(!strcmp(url, "https://together.plex.tv/rooms"));
  assert(rooms && strlen(rooms) <= cap);
  memcpy(buf, rooms, strlen(rooms));
  *resp = (MpxHttpResponse){.status_code = 200, .body_len = strlen(rooms)};
  return MPX_OK;
}

static MpxStatus connect_room(void *ctx, const char *url, uint32_t *handle) {
  (void)ctx;
  assert(!strcmp(url, "wss://syncplay.plex.tv/ws"));
  *handle = ++connections;
  return MPX_OK;
}

static MpxStatus send_frame(void *ctx, uint32_t handle, const uint8_t *buf,
                            size_t len) {
  (void)ctx;
  assert(handle == connections && len < sizeof(claim));
  char json[sizeof(claim)];
  memcpy(json, buf, len);
  json[len] = 0;
  /* Live syncplay.plex.tv must never receive banned keys or commandId. */
  assert(!strstr(json, "\"Ping\"") && !strstr(json, "\"Pong\"") &&
         !strstr(json, "\"Chat\"") && !strstr(json, "\"Reaction\"") &&
         !strstr(json, "\"commandId\""));
  if (strstr(json, "\"Hello\"")) {
    assert(strstr(json, handle == 1 ? "\"name\":\"A\"" : "\"name\":\"B\""));
  } else if (strstr(json, "\"Set\"") && strstr(json, "\"file\"")) {
    assert(strstr(json, "server://pms/com.plexapp.plugins.library/library/"
                        "metadata/42"));
    ++file_sets;
  } else if (strstr(json, "\"Set\"") && strstr(json, "\"ready\"")) {
    strcpy(last_ready, json);
    ++readies;
  } else if (!strcmp(json, "{\"List\":{}}")) {
    ++lists;
  } else {
    assert(strstr(json, "\"State\""));
    strcpy(claim, json);
    ++claims;
  }
  return MPX_OK;
}

static MpxStatus poll_frame(void *ctx, uint32_t handle, uint8_t *buf,
                            size_t cap, size_t *len) {
  (void)ctx;
  assert(handle == connections);
  if (disconnect_next) {
    disconnect_next = false;
    return MPX_ERR_IO;
  }
  if (!frame)
    return MPX_ERR_INCOMPLETE;
  *len = strlen(frame);
  assert(*len <= cap);
  memcpy(buf, frame, *len);
  frame = NULL;
  return MPX_OK;
}

static MpxStatus close_room(void *ctx, uint32_t handle) {
  (void)ctx;
  assert(handle == connections);
  return MPX_OK;
}

static MpxConsoleAppState *const g = &mpx_console_state;

static void update_room(uint64_t now_ms) {
  g->now_ms = g->app.now_ms = now_ms;
  mpx_console_update_room(g, &g_hal.media);
}

/* Input and Watch Together, without the media step: no server is playing. */
static void tick(uint32_t buttons, uint64_t now_ms) {
  const MpxInputState input = {.buttons_pressed = buttons};
  g->now_ms = now_ms;
  assert(mpx_app_tick(&g->app, &input, now_ms) == MPX_OK);
  if (g->app.player_seek)
    assert(g_hal.media.seek_ms(g_hal.media.ctx, g->app.player_pos_ms) ==
           MPX_OK);
  mpx_console_update_room(g, &g_hal.media);
}

/* The loader finds the room, as it does behind the lobby's spinner. */
static void find_room(void) {
  MpxLoaderEvent event;
  g->app.request.shown = true;
  assert(mpx_loader_step(&g->loader, &g->plex, &g->app, &event) == MPX_OK);
}

int main(void) {
  MpxNetHal net = {.http_request = request,
                   .ws_connect = connect_room,
                   .ws_send = send_frame,
                   .ws_poll = poll_frame,
                   .ws_close = close_room};
  const MpxAppConfig cfg = {"gamecube", "gx", MPX_TIER_4, 0u, MPX_PAD_GAMECUBE, false};
  assert(mpx_app_init(&g->app, &cfg, 0) == MPX_OK &&
         mpx_app_set_screen(&g->app, MPX_SCREEN_HOME) == MPX_OK);
  assert(mpx_plex_init(&g->plex, net, (MpxStorageHal){0}, "https://plex.tv",
                       "gx", g->plex_io, sizeof(g->plex_io)) == MPX_OK);
  strcpy(g->plex.token, "test");
  strcpy(g->plex.machine_id, "pms");
  g->plex.account_id = 2u;
  strcpy(g->together_url, "https://together.plex.tv");
  strcpy(g->loader.together_url, "https://together.plex.tv");
  strcpy(g->syncplay_url, "https://syncplay.plex.tv");
  g->link = MPX_CONSOLE_LINK_ONLINE;
  g->player = &g_gx.media_ctx;
  g->hal = &g_hal;
  uint8_t buffer[64];
  assert(mpx_player_init(&g_gx.media_ctx, net, NULL, buffer, sizeof(buffer),
                         &g_hal.media) == MPX_OK);

  /* A key that is not one never reaches the wire. */
  MpxCatalogItem item = {.type = MPX_ITEM_MOVIE,
                         .kind = MPX_MEDIA_MOVIE,
                         .duration_ms = 7200000u,
                         .rating_key = "bad/key",
                         .title = "Film"};
  mpx_app_open_room(&g->app, &item, NULL);
  find_room();
  assert(!requests && !g->app.in_room && g->app.message[0]);

  strcpy(item.rating_key, "42");
  rooms = "{\"rooms\":[{\"code\":\"A\",\"sourceUri\":"
          "\"server://pms/library/metadata/42\","
          "\"users\":[{\"id\":1,\"title\":\"Host\"}]}]}";
  mpx_app_open_room(&g->app, &item, NULL);
  assert(g->app.screen == MPX_SCREEN_ROOM);
  find_room();
  assert(!strcmp(g->app.room_code, "A") && !g->app.room_host);

  /* The title is buffered in the lobby, and the room is already playing. */
  strcpy(g->playing_key, "42");
  g_gx.media_ctx.state = MPX_PLAYER_PLAYING;
  frame = "{\"State\":{\"commandId\":7,\"playstate\":{\"paused\":false,"
          "\"position\":12}}}";
  update_room(1000);
  assert(g->app.room_linked && g->app.sync.command_id == 7 &&
         !g->app.sync.paused && file_sets == 1 && lists == 1 &&
         g->app.seat_count == 2);
  assert(g->app.screen == MPX_SCREEN_PLAYER);
  /* Inbound List updates live roster readiness and presence. */
  frame = "{\"List\":{\"A\":{\"Host\":{\"isReady\":true},"
          "\"gx\":{\"isReady\":false}}}}";
  update_room(1050);
  assert(g->app.seats[0].ready && !g->app.seats[1].ready);

  /* A dropped link keeps the viewer watching and finds the room again. */
  disconnect_next = true;
  update_room(1100);
  assert(!g->plex.ws_connected && !g->app.room_linked && g->app.in_room &&
         g->app.screen == MPX_SCREEN_PLAYER);
  rooms = "{\"rooms\":[{\"code\":\"B\",\"sourceUri\":"
          "\"server://pms/library/metadata/42\"}]}";
  frame = "{\"State\":{\"commandId\":0,\"playstate\":{\"paused\":true,"
          "\"position\":3}}}";
  update_room(3000);
  assert(g->app.request.kind == MPX_REQUEST_ROOM);
  find_room();
  update_room(3010);
  assert(connections == 2 && !claims && g->app.sync.command_id == 0 &&
         g->app.sync.paused && g_gx.media_ctx.state == MPX_PLAYER_PAUSED &&
         g_gx.media_ctx.position_ms == 3000);

  /* Playback readiness automatically emits SyncPlay Set.ready over WS in live
   * mode. */
  assert(readies >= 1 && strstr(last_ready, "\"isReady\":true"));
  g_gx.media_ctx.state = MPX_PLAYER_IDLE;
  update_room(3050);
  assert(strstr(last_ready, "\"isReady\":false"));
  g_gx.media_ctx.state = MPX_PLAYER_PAUSED;
  update_room(3060);
  assert(strstr(last_ready, "\"isReady\":true"));

  /* Unacknowledged local claims roll back cleanly on disconnect so stale
   * pre-disconnect claims are never blindly replayed over newer room state. */
  tick(MPX_BTN_PLAY_PAUSE, 3100);
  tick(MPX_BTN_PLAY_PAUSE, 3200);
  assert(claims == 2 && strstr(claim, "\"client\":2") &&
         strstr(claim, "\"paused\":true") && strstr(claim, "\"doSeek\":false"));
  disconnect_next = true;
  update_room(3300);
  assert(!g->plex.ws_connected &&
         g->app.sync.authority == MPX_AUTH_CONFIRMED &&
         g->app.sync.command_id == 0 && g->app.sync.paused &&
         g->app.player_paused);
  update_room(5000);
  find_room();
  update_room(5010);
  assert(connections == 3 && claims == 2 && g->app.sync.command_id == 0 &&
         g->app.sync.authority == MPX_AUTH_CONFIRMED && g->app.sync.paused);
  update_room(5100);
  assert(claims == 2);

  /* A skip is one claim, sent when the presses stop: 3 + 30 seconds. */
  tick(MPX_BTN_R1, 5200);
  assert(claims == 2 && g->app.scrubbing);
  tick(0u, 5700);
  assert(claims == 3 && strstr(claim, "\"client\":1") &&
         strstr(claim, "\"doSeek\":true") &&
         strstr(claim, "\"position\":33.000") &&
         strstr(claim, "\"clientLatencyCalculation\":5.700"));
  disconnect_next = true;
  update_room(5800);
  assert(!g->plex.ws_connected &&
         g->app.sync.authority == MPX_AUTH_CONFIRMED &&
         g->app.sync.command_id == 0);
  update_room(7000);
  find_room();
  update_room(7010);
  assert(connections == 4 && claims == 3 &&
         g->app.sync.authority == MPX_AUTH_CONFIRMED &&
         g->app.sync.command_id == 0);
  tick(MPX_BTN_ACCEPT, 7100);
  assert(claims == 4 && strstr(claim, "\"doSeek\":false") &&
         strstr(claim, "\"paused\":false"));

  /* Leaving while disconnected deletes the live room and makes re-entry fresh:
   * out of the controls, to the lobby, and out of the room. */
  disconnect_next = true;
  update_room(7200);
  for (uint64_t at = 7300; g->app.screen == MPX_SCREEN_PLAYER; at += 10)
    tick(MPX_BTN_BACK, at);
  assert(g->app.screen == MPX_SCREEN_ROOM && g->app.in_room && !leaves);
  tick(MPX_BTN_BACK, 7330);
  assert(leaves == 1 && g->app.screen == MPX_SCREEN_HOME && !g->app.in_room);
  mpx_app_open_room(&g->app, &item, NULL);
  find_room();
  update_room(7400);
  assert(connections == 5 && claims == 4 && g->app.sync.command_id == 0 &&
         g->app.sync.authority == MPX_AUTH_CONFIRMED);
  /* Closing the console is not leaving: the room stays in the viewer's list. */
  mpx_console_close_room(g, false);
  assert(!g->plex.ws_connected && leaves == 1);
  puts("PASS: GX live SyncPlay compliance, rollback on disconnect and leave");
}
