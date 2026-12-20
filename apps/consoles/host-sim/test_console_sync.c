/*
 * Two-console Watch Together test over real HTTPS + WSS.
 *
 * A PS4 HAL client and a Switch HAL client run the shared console_app.h
 * runner (Mbed TLS) against @multiplex/emulate behind an OpenSSL TLS proxy
 * in this process. Checks PIN auth, discovery, /identity, the paginated
 * catalog, HLS + MPEG-TS playback, media-matched Watch Together room
 * creation and discovery over /rooms (past a decoy room for another title),
 * SyncPlay pause/resume/seek/drift between the clients, transcode teardown,
 * SyncPlay arbitration reset on a fresh room, and PIN recovery from a 401 on
 * the final stopped /:/timeline report (injected by the proxy).
 *
 * Usage: test-console-sync <emulator_port> <ca.pem> <server.pem> <server.key>
 * (run through test-console-sync.sh).
 */
#define _POSIX_C_SOURCE 200809L

#include <openssl/err.h>
#include <openssl/ssl.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../ps4/ps4_hal.h"
#include "../switch/switch_hal.h"

/* Runtime endpoints: the TLS proxy port is only known at startup. A custom
 * auth origin makes console_app.h use it for /rooms and SyncPlay too. */
static char g_base_url[64];
#define MPX_PLEX_AUTH_URL g_base_url
#include "../console_app.h"

#define CHECK(cond, ...)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond);          \
      fprintf(stderr, __VA_ARGS__);                                            \
      fprintf(stderr, "\n");                                                   \
      fail_exit();                                                             \
    }                                                                          \
  } while (0)

static pid_t g_proxy = -1;
/* Each byte written makes the proxy answer one stopped /:/timeline report
 * with 401 instead of forwarding it. */
static int g_timeline_401_rd = -1, g_timeline_401_wr = -1;

static void fail_exit(void) {
  if (g_proxy > 0) {
    (void)kill(-g_proxy, SIGKILL);
  }
  exit(1);
}

/* ---------------------------------------------------------------------------
 * TLS proxy: terminates TLS for 127.0.0.1 and relays bytes to the emulator.
 * Discovery advertises the emulator's cleartext connection, so the proxy
 * upgrades /api/v2/resources to https like a real plex.direct PMS.
 * ------------------------------------------------------------------------- */

static bool write_all(int fd, const char *p, size_t n) {
  while (n > 0u) {
    ssize_t w = write(fd, p, n);
    if (w <= 0) {
      return false;
    }
    p += w;
    n -= (size_t)w;
  }
  return true;
}

static bool ssl_write_all(SSL *ssl, const char *p, size_t n) {
  while (n > 0u) {
    int w = SSL_write(ssl, p, n > 65536u ? 65536 : (int)n);
    if (w <= 0) {
      return false;
    }
    p += w;
    n -= (size_t)w;
  }
  return true;
}

static const char *find_bytes(const char *hay, size_t n, const char *needle) {
  size_t k = strlen(needle);
  for (size_t i = 0; k <= n && i <= n - k; ++i) {
    if (memcmp(hay + i, needle, k) == 0) {
      return hay + i;
    }
  }
  return NULL;
}

static int connect_backend(unsigned port) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  struct sockaddr_in addr = {0};
  addr.sin_family = AF_INET;
  addr.sin_port = htons((uint16_t)port);
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (fd < 0 || connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
    _exit(2);
  }
  return fd;
}

/* Rewrites a complete Connection: close response to advertise https. */
static void proxy_resources(SSL *ssl, int be) {
  static char resp[262144], out[sizeof(resp) + 4096];
  size_t n = 0u;
  for (;;) {
    ssize_t r = read(be, resp + n, sizeof(resp) - n);
    if (r <= 0) {
      break;
    }
    n += (size_t)r;
    if (n == sizeof(resp)) {
      _exit(3);
    }
  }
  const char *body = find_bytes(resp, n, "\r\n\r\n");
  if (body == NULL || find_bytes(resp, (size_t)(body - resp), "chunked")) {
    _exit(4);
  }
  body += 4;
  size_t o = 0u;
  for (const char *p = body; p < resp + n;) {
    static const char *const from[] = {"\"protocol\":\"http\"",
                                       "\"uri\":\"http://"};
    static const char *const to[] = {"\"protocol\":\"https\"",
                                     "\"uri\":\"https://"};
    bool replaced = false;
    for (size_t i = 0; i < 2u; ++i) {
      size_t k = strlen(from[i]);
      if ((size_t)(resp + n - p) >= k && memcmp(p, from[i], k) == 0) {
        memcpy(out + o, to[i], strlen(to[i]));
        o += strlen(to[i]);
        p += k;
        replaced = true;
      }
    }
    if (!replaced) {
      out[o++] = *p++;
    }
  }
  char head[2048];
  int hn = snprintf(head, sizeof(head),
                    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                    "Content-Length: %zu\r\nConnection: close\r\n\r\n",
                    o);
  if (strncmp(resp, "HTTP/1.1 200", 12) != 0 || hn < 0 ||
      !ssl_write_all(ssl, head, (size_t)hn) || !ssl_write_all(ssl, out, o)) {
    _exit(5);
  }
}

