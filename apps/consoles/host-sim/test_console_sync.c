/*
 * Two-console Watch Together test over real HTTPS + WSS.
 *
 * A PS4 HAL client and a Switch HAL client run the shared console_app.h
 * runner (Mbed TLS) against @multiplex/emulate behind an OpenSSL TLS proxy
 * in this process, with button presses only. Four independent groups, each
 * against its own emulator:
 *
 *   watch    PIN auth, discovery, Home, HLS + MPEG-TS playback, room creation
 *            and discovery over /rooms (past a decoy room for another title),
 *            pause/resume/seek/drift between the clients, a failed send, a
 *            failed connect and a lost claim on same-room reconnects, and
 *            transcode teardown.
 *   rooms    SyncPlay arbitration reset on a fresh room, readiness from the
 *            buffer, the configured SyncPlay origin for a room that advertises
 *            none, and a room replaced while it is being watched.
 *   recovery PIN recovery from a 401 during playback, and on the final stopped
 *            /:/timeline report (injected by the proxy).
 *   library  Pinning, Continue Watching, marker seeks and watch history.
 *
 * Usage: test-console-sync <emulator_port> <ca.pem> <server.pem> <server.key>
 * <group> (run through test-console-sync.sh).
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
/* As ps4/main.c has it. */
#define MPX_CONSOLE_STEADY_HEIGHT 720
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
/* Each byte written strips the advertised SyncPlay endpoint from one
 * GET or POST /rooms response. */
static int g_rooms_strip_rd = -1, g_rooms_strip_wr = -1;
/* The configured SyncPlay origin: a second proxy listener, distinct from the
 * auth origin that rooms advertise. */
static char g_syncplay_url[64];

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
  /* This looks at one request a connection, so the server is asked to close it
   * after that one. */
  static const char open[] = "Connection: keep-alive", shut[] = "Connection: close     ";
  char *asks = (char *)(uintptr_t)find_bytes(head, n, open);
  if (asks != NULL) {
    memcpy(asks, shut, sizeof(shut) - 1u);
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
  bool strip = (strncmp(head, "GET /rooms ", 11) == 0 ||
                strncmp(head, "POST /rooms ", 12) == 0) &&
               read(g_rooms_strip_rd, &armed, 1) == 1;
  /* Stripping buffers the whole Connection: close response, then renames the
   * syncplayHost key (same length, so Content-Length still holds). */
  static char buf[65536], resp[65536];
  size_t resp_len = 0u;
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
      if (strip && r > 0) {
        if ((size_t)r > sizeof(resp) - resp_len) {
          _exit(9);
        }
        memcpy(resp + resp_len, buf, (size_t)r);
        resp_len += (size_t)r;
        continue;
      }
      if (strip) {
        static const char key[] = "\"syncplayHost\"";
        for (const char *at = find_bytes(resp, resp_len, key); at != NULL;
             at = find_bytes(resp, resp_len, key)) {
          memcpy(resp + (at - resp), "\"syncplayHxst\"", sizeof(key) - 1u);
        }
        (void)ssl_write_all(ssl, resp, resp_len);
        break;
      }
      if (r <= 0 || !ssl_write_all(ssl, buf, (size_t)r)) {
        break;
      }
    }
  }
  (void)SSL_shutdown(ssl);
  _exit(0);
}

static int listen_loopback(unsigned *out_port) {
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
  *out_port = ntohs(addr.sin_port);
  return listener;
}

/* Both listeners relay to the same emulator: the first is the auth origin,
 * the second the configured SyncPlay origin. */
static void start_proxy(unsigned backend, const char *cert, const char *key,
                        unsigned out_ports[2]) {
  int listeners[2] = {listen_loopback(&out_ports[0]),
                      listen_loopback(&out_ports[1])};
  int fault[2], strip[2];
  CHECK(pipe(fault) == 0 && fcntl(fault[0], F_SETFL, O_NONBLOCK) == 0,
        "timeline 401 pipe");
  CHECK(pipe(strip) == 0 && fcntl(strip[0], F_SETFL, O_NONBLOCK) == 0,
        "rooms strip pipe");
  g_timeline_401_rd = fault[0];
  g_timeline_401_wr = fault[1];
  g_rooms_strip_rd = strip[0];
  g_rooms_strip_wr = strip[1];
  fflush(NULL);
  g_proxy = fork();
  CHECK(g_proxy >= 0, "fork proxy");
  if (g_proxy == 0) {
    close(g_timeline_401_wr);
    close(g_rooms_strip_wr);
    (void)setpgid(0, 0);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_IGN); /* auto-reap connection workers */
    alarm(600); /* If the test is gone. */
    SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
    if (ctx == NULL ||
        SSL_CTX_use_certificate_file(ctx, cert, SSL_FILETYPE_PEM) != 1 ||
        SSL_CTX_use_PrivateKey_file(ctx, key, SSL_FILETYPE_PEM) != 1) {
      _exit(8);
    }
    for (;;) {
      struct pollfd fds[2] = {{listeners[0], POLLIN, 0},
                              {listeners[1], POLLIN, 0}};
      if (poll(fds, 2, -1) < 0) {
        continue;
      }
      for (size_t i = 0u; i < 2u; ++i) {
        if ((fds[i].revents & POLLIN) == 0) {
          continue;
        }
        int fd = accept(listeners[i], NULL, NULL);
        if (fd < 0) {
          continue;
        }
        pid_t worker = fork();
        if (worker == 0) {
          close(listeners[0]);
          close(listeners[1]);
          proxy_connection(ctx, fd, backend);
        }
        close(fd);
      }
    }
  }
  (void)setpgid(g_proxy, g_proxy);
  close(listeners[0]);
  close(listeners[1]);
  close(g_timeline_401_rd);
  close(g_rooms_strip_rd);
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
  MpxStatus (*submit)(void *ctx, const MpxDrawList *list);
  uint64_t frames;
} Client;

static MpxPs4Context g_ps4;
static MpxSwitchContext g_switch;
static MpxConsoleAppState g_state_b;
static Client g_a, g_b;

/* SyncPlay link faults for A, injected beneath console_app.h through its
 * plex WebSocket HAL. Each counter arms that many faults. */
static MpxNetHal g_a_net;
static int g_fail_pause_sends; /* pause claim send fails (link drops) */
static int g_drop_pause_sends; /* pause claim is lost, then the link drops */
static int g_fail_connects;    /* WebSocket connect fails */
static bool g_break_link;
static bool g_svg_artwork; /* the server sends pictures as SVG */
static char g_a_ws_origin[64];   /* origin of A's last WebSocket connect */
static char g_a_last_claim[512]; /* last outbound State claim from A */
static char g_a_last_ready[128]; /* last outbound Set.ready from A */
static unsigned g_a_ready_true_sends;
static unsigned g_a_ready_false_sends;

static bool is_state_claim(const uint8_t *payload, size_t len) {
  static const char prefix[] = "{\"State\":{\"commandId\":";
  return len >= sizeof(prefix) - 1u &&
         memcmp(payload, prefix, sizeof(prefix) - 1u) == 0;
}

static bool is_pause_claim(const uint8_t *payload, size_t len) {
  return is_state_claim(payload, len) &&
         find_bytes((const char *)payload, len, "\"paused\":true") != NULL;
}

static MpxStatus a_ws_send(void *ctx, uint32_t handle, const uint8_t *payload,
                           size_t len) {
  if (is_state_claim(payload, len)) {
    size_t n =
        len < sizeof(g_a_last_claim) - 1u ? len : sizeof(g_a_last_claim) - 1u;
    memcpy(g_a_last_claim, payload, n);
    g_a_last_claim[n] = '\0';
  }
  if (find_bytes((const char *)payload, len, "\"Set\"") != NULL &&
      find_bytes((const char *)payload, len, "\"ready\"") != NULL) {
    size_t n =
        len < sizeof(g_a_last_ready) - 1u ? len : sizeof(g_a_last_ready) - 1u;
    memcpy(g_a_last_ready, payload, n);
    g_a_last_ready[n] = '\0';
    if (find_bytes((const char *)payload, len, "\"isReady\":true") != NULL) {
      g_a_ready_true_sends++;
    } else if (find_bytes((const char *)payload, len, "\"isReady\":false") !=
               NULL) {
      g_a_ready_false_sends++;
    }
  }
  if (is_pause_claim(payload, len) && g_fail_pause_sends > 0) {
    g_fail_pause_sends--;
    return MPX_ERR_IO;
  }
  if (is_pause_claim(payload, len) && g_drop_pause_sends > 0) {
    g_drop_pause_sends--;
    g_break_link = true;
    return MPX_OK;
  }
  return g_a_net.ws_send(ctx, handle, payload, len);
}

static MpxStatus a_ws_connect(void *ctx, const char *url,
                              uint32_t *out_handle) {
  if (g_fail_connects > 0) {
    g_fail_connects--;
    return MPX_ERR_IO;
  }
  MpxStatus st = g_a_net.ws_connect(ctx, url, out_handle);
  if (st == MPX_OK) {
    /* Keep only scheme://host:port; the query carries the token. */
    const char *path = strstr(url, "://");
    size_t n =
        path != NULL ? (size_t)(path - url) + 3u + strcspn(path + 3, "/") : 0u;
    snprintf(g_a_ws_origin, sizeof(g_a_ws_origin), "%.*s", (int)n, url);
  }
  return st;
}

static MpxStatus a_ws_poll(void *ctx, uint32_t handle, uint8_t *out_buf,
                           size_t out_cap, size_t *out_len) {
  if (g_break_link) {
    g_break_link = false;
    return MPX_ERR_IO;
  }
  return g_a_net.ws_poll(ctx, handle, out_buf, out_cap, out_len);
}

