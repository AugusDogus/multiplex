/*
 * Host Contract Verification Suite for All 12 Console Hardware HALs
 * Verifies every console HAL compiles under strict C11, binds all 6 HAL
 * interfaces, drives the real zero-malloc net (HTTP + RFC 6455 WebSocket),
 * media (HLS + MPEG-TS demux), PCM ring audio, and KV storage subsystems
 * against an in-process loopback server, keeps TLS and host input honestly
 * fail-closed (MPX_ERR_UNSUPPORTED), and performs real GPU draw-list state
 * transitions (GIF EOP framing, NV097 headers, quad rings).
 */
#define _POSIX_C_SOURCE 200809L
#include "../../../apps/consoles/host-sim/scenes.h"
#include "mpx_app.h"
#include "mpx_core.h"
#include "mpx_hal.h"
#include "mpx_http.h"
#include "mpx_ws.h"

static const char *auth_url;
#define MPX_PLEX_AUTH_URL auth_url
#include "../../../apps/consoles/console_app.h"
#include "dreamcast_hal.h"
#include "gx_hal.h"
#include "jpeg_420.h"
#include "ps2_hal.h"
#include "ps3_hal.h"
#include "ps4_hal.h"
#include "ps5_hal.h"
#include "switch_hal.h"
#include "xbox360_hal.h"
#include "xbox_hal.h"
#include "xbox_one_hal.h"
#include "xbox_one_keys.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

static int g_fail = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "HAL CONTRACT FAIL [%s:%d]: %s\n", __FILE__, __LINE__,   \
              (msg));                                                          \
      g_fail++;                                                                \
    }                                                                          \
  } while (0)

/* ============================================================================
 * Loopback Plex Media Server + WebSocket echo (single POSIX thread)
 * ============================================================================ */

enum { TS_PACKETS = 4, TS_PACKET = 188 };
static uint8_t g_ts_clip[TS_PACKETS * TS_PACKET];

/* Server-thread state. Only read by main after pthread_join. */
static int g_server_fail = 0;
static unsigned g_server_segments = 0u;
static unsigned g_server_stops = 0u;
static unsigned g_server_ws_echoes = 0u;

#define SERVER_CHECK(cond, msg)                                                \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "HAL LOOPBACK SERVER FAIL [%s:%d]: %s\n", __FILE__,      \
              __LINE__, (msg));                                                \
      g_server_fail++;                                                         \
    }                                                                          \
  } while (0)

/* PAT -> PMT(0x1000) -> H.264 video PES (0x100) + MPEG audio PES (0x101),
 * PTS 1.4 s. Same program layout as packages/emulate/fixtures/clip0.mpegts. */
static void build_ts_clip(void) {
  static const uint8_t pat[] = {0x47, 0x40, 0x00, 0x10, 0x00, 0x00, 0xB0,
                                0x0D, 0x00, 0x01, 0xC1, 0x00, 0x00, 0x00,
                                0x01, 0xF0, 0x00, 0x2A, 0xB1, 0x04, 0xB2};
  static const uint8_t pmt[] = {0x47, 0x50, 0x00, 0x10, 0x00, 0x02, 0xB0, 0x17,
                                0x00, 0x01, 0xC1, 0x00, 0x00, 0xE1, 0x00, 0xF0,
                                0x00, 0x1B, 0xE1, 0x00, 0xF0, 0x00, 0x0F, 0xE1,
                                0x01, 0xF0, 0x00, 0x2F, 0x44, 0xB9, 0x9B};
  /* PES header: start code, stream id, length, '10' flags, PTS-only, PTS. */
  static const uint8_t video[] = {0x47, 0x41, 0x00, 0x10, 0x00, 0x00, 0x01,
                                  0xE0, 0x00, 0x00, 0x80, 0x80, 0x05, 0x21,
                                  0x00, 0x07, 0xD8, 0x61, 0x00, 0x00, 0x00,
                                  0x01, 0x09, 0xF0};
  /* 184-byte payload = 14-byte PES header + 170 data, so length = 8 + 170. */
  static const uint8_t audio[] = {0x47, 0x41, 0x01, 0x10, 0x00, 0x00,
                                  0x01, 0xC0, 0x00, 0xB2, 0x80, 0x80,
                                  0x05, 0x21, 0x00, 0x07, 0xD8, 0x61};
  memset(g_ts_clip, 0xFF, sizeof(g_ts_clip));
  memcpy(&g_ts_clip[0 * TS_PACKET], pat, sizeof(pat));
  memcpy(&g_ts_clip[1 * TS_PACKET], pmt, sizeof(pmt));
  memset(&g_ts_clip[2 * TS_PACKET + sizeof(video)], 0,
         TS_PACKET - sizeof(video));
  memcpy(&g_ts_clip[2 * TS_PACKET], video, sizeof(video));
  memset(&g_ts_clip[3 * TS_PACKET + sizeof(audio)], 0x5A,
         TS_PACKET - sizeof(audio));
  memcpy(&g_ts_clip[3 * TS_PACKET], audio, sizeof(audio));
}

static bool server_write(int fd, const void *data, size_t n) {
  const uint8_t *p = data;
  while (n > 0u) {
    ssize_t sent = send(fd, p, n, 0);
    if (sent <= 0) {
      return false;
    }
    p += sent;
    n -= (size_t)sent;
  }
  return true;
}

static void server_respond(int fd, const char *status, const char *type,
                           const void *body, size_t len) {
  char header[192];
  int n = snprintf(header, sizeof(header),
                   "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: "
                   "%zu\r\nConnection: close\r\n\r\n",
                   status, type, len);
  SERVER_CHECK(n > 0 && (size_t)n < sizeof(header), "response header fits");
  SERVER_CHECK(server_write(fd, header, (size_t)n) &&
                   server_write(fd, body, len),
               "response written");
}

/* Reads one complete client frame (masked, FIN) into payload. */
static bool server_read_frame(int fd, MpxWsFrame *f, uint8_t *payload,
                              size_t cap) {
  uint8_t frame[512];
  size_t have = 0u;
  while (have < sizeof(frame)) {
    ssize_t got = recv(fd, frame + have, sizeof(frame) - have, 0);
    if (got <= 0) {
      return false;
    }
    have += (size_t)got;
    size_t used = 0u;
    MpxStatus st =
        mpx_ws_decode_client_frame(frame, have, f, payload, cap, &used);
    if (st == MPX_ERR_INCOMPLETE) {
      continue;
    }
    return st == MPX_OK && used == have && f->masked && f->fin;
  }
  return false;
}

static void server_websocket(int fd, const char *req) {
  const char *key = strstr(req, "Sec-WebSocket-Key: ");
  SERVER_CHECK(key != NULL && strstr(req, "Upgrade: websocket\r\n") != NULL,
               "ws upgrade request carries key + Upgrade header");
  if (key == NULL) {
    return;
  }
  char nonce[25] = {0};
  char accept[29];
  char header[256];
  memcpy(nonce, key + strlen("Sec-WebSocket-Key: "), 24u);
  SERVER_CHECK(mpx_ws_compute_accept(nonce, accept, sizeof(accept)) == MPX_OK,
               "ws accept computed");
  int n = snprintf(header, sizeof(header),
                   "HTTP/1.1 101 Switching Protocols\r\nUpgrade: "
                   "websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: "
                   "%s\r\n\r\n",
                   accept);
  SERVER_CHECK(n > 0 && server_write(fd, header, (size_t)n), "ws 101 sent");

  MpxWsFrame f;
  uint8_t payload[256];
  uint8_t out[300];
  size_t out_len = 0u;
  SERVER_CHECK(server_read_frame(fd, &f, payload, sizeof(payload)) &&
                   f.opcode == MPX_WS_TEXT,
               "ws text frame received from HAL client");
  SERVER_CHECK(mpx_ws_encode_frame(MPX_WS_TEXT, false, 0u, payload,
                                   (size_t)f.payload_len, out, sizeof(out),
                                   &out_len) == MPX_OK &&
                   server_write(fd, out, out_len),
               "ws echo sent");
  g_server_ws_echoes++;
  SERVER_CHECK(server_read_frame(fd, &f, payload, sizeof(payload)) &&
                   f.opcode == MPX_WS_CLOSE,
               "ws close frame received from HAL client");
}

static unsigned g_settings_posts;

static void server_sidebar(int fd, char *req, size_t used, size_t cap) {
  static char settings[4096] =
      "[{\"id\":\"experience\",\"type\":\"json\",\"value\":\"{"
      "\\\"recentSearches\\\":["
      "\\\"caf\\u00e9\\\"],\\\"sidebarSettings\\\":{\\\"pinnedSources\\\":["
      "{\\\"machineIdentifier\\\":\\\"other\\\","
      "\\\"providerIdentifier\\\":\\\"com.plexapp.plugins.library\\\","
      "\\\"directoryID\\\":\\\"4\\\",\\\"custom\\\":42}],"
      "\\\"hasCompletedSetup\\\":true},\\\"homeSettings\\\":{\\\"x\\\":1}}\"}]";
  SERVER_CHECK(strstr(req, "Accept: application/json\r\n") &&
                   strstr(req, "X-Plex-Product: Plex Web\r\n") &&
                   strstr(req, "X-Plex-Version: ") &&
                   strstr(req, "X-Plex-Platform: ") &&
                   strstr(req, "X-Plex-Client-Identifier: hal\r\n") &&
                   strstr(req, "X-Plex-Token: fallback\r\n"),
               "Plex Web settings headers with fallback token");
  if (!strncmp(req, "GET ", 4)) {
    SERVER_CHECK(strstr(req, "/api/v2/user?includeSubscriptions=1&"
                             "includeProviders=1&includeSettings=1&"
                             "includeSharedSettings=1 HTTP/1.1"),
                 "shared settings query");
    char body[4200];
    int n = snprintf(body, sizeof(body), "{\"settings\":%s}", settings);
    server_respond(fd, "200 OK", "application/json", body, (size_t)n);
    return;
  }

  SERVER_CHECK(
      strstr(req, "POST /api/v2/user/settings?sharedSettings=1 HTTP/1.1") &&
          strstr(req, "Content-Type: application/json\r\n") &&
          strstr(req, "X-Plex-Session-Identifier: hal-pin\r\n"),
      "shared settings POST and session");
  char *body = strstr(req, "\r\n\r\n") + 4;
  const char *header = strstr(req, "Content-Length: ");
  size_t length;
  if (!header || sscanf(header, "Content-Length: %zu", &length) != 1 ||
      length >= cap - (size_t)(body - req)) {
    SERVER_CHECK(false, "bounded settings POST");
    return;
  }
  while (used < (size_t)(body - req) + length) {
    ssize_t got = recv(fd, req + used, cap - used - 1, 0);
    if (got <= 0) {
      SERVER_CHECK(false, "complete settings POST");
      return;
    }
    used += (size_t)got;
  }
  MpxStrSlice entries, entry;
  bool first = true, hidden;
  char experience[4096], id[32], type[16];
  SERVER_CHECK(mpx_json_find_str((MpxStrSlice){body, length}, "value", settings,
                                 sizeof(settings)) == MPX_OK,
               "POST envelope encodes settings as a string");
  entries = mpx_slice_from_cstr(settings);
  SERVER_CHECK(
      mpx_json_array_next(&entries, &first, &entry) == MPX_OK &&
          mpx_json_find_str(entry, "id", id, sizeof(id)) == MPX_OK &&
          !strcmp(id, "experience") &&
          mpx_json_find_str(entry, "type", type, sizeof(type)) == MPX_OK &&
          !strcmp(type, "json") &&
          mpx_json_find_bool(entry, "hidden", &hidden) == MPX_OK && hidden &&
          mpx_json_find_str(entry, "value", experience, sizeof(experience)) ==
              MPX_OK &&
          strstr(experience, "\"recentSearches\":[\"café\"]") &&
          strstr(experience, "\"homeSettings\":{\"x\":1}") &&
          strstr(experience, "\"hasCompletedSetup\":true") &&
          strstr(experience, "\"custom\":42") &&
          mpx_json_array_next(&entries, &first, &entry) == MPX_ERR_NOT_FOUND,
      "only experience changes, preserving siblings and foreign pins");
  ++g_settings_posts;
  server_respond(fd, "200 OK", "application/json", "{}", 2);
}

/* Returns false when the main thread asked the server to stop. */
static bool server_handle(int fd) {
  static bool decided;
  char req[8192];
  size_t used = 0u;
  req[0] = '\0';
  while (strstr(req, "\r\n\r\n") == NULL) {
    if (used + 1u >= sizeof(req)) {
      SERVER_CHECK(false, "request header fits");
      return true;
    }
    ssize_t got = recv(fd, req + used, sizeof(req) - 1u - used, 0);
    if (got <= 0) {
      SERVER_CHECK(false, "complete request header received");
      return true;
    }
    used += (size_t)got;
    req[used] = '\0';
  }

  if (strncmp(req, "GET /quit ", 10) == 0) {
    return false;
  }
  SERVER_CHECK(strstr(req, " HTTP/1.1\r\n") != NULL &&
                   strstr(req, "Host: 127.0.0.1:") != NULL,
               "HTTP/1.1 request with loopback Host header");
  if (strstr(req, " /api/v2/user")) {
    server_sidebar(fd, req, used, sizeof(req));
  } else if (strncmp(req, "GET /identity ", 14) == 0) {
    static const char body[] = "{\"MediaContainer\":{\"machineIdentifier\":"
                               "\"hal-test-pms\",\"version\":\"1.40.0\"}}";
    server_respond(fd, "200 OK", "application/json", body, sizeof(body) - 1u);
  } else if (strstr(req, "GET /photo/:/transcode?")) {
    SERVER_CHECK(strstr(req, "Accept: image/jpeg,image/png\r\n") &&
                     strstr(req, "X-Plex-Token: test-token\r\n"),
                 "PMS artwork request headers");
    if (strstr(req, "&url=%2Fmissing ")) {
      server_respond(fd, "200 OK", "image/svg+xml", "<svg/>", 6);
    } else {
      bool hero = strstr(req, "&url=%2Fart ") != NULL;
      unsigned w = 0u, h = 0u;
      SERVER_CHECK(sscanf(strstr(req, "width="), "width=%u&height=%u&", &w,
                          &h) == 2 &&
                       (hero ? (w == 240u && h == 136u) ||
                                   (w == 640u && h == 360u) ||
                                   (w == 960u && h == 540u)
                             : strstr(req, "&url=%2Fposter ") != NULL &&
                                   w >= 64u && w <= 256u && h * 2u + 6u >= w * 3u &&
                                   h * 2u <= w * 3u + 6u),
                   "PMS backdrop or 2:3 poster dimensions");
      server_respond(fd, "200 OK", "image/jpeg", jpeg_420, sizeof(jpeg_420));
    }
  } else if (strstr(req, "GET /video/:/transcode/universal/decision?")) {
    decided = strstr(req, "hasMDE=1&") != NULL &&
              strstr(req, "X-Plex-Platform: Web\r\n") != NULL;
    server_respond(fd, "200 OK", "application/json", "{}", 2u);
  } else if (strncmp(req, "GET /video/:/transcode/universal/start.m3u8?", 44) ==
             0) {
    SERVER_CHECK(decided, "Plex start.m3u8 only requested after a decision");
    const char *eol = strstr(req, " HTTP/1.1\r\n");
    const char *wait = strstr(req, "waitForSegments=1");
    SERVER_CHECK(wait != NULL && eol != NULL && wait < eol,
                 "Plex start.m3u8 only requested with waitForSegments=1");
    static const char playlist[] = "#EXTM3U\n#EXT-X-VERSION:3\n"
                                   "#EXT-X-TARGETDURATION:4\n"
                                   "#EXT-X-MEDIA-SEQUENCE:0\n"
                                   "#EXTINF:4.0,\n/video/segments/0.ts\n"
                                   "#EXT-X-ENDLIST\n";
    server_respond(fd, "200 OK", "application/vnd.apple.mpegurl", playlist,
                   sizeof(playlist) - 1u);
  } else if (strncmp(req, "GET /video/segments/0.ts ", 25) == 0) {
    g_server_segments++;
    server_respond(fd, "200 OK", "video/mp2t", g_ts_clip, sizeof(g_ts_clip));
  } else if (strstr(req,
                    "GET /video/:/transcode/universal/stop?session=hal ")) {
    g_server_stops++;
    server_respond(fd, "200 OK", "text/plain", "", 0u);
  } else if (strncmp(req, "GET /ws ", 8) == 0) {
    server_websocket(fd, req);
  } else {
    SERVER_CHECK(false, "unexpected request to loopback server");
    server_respond(fd, "404 Not Found", "text/plain", "", 0u);
  }
  return true;
}