static void proxy_connection(SSL_CTX *ctx, int fd, unsigned backend) {
  SSL *ssl = SSL_new(ctx);
  if (ssl == NULL || SSL_set_fd(ssl, fd) != 1 || SSL_accept(ssl) != 1) {
    _exit(0); /* Handshake rejected by the client. */
  }
  int be = connect_backend(backend);
  char head[16384];
  size_t n = 0u;
  while (find_bytes(head, n, "\r\n\r\n") == NULL) {
    int r = SSL_read(ssl, head + n, (int)(sizeof(head) - n));
    if (r <= 0 || (n += (size_t)r) == sizeof(head)) {
      _exit(0);
    }
  }
  char armed;
  if (strncmp(head, "GET /:/timeline?", 16) == 0 &&
      find_bytes(head, n, "state=stopped") != NULL &&
      read(g_timeline_401_rd, &armed, 1) == 1) {
    static const char unauthorized[] =
        "HTTP/1.1 401 Unauthorized\r\nContent-Type: application/json\r\n"
        "Content-Length: 2\r\nConnection: close\r\n\r\n{}";
    (void)ssl_write_all(ssl, unauthorized, sizeof(unauthorized) - 1u);
    (void)SSL_shutdown(ssl);
    _exit(0);
  }
  if (!write_all(be, head, n)) {
    _exit(6);
  }
  if (strncmp(head, "GET /api/v2/resources", 21) == 0) {
    proxy_resources(ssl, be);
    (void)SSL_shutdown(ssl);
    _exit(0);
  }
  char buf[65536];
  for (;;) {
    struct pollfd fds[2] = {{fd, POLLIN, 0}, {be, POLLIN, 0}};
    if (SSL_pending(ssl) == 0 && poll(fds, 2, -1) < 0) {
      _exit(7);
    }
    if (SSL_pending(ssl) > 0 || (fds[0].revents & (POLLIN | POLLHUP)) != 0) {
      int r = SSL_read(ssl, buf, (int)sizeof(buf));
      if (r <= 0 || !write_all(be, buf, (size_t)r)) {
        break;
      }
    }
    if ((fds[1].revents & (POLLIN | POLLHUP)) != 0) {
      ssize_t r = read(be, buf, sizeof(buf));
      if (r <= 0 || !ssl_write_all(ssl, buf, (size_t)r)) {
        break;
      }
    }
  }
  (void)SSL_shutdown(ssl);
  _exit(0);
}

static unsigned start_proxy(unsigned backend, const char *cert,
                            const char *key) {
  int listener = socket(AF_INET, SOCK_STREAM, 0);
  struct sockaddr_in addr = {0};
  socklen_t len = sizeof(addr);
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  int one = 1;
  CHECK(listener >= 0 &&
            setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) ==
                0 &&
            bind(listener, (struct sockaddr *)&addr, sizeof(addr)) == 0 &&
            listen(listener, 64) == 0 &&
            getsockname(listener, (struct sockaddr *)&addr, &len) == 0,
        "proxy listen");
  int fault[2];
  CHECK(pipe(fault) == 0 && fcntl(fault[0], F_SETFL, O_NONBLOCK) == 0,
        "timeline 401 pipe");
  g_timeline_401_rd = fault[0];
  g_timeline_401_wr = fault[1];
  fflush(NULL);
  g_proxy = fork();
  CHECK(g_proxy >= 0, "fork proxy");
  if (g_proxy == 0) {
    close(g_timeline_401_wr);
    (void)setpgid(0, 0);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_IGN); /* auto-reap connection workers */
    alarm(120);
    SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
    if (ctx == NULL ||
        SSL_CTX_use_certificate_file(ctx, cert, SSL_FILETYPE_PEM) != 1 ||
        SSL_CTX_use_PrivateKey_file(ctx, key, SSL_FILETYPE_PEM) != 1) {
      _exit(8);
    }
    for (;;) {
      int fd = accept(listener, NULL, NULL);
      if (fd < 0) {
        continue;
      }
      pid_t worker = fork();
      if (worker == 0) {
        close(listener);
        proxy_connection(ctx, fd, backend);
      }
      close(fd);
    }
  }
  (void)setpgid(g_proxy, g_proxy);
  close(listener);
  close(g_timeline_401_rd);
  return ntohs(addr.sin_port);
}

/* ---------------------------------------------------------------------------
 * Harness HTTPS client (its own socket + TLS context) for test controls.
 * ------------------------------------------------------------------------- */

static MpxSockNetContext g_harness_net_ctx;
static MpxNetHal g_harness_net;
static MpxMbedTlsContext g_harness_tls;
static MpxTlsOps g_harness_tls_ops;
static uint8_t g_harness_buf[65536];