/* The server answers with an SVG, which no console can decode. */
static MpxStatus a_http_request(void *ctx, const char *method, const char *url,
                                const char *headers, const uint8_t *body,
                                size_t body_len, uint8_t *resp, size_t cap,
                                MpxHttpResponse *out) {
  static const char transcode[] = "/photo/:/transcode";
  const char *at = g_svg_artwork ? strstr(url, transcode) : NULL;
  char svg[2048];
  if (at != NULL) {
    int n = snprintf(svg, sizeof(svg), "%.*s/fixtures/photo.svg%s",
                     (int)(at - url), url, at + strlen(transcode));
    CHECK(n > 0 && (size_t)n < sizeof(svg), "the SVG address fits");
    url = svg;
  }
  return g_a_net.http_request(ctx, method, url, headers, body, body_len, resp,
                              cap, out);
}

static void install_link_faults(Client *c) {
  g_a_net = c->s->plex.net;
  c->s->plex.net.http_request = a_http_request;
  c->s->plex.net.ws_send = a_ws_send;
  c->s->plex.net.ws_connect = a_ws_connect;
  c->s->plex.net.ws_poll = a_ws_poll;
}

/* "https://127.0.0.1:N" -> "wss://127.0.0.1:N" */
static bool ws_origin_is(const char *https_origin) {
  return strncmp(https_origin, "https://", 8) == 0 &&
         strncmp(g_a_ws_origin, "wss://", 6) == 0 &&
         strcmp(g_a_ws_origin + 6, https_origin + 8) == 0;
}

/* Rasterizing 1080p under ASan costs over 100 ms, which would leave the rooms
 * running at 7 fps. Present one frame in ten, and every one with input. */
static MpxStatus skip_drawlist(void *ctx, const MpxDrawList *list) {
  (void)ctx;
  (void)list;
  return MPX_OK;
}

static void frame(Client *c, uint32_t buttons, uint64_t now_us) {
  enum { PRESENT_EVERY = 10 };
  MpxInputState input = {0};
  input.buttons_pressed = buttons;
  if (c->submit == NULL)
    c->submit = c->hal.gfx.submit_drawlist;
  bool present = buttons != 0u || c->frames++ % PRESENT_EVERY == 0u;
  c->hal.gfx.submit_drawlist = present ? c->submit : skip_drawlist;
  mpx_console_app_frame(c->s, &c->hal, &c->cfg, input, now_us);
}

static bool g_two; /* Whether B takes part. */

/* How long the last pump took. On a busy computer that can be over a second. */
static uint64_t g_pump_ms;

static void pump(uint32_t a_buttons, uint32_t b_buttons) {
  /* Compare both playheads at the same instant. Rasterizing A's full HD
   * frame under ASan otherwise advances only B's sample time. */
  uint64_t now_us = mpx_console_now_us();
  frame(&g_a, a_buttons, now_us);
  if (g_two)
    frame(&g_b, b_buttons, now_us);
  struct timespec nap = {0, 4000000L};
  (void)nanosleep(&nap, NULL);
  g_pump_ms = (mpx_console_now_us() - now_us) / 1000u;
}

static void press(Client *c, uint32_t buttons) {
  pump(c == &g_a ? buttons : 0u, c == &g_b ? buttons : 0u);
}

/* Until done, or for that much time as the consoles count it: a longer step is
 * one of MPX_CONSOLE_MAX_STEP_MS to them. */