typedef struct LoopbackServer {
  int listener;
  uint16_t port;
  pthread_t thread;
} LoopbackServer;

static void *server_main(void *arg) {
  LoopbackServer *srv = arg;
  for (;;) {
    int fd = accept(srv->listener, NULL, NULL);
    if (fd < 0) {
      SERVER_CHECK(false, "accept");
      return NULL;
    }
    /* Never let a misbehaving client wedge the suite. */
    struct timeval tv = {3, 0};
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    bool keep_going = server_handle(fd);
    close(fd);
    if (!keep_going) {
      return NULL;
    }
  }
}

static bool server_start(LoopbackServer *srv) {
  srv->listener = socket(AF_INET, SOCK_STREAM, 0);
  if (srv->listener < 0) {
    return false;
  }
  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t n = sizeof(addr);
  if (bind(srv->listener, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
      getsockname(srv->listener, (struct sockaddr *)&addr, &n) != 0 ||
      listen(srv->listener, 16) != 0) {
    close(srv->listener);
    return false;
  }
  srv->port = ntohs(addr.sin_port);
  if (pthread_create(&srv->thread, NULL, server_main, srv) != 0) {
    close(srv->listener);
    return false;
  }
  return true;
}

static bool server_stop(LoopbackServer *srv) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  bool sent = false;
  if (fd >= 0) {
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(srv->port);
    static const char quit[] = "GET /quit HTTP/1.1\r\n\r\n";
    sent = connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0 &&
           send(fd, quit, sizeof(quit) - 1u, 0) == (ssize_t)(sizeof(quit) - 1u);
  }
  bool joined = sent && pthread_join(srv->thread, NULL) == 0;
  if (fd >= 0) {
    close(fd);
  }
  close(srv->listener);
  return joined;
}

/* ============================================================================
 * Real subsystem verification (net, media, audio, storage, host input)
 * ============================================================================ */

static void verify_real_net(const char *name, MpxPlatformHal *hal,
                            uint16_t port) {
  static uint8_t resp_buf[512];
  char url[160];

  /* TLS is fail-closed until a hardware-proven TLS stack lands. */
  MpxHttpResponse http_resp = {999u, 999u, 999u};
  CHECK(hal->net.http_request(hal->net.ctx, "GET", "https://plex.tv/api/v2/pins",
                              NULL, NULL, 0u, resp_buf, sizeof(resp_buf),
                              &http_resp) == MPX_ERR_UNSUPPORTED,
        name);
  uint32_t ws_handle = 0u;
  CHECK(hal->net.ws_connect(hal->net.ctx, "wss://together.plex.tv",
                            &ws_handle) == MPX_ERR_UNSUPPORTED,
        name);

  /* Real loopback HTTP. */
  snprintf(url, sizeof(url), "http://127.0.0.1:%u/identity", (unsigned)port);
  http_resp = (MpxHttpResponse){0};
  CHECK(hal->net.http_request(hal->net.ctx, "GET", url, NULL, NULL, 0u,
                              resp_buf, sizeof(resp_buf) - 1u,
                              &http_resp) == MPX_OK,
        name);
  CHECK(http_resp.status_code == 200u && http_resp.body_len > 0u &&
            http_resp.body_len < sizeof(resp_buf),
        name);
  if (http_resp.body_len < sizeof(resp_buf)) {
    resp_buf[http_resp.body_len] = 0u;
    CHECK(strstr((const char *)resp_buf, "\"hal-test-pms\"") != NULL, name);
  }

  /* Round trip a real escaped settings body over each HAL's HTTP stack. */
  static uint8_t io[65536];
  MpxPlexClient plex;
  snprintf(url, sizeof(url), "http://127.0.0.1:%u", (unsigned)port);
  CHECK(mpx_plex_init(&plex, hal->net, hal->storage, url, "hal", io,
                      sizeof(io)) == MPX_OK,
        name);
  strcpy(plex.token, "fallback");
  strcpy(plex.machine_id, "0123456789abcdef0123456789abcdef01234567");
  MpxPlexPinnedSource anime = {.provider_id = "com.plexapp.plugins.library",
                               .directory_id = "4",
                               .title = "Anime \"HD\" \\ 日本",
                               .source_type = "show"};
  strcpy(anime.machine_id, plex.machine_id);
  CHECK(mpx_plex_toggle_pinned_source(&plex, &anime, true) == MPX_OK, name);
  MpxPlexPinnedSource pins[2] = {0};
  size_t count = 0;
  CHECK(mpx_plex_fetch_pinned_sources(&plex, pins, 2, &count) == MPX_OK &&
            count == 2 && !strcmp(pins[0].machine_id, "other") &&
            !strcmp(pins[1].machine_id, plex.machine_id) &&
            !strcmp(pins[1].title, anime.title) &&
            !strcmp(pins[1].source_type, "tv") &&
            !strcmp(pins[1].provider_id, "com.plexapp.plugins.library") &&
            !strcmp(pins[1].key, "source--tv--0123456789abcdef0123456789abcdef"
                                 "01234567--com.plexapp.plugins.library--4") &&
            !strcmp(pins[1].directory_id, "4"),
        name);
  /* Asking for what is already so changes nothing on the account. */
  CHECK(mpx_plex_toggle_pinned_source(&plex, &pins[1], true) == MPX_OK, name);
  CHECK(mpx_plex_toggle_pinned_source(&plex, &anime, false) == MPX_OK, name);
  CHECK(mpx_plex_toggle_pinned_source(&plex, &pins[1], false) == MPX_OK, name);
  CHECK(mpx_plex_fetch_pinned_sources(&plex, pins, 2, &count) == MPX_OK &&
            count == 1 && !strcmp(pins[0].machine_id, "other"),
        name);

  /* Real loopback RFC 6455 WebSocket round trip. */
  snprintf(url, sizeof(url), "ws://127.0.0.1:%u/ws", (unsigned)port);
  ws_handle = 0u;
  MpxStatus st = hal->net.ws_connect(hal->net.ctx, url, &ws_handle);
  CHECK(st == MPX_OK && ws_handle != 0u, name);
  if (st != MPX_OK) {
    return;
  }
  static const char hello[] = "{\"hal\":\"echo\"}";
  CHECK(hal->net.ws_send(hal->net.ctx, ws_handle, (const uint8_t *)hello,
                         sizeof(hello) - 1u) == MPX_OK,
        name);
  size_t ws_len = 0u;
  st = MPX_ERR_INCOMPLETE;
  const struct timespec tick = {0, 1000000};
  for (int i = 0; i < 3000 && st == MPX_ERR_INCOMPLETE; i++) {
    st = hal->net.ws_poll(hal->net.ctx, ws_handle, resp_buf, sizeof(resp_buf),
                          &ws_len);
    if (st == MPX_ERR_INCOMPLETE) {
      nanosleep(&tick, NULL);
    }
  }
  CHECK(st == MPX_OK && ws_len == sizeof(hello) - 1u &&
            memcmp(resp_buf, hello, ws_len) == 0,
        name);
  CHECK(hal->net.ws_close(hal->net.ctx, ws_handle) == MPX_OK, name);
}

static void verify_real_media(const char *name, MpxPlatformHal *hal,
                              uint16_t port) {
  char url[192];
  /* Plex universal transcode without waitForSegments=1 races segment 0. */
  snprintf(url, sizeof(url),
           "http://127.0.0.1:%u/video/:/transcode/universal/"
           "start.m3u8?session=hal",
           (unsigned)port);
  MpxStatus st = hal->media.open_stream(hal->media.ctx, MPX_MEDIA_MOVIE, url,
                                        0u);
  CHECK(st == MPX_ERR_PROTOCOL || st == MPX_ERR_INVALID_ARG, name);

  /* Fetches the playlist + segment 0 and demuxes real MPEG-TS packets. */
  snprintf(url, sizeof(url),
           "http://127.0.0.1:%u/video/:/transcode/universal/"
           "start.m3u8?session=hal&waitForSegments=1",
           (unsigned)port);
  st = hal->media.open_stream(hal->media.ctx, MPX_MEDIA_MOVIE, url, 0u);
  CHECK(st == MPX_OK, name);
  if (st != MPX_OK) {
    return;
  }
  uint64_t pos_ms = 999u;
  CHECK(hal->media.play(hal->media.ctx) == MPX_OK, name);
  CHECK(hal->media.set_rate_milli(hal->media.ctx, 1020) == MPX_OK, name);
  CHECK(hal->media.get_position_ms(hal->media.ctx, &pos_ms) == MPX_OK &&
            pos_ms == 0u,
        name);
  CHECK(hal->media.seek_ms(hal->media.ctx, 1000u) == MPX_OK, name);
  CHECK(hal->media.get_position_ms(hal->media.ctx, &pos_ms) == MPX_OK &&
            pos_ms == 1000u,
        name);
  CHECK(hal->media.pause(hal->media.ctx) == MPX_OK, name);
  CHECK(hal->media.close(hal->media.ctx) == MPX_OK, name);
}

static void verify_real_audio(const char *name, MpxPlatformHal *hal) {
  int16_t pcm[4] = {1000, -1000, 2000, -2000};
  CHECK(hal->audio.open_pcm(hal->audio.ctx, 48000u, 2u) == MPX_OK, name);
  CHECK(hal->audio.set_volume_milli(hal->audio.ctx, 800) == MPX_OK, name);
  CHECK(hal->audio.submit_pcm16(hal->audio.ctx, pcm, 2u) == MPX_OK, name);
  CHECK(hal->audio.close(hal->audio.ctx) == MPX_OK, name);
}

static void verify_real_storage(const char *name, MpxPlatformHal *hal) {
  static const uint8_t token[] = {'t', 'o', 'k', 0x00, 0xFF, '-', '9'};
  uint8_t out[32];
  size_t out_len = 999u;
  CHECK(hal->storage.write_blob(hal->storage.ctx, "../escape", token,
                                sizeof(token)) == MPX_ERR_INVALID_ARG,
        name);
  CHECK(hal->storage.read_blob(hal->storage.ctx, "../escape", out, sizeof(out),
                               &out_len) == MPX_ERR_INVALID_ARG,
        name);
  CHECK(hal->storage.write_blob(hal->storage.ctx, "plex_token", token,
                                sizeof(token)) == MPX_OK,
        name);
  CHECK(hal->storage.read_blob(hal->storage.ctx, "plex_token", out,
                               sizeof(out), &out_len) == MPX_OK &&
            out_len == sizeof(token) && memcmp(out, token, sizeof(token)) == 0,
        name);
  CHECK(hal->storage.delete_blob(hal->storage.ctx, "plex_token") == MPX_OK,
        name);
  CHECK(hal->storage.read_blob(hal->storage.ctx, "plex_token", out,
                               sizeof(out), &out_len) == MPX_ERR_NOT_FOUND,
        name);
}

static void verify_real_hal_subsystems(const char *name, MpxPlatformHal *hal,
                                       uint16_t port) {
  verify_real_net(name, hal, port);
  verify_real_media(name, hal, port);
  verify_real_audio(name, hal);
  verify_real_storage(name, hal);

  /* On host (no console controller SDK), input.poll stays honest. */
  MpxInputState inp;
  memset(&inp, 0xA5, sizeof(inp));
  CHECK(hal->input.poll(hal->input.ctx, &inp) == MPX_ERR_UNSUPPORTED, name);
  CHECK(inp.buttons_held == 0u && inp.buttons_pressed == 0u &&
            inp.stick_x == 0 && inp.stick_y == 0,
        name);
}

static void verify_artwork(MpxPlatformHal *hal, MpxApp *app, uint16_t port) {
  static MpxConsoleArtwork art;
  memset(&art, 0, sizeof(art));
  MpxPlexClient client;
  static uint8_t io[65536]; /* Pictures arrive in the response buffer. */
  char base[64];
  snprintf(base, sizeof(base), "http://127.0.0.1:%u", (unsigned)port);
  CHECK(mpx_plex_init(&client, hal->net, hal->storage, base, "hal", io,
                      sizeof(io)) == MPX_OK,
        "artwork client");
  strcpy(client.token, "test-token");
  /* Home with one shelf: a title with artwork, and one whose poster the
   * server cannot make. */
  MpxShelf *shelf = &app->home[0];
  mpx_list_init(&shelf->list, shelf->items, MPX_APP_SHELF_ITEMS,
                MPX_APP_SHELF_PAGE, MPX_SHAPE_POSTER, "Recently Added");
  static const MpxCatalogItem rows[] = {
      {.rating_key = "1", .title = "One", .art = "/art", .poster = "/poster"},
      {.rating_key = "2", .title = "Two", .poster = "/missing"}};
  mpx_list_put(&shelf->list, shelf->items, 0u, &rows[0]);
  mpx_list_put(&shelf->list, shelf->items, 1u, &rows[1]);
  shelf->list.total = 2u;
  shelf->list.load = app->home_load = MPX_LOAD_READY;
  app->home_count = 1u;
  CHECK(mpx_app_set_screen(app, MPX_SCREEN_HOME) == MPX_OK, "live home");

  static MpxDrawList list;
  static const char *const first[] = {"/poster", "/art", "/missing"};
  static const unsigned want_loaded[] = {1u, 2u, 2u}, want_failed[] = {0u, 0u, 1u};
  for (size_t i = 0; i < 3; ++i) {
    CHECK(mpx_app_tick(app, NULL, app->now_ms + 16u) == MPX_OK &&
              mpx_app_render(app, &list, 16667u) == MPX_OK,
          "home asks for what it shows");
    CHECK(app->want_count == 3u - i, "one request fewer each frame");
    CHECK(!strcmp(app->wants[0].path, first[i]),
          "the focused picture, then its backdrop, then the others");
    mpx_artwork_step(&art, app, &client, &hal->gfx, &hal->storage);
    CHECK(art.loaded == want_loaded[i] && art.failed == want_failed[i],
          "one picture per frame");
  }
  CHECK(mpx_app_render(app, &list, 16667u) == MPX_OK && app->want_count == 0u,
        "a picture that failed is not asked for again");
  for (uint32_t i = 0; i < 3u; ++i)
    CHECK(hal->gfx.destroy_texture(hal->gfx.ctx, MPX_APP_ART_FIRST_ID + i) ==
              (i < 2u ? MPX_OK : MPX_ERR_NOT_FOUND),
          "only pictures that loaded are uploaded");
  mpx_app_art_reset(app);

  /* A disk that keeps them, with a damaged one on it. */
  static MpxKeyValueStorage kv;
  MpxStorageHal disk;
  CHECK(mpx_kv_storage_init_ram(&kv, &disk) == MPX_OK, "a disk");
  disk.roomy = true;
  for (unsigned start = 0u; start < 2u; ++start) {
    CHECK(mpx_app_render(app, &list, 16667u) == MPX_OK && app->want_count == 3u,
          "the next start asks for all of them");
    const uint32_t hash = app->wants[0].hash;
    uint8_t kept[MPX_KV_VALUE_MAX] = {0};
    size_t len = 0u;
    if (start == 0u)
      mpx_artwork_keep(&disk, hash, kept, 9u);
    mpx_artwork_step(&art, app, &client, &hal->gfx, &disk);
    CHECK(mpx_artwork_kept(&disk, hash, kept, sizeof(kept), &len) == (start == 1u),
          "a damaged picture goes, and the next start keeps a good one");
    mpx_app_art_reset(app);
  }
  CHECK(hal->gfx.destroy_texture(hal->gfx.ctx, MPX_APP_ART_FIRST_ID) == MPX_OK,
        "the good one was uploaded");
}