static void harness_init(const char *ca_file) {
  static uint8_t pem[MPX_CONSOLE_CA_PEM_MAX];
  FILE *f = fopen(ca_file, "rb");
  CHECK(f != NULL, "open %s", ca_file);
  size_t n = fread(pem, 1u, sizeof(pem) - 1u, f);
  CHECK(feof(f) && n > 0u && fclose(f) == 0, "read %s", ca_file);
  pem[n] = 0;
  CHECK(mpx_sock_net_init(&g_harness_net_ctx, 5000u, &g_harness_net) ==
                MPX_OK &&
            mpx_tls_mbedtls_init(&g_harness_tls, pem, n + 1u,
                                 &g_harness_tls_ops) == MPX_OK,
        "harness TLS init");
  g_harness_net_ctx.tls_ops = &g_harness_tls_ops;
}

static const char *harness_request(const char *method, const char *path,
                                   const char *token, const char *body) {
  char url[256], headers[384];
  snprintf(url, sizeof(url), "%s%s", g_base_url, path);
  snprintf(headers, sizeof(headers),
           "Accept: application/json\r\nContent-Type: application/json\r\n"
           "X-Plex-Token: %s\r\n",
           token != NULL ? token : "");
  MpxHttpResponse resp = {0};
  MpxStatus st = g_harness_net.http_request(
      g_harness_net.ctx, method, url, headers, (const uint8_t *)body,
      body != NULL ? strlen(body) : 0u, g_harness_buf,
      sizeof(g_harness_buf) - 1u, &resp);
  CHECK(st == MPX_OK && resp.status_code >= 200u && resp.status_code < 300u,
        "%s %s st=%d status=%u", method, path, (int)st,
        (unsigned)resp.status_code);
  g_harness_buf[resp.body_len] = 0;
  return (const char *)g_harness_buf;
}

static unsigned long active_transcodes(void) {
  const char *body = harness_request("GET", "/emulate/status", NULL, NULL);
  const char *at = strstr(body, "\"activeTranscodes\":");
  CHECK(at != NULL, "status body: %s", body);
  return strtoul(at + strlen("\"activeTranscodes\":"), NULL, 10);
}

/* ---------------------------------------------------------------------------
 * Console clients
 * ------------------------------------------------------------------------- */

typedef struct Client {
  const char *name;
  MpxConsoleAppState *s;
  MpxPlatformHal hal;
  MpxSockNetContext *net_ctx;
  MpxMediaPlayer *player;
  MpxAppConfig cfg;
} Client;

static MpxPs4Context g_ps4;
static MpxSwitchContext g_switch;
static MpxConsoleAppState g_state_b;
static Client g_a, g_b;

static void frame(Client *c, uint32_t buttons) {
  MpxInputState input = {0};
  input.buttons_pressed = buttons;
  mpx_console_app_frame(c->s, &c->hal, &c->cfg, input, mpx_console_now_us());
}

static void pump(uint32_t a_buttons, uint32_t b_buttons) {
  frame(&g_a, a_buttons);
  frame(&g_b, b_buttons);
  struct timespec nap = {0, 4000000L};
  (void)nanosleep(&nap, NULL);
}

static void press(Client *c, uint32_t buttons) {
  pump(c == &g_a ? buttons : 0u, c == &g_b ? buttons : 0u);
}

static bool pump_until_ms(uint64_t timeout_ms, bool (*done)(void)) {
  uint64_t end = mpx_console_now_us() + timeout_ms * 1000u;
  while (!done()) {
    if (mpx_console_now_us() > end) {
      return false;
    }
    pump(0u, 0u);
  }
  return true;
}

static void pump_for_ms(uint64_t ms) {
  uint64_t end = mpx_console_now_us() + ms * 1000u;
  while (mpx_console_now_us() < end) {
    pump(0u, 0u);
  }
}

static uint64_t pos(const Client *c) { return c->player->position_ms; }

static uint64_t gap(uint64_t x, uint64_t y) { return x > y ? x - y : y - x; }

static bool both_online(void) {
  return g_a.s->link == MPX_CONSOLE_LINK_ONLINE &&
         g_b.s->link == MPX_CONSOLE_LINK_ONLINE;
}

static bool a_joined_paused(void) {
  return g_a.s->plex.ws_connected && g_a.s->app.player_paused &&
         g_a.player->state == MPX_PLAYER_PAUSED;
}

static bool a_playing_claimed(void) {
  return g_a.player->state == MPX_PLAYER_PLAYING && g_a.s->ws_states_sent == 1u;
}

static bool b_synced_playing(void) {
  return g_b.s->plex.ws_connected && g_b.player->state == MPX_PLAYER_PLAYING &&
         gap(pos(&g_a), pos(&g_b)) < 300u;
}

static bool b_paused(void) { return g_b.player->state == MPX_PLAYER_PAUSED; }

static uint64_t g_b_seek_floor;
static uint64_t g_b_hard_seeks;
static bool b_seeked_forward(void) {
  return g_b.player->state == MPX_PLAYER_PLAYING &&
         g_b.s->sync_hard_seeks > g_b_hard_seeks && pos(&g_b) >= g_b_seek_floor;
}

static uint64_t g_b_nudges;
static int32_t g_b_nudge_rate = 1000;
static bool b_nudged(void) {
  if (g_b.s->sync_soft_nudges > g_b_nudges) {
    g_b_nudge_rate = g_b.player->rate_milli;
    return true;
  }
  return false;
}