static bool pump_until_ms(uint64_t timeout_ms, bool (*done)(void)) {
  for (uint64_t spent = 0u; !done();) {
    if (spent > timeout_ms) {
      return false;
    }
    pump(0u, 0u);
    spent += g_pump_ms < MPX_CONSOLE_MAX_STEP_MS ? g_pump_ms
                                                 : MPX_CONSOLE_MAX_STEP_MS;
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

/* For the server to say something, or for a console to do what it was told. */
enum { ANSWER_MS = 10000, NUDGE_MS = 3000 }; /* The room speaks every second. */

static bool a_plays(void) {
  return g_a.s->app.screen == MPX_SCREEN_PLAYER &&
         g_a.player->state == MPX_PLAYER_PLAYING;
}

static bool a_skipped(void) {
  return !g_a.s->app.scrubbing && !g_a.s->late_seek;
}

static bool both_online(void) {
  return g_a.s->link == MPX_CONSOLE_LINK_ONLINE &&
         (!g_two || g_b.s->link == MPX_CONSOLE_LINK_ONLINE);
}

/* In the lobby, linked, with the title buffered behind it. */
static bool in_lobby(const Client *c) {
  return c->s->app.screen == MPX_SCREEN_ROOM && c->s->app.room_linked &&
         c->s->plex.ws_connected && c->s->app.request.kind == MPX_REQUEST_NONE;
}
static bool a_joined_paused(void) {
  return in_lobby(&g_a) && g_a.s->app.sync.paused &&
         g_a.player->state == MPX_PLAYER_PAUSED && g_a.s->ws_last_ready_sent;
}

static bool a_playing_claimed(void) {
  return g_a.player->state == MPX_PLAYER_PLAYING && g_a.s->ws_states_sent == 1u;
}

static bool b_synced_playing(void) {
  return g_b.s->plex.ws_connected && g_b.player->state == MPX_PLAYER_PLAYING &&
         gap(pos(&g_a), pos(&g_b)) < 300u;
}

/* Until the two are together. Drift under the hard seek threshold is closed by
 * rate alone, 3% at most and less as it shrinks: 400 ms takes about 13 s to fall to
 * 150 ms. Any step the consoles cannot make up for sets them that far apart again,
 * and the time starts over, for as long as the film has room for. */
static bool converge(bool (*done)(void)) {
  enum { CALM_MS = 20000, MOST_MS = 40000 };
  const uint64_t began = mpx_console_now_us();
  for (uint64_t calm = 0u; !done();) {
    if (calm > CALM_MS ||
        mpx_console_now_us() - began > UINT64_C(1000) * MOST_MS) {
      return false;
    }
    pump(0u, 0u);
    calm = g_pump_ms > MPX_CONSOLE_MAX_STEP_MS ? 0u : calm + g_pump_ms;
  }
  return true;
}

static bool b_tracks_a(void) { return gap(pos(&g_a), pos(&g_b)) < 150u; }

static bool b_paused(void) { return g_b.player->state == MPX_PLAYER_PAUSED; }
static bool b_paused_with_a(void) {
  return b_paused() && g_b.s->app.player_paused &&
         gap(pos(&g_a), pos(&g_b)) <= 2u;
}

static uint64_t g_b_seek_floor;
static uint64_t g_b_hard_seeks;
static bool b_seeked_forward(void) {
  return g_b.player->state == MPX_PLAYER_PLAYING &&
         g_b.s->sync_hard_seeks > g_b_hard_seeks && pos(&g_b) >= g_b_seek_floor;
}
static bool b_seeked_back(void) {
  return g_b.player->state == MPX_PLAYER_PLAYING &&
         g_b.s->sync_hard_seeks > g_b_hard_seeks && pos(&g_b) < g_b_seek_floor;
}

static uint64_t g_b_nudges;
/* What B's player was last told, and for how much drift. Several words from the
 * room can come in one slow step, so it is kept as it happens. */
static MpxMediaHal g_b_media;
static int32_t g_b_nudge_rate = 1000, g_b_nudge_drift, g_b_seek_drift;
static MpxStatus b_seek(void *ctx, uint64_t target_ms) {
  g_b_seek_drift = g_b.s->app.last_drift_ms;
  return g_b_media.seek_ms(ctx, target_ms);
}
static MpxStatus b_set_rate(void *ctx, int32_t rate_milli) {
  if (rate_milli != 1000) {
    g_b_nudge_rate = rate_milli;
    g_b_nudge_drift = g_b.s->app.last_drift_ms;
  }
  return g_b_media.set_rate_milli(ctx, rate_milli);
}
static bool b_nudged(void) { return g_b.s->sync_soft_nudges > g_b_nudges; }

static bool b_corrected(void) {
  return b_nudged() || g_b.s->sync_hard_seeks > g_b_hard_seeks;
}

static bool a_seat_ready(void) {
  return g_a.s->app.seats[g_a.s->app.local_seat_index].ready;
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

/* A reconnected to g_room and delivered its pending pause claim g_claim
 * (g_sent_goal claim frames in total), and B adopted it. */
static char g_room[MPX_APP_ROOM_CODE_MAX];
static uint64_t g_claim, g_sent_goal;
static bool a_reconnected_confirmed(void) {
  return g_a.s->plex.ws_connected &&
         strcmp(g_a.s->app.room_code, g_room) == 0 &&
         g_a.s->app.sync.authority == MPX_AUTH_CONFIRMED &&
         g_a.s->app.sync.command_id == g_claim && !g_a.s->app.sync.paused &&
         !b_paused() && g_a.s->ws_states_sent == g_sent_goal;
}

static bool a_connect_failed(void) {
  return g_fail_connects == 0 && !g_a.s->plex.ws_connected &&
         g_a.s->app.room_code[0] == '\0';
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
  CHECK(mpx_app_quality(&c->s->app).h == 720u,
        "%s starts with what it can play steadily", c->cfg.platform_name);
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

static bool quiet(const Client *c) {
  const MpxConsoleAppState *s = c->s;
  return s->link != MPX_CONSOLE_LINK_ONLINE ||
         (!mpx_loader_wants(&s->loader, &s->app) && s->app.want_count == 0u &&
          s->app.home_load == MPX_LOAD_READY);
}

/* Until nothing on screen is still loading. */
static void settle(void) {
  uint64_t spent = 0u;
  for (int calm = 0; calm < 4;) {
    CHECK(spent < 15000u, "pages finish loading (a=%d b=%d)",
          (int)g_a.s->loader.stage, (int)g_b.s->loader.stage);
    pump(0u, 0u);
    spent += g_pump_ms < MPX_CONSOLE_MAX_STEP_MS ? g_pump_ms
                                                 : MPX_CONSOLE_MAX_STEP_MS;
    calm = quiet(&g_a) && (!g_two || quiet(&g_b)) ? calm + 1 : 0;
  }
}

static void check_online(const Client *c) {
  const MpxPlexClient *p = &c->s->plex;
  CHECK(strncmp(p->server_base_url, "https://127.0.0.1:", 18) == 0 &&
            p->machine_id[0] != '\0',
        "%s discovered %s machine=%s", c->name, p->server_base_url,
        p->machine_id);
  CHECK(c->s->app.library_count >= 2u && c->s->app.home_count > 0u &&
            c->s->app.screen == MPX_SCREEN_HOME,
        "%s HTTPS Home loaded", c->name);
  printf("PASS: %s HTTPS PIN + /api/v2/resources + /identity + Home "
         "(server=%s libraries=%zu shelves=%zu)\n",
         c->name, p->server_base_url, c->s->app.library_count,
         c->s->app.home_count);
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

static void leave_player(Client *c) {
  for (int i = 0; i < 4 && c->s->app.screen == MPX_SCREEN_PLAYER; ++i) {
    press(c, MPX_BTN_BACK);
  }
  CHECK(c->s->app.screen != MPX_SCREEN_PLAYER, "%s left the player", c->name);
}

static void go_home(Client *c) {
  leave_player(c);
  for (int i = 0; i < 8 && c->s->app.screen != MPX_SCREEN_HOME; ++i) {
    press(c, MPX_BTN_BACK);
  }
  CHECK(c->s->app.screen == MPX_SCREEN_HOME, "%s back on Home (screen=%d)",
        c->name, (int)c->s->app.screen);
  settle();
}

/* Moves Home's focus to a title, on the shelf called heading or on any that
 * has it. */
static bool find_on_home(const MpxApp *app, const char *heading, const char *key,
                         size_t *row, uint32_t *col) {
  for (*row = 0u; *row < app->home_count; ++*row) {
    const MpxShelf *shelf = &app->home[*row];
    if (shelf->list.source != MPX_SOURCE_SERVER ||
        (heading != NULL && strcmp(shelf->list.heading, heading) != 0)) {
      continue;
    }
    for (*col = 0u; *col < shelf->list.total; ++*col) {
      const MpxCatalogItem *item = mpx_list_at(&shelf->list, shelf->items, *col);
      if (item != NULL && strcmp(item->rating_key, key) == 0) {
        return true;
      }
    }
  }
  return false;
}

/* One step at a time: a shelf that comes late goes in over the focused one. */
static void focus_title(Client *c, const char *heading, const char *key) {
  const MpxApp *app = &c->s->app;
  go_home(c);
  for (int steps = 0; steps < 100; ++steps) {
    size_t row;
    uint32_t col;
    CHECK(find_on_home(app, heading, key, &row, &col), "%s finds %s on Home",
          c->name, key);
    const uint32_t at = app->home[row].list.focus;
    if (app->home_row != row) {
      press(c, app->home_row < row ? MPX_BTN_DOWN : MPX_BTN_UP);
    } else if (at != col) {
      press(c, at < col ? MPX_BTN_RIGHT : MPX_BTN_LEFT);
    } else {
      settle();
      return;
    }
  }
  CHECK(false, "%s gets to %s on Home", c->name, key);
}

/* Home -> the title's page. */
static void open_title(Client *c, const char *key) {
  focus_title(c, NULL, key);
  press(c, MPX_BTN_ACCEPT);
  settle();
  CHECK(c->s->app.screen == MPX_SCREEN_DETAIL &&
            strcmp(c->s->app.item.rating_key, key) == 0,
        "%s opened %s (screen=%d)", c->name, key, (int)c->s->app.screen);
}

/* The title's page -> Watch Together. */
static void open_lobby(Client *c) {
  CHECK(c->s->app.screen == MPX_SCREEN_DETAIL && c->s->app.row == 0u,
        "%s on a title's actions", c->name);
  while (c->s->app.col != 1u) {
    press(c, c->s->app.col < 1u ? MPX_BTN_RIGHT : MPX_BTN_LEFT);
  }
  press(c, MPX_BTN_ACCEPT);
  CHECK(c->s->app.screen == MPX_SCREEN_ROOM && c->s->app.in_room,
        "%s in the lobby at once (screen=%d)", c->name,
        (int)c->s->app.screen);
}

static void leave_room(Client *c) {
  leave_player(c);
  CHECK(c->s->app.screen == MPX_SCREEN_ROOM && c->s->app.in_room,
        "%s back in the lobby", c->name);
  press(c, MPX_BTN_BACK);
  CHECK(c->s->app.screen == MPX_SCREEN_DETAIL && !c->s->app.in_room,
        "%s left the room (screen=%d)", c->name, (int)c->s->app.screen);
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

/* A title's page -> Play, outside any room. */
static void play_solo(Client *c, const char *key) {
  open_title(c, key);
  press(c, MPX_BTN_PLAY_PAUSE);
  CHECK(c->s->app.screen == MPX_SCREEN_PLAYER && !c->s->app.player_in_room &&
            strcmp(c->s->playing_key, key) == 0,
        "%s playing %s outside a room (screen=%d key=%s)", c->name, key,
        (int)c->s->app.screen, c->s->playing_key);
  check_hls_open(c);
}

/* The loader found or created the room over /rooms and sent the Hello. */
static void check_room_joined(const Client *c) {
  CHECK(c->s->plex.ws_connected &&
            strncmp(c->s->app.room_code, "room-", 5) == 0 &&
            strcmp(c->s->app.room_code, c->cfg.local_device_id) != 0,
        "%s joined a real room over WSS (ws=%d room=%s)", c->name,
        (int)c->s->plex.ws_connected, c->s->app.room_code);
}

static void check_fullscreen(const Client *c) {
  const MpxDrawList *list = &c->s->drawlist;
  const MpxDrawCmd *video = &list->cmds[0];
  CHECK(c->s->app.screen == MPX_SCREEN_PLAYER && c->s->app.player_in_room &&
            list->cmd_count > 0 && video->type == MPX_DRAW_VIDEO_PLANE &&
            video->flags == MPX_DRAW_FLAG_FULL_BLEED &&
            video->rect.w == list->layout.viewport.w &&
            video->rect.h == list->layout.viewport.h,
        "%s watches the room fullscreen", c->name);
}

static void delete_room(const char *room) {
  char path[64];
  snprintf(path, sizeof(path), "/rooms/%s", room);
  (void)harness_request("DELETE", path, g_a.s->plex.account_token, NULL);
}

static void create_room(const char *title, const char *key, char *out,
                        size_t cap) {
  char body[512], source[256];
  source_uri_for(&g_a, key, source, sizeof(source));
  snprintf(body, sizeof(body), "{\"title\":\"%s\",\"sourceUri\":\"%s\"}",
           title, source);
  const char *resp =
      harness_request("POST", "/rooms", g_a.s->plex.account_token, body);
  const char *id = strstr(resp, "\"id\":\"");
  CHECK(id != NULL, "room created: %s", resp);
  id += strlen("\"id\":\"");
  snprintf(out, cap, "%.*s", (int)strcspn(id, "\""), id);
}

static void sign_in_all(void) {
  start_client(&g_a);
  if (g_two)
    start_client(&g_b);
  CHECK(strcmp(g_a.s->syncplay_url, g_syncplay_url) == 0 &&
            strcmp(g_a.s->plex.syncplay_base_url, g_syncplay_url) == 0,
        "A configured SyncPlay origin %s (got %s)", g_syncplay_url,
        g_a.s->plex.syncplay_base_url);
  install_link_faults(&g_a);
  approve_pin(&g_a);
  if (g_two)
    approve_pin(&g_b);
  CHECK(pump_until_ms(15000u, both_online), "consoles online (a=%d)",
        (int)g_a.s->link);
  settle();
  check_online(&g_a);
}

/* ---- Two consoles watching ------------------------------------------------ */

static void test_watch(void) {
  check_online(&g_b);
  CHECK(both_online() && g_a.s->artwork.loaded && g_b.s->artwork.loaded &&
            !g_a.s->artwork.failed && !g_b.s->artwork.failed,
        "Artwork loads on both consoles (a=%u/%u b=%u/%u failed)",
        g_a.s->artwork.failed, g_a.s->artwork.loaded, g_b.s->artwork.failed,
        g_b.s->artwork.loaded);
  /* Pictures that cannot be decoded are asked for once, and cost neither the
   * catalog nor the link. */
  const unsigned loaded = g_a.s->artwork.loaded;
  g_svg_artwork = true;
  memset(g_a.s->app.art, 0, sizeof(g_a.s->app.art));
  settle();
  const unsigned failed = g_a.s->artwork.failed;
  settle();
  CHECK(failed > 0u && g_a.s->artwork.failed == failed &&
            g_a.s->artwork.loaded == loaded,
        "SVG artwork keeps the fallback (failed %u then %u)", failed,
        g_a.s->artwork.failed);
  check_online(&g_a);
  g_svg_artwork = false;
  memset(g_a.s->app.art, 0, sizeof(g_a.s->app.art));
  settle();
  CHECK(g_a.s->artwork.loaded > loaded, "Artwork loads again");

  /* A decoy room for movie 101 is listed first. A plays movie 102 alone, then
   * opens Watch Together from its page: no listed room is for 102, so the
   * loader POSTs /rooms for 102 and joins over WSS. */
  char decoy[MPX_APP_ROOM_CODE_MAX];
  create_room("First Light", "101", decoy, sizeof(decoy));
  play_solo(&g_a, "102");
  leave_player(&g_a);
  open_lobby(&g_a);
  /* A adopts the paused room and announces Set.ready from its buffer. */
  CHECK(pump_until_ms(8000u, a_joined_paused),
        "A waits in the lobby with the title buffered (ws=%d state=%d)",
        (int)g_a.s->plex.ws_connected, (int)g_a.player->state);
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
  CHECK(g_a_ready_true_sends == 1u &&
            strstr(g_a_last_ready, "\"isReady\":true") != NULL,
        "A sent Set.ready=true once by itself (true_sends=%u frame=%s)",
        g_a_ready_true_sends, g_a_last_ready);
  CHECK(g_a.s->app.room_host && g_a.s->app.col == 0u,
        "A hosts, with focus on Start");
  press(&g_a, MPX_BTN_ACCEPT);
  CHECK(pump_until_ms(3000u, a_playing_claimed), "A's Start sent one claim");
  check_fullscreen(&g_a);

  /* B accepts A's invitation, then opens Watch Together on the same title; its
   * GET /rooms finds A's room, and a playing room takes B to the player. */
  char join[128];
  snprintf(join, sizeof(join), "/rooms/%s/join", decoy);
  (void)harness_request("POST", join, g_b.s->plex.account_token, "{}");
  snprintf(join, sizeof(join), "/rooms/%s/join", room);
  (void)harness_request("POST", join, g_b.s->plex.account_token, "{}");
  open_title(&g_b, "102");
  open_lobby(&g_b);
  CHECK(converge(b_synced_playing),
        "B synchronized (a=%" PRIu64 " b=%" PRIu64 " state=%d)", pos(&g_a),
        pos(&g_b), (int)g_b.player->state);
  check_hls_open(&g_b);
  check_room_joined(&g_b);
  check_fullscreen(&g_b);
  CHECK(strcmp(g_b.s->playing_key, "102") == 0 &&
            strcmp(g_b.s->app.room_code, room) == 0,
        "B discovered A's movie 102 room (a=%s b=%s key=%s)", room,
        g_b.s->app.room_code, g_b.s->playing_key);
  printf("PASS: B discovered movie 102 room %s via GET /rooms sourceUri "
         "(skipped decoy %s) and joined over WSS\n",
         room, decoy);
  CHECK(g_b.s->ws_ready_announced && g_b.s->ws_last_ready_sent,
        "B automatically announced Set.ready=true (announced=%d last=%d)",
        (int)g_b.s->ws_ready_announced, (int)g_b.s->ws_last_ready_sent);
  pump_for_ms(1500u);
  CHECK(g_b.s->ws_states_sent == 0u, "B never claimed (sent=%" PRIu64 ")",
        g_b.s->ws_states_sent);
  CHECK(active_transcodes() == 2u, "two active transcodes");
  printf("PASS: 2-client WSS room %s (a=%" PRIu64 " b=%" PRIu64 " ms)\n", room,
         pos(&g_a), pos(&g_b));

  /* A pauses -> B pauses its player without echoing. */
  press(&g_a, MPX_BTN_PLAY_PAUSE);
  CHECK(pump_until_ms(ANSWER_MS, b_paused), "B paused (state=%d)",
        (int)g_b.player->state);
  pump_for_ms(1500u); /* include at least one server State tick */
  CHECK(pump_until_ms(ANSWER_MS, b_paused_with_a),
        "B holds A's pause position (a=%" PRIu64 " b=%" PRIu64 ")", pos(&g_a),
        pos(&g_b));
  CHECK(g_b.s->ws_states_sent == 0u && g_a.s->ws_states_sent == 2u,
        "no echo (a_sent=%" PRIu64 " b_sent=%" PRIu64 ")",
        g_a.s->ws_states_sent, g_b.s->ws_states_sent);
  printf("PASS: pause propagated without echo (pos=%" PRIu64 " ms)\n",
         pos(&g_b));

  /* A resumes and skips 30 seconds -> B HARD_SEEKs its player. */
  uint64_t b_before = pos(&g_b);
  g_b_seek_floor = b_before + 29000u;
  g_b_hard_seeks = g_b.s->sync_hard_seeks;
  press(&g_a, MPX_BTN_PLAY_PAUSE);
  press(&g_a, MPX_BTN_R1);
  CHECK(pump_until_ms(ANSWER_MS, b_seeked_forward),
        "B hard seek (before=%" PRIu64 " now=%" PRIu64 " seeks=%" PRIu64 ")",
        b_before, pos(&g_b), g_b.s->sync_hard_seeks);
  pump_for_ms(1500u);
  CHECK(converge(b_tracks_a) &&
            g_b.s->ws_states_sent == 0u,
        "B tracks A after the seek (a=%" PRIu64 " b=%" PRIu64 ")", pos(&g_a),
        pos(&g_b));
  printf("PASS: resume + HARD_SEEK %" PRIu64 " -> %" PRIu64 " ms\n", b_before,
         pos(&g_b));

  /* Two skips back are one claim, and B follows it. */
  b_before = pos(&g_b);
  g_b_seek_floor = b_before - 15000u;
  g_b_hard_seeks = g_b.s->sync_hard_seeks;
  uint64_t a_sent_seek = g_a.s->ws_states_sent;
  /* At the same moment, or a slow frame between them would make them two. */
  const uint64_t now_us = mpx_console_now_us();
  frame(&g_a, MPX_BTN_L1, now_us);
  frame(&g_a, MPX_BTN_L1, now_us);
  CHECK(pump_until_ms(ANSWER_MS, b_seeked_back),
        "B followed A back (before=%" PRIu64 " now=%" PRIu64
        " seeks=%" PRIu64 ")",
        b_before, pos(&g_b), g_b.s->sync_hard_seeks);
  CHECK(g_a.s->app.screen == MPX_SCREEN_PLAYER &&
            g_a.s->ws_states_sent == a_sent_seek + 1u &&
            g_a.s->ws_sent_command == g_a.s->app.sync.command_id &&
            strstr(g_a_last_claim, "\"doSeek\":true") != NULL &&
            strstr(g_a_last_claim, "\"clientLatencyCalculation\":") != NULL &&
            strstr(g_a_last_claim, "\"clientLatencyCalculation\":0.000") ==
                NULL,
        "A's skips sent one claim with doSeek=true and clock "
        "(sent=%" PRIu64 " before=%" PRIu64 " claim=%s)",
        g_a.s->ws_states_sent, a_sent_seek, g_a_last_claim);
  pump_for_ms(1500u);
  CHECK(converge(b_tracks_a) &&
            g_b.s->ws_states_sent == 0u,
        "B tracks A after the skip back (a=%" PRIu64 " b=%" PRIu64 ")",
        pos(&g_a), pos(&g_b));
  printf("PASS: controller skips -> B HARD_SEEK %" PRIu64 " -> %" PRIu64
         " ms\n",
         b_before, pos(&g_b));

  /* 180 ms of drift on B -> SOFT_NUDGE on its player. */
  g_b_nudges = g_b.s->sync_soft_nudges;
  g_b_nudge_rate = 1000;
  for (int tries = 5;; --tries) {
    g_b_hard_seeks = g_b.s->sync_hard_seeks;
    g_b.player->position_ms -= 180u;
    const bool corrected = pump_until_ms(NUDGE_MS, b_corrected);
    CHECK(tries > 0, "B soft nudge (nudges=%" PRIu64 " seeks=%" PRIu64 ")",
          g_b.s->sync_soft_nudges, g_b.s->sync_hard_seeks);
    /* It was ahead by as much, so nothing is left to correct. */
    if (!corrected)
      continue;
    if (b_nudged())
      break;
    /* A slow step came on top, and it seeks for that much. */
    CHECK(abs((int)g_b_seek_drift) > 400, "B seeks for %d ms of drift only",
          (int)g_b_seek_drift);
  }
  /* Faster when it is behind the room, slower when it is ahead. */
  CHECK(g_b_nudge_rate != 1000 &&
            (g_b_nudge_rate > 1000) == (g_b_nudge_drift > 0),
        "nudged rate=%d for drift=%d", (int)g_b_nudge_rate,
        (int)g_b_nudge_drift);
  printf("PASS: SOFT_NUDGE rate_milli=%d\n", (int)g_b_nudge_rate);

  /* A's pause claim fails to send (the link drops) and the next connect fails
   * too, so A finds the same room again over /rooms. The disconnect rolls the
   * unacknowledged claim back, so it is never replayed over newer state. */
  snprintf(g_room, sizeof(g_room), "%s", room);
  uint64_t a_frames = g_a.s->ws_states_sent;
  g_claim = g_a.s->app.sync.command_id;
  g_fail_pause_sends = 1;
  g_fail_connects = 1;
  uint64_t before_failed_pause = pos(&g_a);
  press(&g_a, MPX_BTN_PLAY_PAUSE);
  CHECK(pos(&g_a) >= before_failed_pause,
        "failed pause preserved playback elapsed before the input");
  CHECK(g_fail_pause_sends == 0 && !g_a.s->plex.ws_connected &&
            g_a.s->ws_states_sent == a_frames &&
            g_a.s->app.sync.command_id == g_claim &&
            g_a.s->app.sync.authority == MPX_AUTH_CONFIRMED &&
            !g_a.s->app.sync.paused && !g_a.s->app.player_paused,
        "A rolled back unacked pause claim on send disconnect (cmd=%" PRIu64
        " ws=%d)",
        g_a.s->app.sync.command_id, (int)g_a.s->plex.ws_connected);
  CHECK(pump_until_ms(7000u, a_connect_failed),
        "A's reconnect failed (armed=%d ws=%d room=%s)", g_fail_connects,
        (int)g_a.s->plex.ws_connected, g_a.s->app.room_code);
  CHECK(g_a.s->app.sync.command_id == g_claim && !g_a.s->app.sync.paused &&
            g_a.s->app.sync.authority == MPX_AUTH_CONFIRMED &&
            strcmp(g_a.s->room_sync_code, room) == 0 && !b_paused(),
        "A stayed rolled back across failed connect (cmd=%" PRIu64
        " sync_room=%s)",
        g_a.s->app.sync.command_id, g_a.s->room_sync_code);
  g_sent_goal = a_frames;
  CHECK(pump_until_ms(12000u, a_reconnected_confirmed),
        "A reconnected without replaying rolled-back claim (room=%s ws=%d "
        "cmd=%" PRIu64 " sent=%" PRIu64 " b_paused=%d)",
        g_a.s->app.room_code, (int)g_a.s->plex.ws_connected,
        g_a.s->app.sync.command_id, g_a.s->ws_states_sent, (int)b_paused());
  CHECK(g_a.s->app.screen == MPX_SCREEN_PLAYER, "A kept watching meanwhile");
  printf("PASS: failed send + failed connect -> same room %s, unacked claim "
         "rolled back cleanly\n",
         room);

  /* A's pause claim is lost and the link drops before any ack. */
  a_frames = g_a.s->ws_states_sent;
  g_claim = g_a.s->app.sync.command_id;
  g_drop_pause_sends = 1;
  press(&g_a, MPX_BTN_PLAY_PAUSE);
  CHECK(g_drop_pause_sends == 0 && !g_a.s->plex.ws_connected &&
            g_a.s->app.room_code[0] == '\0' &&
            strcmp(g_a.s->room_sync_code, room) == 0 &&
            g_a.s->ws_states_sent == a_frames + 1u &&
            g_a.s->app.sync.command_id == g_claim &&
            g_a.s->app.sync.authority == MPX_AUTH_CONFIRMED && !b_paused() &&
            strstr(g_a_last_claim, "\"doSeek\":false") != NULL &&
            strstr(g_a_last_claim, "\"clientLatencyCalculation\":") != NULL &&
            strstr(g_a_last_claim, "\"clientLatencyCalculation\":0.000") ==
                NULL,
        "A rolled back lost unacked pause claim on disconnect (ws=%d "
        "cmd=%" PRIu64 " sent=%" PRIu64 " claim=%s)",
        (int)g_a.s->plex.ws_connected, g_a.s->app.sync.command_id,
        g_a.s->ws_states_sent, g_a_last_claim);
  g_sent_goal = a_frames + 1u;
  CHECK(pump_until_ms(8000u, a_reconnected_confirmed),
        "A reconnected after unacked rollback without replay (ws=%d cmd=%" PRIu64
        " sent=%" PRIu64 " b_paused=%d)",
        (int)g_a.s->plex.ws_connected, g_a.s->app.sync.command_id,
        g_a.s->ws_states_sent, (int)b_paused());
  pump_for_ms(1500u); /* include at least one server State tick */
  CHECK(converge(b_synced_playing) && a_reconnected_confirmed(),
        "A stayed synced with confirmed room state (cmd=%" PRIu64
        " authority=%d a=%" PRIu64 " b=%" PRIu64 " gap=%" PRIu64 " ms)",
        g_a.s->app.sync.command_id, (int)g_a.s->app.sync.authority, pos(&g_a),
        pos(&g_b), gap(pos(&g_a), pos(&g_b)));
  printf("PASS: unacknowledged pause claim rolled back on disconnect without "
         "stale replay\n");

  /* A steps back to the lobby: the room and B play on, and A is not pulled in
   * again. Then A leaves over HTTPS. A's timeline and transcode stop are
   * dropped (503), so the stop stays pending and the retry must release it. */
  leave_player(&g_a);
  pump_for_ms(1500u);
  CHECK(g_a.s->app.screen == MPX_SCREEN_ROOM && g_a.s->app.in_room &&
            !b_paused() && !g_a.s->app.sync.paused,
        "A's lobby leaves the room playing (screen=%d b_paused=%d)",
        (int)g_a.s->app.screen, (int)b_paused());
  (void)harness_request("POST", "/emulate/fault", NULL, "{\"dropNext\":2}");
  frame(&g_a, MPX_BTN_BACK, mpx_console_now_us());
  CHECK(g_a.s->playing_key[0] == '\0' && mpx_console_stop_pending(g_a.player) &&
            active_transcodes() == 2u,
        "A's dropped transcode stop is pending");
  CHECK(pump_until_ms(8000u, a_stop_retried),
        "A retried the transcode stop (pending=%d)",
        mpx_console_stop_pending(g_a.player));
  CHECK(active_transcodes() == 1u, "A's transcode released by the retry");
  printf("PASS: dropped transcode stop retried\n");
  leave_room(&g_b);
  pump_for_ms(200u);
  CHECK(g_a.s->playing_key[0] == '\0' && g_b.s->playing_key[0] == '\0' &&
            !mpx_console_stop_pending(g_a.player) &&
            !mpx_console_stop_pending(g_b.player) &&
            !g_a.s->plex.ws_connected && !g_b.s->plex.ws_connected,
        "media closed and rooms left");
  CHECK(
      g_a.s->app.last_drift_ms == 0 && g_b.s->app.last_drift_ms == 0 &&
          g_a.s->app.room_code[0] == '\0' && g_b.s->app.room_code[0] == '\0' &&
          g_a.s->room_sync_code[0] == '\0' && g_b.s->room_sync_code[0] == '\0',
      "room drift and code cleared on leave (a=%" PRId64 " b=%" PRId64 ")",
      (int64_t)g_a.s->app.last_drift_ms, (int64_t)g_b.s->app.last_drift_ms);
  CHECK(active_transcodes() == 0u && both_online(),
        "nothing left running and both consoles still online");
  printf("PASS: transcode teardown activeTranscodes=0\n");
}

/* ---- On to the next episode ----------------------------------------------- */

static const char *g_episode;

static bool watches(const Client *c, const char *key) {
  return c->s->app.screen == MPX_SCREEN_PLAYER && c->s->app.in_room &&
         strcmp(c->s->playing_key, key) == 0 &&
         c->player->state == MPX_PLAYER_PLAYING && !c->s->app.sync.paused;
}
static bool both_watch(void) {
  return watches(&g_a, g_episode) && watches(&g_b, g_episode);
}
static bool a_watches(void) { return watches(&g_a, g_episode); }
static bool both_waiting(void) {
  return in_lobby(&g_a) && in_lobby(&g_b) && g_a.s->ws_last_ready_sent &&
         g_b.s->ws_last_ready_sent &&
         g_a.s->app.next.load == MPX_LOAD_READY &&
         g_b.s->app.next.load == MPX_LOAD_READY;
}
static bool both_waiting_here(void) {
  return in_lobby(&g_a) && in_lobby(&g_b) && g_a.s->ws_last_ready_sent &&
         g_b.s->ws_last_ready_sent &&
         strcmp(g_a.s->app.room_code, g_b.s->app.room_code) == 0;
}
static bool near_end(void) {
  return both_watch() && pos(&g_a) >= 110000u && gap(pos(&g_a), pos(&g_b)) < 1000u;
}
static bool b_offered_follow(void) {
  return g_b.s->app.screen == MPX_SCREEN_ROOM && g_b.s->app.next.gone;
}
static bool b_asked(void) { return mpx_app_is_offered_next(&g_b.s->app); }

static void open_episode(Client *c, const char *key) {
  MpxCatalogItem item;
  CHECK(mpx_plex_load_detail(&c->s->plex, key, &item, NULL, NULL, NULL) ==
            MPX_OK,
        "%s finds episode %s", c->name, key);
  mpx_app_open_item(&c->s->app, &item);
  settle();
}

/* A's room for an episode, with B in it, shortly before its end. */
static void watch_to_the_end(const char *key, char *room) {
  char join[128];
  open_episode(&g_a, key);
  open_lobby(&g_a);
  CHECK(pump_until_ms(8000u, a_joined_paused), "A in the lobby of %s", key);
  snprintf(room, MPX_APP_ROOM_CODE_MAX, "%s", g_a.s->app.room_code);
  snprintf(join, sizeof(join), "/rooms/%s/join", room);
  (void)harness_request("POST", join, g_b.s->plex.account_token, "{}");
  open_episode(&g_b, key);
  open_lobby(&g_b);
  CHECK(pump_until_ms(8000u, both_waiting) &&
            strcmp(g_b.s->app.room_code, room) == 0,
        "B in the same lobby");
  press(&g_b, MPX_BTN_ACCEPT);
  g_episode = key;
  CHECK(pump_until_ms(8000u, both_watch), "the guest starts it for both");
  for (int i = 0; i < 3; ++i) {
    press(&g_a, MPX_BTN_R1);
  }
  press(&g_a, MPX_BTN_RIGHT);
  press(&g_a, MPX_BTN_RIGHT);
  CHECK(pump_until_ms(12000u, near_end),
        "both near the end (a=%" PRIu64 " b=%" PRIu64 ")", pos(&g_a), pos(&g_b));
}

static void check_moved(const char *before, const char *key) {
  g_episode = key;
  CHECK(pump_until_ms(30000u, both_watch),
        "both go on to %s (a=%s %s screen %d, b=%s %s screen %d)", key,
        g_a.s->app.room_code, g_a.s->playing_key, (int)g_a.s->app.screen,
        g_b.s->app.room_code, g_b.s->playing_key, (int)g_b.s->app.screen);
  CHECK(strcmp(g_a.s->app.room_code, g_b.s->app.room_code) == 0 &&
            strcmp(g_a.s->app.room_code, before) != 0,
        "in one new room (a=%s b=%s)", g_a.s->app.room_code,
        g_b.s->app.room_code);
  CHECK(converge(b_tracks_a), "in step (a=%" PRIu64 " b=%" PRIu64 ")",
        pos(&g_a), pos(&g_b));
  char id[MPX_APP_ROOM_CODE_MAX + 8];
  snprintf(id, sizeof(id), "\"id\":\"%s\"", before);
  const Client *both[] = {&g_a, &g_b};
  for (size_t i = 0u; i < 2u; ++i)
    CHECK(strstr(harness_request("GET", "/rooms",
                                 both[i]->s->plex.account_token, NULL),
                 id) == NULL,
          "%s has left %s", both[i]->name, before);
  printf("PASS: both went on from %s to %s in %s\n", before, key,
         g_a.s->app.room_code);
}

static void test_next(void) {
  char room[MPX_APP_ROOM_CODE_MAX];
  watch_to_the_end("203", room);
  const uint64_t made = g_a.s->ws_states_sent;
  check_moved(room, "204");
  CHECK(g_a.s->ws_states_sent - made <= 1u, "A started it once");

  /* Leaving takes out only who leaves. */
  leave_room(&g_a);
  pump_for_ms(1500u);
  g_episode = "204";
  CHECK(watches(&g_b, "204") && g_b.s->plex.ws_connected,
        "B keeps the room that A made and left");
  leave_room(&g_b);

  /* Play Now takes along whoever is offered the same. */
  watch_to_the_end("203", room);
  CHECK(pump_until_ms(8000u, b_asked), "B is offered the next episode");
  press(&g_b, MPX_BTN_ACCEPT);
  CHECK(g_b.s->app.next.opening, "B goes on early");
  check_moved(room, "204");
  leave_room(&g_a);
  leave_room(&g_b);

  /* Whoever closed the player stays, and can follow. The season ends here, and
   * the next one begins. */
  watch_to_the_end("204", room);
  leave_player(&g_b);
  g_episode = "206";
  CHECK(pump_until_ms(30000u, a_watches), "A goes on alone");
  CHECK(pump_until_ms(8000u, b_offered_follow) &&
            strcmp(g_b.s->app.room_code, room) == 0,
        "B stays, and hears of it (gone=%d)", (int)g_b.s->app.next.gone);
  press(&g_b, MPX_BTN_ACCEPT);
  check_moved(room, "206");
  leave_room(&g_a);
  leave_room(&g_b);
}

/* ---- A room made in the player ------------------------------------------- */

static bool two_present(const Client *c) {
  unsigned here = 0u;
  for (size_t i = 0u; i < c->s->app.seat_count; ++i)
    here += c->s->app.seats[i].participant.is_present;
  return here == 2u;
}
static bool both_see_two(void) { return two_present(&g_a) && two_present(&g_b); }
static bool a_past_a_skip(void) { return pos(&g_a) > 30000u; }
static bool a_hung_up(void) {
  return !g_a.s->plex.ws_connected && g_a.s->playing_key[0] == '\0';
}

/* The button beside settings. */
static void press_people(Client *c) {
  while (c->s->app.hud != MPX_HUD_BUTTONS)
    press(c, MPX_BTN_UP);
  press(c, MPX_BTN_LEFT);
  press(c, MPX_BTN_ACCEPT);
}

static void test_people(void) {
  play_solo(&g_a, "102");
  press(&g_a, MPX_BTN_R1);
  CHECK(pump_until_ms(8000u, a_past_a_skip), "A is past a skip");
  press_people(&g_a);
  CHECK(pump_until_ms(8000u, a_joined_paused), "A has a room of what played");
  const uint64_t from = g_a.s->app.room_from_ms;
  CHECK(from > 30000u && g_a.s->app.sync.position_ms == 0u,
        "which has not begun (from=%" PRIu64 ")", from);
  char room[MPX_APP_ROOM_CODE_MAX], join[128];
  snprintf(room, sizeof(room), "%s", g_a.s->app.room_code);
  snprintf(join, sizeof(join), "/rooms/%s/join", room);
  (void)harness_request("POST", join, g_b.s->plex.account_token, "{}");
  open_title(&g_b, "102");
  open_lobby(&g_b);
  CHECK(pump_until_ms(8000u, both_waiting_here) && pump_until_ms(8000u, both_see_two),
        "B in the same lobby, and each sees both");
  press(&g_a, MPX_BTN_ACCEPT);
  g_episode = "102";
  CHECK(pump_until_ms(8000u, both_watch) && converge(b_tracks_a),
        "both watch (a=%" PRIu64 " b=%" PRIu64 ")", pos(&g_a), pos(&g_b));
  CHECK(pos(&g_b) > from, "from where A was (b=%" PRIu64 " from=%" PRIu64 ")",
        pos(&g_b), from);
  printf("PASS: a room made in the player goes on from %" PRIu64 " ms for both\n",
         from);

  /* A leaves from the player. The room and B play on. */
  press_people(&g_a);
  CHECK(g_a.s->app.panel_depth == 1u, "A looks at who is here");
  press(&g_a, MPX_BTN_DOWN);
  press(&g_a, MPX_BTN_ACCEPT);
  CHECK(g_a.s->app.screen == MPX_SCREEN_DETAIL && !g_a.s->app.in_room,
        "A left (screen=%d)", (int)g_a.s->app.screen);
  CHECK(pump_until_ms(8000u, a_hung_up), "A hung up and stopped the film");
  pump_for_ms(1500u);
  CHECK(watches(&g_b, "102"), "B watches on");
  char id[MPX_APP_ROOM_CODE_MAX + 8];
  snprintf(id, sizeof(id), "\"id\":\"%s\"", room);
  CHECK(strstr(harness_request("GET", "/rooms", g_a.s->plex.account_token, NULL),
               id) == NULL,
        "the room is not in A's list any more");
  leave_room(&g_b);
  printf("PASS: Leave Room in the player takes out only who leaves\n");
}

/* ---- Room after room ------------------------------------------------------ */

static void enter_fresh_lobby(const char *previous) {
  snprintf(g_room1, sizeof(g_room1), "%s", previous);
  open_lobby(&g_a);
  CHECK(pump_until_ms(8000u, a_fresh_room_synced) &&
            pump_until_ms(8000u, a_joined_paused),
        "A synced to a fresh room (room=%s ws=%d command_id=%" PRIu64
        " sync_paused=%d state=%d)",
        g_a.s->app.room_code, (int)g_a.s->plex.ws_connected,
        g_a.s->app.sync.command_id, (int)g_a.s->app.sync.paused,
        (int)g_a.player->state);
}

static void test_rooms(void) {
  char room1[MPX_APP_ROOM_CODE_MAX], room2[MPX_APP_ROOM_CODE_MAX];
  char room3[MPX_APP_ROOM_CODE_MAX], room4[MPX_APP_ROOM_CODE_MAX];
  char decoy[MPX_APP_ROOM_CODE_MAX];
  create_room("First Light", "101", decoy, sizeof(decoy));
  open_title(&g_a, "102");
  enter_fresh_lobby("");
  snprintf(room1, sizeof(room1), "%s", g_a.s->app.room_code);
  press(&g_a, MPX_BTN_ACCEPT);
  CHECK(pump_until_ms(3000u, a_playing_claimed), "A started room 1");
  leave_room(&g_a);
  uint64_t room1_cmd = g_a.s->app.sync.command_id;
  uint64_t a_sent = g_a.s->ws_states_sent;
  CHECK(room1_cmd >= 1u, "room 1 issued claims (command_id=%" PRIu64 ")",
        room1_cmd);

  /* A fresh room for the same title starts paused at commandId 0: A must reset
   * its arbitration on entry and adopt that, not reject it as older than room
   * 1's claims. */
  unsigned true_sends = g_a_ready_true_sends;
  enter_fresh_lobby(room1);
  snprintf(room2, sizeof(room2), "%s", g_a.s->app.room_code);
  CHECK(strcmp(room2, decoy) != 0, "A skipped the decoy for room 2");
  check_room_media(&g_a, room2, "102");
  pump_for_ms(1500u); /* include at least one server State tick */
  CHECK(a_fresh_room_synced() && g_a.s->ws_states_sent == a_sent &&
            g_a.s->ws_sent_command == 0u,
        "room 2 stays at commandId 0 without claims (command_id=%" PRIu64
        " sent=%" PRIu64 ")",
        g_a.s->app.sync.command_id, g_a.s->ws_states_sent);
  CHECK(g_a_ready_true_sends == true_sends + 1u &&
            strstr(g_a_last_ready, "\"isReady\":true") != NULL,
        "A told room 2 it is ready once (true_sends=%u)", g_a_ready_true_sends);

  /* Readiness follows the buffer: under 4 seconds is not ready. */
  const MpxHlsSegmentRing buffered = g_a.player->hls;
  const unsigned false_sends = g_a_ready_false_sends;
  (void)mpx_hls_ring_init(&g_a.player->hls);
  g_a.player->state = MPX_PLAYER_OPEN;
  g_a.player->hls.count = 1u;
  g_a.player->hls.items[0].duration_ms = 2000u;
  frame(&g_a, 0u, mpx_console_now_us());
  CHECK(!g_a.s->ws_last_ready_sent &&
            g_a_ready_false_sends == false_sends + 1u &&
            strstr(g_a_last_ready, "\"isReady\":false") != NULL &&
            !g_a.s->app.seats[g_a.s->app.local_seat_index].ready,
        "2000 ms of buffer is not ready (frame=%s)", g_a_last_ready);
  g_a.player->hls.items[0].duration_ms = 4000u;
  frame(&g_a, 0u, mpx_console_now_us());
  CHECK(g_a.s->ws_last_ready_sent &&
            g_a_ready_true_sends == true_sends + 2u &&
            strstr(g_a_last_ready, "\"isReady\":true") != NULL,
        "4000 ms is, and says so by itself (frame=%s)", g_a_last_ready);
  /* The room's echo of "not ready" may still land before that of "ready". */
  CHECK(pump_until_ms(ANSWER_MS, a_seat_ready), "A's seat settles on ready");
  g_a.player->hls = buffered;
  g_a.player->state = MPX_PLAYER_PAUSED;
  printf("PASS: fresh room %s after deleting %s: connected=1 paused=1 "
         "command_id=0 + buffer-driven Set.ready (room 1 reached %" PRIu64
         ")\n",
         room2, room1, room1_cmd);
  leave_room(&g_a);
  CHECK(!g_a.s->plex.ws_connected && g_a.s->app.room_code[0] == '\0' &&
            g_a.s->room_sync_code[0] == '\0' && !g_a.s->ws_ready_announced,
        "A left room 2 and reset its ready announcement");

  /* Room 2 advertised the auth origin, a trusted origin distinct from the
   * configured SyncPlay one. Room 3 advertises no endpoint (the proxy strips
   * it from GET and POST /rooms), so A must dial the configured origin, not
   * room 2's. */
  CHECK(strcmp(g_a.s->plex.syncplay_base_url, g_base_url) == 0 &&
            ws_origin_is(g_base_url) && strcmp(g_base_url, g_syncplay_url) != 0,
        "room 2 used its advertised origin %s (syncplay=%s ws=%s)", g_base_url,
        g_a.s->plex.syncplay_base_url, g_a_ws_origin);
  CHECK(write(g_rooms_strip_wr, "xx", 2) == 2, "arm /rooms endpoint strip");
  enter_fresh_lobby(room2);
  snprintf(room3, sizeof(room3), "%s", g_a.s->app.room_code);
  CHECK(strcmp(g_a.s->plex.syncplay_base_url, g_syncplay_url) == 0 &&
            strcmp(g_a.s->plex.syncplay_base_url, g_a.s->syncplay_url) == 0 &&
            ws_origin_is(g_syncplay_url),
        "room 3 without an endpoint dials the configured origin %s, not "
        "room 2's %s (syncplay=%s ws=%s)",
        g_syncplay_url, g_base_url, g_a.s->plex.syncplay_base_url,
        g_a_ws_origin);
  check_room_media(&g_a, room3, "102");
  printf("PASS: room 3 %s without an advertised endpoint dials configured "
         "SyncPlay %s (room 2 advertised %s)\n",
         room3, g_syncplay_url, g_base_url);

  /* While A watches in room 3, it is deleted and replaced by room 4 for the
   * same movie. A must find room 4 without leaving the player, and reset to
   * commandId 0, paused. */
  press(&g_a, MPX_BTN_ACCEPT);
  pump_for_ms(500u);
  CHECK(pump_until_ms(ANSWER_MS, a_plays) && g_a.s->plex.ws_connected &&
            g_a.s->app.sync.command_id >= 1u && !g_a.s->app.sync.paused &&
            strstr(g_a_last_claim, "\"doSeek\":false") != NULL,
        "A playing in room 3 before replacement (cmd=%" PRIu64 " paused=%d)",
        g_a.s->app.sync.command_id, (int)g_a.s->app.sync.paused);
  snprintf(g_room1, sizeof(g_room1), "%s", room3);
  delete_room(room3);
  create_room("Replacement", "102", room4, sizeof(room4));
  CHECK(strcmp(room4, room3) != 0, "replacement room4=%s != room3=%s", room4,
        room3);
  CHECK(pump_until_ms(12000u, a_fresh_room_synced) &&
            strcmp(g_a.s->app.room_code, room4) == 0 &&
            g_a.s->app.screen == MPX_SCREEN_PLAYER,
        "A rediscovered replacement %s without leaving the player (room=%s "
        "ws=%d cmd=%" PRIu64 " paused=%d)",
        room4, g_a.s->app.room_code, (int)g_a.s->plex.ws_connected,
        g_a.s->app.sync.command_id, (int)g_a.s->app.sync.paused);
  printf("PASS: deleted %s while watching -> rediscovered %s "
         "(ws=1 cmd=0 paused=1)\n",
         room3, room4);
  leave_room(&g_a);
  CHECK(!g_a.s->plex.ws_connected && g_a.s->app.room_code[0] == '\0' &&
            g_a.s->room_sync_code[0] == '\0',
        "A left room 4");
}

/* ---- Refused tokens -------------------------------------------------------- */

/* Power off and on: the same storage, everything else from scratch. */
static void restart(Client *c) {
  mpx_console_app_finish(c->s, &c->hal);
  mpx_sock_net_detach_tls(c->net_ctx);
  mpx_console_app_release(c->s);
  CHECK(mpx_console_app_start(c->s, &c->hal, c->player, c->net_ctx, &c->cfg,
                              NULL) == MPX_OK,
        "%s starts again", c->name);
}

static void test_recovery(void) {
  /* Accounts reset: the PMS rejects the token mid-playback (401 on
   * /:/timeline) -> media closed, token cleared, PIN recovery. */
  play_solo(&g_a, "102");
  (void)harness_request("POST", "/emulate/reset", NULL, "{}");
  CHECK(pump_until_ms(20000u, a_pin_recovery),
        "A recovered from playback 401 via PIN (link=%d screen=%d key=%s)",
        (int)g_a.s->link, (int)g_a.s->app.screen, g_a.s->playing_key);
  /* One failed poll keeps the code on screen, and so does one failed request
   * after it is approved. */
  const uint64_t pin = g_a.s->plex.pin_id;
  (void)harness_request("POST", "/emulate/fault", NULL, "{\"dropNext\":1}");
  pump_for_ms(2500u);
  CHECK(a_pin_recovery() && g_a.s->plex.pin_id == pin,
        "A keeps its PIN through a failed poll (link=%d demo=%d)",
        (int)g_a.s->link, (int)g_a.s->app.is_demo_mode);
  approve_pin(&g_a);
  (void)harness_request("POST", "/emulate/fault", NULL, "{\"dropNext\":2}");
  CHECK(pump_until_ms(15000u, a_online), "A online after the new PIN");
  settle();
  printf("PASS: playback 401 -> media closed, token cleared, PIN %s "
         "approved\n",
         g_a.s->plex.pin_code);

  /* The final stopped /:/timeline report gets a 401 while backing out of
   * playback: A must not stay "authenticated" with an empty token. It returns
   * to PIN auth, rediscovers its server after approval, and plays again. */
  play_solo(&g_a, "102");
  pump_for_ms(300u);
  CHECK(write(g_timeline_401_wr, "x", 1) == 1, "arm timeline 401");
  leave_player(&g_a);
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
  CHECK(pump_until_ms(15000u, a_online), "A online after the stopped-401 PIN");
  CHECK(!g_a.s->discover_after_pin && g_a.s->app.authenticated &&
            g_a.s->plex.token[0] != '\0',
        "A rediscovered its server after the PIN");
  settle();
  check_online(&g_a);
  play_solo(&g_a, "102");
  pump_for_ms(500u);
  CHECK(pump_until_ms(ANSWER_MS, a_plays) &&
            g_a.s->link == MPX_CONSOLE_LINK_ONLINE,
        "A plays after the stopped-401 recovery (state=%d)",
        (int)g_a.player->state);
  leave_player(&g_a);
  CHECK(g_a.s->link == MPX_CONSOLE_LINK_ONLINE &&
            g_a.s->playing_key[0] == '\0' &&
            g_a.s->app.screen == MPX_SCREEN_DETAIL,
        "A stopped cleanly (link=%d screen=%d)", (int)g_a.s->link,
        (int)g_a.s->app.screen);
  CHECK(pump_until_ms(12000u, a_stops_released),
        "transcodes released (pending=%d)",
        mpx_console_stop_pending(g_a.player));
  printf("PASS: stopped /:/timeline 401 -> PIN %s, rediscovery, clean "
         "playback\n",
         g_a.s->plex.pin_code);

  /* The next boot opens the same server without asking for a PIN again. */
  char server[sizeof(g_a.s->plex.server_base_url)];
  memcpy(server, g_a.s->plex.server_base_url, sizeof(server));
  restart(&g_a);
  CHECK(g_a.s->link == MPX_CONSOLE_LINK_ONLINE &&
            !strcmp(g_a.s->plex.server_base_url, server) &&
            g_a.s->uses_discovery,
        "A is signed in after a restart (link=%d server=%s)",
        (int)g_a.s->link, g_a.s->plex.server_base_url);
  settle();
  printf("PASS: a restart keeps the sign-in\n");

  /* A server that has moved is found again through plex.tv, with the saved
   * sign-in. */
  char gone[256];
  snprintf(gone, sizeof(gone), "https://127.0.0.1:1\n%s\nAttic\nRobin",
           g_a.s->plex.machine_id);
  CHECK(g_a.hal.storage.write_blob(g_a.hal.storage.ctx, MPX_KV_LAST_SERVER_KEY,
                                   (const uint8_t *)gone,
                                   strlen(gone)) == MPX_OK,
        "remember a server that is gone");
  restart(&g_a);
  CHECK(g_a.s->link == MPX_CONSOLE_LINK_ONLINE &&
            !strcmp(g_a.s->plex.server_base_url, server),
        "A found its server again (link=%d server=%s)", (int)g_a.s->link,
        g_a.s->plex.server_base_url);
  settle();
  printf("PASS: a remembered server that has moved is found without a PIN\n");

  /* Earlier versions stored the address alone. */
  CHECK(g_a.hal.storage.write_blob(g_a.hal.storage.ctx, MPX_KV_LAST_SERVER_KEY,
                                   (const uint8_t *)server,
                                   strlen(server)) == MPX_OK,
        "remember only an address");
  restart(&g_a);
  CHECK(g_a.s->link == MPX_CONSOLE_LINK_ONLINE && g_a.s->uses_discovery,
        "A is signed in with an address from before (link=%d)",
        (int)g_a.s->link);
  settle();
  CHECK(g_a.s->saved.machine[0] != '\0',
        "and stores the server's name with it");
  printf("PASS: an address stored by an earlier version still signs in\n");
}

/* ---- Libraries and history -------------------------------------------------- */

static size_t shelf_named(const MpxApp *app, const char *heading) {
  size_t i = 0u;
  while (i < app->home_count &&
         strcmp(app->home[i].list.heading, heading) != 0) {
    ++i;
  }
  return i;
}

static void reload_home(void) {
  CHECK(mpx_console_load_catalog(g_a.s) == MPX_OK, "reload Home over HTTPS");
  settle();
}

/* The panel row with this label. */
static void choose_option(const char *label) {
  const char *labels[32];
  MpxApp *app = &g_a.s->app;
  size_t n = mpx_app_panel_labels(app, labels, 32u), at = 0u;
  while (at < n && strcmp(labels[at], label) != 0) {
    ++at;
  }
  CHECK(at < n, "the panel offers %s", label);
  while (app->panel[app->panel_depth - 1u].focus != at) {
    press(&g_a, app->panel[app->panel_depth - 1u].focus < at ? MPX_BTN_DOWN
                                                             : MPX_BTN_UP);
  }
  press(&g_a, MPX_BTN_ACCEPT);
  for (int i = 0; i < 20 && app->request.kind != MPX_REQUEST_NONE; ++i) {
    pump(0u, 0u);
  }
  CHECK(app->panel_depth == 0u, "%s closed the panel (message=%s)", label,
        app->message);
}

static void test_library(void) {
  MpxApp *app = &g_a.s->app;
  MpxPlexClient *plex = &g_a.s->plex;
  /* Unpin the first library from the menu, then pin it again from All
   * Libraries, where it went. Both refresh the order over HTTPS. */
  CHECK(app->libraries[0].pinned && !strcmp(app->libraries[0].title, "Movies") &&
            app->libraries[1].pinned &&
            !strcmp(app->libraries[1].title, "TV Shows"),
        "initial Plex sidebar order");
  press(&g_a, MPX_BTN_BACK);
  CHECK(app->menu_open, "the menu opens");
  press(&g_a, MPX_BTN_DOWN); /* Past the Watchlist. */
  press(&g_a, MPX_BTN_DOWN);
  press(&g_a, MPX_BTN_MENU);
  choose_option("Unpin Library");
  CHECK(app->libraries[0].pinned && !strcmp(app->libraries[0].key, "2") &&
            !app->libraries[1].pinned && !strcmp(app->libraries[1].key, "1"),
        "sidebar after unpinning Movies");
  for (int i = 0; i < 12; ++i) {
    press(&g_a, MPX_BTN_DOWN);
  }
  press(&g_a, MPX_BTN_ACCEPT);
  CHECK(app->screen == MPX_SCREEN_LIBRARIES, "All Libraries is last (screen=%d)",
        (int)app->screen);
  press(&g_a, MPX_BTN_RIGHT);
  press(&g_a, MPX_BTN_MENU);
  choose_option("Pin Library");
  CHECK(app->libraries[0].pinned && !strcmp(app->libraries[0].key, "2") &&
            app->libraries[1].pinned && !strcmp(app->libraries[1].key, "1"),
        "sidebar after pinning Movies again");
  printf("PASS: HTTPS sidebar unpin from the menu and re-pin from All "
         "Libraries\n");

  /* Resume through Home's Continue Watching and seek the paused player. */
  static const char continue_heading[] = "Continue Watching";
  CHECK(mpx_app_set_screen(app, MPX_SCREEN_HOME) == MPX_OK &&
            mpx_plex_report_timeline(plex, "101", "paused", 12654, 120000) ==
                MPX_OK,
        "watch a little of movie 101 elsewhere");
  reload_home();
  focus_title(&g_a, continue_heading, "101");
  CHECK(mpx_app_focused_item(app)->view_offset_ms == 12654u,
        "exact resume point (%" PRIu32 ")",
        mpx_app_focused_item(app)->view_offset_ms);
  press(&g_a, MPX_BTN_PLAY_PAUSE);
  /* It plays on meanwhile, at most for as long as that took. */
  CHECK(app->screen == MPX_SCREEN_PLAYER && pos(&g_a) >= 12654u &&
            pos(&g_a) <= 12654u + g_pump_ms && app->marker_count == 2u,
        "PMS resume offset and markers (pos=%" PRIu64 " markers=%zu)",
        pos(&g_a), app->marker_count);
  press(&g_a, MPX_BTN_PLAY_PAUSE);
  press(&g_a, MPX_BTN_ACCEPT);
  CHECK(g_a.player->state == MPX_PLAYER_PAUSED && pos(&g_a) == 45000u,
        "Skip Intro seeks the paused player to 45 s (%" PRIu64 ")", pos(&g_a));
  press(&g_a, MPX_BTN_R1);
  press(&g_a, MPX_BTN_R1);
  /* It goes there once the bar has rested. */
  CHECK(pump_until_ms(ANSWER_MS, a_skipped) && pos(&g_a) == 105000u,
        "skip into the credits (%" PRIu64 ")", pos(&g_a));
  press(&g_a, MPX_BTN_ACCEPT);
  if (app->screen == MPX_SCREEN_PLAYER)
    leave_player(&g_a);
  CHECK(app->screen == MPX_SCREEN_HOME &&
            shelf_named(app, continue_heading) == app->home_count,
        "a finished title leaves Continue Watching at once");
  focus_title(&g_a, NULL, "101");
  CHECK(mpx_app_focused_item(app)->watched, "and is watched everywhere else");

  /* Mark Unwatched on a started title clears it here and on the server. */
  for (unsigned i = 0; i < 2; ++i) {
    CHECK(mpx_plex_unscrobble(plex, "101") == MPX_OK &&
              mpx_plex_report_timeline(plex, "101", "paused", 20000, 120000) ==
                  MPX_OK,
          "partly watched again");
    reload_home();
    focus_title(&g_a, continue_heading, "101");
    /* A started title is marked unwatched on its own page. */
    if (i == 0u) {
      press(&g_a, MPX_BTN_ACCEPT);
      settle();
    }
    press(&g_a, MPX_BTN_MENU);
    choose_option(i ? "Remove from Continue Watching" : "Mark Unwatched");
    if (i == 0u)
      press(&g_a, MPX_BTN_BACK);
    CHECK(shelf_named(app, continue_heading) == app->home_count,
          "Home drops it at once");
    reload_home();
    CHECK(shelf_named(app, continue_heading) == app->home_count,
          "and the server agrees");
    focus_title(&g_a, NULL, "101");
    CHECK(!mpx_app_focused_item(app)->watched &&
              (i != 0u || mpx_app_focused_item(app)->view_offset_ms == 0u),
          "no progress left on Home");
  }
  printf("PASS: HTTPS Continue Watching, marker seeks and watch history\n");
}

int main(int argc, char **argv) {
  static const struct {
    const char *name;
    void (*run)(void);
    bool two;
  } groups[] = {{"watch", test_watch, true},
                {"next", test_next, true},
                {"people", test_people, true},
                {"rooms", test_rooms, false},
                {"recovery", test_recovery, false},
                {"library", test_library, false}};
  size_t group = 0u;
  while (argc == 6 && group < sizeof(groups) / sizeof(groups[0]) && strcmp(argv[5], groups[group].name) != 0) {
    ++group;
  }
  if (argc != 6 || group == sizeof(groups) / sizeof(groups[0])) {
    fprintf(stderr,
            "usage: %s <emulator_port> <ca.pem> <server.pem> <server.key> "
            "<watch|next|people|rooms|recovery|library>\n",
            argv[0]);
    return 2;
  }
  setvbuf(stdout, NULL, _IOLBF, 0); /* Whole lines, beside the other groups. */
  g_two = groups[group].two;
  signal(SIGPIPE, SIG_IGN);
  unsigned backend = (unsigned)strtoul(argv[1], NULL, 10);
  unsigned ports[2];
  start_proxy(backend, argv[3], argv[4], ports);
  snprintf(g_base_url, sizeof(g_base_url), "https://127.0.0.1:%u", ports[0]);
  snprintf(g_syncplay_url, sizeof(g_syncplay_url), "https://127.0.0.1:%u",
           ports[1]);
  printf("TLS proxy %s + SyncPlay %s -> http://127.0.0.1:%u\n", g_base_url,
         g_syncplay_url, backend);
  /* Rooms advertise the auth origin they were created through, a trusted
   * origin distinct from this configured one. */
  CHECK(setenv("MPX_CONSOLE_CA_FILE", argv[2], 1) == 0 &&
            setenv("MPX_PLEX_SYNCPLAY_URL", g_syncplay_url, 1) == 0,
        "setenv");
  harness_init(argv[2]);

  g_a.name = "ps4";
  g_a.s = &mpx_console_state;
  g_a.net_ctx = &g_ps4.net_ctx;
  g_a.player = &g_ps4.media_ctx;
  g_a.cfg = (MpxAppConfig){"ps4", "ps4-orbis-piglet", MPX_TIER_2,
                           MPX_PS4_RAM_BUDGET_BYTES, MPX_PAD_PLAYSTATION, false};
  CHECK(mpx_ps4_hal_init(&g_ps4, &g_a.hal) == MPX_OK, "PS4 HAL init");
  g_b.name = "switch";
  g_b.s = &g_state_b;
  g_b.net_ctx = &g_switch.net_ctx;
  g_b.player = &g_switch.media_ctx;
  CHECK(mpx_switch_hal_init(&g_switch, &g_b.hal) == MPX_OK,
        "Switch HAL init");
  g_b_media = g_b.hal.media;
  g_b.hal.media.seek_ms = b_seek;
  g_b.hal.media.set_rate_milli = b_set_rate;
  g_b.cfg = (MpxAppConfig){"switch", "switch-libnx", MPX_TIER_3,
                           MPX_SWITCH_RAM_BUDGET_BYTES, MPX_PAD_SWITCH, false};

  sign_in_all();
  groups[group].run();

  mpx_console_app_finish(g_a.s, &g_a.hal);
  if (g_two)
    mpx_console_app_finish(g_b.s, &g_b.hal);
  (void)mpx_ps4_hal_shutdown(&g_ps4);
  (void)mpx_switch_hal_shutdown(&g_switch);
  mpx_console_app_release(g_a.s);
  if (g_two)
    mpx_console_app_release(g_b.s);
  mpx_sock_net_shutdown(&g_harness_net_ctx);
  mpx_tls_mbedtls_free(&g_harness_tls);
  (void)kill(-g_proxy, SIGKILL);
  (void)waitpid(g_proxy, NULL, 0);
  close(g_timeline_401_wr);
  close(g_rooms_strip_wr);
  printf("PASS: console_app.h HTTPS/WSS %s\n", groups[group].name);
  return 0;
}