/* What verify_hal_contract() draws last. */
static MpxDrawList player_list;

static void verify_hal_contract(const char *name, MpxPlatformHal *hal,
                                MpxTier tier, uint16_t port) {
  static MpxApp app;
  static MpxDrawList home_list;

  CHECK(hal->gfx.begin_frame != NULL, name);
  CHECK(hal->gfx.submit_drawlist != NULL, name);
  CHECK(hal->gfx.end_frame != NULL, name);
  CHECK(hal->gfx.upload_texture != NULL, name);
  CHECK(hal->gfx.destroy_texture != NULL, name);
  CHECK(hal->media.open_stream != NULL && hal->media.play != NULL &&
            hal->media.pause != NULL && hal->media.seek_ms != NULL,
        name);
  CHECK(hal->audio.open_pcm != NULL && hal->audio.submit_pcm16 != NULL, name);
  CHECK(hal->net.http_request != NULL && hal->net.http_stream != NULL &&
            hal->net.ws_connect != NULL,
        name);
  CHECK(hal->input.poll != NULL, name);
  CHECK(hal->storage.read_blob != NULL && hal->storage.write_blob != NULL,
        name);

  verify_real_hal_subsystems(name, hal, port);

  MpxAppConfig cfg = {name, name, tier, UINT64_C(64) * 1024u * 1024u,
                      MPX_PAD_XBOX, false};
  CHECK(mpx_app_init(&app, &cfg, 1000u) == MPX_OK, name);
  verify_artwork(hal, &app, port);
  CHECK(mpx_app_seed_demo(&app) == MPX_OK, name);
  CHECK(mpx_app_render(&app, &home_list, 16667u) == MPX_OK, name);
  CHECK(mpx_app_set_screen(&app, MPX_SCREEN_PLAYER) == MPX_OK, name);
  CHECK(mpx_app_render(&app, &player_list, 16667u) == MPX_OK, name);

  /* Frame 1: Home (exercises clip push/pop + shelf quads + textures) */
  MpxRect vp;
  CHECK(hal->gfx.begin_frame(hal->gfx.ctx, &vp) == MPX_OK, name);
  CHECK(vp.w > 0 && vp.h > 0, name);
  CHECK(hal->gfx.submit_drawlist(hal->gfx.ctx, &home_list) == MPX_OK, name);
  CHECK(hal->gfx.end_frame(hal->gfx.ctx) == MPX_OK, name);

  /* Frame 2: player (exercises video plane + frame counter reset on begin_frame) */
  CHECK(hal->gfx.begin_frame(hal->gfx.ctx, &vp) == MPX_OK, name);
  CHECK(hal->gfx.submit_drawlist(hal->gfx.ctx, &player_list) == MPX_OK, name);
  CHECK(hal->gfx.end_frame(hal->gfx.ctx) == MPX_OK, name);
}

static void verify_fb_pixels(const char *name, MpxPlatformHal *hal,
                             const uint32_t *pixels, uint32_t w, uint32_t h,
                             uint32_t stride) {
  CHECK(pixels != NULL && w > 0u && h > 0u && stride >= w, name);
  if (pixels != NULL && w > 0u && h > 0u && stride >= w) {
    uint32_t bg = pixels[0];
    size_t non_bg = 0u;
    for (uint32_t y = 0u; y < h; ++y) {
      const uint32_t *row = pixels + (size_t)y * stride;
      for (uint32_t x = 0u; x < w; ++x) {
        if (row[x] != bg) {
          non_bg++;
        }
      }
    }
    CHECK(non_bg > ((size_t)w * (size_t)h) / 10u, name);
  }
  uint8_t px[16] = {200, 50, 120, 255, 200, 50, 120, 255,
                    200, 50, 120, 255, 200, 50, 120, 255};
  CHECK(hal->gfx.upload_texture(hal->gfx.ctx, 77u, 2u, 2u, px,
                                sizeof(px) - 1u) == MPX_ERR_INVALID_ARG,
        name);
  CHECK(hal->gfx.upload_texture(hal->gfx.ctx, 77u, 2u, 2u, px, sizeof(px)) ==
            MPX_OK,
        name);
  CHECK(hal->gfx.destroy_texture(hal->gfx.ctx, 77u) == MPX_OK, name);
  CHECK(hal->gfx.destroy_texture(hal->gfx.ctx, 77u) == MPX_ERR_NOT_FOUND, name);
}

static void verify_fb_rendered(const char *name, MpxPlatformHal *hal,
                               const MpxFbRenderer *r, const uint32_t *pixels,
                               uint32_t w, uint32_t h, uint32_t stride) {
  CHECK(r != NULL && r->frames_rendered >= 2u && r->glyphs_rendered > 10u &&
            r->video_planes_rendered == 1u,
        name);
  verify_fb_pixels(name, hal, pixels, w, h, stride);
}

/* A HAL that redraws only what changed (mpx_console_bands.h) shows the same
 * picture as drawing all of it. */
static void verify_fb_kept(const char *name, MpxPlatformHal *hal,
                           const MpxFbRenderer *r, MpxFbTarget shown) {
  static uint32_t whole[1920 * 1080];
  MpxFbRenderer plain = *r;
  MpxFbTarget target = shown;
  target.pixels = whole;
  CHECK((size_t)shown.stride_px * shown.height <=
            sizeof(whole) / sizeof(whole[0]),
        name);
  CHECK(mpx_fb_render_drawlist(&plain, &target, &player_list) == MPX_OK, name);
  CHECK(plain.glyphs_rendered > 10u && plain.video_planes_rendered == 1u, name);
  CHECK(memcmp(whole, shown.pixels,
               (size_t)shown.stride_px * shown.height * sizeof(whole[0])) == 0,
        name);
  verify_fb_pixels(name, hal, shown.pixels, shown.width, shown.height,
                   shown.stride_px);
}

/* Every quad stays on screen and samples a live texture. */
static void verify_dreamcast_quads(const char *name, const MpxDcQuadList *q) {
  CHECK(q->quad_count > 40u && q->quads_dropped == 0u, name);
  for (size_t i = 0u; i < q->quad_count; ++i) {
    const MpxDcQuad *d = &q->quads[i];
    CHECK(d->x0 >= 0 && d->y0 >= 0 && d->x1 <= MPX_DC_FB_WIDTH &&
              d->y1 <= MPX_DC_FB_HEIGHT && d->x0 < d->x1 && d->y0 < d->y1 &&
              d->u0 >= 0.0f && d->u0 <= 1.0f && d->u1 >= 0.0f &&
              d->u1 <= 1.0f && d->v0 >= 0.0f && d->v0 <= 1.0f &&
              d->v1 >= 0.0f && d->v1 <= 1.0f &&
              d->texture < MPX_DC_TEX_COUNT && q->textures[d->texture].in_use,
          "dreamcast quad is clipped and textured");
  }
}

/* The two renderers filter images differently, so compare flat stand-ins of
 * the same shape. Text and controls above artwork are then checked too. */
static void flatten_images(MpxDrawList *list) {
  for (size_t i = 0u; i < list->cmd_count; ++i) {
    MpxDrawCmd *c = &list->cmds[i];
    uint16_t radius;
    if (c->type == (uint8_t)MPX_DRAW_TEXTURE_QUAD)
      radius = c->data.texture_quad.radius_px;
    else if (c->type == (uint8_t)MPX_DRAW_VIDEO_PLANE)
      radius = c->data.video_plane.radius_px;
    else
      continue;
    memset(&c->data, 0, sizeof(c->data));
    c->type = (uint8_t)MPX_DRAW_GRADIENT_QUAD; /* may be full-bleed too */
    c->data.gradient_quad.color_tl = c->data.gradient_quad.color_tr =
        c->data.gradient_quad.color_bl = c->data.gradient_quad.color_br =
            UINT32_C(0x405060FF);
    c->data.gradient_quad.radius_px = radius;
  }
}

/* What the PVR would find in the texture of mpx_cjk.h letters. */
static uint8_t g_dc_cells[MPX_CJK_CELLS * MPX_DC_CJK_CELL_BYTES];

static void store_cell(void *ctx, uint32_t cell, const uint8_t *texels) {
  (void)ctx;
  CHECK(cell < MPX_CJK_CELLS, "dreamcast cell is in the texture");
  memcpy(&g_dc_cells[cell * MPX_DC_CJK_CELL_BYTES], texels,
         MPX_DC_CJK_CELL_BYTES);
}

/* Rasterizes Dreamcast quads the way the PVR does (presorted, source-over,
 * point-sampled alpha sheet) and compares them with the software renderer. */
static void verify_dreamcast_frame(const char *name, const MpxDcQuadList *q,
                                   const uint8_t *sheet,
                                   const MpxDrawList *list) {
  enum { W = MPX_DC_FB_WIDTH, H = MPX_DC_FB_HEIGHT };
  static uint32_t want[W * H];
  static float got[W * H][3];
  static MpxFbRenderer oracle;
  mpx_fb_renderer_init(&oracle, NULL, 0u);
  MpxFbTarget target = {want, W, H, W, MPX_FB_PIX_RGBA8888, true};
  CHECK(mpx_fb_render_drawlist(&oracle, &target, list) == MPX_OK, name);

  MpxColor bg = mpx_multiplex_palette().bg_canvas;
  for (size_t i = 0u; i < (size_t)W * H; ++i)
    for (int c = 0; c < 3; ++c)
      got[i][c] = (float)((bg >> (24 - 8 * c)) & 255u);

  for (size_t i = 0u; i < q->quad_count; ++i) {
    const MpxDcQuad *d = &q->quads[i];
    const bool cjk = d->texture == MPX_DC_TEX_CJK;
    if (d->texture != MPX_DC_TEX_SHEET && !cjk) {
      CHECK(false, "dreamcast flattened frame samples only letters");
      return;
    }
    const int across = cjk ? MPX_DC_CJK_DIM : MPX_DC_SHEET_W;
    const int down = cjk ? MPX_DC_CJK_DIM : MPX_DC_SHEET_H;
    for (int y = d->y0; y < d->y1; ++y) {
      for (int x = d->x0; x < d->x1; ++x) {
        float s = ((float)(x - d->x0) + 0.5f) / (float)(d->x1 - d->x0);
        float t = ((float)(y - d->y0) + 0.5f) / (float)(d->y1 - d->y0);
        const float weight[4] = {(1 - s) * (1 - t), s * (1 - t), (1 - s) * t,
                                 s * t};
        float argb[4] = {0};
        for (int v = 0; v < 4; ++v)
          for (int c = 0; c < 4; ++c)
            argb[c] +=
                weight[v] * (float)((d->argb[v] >> (24 - 8 * c)) & 255u);
        size_t at = (size_t)y * W + (size_t)x;
        size_t tx = (size_t)((d->u0 + (d->u1 - d->u0) * s) * (float)across);
        size_t ty = (size_t)((d->v0 + (d->v1 - d->v0) * t) * (float)down);
        const uint32_t twiddled = mpx_dc_twiddle((uint32_t)tx, (uint32_t)ty);
        const unsigned texel =
            !cjk ? sheet[ty * MPX_DC_SHEET_W + tx]
                 : (g_dc_cells[twiddled / 2u] >> (twiddled % 2u * 4u) & 15u) * 17u;
        float a = argb[0] * (float)texel / 65025.0f;
        for (int c = 0; c < 3; ++c)
          got[at][c] += (argb[c + 1] - got[at][c]) * a;
      }
    }
  }

  size_t wrong = 0u;
  for (size_t i = 0u; i < (size_t)W * H; ++i) {
    for (int c = 0; c < 3; ++c) {
      float diff = got[i][c] - (float)((want[i] >> (24 - 8 * c)) & 255u);
      if (diff > 12.0f || diff < -12.0f) {
        ++wrong;
        break;
      }
    }
  }
  printf("  dreamcast %s: %zu quads, %zu of %d px differ from the software "
         "renderer\n",
         name, q->quad_count, wrong, W * H);
  CHECK(wrong * 1000u < (size_t)W * H, name);
}