static bool a_pin_recovery(void) {
  return g_a.s->link == MPX_CONSOLE_LINK_PIN &&
         g_a.s->app.screen == MPX_SCREEN_PIN_AUTH &&
         g_a.s->playing_key[0] == '\0' && g_a.s->plex.token[0] == '\0' &&
         g_a.player->state == MPX_PLAYER_IDLE;
}

static bool a_stop_retried(void) {
  return !mpx_console_stop_pending(g_a.player);
}

static bool a_online(void) { return g_a.s->link == MPX_CONSOLE_LINK_ONLINE; }

static bool a_stops_released(void) {
  return !mpx_console_stop_pending(g_a.player) && active_transcodes() == 0u;
}

static char g_room1[MPX_APP_ROOM_CODE_MAX];
/* A fresh room starts paused at commandId 0; stale arbitration from an
 * earlier room would reject its State. */
static bool a_fresh_room_synced(void) {
  return g_a.s->plex.ws_connected && g_a.s->app.room_code[0] != '\0' &&
         strcmp(g_a.s->app.room_code, g_room1) != 0 &&
         g_a.s->app.sync.command_id == 0u && g_a.s->app.sync.paused &&
         g_a.s->app.player_paused;
}

static void start_client(Client *c) {
  MpxStatus st = mpx_console_app_start(c->s, &c->hal, c->player, c->net_ctx,
                                       &c->cfg, NULL);
  CHECK(st == MPX_OK, "%s start=%d", c->name, (int)st);
  CHECK(c->s->tls_ready && c->net_ctx->tls_ops == &c->s->tls_ops,
        "%s Mbed TLS attached to the socket HAL", c->name);
  CHECK(c->s->link == MPX_CONSOLE_LINK_PIN && c->s->plex.pin_id != 0u,
        "%s HTTPS PIN request (link=%d)", c->name, (int)c->s->link);
}

static void approve_pin(const Client *c) {
  char path[64];
  snprintf(path, sizeof(path), "/emulate/pins/%" PRIu64 "/approve",
           c->s->plex.pin_id);
  (void)harness_request("POST", path, NULL, "{}");
}

static void check_online(const Client *c) {
  const MpxPlexClient *p = &c->s->plex;
  CHECK(strncmp(p->server_base_url, "https://127.0.0.1:", 18) == 0 &&
            p->machine_id[0] != '\0',
        "%s discovered %s machine=%s", c->name, p->server_base_url,
        p->machine_id);
  CHECK(c->s->app.shelves[MPX_MEDIA_MOVIE].item_count > 0u &&
            c->s->app.screen == MPX_SCREEN_HOME,
        "%s HTTPS catalog loaded", c->name);
  printf("PASS: %s HTTPS PIN + /api/v2/resources + /identity + catalog "
         "(server=%s movies=%zu)\n",
         c->name, p->server_base_url,
         c->s->app.shelves[MPX_MEDIA_MOVIE].item_count);
}

static void check_hls_open(const Client *c) {
  CHECK(c->s->playing_key[0] != '\0' &&
            strncmp(c->player->playlist_url, "https://127.0.0.1:", 18) == 0 &&
            strstr(c->player->playlist_url, "start.m3u8") != NULL &&
            strstr(c->player->playlist_url, "waitForSegments=1") != NULL &&
            c->player->segments_fetched > 0u &&
            c->player->ts.packets_parsed > 0u,
        "%s HTTPS HLS + MPEG-TS open (segments=%" PRIu64 ")", c->name,
        c->player->segments_fetched);
  printf("PASS: %s HTTPS HLS start.m3u8?waitForSegments=1 + MPEG-TS "
         "(segments=%" PRIu64 " ts_packets=%" PRIu64 ")\n",
         c->name, c->player->segments_fetched, c->player->ts.packets_parsed);
}

static void source_uri_for(const Client *c, const char *key, char *out,
                           size_t cap) {
  MpxStatus st =
      mpx_plex_build_source_uri(c->s->plex.machine_id, key, out, cap);
  CHECK(st == MPX_OK, "%s sourceUri for %s st=%d", c->name, key, (int)st);
}

/* Moves home focus on the movie shelf to the title with rating_key. */
static void focus_movie(Client *c, const char *key) {
  CHECK(c->s->app.screen == MPX_SCREEN_HOME &&
            c->s->app.active_shelf == MPX_MEDIA_MOVIE,
        "%s on the movie shelf (screen=%d shelf=%d)", c->name,
        (int)c->s->app.screen, (int)c->s->app.active_shelf);
  size_t count = c->s->app.shelves[MPX_MEDIA_MOVIE].item_count;
  while (c->s->app.shelf_focus_col[MPX_MEDIA_MOVIE] > 0u) {
    press(c, MPX_BTN_LEFT);
  }
  for (size_t i = 0u; i < count; ++i) {
    const MpxCatalogItem *item = mpx_app_focused_item(&c->s->app);
    if (item != NULL && strcmp(item->rating_key, key) == 0) {
      return;
    }
    press(c, MPX_BTN_RIGHT);
  }
  CHECK(false, "%s has movie %s in its catalog", c->name, key);
}

