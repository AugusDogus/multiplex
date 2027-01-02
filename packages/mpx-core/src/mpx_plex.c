#include "mpx_plex_internal.h"
#include "mpx_http.h"
#include "mpx_sock_hal.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

bool mpx_px_identifier(const char *s) {
  return s && *s &&
         s[strspn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz01234"
                     "56789_-.~")] == 0;
}

/* Protocol IDs must fit exactly. The general JSON display string helper
 * intentionally truncates, which is fine for titles but unsafe for IDs. */
MpxStatus mpx_px_read_id(MpxStrSlice obj, const char *key, char *out,
                         size_t cap) {
  MpxStrSlice val;
  MpxStatus st = mpx_json_find_value(obj, key, &val);
  if (st != MPX_OK)
    return st;
  if (val.len < 3 || val.ptr[0] != '"' || val.ptr[val.len - 1] != '"')
    return MPX_ERR_PARSE;
  if (val.len - 2 >= cap)
    return MPX_ERR_BUFFER_TOO_SMALL;
  if (memchr(val.ptr + 1, 0, val.len - 2))
    return MPX_ERR_PARSE;
  memcpy(out, val.ptr + 1, val.len - 2);
  out[val.len - 2] = 0;
  return mpx_px_identifier(out) ? MPX_OK : MPX_ERR_PARSE;
}

static MpxStatus endpoint(const char *base, bool allow_ws, char out[256]) {
  MpxUrlParts url;
  if (mpx_url_parse(base, &url) != MPX_OK || (!allow_ws && url.websocket) ||
      (strcmp(url.path, "/") && (!allow_ws || strcmp(url.path, "/ws"))))
    return MPX_ERR_INVALID_ARG;
  size_t n = strlen(base);
  if (!strcmp(url.path, "/ws"))
    n -= 3;
  else if (base[n - 1] == '/')
    n--;
  if (n >= 256)
    return MPX_ERR_BUFFER_TOO_SMALL;
  memcpy(out, base, n);
  out[n] = 0;
  return MPX_OK;
}

static bool parse_origin(const char *url, MpxUrlParts *parts) {
  if (mpx_url_parse(url, parts) != MPX_OK ||
      (strcmp(parts->path, "/") && strcmp(parts->path, "/ws")))
    return false;
  /* A trailing DNS root label and letter case do not change the origin. */
  size_t n = strlen(parts->host);
  if (n && parts->host[n - 1] == '.')
    parts->host[--n] = 0;
  if (!n || parts->host[0] == '.' || parts->host[n - 1] == '.' ||
      strstr(parts->host, ".."))
    return false;
  for (char *p = parts->host; *p; ++p)
    if (*p >= 'A' && *p <= 'Z')
      *p += 'a' - 'A';
  return true;
}

static bool subdomain(const char *host, const char *suffix) {
  size_t n = strlen(host), len = strlen(suffix);
  return n > len && !strcmp(host + n - len, suffix);
}

static bool plex_tv(const char *host) {
  return !strcmp(host, "plex.tv") || subdomain(host, ".plex.tv");
}

bool mpx_px_unsafe_server(const char *auth, const char *server) {
  MpxUrlParts origin;
  return strncmp(server, "https://", 8) && parse_origin(auth, &origin) &&
         origin.tls && plex_tv(origin.host);
}

static bool syncplay_host(const char *host) {
  return subdomain(host, ".plex.tv") ||
         subdomain(host, ".syncplay.plex.services");
}

static bool is_live_syncplay_client(const MpxPlexClient *c) {
  if (!c || !c->syncplay_base_url[0])
    return false;
  MpxUrlParts target;
  if (!parse_origin(c->syncplay_base_url, &target))
    return false;
  return plex_tv(target.host) || syncplay_host(target.host);
}

static bool provides_has_token(const char *provides, const char *token) {
  if (!provides || !token || !*token)
    return false;
  size_t tlen = strlen(token);
  const char *p = provides;
  while (*p) {
    while (*p == ' ' || *p == '\t' || *p == ',')
      ++p;
    if (!*p)
      break;
    const char *start = p;
    while (*p && *p != ',')
      ++p;
    const char *end = p;
    while (end > start && (end[-1] == ' ' || end[-1] == '\t'))
      --end;
    if ((size_t)(end - start) == tlen && !memcmp(start, token, tlen))
      return true;
  }
  return false;
}