static void verify_dreamcast_pvr(MpxDreamcastContext *ctx,
                                 MpxPlatformHal *hal) {
  static uint8_t sheet[MPX_DC_SHEET_W * MPX_DC_SHEET_H];
  static MpxDcQuadList fresh;
  static MpxApp app;
  static MpxDrawList list;
  CHECK(mpx_dc_quads_init(&fresh, sheet) == MPX_OK, "dreamcast sheet");
  MpxAppConfig cfg = {"dreamcast", "dreamcast", MPX_TIER_4,
                      MPX_DC_MAIN_RAM_BYTES, MPX_PAD_DREAMCAST, false};
  ctx->quads.store_cell = store_cell;
  /* Every page host-sim draws, so nothing looks different on this GPU. */
  for (size_t i = 0u; i < scene_count; ++i) {
    const char *name = scenes[i].name;
    MpxRect vp;
    CHECK(mpx_app_init(&app, &cfg, 1000u) == MPX_OK &&
              mpx_app_seed_demo(&app) == MPX_OK,
          "dreamcast demo");
    scenes[i].open(&app);
    CHECK(mpx_app_render(&app, &list, 16667u) == MPX_OK &&
              hal->gfx.begin_frame(hal->gfx.ctx, &vp) == MPX_OK &&
              hal->gfx.submit_drawlist(hal->gfx.ctx, &list) == MPX_OK,
          name);
    verify_dreamcast_quads(name, &ctx->quads);
    flatten_images(&list);
    /* Letters outside the baked sheet arrive a few a frame, so draw until the
     * page is whole. */
    unsigned frames = 0u;
    do {
      CHECK(hal->gfx.begin_frame(hal->gfx.ctx, &vp) == MPX_OK &&
                hal->gfx.submit_drawlist(hal->gfx.ctx, &list) == MPX_OK,
            name);
    } while (ctx->quads.cjk.now > 0u && ++frames < 60u);
    CHECK(frames < 60u, name);
    verify_dreamcast_frame(name, &ctx->quads, sheet, &list);
  }

  /* Pages in Japanese, Chinese, Korean and other alphabets, one after another, so
   * that letters of the last give their cells to the next. */
  static const char *const titles[][3] = {
      {"\u5343\u3068\u5343\u5c0b\u306e\u795e\u96a0\u3057",
       "\u5287\u5834\u7248\u300c\u9b3c\u6ec5\u306e\u5203\u300d", "\u9b31\u9f8d\u8b66\u5bdf"},
      {"\u5367\u864e\u85cf\u9f99", "\u8ba9\u5b50\u5f39\u98de",
       "\u6d41\u6d6a\u5730\u74032 \u89d2\u76f4\u9aa8"},
      {"\uae30\uc0dd\ucda9", "\uc774\uc0c1\ud55c \ubcc0\ud638\uc0ac",
       "\ubdc1 \ud5e4\uc5b4\uc9c8 \uacb0\uc2ec"},
      {"Сталкер", "Щелкунчик", "Ирония судьбы, или С лёгким паром!"},
      {"მონანიება", "Նռան գույնը", "ẤM ÁP Ở CUỐI ĐƯỜNG, Ο Θίασος ⅓"}};
  static const char *const names[] = {"japanese", "chinese", "korean", "russian",
                                      "alphabets"};
  for (size_t i = 0u; i < 5u; ++i) {
    MpxRect vp;
    CHECK(mpx_app_set_screen(&app, MPX_SCREEN_HOME) == MPX_OK, "home");
    for (uint32_t n = 0u; n < 3u; ++n) {
      mpx_copy_text(app.home[0].items[n].title,
                    sizeof(app.home[0].items[n].title), titles[i][n]);
      mpx_copy_text(app.home[0].items[n].summary,
                    sizeof(app.home[0].items[n].summary), titles[(i + n) % 5u][2]);
    }
    CHECK(mpx_app_render(&app, &list, 16667u) == MPX_OK, "home renders");
    flatten_images(&list);
    /* Eight new letters a frame, until the page is whole. */
    const uint32_t before = ctx->quads.cjk.drawn;
    unsigned frames = 0u;
    do {
      CHECK(hal->gfx.begin_frame(hal->gfx.ctx, &vp) == MPX_OK &&
                hal->gfx.submit_drawlist(hal->gfx.ctx, &list) == MPX_OK,
            "dreamcast page");
      ++frames;
      CHECK(ctx->quads.cjk.now <= 8u, "dreamcast draws a few letters at once");
    } while (ctx->quads.cjk.now > 0u && frames < 20u);
    CHECK(frames > 1u && frames < 20u && ctx->quads.cjk.drawn > before,
          "dreamcast finishes the page");
    size_t letters = 0u;
    for (size_t q = 0u; q < ctx->quads.quad_count; ++q)
      letters += ctx->quads.quads[q].texture == MPX_DC_TEX_CJK;
    CHECK(letters > 10u && ctx->quads.cjk.full == 0u,
          "dreamcast draws the letters themselves");
    verify_dreamcast_frame(names[i], &ctx->quads, sheet, &list);
  }
  ctx->quads.store_cell = NULL;
  (void)mpx_app_set_screen(&app, MPX_SCREEN_PLAYER);
  CHECK(mpx_app_render(&app, &list, 16667u) == MPX_OK, "player renders");

  /* The PVR takes 8..256 power-of-two textures; a refused replacement keeps
   * the previous image. */
  static uint8_t rgba[257 * 4 * 4];
  CHECK(hal->gfx.upload_texture(hal->gfx.ctx, 77u, 5u, 3u, rgba,
                                5u * 3u * 4u - 1u) == MPX_ERR_INVALID_ARG,
        "dreamcast rejects truncated RGBA");
  CHECK(hal->gfx.upload_texture(hal->gfx.ctx, 77u, 5u, 3u, rgba,
                                5u * 3u * 4u) == MPX_OK,
        "dreamcast texture upload");
  const MpxDcTexture *t = &ctx->quads.textures[MPX_DC_TEX_ART];
  CHECK(t->texture_id == 77u && t->width == 5u && t->tex_w == 8u &&
            t->tex_h == 8u,
        "dreamcast pads to a power of two");
  CHECK(hal->gfx.upload_texture(hal->gfx.ctx, 77u, 257u, 4u, rgba,
                                sizeof(rgba)) == MPX_ERR_CAPACITY &&
            t->in_use && t->width == 5u,
        "dreamcast oversized replacement preserves the prior texture");
  CHECK(hal->gfx.destroy_texture(hal->gfx.ctx, 77u) == MPX_OK &&
            hal->gfx.destroy_texture(hal->gfx.ctx, 77u) == MPX_ERR_NOT_FOUND,
        "dreamcast texture destroy");

  /* A full quad buffer is an error, not a silently partial frame. */
  ctx->quads.quad_count = MPX_DC_MAX_QUADS;
  CHECK(hal->gfx.submit_drawlist(hal->gfx.ctx, &list) == MPX_ERR_CAPACITY &&
            ctx->quads.quad_count == MPX_DC_MAX_QUADS,
        "dreamcast reports quad overflow");
  CHECK(mpx_dreamcast_hal_open_video_decoder(ctx) == MPX_ERR_UNSUPPORTED,
        "dreamcast video decode stays unsupported");
}

/* A film's picture is sent with the colors the software renderer gives it. */
static MpxStatus ps2_picture(void *ctx, uint64_t position_ms,
                             MpxFbVideoFrame *out) {
  (void)position_ms;
  *out = *(const MpxFbVideoFrame *)ctx;
  return MPX_OK;
}
static void verify_ps2_colors(MpxPs2Context *ctx, MpxPlatformHal *hal) {
  enum { W = 64, H = 32 };
  static uint8_t y[W * H], u[W * H / 4], v[W * H / 4];
  static uint32_t want[W * H];
  static MpxDrawList film, plane;
  static MpxFbRenderer plain;
  for (int i = 0; i < W * H; ++i)
    y[i] = (uint8_t)(16 + i * 219 / (W * H - 1));
  for (int i = 0; i < W * H / 4; ++i) { /* Every corner of the color space. */
    u[i] = (uint8_t)(16 + i % (W / 2) * 224 / (W / 2 - 1));
    v[i] = (uint8_t)(16 + i / (W / 2) * 224 / (H / 2 - 1));
  }
  MpxFbVideoFrame frame = {.format = MPX_FB_VIDEO_YUV420P, .y_or_rgba = y,
                           .u_plane = u, .v_plane = v, .width = W, .height = H,
                           .y_stride = W, .uv_stride = W / 2, .aspect_w = 2,
                           .aspect_h = 1};
  const MpxFbVideoHook kept = ctx->artwork.video_hook;
  mpx_fb_renderer_set_video_hook(&ctx->artwork,
                                 (MpxFbVideoHook){&frame, ps2_picture});
  mpx_fb_renderer_init(&plain, NULL, 0u);
  mpx_fb_renderer_set_video_hook(&plain, (MpxFbVideoHook){&frame, ps2_picture});
  CHECK(mpx_drawlist_reset(&film, MPX_TIER_4) == MPX_OK &&
            mpx_draw_video_plane_full_bleed(&film, 1u, 2u, 1u, 0xffu, 0u) == MPX_OK,
        "ps2 film page");
  plane = film;
  plane.layout.viewport = plane.cmds[0].rect = (MpxRect){0, 0, W, H};
  uint32_t seen[2] = {0u, 0u};
  for (int hd = 0; hd < 2; ++hd) {
    frame.bt709 = hd != 0;
    frame.pts_ms += 40u;
    const MpxFbTarget target = {want, W, H, W, MPX_FB_PIX_ABGR8888, true};
    CHECK(mpx_fb_render_drawlist(&plain, &target, &plane) == MPX_OK &&
              hal->gfx.submit_drawlist(hal->gfx.ctx, &film) == MPX_OK &&
              hal->gfx.end_frame(hal->gfx.ctx) == MPX_OK &&
              ctx->packets.head_count == 2u,
          "ps2 sends the picture");
    const uint32_t *sent = ctx->packets.head[1].at;
    int worst = 0;
    for (int i = 0; i < W * H; ++i)
      for (int c = 0; c < 24; c += 8) {
        const int off = (int)(sent[i] >> c & 255u) - (int)(want[i] >> c & 255u);
        worst = off > worst ? off : -off > worst ? -off : worst;
      }
    CHECK(worst <= 2, "ps2 film colors");
    seen[hd] = sent[W * H / 2 + 3];
  }
  CHECK(seen[0] != seen[1], "ps2 tells HD colors from SD ones");
  mpx_fb_renderer_set_video_hook(&ctx->artwork, kept);
}

/* A page that did not change is not put together again, and artwork that did is
 * noticed. */
static void verify_ps2_pages(MpxPs2Context *ctx, MpxPlatformHal *hal) {
  static MpxApp app;
  static MpxDrawList list;
  static uint8_t rgba[7 * 3 * 4];
  MpxAppConfig cfg = {"ps2", "ps2", MPX_TIER_4, 0u, MPX_PAD_PLAYSTATION_START, false};
  CHECK(mpx_app_init(&app, &cfg, 1000u) == MPX_OK &&
            mpx_app_seed_demo(&app) == MPX_OK &&
            mpx_app_render(&app, &list, 16667u) == MPX_OK,
        "ps2 page");
  uint32_t built = 0u;
  for (int i = 0; i < 40; ++i) {
    if (i == 30)
      built = ctx->pages_built;
    CHECK(hal->gfx.submit_drawlist(hal->gfx.ctx, &list) == MPX_OK &&
              hal->gfx.end_frame(hal->gfx.ctx) == MPX_OK,
          "ps2 frame");
  }
  CHECK(ctx->pages_built == built && !ctx->changed, "ps2 rests on a still page");
  const uint32_t back = ctx->back;
  CHECK(hal->gfx.upload_texture(hal->gfx.ctx, 77u, 7u, 3u, rgba, sizeof(rgba)) ==
                MPX_OK &&
            hal->gfx.upload_texture(hal->gfx.ctx, 78u, 7u, 3u, rgba,
                                    sizeof(rgba)) == MPX_OK &&
            hal->gfx.submit_drawlist(hal->gfx.ctx, &list) == MPX_OK &&
            hal->gfx.end_frame(hal->gfx.ctx) == MPX_OK &&
            ctx->pages_built == built + 1u && ctx->back != back,
        "ps2 draws after an upload, to the other frame");
  for (size_t i = 0u; i < MPX_FB_MAX_TEXTURES; ++i)
    CHECK(ctx->artwork.textures[i].pool_offset % 16u == 0u,
          "ps2 artwork starts where DMA can");
}

static unsigned auth_requests;

static MpxStatus auth_http(void *ctx, const char *method, const char *url,
                           const char *headers, const uint8_t *body, size_t len,
                           uint8_t *buf, size_t cap, MpxHttpResponse *resp) {
  (void)ctx;
  ++auth_requests;
  CHECK(!body && !len && !strstr(headers, "X-Plex-Token:"), "no credentials");
  const char *payload;
  if (!strcmp(method, "GET") && !strcmp(url, "http://pms.test/identity"))
    payload = "{\"machineIdentifier\":\"local\",\"version\":\"1\"}";
  else if (!strcmp(method, "POST") &&
           !strcmp(url, "http://auth.test/api/v2/pins"))
    payload = "{\"id\":1,\"code\":\"TEST\"}";
  else
    return MPX_ERR_PROTOCOL;
  if (strlen(payload) > cap)
    return MPX_ERR_BUFFER_TOO_SMALL;
  memcpy(buf, payload, strlen(payload));
  *resp = (MpxHttpResponse){.status_code = 200, .body_len = strlen(payload)};
  return MPX_OK;
}

static void verify_explicit_server(void) {
  static MpxMediaPlayer player;
  static MpxSockNetContext net;
  MpxPlatformHal hal = {.media = {.ctx = &player},
                        .net = {.ctx = &net, .http_request = auth_http}};
  MpxAppConfig cfg = {"test", "console", MPX_TIER_2, 1024u * 1024u,
                      MPX_PAD_XBOX, false};
  MpxConsoleAppState *s = &mpx_console_state;
  const char *server = "http://pms.test";
  auth_url = "https://plex.tv";
  CHECK(mpx_console_app_start(s, &hal, &player, &net, &cfg, server) ==
                MPX_ERR_INVALID_ARG &&
            auth_requests == 0,
        "live auth rejects cleartext before identity or PIN");
  auth_url = "http://auth.test";
  CHECK(mpx_console_app_start(s, &hal, &player, &net, &cfg, server) == MPX_OK &&
            s->link == MPX_CONSOLE_LINK_PIN && auth_requests == 2,
        "local emulator permits HTTP identity and PIN");
  /* Even a stale client with an outstanding PIN must fail before polling. */
  strcpy(s->plex.auth_base_url, "https://PLEX.TV.:443/");
  mpx_console_poll_pin(s);
  CHECK(s->link == MPX_CONSOLE_LINK_OFFLINE && auth_requests == 2 &&
            !s->plex.token[0],
        "live PIN approval cannot supply a token to a cleartext server");
}

/* A server that is slow to open a title, and a viewer who thinks again. */
typedef struct SlowOpen {
  bool press_back, saw_spinner;
  unsigned stops;
} SlowOpen;
static SlowOpen slow;

static MpxStatus slow_input(void *ctx, MpxInputState *out) {
  (void)ctx;
  *out = (MpxInputState){.buttons_pressed = slow.press_back ? MPX_BTN_BACK : 0u};
  return MPX_OK;
}
static MpxStatus slow_begin(void *ctx, MpxRect *vp) {
  (void)ctx;
  (void)vp;
  return MPX_OK;
}
static MpxStatus slow_draw(void *ctx, const MpxDrawList *list) {
  (void)ctx;
  (void)list;
  slow.saw_spinner = slow.saw_spinner || mpx_console_state.app.player_waiting;
  return MPX_OK;
}
static MpxStatus slow_end(void *ctx) {
  (void)ctx;
  return MPX_OK;
}
static uint64_t slow_now(void *ctx) {
  static uint64_t us;
  (void)ctx;
  return us += 50000u;
}
static MpxStatus slow_http(void *ctx, const char *method, const char *url,
                           const char *headers, const uint8_t *body, size_t len,
                           uint8_t *buf, size_t cap, MpxHttpResponse *resp) {
  (void)method;
  (void)headers;
  (void)body;
  (void)len;
  (void)buf;
  (void)cap;
  *resp = (MpxHttpResponse){.status_code = 404u};
  if (strstr(url, "/stop?") != NULL)
    ++slow.stops;
  if (strstr(url, "/decision?") == NULL)
    return MPX_OK;
  /* What the socket layer does while an answer is on its way. */
  for (int i = 0; i < 4; ++i) {
    MpxStatus st = mpx_console_idle(ctx);
    if (st != MPX_OK)
      return st;
    slow.press_back = i == 2;
  }
  return MPX_ERR_TIMEOUT;
}

