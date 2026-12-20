/* Drive the private GX frame loop with a scripted Together and SyncPlay HAL. */
#include "gx_app.c"
#include <assert.h>

static const char *rooms, *frame;
static unsigned requests, connections, claims;
static char claim[256];
static bool disconnect_next;

static MpxStatus request(void *ctx, const char *method, const char *url,
                         const char *headers, const uint8_t *body, size_t len,
                         uint8_t *buf, size_t cap, MpxHttpResponse *resp) {
  (void)ctx;
  (void)headers;
  ++requests;
  assert(!strcmp(method, "GET") && !body && !len);
  assert(!strcmp(url, "https://together.plex.tv/rooms"));
  assert(rooms && strlen(rooms) <= cap);
  memcpy(buf, rooms, strlen(rooms));
  *resp = (MpxHttpResponse){200, strlen(rooms)};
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
  if (strstr(json, "\"Hello\"")) {
    assert(strstr(json, handle == 1 ? "\"name\":\"A\"" : "\"name\":\"B\""));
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

int main(void) {
  MpxNetHal net = {.http_request = request,
                   .ws_connect = connect_room,
                   .ws_send = send_frame,
                   .ws_poll = poll_frame,
                   .ws_close = close_room};
  assert(mpx_plex_init(&g_plex, net, (MpxStorageHal){0}, "https://plex.tv",
                       "gx", g_plex_io_buf, sizeof(g_plex_io_buf)) == MPX_OK);
  strcpy(g_plex.token, "test");
  strcpy(g_plex.machine_id, "pms");
  g_live = g_app.authenticated = true;
  g_app.screen = MPX_SCREEN_ROOM;
  assert(find_room() == MPX_ERR_NOT_FOUND && !requests);
  g_app.shelves[0].item_count = 1;
  MpxCatalogItem *item = &g_app.shelves[0].items[0];
  strcpy(item->rating_key, "bad/key");
  assert(find_room() == MPX_ERR_NOT_FOUND && !requests);
  strcpy(item->rating_key, "42");
  g_plex.machine_id[0] = 0;
  assert(find_room() == MPX_ERR_NOT_FOUND && !requests);
  strcpy(g_plex.machine_id, "pms");

  uint8_t buffer[64];
  assert(mpx_player_init(&g_gx.media_ctx, net, NULL, buffer, sizeof(buffer),
                         &g_hal.media) == MPX_OK);
  g_gx.initialized = g_app.player_in_room = true;
  g_gx.media_ctx.state = MPX_PLAYER_PLAYING;
  rooms = "{\"rooms\":[{\"code\":\"A\",\"sourceUri\":"
          "\"server://pms/library/metadata/42\"}]}";
  frame = "{\"State\":{\"commandId\":7,\"playstate\":{\"paused\":false,"
          "\"position\":12}}}";
  update_room(1000);
  assert(g_app.sync.command_id == 7 && !g_app.sync.paused);
  disconnect_next = true;
  update_room(1100);
  assert(!g_plex.ws_connected && g_app.screen == MPX_SCREEN_ROOM);
  rooms = "{\"rooms\":[{\"code\":\"B\",\"sourceUri\":"
          "\"server://pms/library/metadata/42\"}]}";
  frame = "{\"State\":{\"commandId\":0,\"playstate\":{\"paused\":true,"
          "\"position\":3}}}";
  update_room(3000);
  assert(connections == 2 && !claims && g_app.sync.command_id == 0 &&
         g_app.sync.paused && g_gx.media_ctx.state == MPX_PLAYER_PAUSED &&
         g_gx.media_ctx.position_ms == 3000);

  MpxInputState toggle = {.buttons_pressed = MPX_BTN_PLAY_PAUSE};
  tick(toggle, 3100, 0);
  tick(toggle, 3200, 0);
  assert(claims == 2 && strstr(claim, "\"commandId\":2") &&
         strstr(claim, "\"paused\":true") && strstr(claim, "\"doSeek\":false"));
  disconnect_next = true;
  update_room(3300);
  assert(!g_plex.ws_connected);
  update_room(5000);
  assert(connections == 3 && claims == 3 && g_app.sync.command_id == 2 &&
         g_app.sync.authority == MPX_AUTH_CLAIMED && g_app.sync.paused &&
         strstr(claim, "\"commandId\":2") && strstr(claim, "\"paused\":true") &&
         strstr(claim, "\"doSeek\":false") &&
         strstr(claim, "\"clientLatencyCalculation\":5.000"));
  update_room(5100);
  assert(claims == 3);
  tick((MpxInputState){.buttons_pressed = MPX_BTN_R1}, 5200, 0);
  assert(claims == 4 && strstr(claim, "\"doSeek\":true") &&
         strstr(claim, "\"position\":13.000"));
  disconnect_next = true;
  update_room(5300);
  update_room(7000);
  assert(connections == 4 && claims == 5 && strstr(claim, "\"commandId\":3") &&
         strstr(claim, "\"doSeek\":true"));
  g_app.room_zone = MPX_ROOM_FOCUS_SYNC_PLAY;
  tick((MpxInputState){.buttons_pressed = MPX_BTN_ACCEPT}, 7100, 0);
  assert(claims == 6 && strstr(claim, "\"doSeek\":false") &&
         strstr(claim, "\"paused\":false"));

  /* Leaving while disconnected makes even the same code a fresh entry. */
  disconnect_next = true;
  update_room(7200);
  tick((MpxInputState){.buttons_pressed = MPX_BTN_BACK}, 7300, 0);
  tick((MpxInputState){.buttons_pressed = MPX_BTN_MENU}, 7400, 0);
  assert(connections == 5 && claims == 6 && g_app.sync.command_id == 0 &&
         g_app.sync.authority == MPX_AUTH_CONFIRMED);
  puts("PASS: GX media guard, replacement room, reconnect and claim intent");
}