/* Returns the sourceUri of room in a GET /rooms body, or "" if absent. */
static void room_source(const char *body, const char *room, char *out,
                        size_t cap) {
  char quoted[MPX_APP_ROOM_CODE_MAX + 8];
  snprintf(quoted, sizeof(quoted), "\"id\":\"%s\"", room);
  out[0] = '\0';
  const char *at = strstr(body, quoted);
  const char *end = at != NULL ? strchr(at, '}') : NULL;
  const char *src = at != NULL ? strstr(at, "\"sourceUri\":\"") : NULL;
  if (src == NULL || end == NULL || src > end) {
    return;
  }
  src += strlen("\"sourceUri\":\"");
  size_t n = strcspn(src, "\"");
  if (n < cap) {
    memcpy(out, src, n);
    out[n] = '\0';
  }
}

static void check_room_media(const Client *c, const char *room,
                             const char *key) {
  char want[256], got[256];
  source_uri_for(c, key, want, sizeof(want));
  const char *body =
      harness_request("GET", "/rooms", c->s->plex.account_token, NULL);
  room_source(body, room, got, sizeof(got));
  char path[40];
  snprintf(path, sizeof(path), "/library/metadata/%s", key);
  CHECK(mpx_plex_source_uri_matches(want, got) && strstr(got, path) != NULL,
        "room %s is for movie %s (sourceUri=%s want=%s): %s", room, key, got,
        want, body);
}

/* Home -> detail -> Play, outside any room. */
static void play_solo(Client *c) {
  press(c, MPX_BTN_ACCEPT); /* home -> detail */
  press(c, MPX_BTN_ACCEPT); /* Play */
  CHECK(c->s->app.screen == MPX_SCREEN_PLAYER && !c->s->app.player_in_room,
        "%s playing outside the room (screen=%d)", c->name,
        (int)c->s->app.screen);
  check_hls_open(c);
}

/* The runner found or created the room over /rooms and sent the Hello. */
static void check_room_joined(const Client *c) {
  CHECK(c->s->app.screen == MPX_SCREEN_ROOM && c->s->app.player_in_room,
        "%s in the Watch Together room (screen=%d)", c->name,
        (int)c->s->app.screen);
  CHECK(c->s->plex.ws_connected &&
            strncmp(c->s->app.room_code, "room-", 5) == 0 &&
            strcmp(c->s->app.room_code, c->cfg.local_device_id) != 0,
        "%s joined a real room over WSS (ws=%d room=%s)", c->name,
        (int)c->s->plex.ws_connected, c->s->app.room_code);
}