/* Puts the runner on Home, signed in to pms.test. */
static void start_runner(MpxPlatformHal *hal, MpxMediaPlayer *player) {
  static uint8_t buf[8192];
  MpxConsoleAppState *s = &mpx_console_state;
  memset(s, 0, sizeof(*s));
  hal->input.poll = slow_input;
  hal->gfx.begin_frame = slow_begin;
  hal->gfx.submit_drawlist = slow_draw;
  hal->gfx.end_frame = slow_end;
  CHECK(mpx_player_init(player, hal->net, NULL, buf, sizeof(buf),
                        &hal->media) == MPX_OK,
        "slow player");
  s->hal = hal;
  s->player = player;
  s->hooks.now_us = slow_now;
  s->link = MPX_CONSOLE_LINK_ONLINE;
  const MpxAppConfig cfg = {"test", "console", MPX_TIER_2, 1024u * 1024u,
                            MPX_PAD_XBOX, false};
  CHECK(mpx_app_init(&s->app, &cfg, 0u) == MPX_OK &&
            mpx_plex_init(&s->plex, hal->net, (MpxStorageHal){0},
                          "http://pms.test", "console", s->plex_io,
                          sizeof(s->plex_io)) == MPX_OK &&
            mpx_app_set_screen(&s->app, MPX_SCREEN_HOME) == MPX_OK,
        "slow runner");
  strcpy(s->plex.token, "token");
}

static const MpxCatalogItem film = {.type = MPX_ITEM_MOVIE,
                                    .kind = MPX_MEDIA_MOVIE,
                                    .duration_ms = 60000u,
                                    .rating_key = "1",
                                    .title = "One"};

static void verify_opening_can_be_called_off(void) {
  static MpxMediaPlayer player;
  MpxConsoleAppState *s = &mpx_console_state;
  MpxPlatformHal hal = {.net = {.ctx = s, .http_request = slow_http}};
  start_runner(&hal, &player);
  mpx_app_play(&s->app, &film, 0u);
  CHECK(s->app.screen == MPX_SCREEN_PLAYER && s->app.player_waiting,
        "a chosen title waits for its picture");
  mpx_console_update_media(s, &hal.media, 16u);
  CHECK(slow.saw_spinner, "the interface keeps drawing while it opens");
  CHECK(s->app.screen == MPX_SCREEN_HOME && s->app.message[0] == '\0' &&
            player.state == MPX_PLAYER_IDLE && !s->app.player_waiting &&
            slow.stops == 1u,
        "Back returns at once, says nothing and stops the transcode");
}

/* A server that plays: two-second segments of the test clip. */
static struct {
  unsigned segments; /* Listed so far. */
  bool live;         /* More may follow. */
  unsigned timeouts; /* How many segment requests time out from here on. */
  bool refuse_rows;  /* The token is no longer good for browsing. */
  unsigned playlists, stops, rooms, scrobbles;
  unsigned ends; /* Reports of where something stopped, and the last place. */
  uint64_t ended_ms;
  bool away;       /* Nothing answers at its address. */
  bool silent;     /* Something does, and then says nothing. */
  uint16_t error;  /* It answers everything with this. */
  uint32_t takes_ms; /* How long each answer takes, with held_now. */
  bool no_film;    /* It refuses to make any stream. */
  uint32_t date_s; /* The server's clock, if it says. */
  bool knows;      /* It lists the title, left as in view. */
  MpxPlexView view;
  unsigned asked; /* Requests of any kind, answered or not. */
} plays;

static MpxStatus plays_http(void *ctx, const char *method, const char *url,
                            const char *headers, const uint8_t *body,
                            size_t len, uint8_t *buf, size_t cap,
                            MpxHttpResponse *resp) {
  (void)ctx;
  (void)method;
  (void)headers;
  (void)body;
  (void)len;
  size_t n = 0u;
  ++plays.asked;
  if (plays.away) {
    *resp = (MpxHttpResponse){0};
    return MPX_ERR_IO;
  }
  *resp = (MpxHttpResponse){.status_code = 200u, .date_unix_s = plays.date_s};
  if (plays.error != 0u) {
    resp->status_code = plays.error;
    return MPX_OK;
  }
  if (strstr(url, "/identity") != NULL) {
    n = (size_t)snprintf((char *)buf, cap,
                         "{\"machineIdentifier\":\"pms\",\"version\":\"1\"}");
  } else if (plays.knows && strstr(url, "/library/metadata/") != NULL) {
    n = (size_t)snprintf(
        (char *)buf, cap,
        "{\"MediaContainer\":{\"size\":1,\"Metadata\":[{\"ratingKey\":\"%.1s\","
        "\"type\":\"movie\",\"title\":\"One\",\"duration\":60000,"
        "\"lastViewedAt\":%u,\"viewOffset\":%u,\"viewCount\":%u}]}}",
        strstr(url, "/metadata/") + 10, (unsigned)plays.view.viewed_s,
        (unsigned)plays.view.at_ms, (unsigned)plays.view.count);
  } else if (strstr(url, "/stop?") != NULL) {
    ++plays.stops;
  } else if (strstr(url, "/:/scrobble?") != NULL) {
    ++plays.scrobbles;
  } else if (strstr(url, "state=stopped&time=") != NULL) {
    ++plays.ends;
    plays.ended_ms = strtoull(strstr(url, "&time=") + 6, NULL, 10);
  } else if (plays.refuse_rows && strstr(url, "/children") != NULL) {
    resp->status_code = 401u;
  } else if (strstr(url, "/rooms") != NULL) {
    ++plays.rooms;
    resp->status_code = 500u;
  } else if (strstr(url, ".ts") != NULL && plays.timeouts > 0u) {
    --plays.timeouts;
    return MPX_ERR_TIMEOUT;
  } else if (strstr(url, "/start.m3u8?") != NULL) {
    ++plays.playlists;
    resp->status_code = plays.no_film ? 500u : 200u;
    n = (size_t)snprintf((char *)buf, cap,
                         "#EXTM3U\n#EXT-X-TARGETDURATION:2\n");
    for (unsigned i = 0u; i < plays.segments; ++i)
      n +=
          (size_t)snprintf((char *)buf + n, cap - n, "#EXTINF:2,\n/%u.ts\n", i);
    if (!plays.live)
      n += (size_t)snprintf((char *)buf + n, cap - n, "#EXT-X-ENDLIST\n");
  } else if (strstr(url, ".ts") != NULL) {
    memcpy(buf, g_ts_clip, n = sizeof(g_ts_clip));
  } else if (strstr(url, "/transcode/") == NULL &&
             strstr(url, "/:/timeline") == NULL) {
    resp->status_code = 404u;
  }
  resp->body_len = n;
  return MPX_OK;
}

static MpxStatus refuse_picture(void *ctx) {
  (void)ctx;
  return MPX_ERR_UNSUPPORTED;
}

static void verify_refused_title_is_closed(void) {
  static MpxMediaPlayer player;
  MpxConsoleAppState *s = &mpx_console_state;
  MpxPlatformHal hal = {.net = {.http_request = plays_http}};
  start_runner(&hal, &player);
  s->hooks.decoder_status = refuse_picture;
  memset(&plays, 0, sizeof(plays));
  plays.segments = 30u;
  mpx_app_play(&s->app, &film, 0u);
  mpx_console_update_media(s, &hal.media, 16u);
  CHECK(player.segments_fetched == 1u, "the refused title did open");
  CHECK(s->app.screen == MPX_SCREEN_PLAYER && s->playing_key[0] == '\0' &&
            s->app.player_failed == MPX_FAILURE_PICTURE,
        "a title the decoder refuses asks what to do");
  CHECK(plays.stops == 1u && player.state == MPX_PLAYER_IDLE,
        "a title the decoder refuses is closed and its transcode stopped");
  mpx_console_update_media(s, &hal.media, 16u);
  CHECK(plays.stops == 1u && s->playing_key[0] == '\0',
        "and does not open again by itself");
  s->hooks.decoder_status = NULL;
  s->app.player_failed = MPX_FAILURE_NONE;
  mpx_console_update_media(s, &hal.media, 16u);
  CHECK(s->playing_key[0] != '\0' && player.state != MPX_PLAYER_IDLE,
        "but does on Retry");
}

static void play_for(MpxPlatformHal *hal, uint32_t ms) {
  MpxConsoleAppState *s = &mpx_console_state;
  for (uint32_t at = 0u; at < ms; at += 50u) {
    s->now_ms += 50u;
    (void)mpx_app_tick(&s->app, NULL, s->now_ms);
    mpx_console_update_media(s, &hal->media, 50u);
  }
}

/* A tuner that has nothing new yet, or a segment that is slow, is a wait and
 * not the end. */
static void verify_playback_waits_for_the_server(void) {
  static MpxMediaPlayer player;
  MpxConsoleAppState *s = &mpx_console_state;
  const MpxCatalogItem channel = {.type = MPX_ITEM_CHANNEL,
                                  .kind = MPX_MEDIA_LIVE_TV,
                                  .rating_key = "live",
                                  .title = "News"};
  MpxPlatformHal hal = {.net = {.http_request = plays_http}};
  start_runner(&hal, &player);
  memset(&plays, 0, sizeof(plays));
  plays.live = true;
  plays.segments = 2u;
  mpx_app_play(&s->app, &channel, 0u);
  strcpy(s->app.stream_path, "/livetv/sessions/x");
  play_for(&hal, 3000u);
  CHECK(player.position_ms > 2500u && !s->app.player_waiting,
        "the channel plays");
  mpx_console_draw(s);
  CHECK(s->app.perf.buffer_health_ms == 4000u - player.position_ms,
        "telemetry says how much is buffered");
  play_for(&hal, 5000u);
  CHECK(s->app.screen == MPX_SCREEN_PLAYER &&
            player.state == MPX_PLAYER_PLAYING && player.position_ms == 4000u &&
            s->app.player_waiting,
        "at the live edge the channel waits where it is");
  CHECK(plays.playlists <= 7u, "the playlist is not asked for every frame");
  plays.segments = 4u;
  play_for(&hal, 2000u);
  CHECK(player.position_ms > 4000u && !s->app.player_waiting,
        "it plays on when the playlist grows");
  play_for(&hal, 60000u);
  CHECK(s->app.screen == MPX_SCREEN_PLAYER && plays.stops == 1u &&
            s->playing_key[0] == '\0' &&
            s->app.player_failed == MPX_FAILURE_SERVER,
        "a channel that never comes back asks what to do");

  start_runner(&hal, &player);
  memset(&plays, 0, sizeof(plays));
  plays.segments = 30u;
  mpx_app_play(&s->app, &film, 0u);
  play_for(&hal, 1000u);
  plays.timeouts = 2u;
  play_for(&hal, 5000u);
  CHECK(s->app.screen == MPX_SCREEN_PLAYER && plays.timeouts == 0u &&
            player.position_ms > 3000u && !s->app.player_waiting,
        "one slow segment does not end a title");
}

/* A film or a book of ten hours, stopped at a place, and what its tile says
 * then. The server is told where, once, and counts for itself. */
static const MpxCatalogItem *left_at(MpxPlatformHal *hal, bool film_too,
                                     uint64_t at, uint64_t back) {
  MpxConsoleAppState *s = &mpx_console_state;
  MpxShelf *row = &s->app.home[0];
  const MpxCatalogItem book = {
      .type = film_too ? MPX_ITEM_MOVIE : MPX_ITEM_TRACK,
      .kind = film_too ? MPX_MEDIA_MOVIE : MPX_MEDIA_MUSIC,
      .duration_ms = 36000000u,
      .rating_key = "9",
      .title = "Long"};
  plays.ends = plays.scrobbles = 0u;
  mpx_list_init(&row->list, row->items, MPX_APP_SHELF_ITEMS, MPX_APP_SHELF_PAGE,
                MPX_SHAPE_ALBUM, "Books");
  mpx_list_put(&row->list, row->items, 0u, &book);
  row->list.total = 1u;
  row->list.load = MPX_LOAD_READY;
  s->app.home_count = 1u;
  if (film_too)
    mpx_app_play(&s->app, &row->items[0], 0u);
  else
    mpx_app_play_songs(&s->app, &row->list, row->items, 0u);
  s->app.player_pos_ms = at;
  play_for(hal, 500u);
  if (back != 0u) {
    s->app.player_pos_ms = back;
    s->app.player_seek = true;
    mpx_console_update_media(s, &hal->media, 16u);
    play_for(hal, 500u);
  }
  mpx_app_stop_player(&s->app);
  mpx_console_update_media(s, &hal->media, 16u);
  CHECK(s->playing_key[0] == '\0' && plays.ends == 1u &&
            plays.scrobbles == 0u && plays.ended_ms >= (back != 0u ? back : at) &&
            plays.ended_ms < (back != 0u ? back : at) + 2000u,
        "the server is told once where it stopped, and nothing more");
  return &row->items[0];
}

static void verify_the_server_counts(void) {
  static MpxMediaPlayer player;
  MpxPlatformHal hal = {.net = {.http_request = plays_http}};
  start_runner(&hal, &player);
  memset(&plays, 0, sizeof(plays));
  plays.segments = 30u;
  uint32_t at = left_at(&hal, false, 35400000u, 0u)->view_offset_ms;
  CHECK(at >= 35400000u && at < 35402000u,
        "a book left ten minutes before its end stays there");
  at = left_at(&hal, false, 35900000u, 18000000u)->view_offset_ms;
  CHECK(at >= 18000000u && at < 18002000u,
        "at its end and taken back, it stays where it was left");
  at = left_at(&hal, false, 35900000u, 0u)->view_offset_ms;
  CHECK(at == 0u, "at its end it begins again");
  const MpxCatalogItem *tile = left_at(&hal, true, 32000000u, 0u);
  CHECK(!tile->watched && tile->view_offset_ms >= 32000000u,
        "a film left at 89 in 100 goes on from there");
  tile = left_at(&hal, true, 32500000u, 0u);
  CHECK(tile->watched && tile->view_offset_ms == 0u,
        "one left at 91 is watched, at once and without a request");
}

/* A clock that a request can hold up for as long as it waits. */
static uint64_t held_us;
static uint64_t held_now(void *ctx) {
  (void)ctx;
  return mpx_console_state.last_frame_us + held_us;
}

/* Frames as the console makes them, 50 ms each. */
static void frames_for(MpxPlatformHal *hal, uint32_t ms) {
  MpxConsoleAppState *s = &mpx_console_state;
  const MpxAppConfig cfg = {"test", "console", MPX_TIER_2, 0u, MPX_PAD_XBOX, false};
  for (uint32_t at = 0u; at < ms; at += 50u) {
    mpx_console_app_frame(s, hal, &cfg, (MpxInputState){0},
                          s->last_frame_us + 50000u);
  }
}

/* Signed in to a server whose clock says date_s, with storage in memory. */
static void start_signed_in(MpxPlatformHal *hal, MpxMediaPlayer *player,
                            MpxKeyValueStorage *kv, uint32_t date_s) {
  MpxConsoleAppState *s = &mpx_console_state;
  start_runner(hal, player);
  memset(&plays, 0, sizeof(plays));
  plays.segments = 30u;
  plays.date_s = date_s;
  if (kv != NULL) {
    CHECK(mpx_kv_storage_init_ram(kv, &hal->storage) == MPX_OK, "storage");
  }
  s->plex.storage = hal->storage;
  strcpy(s->plex.machine_id, "pms");
  mpx_loader_reset(&s->loader, &s->app, "http://together.test");
  strcpy(s->app.profile_name, "Ana");
  s->app.libraries_load = s->app.home_load = MPX_LOAD_READY;
  s->app.home_refresh_ms = UINT64_MAX;
  s->hooks.now_us = held_now;
  held_us = 0u;
}