MpxStatus mpx_px_percent_encode(const char *src, char *out, size_t cap) {
  static const char hex[] = "0123456789ABCDEF";
  size_t pos = 0;
  for (; *src; ++src) {
    unsigned char ch = (unsigned char)*src;
    bool unreserved = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
                      (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' ||
                      ch == '.' || ch == '~';
    if (unreserved) {
      if (pos + 1 >= cap)
        return MPX_ERR_BUFFER_TOO_SMALL;
      out[pos++] = (char)ch;
    } else {
      if (pos + 3 >= cap)
        return MPX_ERR_BUFFER_TOO_SMALL;
      out[pos++] = '%';
      out[pos++] = hex[ch >> 4];
      out[pos++] = hex[ch & 0x0Fu];
    }
  }
  out[pos] = 0;
  return MPX_OK;
}

static bool same_address(const MpxUrlParts *a, const MpxUrlParts *b) {
  return a->port == b->port && !strcmp(a->host, b->host);
}

MpxStatus mpx_plex_resolve_syncplay_url(const MpxPlexClient *c,
                                        const char *advertised, char *out,
                                        size_t cap) {
  if (!c || !out || !cap)
    return MPX_ERR_INVALID_ARG;
  const char *chosen = c->syncplay_base_url;
  if (advertised && *advertised) {
    MpxUrlParts auth, target;
    if (!parse_origin(c->auth_base_url, &auth) ||
        !parse_origin(advertised, &target) || strchr(target.host, '_'))
      return MPX_ERR_PROTOCOL;
    if (auth.tls && plex_tv(auth.host)) {
      if (!target.tls || !syncplay_host(target.host))
        return MPX_ERR_PROTOCOL;
      chosen = advertised;
    } else {
      MpxUrlParts configured;
      if (!parse_origin(chosen, &configured))
        return MPX_ERR_PROTOCOL;
      if (!same_address(&target, &configured)) {
        if (!same_address(&target, &auth))
          return MPX_ERR_PROTOCOL;
        chosen = c->auth_base_url;
      }
    }
  }
  size_t len = strlen(chosen);
  if (len >= cap)
    return MPX_ERR_BUFFER_TOO_SMALL;
  memmove(out, chosen, len + 1);
  return MPX_OK;
}

static void forget_token(MpxPlexClient *c) {
  memset(c->token, 0, sizeof(c->token));
  memset(c->account_token, 0, sizeof(c->account_token));
  c->account_id = 0;
  c->account_name[0] = 0;
}

/* 192.168.1.5, or as plex.direct writes it, 192-168-1-5. Only for an address that
 * did not come from plex.tv, which says so itself. */
static bool private_address(const char *url) {
  const char *host = strstr(url, "://");
  unsigned a, b, last;
  char dot[3];
  host = host ? host + 3 : url;
  if (!strncmp(host, "localhost", 9))
    return true;
  /* The Xbox's C library crashes on a set of letters that is to be skipped. */
  if (sscanf(host, "%3u%c%3u%c%*3u%c%3u", &a, &dot[0], &b, &dot[1], &dot[2],
             &last) != 6)
    return false;
  for (size_t i = 0u; i < sizeof(dot); ++i)
    if (dot[i] != '.' && dot[i] != '-')
      return false;
  return a == 10 || a == 127 || (a == 192 && b == 168) ||
         (a == 172 && b >= 16 && b < 32) || (a == 169 && b == 254);
}

MpxStatus mpx_plex_set_endpoints(MpxPlexClient *c, const char *auth,
                                 const char *server, const char *syncplay) {
  if (!c || c->ws_connected)
    return MPX_ERR_INVALID_ARG;
  char a[256] = {0}, s[256] = {0}, w[256] = {0};
  MpxStatus st = endpoint(auth, false, a);
  if (st == MPX_OK)
    st = endpoint(server, false, s);
  if (st == MPX_OK)
    st = endpoint(syncplay, true, w);
  if (st != MPX_OK)
    return st;
  if (mpx_px_unsafe_server(a, s))
    return MPX_ERR_INVALID_ARG;
  if (strcmp(c->server_base_url, s)) {
    c->machine_id[0] = c->server_version[0] = 0;
    c->server_local = private_address(s);
    c->server_away = false;
    forget_token(c);
  }
  if (strcmp(c->auth_base_url, a)) {
    c->pin_id = 0;
    c->pin_code[0] = 0;
    forget_token(c);
  }
  memcpy(c->auth_base_url, a, sizeof(a));
  memcpy(c->server_base_url, s, sizeof(s));
  memcpy(c->syncplay_base_url, w, sizeof(w));
  return MPX_OK;
}

MpxStatus mpx_plex_init(MpxPlexClient *c, MpxNetHal net, MpxStorageHal storage,
                        const char *base, const char *id, uint8_t *buf,
                        size_t cap) {
  if (!c || !net.http_request || !mpx_px_identifier(id) || !base || !buf || !cap)
    return MPX_ERR_INVALID_ARG;
  if (strlen(id) >= sizeof(c->client_id))
    return MPX_ERR_BUFFER_TOO_SMALL;
  memset(c, 0, sizeof(*c));
  memcpy(c->client_id, id, strlen(id) + 1);
  c->net = net;
  c->storage = storage;
  c->io_buf = buf;
  c->io_cap = cap;
  mpx_plex_ws_set_liveness(c, 15000, 5000);
  return mpx_plex_set_endpoints(c, base, base, base);
}

static void token_keys(const MpxPlexClient *c, char server[21],
                       char account[21]) {
  uint64_t hash = UINT64_C(14695981039346656037);
  for (const char *p = c->machine_id; *p; ++p)
    hash = (hash ^ (uint8_t)*p) * UINT64_C(1099511628211);
  snprintf(server, 21, "tok_%016" PRIx64, hash);
  snprintf(account, 21, "acc_%016" PRIx64, hash);
}

MpxStatus mpx_plex_clear_token(MpxPlexClient *c) {
  if (!c || !c->machine_id[0])
    return MPX_ERR_INVALID_ARG;
  forget_token(c);
  if (!c->storage.delete_blob)
    return MPX_ERR_UNSUPPORTED;
  char server[21], account[21];
  token_keys(c, server, account);
  MpxStatus st = c->storage.delete_blob(c->storage.ctx, server);
  MpxStatus acct = c->storage.delete_blob(c->storage.ctx, account);
  return acct == MPX_OK || acct == MPX_ERR_NOT_FOUND ? st : acct;
}

void mpx_px_unauthorized(MpxPlexClient *c) {
  if (c->machine_id[0])
    (void)mpx_plex_clear_token(c);
  else
    forget_token(c);
}

MpxStatus mpx_plex_save_token(MpxPlexClient *c) {
  if (!c || !c->machine_id[0] || !c->storage.write_blob ||
      !mpx_px_identifier(c->token) ||
      (c->account_token[0] && !mpx_px_identifier(c->account_token)))
    return MPX_ERR_INVALID_ARG;
  char server[21], account[21];
  token_keys(c, server, account);
  /* An interrupted save must never pair a new server token with an old account.
   */
  if (c->storage.delete_blob) {
    MpxStatus st = c->storage.delete_blob(c->storage.ctx, account);
    if (st != MPX_OK && st != MPX_ERR_NOT_FOUND)
      return st;
  }
  MpxStatus st = c->storage.write_blob(
      c->storage.ctx, server, (const uint8_t *)c->token, strlen(c->token));
  if (st != MPX_OK || !c->account_token[0])
    return st;
  return c->storage.write_blob(c->storage.ctx, account,
                               (const uint8_t *)c->account_token,
                               strlen(c->account_token));
}

static MpxStatus load_credential(MpxPlexClient *c, const char *key, char *token,
                                 size_t cap) {
  size_t n;
  MpxStatus st =
      c->storage.read_blob(c->storage.ctx, key, (uint8_t *)token, cap - 1, &n);
  if (st != MPX_OK)
    return st;
  if (n >= cap || memchr(token, 0, n))
    return MPX_ERR_PARSE;
  token[n] = 0;
  return mpx_px_identifier(token) ? MPX_OK : MPX_ERR_PARSE;
}

MpxStatus mpx_plex_load_token(MpxPlexClient *c) {
  if (!c || !c->machine_id[0] || !c->storage.read_blob)
    return MPX_ERR_INVALID_ARG;
  char server[21], account[21];
  token_keys(c, server, account);
  char token[sizeof(c->token)] = {0}, acct[sizeof(c->account_token)] = {0};
  MpxStatus st = load_credential(c, server, token, sizeof(token));
  if (st != MPX_OK)
    return st;
  st = load_credential(c, account, acct, sizeof(acct));
  if (st != MPX_OK && st != MPX_ERR_NOT_FOUND)
    return st;
  memcpy(c->token, token, sizeof(token));
  memcpy(c->account_token, acct, sizeof(acct));
  return MPX_OK;
}


const char *mpx_px_account_token(const MpxPlexClient *c) {
  return c->account_token[0] ? c->account_token : c->token;
}

/* A server cannot make every picture, but says 503 only while it starts. */
static void notice_server(MpxPlexClient *c, PlexRoute route, MpxStatus st,
                          uint16_t status) {
  if (route != PMS && route != PMS_ONCE && route != ARTWORK)
    return;
  if (st == MPX_ERR_IO || st == MPX_ERR_TIMEOUT)
    c->server_away = true;
  else if (st != MPX_ERR_CANCELLED &&
           (status < 500u || status == 503u || route != ARTWORK))
    c->server_away = status >= 500u;
}

static MpxStatus request_into(MpxPlexClient *c, PlexRoute route,
                              const char *base, const char *method,
                              const char *path, const char *json, uint8_t *buf,
                              size_t cap, MpxStrSlice *body) {
  if (!c || !c->net.http_request)
    return MPX_ERR_INVALID_ARG;
  bool account = route == RESOURCES || route == SETTINGS;
  bool server = route == PMS || route == PMS_ONCE || route == ARTWORK;
  /* Recheck before PIN approval or PMS access even for a stale client. */
  if (!account && mpx_px_unsafe_server(c->auth_base_url, c->server_base_url))
    return MPX_ERR_INVALID_ARG;
  const char *token = account ? mpx_px_account_token(c) : server ? c->token : "";
  if ((account || server) && !mpx_px_identifier(token))
    return MPX_ERR_INVALID_ARG;
  char url[768], headers[640];
  int n = snprintf(url, sizeof(url), "%s%s", base, path);
  if (n < 0 || (size_t)n >= sizeof(url))
    return MPX_ERR_BUFFER_TOO_SMALL;
  char session[sizeof(c->client_id) + 40] = {0};
  if (route == SETTINGS && json)
    snprintf(session, sizeof(session), "X-Plex-Session-Identifier: %s-pin\r\n",
             c->client_id);
  n = snprintf(headers, sizeof(headers),
               "Accept: %s\r\nX-Plex-Product: %s\r\n"
               "X-Plex-Version: " MPX_VERSION "\r\nX-Plex-Platform: Web\r\n"
               "X-Plex-Device: Console\r\n"
               "X-Plex-Device-Name: Multiplex Console\r\n"
               "X-Plex-Client-Identifier: %s\r\n"
               "%s%s%s%s%s%s",
               route == ARTWORK ? "image/jpeg,image/png" : "application/json",
               route == SETTINGS ? "Plex Web" : "Multiplex", c->client_id,
               token[0] ? "X-Plex-Token: " : "", token, token[0] ? "\r\n" : "",
               json ? "Content-Type: application/json\r\n" : "", session,
               route == PMS_ONCE ? "Connection: close\r\n" : "");
  if (n < 0 || (size_t)n >= sizeof(headers))
    return MPX_ERR_BUFFER_TOO_SMALL;
  MpxHttpResponse resp = {0};
  MpxStatus st = c->net.http_request(c->net.ctx, method, url, headers,
                                     (const uint8_t *)json,
                                     json ? strlen(json) : 0, buf, cap, &resp);
  if (resp.date_unix_s != 0)
    c->date_unix_s = resp.date_unix_s;
  c->last_status = resp.status_code;
  c->last_plex = account || route == PIN;
  notice_server(c, route, st, resp.status_code);
  if (resp.status_code == 401) {
    if (route == PMS || route == PMS_ONCE)
      mpx_px_unauthorized(c);
    return MPX_ERR_UNAUTHORIZED;
  }
  if (st != MPX_OK)
    return st;
  if (resp.status_code == 404)
    return MPX_ERR_NOT_FOUND;
  if (resp.status_code < 200 || resp.status_code >= 300 ||
      (route == ARTWORK && resp.status_code != 200) || resp.body_len > cap)
    return MPX_ERR_PROTOCOL;
  if (body)
    *body = (MpxStrSlice){(const char *)buf, resp.body_len};
  return MPX_OK;
}

void mpx_plex_explain(const MpxPlexClient *c, MpxStatus st, const char *what,
                      MpxTryAgain again, char *out, size_t cap) {
  const char *who = c->last_plex ? "Plex" : "Your Plex server";
  const char *why, *next = "Try again in a moment.";
  if (st == MPX_ERR_IO || st == MPX_ERR_TIMEOUT) {
    why = "could not be reached.";
    next = "Check your connection, then try again.";
  } else if (c->last_status == 403) {
    why = "does not allow this account to do that.";
    next = c->last_plex ? "" : "The server's owner can change what it may do.";
  } else if (st == MPX_ERR_NOT_FOUND) {
    why = "no longer has this.";
    next = "It may have been moved or removed.";
  } else if (c->last_status == 429) {
    why = "is busy.";
    next = "Wait a minute, then try again.";
  } else if (st == MPX_ERR_PROTOCOL) {
    why = "ran into a problem.";
  } else {
    why = "sent an answer Multiplex could not read.";
  }
  if (again == MPX_ITSELF_TRIES)
    next = "Multiplex keeps trying.";
  snprintf(out, cap, "%s%s%s %s%s%s", what, *what ? " " : "", who, why,
           *next ? " " : "", next);
  mpx_copy_text(out, cap, out);
}

MpxStatus mpx_px_request_at(MpxPlexClient *c, PlexRoute route, const char *base,
                            const char *method, const char *path,
                            const char *json, MpxStrSlice *body) {
  if (!c)
    return MPX_ERR_INVALID_ARG;
  return request_into(c, route, base, method, path, json, c->io_buf, c->io_cap,
                      body);
}

static MpxStatus fetch_picture(MpxPlexClient *c, const char *path,
                               const char *how, uint32_t width, uint32_t height,
                               uint8_t *out_buf, size_t cap, size_t *out_len) {
  if (!out_len)
    return MPX_ERR_INVALID_ARG;
  *out_len = 0;
  if (!c || !path || !width || !height || !out_buf || !cap ||
      (*path != '/' && strncmp(path, "http://", 7) &&
       strncmp(path, "https://", 8)))
    return MPX_ERR_INVALID_ARG;
  char query[512];
  int n = snprintf(query, sizeof(query),
                   "/photo/:/transcode?width=%" PRIu32 "&height=%" PRIu32
                   "%s&url=",
                   width, height, how);
  if (n < 0 || (size_t)n >= sizeof(query))
    return MPX_ERR_BUFFER_TOO_SMALL;
  MpxStatus st = mpx_px_percent_encode(path, query + n, sizeof(query) - (size_t)n);
  if (st != MPX_OK)
    return st;
  MpxStrSlice body;
  st = request_into(c, ARTWORK, c->server_base_url, "GET", query, NULL, out_buf,
                    cap, &body);
  if (st == MPX_OK)
    *out_len = body.len;
  return st;
}

/* A picture full of detail is up to 1.5 times as long as the buffer. */
static MpxStatus fetch_jpeg(MpxPlexClient *c, const char *path, const char *how,
                            const char *smaller, uint32_t width, uint32_t height,
                            uint8_t *out_buf, size_t cap, size_t *out_len) {
  const MpxStatus st =
      fetch_picture(c, path, how, width, height, out_buf, cap, out_len);
  return st == MPX_ERR_BUFFER_TOO_SMALL
             ? fetch_picture(c, path, smaller, width, height, out_buf, cap, out_len)
             : st;
}

MpxStatus mpx_plex_fetch_artwork(MpxPlexClient *c, const char *path,
                                 MpxArtForm form, uint32_t width,
                                 uint32_t height, uint8_t *out_buf, size_t cap,
                                 size_t *out_len) {
  if (form == MPX_ART_BLURRED)
    return fetch_picture(c, path, "&minSize=1&upscale=1&format=jpg&blur=100", width,
                         height, out_buf, cap, out_len);
  if (form != MPX_ART_FILLS)
    return fetch_picture(c, path, "&upscale=1&format=png", width, height, out_buf,
                         cap, out_len);
  return fetch_jpeg(c, path, "&minSize=1&upscale=1&format=jpg",
                    "&minSize=1&upscale=1&format=jpg&quality=50", width, height,
                    out_buf, cap, out_len);
}

MpxStatus mpx_plex_fetch_photo(MpxPlexClient *c, const char *path,
                               uint32_t width, uint32_t height, uint8_t *out_buf,
                               size_t cap, size_t *out_len) {
  return fetch_jpeg(c, path, "&upscale=0&format=jpg",
                    "&upscale=0&format=jpg&quality=50", width, height, out_buf, cap,
                    out_len);
}

MpxStatus mpx_px_request(MpxPlexClient *c, PlexRoute route, const char *method,
                         const char *path, MpxStrSlice *body) {
  if (!c)
    return MPX_ERR_INVALID_ARG;
  const char *base = route == PIN || route == RESOURCES ? c->auth_base_url
                                                        : c->server_base_url;
  return mpx_px_request_at(c, route, base, method, path, NULL, body);
}

static MpxStatus identity(MpxPlexClient *c, char id[129], char version[64]) {
  MpxStrSlice body, mc;
  MpxStatus st = mpx_px_request(c, IDENTITY, "GET", "/identity", &body);
  if (st != MPX_OK)
    return st;
  MpxStrSlice cursor = body;
  while (cursor.len && strchr(" \t\r\n", *cursor.ptr)) {
    cursor.ptr++;
    cursor.len--;
  }
  if (cursor.len && *cursor.ptr == '<') {
    st = mpx_xml_next_tag(&cursor, "MediaContainer", &mc);
    if (st != MPX_OK)
      return st;
    st = mpx_xml_find_attr(mc, "machineIdentifier", id, 129);
    if (st != MPX_OK)
      return st;
    if (mpx_xml_find_attr(mc, "version", version, 64) != MPX_OK)
      version[0] = '\0';
    return MPX_OK;
  }
  mc = body;
  if (mpx_json_find_value(mc, "MediaContainer", &body) == MPX_OK)
    mc = body;
  st = mpx_px_read_id(mc, "machineIdentifier", id, 129);
  if (st != MPX_OK)
    return st;
  /* Who it is matters. How it calls its version does not. */
  if (mpx_json_find_str(mc, "version", version, 64) != MPX_OK)
    version[0] = '\0';
  return MPX_OK;
}

MpxStatus mpx_plex_check_identity(MpxPlexClient *c) {
  if (!c)
    return MPX_ERR_INVALID_ARG;
  /* An extra byte detects truncation by the XML display-string reader. */
  char id[129] = {0}, version[64] = {0};
  MpxStatus st = identity(c, id, version);
  if (st == MPX_OK && (!mpx_px_identifier(id) || strlen(id) >= sizeof(c->machine_id)))
    st = MPX_ERR_PARSE;
  if (st == MPX_ERR_UNAUTHORIZED)
    mpx_px_unauthorized(c);
  if (st != MPX_OK)
    return st;
  if (c->machine_id[0] && strcmp(c->machine_id, id))
    forget_token(c);
  memcpy(c->machine_id, id, strlen(id) + 1);
  memcpy(c->server_version, version, sizeof(version));
  return MPX_OK;
}

MpxStatus mpx_plex_confirm_server(MpxPlexClient *c) {
  if (!c || !c->machine_id[0])
    return MPX_ERR_INVALID_ARG;
  MpxPlexClient probe;
  MpxStatus st = mpx_plex_init(&probe, c->net, c->storage, c->server_base_url,
                               c->client_id, c->io_buf, c->io_cap);
  if (st != MPX_OK)
    return st;
  st = mpx_plex_check_identity(&probe);
  c->last_status = probe.last_status;
  c->last_plex = false;
  if (st != MPX_ERR_CANCELLED)
    c->server_away = st != MPX_OK;
  /* It was not told who asks, so a 401 is about something else: a router that
   * has taken over the address, say. */
  if (st == MPX_ERR_UNAUTHORIZED ||
      (st == MPX_OK && strcmp(c->machine_id, probe.machine_id)))
    return MPX_ERR_NOT_FOUND;
  if (st == MPX_OK)
    memcpy(c->server_version, probe.server_version, sizeof(c->server_version));
  return st;
}

MpxStatus mpx_px_try_server(MpxPlexClient *c, MpxStrSlice resource) {
  char id[128], token[256] = {0};
  MpxStrSlice connections;
  if (mpx_px_read_id(resource, "clientIdentifier", id, sizeof(id)) != MPX_OK ||
      mpx_json_find_list(resource, "connections", &connections) != MPX_OK)
    return MPX_ERR_NOT_FOUND;
  /* A server that says something odd must not keep the others from opening. One
   * without a token of its own takes the account's. */
  MpxStatus st = mpx_px_read_id(resource, "accessToken", token, sizeof(token));
  if (st == MPX_ERR_BUFFER_TOO_SMALL)
    return MPX_ERR_NOT_FOUND;
  bool required = false;
  (void)mpx_json_find_bool(resource, "httpsRequired", &required);
  /* Never downgrade a secure discovery endpoint to cleartext PMS. */
  required = required || !strncmp(c->auth_base_url, "https://", 8);
  bool first = true;
  for (;;) {
    MpxStrSlice connection, value;
    st = mpx_json_array_next(&connections, &first, &connection);
    if (st != MPX_OK)
      return st;
    char uri[256];
    if (mpx_json_find_value(connection, "uri", &value) != MPX_OK ||
        value.len > sizeof(uri) + 1 || memchr(value.ptr, 0, value.len) ||
        mpx_json_find_str(connection, "uri", uri, sizeof(uri)) != MPX_OK ||
        (required && strncmp(uri, "https://", 8)))
      continue;
    /* Identity probes must not overwrite the resources response. */
    uint8_t buf[2048];
    MpxPlexClient probe;
    if (mpx_plex_init(&probe, c->net, c->storage, uri, c->client_id, buf,
                      sizeof(buf)) != MPX_OK ||
        mpx_plex_check_identity(&probe) != MPX_OK ||
        strcmp(id, probe.machine_id))
      continue;
    memcpy(c->server_base_url, probe.server_base_url,
           sizeof(c->server_base_url));
    c->server_local = probe.server_local;
    (void)mpx_json_find_bool(connection, "local", &c->server_local);
    memcpy(c->machine_id, probe.machine_id, sizeof(c->machine_id));
    memcpy(c->server_version, probe.server_version, sizeof(c->server_version));
    if (!c->account_token[0])
      memcpy(c->account_token, c->token, sizeof(c->token));
    memcpy(c->token, token[0] ? token : c->account_token, sizeof(c->token));
    return MPX_OK;
  }
}

MpxStatus mpx_plex_discover_server(MpxPlexClient *c) {
  if (!c)
    return MPX_ERR_INVALID_ARG;
  MpxStrSlice resources;
  c->no_servers = false;
  MpxStatus st =
      mpx_px_request(c, RESOURCES, "GET",
              "/api/v2/resources?includeHttps=1&includeRelay=1", &resources);
  if (st != MPX_OK)
    return st;
  bool first = true, any = false;
  for (;;) {
    MpxStrSlice resource;
    st = mpx_json_array_next(&resources, &first, &resource);
    if (st != MPX_OK) {
      c->no_servers = st == MPX_ERR_NOT_FOUND && !any;
      return st;
    }
    char provides[64];
    st = mpx_json_find_str(resource, "provides", provides, sizeof(provides));
    if (st == MPX_OK && !provides_has_token(provides, "server"))
      continue;
    any = true;
    char id[sizeof(c->wanted_machine)];
    if (c->wanted_machine[0] &&
        (mpx_px_read_id(resource, "clientIdentifier", id, sizeof(id)) !=
             MPX_OK ||
         strcmp(id, c->wanted_machine)))
      continue;
    st = mpx_px_try_server(c, resource);
    if (st == MPX_OK) {
      if (mpx_json_find_str(resource, "name", c->server_name,
                            sizeof(c->server_name)) != MPX_OK ||
          !c->server_name[0])
        mpx_copy_text(c->server_name, sizeof(c->server_name), c->machine_id);
      mpx_copy_text(c->server_name, sizeof(c->server_name), c->server_name);
    }
    if (st != MPX_ERR_NOT_FOUND)
      return st;
  }
}

MpxStatus mpx_plex_pin_request(MpxPlexClient *c) {
  MpxStrSlice body;
  MpxStatus st = mpx_px_request(c, PIN, "POST", "/api/v2/pins", &body);
  if (st != MPX_OK)
    return st;
  uint64_t id;
  if (mpx_json_find_u64(body, "id", &id) != MPX_OK || !id)
    return MPX_ERR_PARSE;
  st = mpx_px_read_id(body, "code", c->pin_code, sizeof(c->pin_code));
  if (st == MPX_OK)
    c->pin_id = id;
  return st;
}

MpxStatus mpx_plex_pin_poll(MpxPlexClient *c) {
  if (!c || !c->pin_id)
    return MPX_ERR_INVALID_ARG;
  char path[48];
  snprintf(path, sizeof(path), "/api/v2/pins/%" PRIu64, c->pin_id);
  MpxStrSlice body, val;
  MpxStatus st = mpx_px_request(c, PIN, "GET", path, &body);
  if (st != MPX_OK)
    return st;
  st = mpx_json_find_value(body, "authToken", &val);
  if (st != MPX_OK)
    return st;
  if (val.len == 4 && !memcmp(val.ptr, "null", 4))
    return MPX_ERR_INCOMPLETE;
  char token[sizeof(c->token)];
  st = mpx_px_read_id(body, "authToken", token, sizeof(token));
  if (st == MPX_OK) {
    forget_token(c);
    memcpy(c->token, token, strlen(token) + 1);
  }
  return st;
}


MpxStatus mpx_px_catalog_next(CatalogCollection *arr, const char *tag,
                              MpxStrSlice *obj) {
  if (arr->xml)
    return mpx_xml_next_tag(&arr->cursor, tag, obj);
  return mpx_json_array_next(&arr->cursor, &arr->first, obj);
}

MpxStatus mpx_px_catalog_title(const CatalogCollection *arr, const char *key,
                               MpxStrSlice *obj) {
  CatalogCollection rows = *arr;
  MpxStrSlice row;
  MpxStatus found = MPX_ERR_NOT_FOUND, st;
  if (rows.xml)
    return mpx_px_catalog_next(&rows, NULL, obj);
  while ((st = mpx_px_catalog_next(&rows, NULL, &row)) == MPX_OK) {
    char id[MPX_APP_KEY_MAX * 2];
    const bool named =
        mpx_px_catalog_id(false, row, "ratingKey", id, sizeof(id)) == MPX_OK &&
        !strcmp(id, key);
    if (row.ptr[0] != '{' || (found == MPX_OK && !named))
      continue;
    *obj = row;
    found = MPX_OK;
    if (named)
      break;
  }
  return found;
}

MpxStatus mpx_px_catalog_id(bool xml, MpxStrSlice obj, const char *key,
                            char *out, size_t cap) {
  if (!xml) {
    MpxStatus st = mpx_px_read_id(obj, key, out, cap);
    if (st != MPX_ERR_PARSE)
      return st;
    /* Live TV sends some IDs as numbers. */
    uint64_t number;
    if (mpx_json_find_u64(obj, key, &number) != MPX_OK)
      return st;
    int n = snprintf(out, cap, "%" PRIu64, number);
    return n < 0 || (size_t)n >= cap ? MPX_ERR_BUFFER_TOO_SMALL : MPX_OK;
  }
  /* An extra byte detects truncation by the display-string reader. */
  char id[MPX_APP_KEY_MAX * 2 + 1];
  MpxStatus st = mpx_xml_find_attr(obj, key, id, sizeof(id));
  if (st != MPX_OK)
    return st;
  if (!mpx_px_identifier(id) || strlen(id) >= cap)
    return MPX_ERR_PARSE;
  memcpy(out, id, strlen(id) + 1);
  return MPX_OK;
}

MpxStatus mpx_px_media_container(MpxPlexClient *c, const char *path,
                                 CatalogCollection *arr, uint32_t *total) {
  MpxStrSlice body, mc;
  MpxStatus st = mpx_px_request(c, PMS, "GET", path, &body);
  if (st != MPX_OK)
    return st;
  *arr = (CatalogCollection){.first = true};
  while (body.len && *body.ptr && strchr(" \t\r\n", *body.ptr)) {
    ++body.ptr;
    --body.len;
  }
  if (body.len && *body.ptr == '<') {
    if (mpx_xml_next_tag(&body, "MediaContainer", &mc) != MPX_OK)
      return MPX_ERR_PARSE;
    if (total) {
      uint64_t n;
      if ((mpx_xml_find_attr_u64(mc, "totalSize", &n) != MPX_OK &&
           mpx_xml_find_attr_u64(mc, "size", &n) != MPX_OK) ||
          n > UINT32_MAX)
        return MPX_ERR_PARSE;
      *total = (uint32_t)n;
    }
    arr->xml = true;
    arr->cursor = body;
    return MPX_OK;
  }
  if (mpx_json_find_value(body, "MediaContainer", &mc) != MPX_OK)
    return MPX_ERR_PARSE;
  if (total) {
    uint64_t n;
    if ((mpx_json_find_u64_or_string(mc, "totalSize", &n) != MPX_OK &&
         mpx_json_find_u64_or_string(mc, "size", &n) != MPX_OK) ||
        n > UINT32_MAX)
      return MPX_ERR_PARSE;
    *total = (uint32_t)n;
  }
  arr->cursor = mc;
  return MPX_OK;
}

MpxStatus mpx_px_collection(MpxPlexClient *c, const char *path,
                            const char *name, CatalogCollection *arr,
                            uint32_t *total) {
  MpxStatus st = mpx_px_media_container(c, path, arr, total);
  if (st != MPX_OK || arr->xml)
    return st;
  MpxStrSlice mc = arr->cursor;
  st = mpx_json_find_list(mc, name, &arr->cursor);
  if (st == MPX_ERR_NOT_FOUND) {
    uint64_t size;
    if (mpx_json_find_u64(mc, "size", &size) != MPX_OK || size)
      return MPX_ERR_PARSE;
    arr->cursor = mpx_slice_from_cstr("[]");
    return MPX_OK;
  }
  return st;
}

/* Caller reserves six bytes per input byte for JSON control escapes. */
char *mpx_px_escape_json(char *out, const char *value) {
  for (; *value; value++) {
    unsigned char ch = (unsigned char)*value;
    if (ch < 32) {
      snprintf(out, 7, "\\u%04x", (unsigned)ch);
      out += 6;
    } else {
      if (ch == '"' || ch == '\\')
        *out++ = '\\';
      *out++ = *value;
    }
  }
  return out;
}

static MpxStatus history_request(MpxPlexClient *c, const char *key,
                                 const char *method, const char *prefix) {
  if (!mpx_px_identifier(key))
    return MPX_ERR_INVALID_ARG;
  char path[128];
  int n = snprintf(path, sizeof(path), "%s%s", prefix, key);
  if (n < 0 || (size_t)n >= sizeof(path))
    return MPX_ERR_BUFFER_TOO_SMALL;
  /* A second scrobble would count a second view. */
  return mpx_px_request(c, PMS_ONCE, method, path, NULL);
}

MpxStatus mpx_plex_remove_from_continue_watching(MpxPlexClient *c,
                                                 const char *key) {
  return history_request(c, key, "PUT",
                         "/actions/removeFromContinueWatching?ratingKey=");
}

MpxStatus mpx_plex_scrobble(MpxPlexClient *c, const char *key) {
  return history_request(
      c, key, "GET", "/:/scrobble?identifier=com.plexapp.plugins.library&key=");
}

MpxStatus mpx_plex_unscrobble(MpxPlexClient *c, const char *key) {
  return history_request(
      c, key, "GET",
      "/:/unscrobble?identifier=com.plexapp.plugins.library&key=");
}

bool mpx_px_path_id(const char *key) {
  return mpx_px_identifier(key) && strcmp(key, ".") && strcmp(key, "..");
}

MpxStatus mpx_plex_open_stream(MpxPlexClient *c, MpxMediaHal *media,
                               const MpxPlexStream *stream) {
  if (!c || !media || !media->open_stream || !media->play || !stream ||
      !stream->path || !mpx_px_identifier(c->token) ||
      mpx_px_unsafe_server(c->auth_base_url, c->server_base_url))
    return MPX_ERR_INVALID_ARG;
  char url[MPX_HLS_URI_MAX];
  /* What the smallest console has room for, and as good as it gets. */
  enum { MUSIC_KBPS = 256 };
  MpxStatus st =
      stream->kind == MPX_MEDIA_MUSIC
          ? mpx_hls_build_music_url(c->server_base_url, stream->path,
                                    c->client_id, c->token, MUSIC_KBPS, url,
                                    sizeof(url))
          : mpx_hls_build_plex_url(c->server_base_url, stream->path,
                                   c->client_id, c->token, stream->kbps,
                                   stream->w, stream->h, stream->burn_subtitles,
                                   url, sizeof(url));
  if (st != MPX_OK)
    return st;
  if (stream->start_ms) {
    size_t len = strlen(url);
    int n = snprintf(url + len, sizeof(url) - len, "&offset=%" PRIu64 ".%03u",
                     stream->start_ms / 1000,
                     (unsigned)(stream->start_ms % 1000));
    if (n < 0 || (size_t)n >= sizeof(url) - len)
      return MPX_ERR_BUFFER_TOO_SMALL;
  }
  st = media->open_stream(media->ctx, stream->kind, url, stream->start_ms);
  if (st == MPX_ERR_UNAUTHORIZED)
    mpx_px_unauthorized(c);
  return st == MPX_OK ? media->play(media->ctx) : st;
}

MpxStatus mpx_plex_start_playback(MpxPlexClient *c, MpxMediaHal *media,
                                  const char *key, MpxMediaKind kind,
                                  uint64_t start) {
  if (!mpx_px_identifier(key))
    return MPX_ERR_INVALID_ARG;
  char path[96];
  int n = snprintf(path, sizeof(path), "/library/metadata/%s", key);
  if (n < 0 || (size_t)n >= sizeof(path))
    return MPX_ERR_BUFFER_TOO_SMALL;
  const MpxPlexStream stream = {.path = path,
                                .kind = kind,
                                .start_ms = start,
                                .kbps = 4000,
                                .w = 1280,
                                .h = 720};
  return mpx_plex_open_stream(c, media, &stream);
}

MpxStatus mpx_plex_report_timeline(MpxPlexClient *c, const char *key,
                                   const char *state, uint64_t pos,
                                   uint64_t duration) {
  if (!c || !mpx_px_identifier(key) || !state || !duration || !mpx_px_identifier(c->token) ||
      (strcmp(state, "playing") && strcmp(state, "paused") &&
       strcmp(state, "stopped")))
    return MPX_ERR_INVALID_ARG;
  char path[256];
  int n = snprintf(path, sizeof(path),
                   "/:/timeline?ratingKey=%s&state=%s&time=%" PRIu64
                   "&duration=%" PRIu64,
                   key, state, pos, duration);
  if (n < 0 || (size_t)n >= sizeof(path))
    return MPX_ERR_BUFFER_TOO_SMALL;
  /* The server counts a view by where a title stopped. Said twice, it may count
   * two. */
  return mpx_px_request(c, strcmp(state, "stopped") ? PMS : PMS_ONCE, "GET", path,
                        NULL);
}

static const char library_provider[] = "/com.plexapp.plugins.library";

MpxStatus mpx_plex_build_source_uri(const char *machine_id, const char *key,
                                    char *out, size_t cap) {
  if (!mpx_px_identifier(machine_id) || !mpx_px_identifier(key) || !out || !cap)
    return MPX_ERR_INVALID_ARG;
  int n = snprintf(out, cap, "server://%s%s/library/metadata/%s", machine_id,
                   library_provider, key);
  return n < 0 || (size_t)n >= cap ? MPX_ERR_BUFFER_TOO_SMALL : MPX_OK;
}

static const char *source_key(const char *path) {
  if (!strncmp(path, library_provider, sizeof(library_provider) - 1) &&
      path[sizeof(library_provider) - 1] == '/')
    path += sizeof(library_provider) - 1;
  return path[1] && path[1] != '/' && path[1] != '\\' ? path : NULL;
}

bool mpx_plex_source_uri_matches(const char *a, const char *b) {
  if (!a || !b || strncmp(a, "server://", 9) || strncmp(b, "server://", 9))
    return false;
  const char *pa = strchr(a + 9, '/'), *pb = strchr(b + 9, '/');
  if (!pa || !pb || pa == a + 9 || pa - a != pb - b ||
      memcmp(a, b, (size_t)(pa - a)))
    return false;
  const char *ka = source_key(pa), *kb = source_key(pb);
  return ka && kb && !strcmp(ka, kb);
}

static MpxStatus request_rooms(MpxPlexClient *c, const char *together,
                               const char *method, const char *json,
                               MpxStrSlice *body) {
  char base[256];
  MpxStatus st = endpoint(together, false, base);
  if (st != MPX_OK)
    return st;
  return mpx_px_request_at(c, RESOURCES, base, method, "/rooms", json, body);
}

static MpxStatus room_value(MpxStrSlice obj, const char *key,
                            MpxStrSlice *val) {
  MpxStatus st = mpx_json_find_value(obj, key, val);
  if (st == MPX_OK && val->len == 4 && !memcmp(val->ptr, "null", 4))
    return MPX_ERR_NOT_FOUND;
  return st;
}

/* Never match or trust a truncated source URI, URL or hostname. What is no text
 * is as good as missing. */
static MpxStatus room_string(MpxStrSlice obj, const char *key, char *out,
                             size_t cap) {
  MpxStrSlice val;
  MpxStatus st = room_value(obj, key, &val);
  if (st == MPX_ERR_NOT_FOUND || (st == MPX_OK && val.ptr[0] != '"'))
    return MPX_OK;
  if (st != MPX_OK || memchr(val.ptr, 0, val.len))
    return MPX_ERR_PARSE;
  if (val.len > cap + 1)
    return MPX_ERR_BUFFER_TOO_SMALL;
  return mpx_json_find_str(obj, key, out, cap);
}

static MpxStatus room_endpoint(MpxStrSlice obj, MpxPlexRoom *room) {
  char *url = room->syncplay_url;
  size_t cap = sizeof(room->syncplay_url);
  MpxStatus st = room_string(obj, "syncplayUrl", url, cap);
  if (st != MPX_OK)
    return st;
  MpxUrlParts parts;
  if (*url)
    return parse_origin(url, &parts) && !strchr(parts.host, '_')
               ? MPX_OK
               : MPX_ERR_PARSE;
  char host[256] = {0};
  st = room_string(obj, "syncplayHost", host, sizeof(host));
  if (st != MPX_OK || !host[0])
    return st;
  if (host[strspn(
          host,
          "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-")])
    return MPX_ERR_PARSE;
  uint64_t port;
  if (mpx_json_find_u64_or_string(obj, "syncplayPort", &port) != MPX_OK ||
      !port || port > UINT16_MAX)
    port = 443;
  int n = port == 443 ? snprintf(url, cap, "https://%s", host)
                      : snprintf(url, cap, "https://%s:%" PRIu64, host, port);
  if (n < 0 || (size_t)n >= cap)
    return MPX_ERR_BUFFER_TOO_SMALL;
  return parse_origin(url, &parts) ? MPX_OK : MPX_ERR_PARSE;
}

static MpxStatus read_room(MpxStrSlice obj, MpxPlexRoom *out) {
  MpxPlexRoom room = {0};
  MpxStatus st = mpx_px_read_id(obj, "code", room.code, sizeof(room.code));
  if (st == MPX_ERR_NOT_FOUND)
    st = mpx_px_read_id(obj, "id", room.code, sizeof(room.code));
  if (st != MPX_OK)
    return st == MPX_ERR_NOT_FOUND ? MPX_ERR_PARSE : st;
  (void)mpx_json_find_str(obj, "title", room.title, sizeof(room.title));
  st = room_string(obj, "sourceUri", room.source_uri, sizeof(room.source_uri));
  if (st == MPX_OK)
    st = room_endpoint(obj, &room);
  if (st != MPX_OK)
    return st;
  MpxStrSlice users_arr;
  if (room_value(obj, "users", &users_arr) == MPX_OK && users_arr.len >= 2 &&
      users_arr.ptr[0] == '[') {
    bool ufirst = true;
    MpxStrSlice uobj;
    while (room.user_count < MPX_APP_ROOM_USERS &&
           mpx_json_array_next(&users_arr, &ufirst, &uobj) == MPX_OK) {
      MpxPlexRoomUser u = {0};
      (void)mpx_json_find_u64_or_string(uobj, "id", &u.plex_user_id);
      (void)mpx_json_find_str(uobj, "username", u.username, sizeof(u.username));
      if (mpx_json_find_str(uobj, "title", u.display_name,
                            sizeof(u.display_name)) != MPX_OK ||
          !u.display_name[0]) {
        if (mpx_json_find_str(uobj, "friendlyName", u.display_name,
                              sizeof(u.display_name)) != MPX_OK ||
            !u.display_name[0]) {
          mpx_copy_text(u.display_name, sizeof(u.display_name), u.username);
        }
      }
      /* Whoever has no name that can be shown is in the room all the same. */
      if (!u.display_name[0] && u.plex_user_id)
        mpx_copy_text(u.display_name, sizeof(u.display_name), "Someone");
      if (!u.username[0])
        mpx_copy_text(u.username, sizeof(u.username), u.display_name);
      if (u.display_name[0])
        room.users[room.user_count++] = u;
    }
  }
  (void)mpx_json_find_u64_or_string(obj, "createdBy", &room.created_by);
  (void)mpx_json_find_u64_or_string(obj, "startsAt", &room.starts_at);
  *out = room;
  return MPX_OK;
}

/* A room everybody else has left. Plex keeps listing it to the last one in it
 * until they leave too, or it expires. In one that somebody else made there is
 * nothing to join any more. */
static bool abandoned(const MpxPlexClient *c, const MpxPlexRoom *room) {
  if (!c->account_id || !room->created_by || room->created_by == c->account_id)
    return false;
  for (size_t i = 0; i < room->user_count; ++i)
    if (room->users[i].plex_user_id != c->account_id)
      return false;
  return true;
}

uint64_t mpx_plex_room_host(const MpxPlexRoom *room) {
  if (!room)
    return 0;
  /* The emulator names no creator and lists the host first. */
  return room->created_by        ? room->created_by
         : room->user_count > 0u ? room->users[0].plex_user_id
                                 : 0u;
}

void mpx_plex_apply_room_users(const MpxPlexRoom *room, MpxApp *app,
                               const char *local_device_id,
                               uint64_t account_id) {
  if (!app)
    return;
  memset(app->seats, 0, sizeof(app->seats));
  app->seat_count = 0u;
  app->local_seat_index = 0u;
  bool found_local = false;
  if (room) {
    for (size_t i = 0; i < room->user_count && app->seat_count < 8u; ++i) {
      const MpxPlexRoomUser *u = &room->users[i];
      MpxRoomSeat *seat = &app->seats[app->seat_count];
      seat->participant.plex_user_id = u->plex_user_id;
      mpx_copy_text(seat->participant.device_id,
                   sizeof(seat->participant.device_id),
                   u->username[0] ? u->username : u->display_name);
      seat->participant.can_create_room = (i == 0);
      mpx_copy_text(seat->display_name, sizeof(seat->display_name),
                   u->display_name[0] ? u->display_name : u->username);
      seat->ready = false;
      if (local_device_id && local_device_id[0] &&
          ((account_id != 0u && u->plex_user_id == account_id) ||
           !strcmp(seat->participant.device_id, local_device_id) ||
           !strcmp(seat->display_name, local_device_id))) {
        app->local_seat_index = app->seat_count;
        seat->participant.is_present = true; /* The room names the others. */
        found_local = true;
      }
      app->seat_count++;
    }
  }
  if (!found_local && local_device_id && local_device_id[0] &&
      app->seat_count < 8u) {
    MpxRoomSeat *seat = &app->seats[app->seat_count];
    mpx_copy_text(seat->participant.device_id,
                 sizeof(seat->participant.device_id), local_device_id);
    seat->participant.plex_user_id = account_id;
    mpx_copy_text(seat->display_name, sizeof(seat->display_name),
                 app->profile_name[0] ? app->profile_name : "You");
    seat->participant.can_create_room = (app->seat_count == 0u);
    seat->participant.is_present = true;
    seat->ready = false;
    app->local_seat_index = app->seat_count;
    app->seat_count++;
  }
}

MpxStatus mpx_plex_leave_room(MpxPlexClient *c, const char *together,
                              const char *room_code) {
  if (!c || !together || !mpx_px_identifier(room_code))
    return MPX_ERR_INVALID_ARG;
  char base[256];
  MpxStatus st = endpoint(together, false, base);
  if (st != MPX_OK)
    return st;
  char path[128];
  int n = snprintf(path, sizeof(path), "/rooms/%s", room_code);
  if (n < 0 || (size_t)n >= sizeof(path))
    return MPX_ERR_BUFFER_TOO_SMALL;
  c->last_status = 0u;
  st = mpx_px_request_at(c, RESOURCES, base, "DELETE", path, NULL, NULL);
  return c->last_status == 403u || c->last_status == 404u ? MPX_OK : st;
}

static MpxStatus request_room(MpxPlexClient *c, const char *together,
                              const char *room_code, MpxStrSlice *body) {
  if (!c || !together || !mpx_px_identifier(room_code))
    return MPX_ERR_INVALID_ARG;
  char base[256], path[128];
  MpxStatus st = endpoint(together, false, base);
  if (st != MPX_OK)
    return st;
  int n = snprintf(path, sizeof(path), "/rooms/%s", room_code);
  if (n < 0 || (size_t)n >= sizeof(path))
    return MPX_ERR_BUFFER_TOO_SMALL;
  return mpx_px_request_at(c, RESOURCES, base, "GET", path, NULL, body);
}

MpxStatus mpx_plex_load_room(MpxPlexClient *c, const char *together,
                             const char *room_code, MpxPlexRoom *room) {
  MpxStrSlice body;
  if (!room)
    return MPX_ERR_INVALID_ARG;
  MpxStatus st = request_room(c, together, room_code, &body);
  return st == MPX_OK ? read_room(body, room) : st;
}

MpxStatus mpx_plex_room_members(MpxPlexClient *c, const char *together,
                                const char *room_code, uint64_t *ids,
                                size_t capacity, size_t *count) {
  MpxStrSlice body, users, user;
  if (!ids || !count)
    return MPX_ERR_INVALID_ARG;
  *count = 0u;
  MpxStatus st = request_room(c, together, room_code, &body);
  if (st == MPX_OK)
    st = mpx_json_find_list(body, "users", &users);
  bool first = true;
  while (st == MPX_OK && *count < capacity &&
         mpx_json_array_next(&users, &first, &user) == MPX_OK)
    if (mpx_json_find_u64_or_string(user, "id", &ids[*count]) == MPX_OK &&
        ids[*count])
      ++*count;
  return st;
}

static MpxStatus list_rooms(MpxPlexClient *c, const char *together,
                            const char *source, MpxPlexRoom *rooms,
                            size_t capacity, size_t *out_count) {
  if (!rooms || !capacity || !out_count)
    return MPX_ERR_INVALID_ARG;
  MpxStrSlice body, arr;
  MpxStatus st = request_rooms(c, together, "GET", NULL, &body);
  if (st != MPX_OK)
    return st;
  if (mpx_json_find_list(body, "rooms", &arr) != MPX_OK)
    return MPX_ERR_PARSE;
  bool first = true;
  size_t count = 0;
  while (count < capacity) {
    MpxStrSlice obj;
    st = mpx_json_array_next(&arr, &first, &obj);
    if (st == MPX_ERR_NOT_FOUND)
      break;
    if (st != MPX_OK)
      return st;
    MpxPlexRoom room;
    if (read_room(obj, &room) == MPX_OK && !abandoned(c, &room) &&
        (!source || mpx_plex_source_uri_matches(source, room.source_uri)))
      rooms[count++] = room;
  }
  *out_count = count;
  return MPX_OK;
}

MpxStatus mpx_plex_list_rooms(MpxPlexClient *c, const char *together,
                              MpxPlexRoom *rooms, size_t capacity,
                              size_t *out_count) {
  return list_rooms(c, together, NULL, rooms, capacity, out_count);
}

MpxStatus mpx_plex_discover_room_for_media(MpxPlexClient *c,
                                           const char *together,
                                           const char *source,
                                           MpxPlexRoom *room) {
  size_t count;
  MpxStatus st = list_rooms(c, together, source, room, 1, &count);
  return st == MPX_OK && !count ? MPX_ERR_NOT_FOUND : st;
}

MpxStatus mpx_plex_discover_room(MpxPlexClient *c, const char *together,
                                 MpxPlexRoom *room) {
  return mpx_plex_discover_room_for_media(c, together, NULL, room);
}

/* ---- The room of the next episode ----------------------------------------- */

/* By age, and within one second by id: the same for every seat that looks. */
static bool goes_first(const MpxPlexRoom *a, const MpxPlexRoom *b) {
  return a->starts_at != b->starts_at ? a->starts_at < b->starts_at
                                      : strcmp(a->code, b->code) < 0;
}

static bool met(const MpxPlexRoom *current, uint64_t account, uint64_t who) {
  bool found = who && (who == account || who == mpx_plex_room_host(current));
  for (size_t i = 0; !found && who && i < current->user_count; ++i)
    found = current->users[i].plex_user_id == who;
  return found;
}

static void add_twin(MpxPlexNextRoom *next, const char *code) {
  if (next->twin_count < MPX_PLEX_MAX_TWINS)
    mpx_copy_text(next->twins[next->twin_count++], MPX_APP_ROOM_CODE_MAX, code);
}

void mpx_plex_consider_room(MpxPlexNextRoom *next, const MpxPlexRoom *room,
                            const MpxPlexRoom *current, const char *source,
                            uint64_t account) {
  if (!strcmp(room->code, current->code) ||
      !mpx_plex_source_uri_matches(source, room->source_uri) ||
      (room->starts_at && current->starts_at &&
       room->starts_at < current->starts_at))
    return;
  /* Whoever was invited after this seat opened the room is not known here, but
   * makes rooms too. */
  const bool known = met(current, account, mpx_plex_room_host(room));
  const bool first = !next->found || (known && !next->known) ||
                     (known == next->known && goes_first(room, &next->room));
  if (first && next->found && next->known)
    add_twin(next, next->room.code);
  if (!first && known)
    add_twin(next, room->code);
  if (!first)
    return;
  next->found = true;
  next->known = known;
  next->room = *room;
}

MpxStatus mpx_plex_find_next_room(MpxPlexClient *c, const char *together,
                                  const MpxPlexRoom *current,
                                  const char *source, MpxPlexNextRoom *next) {
  if (!c || !current || !source || !next)
    return MPX_ERR_INVALID_ARG;
  *next = (MpxPlexNextRoom){0};
  MpxStrSlice body, rooms, obj;
  MpxStatus st = request_rooms(c, together, "GET", NULL, &body);
  if (st != MPX_OK)
    return st;
  if (mpx_json_find_list(body, "rooms", &rooms) != MPX_OK)
    return MPX_ERR_PARSE;
  bool first = true;
  while ((st = mpx_json_array_next(&rooms, &first, &obj)) == MPX_OK) {
    MpxPlexRoom room;
    if (read_room(obj, &room) == MPX_OK && !abandoned(c, &room))
      mpx_plex_consider_room(next, &room, current, source, c->account_id);
  }
  return st == MPX_ERR_NOT_FOUND ? MPX_OK : st;
}

MpxStatus mpx_plex_create_room_for_media(MpxPlexClient *c, const char *together,
                                         const char *title, const char *source,
                                         MpxPlexRoom *room) {
  return mpx_plex_create_room_with(c, together, title, source, NULL, 0u, room);
}

MpxStatus mpx_plex_create_room_with(MpxPlexClient *c, const char *together,
                                    const char *title, const char *source,
                                    const uint64_t *users, size_t user_count,
                                    MpxPlexRoom *room) {
  if (!room)
    return MPX_ERR_INVALID_ARG;
  static const char prefix[] = "{\"title\":\"",
                    middle[] = "\",\"sourceUri\":\"";
  enum { USER_MAX = 21 }; /* The digits of an account and a comma. */
  char json[sizeof(prefix) + sizeof(middle) + sizeof("\",\"users\":[]}") +
            6 * (sizeof(room->title) + sizeof(room->source_uri)) +
            MPX_PLEX_MAX_INVITED * USER_MAX];
  if (user_count > MPX_PLEX_MAX_INVITED)
    user_count = MPX_PLEX_MAX_INVITED;
  bool media = (title && *title) || (source && *source);
  if (media) {
    if (!title || !source)
      return MPX_ERR_INVALID_ARG;
    if (strlen(title) >= sizeof(room->title) ||
        strlen(source) >= sizeof(room->source_uri))
      return MPX_ERR_BUFFER_TOO_SMALL;
    memcpy(json, prefix, sizeof(prefix) - 1);
    char *p = mpx_px_escape_json(json + sizeof(prefix) - 1, title);
    memcpy(p, middle, sizeof(middle) - 1);
    p = mpx_px_escape_json(p + sizeof(middle) - 1, source);
    p += sprintf(p, "\"%s", users ? ",\"users\":[" : "");
    for (size_t i = 0; users && i < user_count; ++i)
      p += sprintf(p, "%s%" PRIu64, i ? "," : "", users[i]);
    (void)sprintf(p, "%s}", users ? "]" : "");
  }
  MpxStrSlice body;
  MpxStatus st = request_rooms(c, together, "POST", media ? json : NULL, &body);
  return st == MPX_OK ? read_room(body, room) : st;
}

MpxStatus mpx_plex_create_room(MpxPlexClient *c, const char *together,
                               MpxPlexRoom *room) {
  return mpx_plex_create_room_for_media(c, together, NULL, NULL, room);
}

void mpx_plex_ws_set_liveness(MpxPlexClient *c, uint32_t idle_ping_ms,
                              uint32_t pong_timeout_ms) {
  if (!c)
    return;
  c->ws_idle_ping_ms = idle_ping_ms;
  c->ws_pong_timeout_ms = pong_timeout_ms;
  c->ws_ping_sent_ms = 0;
}

MpxStatus mpx_plex_ws_close(MpxPlexClient *c) {
  if (!c || !c->ws_connected || !c->net.ws_close)
    return MPX_ERR_INVALID_ARG;
  MpxStatus st = c->net.ws_close(c->net.ctx, c->ws_handle);
  c->ws_connected = false;
  c->ws_ping_sent_ms = 0;
  return st;
}

static MpxStatus send_json(MpxPlexClient *c, const char *json, size_t len) {
  MpxStatus st =
      c->net.ws_send(c->net.ctx, c->ws_handle, (const uint8_t *)json, len);
  if (st != MPX_OK)
    mpx_plex_ws_close(c);
  return st;
}

MpxStatus mpx_plex_ws_connect_for_media(MpxPlexClient *c, const char *room,
                                        const char *source_uri) {
  if (!c || c->ws_connected || !mpx_px_identifier(room) || !mpx_px_identifier(c->token) ||
      !c->net.ws_connect || !c->net.ws_send || !c->net.ws_close ||
      !c->net.ws_poll)
    return MPX_ERR_INVALID_ARG;
  if (source_uri && strlen(source_uri) >= sizeof(c->ws_source_uri))
    return MPX_ERR_BUFFER_TOO_SMALL;
  char url[560], hello[384], name[192];
  const char *base = c->syncplay_base_url;
  MpxUrlParts target, auth;
  if (!parse_origin(base, &target) || !parse_origin(c->auth_base_url, &auth))
    return MPX_ERR_INVALID_ARG;
  bool plex = plex_tv(target.host) || syncplay_host(target.host);
  if (auth.tls && plex_tv(auth.host) &&
      (!target.tls || !plex || strchr(target.host, '_')))
    return MPX_ERR_PROTOCOL;
  size_t prefix = target.websocket ? 2 : 4;
  int n = snprintf(url, sizeof(url), "ws%s/ws%s%s", base + prefix,
                   plex ? "" : "?X-Plex-Token=", plex ? "" : mpx_px_account_token(c));
  if (n < 0 || (size_t)n >= sizeof(url))
    return MPX_ERR_BUFFER_TOO_SMALL;
  /* As Plex apps do, so others can tell who joined and from what. */
  if (c->account_id)
    n = snprintf(name, sizeof(name),
                 "{\\\"userID\\\":\\\"%" PRIu64
                 "\\\",\\\"deviceIdentifier\\\":\\\"%s\\\","
                 "\\\"deviceName\\\":\\\"Multiplex\\\"}",
                 c->account_id, c->client_id);
  else
    n = snprintf(name, sizeof(name), "%s", c->client_id);
  if (n < 0 || (size_t)n >= sizeof(name))
    return MPX_ERR_BUFFER_TOO_SMALL;
  n = snprintf(hello, sizeof(hello),
               "{\"Hello\":{\"version\":\"1.6.4\",\"username\":\"%s\",\"room\":"
               "{\"name\":\"%s\"}}}",
               name, room);
  if (n < 0 || (size_t)n >= sizeof(hello))
    return MPX_ERR_BUFFER_TOO_SMALL;
  MpxStatus st = c->net.ws_connect(c->net.ctx, url, &c->ws_handle);
  if (st != MPX_OK)
    return st;
  c->ws_connected = true;
  c->ws_last_command = 0;
  c->ws_clock_started = false;
  c->ws_last_rx_ms = c->ws_ping_sent_ms = 0;
  c->ws_has_local_position = c->ws_stamp_pending = false;
  c->ws_average_ms = 0.0;
  c->ws_name[0] = '\0';
  c->ws_link_count = 0u;
  c->ws_listed = c->ws_crowded = false;
  c->ws_round_trip_ms = c->ws_forward_ms = 0;
  mpx_copy_text(c->ws_room, sizeof(c->ws_room), room);
  mpx_copy_text(c->ws_source_uri, sizeof(c->ws_source_uri),
               source_uri ? source_uri : "");
  st = send_json(c, hello, (size_t)n);
  if (st != MPX_OK)
    return st;
  if (c->ws_source_uri[0] != '\0') {
    static const char file_prefix[] = "{\"Set\":{\"file\":{\"name\":\"";
    static const char file_suffix[] = "\"}}}";
    char set_file[sizeof(file_prefix) + sizeof(file_suffix) +
                  6 * sizeof(c->ws_source_uri)];
    memcpy(set_file, file_prefix, sizeof(file_prefix) - 1);
    char *p = mpx_px_escape_json(set_file + sizeof(file_prefix) - 1, c->ws_source_uri);
    memcpy(p, file_suffix, sizeof(file_suffix));
    st = send_json(c, set_file, (size_t)(p - set_file) + sizeof(file_suffix) - 1);
    if (st != MPX_OK)
      return st;
  }
  static const char list_frame[] = "{\"List\":{}}";
  return send_json(c, list_frame, sizeof(list_frame) - 1);
}

MpxStatus mpx_plex_ws_connect(MpxPlexClient *c, const char *room) {
  return mpx_plex_ws_connect_for_media(c, room, NULL);
}

MpxStatus mpx_plex_ws_send_ready(MpxPlexClient *c, bool is_ready) {
  if (!c || !c->ws_connected)
    return MPX_ERR_INVALID_ARG;
  char json[64];
  int n = snprintf(json, sizeof(json), "{\"Set\":{\"ready\":{\"isReady\":%s}}}",
                   is_ready ? "true" : "false");
  if (n < 0 || (size_t)n >= sizeof(json))
    return MPX_ERR_BUFFER_TOO_SMALL;
  return send_json(c, json, (size_t)n);
}

MpxStatus mpx_plex_ws_send_state(MpxPlexClient *c, uint64_t command,
                                 uint64_t pos, bool paused) {
  return mpx_plex_ws_send_state_ex(c, command, pos, paused, true, 0u);
}

MpxStatus mpx_plex_ws_send_state_ex(MpxPlexClient *c, uint64_t command,
                                    uint64_t pos, bool paused, bool do_seek,
                                    uint64_t now_ms) {
  if (!c || !c->ws_connected)
    return MPX_ERR_INVALID_ARG;
  /* Live Plex SyncPlay rejects non-standard commandId inside State; keep
   * commandId strictly for local emulator hosts. */
  char json[256];
  int n = 0;
  if (is_live_syncplay_client(c)) {
    n = snprintf(json, sizeof(json),
                 "{\"State\":{\"playstate\":{\"paused\":%s,\"position\":%" PRIu64
                 ".%03u,\"doSeek\":%s}"
                 ",\"ignoringOnTheFly\":{\"client\":%" PRIu64 "}"
                 ",\"ping\":{\"clientLatencyCalculation\":%" PRIu64 ".%03u}}}",
                 paused ? "true" : "false", pos / 1000, (unsigned)(pos % 1000),
                 do_seek ? "true" : "false", command, now_ms / 1000,
                 (unsigned)(now_ms % 1000));
  } else {
    n = snprintf(json, sizeof(json),
                 "{\"State\":{\"commandId\":%" PRIu64
                 ",\"playstate\":{\"paused\":%s,\"position\":%" PRIu64
                 ".%03u,\"doSeek\":%s}"
                 ",\"ignoringOnTheFly\":{\"client\":%" PRIu64 "}"
                 ",\"ping\":{\"clientLatencyCalculation\":%" PRIu64 ".%03u}}}",
                 command, paused ? "true" : "false", pos / 1000,
                 (unsigned)(pos % 1000), do_seek ? "true" : "false", command,
                 now_ms / 1000, (unsigned)(now_ms % 1000));
  }
  if (n < 0 || (size_t)n >= sizeof(json))
    return MPX_ERR_BUFFER_TOO_SMALL;
  MpxStatus st = send_json(c, json, (size_t)n);
  if (st == MPX_OK) {
    c->ws_last_command = command;
    c->ws_stamp_pending = true;
  }
  return st;
}

/* Decode JSON seconds without strtod, so position never depends on locale.
 * Servers print a double just off zero as 9.5e-07 or -0.0. */
static MpxStatus milliseconds(MpxStrSlice value, uint64_t *out) {
  size_t i = 0;
  bool negative = i < value.len && value.ptr[i] == '-';
  i += negative;
  uint64_t n = 0;
  int32_t scale = 3; /* n * 10^scale is the time in milliseconds. */
  bool digits = false, fraction = false;
  for (; i < value.len; i++) {
    char ch = value.ptr[i];
    if (ch == '.' && !fraction) {
      if (!digits || i + 1 == value.len)
        return MPX_ERR_PARSE;
      fraction = true;
      continue;
    }
    if (ch < '0' || ch > '9')
      break;
    digits = true;
    unsigned d = (unsigned)(ch - '0');
    if (n > (UINT64_MAX - d) / 10) {
      if (!fraction)
        return MPX_ERR_PARSE;
      continue; /* Past the precision of a double. */
    }
    n = n * 10 + d;
    scale -= fraction;
  }
  if (!digits)
    return MPX_ERR_PARSE;
  if (i < value.len) {
    if (value.ptr[i] != 'e' && value.ptr[i] != 'E')
      return MPX_ERR_PARSE;
    i++;
    bool down = i < value.len && value.ptr[i] == '-';
    i += i < value.len && (value.ptr[i] == '-' || value.ptr[i] == '+');
    int32_t exponent = 0;
    if (i == value.len)
      return MPX_ERR_PARSE;
    for (; i < value.len; i++) {
      if (value.ptr[i] < '0' || value.ptr[i] > '9')
        return MPX_ERR_PARSE;
      if (exponent < 1000)
        exponent = exponent * 10 + (value.ptr[i] - '0');
    }
    scale += down ? -exponent : exponent;
  }
  for (; scale < 0 && n; scale++)
    n /= 10;
  for (; scale > 0 && n; scale--) {
    if (n > UINT64_MAX / 10)
      return MPX_ERR_PARSE;
    n *= 10;
  }
  *out = negative ? 0 : n;
  return MPX_OK;
}

/* Plex apps join as {"userID","deviceIdentifier","deviceName"}; anything else
 * is a plain name. */
static bool plex_name(const char *username, uint64_t *id, char *device,
                      size_t cap) {
  if (username[0] != '{')
    return false;
  MpxStrSlice json = mpx_slice_from_cstr(username);
  if (mpx_json_find_str(json, "deviceIdentifier", device, cap) != MPX_OK)
    device[0] = '\0';
  return mpx_json_find_u64_or_string(json, "userID", id) == MPX_OK && *id != 0u;
}

uint64_t mpx_plex_seat_account(const char *name) {
  uint64_t id = 0;
  char device[MPX_PLEX_WS_NAME_MAX];
  return name && plex_name(name, &id, device, sizeof(device)) ? id : 0u;
}

void mpx_plex_ws_seats(const MpxPlexClient *c, const MpxPlexRoom *room,
                       MpxNextSeats *out) {
  *out = (MpxNextSeats){.own = c->ws_name, .host = mpx_plex_room_host(room)};
  for (size_t i = 0; i < c->ws_link_count && i < MPX_NEXT_SEATS; ++i) {
    out->names[out->count] = c->ws_links[i].name;
    out->ready[out->count++] = c->ws_links[i].ready;
  }
}

MpxRoomPicture mpx_plex_ws_picture(const MpxPlexClient *c, bool has_picture) {
  if (!c->ws_connected || !c->ws_listed)
    return MPX_ROOM_UNKNOWN;
  bool somebody = has_picture || c->ws_crowded;
  for (size_t i = 0; i < c->ws_link_count; ++i)
    somebody = somebody || (strcmp(c->ws_links[i].name, c->ws_name) != 0 &&
                            !c->ws_links[i].waits);
  return somebody ? MPX_ROOM_SOMEBODY : MPX_ROOM_NOBODY;
}

static size_t bare_length(const char *name) {
  size_t n = strlen(name);
  while (n && name[n - 1] == '_')
    n--;
  return n;
}

char mpx_ascii_lower(char c) {
  return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

/* The same name, or loosely the same person's: SyncPlay appends underscores to
 * a name that is taken, and older apps join with the username, "viewer36", of
 * someone the room lists as "Viewer 36". */
static bool same_name(const char *a, const char *b, bool loose) {
  if (!loose)
    return !strcmp(a, b);
  const size_t n = bare_length(a), m = bare_length(b);
  for (size_t i = 0, j = 0;;) {
    while (i < n && a[i] == ' ')
      i++;
    while (j < m && b[j] == ' ')
      j++;
    if (i == n || j == m)
      return i == n && j == m;
    if (mpx_ascii_lower(a[i++]) != mpx_ascii_lower(b[j++]))
      return false;
  }
}

static MpxRoomSeat *find_seat(MpxApp *app, const char *username) {
  if (!app || !username || !username[0])
    return NULL;
  uint64_t id = 0;
  char device[MPX_DEVICE_ID_MAX];
  const bool plex = plex_name(username, &id, device, sizeof(device));
  for (int loose = 0; loose < 2; ++loose)
    for (size_t i = 0; i < app->seat_count && i < 8u; ++i) {
      MpxRoomSeat *seat = &app->seats[i];
      if (plex ? seat->participant.plex_user_id == id
               : same_name(seat->participant.device_id, username, loose) ||
                     same_name(seat->display_name, username, loose))
        return seat;
    }
  return NULL;
}

static uint64_t name_hash(const char *name) {
  uint64_t hash = UINT64_C(14695981039346656037);
  for (const char *p = name; *p; ++p)
    hash = (hash ^ (uint8_t)*p) * UINT64_C(1099511628211);
  return hash;
}

/* Someone is here while any of their devices is, and ready once all of those
 * are. says is what the frame says of them, or nothing without "isReady" in it. */
static void set_link(MpxPlexClient *c, MpxRoomSeat *seat, const char *username,
                     bool here, MpxStrSlice says) {
  const uint64_t person = seat->participant.plex_user_id
                              ? seat->participant.plex_user_id
                              : name_hash(seat->participant.device_id);
  size_t at = 0u;
  while (at < c->ws_link_count && strcmp(c->ws_links[at].name, username))
    at++;
  if (!here) {
    if (at < c->ws_link_count)
      c->ws_links[at] = c->ws_links[--c->ws_link_count];
  } else {
    if (at == c->ws_link_count && at < MPX_PLEX_MAX_WS_LINKS) {
      MpxPlexWsLink *link = &c->ws_links[c->ws_link_count++];
      *link = (MpxPlexWsLink){.person = person};
      mpx_copy_text(link->name, sizeof(link->name), username);
    }
    MpxStrSlice value;
    if (at == c->ws_link_count) {
      c->ws_crowded = true;
    } else if (says.len && mpx_json_find_value(says, "isReady", &value) == MPX_OK) {
      bool ready = false; /* null: they have not said. */
      const bool said = mpx_json_find_bool(says, "isReady", &ready) == MPX_OK;
      c->ws_links[at].ready = ready;
      c->ws_links[at].waits = said && !ready;
    }
  }
  bool any = false, all = true;
  for (size_t i = 0; i < c->ws_link_count; ++i)
    if (c->ws_links[i].person == person) {
      any = true;
      all = all && c->ws_links[i].ready;
    }
  seat->participant.is_present = any;
  seat->ready = any && all;
}

static MpxRoomSeat *find_or_add_seat(MpxPlexClient *c, MpxApp *app,
                                     const char *username) {
  if (!app || !username || !username[0])
    return NULL;
  uint64_t id = 0;
  char device[MPX_DEVICE_ID_MAX];
  const bool plex = plex_name(username, &id, device, sizeof(device));
  bool is_local = c && (c->ws_name[0]
                            ? !strcmp(username, c->ws_name)
                            : c->client_id[0] && !strcmp(plex ? device : username,
                                                         c->client_id));
  MpxRoomSeat *found = find_seat(app, username);
  if (found) {
    if (is_local)
      app->local_seat_index = (size_t)(found - app->seats);
    return found;
  }
  if (app->seat_count >= 8u)
    return NULL;
  size_t idx = app->seat_count++;
  MpxRoomSeat *seat = &app->seats[idx];
  memset(seat, 0, sizeof(*seat));
  seat->participant.plex_user_id = id;
  mpx_copy_text(seat->participant.device_id, sizeof(seat->participant.device_id),
               plex ? device : username);
  mpx_copy_text(seat->display_name, sizeof(seat->display_name),
               username[0] == '{' ? "Viewer" : username); /* Never JSON. */
  seat->participant.can_create_room = (idx == 0u);
  seat->participant.is_present = true;
  if (is_local)
    app->local_seat_index = idx;
  return seat;
}

static void apply_ws_list(MpxPlexClient *c, MpxApp *app, MpxStrSlice list_obj) {
  if (!app)
    return;
  MpxStrSlice room_users = {0};
  if (c && c->ws_room[0] &&
      mpx_json_find_value(list_obj, c->ws_room, &room_users) != MPX_OK) {
    bool first = true;
    char room_key[MPX_APP_ROOM_CODE_MAX];
    MpxStrSlice cursor = list_obj;
    if (mpx_json_object_next(&cursor, &first, room_key, sizeof(room_key),
                             &room_users) != MPX_OK)
      return;
  } else if (!room_users.ptr) {
    bool first = true;
    char room_key[MPX_APP_ROOM_CODE_MAX];
    MpxStrSlice cursor = list_obj;
    if (mpx_json_object_next(&cursor, &first, room_key, sizeof(room_key),
                             &room_users) != MPX_OK)
      return;
  }
  for (size_t i = 0; i < app->seat_count && i < 8u; ++i)
    app->seats[i].participant.is_present = false;
  c->ws_link_count = 0u;
  c->ws_listed = true;
  c->ws_crowded = false;
  bool ufirst = true;
  char username[MPX_PLEX_WS_NAME_MAX];
  MpxStrSlice uval;
  while (mpx_json_object_next(&room_users, &ufirst, username, sizeof(username),
                              &uval) == MPX_OK) {
    MpxRoomSeat *seat = find_or_add_seat(c, app, username);
    if (seat)
      set_link(c, seat, username, true, uval);
    else
      c->ws_crowded = true;
  }
}

static void apply_ws_set(MpxPlexClient *c, MpxApp *app, MpxStrSlice set_obj) {
  if (!app)
    return;
  MpxStrSlice ready_obj;
  if (mpx_json_find_value(set_obj, "ready", &ready_obj) == MPX_OK) {
    char username[MPX_PLEX_WS_NAME_MAX] = {0};
    if (mpx_json_find_str(ready_obj, "username", username, sizeof(username)) ==
            MPX_OK &&
        username[0]) {
      MpxRoomSeat *seat = find_or_add_seat(c, app, username);
      if (seat)
        set_link(c, seat, username, true, ready_obj);
    }
  }
  MpxStrSlice user_obj;
  if (mpx_json_find_value(set_obj, "user", &user_obj) == MPX_OK) {
    bool ufirst = true;
    char username[MPX_PLEX_WS_NAME_MAX];
    MpxStrSlice info;
    while (mpx_json_object_next(&user_obj, &ufirst, username, sizeof(username),
                                &info) == MPX_OK) {
      MpxStrSlice ev;
      if (mpx_json_find_value(info, "event", &ev) != MPX_OK)
        continue;
      bool left = false, joined = false;
      if (mpx_json_find_bool(ev, "left", &left) == MPX_OK && left) {
        MpxRoomSeat *seat = find_seat(app, username);
        if (seat)
          set_link(c, seat, username, false, (MpxStrSlice){0});
        /* Whoever goes on leaves once the next room is there. */
        app->next.look = true;
      } else if (mpx_json_find_bool(ev, "joined", &joined) == MPX_OK &&
                 joined) {
        MpxRoomSeat *seat = find_or_add_seat(c, app, username);
        if (seat)
          set_link(c, seat, username, true, (MpxStrSlice){0});
        else
          c->ws_crowded = true;
      }
    }
  }
}

static MpxStatus reply_ping(MpxPlexClient *c, MpxStrSlice frame) {
  if (is_live_syncplay_client(c))
    return MPX_ERR_INCOMPLETE;
  MpxStrSlice ping;
  MpxStatus st = mpx_json_find_value(frame, "Ping", &ping);
  if (st == MPX_ERR_NOT_FOUND)
    return MPX_ERR_INCOMPLETE;
  if (st != MPX_OK)
    return st;
  /* Ping and Pong have equal-length keys. Reuse the receive buffer so
   * even a full-size object can be echoed byte-for-byte. */
  const char prefix[] = "{\"Pong\":";
  if (ping.len > c->io_cap || c->io_cap - ping.len < sizeof(prefix))
    return MPX_ERR_BUFFER_TOO_SMALL;
  memmove(c->io_buf + sizeof(prefix) - 1, ping.ptr, ping.len);
  memcpy(c->io_buf, prefix, sizeof(prefix) - 1);
  c->io_buf[sizeof(prefix) - 1 + ping.len] = '}';
  st = send_json(c, (const char *)c->io_buf, sizeof(prefix) + ping.len);
  return st == MPX_OK ? MPX_ERR_INCOMPLETE : st;
}

/* SyncPlay's own estimate of how old a frame is on arrival: half the average
 * round trip, plus any part of the last one the server does not see. */
static void measure_latency(MpxPlexClient *c, MpxStrSlice state, uint64_t now) {
  enum { MAX_ROUND_TRIP_MS = 60000 }; /* Longer is a stale or foreign stamp. */
  MpxStrSlice ping, value;
  uint64_t sent, server;
  if (!c->ws_stamp_pending ||
      mpx_json_find_value(state, "ping", &ping) != MPX_OK ||
      mpx_json_find_value(ping, "clientLatencyCalculation", &value) != MPX_OK ||
      milliseconds(value, &sent) != MPX_OK || !sent ||
      mpx_json_find_value(ping, "serverRtt", &value) != MPX_OK ||
      !value.len || value.ptr[0] == '-' || /* Its clock was set back. */
      milliseconds(value, &server) != MPX_OK || sent > now ||
      now - sent > MAX_ROUND_TRIP_MS)
    return;
  /* Each stamp measures one trip, however often a server repeats it. */
  c->ws_stamp_pending = false;
  double trip = (double)(now - sent);
  /* As in SyncPlay, an average of 0 means nothing is measured yet. */
  c->ws_average_ms = c->ws_average_ms > 0.0
                         ? c->ws_average_ms * 0.85 + trip * 0.15
                         : trip;
  c->ws_round_trip_ms = (uint32_t)(now - sent);
  double extra = trip - (double)server;
  c->ws_forward_ms =
      (uint32_t)(c->ws_average_ms / 2.0 + (extra > 0.0 ? extra : 0.0) + 0.5);
}

/* The server adds network delay to whatever it is told, so echoing its own
 * number would run the room about 1% fast. A player following the room
 * answers with where it really is; one still loading or far off echoes, so it
 * catches up without dragging everyone else back. */
static uint64_t reported_position(const MpxPlexClient *c,
                                  const MpxSyncEvent *event, uint64_t server) {
  uint64_t room = event->position_ms, at = c->ws_local_position_ms;
  uint64_t gap = at > room ? at - room : room - at;
  return event->paused || server || !c->ws_has_local_position ||
                 gap > mpx_drift_config_default().hard_seek_threshold_ms
             ? room
             : at;
}

void mpx_plex_ws_set_local_position(MpxPlexClient *c, bool measured,
                                    uint64_t position_ms) {
  if (!c)
    return;
  c->ws_has_local_position = measured;
  c->ws_local_position_ms = position_ms;
}

/* With claim, the answer is our newest claim as well as the acknowledgement. */
static MpxStatus acknowledge_state(MpxPlexClient *c, MpxStrSlice state,
                                   const MpxSyncEvent *event, uint64_t server,
                                   const MpxSyncState *claim) {
  MpxStrSlice ping, latency;
  MpxStatus st = mpx_json_find_value(state, "ping", &ping);
  if (st == MPX_OK)
    st = mpx_json_find_value(ping, "latencyCalculation", &latency);
  if (st != MPX_OK && st != MPX_ERR_NOT_FOUND)
    return st;
  char tail[160] = {0}, trip[40] = {0};
  if (c->ws_round_trip_ms)
    snprintf(trip, sizeof(trip), ",\"clientRtt\":%" PRIu32 ".%03u",
             c->ws_round_trip_ms / 1000,
             (unsigned)(c->ws_round_trip_ms % 1000));
  if (st == MPX_OK) {
    /* Validate decimal seconds but echo the original precision. */
    uint64_t ms;
    if (latency.len > 32 || milliseconds(latency, &ms) != MPX_OK)
      return MPX_ERR_PARSE;
    int n = snprintf(tail, sizeof(tail),
                     ",\"ping\":{\"latencyCalculation\":%.*s,"
                     "\"clientLatencyCalculation\":%" PRIu64 ".%03u%s}",
                     (int)latency.len, latency.ptr, event->now_ms / 1000,
                     (unsigned)(event->now_ms % 1000), trip);
    if (n < 0 || (size_t)n >= sizeof(tail))
      return MPX_ERR_BUFFER_TOO_SMALL;
  }
  uint64_t position =
      claim ? claim->position_ms : reported_position(c, event, server);
  bool paused = claim ? claim->paused : event->paused;
  char json[416], number[40] = {0};
  if (claim && !is_live_syncplay_client(c))
    snprintf(number, sizeof(number), "\"commandId\":%" PRIu64 ",",
             claim->command_id);
  int n = snprintf(
      json, sizeof(json),
      "{\"State\":{%s\"playstate\":{\"paused\":%s,\"position\":%" PRIu64
      ".%03u,\"doSeek\":%s},\"ignoringOnTheFly\":"
      "{\"client\":%" PRIu64 ",\"server\":%" PRIu64 "}%s}}",
      number, paused ? "true" : "false", position / 1000,
      (unsigned)(position % 1000), claim ? "true" : "false",
      claim ? claim->command_id : UINT64_C(0), server, tail);
  if (n < 0 || (size_t)n >= sizeof(json))
    return MPX_ERR_BUFFER_TOO_SMALL;
  if (tail[0])
    c->ws_stamp_pending = true;
  return send_json(c, json, (size_t)n);
}

static MpxStatus map_command(MpxPlexClient *c, MpxSyncState *sync,
                             MpxStrSlice state, MpxSyncEvent *event) {
  MpxStatus st = mpx_json_find_u64(state, "commandId", &event->command_id);
  if (st != MPX_OK && st != MPX_ERR_NOT_FOUND)
    return st;
  bool explicit_id = st == MPX_OK;
  MpxStrSlice counters;
  uint64_t server = 0, client = 0;
  st = mpx_json_find_value(state, "ignoringOnTheFly", &counters);
  if (st == MPX_OK) {
    st = mpx_json_find_u64(counters, "client", &client);
    if (st != MPX_OK && st != MPX_ERR_NOT_FOUND)
      return st;
    st = mpx_json_find_u64(counters, "server", &server);
  }
  if (st != MPX_OK && st != MPX_ERR_NOT_FOUND)
    return st;
  /* Live counters acknowledge changes, they are not command IDs. The server
   * sends a change to everybody, also to whoever made it: a frame with our
   * counter and our name is our own, any other server counter is a peer's. */
  const char *self = sync && sync->local_device_id[0] ? sync->local_device_id
                                                      : c->client_id;
  bool ours = client && !strcmp(event->from_device_id, self);
  /* A claim that has not been sent yet neither waits nor is lost. */
  bool waits = sync && sync->authority == MPX_AUTH_CLAIMED &&
               sync->command_id == c->ws_last_command;
  /* The server ignores us until it is acknowledged, so it has dropped every
   * claim since the one that comes back here. The answer carries the newest. */
  const MpxSyncState *again =
      waits && server && ours && client < sync->command_id ? sync : NULL;
  if (again)
    mpx_sync_send_again(sync, event->now_ms);
  else if (waits && !server && client != sync->command_id)
    mpx_sync_give_up_unanswered(sync, event->now_ms,
                                explicit_id ? event->command_id
                                            : sync->command_id);
  /* A stamped frame needs its answer whatever else it says: that is what keeps
   * both ends' delay estimates fresh. */
  MpxStrSlice ping, stamp;
  bool timed =
      mpx_json_find_value(state, "ping", &ping) == MPX_OK &&
      mpx_json_find_value(ping, "latencyCalculation", &stamp) == MPX_OK;
  if (!explicit_id || server || timed) {
    st = acknowledge_state(c, state, event, server, again);
    if (st != MPX_OK)
      return st;
  }
  if (explicit_id)
    return MPX_OK;

  event->command_id = sync ? sync->command_id : c->ws_last_command;
  if (server && !ours) {
    if (event->command_id == UINT64_MAX)
      return MPX_ERR_CAPACITY;
    event->command_id++;
  } else if (client) {
    if (client != event->command_id)
      return MPX_ERR_INCOMPLETE;
    memcpy(event->from_device_id, self, sizeof(event->from_device_id));
  } else if (sync && sync->authority == MPX_AUTH_CLAIMED)
    return MPX_ERR_INCOMPLETE;
  return MPX_OK;
}

static MpxStatus decode_frame(MpxPlexClient *c, MpxSyncState *sync,
                              MpxApp *app, uint64_t now, MpxStrSlice frame,
                              MpxSyncEvent *out) {
  MpxStrSlice state, playstate, pos;
  MpxStatus st = mpx_json_find_value(frame, "State", &state);
  if (st == MPX_ERR_NOT_FOUND) {
    MpxStrSlice aux;
    if (mpx_json_find_value(frame, "Error", &aux) == MPX_OK)
      return MPX_ERR_PROTOCOL;
    if (mpx_json_find_value(frame, "List", &aux) == MPX_OK) {
      apply_ws_list(c, app, aux);
      return MPX_ERR_INCOMPLETE;
    }
    if (mpx_json_find_value(frame, "Set", &aux) == MPX_OK) {
      apply_ws_set(c, app, aux);
      return MPX_ERR_INCOMPLETE;
    }
    if (mpx_json_find_value(frame, "Hello", &aux) == MPX_OK) {
      if (mpx_json_find_str(aux, "username", c->ws_name, sizeof(c->ws_name)) !=
          MPX_OK)
        c->ws_name[0] = '\0';
      return MPX_ERR_INCOMPLETE;
    }
    return reply_ping(c, frame);
  }
  MpxSyncEvent event = {.kind = MPX_SYNC_EVT_REMOTE_STATE, .now_ms = now};
  if (st != MPX_OK ||
      mpx_json_find_value(state, "playstate", &playstate) != MPX_OK ||
      mpx_json_find_bool(playstate, "paused", &event.paused) != MPX_OK ||
      mpx_json_find_value(playstate, "position", &pos) != MPX_OK ||
      milliseconds(pos, &event.position_ms) != MPX_OK)
    return MPX_ERR_PARSE;
  measure_latency(c, state, now);
  /* The room played on while this frame was on its way. */
  if (!event.paused)
    event.position_ms += c->ws_forward_ms;
  MpxStrSlice author;
  if (mpx_json_find_value(playstate, "setBy", &author) == MPX_OK &&
      author.len && author.ptr[0] == '"') {
    char name[MPX_PLEX_WS_NAME_MAX], device[MPX_DEVICE_ID_MAX];
    uint64_t id;
    st = mpx_json_find_str(playstate, "setBy", name, sizeof(name));
    if (st != MPX_OK)
      return st;
    const char *self = sync && sync->local_device_id[0] ? sync->local_device_id
                                                        : c->client_id;
    const char *from =
        plex_name(name, &id, device, sizeof(device)) ? device : name;
    if (c->ws_name[0]) {
      /* Only the name from Hello is ours. The one we asked for can belong to
       * another device, which stays unnamed so as not to pass for this one. */
      if (!strcmp(name, c->ws_name))
        from = self;
      else if (!strcmp(from, self))
        from = "";
    }
    mpx_copy_text(event.from_device_id, sizeof(event.from_device_id), from);
  }
  st = map_command(c, sync, state, &event);
  if (st != MPX_OK)
    return st;
  if (event.command_id > c->ws_last_command)
    c->ws_last_command = event.command_id;
  *out = event;
  return MPX_OK;
}

static MpxStatus check_liveness(MpxPlexClient *c, uint64_t now) {
  if (c->ws_ping_sent_ms) {
    if (now >= c->ws_ping_sent_ms &&
        now - c->ws_ping_sent_ms >= c->ws_pong_timeout_ms) {
      mpx_plex_ws_close(c);
      return MPX_ERR_TIMEOUT;
    }
  } else if (c->ws_idle_ping_ms && now >= c->ws_last_rx_ms &&
             now - c->ws_last_rx_ms >= c->ws_idle_ping_ms) {
    MpxStatus st;
    if (is_live_syncplay_client(c)) {
      static const char list_probe[] = "{\"List\":{}}";
      st = send_json(c, list_probe, sizeof(list_probe) - 1);
    } else {
      char json[40];
      int n = snprintf(json, sizeof(json), "{\"Ping\":%" PRIu64 "}", now);
      if (n < 0 || (size_t)n >= sizeof(json))
        return MPX_ERR_BUFFER_TOO_SMALL;
      st = send_json(c, json, (size_t)n);
    }
    if (st != MPX_OK)
      return st;
    c->ws_ping_sent_ms = now;
  }
  return MPX_ERR_INCOMPLETE;
}

static MpxStatus ws_poll_internal(MpxPlexClient *c, MpxSyncState *sync,
                                  MpxApp *app, uint64_t now,
                                  MpxSyncEvent *out) {
  if (!c || !c->ws_connected || !out)
    return MPX_ERR_INVALID_ARG;
  size_t n = 0;
  MpxStatus st =
      c->net.ws_poll(c->net.ctx, c->ws_handle, c->io_buf, c->io_cap, &n);
  if (!c->ws_clock_started || st == MPX_OK) {
    c->ws_clock_started = true;
    c->ws_last_rx_ms = now;
    c->ws_ping_sent_ms = 0;
  }
  if (st == MPX_ERR_INCOMPLETE) {
    st = check_liveness(c, now);
  } else if (st == MPX_OK) {
    if (n > c->io_cap)
      return MPX_ERR_CAPACITY;
    MpxStrSlice frame = {(const char *)c->io_buf, n};
    st = decode_frame(c, sync, app, now, frame, out);
  } else if (st != MPX_ERR_BUFFER_TOO_SMALL) {
    mpx_plex_ws_close(c);
  }
  if (!c->ws_connected)
    mpx_sync_rollback_unacked(sync);
  return st;
}

MpxStatus mpx_plex_ws_poll_sync(MpxPlexClient *c, MpxSyncState *sync,
                                uint64_t now, MpxSyncEvent *out) {
  return ws_poll_internal(c, sync, NULL, now, out);
}

MpxStatus mpx_plex_ws_poll_room(MpxPlexClient *c, MpxApp *app, uint64_t now,
                                MpxSyncEvent *out) {
  return ws_poll_internal(c, app ? &app->sync : NULL, app, now, out);
}

MpxStatus mpx_plex_ws_poll(MpxPlexClient *c, uint64_t now, MpxSyncEvent *out) {
  return ws_poll_internal(c, NULL, NULL, now, out);
}