int main(int argc, char **argv) {
  if (argc != 5) {
    fprintf(stderr,
            "usage: %s <emulator_port> <ca.pem> <server.pem> <server.key>\n",
            argv[0]);
    return 2;
  }
  signal(SIGPIPE, SIG_IGN);
  unsigned backend = (unsigned)strtoul(argv[1], NULL, 10);
  unsigned port = start_proxy(backend, argv[3], argv[4]);
  snprintf(g_base_url, sizeof(g_base_url), "https://127.0.0.1:%u", port);
  printf("TLS proxy %s -> http://127.0.0.1:%u\n", g_base_url, backend);
  CHECK(setenv("MPX_CONSOLE_CA_FILE", argv[2], 1) == 0, "setenv");
  harness_init(argv[2]);

  g_a.name = "ps4";
  g_a.s = &mpx_console_state;
  g_a.net_ctx = &g_ps4.net_ctx;
  g_a.player = &g_ps4.media_ctx;
  g_a.cfg = (MpxAppConfig){"ps4", "ps4-orbis-piglet", MPX_TIER_2,
                           MPX_PS4_RAM_BUDGET_BYTES};
  CHECK(mpx_ps4_hal_init(&g_ps4, &g_a.hal) == MPX_OK, "PS4 HAL init");
  g_b.name = "switch";
  g_b.s = &g_state_b;
  g_b.net_ctx = &g_switch.net_ctx;
  g_b.player = &g_switch.media_ctx;
  CHECK(mpx_switch_hal_init(&g_switch, true, &g_b.hal) == MPX_OK,
        "Switch HAL init");
  g_b.cfg = (MpxAppConfig){"switch", "switch-deko3d-nvdec", g_switch.tier,
                           MPX_SWITCH_RAM_BUDGET_BYTES};

  /* 1. HTTPS PIN auth, discovery, identity and paginated catalog. */
  start_client(&g_a);
  start_client(&g_b);
  approve_pin(&g_a);
  approve_pin(&g_b);
  CHECK(pump_until_ms(15000u, both_online), "both consoles online (a=%d b=%d)",
        (int)g_a.s->link, (int)g_b.s->link);
  check_online(&g_a);
  check_online(&g_b);

  /* 2. A decoy room for movie 101 is listed first. A selects movie 102,
   * plays solo, then MENU opens Watch Together: no listed room matches
   * 102's sourceUri, so the runner POSTs /rooms for 102 and joins over WSS
   * (the decoy must not be joined). */
  char decoy_body[384], decoy_src[256];
  source_uri_for(&g_a, "101", decoy_src, sizeof(decoy_src));
  snprintf(decoy_body, sizeof(decoy_body),
           "{\"title\":\"First Light\",\"sourceUri\":\"%s\"}", decoy_src);
  const char *decoy_resp =
      harness_request("POST", "/rooms", g_a.s->plex.account_token, decoy_body);
  char decoy[MPX_APP_ROOM_CODE_MAX];
  const char *decoy_id = strstr(decoy_resp, "\"id\":\"");
  CHECK(decoy_id != NULL, "decoy room created: %s", decoy_resp);
  decoy_id += strlen("\"id\":\"");
  snprintf(decoy, sizeof(decoy), "%.*s", (int)strcspn(decoy_id, "\""),
           decoy_id);
  focus_movie(&g_a, "102");
  play_solo(&g_a);
  CHECK(strcmp(g_a.s->playing_key, "102") == 0, "A plays movie 102 (key=%s)",
        g_a.s->playing_key);
  press(&g_a, MPX_BTN_MENU);
  check_room_joined(&g_a);
  char room[MPX_APP_ROOM_CODE_MAX];
  snprintf(room, sizeof(room), "%s", g_a.s->app.room_code);
  CHECK(strcmp(room, decoy) != 0, "A skipped the movie 101 decoy room %s",
        decoy);
  check_room_media(&g_a, room, "102");
  check_room_media(&g_a, decoy, "101");
  printf("PASS: A created room %s for movie 102 via POST /rooms (skipped "
         "decoy %s for 101) and joined over WSS\n",
         room, decoy);

  /* 3. A adopts the paused room state, then plays. */
  CHECK(pump_until_ms(5000u, a_joined_paused),
        "A joined over WSS and paused with the room (ws=%d state=%d)",
        (int)g_a.s->plex.ws_connected, (int)g_a.player->state);
  press(&g_a, MPX_BTN_RIGHT); /* Ready -> Sync play */
  press(&g_a, MPX_BTN_ACCEPT);
  CHECK(pump_until_ms(3000u, a_playing_claimed), "A play claim sent");

  /* 4. B accepts A's invite (room membership), then opens Watch Together
   * from the detail screen; its GET /rooms discovers A's room. */
  char join[64];
  snprintf(join, sizeof(join), "/rooms/%s/join", decoy);
  (void)harness_request("POST", join, g_b.s->plex.account_token, "{}");
  snprintf(join, sizeof(join), "/rooms/%s/join", room);
  (void)harness_request("POST", join, g_b.s->plex.account_token, "{}");
  focus_movie(&g_b, "102");
  press(&g_b, MPX_BTN_ACCEPT); /* home -> detail */
  press(&g_b, MPX_BTN_DOWN);   /* Play -> Watch Together */
  press(&g_b, MPX_BTN_ACCEPT); /* start playback in the room */
  check_hls_open(&g_b);
  check_room_joined(&g_b);
  CHECK(strcmp(g_b.s->playing_key, "102") == 0 &&
            strcmp(g_b.s->app.room_code, room) == 0,
        "B discovered A's movie 102 room (a=%s b=%s key=%s)", room,
        g_b.s->app.room_code, g_b.s->playing_key);
  printf("PASS: B discovered movie 102 room %s via GET /rooms sourceUri "
         "(skipped decoy %s) and joined over WSS\n",
         room, decoy);
  CHECK(pump_until_ms(5000u, b_synced_playing),
        "B synchronized (a=%" PRIu64 " b=%" PRIu64 " state=%d)", pos(&g_a),
        pos(&g_b), (int)g_b.player->state);
  pump_for_ms(1500u);
  CHECK(g_b.s->ws_states_sent == 0u, "B never claimed (sent=%" PRIu64 ")",
        g_b.s->ws_states_sent);
  CHECK(active_transcodes() == 2u, "two active transcodes");
  printf("PASS: 2-client WSS room %s (a=%" PRIu64 " b=%" PRIu64 " ms)\n", room,
         pos(&g_a), pos(&g_b));

  /* 5. A pauses -> B pauses its MpxMediaPlayer without echoing. */
  press(&g_a, MPX_BTN_ACCEPT);
  CHECK(pump_until_ms(3000u, b_paused), "B paused (state=%d)",
        (int)g_b.player->state);
  pump_for_ms(1500u); /* include at least one server State tick */
  CHECK(b_paused() && g_b.s->app.player_paused &&
            gap(pos(&g_a), pos(&g_b)) <= 2u,
        "B holds A's pause position (a=%" PRIu64 " b=%" PRIu64 ")", pos(&g_a),
        pos(&g_b));
  CHECK(g_b.s->ws_states_sent == 0u && g_a.s->ws_states_sent == 2u,
        "no echo (a_sent=%" PRIu64 " b_sent=%" PRIu64 ")",
        g_a.s->ws_states_sent, g_b.s->ws_states_sent);
  printf("PASS: pause propagated without echo (pos=%" PRIu64 " ms)\n",
         pos(&g_b));

  /* 6. A resumes and seeks +5000 ms -> B HARD_SEEKs its player. */
  uint64_t b_before = pos(&g_b);
  g_b_seek_floor = b_before + 4500u;
  g_b_hard_seeks = g_b.s->sync_hard_seeks;
  press(&g_a, MPX_BTN_ACCEPT);
  MpxStatus st = mpx_console_seek(g_a.s, &g_a.hal.media, pos(&g_a) + 5000u);
  CHECK(st == MPX_OK, "A seek=%d", (int)st);
  CHECK(pump_until_ms(5000u, b_seeked_forward),
        "B hard seek (before=%" PRIu64 " now=%" PRIu64 " seeks=%" PRIu64 ")",
        b_before, pos(&g_b), g_b.s->sync_hard_seeks);
  pump_for_ms(1500u);
  CHECK(gap(pos(&g_a), pos(&g_b)) < 150u && g_b.s->ws_states_sent == 0u,
        "B tracks A after the seek (a=%" PRIu64 " b=%" PRIu64 ")", pos(&g_a),
        pos(&g_b));
  printf("PASS: resume + HARD_SEEK %" PRIu64 " -> %" PRIu64 " ms\n", b_before,
         pos(&g_b));

  /* 7. 180 ms of drift on B -> SOFT_NUDGE on its MpxMediaPlayer. */
  g_b_nudges = g_b.s->sync_soft_nudges;
  g_b.player->position_ms -= 180u;
  CHECK(pump_until_ms(3000u, b_nudged), "B soft nudge (nudges=%" PRIu64 ")",
        g_b.s->sync_soft_nudges);
  CHECK(g_b_nudge_rate != 1000, "nudged rate=%d", (int)g_b_nudge_rate);
  printf("PASS: SOFT_NUDGE rate_milli=%d\n", (int)g_b_nudge_rate);

  /* 8. Leave over HTTPS. A's timeline and transcode stop are dropped (503),
   * so the stop stays pending and the periodic retry must release it. */
  (void)harness_request("POST", "/emulate/fault", NULL, "{\"dropNext\":2}");
  frame(&g_a, MPX_BTN_BACK);
  CHECK(g_a.s->playing_key[0] == '\0' && mpx_console_stop_pending(g_a.player) &&
            active_transcodes() == 2u,
        "A's dropped transcode stop is pending");
  CHECK(pump_until_ms(8000u, a_stop_retried),
        "A retried the transcode stop (pending=%d)",
        mpx_console_stop_pending(g_a.player));
  CHECK(active_transcodes() == 1u, "A's transcode released by the retry");
  printf("PASS: dropped transcode stop retried\n");
  press(&g_b, MPX_BTN_BACK);
  pump_for_ms(200u);
  CHECK(g_a.s->playing_key[0] == '\0' && g_b.s->playing_key[0] == '\0' &&
            !mpx_console_stop_pending(g_a.player) &&
            !mpx_console_stop_pending(g_b.player) &&
            !g_a.s->plex.ws_connected && !g_b.s->plex.ws_connected,
        "media closed and rooms left");
  CHECK(g_a.s->app.last_drift_ms == 0 && g_b.s->app.last_drift_ms == 0 &&
            g_a.s->app.room_code[0] == '\0' && g_b.s->app.room_code[0] == '\0',
        "room drift and code cleared on leave (a=%" PRId64 " b=%" PRId64 ")",
        (int64_t)g_a.s->app.last_drift_ms, (int64_t)g_b.s->app.last_drift_ms);
  unsigned long active = active_transcodes();
  CHECK(active == 0u, "activeTranscodes=%lu", active);
  CHECK(g_a.s->link == MPX_CONSOLE_LINK_ONLINE &&
            g_b.s->link == MPX_CONSOLE_LINK_ONLINE,
        "both consoles still online");
  printf("PASS: transcode teardown activeTranscodes=0\n");

  /* 9. Room 1 issued claims, then A left it and the host deletes it. A fresh
   * room for the same title starts paused at commandId 0: A must reset its
   * SyncPlay arbitration on entry and adopt that state, not reject it as
   * older than Room 1's claims. */
  uint64_t room1_cmd = g_a.s->app.sync.command_id;
  uint64_t a_sent = g_a.s->ws_states_sent;
  CHECK(room1_cmd >= 1u && !g_a.s->app.player_paused,
        "Room 1 issued claims (command_id=%" PRIu64 " paused=%d)", room1_cmd,
        (int)g_a.s->app.player_paused);
  snprintf(g_room1, sizeof(g_room1), "%s", room);
  char del[64];
  snprintf(del, sizeof(del), "/rooms/%s", room);
  (void)harness_request("DELETE", del, g_a.s->plex.account_token, NULL);
  CHECK(g_a.s->app.screen == MPX_SCREEN_HOME, "A home (screen=%d)",
        (int)g_a.s->app.screen);
  focus_movie(&g_a, "102");
  press(&g_a, MPX_BTN_MENU);
  CHECK(pump_until_ms(5000u, a_fresh_room_synced),
        "A synced to fresh room (room=%s ws=%d command_id=%" PRIu64
        " sync_paused=%d paused=%d)",
        g_a.s->app.room_code, (int)g_a.s->plex.ws_connected,
        g_a.s->app.sync.command_id, (int)g_a.s->app.sync.paused,
        (int)g_a.s->app.player_paused);
  char room2[MPX_APP_ROOM_CODE_MAX];
  snprintf(room2, sizeof(room2), "%s", g_a.s->app.room_code);
  CHECK(strcmp(room2, decoy) != 0, "A skipped the decoy for Room 2");
  check_room_media(&g_a, room2, "102");
  pump_for_ms(1500u); /* include at least one server State tick */
  CHECK(a_fresh_room_synced() && g_a.s->ws_states_sent == a_sent &&
            g_a.s->ws_sent_command == 0u,
        "Room 2 stays at commandId 0 without claims (command_id=%" PRIu64
        " sent=%" PRIu64 ")",
        g_a.s->app.sync.command_id, g_a.s->ws_states_sent);
  printf("PASS: fresh room %s after deleting %s: connected=1 paused=1 "
         "command_id=0 (Room 1 reached %" PRIu64 ")\n",
         room2, room, room1_cmd);
  press(&g_a, MPX_BTN_BACK);
  CHECK(!g_a.s->plex.ws_connected && g_a.s->app.room_code[0] == '\0',
        "A left Room 2");

  /* 10. Accounts reset: the PMS rejects the token mid-playback (401 on
   * /:/timeline) -> media closed, token cleared, PIN recovery. */
  play_solo(&g_a);
  (void)harness_request("POST", "/emulate/reset", NULL, "{}");
  CHECK(pump_until_ms(20000u, a_pin_recovery),
        "A recovered from playback 401 via PIN (link=%d screen=%d key=%s)",
        (int)g_a.s->link, (int)g_a.s->app.screen, g_a.s->playing_key);
  approve_pin(&g_a);
  CHECK(pump_until_ms(5000u, a_online), "A online after the new PIN");
  printf("PASS: playback 401 -> media closed, token cleared, PIN %s "
         "approved\n",
         g_a.s->plex.pin_code);

  /* 11. The final stopped /:/timeline report gets a 401 while backing out of
   * playback: A must not stay "authenticated" with an empty token. It
   * returns to PIN auth, rediscovers its server after approval, and plays
   * again cleanly. */
  play_solo(&g_a);
  pump_for_ms(300u);
  CHECK(write(g_timeline_401_wr, "x", 1) == 1, "arm timeline 401");
  press(&g_a, MPX_BTN_BACK);
  CHECK(g_a.s->link == MPX_CONSOLE_LINK_PIN &&
            g_a.s->app.screen == MPX_SCREEN_PIN_AUTH &&
            !g_a.s->app.authenticated && g_a.s->plex.token[0] == '\0' &&
            g_a.s->playing_key[0] == '\0' && g_a.s->plex.pin_id != 0u &&
            g_a.s->discover_after_pin,
        "stopped 401 -> PIN (link=%d screen=%d auth=%d token_empty=%d "
        "discover=%d)",
        (int)g_a.s->link, (int)g_a.s->app.screen, (int)g_a.s->app.authenticated,
        g_a.s->plex.token[0] == '\0', (int)g_a.s->discover_after_pin);
  approve_pin(&g_a);
  CHECK(pump_until_ms(5000u, a_online), "A online after the stopped-401 PIN");
  CHECK(!g_a.s->discover_after_pin && g_a.s->app.authenticated &&
            g_a.s->plex.token[0] != '\0',
        "A rediscovered its server after the PIN");
  check_online(&g_a);
  play_solo(&g_a);
  pump_for_ms(500u);
  CHECK(g_a.player->state == MPX_PLAYER_PLAYING &&
            g_a.s->link == MPX_CONSOLE_LINK_ONLINE,
        "A plays after the stopped-401 recovery (state=%d)",
        (int)g_a.player->state);
  press(&g_a, MPX_BTN_BACK);
  CHECK(g_a.s->link == MPX_CONSOLE_LINK_ONLINE &&
            g_a.s->playing_key[0] == '\0' &&
            g_a.s->app.screen != MPX_SCREEN_PIN_AUTH,
        "A stopped cleanly (link=%d screen=%d)", (int)g_a.s->link,
        (int)g_a.s->app.screen);
  CHECK(pump_until_ms(12000u, a_stops_released),
        "transcodes released (pending=%d)",
        mpx_console_stop_pending(g_a.player));
  printf("PASS: stopped /:/timeline 401 -> PIN %s, rediscovery, clean "
         "playback\n",
         g_a.s->plex.pin_code);

  mpx_console_app_finish(g_a.s, &g_a.hal);
  mpx_console_app_finish(g_b.s, &g_b.hal);
  (void)mpx_ps4_hal_shutdown(&g_ps4);
  (void)mpx_switch_hal_shutdown(&g_switch);
  mpx_console_app_release(g_a.s);
  mpx_console_app_release(g_b.s);
  mpx_sock_net_shutdown(&g_harness_net_ctx);
  mpx_tls_mbedtls_free(&g_harness_tls);
  (void)kill(-g_proxy, SIGKILL);
  (void)waitpid(g_proxy, NULL, 0);
  close(g_timeline_401_wr);
  printf("PASS: console_app.h PS4 + Switch HTTPS/WSS Watch Together\n");
  return 0;
}