static size_t stored_places(const MpxPlatformHal *hal, char text[MPX_KV_VALUE_MAX]) {
  size_t len = 0u;
  return hal->storage.read_blob(hal->storage.ctx, MPX_KV_PLACES_KEY,
                                (uint8_t *)text, MPX_KV_VALUE_MAX, &len) == MPX_OK
             ? len
             : 0u;
}

/* A film closed while the server was away. */
static void verify_a_place_is_told_later(void) {
  static MpxMediaPlayer player;
  static MpxKeyValueStorage kv;
  MpxConsoleAppState *s = &mpx_console_state;
  MpxPlatformHal hal = {.net = {.http_request = plays_http}};
  char text[MPX_KV_VALUE_MAX];
  start_signed_in(&hal, &player, &kv, 5000u);
  mpx_app_play(&s->app, &film, 20000u);
  frames_for(&hal, 3000u);
  CHECK(player.state == MPX_PLAYER_PLAYING && plays.ends == 0u, "the film plays");
  plays.away = true;
  mpx_app_stop_player(&s->app);
  frames_for(&hal, 200u);
  CHECK(s->places.count == 1u && s->places.list[0].at_ms >= 20000u &&
            s->places.list[0].left_s >= 5000u && stored_places(&hal, text) > 0u,
        "its place is kept, also for when the console is switched off");
  const uint32_t at = s->places.list[0].at_ms;
  frames_for(&hal, 12000u);
  CHECK(s->places.count == 1u && s->server_gone && plays.asked < 60u,
        "until then the server is only asked now and then whether it is back");

  MpxPlaces kept = {0};
  mpx_places_read(&kept, text);
  CHECK(kept.count == 1u && kept.list[0].at_ms == at, "what is stored is that");
  plays.away = false;
  plays.knows = true;
  plays.view = (MpxPlexView){.viewed_s = 5001u, .at_ms = 20000u};
  frames_for(&hal, 6000u);
  CHECK(plays.ends == 1u && plays.ended_ms == at && s->places.count == 0u &&
            stored_places(&hal, text) == 0u,
        "then it is told, once, and nothing is kept any more");

  /* The next boot, and somebody watched on elsewhere in the meantime. */
  s->places = kept;
  plays.view = (MpxPlexView){.viewed_s = 9000u, .at_ms = 45000u};
  frames_for(&hal, 200u);
  CHECK(plays.ends == 1u && s->places.count == 0u,
        "a later place on the server stays as it is");

  s->places = kept;
  strcpy(s->app.profile_name, "Ben");
  plays.view = (MpxPlexView){.viewed_s = 5001u, .at_ms = 20000u};
  frames_for(&hal, 200u);
  CHECK(plays.ends == 1u && s->places.count == 1u,
        "another profile neither tells it nor loses it");

  strcpy(s->app.profile_name, "Ana");
  s->places.list[0].finished = true;
  frames_for(&hal, 200u);
  CHECK(plays.ends == 1u && plays.scrobbles == 1u && s->places.count == 0u,
        "a film seen to its end counts one view");
}

static uint32_t held_timeout_ms;
static void held_set_timeout(void *ctx, uint32_t ms) {
  (void)ctx;
  held_timeout_ms = ms != 0u ? ms : 15000u;
}
static MpxStatus silent_http(void *ctx, const char *method, const char *url,
                             const char *headers, const uint8_t *body, size_t len,
                             uint8_t *buf, size_t cap, MpxHttpResponse *resp) {
  if (!plays.silent) {
    held_us += (uint64_t)plays.takes_ms * 1000u;
    return plays_http(ctx, method, url, headers, body, len, buf, cap, resp);
  }
  ++plays.asked;
  held_us += (uint64_t)held_timeout_ms * 1000u;
  mpx_console_state.app.now_ms = held_now(NULL) / 1000u; /* As mpx_console_idle. */
  *resp = (MpxHttpResponse){0};
  return MPX_ERR_TIMEOUT;
}

/* One frame, and how long it took. */
static uint32_t held_frame(MpxPlatformHal *hal) {
  const MpxAppConfig cfg = {"test", "console", MPX_TIER_2, 0u, MPX_PAD_XBOX, false};
  MpxConsoleAppState *s = &mpx_console_state;
  const uint64_t now = s->last_frame_us + held_us + 50000u;
  held_us = 0u;
  mpx_console_app_frame(s, hal, &cfg, (MpxInputState){0}, now);
  return (uint32_t)(held_us / 1000u);
}

static void verify_a_silent_server_is_found_out_soon(void) {
  static MpxMediaPlayer player;
  static MpxKeyValueStorage kv;
  MpxConsoleAppState *s = &mpx_console_state;
  MpxPlatformHal hal = {.net = {.http_request = silent_http,
                                .set_timeout = held_set_timeout}};
  start_signed_in(&hal, &player, &kv, 5000u);
  plays.silent = true;
  mpx_app_play(&s->app, &film, 20000u);
  mpx_console_update_media(s, &hal.media, 16u);
  CHECK(plays.asked == 1u && held_us == 20000000u &&
            s->app.player_failed == MPX_FAILURE_LINK,
        "the first request without an answer ends it");

  /* The markers were answered, and then nothing was. */
  s->app.player_failed = MPX_FAILURE_NONE;
  held_us = 0u;
  held_set_timeout(NULL, 20000u);
  const MpxPlexStream stream = {.path = "/library/metadata/1", .kbps = 4000u,
                                .w = 1280u, .h = 720u};
  plays.asked = 0u;
  CHECK(mpx_plex_open_stream(&s->plex, &hal.media, &stream) == MPX_ERR_TIMEOUT &&
            plays.asked == 1u && player.pending_stops[0].url[0] != '\0',
        "and the transcode is stopped later, not after another 20 seconds");

  start_signed_in(&hal, &player, &kv, 5000u);
  mpx_app_play(&s->app, &film, 20000u);
  while (player.position_ms < 23000u) {
    (void)held_frame(&hal);
  }
  plays.silent = true;
  uint32_t still_ms = 0u;
  for (int i = 0; i < 2000 && s->app.player_failed == MPX_FAILURE_NONE; ++i) {
    still_ms += held_frame(&hal) + (s->app.player_waiting ? 50u : 0u);
  }
  CHECK(s->app.player_failed == MPX_FAILURE_LINK && still_ms <= 56000u &&
            s->places.count == 1u,
        "a film that loses it stops after the patience there is");
  printf("  [INFO] a silent server ends a film after %u ms\n", (unsigned)still_ms);

  start_signed_in(&hal, &player, &kv, 5000u);
  mpx_app_play(&s->app, &film, 20000u);
  while (player.position_ms < 23000u) {
    (void)held_frame(&hal);
  }
  plays.silent = true;
  plays.asked = 0u;
  CHECK(hal.media.seek_ms(&player, 40000u) == MPX_ERR_TIMEOUT && plays.asked == 1u,
        "a jump is given up after the first request too");
}

/* A server that has just been started again answers 503 for a while. */
static void verify_a_starting_server_is_waited_for(void) {
  static MpxMediaPlayer player;
  static MpxKeyValueStorage kv;
  MpxConsoleAppState *s = &mpx_console_state;
  MpxPlatformHal hal = {.net = {.http_request = plays_http}};
  start_signed_in(&hal, &player, &kv, 5000u);
  mpx_app_play(&s->app, &film, 20000u);
  frames_for(&hal, 3000u);
  plays.error = 503u;
  frames_for(&hal, 20000u);
  const uint64_t at = s->app.player_pos_ms;
  CHECK(s->app.player_failed == MPX_FAILURE_NONE && s->app.player_waiting,
        "a film waits with a spinner while its server starts");
  plays.error = 0u;
  frames_for(&hal, 3000u);
  CHECK(player.state == MPX_PLAYER_PLAYING && !s->app.player_waiting &&
            player.position_ms > at,
        "and goes on by itself");
  for (unsigned error = 500u; error <= 503u; error += 3u) {
    plays.error = (uint16_t)error;
    frames_for(&hal, 29000u);
    CHECK(s->app.player_failed == MPX_FAILURE_NONE, "for as long as any other");
    frames_for(&hal, 4000u);
    CHECK(s->app.player_failed ==
              (error == 503u ? MPX_FAILURE_LINK : MPX_FAILURE_SERVER),
          "and then says why it stopped");
    plays.error = 0u;
    mpx_app_retry_player(&s->app);
    frames_for(&hal, 1000u);
    CHECK(player.state == MPX_PLAYER_PLAYING, "Try Again plays");
  }
}

/* The card is up, and the server comes back. */
static void verify_a_stopped_film_goes_on(void) {
  static MpxMediaPlayer player;
  static MpxKeyValueStorage kv;
  MpxConsoleAppState *s = &mpx_console_state;
  MpxPlatformHal hal = {.net = {.http_request = plays_http}};
  start_signed_in(&hal, &player, &kv, 5000u);
  plays.knows = true;
  mpx_app_play(&s->app, &film, 20000u);
  frames_for(&hal, 3000u);
  plays.away = true;
  frames_for(&hal, 40000u);
  const uint64_t at = s->app.player_pos_ms;
  CHECK(s->app.player_failed == MPX_FAILURE_LINK && s->app.player_goes_on &&
            s->places.count == 1u,
        "the card says that it goes on by itself");
  frames_for(&hal, 300000u);
  plays.away = false;
  plays.view = (MpxPlexView){.viewed_s = 5001u, .at_ms = 20000u};
  frames_for(&hal, 7000u);
  CHECK(s->app.player_failed == MPX_FAILURE_NONE &&
            player.state == MPX_PLAYER_PLAYING && player.position_ms > at &&
            player.position_ms < at + 8000u && s->places.count == 0u,
        "it plays from the same place five minutes later");

  plays.away = true;
  frames_for(&hal, 40000u);
  CHECK(s->app.player_goes_on, "it stops once more");
  mpx_app_stop_player(&s->app);
  plays.away = false;
  frames_for(&hal, 10000u);
  CHECK(s->app.screen != MPX_SCREEN_PLAYER && player.state == MPX_PLAYER_IDLE,
        "nothing starts for a viewer who left");

  mpx_app_play(&s->app, &film, 20000u);
  frames_for(&hal, 3000u);
  plays.away = true;
  frames_for(&hal, 40000u);
  frames_for(&hal, 600000u);
  CHECK(!s->app.player_goes_on, "after ten minutes it says so no more");
  plays.away = false;
  frames_for(&hal, 10000u);
  CHECK(s->app.player_failed == MPX_FAILURE_LINK && player.state == MPX_PLAYER_IDLE,
        "and waits for the viewer");

  /* A pause that comes while a jump finds no server. */
  mpx_app_retry_player(&s->app);
  frames_for(&hal, 3000u);
  s->app.player_paused = true;
  frames_for(&hal, 200u);
  plays.away = true;
  s->app.player_pos_ms = 40000u;
  s->app.player_seek = true;
  mpx_console_update_media(s, &hal.media, 16u);
  CHECK(s->app.player_failed == MPX_FAILURE_LINK && !s->app.player_goes_on,
        "a paused film stays where it is");

  /* The server is well, and only this film is not. */
  start_signed_in(&hal, &player, &kv, 5000u);
  plays.no_film = true;
  mpx_app_play(&s->app, &film, 20000u);
  frames_for(&hal, 60000u);
  CHECK(s->app.player_failed == MPX_FAILURE_SERVER && !s->app.player_goes_on &&
            plays.playlists == 1u + MPX_CONSOLE_AGAIN_TRIES,
        "a film that never opens is tried a few times and no more");
}

/* Home is complete, so nothing on it would ask the server for more. */
static void verify_home_says_that_the_server_is_gone(void) {
  static MpxMediaPlayer player;
  static MpxKeyValueStorage kv;
  MpxConsoleAppState *s = &mpx_console_state;
  MpxPlatformHal hal = {.net = {.http_request = plays_http}};
  start_signed_in(&hal, &player, &kv, 5000u);
  plays.asked = 0u;
  frames_for(&hal, 60000u);
  CHECK(plays.asked == 0u, "a server that is well is not asked on Home");
  for (unsigned error = 0u; error <= 503u; error += 503u) {
    plays.away = error == 0u;
    plays.error = (uint16_t)error;
    s->app.art[3].hash = 7u;
    s->app.home_stale = true;
    s->app.home_refresh_ms = 0u;
    frames_for(&hal, 1000u);
    CHECK(s->app.now_ms < s->app.message_ms &&
              strstr(s->app.message, "Multiplex keeps trying") != NULL,
          "once a request finds it gone, Home says so");
    plays.asked = 0u;
    s->app.home_refresh_ms = UINT64_MAX;
    frames_for(&hal, 60000u);
    CHECK(s->app.now_ms < s->app.message_ms && plays.asked <= 13u,
          "for as long as it is, asking every five seconds");
    plays.away = false;
    plays.error = 0u;
    frames_for(&hal, 6000u);
    CHECK(!s->server_gone && s->app.art[3].hash == 0u,
          "then it asks for the pictures that failed once more");
    frames_for(&hal, 6000u);
    CHECK(s->app.now_ms >= s->app.message_ms, "and says nothing any more");
  }
}

/* A room with one other seat in it, as the emulator keeps one. */
static struct {
  char frames[32][512];
  size_t from, to;
  bool playing;
  uint64_t at_ms, set_ms, command, ticked_ms;
  const char *other; /* What it says of itself: "true", "false" or "null". */
  char did[256];     /* What this console sent, in order. */
  uint64_t sought_ms;
  unsigned links;
  uint64_t stamp_ms, stamped_ms; /* This console's own time, and when it came. */
  bool drops; /* The next look at the socket finds it closed. */
} seats_room;

static uint64_t room_now(void) { return held_now(NULL) / 1000u; }
static uint64_t room_then(uint64_t now_ms) {
  return seats_room.at_ms +
         (seats_room.playing ? now_ms - seats_room.set_ms : 0u);
}
static uint64_t room_at(void) { return room_then(room_now()); }
static void room_says(const char *json) {
  snprintf(seats_room.frames[seats_room.to++ % 32u], 512u, "%s", json);
}
static void room_state(const char *by, uint64_t now_ms) {
  char json[512];
  const uint64_t at = room_then(now_ms);
  /* The time it waited here is no delay. */
  const uint64_t stamp = seats_room.stamp_ms != 0u
                             ? seats_room.stamp_ms + now_ms - seats_room.stamped_ms
                             : 0u;
  snprintf(json, sizeof(json),
           "{\"State\":{\"commandId\":%u,\"playstate\":{\"paused\":%s,"
           "\"position\":%u.%03u,\"setBy\":\"%s\"},\"ping\":{\"serverRtt\":0,"
           "\"latencyCalculation\":1.5,"
           "\"clientLatencyCalculation\":%u.%03u}}}",
           (unsigned)seats_room.command, seats_room.playing ? "false" : "true",
           (unsigned)(at / 1000u), (unsigned)(at % 1000u), by,
           (unsigned)(stamp / 1000u), (unsigned)(stamp % 1000u));
  seats_room.stamp_ms = 0u;
  room_says(json);
}
static void room_other(const char *ready) {
  char json[128];
  seats_room.other = ready;
  snprintf(json, sizeof(json),
           "{\"Set\":{\"ready\":{\"username\":\"web\",\"isReady\":%s}}}", ready);
  room_says(json);
}
static MpxStatus room_connect(void *ctx, const char *url, uint32_t *handle) {
  (void)ctx, (void)url;
  *handle = ++seats_room.links;
  seats_room.from = seats_room.to = 0u;
  room_says("{\"Hello\":{\"username\":\"console\"}}");
  room_says("{\"Set\":{\"user\":{\"console\":{\"event\":{\"joined\":true}}}}}");
  return MPX_OK;
}
static MpxStatus room_send(void *ctx, uint32_t handle, const uint8_t *data,
                           size_t len) {
  char text[512], json[256];
  (void)ctx, (void)handle;
  snprintf(text, sizeof(text), "%.*s", (int)len, (const char *)data);
  const char *stamp = strstr(text, "\"clientLatencyCalculation\":");
  if (stamp != NULL) {
    seats_room.stamped_ms = room_now();
    seats_room.stamp_ms = (uint64_t)(
        strtod(stamp + strlen("\"clientLatencyCalculation\":"), NULL) * 1000.0 +
        0.5);
  }
  const size_t n = strlen(seats_room.did);
  char *did = seats_room.did + n;
  if (strstr(text, "{\"List\"") != NULL) {
    snprintf(json, sizeof(json),
             "{\"List\":{\"r1\":{\"console\":{\"isReady\":null},"
             "\"web\":{\"isReady\":%s}}}}",
             seats_room.other);
    room_says(json);
    room_state("web", room_now());
  } else if (strstr(text, "\"isReady\":") != NULL) {
    const bool ready = strstr(text, "true") != NULL;
    snprintf(did, sizeof(seats_room.did) - n, ready ? "ready " : "waits ");
    snprintf(json, sizeof(json),
             "{\"Set\":{\"ready\":{\"username\":\"console\",\"isReady\":%s}}}",
             ready ? "true" : "false");
    room_says(json);
  } else if (strstr(text, "\"doSeek\":true") != NULL) {
    snprintf(did, sizeof(seats_room.did) - n, "seek ");
    seats_room.at_ms = seats_room.sought_ms =
        (uint64_t)(strtod(strstr(text, "\"position\":") + 11, NULL) * 1000.0);
    seats_room.set_ms = room_now();
    ++seats_room.command;
    room_state("console", room_now());
  }
  return MPX_OK;
}
static MpxStatus room_poll(void *ctx, uint32_t handle, uint8_t *buf, size_t cap,
                           size_t *len) {
  (void)ctx, (void)handle;
  if (seats_room.drops) {
    seats_room.drops = false;
    return MPX_ERR_IO;
  }
  if (seats_room.ticked_ms == 0u) {
    seats_room.ticked_ms = room_now();
  }
  while (room_now() >= seats_room.ticked_ms + 1000u) {
    seats_room.ticked_ms += 1000u;
    room_state("web", seats_room.ticked_ms);
  }
  if (seats_room.from == seats_room.to) {
    return MPX_ERR_INCOMPLETE;
  }
  const char *next = seats_room.frames[seats_room.from++ % 32u];
  *len = strlen(next);
  CHECK(*len <= cap, "a frame fits");
  memcpy(buf, next, *len);
  return MPX_OK;
}
static MpxStatus room_close(void *ctx, uint32_t handle) {
  (void)ctx, (void)handle;
  return MPX_OK;
}

/* Both watch a film of ten minutes together, at five. */
static void start_in_room(MpxPlatformHal *hal, MpxMediaPlayer *player,
                          MpxKeyValueStorage *kv, const char *other) {
  MpxConsoleAppState *s = &mpx_console_state;
  MpxCatalogItem title = film;
  hal->net.ws_connect = room_connect;
  hal->net.ws_send = room_send;
  hal->net.ws_poll = room_poll;
  hal->net.ws_close = room_close;
  start_signed_in(hal, player, kv, 5000u);
  plays.segments = 300u;
  title.duration_ms = 600000u;
  memset(&seats_room, 0, sizeof(seats_room));
  seats_room.playing = true;
  seats_room.at_ms = 300000u;
  seats_room.set_ms = room_now();
  seats_room.command = 3u;
  seats_room.other = other;
  strcpy(s->syncplay_url, "http://pms.test");
  strcpy(s->auth_url, "http://pms.test");
  s->app.in_room = true;
  strcpy(s->app.room.code, "r1");
  strcpy(s->app.room_code, "r1");
  mpx_app_play(&s->app, &title, 300000u);
  frames_for(hal, 4000u);
  CHECK(player->state == MPX_PLAYER_PLAYING && s->app.room_linked &&
            player->position_ms + 500u >= room_at() &&
            player->position_ms <= room_at() + 500u,
        "both are in step");
  seats_room.did[0] = '\0';
}

static bool in_step(const MpxMediaPlayer *player) {
  const uint64_t room = room_at(), at = player->position_ms;
  return player->state == MPX_PLAYER_PLAYING && at + 500u >= room &&
         at <= room + 500u;
}

/* The server that everybody in a room watches from goes away. */
static void verify_a_room_misses_nothing(void) {
  static MpxMediaPlayer player;
  static MpxKeyValueStorage kv;
  MpxConsoleAppState *s = &mpx_console_state;
  MpxPlatformHal hal = {.net = {.http_request = plays_http}};
  for (unsigned away_s = 20u; away_s <= 200u; away_s += 180u) {
    start_in_room(&hal, &player, &kv, "true");
    plays.away = true;
    frames_for(&hal, 4000u);
    const uint64_t stood = player.position_ms;
    CHECK(!strcmp(seats_room.did, "waits ") && s->app.player_waiting,
          "a picture that stands still is not ready");
    room_other("false");
    frames_for(&hal, 100u);
    const uint64_t last = room_at();
    frames_for(&hal, away_s * 1000u);
    CHECK(!strcmp(seats_room.did, "waits ") && room_at() > last + 19000u,
          "and says nothing more, while the room runs on");
    if (away_s > 30u) {
      CHECK(s->app.player_failed == MPX_FAILURE_LINK, "the card is up");
      /* The clock has run out meanwhile. Nobody watched, so nothing ends. */
      frames_for(&hal, 200000u);
      CHECK(room_at() > 600000u && s->app.screen == MPX_SCREEN_PLAYER,
            "a room that has run out is waited for too");
    }
    plays.away = false;
    frames_for(&hal, 9000u);
    CHECK(!strcmp(seats_room.did, "waits seek ready "),
          "it takes the room back, and then says that it is ready");
    CHECK(seats_room.sought_ms + 1500u >= last &&
              seats_room.sought_ms <= last + 1500u && last >= stood,
          "to where the last one lost the picture");
    CHECK(in_step(&player), "and plays on with it");
  }

  start_in_room(&hal, &player, &kv, "true");
  plays.away = true;
  frames_for(&hal, 60000u);
  plays.away = false;
  frames_for(&hal, 12000u);
  CHECK(!strcmp(seats_room.did, "waits ready ") && in_step(&player),
        "somebody watched on: it joins them where they are");

  start_in_room(&hal, &player, &kv, "null");
  plays.away = true;
  frames_for(&hal, 60000u);
  plays.away = false;
  frames_for(&hal, 12000u);
  CHECK(!strcmp(seats_room.did, "waits ready ") && in_step(&player),
        "and a seat that never said anything may have");

  /* A server that says nothing holds the console up for 20 seconds at a time,
   * which is no delay on the way to the room. */
  hal.net.http_request = silent_http;
  hal.net.set_timeout = held_set_timeout;
  start_in_room(&hal, &player, &kv, "true");
  held_set_timeout(NULL, 0u);
  plays.silent = true;
  uint64_t furthest = 0u;
  unsigned looks = 0u;
  for (uint32_t ms = 0u; ms < 90000u;) {
    ms += held_frame(&hal) + 50u;
    if (!s->room_still || seats_room.from != seats_room.to) {
      continue;
    }
    const uint64_t is = room_at(), says = mpx_sync_projected_position_ms(
                                       &s->app.sync, room_now());
    const uint64_t off = is > says ? is - says : says - is;
    furthest = off > furthest ? off : furthest;
    ++looks;
  }
  printf("  [INFO] a console that was held up is off by %u ms at most\n",
         (unsigned)furthest);
  CHECK(looks > 100u && furthest <= 1100u, "a console that was held up knows where the room is");
  /* A jump takes 600 ms here, and the room goes on meanwhile. */
  start_in_room(&hal, &player, &kv, "true");
  plays.takes_ms = 300u;
  seats_room.at_ms = room_at() + 60000u;
  seats_room.set_ms = room_now();
  const uint64_t before = s->sync_hard_seeks;
  for (uint32_t ms = 0u; ms < 10000u;) {
    ms += held_frame(&hal) + 50u;
  }
  printf("  [INFO] a slow console is in step after %u jumps\n",
         (unsigned)(s->sync_hard_seeks - before));
  CHECK(s->sync_hard_seeks - before <= 3u && in_step(&player),
        "a slow console catches up with the room, and stays there");
  hal.net.http_request = plays_http;
  hal.net.set_timeout = NULL;

  /* The connection to the room is lost on top of it. */
  start_in_room(&hal, &player, &kv, "true");
  plays.away = true;
  frames_for(&hal, 4000u);
  room_other("false");
  frames_for(&hal, 100u);
  const uint64_t last = room_at();
  frames_for(&hal, 10000u);
  seats_room.drops = true;
  frames_for(&hal, 200u);
  strcpy(s->app.room_code, "r1"); /* As the loader does when it finds it. */
  s->app.request.kind = MPX_REQUEST_NONE;
  frames_for(&hal, 8000u);
  CHECK(seats_room.links == 2u && s->app.room_linked, "it is joined again");
  plays.away = false;
  frames_for(&hal, 9000u);
  CHECK(strstr(seats_room.did, "seek ready ") != NULL &&
            seats_room.sought_ms + 1500u >= last &&
            seats_room.sought_ms <= last + 1500u && in_step(&player),
        "the room still goes back to where the last one lost the picture");
}

/* It plays on after all: the server hears of it from the film itself. */
static void verify_a_film_that_goes_on_forgets_its_place(void) {
  static MpxMediaPlayer player;
  static MpxKeyValueStorage kv;
  MpxConsoleAppState *s = &mpx_console_state;
  MpxPlatformHal hal = {.net = {.http_request = plays_http}};
  start_signed_in(&hal, &player, &kv, 5000u);
  const MpxPlace old = {.owner = mpx_console_owner(s), .key = "1",
                        .at_ms = 20000u, .of_ms = 60000u, .left_s = 4000u};
  mpx_places_keep(&s->places, &old);
  mpx_app_play(&s->app, &film, 20000u);
  frames_for(&hal, 1000u);
  CHECK(player.state == MPX_PLAYER_PLAYING && plays.ends == 0u &&
            s->places.count == 0u,
        "the old place is not told while the film plays, nor after");
}

/* The episode row asks the server while the episode plays. */
static void verify_refused_browsing_ends_playback(void) {
  static MpxMediaPlayer player;
  MpxConsoleAppState *s = &mpx_console_state;
  MpxPlatformHal hal = {.net = {.http_request = plays_http}};
  start_runner(&hal, &player);
  memset(&plays, 0, sizeof(plays));
  plays.segments = 30u;
  mpx_loader_reset(&s->loader, &s->app, "http://together.test");
  s->app.libraries_load = MPX_LOAD_READY;
  MpxCatalogItem episode = film;
  episode.type = MPX_ITEM_EPISODE;
  strcpy(episode.parent_key, "70");
  mpx_app_play(&s->app, &episode, 0u);
  play_for(&hal, 1000u);
  CHECK(player.state == MPX_PLAYER_PLAYING, "the episode plays");
  plays.refuse_rows = true;
  mpx_console_browse(s);
  CHECK(s->link != MPX_CONSOLE_LINK_ONLINE && s->plex.token[0] == '\0',
        "a refused token signs out");
  CHECK(plays.stops == 1u && player.state == MPX_PLAYER_IDLE &&
            s->playing_key[0] == '\0',
        "and ends what was playing with it");
}

/* The link to a room dropped, and the room service refuses at once. */
static void verify_rejoin_is_paced(void) {
  static MpxMediaPlayer player;
  MpxConsoleAppState *s = &mpx_console_state;
  MpxPlatformHal hal = {.net = {.http_request = plays_http}};
  start_runner(&hal, &player);
  memset(&plays, 0, sizeof(plays));
  strcpy(s->plex.account_token, "token");
  strcpy(s->plex.machine_id, "pms");
  mpx_loader_reset(&s->loader, &s->app, "http://together.test");
  s->app.playing = film;
  s->app.in_room = true;
  strcpy(s->app.room.code, "r1");
  (void)mpx_app_set_screen(&s->app, MPX_SCREEN_ROOM);
  for (unsigned frame = 0u; frame < 60u; ++frame) {
    s->now_ms += 16u;
    (void)mpx_app_tick(&s->app, NULL, s->now_ms);
    mpx_console_update_room(s, &hal.media);
    s->app.request.shown = true;
    mpx_console_browse(s);
  }
  CHECK(s->app.in_room && plays.rooms == 1u,
        "a room that cannot be found again is not asked for every frame");
  s->now_ms += MPX_CONSOLE_WS_RETRY_MS;
  mpx_console_update_room(s, &hal.media);
  CHECK(s->app.request.kind == MPX_REQUEST_ROOM, "but asked for again later");
}

/* Two taps and the start of a third, all before the next frame. */
static void verify_keys_keep_every_press(void) {
  X1Keys keys = {0};
  uint32_t before = 0u, down = 0u, accept = 0u;
  for (int i = 0; i < 2; ++i) {
    x1_keys_event(&keys, MPX_BTN_DOWN, true);
    x1_keys_event(&keys, MPX_BTN_DOWN, true); /* Windows repeats it. */
    x1_keys_event(&keys, MPX_BTN_DOWN, false);
  }
  x1_keys_event(&keys, MPX_BTN_ACCEPT, true);
  for (int frame = 0; frame < 8; ++frame) {
    const uint32_t held = x1_keys_frame(&keys);
    down += (held & ~before & MPX_BTN_DOWN) != 0u;
    accept += (held & ~before & MPX_BTN_ACCEPT) != 0u;
    CHECK(accept == 0u || down == 2u, "keys keep their order");
    before = held;
  }
  CHECK(down == 2u && accept == 1u, "every tap counts once");
  CHECK(before == MPX_BTN_ACCEPT, "a key that stays down stays held");
}

int main(void) {
  verify_keys_keep_every_press();
  verify_explicit_server();
  verify_opening_can_be_called_off();
  MpxPlatformHal hal;
  LoopbackServer server;

  alarm(60);
  signal(SIGPIPE, SIG_IGN);
  build_ts_clip();
  verify_refused_title_is_closed();
  verify_playback_waits_for_the_server();
  verify_rejoin_is_paced();
  verify_the_server_counts();
  verify_a_place_is_told_later();
  verify_a_film_that_goes_on_forgets_its_place();
  verify_a_silent_server_is_found_out_soon();
  verify_a_starting_server_is_waited_for();
  verify_a_stopped_film_goes_on();
  verify_home_says_that_the_server_is_gone();
  verify_a_room_misses_nothing();
  verify_refused_browsing_ends_playback();
  if (!server_start(&server)) {
    fprintf(stderr, "HAL CONTRACT FAIL: could not start loopback server on "
                    "127.0.0.1 (socket/bind/listen/pthread_create). No HAL "
                    "was exercised; check loopback networking.\n");
    return 1;
  }
  const uint16_t port = server.port;

  /* 1. GameCube (GX) */
  static MpxGxContext gc_ctx;
  CHECK(mpx_gx_hal_init(&gc_ctx, MPX_GX_MODEL_GAMECUBE, &hal) == MPX_OK, "gc");
  verify_hal_contract("gamecube", &hal, MPX_TIER_4, port);
  CHECK(gc_ctx.submitted_quads > 0u && gc_ctx.submitted_video_planes == 1u,
        "gc quads + video plane");
  uint8_t dummy_px[16] = {0};
  uint8_t rgba[5 * 5 * 4] = {0};
  memcpy(&rgba[4 * (4 * 5 + 4)], (uint8_t[]){11, 22, 33, 44}, 4);
  CHECK(hal.gfx.upload_texture(hal.gfx.ctx, 42u, 5u, 5u, rgba,
                               sizeof(rgba) - 1u) == MPX_ERR_INVALID_ARG,
        "gc rejects truncated RGBA");
  CHECK(hal.gfx.upload_texture(hal.gfx.ctx, 42u, 5u, 5u, rgba,
                               sizeof(rgba)) == MPX_OK,
        "gc pads partial tiles");
  const uint8_t *tiled = gc_ctx.textures[0].tex_data_32b;
  CHECK(tiled != NULL && (uintptr_t)tiled % 32 == 0 &&
            tiled[192] == 44 && tiled[193] == 11 &&
            tiled[224] == 22 && tiled[225] == 33 && tiled[226] == 0,
        "gc fourth tile uses aligned AR and GB planes with zero padding");
  static uint8_t oversized[256 * 129 * 4];
  CHECK(hal.gfx.upload_texture(hal.gfx.ctx, 42u, 256u, 129u, oversized,
                               sizeof(oversized)) == MPX_ERR_CAPACITY &&
            gc_ctx.textures[0].width == 5u,
        "gc oversized replacement preserves the prior texture");
  static uint8_t hero[240 * 135 * 4];
  hero[sizeof(hero) - 1] = 255;
  CHECK(hal.gfx.upload_texture(hal.gfx.ctx, 42u, 240, 135, hero,
                               sizeof(hero)) == MPX_OK &&
            tiled[240 * 136 * 4 - 64 + 22] == 255 &&
            tiled[240 * 136 * 4 - 64 + 30] == 0,
        "gc pads the last 240x135 hero tile to 240x136");
  CHECK(hal.gfx.upload_texture(hal.gfx.ctx, 42u, 2u, 2u, dummy_px,
                               sizeof(dummy_px)) == MPX_OK,
        "gc texture upload");
  CHECK(hal.gfx.destroy_texture(hal.gfx.ctx, 42u) == MPX_OK,
        "gc texture destroy");
  CHECK(hal.gfx.destroy_texture(hal.gfx.ctx, 42u) == MPX_ERR_NOT_FOUND,
        "gc double destroy returns NOT_FOUND");
  CHECK(mpx_gx_hal_shutdown(&gc_ctx) == MPX_OK, "gc shutdown");

  /* 2. Wii (GX) */
  static MpxGxContext wii_ctx;
  CHECK(mpx_gx_hal_init(&wii_ctx, MPX_GX_MODEL_WII, &hal) == MPX_OK, "wii");
  verify_hal_contract("wii", &hal, MPX_TIER_4, port);
  CHECK(wii_ctx.submitted_quads > 0u && wii_ctx.submitted_video_planes == 1u,
        "wii quads + video plane");
  CHECK(mpx_gx_hal_shutdown(&wii_ctx) == MPX_OK, "wii shutdown");

  /* 3. PlayStation 2 (GS quads). ps2/tests/test_gs.c looks at the pixels. */
  static MpxPs2Context ps2_ctx;
  CHECK(mpx_ps2_hal_init(&ps2_ctx, &hal) == MPX_OK, "ps2");
  verify_hal_contract("ps2", &hal, MPX_TIER_4, port);
  CHECK(ps2_ctx.quads.quad_count > 0u && ps2_ctx.quads.video_planes == 1u &&
            ps2_ctx.packets.span_count > 0u && !ps2_ctx.packets.full,
        "ps2 gs packets + video plane");
  verify_ps2_colors(&ps2_ctx, &hal);
  verify_ps2_pages(&ps2_ctx, &hal);
  CHECK(mpx_ps2_hal_shutdown(&ps2_ctx) == MPX_OK, "ps2 shutdown");

  /* A small patch of color names a grey picture, and grey stays grey. */
  static uint8_t still[700 * 4];
  for (size_t i = 0u; i < 700u; ++i) {
    const uint8_t red[] = {200u, 40u, 40u, 255u}, grey[] = {90u, 90u, 90u, 255u};
    memcpy(&still[i * 4u], i < 140u ? red : grey, 4u);
  }
  const uint32_t tint = mpx_artwork_average(still, 700u);
  CHECK((tint >> 24) > 170u && (tint >> 16 & 0xFFu) < 60u, "tint of a poster");
  for (size_t i = 0u; i < 700u; ++i)
    memset(&still[i * 4u], 90, 3u);
  CHECK(mpx_artwork_average(still, 700u) == UINT32_C(0x5A5A5A00), "grey tint");

  /* A black logo would vanish on our pages, a light one with a dark edge not. */
  memset(still, 0, sizeof(still));
  for (size_t i = 0u; i < 300u; ++i)
    still[i * 4u + 3u] = 255u;
  CHECK(!mpx_artwork_reads(still, 700u), "a black logo cannot be read");
  for (size_t i = 0u; i < 100u; ++i)
    still[i * 4u] = still[i * 4u + 1u] = 240u;
  CHECK(mpx_artwork_reads(still, 700u), "a light logo can");
  /* On a ground of one color nothing is clear any more. */
  uint8_t pixels[8] = {255u, 255u, 255u, 0u, 10u, 20u, 30u, 255u};
  mpx_artwork_ground(pixels, 2u, UINT32_C(0x40506000));
  CHECK(pixels[0] == 0x40u && pixels[1] == 0x50u && pixels[2] == 0x60u &&
            pixels[3] == 255u && pixels[4] == 10u && pixels[6] == 30u,
        "a clear pixel takes the ground's color, and a solid one keeps its own");

  /* 4. Original Xbox (NV2A quads) */
  static MpxXboxContext xb_ctx;
  CHECK(mpx_xbox_hal_init(&xb_ctx, &hal) == MPX_OK, "xbox");
  verify_hal_contract("xbox", &hal, MPX_TIER_4, port);
  CHECK(xb_ctx.quads.quad_count > 0u && xb_ctx.quads.quads_dropped == 0u &&
            xb_ctx.quads.video_planes == 1u && xb_ctx.frames_presented == 2u,
        "xbox nv2a quads + video plane");
  CHECK(mpx_xbox_hal_shutdown(&xb_ctx) == MPX_OK, "xbox shutdown");

  /* 5. PlayStation 3 (RSX libgcm XRGB8 framebuffer) */
  static MpxPs3Context ps3_ctx;
  CHECK(mpx_ps3_hal_init(&ps3_ctx, MPX_TIER_3, &hal) == MPX_OK, "ps3");
  verify_hal_contract("ps3", &hal, MPX_TIER_3, port);
  CHECK(ps3_ctx.submitted_quads > 0u && ps3_ctx.submitted_video_planes == 1u,
        "ps3 quads + video plane");
  verify_fb_rendered("ps3-fb", &hal, &ps3_ctx.fb_renderer, ps3_ctx.fb_pixels,
                     ps3_ctx.fb_width, ps3_ctx.fb_height, ps3_ctx.fb_stride_px);
  CHECK(mpx_ps3_hal_shutdown(&ps3_ctx) == MPX_OK, "ps3 shutdown");

  /* 6. Xbox 360 (Xenos xe framebuffer) */
  static MpxXbox360Context x360_ctx;
  CHECK(mpx_xbox360_hal_init(&x360_ctx, &hal) == MPX_OK, "xbox360");
  verify_hal_contract("xbox360", &hal, MPX_TIER_3, port);
  CHECK(x360_ctx.submitted_quads > 0u && x360_ctx.submitted_video_planes == 1u,
        "xbox360 quads + video plane");
  verify_fb_pixels("xbox360-fb", &hal, x360_ctx.fb_pixels, x360_ctx.fb_width,
                   x360_ctx.fb_height, x360_ctx.fb_stride_px);
  CHECK(mpx_xbox360_hal_shutdown(&x360_ctx) == MPX_OK, "xbox360 shutdown");

  /* 7. Nintendo Switch (libnx NWindow RGBA8 framebuffer) */
  static MpxSwitchContext sw_ctx;
  CHECK(mpx_switch_hal_init(&sw_ctx, &hal) == MPX_OK, "switch");
  verify_hal_contract("switch", &hal, MPX_TIER_3, port);
  CHECK(sw_ctx.submitted_quads > 0u && sw_ctx.submitted_nv12_planes == 1u,
        "switch quads + nv12 plane");
  verify_fb_kept("switch-fb", &hal, &sw_ctx.fb_renderer,
                 (MpxFbTarget){sw_ctx.fb_pixels, sw_ctx.fb_width, sw_ctx.fb_height,
                               sw_ctx.fb_stride_px, MPX_FB_PIX_ABGR8888, false});
  CHECK(mpx_switch_hal_shutdown(&sw_ctx) == MPX_OK, "switch shutdown");

  /* 8. PlayStation 4 (OpenOrbis VideoOut BGRA8 framebuffer) */
  static MpxPs4Context ps4_ctx;
  CHECK(mpx_ps4_hal_init(&ps4_ctx, &hal) == MPX_OK, "ps4");
  verify_hal_contract("ps4", &hal, MPX_TIER_2, port);
  CHECK(ps4_ctx.submitted_quads > 0u && ps4_ctx.submitted_video_planes == 1u,
        "ps4 quads + video plane");
  verify_fb_rendered("ps4-fb", &hal, &ps4_ctx.fb_renderer, ps4_ctx.fb_pixels,
                     ps4_ctx.fb_width, ps4_ctx.fb_height, ps4_ctx.fb_stride_px);
  CHECK(mpx_ps4_hal_shutdown(&ps4_ctx) == MPX_OK, "ps4 shutdown");

  /* 9. PlayStation 5 (ps5-payload-dev VideoOut BGRA8 framebuffer) */
  static MpxPs5Context ps5_ctx;
  CHECK(mpx_ps5_hal_init(&ps5_ctx, true, &hal) == MPX_OK, "ps5");
  verify_hal_contract("ps5", &hal, MPX_TIER_2, port);
  CHECK(ps5_ctx.submitted_quads > 0u && ps5_ctx.submitted_video_planes == 1u,
        "ps5 quads + video plane");
  verify_fb_kept("ps5-fb", &hal, &ps5_ctx.fb_renderer,
                 (MpxFbTarget){ps5_ctx.fb_pixels, ps5_ctx.fb_width, ps5_ctx.fb_height,
                               ps5_ctx.fb_stride_px, MPX_FB_PIX_ABGR8888, false});
  CHECK(mpx_ps5_hal_shutdown(&ps5_ctx) == MPX_OK, "ps5 shutdown");

  /* 10. Xbox One (1080p60 Win32/GDK BGRA8 framebuffer) */
  static MpxXboxOneContext x1_ctx;
  CHECK(mpx_xbox_one_hal_init(&x1_ctx, MPX_XBOX_ONE_ORIGINAL, &hal) == MPX_OK,
        "xbox-one");
  verify_hal_contract("xbox-one", &hal, MPX_TIER_2, port);
  CHECK(!x1_ctx.hdr10_enabled && x1_ctx.output_width == 1920u &&
            x1_ctx.submitted_quads > 0u && x1_ctx.submitted_video_planes == 1u,
        "xbox-one 1080p SDR");
  verify_fb_pixels("xbox-one-fb", &hal, x1_ctx.fb_pixels, x1_ctx.fb_width,
                   x1_ctx.fb_height, x1_ctx.fb_stride_px);
  CHECK(mpx_xbox_one_hal_shutdown(&x1_ctx) == MPX_OK, "xbox-one shutdown");

  /* 11. Xbox One X (4K60 HDR10 Win32/GDK BGRA8 framebuffer) */
  static MpxXboxOneContext x1x_ctx;
  CHECK(mpx_xbox_one_hal_init(&x1x_ctx, MPX_XBOX_ONE_X, &hal) == MPX_OK,
        "xbox-one-x");
  verify_hal_contract("xbox-one-x", &hal, MPX_TIER_2, port);
  CHECK(x1x_ctx.hdr10_enabled && x1x_ctx.output_width == 3840u &&
            x1x_ctx.submitted_quads > 0u && x1x_ctx.submitted_video_planes == 1u,
        "xbox-one-x 4K60 HDR10");
  verify_fb_pixels("xbox-one-x-fb", &hal, x1x_ctx.fb_pixels, x1x_ctx.fb_width,
                   x1x_ctx.fb_height, x1x_ctx.fb_stride_px);
  CHECK(mpx_xbox_one_hal_shutdown(&x1x_ctx) == MPX_OK, "xbox-one-x shutdown");

  /* 12. Sega Dreamcast (KallistiOS PVR2 quads) */
  static MpxDreamcastContext dc_ctx;
  CHECK(mpx_dreamcast_hal_init(&dc_ctx, &hal) == MPX_OK, "dreamcast");
  verify_hal_contract("dreamcast", &hal, MPX_TIER_4, port);
  CHECK(dc_ctx.quads.quad_count > 0u && dc_ctx.quads.video_planes == 1u &&
            dc_ctx.frames_presented == 2u,
        "dreamcast pvr quads + video plane");
  verify_dreamcast_pvr(&dc_ctx, &hal);
  CHECK(mpx_dreamcast_hal_shutdown(&dc_ctx) == MPX_OK, "dreamcast shutdown");

  CHECK(server_stop(&server), "loopback server stopped and joined");
  CHECK(g_server_fail == 0, "loopback server observed only valid requests");
  CHECK(g_settings_posts == 24u, "every HAL pins and unpins exactly once");
  CHECK(g_server_stops == 12u, "every HAL stopped its Plex transcode");
  CHECK(g_server_segments == 24u, "every HAL fetched segment 0 on open and seek");
  CHECK(g_server_ws_echoes == 12u, "every HAL completed one WebSocket echo");

  if (g_fail != 0) {
    fprintf(stderr, "FAILED %d console HAL contract check(s).\n", g_fail);
    return 1;
  }
  printf("  [PASS] All 12 console HAL contracts verified (loopback HTTP + "
         "RFC 6455 WS + fail-closed TLS, HLS/MPEG-TS media, PCM ring audio, "
         "KV storage, honest host input, GPU draw-list state + PS2 GS packets + "
         "Xbox NV2A quads + Dreamcast PVR quads vs software renderer)\n");
  return 0;
}
