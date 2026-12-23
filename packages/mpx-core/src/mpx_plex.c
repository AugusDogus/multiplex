#include "mpx_plex.h"
#include "mpx_http.h"
#include "mpx_sock_hal.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static bool identifier(const char *s) {
  return s && *s &&
         s[strspn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz01234"
                     "56789_-.~")] == 0;
}

/* Protocol IDs must fit exactly. The general JSON display string helper
 * intentionally truncates, which is fine for titles but unsafe for IDs. */
static MpxStatus read_id(MpxStrSlice obj, const char *key, char *out,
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
  return identifier(out) ? MPX_OK : MPX_ERR_PARSE;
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

static bool unsafe_server(const char *auth, const char *server) {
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

static bool is_local_emulator_url(const char *url) {
  MpxUrlParts parts;
  if (!url || !parse_origin(url, &parts))
    return false;
  return !strcmp(parts.host, "127.0.0.1") || !strcmp(parts.host, "localhost") ||
         !strcmp(parts.host, "::1") || subdomain(parts.host, ".test");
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

static void copy_str_cap(char *dst, size_t cap, const char *src) {
  if (!dst || !cap)
    return;
  if (!src) {
    dst[0] = 0;
    return;
  }
  size_t i = 0;
  for (; i + 1 < cap && src[i]; ++i)
    dst[i] = src[i];
  dst[i] = 0;
}

static uint16_t parse_channel_vcn(const char *vcn) {
  if (!vcn || !*vcn)
    return 0;
  uint32_t major = 0, minor = 0;
  const char *p = vcn;
  if (*p < '0' || *p > '9')
    return 0;
  while (*p >= '0' && *p <= '9') {
    major = major * 10u + (uint32_t)(*p++ - '0');
    if (major > 6500u)
      return 0;
  }
  if (*p == '.' && p[1] >= '0' && p[1] <= '9') {
    minor = (uint32_t)(p[1] - '0');
  }
  uint32_t encoded = major * 10u + minor;
  return encoded > UINT16_MAX ? UINT16_MAX : (uint16_t)encoded;
}

static MpxStatus percent_encode(const char *src, char *out, size_t cap) {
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
  if (unsafe_server(a, s))
    return MPX_ERR_INVALID_ARG;
  if (strcmp(c->server_base_url, s)) {
    c->machine_id[0] = c->server_version[0] = 0;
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
  if (!c || !net.http_request || !identifier(id) || !base || !buf || !cap)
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

static void unauthorized(MpxPlexClient *c) {
  if (c->machine_id[0])
    (void)mpx_plex_clear_token(c);
  else
    forget_token(c);
}

MpxStatus mpx_plex_save_token(MpxPlexClient *c) {
  if (!c || !c->machine_id[0] || !c->storage.write_blob ||
      !identifier(c->token) ||
      (c->account_token[0] && !identifier(c->account_token)))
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
  return identifier(token) ? MPX_OK : MPX_ERR_PARSE;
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

typedef enum PlexRoute {
  PIN,
  RESOURCES,
  SETTINGS,
  IDENTITY,
  PMS,
  ARTWORK
} PlexRoute;

static const char *account_token(const MpxPlexClient *c) {
  return c->account_token[0] ? c->account_token : c->token;
}

static MpxStatus request_into(MpxPlexClient *c, PlexRoute route,
                              const char *base, const char *method,
                              const char *path, const char *json, uint8_t *buf,
                              size_t cap, MpxStrSlice *body) {
  if (!c || !c->net.http_request)
    return MPX_ERR_INVALID_ARG;
  bool account = route == RESOURCES || route == SETTINGS;
  bool server = route == PMS || route == ARTWORK;
  /* Recheck before PIN approval or PMS access even for a stale client. */
  if (!account && unsafe_server(c->auth_base_url, c->server_base_url))
    return MPX_ERR_INVALID_ARG;
  const char *token = account ? account_token(c) : server ? c->token : "";
  if ((account || server) && !identifier(token))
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
               "X-Plex-Version: 2.0.0\r\nX-Plex-Platform: Web\r\n"
               "X-Plex-Device: Console\r\n"
               "X-Plex-Device-Name: Multiplex Console\r\n"
               "X-Plex-Client-Identifier: %s\r\n"
               "%s%s%s%s%s",
               route == ARTWORK ? "image/jpeg" : "application/json",
               route == SETTINGS ? "Plex Web" : "Multiplex", c->client_id,
               token[0] ? "X-Plex-Token: " : "", token, token[0] ? "\r\n" : "",
               json ? "Content-Type: application/json\r\n" : "", session);
  if (n < 0 || (size_t)n >= sizeof(headers))
    return MPX_ERR_BUFFER_TOO_SMALL;
  MpxHttpResponse resp = {0};
  MpxStatus st = c->net.http_request(c->net.ctx, method, url, headers,
                                     (const uint8_t *)json,
                                     json ? strlen(json) : 0, buf, cap, &resp);
  if (resp.status_code == 401) {
    if (route == PMS)
      unauthorized(c);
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

static MpxStatus request_at(MpxPlexClient *c, PlexRoute route, const char *base,
                            const char *method, const char *path,
                            const char *json, MpxStrSlice *body) {
  if (!c)
    return MPX_ERR_INVALID_ARG;
  return request_into(c, route, base, method, path, json, c->io_buf, c->io_cap,
                      body);
}

MpxStatus mpx_plex_fetch_artwork(MpxPlexClient *c, const char *path,
                                 uint32_t width, uint32_t height,
                                 uint8_t *out_buf, size_t cap,
                                 size_t *out_len) {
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
                   "&minSize=1&upscale=1&format=jpg&url=",
                   width, height);
  if (n < 0 || (size_t)n >= sizeof(query))
    return MPX_ERR_BUFFER_TOO_SMALL;
  MpxStatus st = percent_encode(path, query + n, sizeof(query) - (size_t)n);
  if (st != MPX_OK)
    return st;
  MpxStrSlice body;
  st = request_into(c, ARTWORK, c->server_base_url, "GET", query, NULL, out_buf,
                    cap, &body);
  if (st == MPX_OK)
    *out_len = body.len;
  return st;
}

static MpxStatus request(MpxPlexClient *c, PlexRoute route, const char *method,
                         const char *path, MpxStrSlice *body) {
  if (!c)
    return MPX_ERR_INVALID_ARG;
  const char *base = route == PIN || route == RESOURCES ? c->auth_base_url
                                                        : c->server_base_url;
  return request_at(c, route, base, method, path, NULL, body);
}

static MpxStatus identity(MpxPlexClient *c, char id[129], char version[64]) {
  MpxStrSlice body, mc;
  MpxStatus st = request(c, IDENTITY, "GET", "/identity", &body);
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
    return mpx_xml_find_attr(mc, "version", version, 64);
  }
  mc = body;
  if (mpx_json_find_value(mc, "MediaContainer", &body) == MPX_OK)
    mc = body;
  st = read_id(mc, "machineIdentifier", id, 129);
  if (st != MPX_OK)
    return st;
  return mpx_json_find_str(mc, "version", version, 64);
}

MpxStatus mpx_plex_check_identity(MpxPlexClient *c) {
  if (!c)
    return MPX_ERR_INVALID_ARG;
  /* An extra byte detects truncation by the XML display-string reader. */
  char id[129] = {0}, version[64] = {0};
  MpxStatus st = identity(c, id, version);
  if (st == MPX_OK && (!identifier(id) || strlen(id) >= sizeof(c->machine_id)))
    st = MPX_ERR_PARSE;
  if (st == MPX_ERR_UNAUTHORIZED)
    unauthorized(c);
  if (st != MPX_OK)
    return st;
  if (c->machine_id[0] && strcmp(c->machine_id, id))
    forget_token(c);
  memcpy(c->machine_id, id, strlen(id) + 1);
  memcpy(c->server_version, version, sizeof(version));
  return MPX_OK;
}

static MpxStatus try_server(MpxPlexClient *c, MpxStrSlice resource) {
  char id[128], token[256] = {0};
  MpxStrSlice connections;
  if (read_id(resource, "clientIdentifier", id, sizeof(id)) != MPX_OK ||
      mpx_json_find_value(resource, "connections", &connections) != MPX_OK)
    return MPX_ERR_NOT_FOUND;
  MpxStatus st = read_id(resource, "accessToken", token, sizeof(token));
  if (st != MPX_OK && st != MPX_ERR_NOT_FOUND)
    return st;
  bool required = false;
  st = mpx_json_find_bool(resource, "httpsRequired", &required);
  if (st != MPX_OK && st != MPX_ERR_NOT_FOUND)
    return st;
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
    memcpy(c->machine_id, probe.machine_id, sizeof(c->machine_id));
    memcpy(c->server_version, probe.server_version, sizeof(c->server_version));
    if (!c->account_token[0])
      memcpy(c->account_token, c->token, sizeof(c->token));
    memcpy(c->token, token[0] ? token : c->account_token, sizeof(c->token));
    return MPX_OK;
  }
}

MpxStatus mpx_plex_discover_server(MpxPlexClient *c) {
  MpxStrSlice resources;
  MpxStatus st =
      request(c, RESOURCES, "GET",
              "/api/v2/resources?includeHttps=1&includeRelay=1", &resources);
  if (st != MPX_OK)
    return st;
  bool first = true;
  for (;;) {
    MpxStrSlice resource;
    st = mpx_json_array_next(&resources, &first, &resource);
    if (st != MPX_OK)
      return st;
    char provides[64];
    st = mpx_json_find_str(resource, "provides", provides, sizeof(provides));
    if (st == MPX_OK && !provides_has_token(provides, "server"))
      continue;
    if (st != MPX_OK && st != MPX_ERR_NOT_FOUND)
      return st;
    st = try_server(c, resource);
    if (st != MPX_ERR_NOT_FOUND)
      return st;
  }
}

MpxStatus mpx_plex_pin_request(MpxPlexClient *c) {
  MpxStrSlice body;
  MpxStatus st = request(c, PIN, "POST", "/api/v2/pins", &body);
  if (st != MPX_OK)
    return st;
  uint64_t id;
  if (mpx_json_find_u64(body, "id", &id) != MPX_OK || !id)
    return MPX_ERR_PARSE;
  st = read_id(body, "code", c->pin_code, sizeof(c->pin_code));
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
  MpxStatus st = request(c, PIN, "GET", path, &body);
  if (st != MPX_OK)
    return st;
  st = mpx_json_find_value(body, "authToken", &val);
  if (st != MPX_OK)
    return st;
  if (val.len == 4 && !memcmp(val.ptr, "null", 4))
    return MPX_ERR_INCOMPLETE;
  char token[sizeof(c->token)];
  st = read_id(body, "authToken", token, sizeof(token));
  if (st == MPX_OK) {
    forget_token(c);
    memcpy(c->token, token, strlen(token) + 1);
  }
  return st;
}

typedef struct {
  MpxStrSlice cursor;
  bool xml, first;
} CatalogCollection;

static MpxStatus catalog_next(CatalogCollection *arr, const char *tag,
                              MpxStrSlice *obj) {
  if (arr->xml)
    return mpx_xml_next_tag(&arr->cursor, tag, obj);
  return mpx_json_array_next(&arr->cursor, &arr->first, obj);
}

static MpxStatus catalog_id(bool xml, MpxStrSlice obj, const char *key,
                            char out[16]) {
  if (!xml)
    return read_id(obj, key, out, 16);
  char id[17];
  MpxStatus st = mpx_xml_find_attr(obj, key, id, sizeof(id));
  if (st != MPX_OK)
    return st;
  if (!identifier(id) || strlen(id) >= 16)
    return MPX_ERR_PARSE;
  memcpy(out, id, strlen(id) + 1);
  return MPX_OK;
}

static MpxStatus media_container(MpxPlexClient *c, const char *path,
                                 CatalogCollection *arr, uint32_t *total) {
  MpxStrSlice body, mc;
  MpxStatus st = request(c, PMS, "GET", path, &body);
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
      if (mpx_xml_find_attr_u64(mc, "totalSize", &n) != MPX_OK ||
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
    if (mpx_json_find_u64(mc, "totalSize", &n) != MPX_OK || n > UINT32_MAX)
      return MPX_ERR_PARSE;
    *total = (uint32_t)n;
  }
  arr->cursor = mc;
  return MPX_OK;
}

static MpxStatus collection(MpxPlexClient *c, const char *path,
                            const char *name, CatalogCollection *arr,
                            uint32_t *total) {
  MpxStatus st = media_container(c, path, arr, total);
  if (st != MPX_OK || arr->xml)
    return st;
  MpxStrSlice mc = arr->cursor;
  st = mpx_json_find_value(mc, name, &arr->cursor);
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
static char *escape_json(char *out, const char *value) {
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

static const char *const section_types[] = {"movie", "show", "livetv", "artist",
                                            "photo"};
enum { SECTION_TYPE_COUNT = sizeof(section_types) / sizeof(*section_types) };
static const char library_id[] = "com.plexapp.plugins.library";

static const char *clients_url(const MpxPlexClient *c) {
  const char *auth = c->auth_base_url;
  if (!strcmp(auth, "https://plex.tv") ||
      !strncmp(auth, "https://plex.tv/", sizeof("https://plex.tv/") - 1))
    return "https://clients.plex.tv";
  return auth;
}

typedef struct {
  MpxStrSlice experience, sidebar, pins;
} SidebarSettings;

/* All slices refer to the decoded object at the start of the shared IO buffer.
 * Only an explicit settings list with no experience is safe to initialize. */
static MpxStatus read_sidebar(MpxPlexClient *c, SidebarSettings *settings) {
  MpxStrSlice user, entries, entry;
  MpxStatus st = request_at(
      c, SETTINGS, clients_url(c), "GET",
      "/api/v2/user?includeSubscriptions=1&includeProviders=1&includeSettings=1"
      "&includeSharedSettings=1",
      NULL, &user);
  if (st != MPX_OK)
    return st;
  (void)mpx_json_find_u64(user, "id", &c->account_id);
  if (mpx_json_find_str(user, "title", c->account_name,
                        sizeof(c->account_name)) != MPX_OK ||
      !c->account_name[0])
    (void)mpx_json_find_str(user, "username", c->account_name,
                            sizeof(c->account_name));
  if (mpx_json_find_value(user, "settings", &entries) != MPX_OK ||
      entries.ptr[0] != '[')
    return MPX_ERR_PARSE;
  *settings = (SidebarSettings){0};
  char *buf = (char *)c->io_buf;
  MpxStrSlice value = {0};
  bool first = true;
  while ((st = mpx_json_array_next(&entries, &first, &entry)) == MPX_OK) {
    char id[16];
    if (mpx_json_find_str(entry, "id", id, sizeof(id)) != MPX_OK ||
        strcmp(id, "experience"))
      continue;
    char type[sizeof("json")];
    if (value.ptr || read_id(entry, "type", type, sizeof(type)) != MPX_OK ||
        strcmp(type, "json") ||
        mpx_json_find_value(entry, "value", &value) != MPX_OK)
      return MPX_ERR_PARSE;
  }
  if (st != MPX_ERR_NOT_FOUND)
    return st;
  if (!value.ptr) {
    memcpy(buf, "{}", 3);
    settings->experience = mpx_slice_from_cstr(buf);
    return MPX_OK;
  }
  st = mpx_json_decode_object(value, buf, c->io_cap, &settings->experience);
  if (st != MPX_OK)
    return st;
  st = mpx_json_find_value(settings->experience, "sidebarSettings",
                           &settings->sidebar);
  if (st == MPX_ERR_NOT_FOUND)
    return MPX_OK;
  if (st != MPX_OK)
    return st;
  st = mpx_json_find_value(settings->sidebar, "pinnedSources", &settings->pins);
  if (st == MPX_ERR_NOT_FOUND)
    return MPX_OK;
  return st == MPX_OK && settings->pins.ptr[0] == '[' ? MPX_OK : MPX_ERR_PARSE;
}

static bool read_source(MpxStrSlice obj, MpxPlexPinnedSource *source) {
  *source = (MpxPlexPinnedSource){0};
  if (read_id(obj, "machineIdentifier", source->machine_id,
              sizeof(source->machine_id)) != MPX_OK ||
      read_id(obj, "providerIdentifier", source->provider_id,
              sizeof(source->provider_id)) != MPX_OK ||
      read_id(obj, "directoryID", source->directory_id,
              sizeof(source->directory_id)) != MPX_OK)
    return false;
  (void)mpx_json_find_str(obj, "title", source->title, sizeof(source->title));
  (void)mpx_json_find_str(obj, "sourceType", source->source_type,
                          sizeof(source->source_type));
  (void)mpx_json_find_str(obj, "key", source->key, sizeof(source->key));
  return true;
}

MpxStatus mpx_plex_fetch_pinned_sources(MpxPlexClient *c,
                                        MpxPlexPinnedSource *sources,
                                        size_t capacity, size_t *out_count) {
  if (!c || !sources || !out_count)
    return MPX_ERR_INVALID_ARG;
  *out_count = 0;
  SidebarSettings settings;
  MpxStatus st = read_sidebar(c, &settings);
  if (st != MPX_OK || !settings.pins.ptr)
    return st;
  bool first = true;
  MpxStrSlice obj;
  while (*out_count < capacity && *out_count < MPX_PLEX_MAX_PINNED_SOURCES) {
    st = mpx_json_array_next(&settings.pins, &first, &obj);
    if (st == MPX_ERR_NOT_FOUND)
      break;
    if (st != MPX_OK)
      return st;
    if (read_source(obj, &sources[*out_count]))
      ++*out_count;
  }
  return MPX_OK;
}

/* Escape in place by parking the input at the far end. Since each byte
 * expands to at least one byte, output cannot overtake unread input. */
static MpxStatus wrap_json(char *buf, size_t cap, const char *prefix,
                           const char *suffix) {
  size_t len = strlen(buf), need = strlen(prefix) + strlen(suffix) + 1;
  for (size_t i = 0; i < len; ++i) {
    unsigned char ch = (unsigned char)buf[i];
    need += ch < 32 ? 6 : (ch == '"' || ch == '\\') ? 2 : 1;
    if (need > cap)
      return MPX_ERR_BUFFER_TOO_SMALL;
  }
  char *src = buf + cap - len - 1;
  memmove(src, buf, len + 1);
  memcpy(buf, prefix, strlen(prefix));
  strcpy(escape_json(buf + strlen(prefix), src), suffix);
  return MPX_OK;
}

static const char *pin_source_type(const char *type) {
  if (!strcmp(type, "movie"))
    return "movies";
  if (!strcmp(type, "show"))
    return "tv";
  if (!strcmp(type, "artist"))
    return "music";
  return type;
}

static MpxStatus append_pin(MpxPlexClient *c, const SidebarSettings *settings,
                            const MpxPlexPinnedSource *source) {
  const char *type = pin_source_type(source->source_type);
  char title[6 * sizeof(source->title)];
  *escape_json(title, source->title) = 0;
  MpxStrSlice parent = settings->pins.ptr      ? settings->pins
                       : settings->sidebar.ptr ? settings->sidebar
                                               : settings->experience;
  const char *at = parent.ptr + parent.len - 1;
  bool nonempty = parent.ptr + 1 + strspn(parent.ptr + 1, " \r\n\t") != at;
  char insert[1024];
  int n = snprintf(
      insert, sizeof(insert),
      "%s%s%s{\"machineIdentifier\":\"%s\","
      "\"providerIdentifier\":\"%s\",\"directoryID\":\"%s\","
      "\"title\":\"%s\",\"sourceType\":\"%s\","
      "\"key\":\"source--%s--%s--%s--%s\"}%s%s",
      nonempty ? "," : "",
      settings->sidebar.ptr
          ? ""
          : "\"sidebarSettings\":{\"hasCompletedSetup\":true,",
      settings->pins.ptr ? "" : "\"pinnedSources\":[", source->machine_id,
      source->provider_id, source->directory_id, title, type, type,
      source->machine_id, source->provider_id, source->directory_id,
      settings->pins.ptr ? "" : "]", settings->sidebar.ptr ? "" : "}");
  char *buf = (char *)c->io_buf;
  if (n < 0 || (size_t)n >= sizeof(insert) ||
      (size_t)n >= c->io_cap - strlen(buf))
    return MPX_ERR_BUFFER_TOO_SMALL;
  char *dest = buf + (at - buf);
  memmove(dest + n, dest, strlen(dest) + 1);
  memcpy(dest, insert, (size_t)n);
  return MPX_OK;
}

MpxStatus mpx_plex_toggle_pinned_source(MpxPlexClient *c,
                                        const MpxPlexPinnedSource *source,
                                        bool pin) {
  if (!c || !source ||
      !memchr(source->machine_id, 0, sizeof(source->machine_id)) ||
      !memchr(source->provider_id, 0, sizeof(source->provider_id)) ||
      !memchr(source->directory_id, 0, sizeof(source->directory_id)) ||
      !identifier(source->machine_id) || !identifier(source->provider_id) ||
      !identifier(source->directory_id))
    return MPX_ERR_INVALID_ARG;
  if (pin && (!memchr(source->title, 0, sizeof(source->title)) ||
              !memchr(source->source_type, 0, sizeof(source->source_type)) ||
              !identifier(source->source_type)))
    return MPX_ERR_INVALID_ARG;
  SidebarSettings settings;
  MpxStatus st = read_sidebar(c, &settings);
  if (st != MPX_OK)
    return st;
  char *buf = (char *)c->io_buf;
  MpxStrSlice cursor = settings.pins, obj;
  bool first = true, found = false, kept = false;
  /* Scan even beyond the display limit. Keep other sources verbatim,
   * including providers and fields the console does not understand. */
  if (cursor.ptr) {
    char *write = buf + (cursor.ptr - buf) + 1;
    while ((st = mpx_json_array_next(&cursor, &first, &obj)) == MPX_OK) {
      MpxPlexPinnedSource current;
      if (read_source(obj, &current) &&
          !strcmp(current.machine_id, source->machine_id) &&
          !strcmp(current.provider_id, source->provider_id) &&
          !strcmp(current.directory_id, source->directory_id)) {
        found = true;
      } else if (!pin) {
        if (kept)
          *write++ = ',';
        memmove(write, obj.ptr, obj.len);
        write += obj.len;
        kept = true;
      }
    }
    if (st != MPX_ERR_NOT_FOUND)
      return st;
    if (!pin && found)
      memmove(write, cursor.ptr - 1, strlen(cursor.ptr - 1) + 1);
  }
  if (found == pin)
    return MPX_OK;
  if (pin) {
    st = append_pin(c, &settings, source);
    if (st != MPX_OK)
      return st;
  }
  st = wrap_json(buf, c->io_cap,
                 "[{\"id\":\"experience\",\"type\":\"json\",\"value\":\"",
                 "\",\"hidden\":true}]");
  if (st == MPX_OK)
    st = wrap_json(buf, c->io_cap, "{\"value\":\"", "\"}");
  if (st != MPX_OK)
    return st;
  return request_at(c, SETTINGS, clients_url(c), "POST",
                    "/api/v2/user/settings?sharedSettings=1", buf, NULL);
}

MpxStatus mpx_plex_toggle_detail_pin(MpxPlexClient *c, MpxApp *app) {
  if (!c || !app || !app->library_pin_requested ||
      app->detail_shelf >= MPX_APP_SHELF_COUNT)
    return MPX_ERR_INVALID_ARG;
  app->library_pin_requested = false;
  MpxCatalogShelf *shelf = &app->shelves[app->detail_shelf];
  MpxPlexPinnedSource source = {0};
  if ((unsigned)shelf->kind >= SECTION_TYPE_COUNT ||
      strlen(c->machine_id) >= sizeof(source.machine_id))
    return MPX_ERR_INVALID_ARG;
  strcpy(source.machine_id, c->machine_id);
  strcpy(source.provider_id, library_id);
  strcpy(source.directory_id, shelf->section_key);
  strcpy(source.title, shelf->heading);
  strcpy(source.source_type, section_types[shelf->kind]);
  MpxStatus st = mpx_plex_toggle_pinned_source(c, &source, !shelf->pinned);
  if (st == MPX_OK) {
    shelf->pinned = !shelf->pinned;
    app->screen = MPX_SCREEN_HOME;
  }
  return st;
}

static void append_joined(char *dst, size_t cap, const char *seg) {
  if (!dst || !cap || !seg || !seg[0])
    return;
  size_t len = strlen(dst);
  if (len > 0) {
    static const char sep[] = " \xC2\xB7 ";
    size_t slen = sizeof(sep) - 1;
    if (len + slen >= cap)
      return;
    memcpy(dst + len, sep, slen);
    len += slen;
    dst[len] = 0;
  }
  size_t rem = cap - 1 - len;
  size_t n = strlen(seg);
  if (n > rem)
    n = rem;
  memcpy(dst + len, seg, n);
  dst[len + n] = 0;
}

static void read_vcn_field(bool xml, MpxStrSlice obj, const char *key,
                           char *out, size_t cap) {
  if (out[0])
    return;
  if (xml) {
    (void)mpx_xml_find_attr(obj, key, out, cap);
    return;
  }
  if (mpx_json_find_str(obj, key, out, cap) == MPX_OK && out[0])
    return;
  uint64_t num = 0;
  if (mpx_json_find_u64(obj, key, &num) == MPX_OK && num > 0 && num <= 6500u)
    snprintf(out, cap, "%u", (unsigned)num);
}

/* A NULL section identifies a mixed Continue Watching hub. Append across
 * its Metadata arrays without reserving a second page of catalog items. */
static MpxStatus append_items(CatalogCollection arr,
                              const MpxMediaKind *section,
                              MpxCatalogItem *items, size_t limit,
                              size_t *count) {
  MpxStatus (*str)(MpxStrSlice, const char *, char *, size_t) =
      arr.xml ? mpx_xml_find_attr : mpx_json_find_str;
  MpxStatus (*number)(MpxStrSlice, const char *, uint64_t *) =
      arr.xml ? mpx_xml_find_attr_u64 : mpx_json_find_u64;
  const char *tag = !section                        ? "Video"
                    : *section == MPX_MEDIA_LIVE_TV ? "Channel"
                                                    : NULL;
  size_t n = *count;
  while (n < limit) {
    MpxStrSlice obj;
    MpxMediaKind kind = section ? *section : MPX_MEDIA_MOVIE;
    MpxStatus st = catalog_next(&arr, tag, &obj);
    if (st == MPX_ERR_NOT_FOUND)
      break;
    if (st != MPX_OK)
      return st;
    /* Continue Watching mixes movies and episodes across libraries. */
    if (!section) {
      char type[16];
      if (str(obj, "type", type, sizeof(type)) != MPX_OK)
        continue;
      if (!strcmp(type, "episode"))
        kind = MPX_MEDIA_TV;
      else if (strcmp(type, "movie"))
        continue;
    }
    MpxCatalogItem item = {0};
    item.kind = kind;
    st = catalog_id(arr.xml, obj, "ratingKey", item.rating_key);
    if (!section) {
      if (st != MPX_OK)
        continue;
      size_t i = 0;
      while (i < n && strcmp(items[i].rating_key, item.rating_key))
        ++i;
      if (i < n)
        continue;
    }
    /* XML metadata can contain nested Media, Part, Genre and other tags. */
    if (arr.xml && st == MPX_ERR_NOT_FOUND && kind != MPX_MEDIA_LIVE_TV)
      continue;
    if (st == MPX_ERR_NOT_FOUND && kind == MPX_MEDIA_LIVE_TV) {
      st = catalog_id(arr.xml, obj, "id", item.rating_key);
      if (st == MPX_ERR_NOT_FOUND)
        st = catalog_id(arr.xml, obj, "gridKey", item.rating_key);
      /* A real lineup names the grid key "key" and has no other ID. It also
       * tunes the channel; "identifier" is the tuner's own number. */
      if (st == MPX_ERR_NOT_FOUND)
        st = catalog_id(arr.xml, obj, "key", item.rating_key);
      if (st == MPX_ERR_NOT_FOUND)
        st = catalog_id(arr.xml, obj, "channelIdentifier", item.rating_key);
    }
    if (st != MPX_OK)
      return st;
    st = str(obj, "title", item.title, sizeof(item.title));
    if (st != MPX_OK || !item.title[0])
      return MPX_ERR_PARSE;
    /* The display-string readers truncate. Never request a partial path. */
    char path[sizeof(item.thumb) + 1];
    if (str(obj, "thumb", path, sizeof(path)) == MPX_OK &&
        strlen(path) < sizeof(item.thumb))
      memcpy(item.thumb, path, strlen(path) + 1);
    if (str(obj, "art", path, sizeof(path)) == MPX_OK &&
        strlen(path) < sizeof(item.art))
      memcpy(item.art, path, strlen(path) + 1);
    uint64_t dur = 0, pos = 0, year = 0, parent_idx = 0, idx = 0;
    st = number(obj, "duration", &dur);
    if ((st != MPX_OK && st != MPX_ERR_NOT_FOUND) || dur > UINT32_MAX)
      return MPX_ERR_PARSE;
    st = number(obj, "viewOffset", &pos);
    if (st != MPX_OK && st != MPX_ERR_NOT_FOUND)
      return st;
    if (pos > UINT32_MAX)
      return MPX_ERR_PARSE;
    item.view_offset_ms = (uint32_t)pos;
    uint64_t views = 0;
    st = number(obj, "viewCount", &views);
    if (st != MPX_OK && st != MPX_ERR_NOT_FOUND)
      return st;
    item.watched = views > 0;
    (void)number(obj, "year", &year);
    (void)number(obj, "parentIndex", &parent_idx);
    (void)number(obj, "index", &idx);
    item.duration_ms = (uint32_t)dur;
    if (dur)
      item.progress_pct = pos >= dur ? 100 : (uint8_t)(pos * 100 / dur);

    char year_buf[16] = {0};
    if (year > 0 && year <= 9999u)
      snprintf(year_buf, sizeof(year_buf), "%u", (unsigned)year);
    char dur_buf[24] = {0};
    if (dur > 0)
      (void)mpx_format_duration(dur, dur_buf, sizeof(dur_buf));
    char rem_buf[32] = {0};
    if (dur > 0 && pos > 0 && pos < dur)
      (void)mpx_format_remaining_time(dur, pos, rem_buf, sizeof(rem_buf));

    if (kind == MPX_MEDIA_LIVE_TV) {
      char vcn[16] = {0}, call_sign[24] = {0};
      read_vcn_field(arr.xml, obj, "vcn", vcn, sizeof(vcn));
      read_vcn_field(arr.xml, obj, "channelNumber", vcn, sizeof(vcn));
      read_vcn_field(arr.xml, obj, "channelVcn", vcn, sizeof(vcn));
      (void)str(obj, "callSign", call_sign, sizeof(call_sign));
      if (!arr.xml && (!vcn[0] || !call_sign[0])) {
        MpxStrSlice media_arr, media0;
        bool mfirst = true;
        if (mpx_json_find_value(obj, "Media", &media_arr) == MPX_OK &&
            mpx_json_array_next(&media_arr, &mfirst, &media0) == MPX_OK) {
          read_vcn_field(false, media0, "channelVcn", vcn, sizeof(vcn));
          if (!call_sign[0])
            (void)mpx_json_find_str(media0, "channelCallSign", call_sign,
                                    sizeof(call_sign));
        }
      }
      item.channel_number = parse_channel_vcn(vcn);
      char ch_buf[24] = {0};
      if (vcn[0])
        snprintf(ch_buf, sizeof(ch_buf), "CH %s", vcn);
      append_joined(item.subtitle, sizeof(item.subtitle), ch_buf);
      append_joined(item.subtitle, sizeof(item.subtitle), call_sign);
      if (!item.subtitle[0])
        copy_str_cap(item.subtitle, sizeof(item.subtitle), "Live TV");
      append_joined(item.metadata, sizeof(item.metadata), "Live TV");
      append_joined(item.metadata, sizeof(item.metadata), ch_buf);
      append_joined(item.metadata, sizeof(item.metadata), call_sign);
    } else if (kind == MPX_MEDIA_TV) {
      char ep_code[24] = {0};
      if (parent_idx > 0 && idx > 0)
        (void)mpx_format_episode_code((uint32_t)parent_idx, (uint32_t)idx,
                                      ep_code, sizeof(ep_code));
      char show_title[32] = {0};
      (void)str(obj, "grandparentTitle", show_title, sizeof(show_title));
      if (ep_code[0]) {
        append_joined(item.subtitle, sizeof(item.subtitle), ep_code);
        append_joined(item.subtitle, sizeof(item.subtitle), dur_buf);
      } else {
        append_joined(item.subtitle, sizeof(item.subtitle), year_buf);
        append_joined(item.subtitle, sizeof(item.subtitle), dur_buf);
      }
      if (show_title[0] && ep_code[0]) {
        append_joined(item.metadata, sizeof(item.metadata), show_title);
        append_joined(item.metadata, sizeof(item.metadata), ep_code);
        append_joined(item.metadata, sizeof(item.metadata), rem_buf);
      } else {
        append_joined(item.metadata, sizeof(item.metadata), item.subtitle);
        append_joined(item.metadata, sizeof(item.metadata), rem_buf);
      }
    } else if (kind == MPX_MEDIA_MOVIE) {
      append_joined(item.subtitle, sizeof(item.subtitle), year_buf);
      append_joined(item.subtitle, sizeof(item.subtitle), dur_buf);
      append_joined(item.metadata, sizeof(item.metadata), item.subtitle);
      append_joined(item.metadata, sizeof(item.metadata), rem_buf);
    } else if (kind == MPX_MEDIA_MUSIC) {
      char artist[32] = {0};
      (void)str(obj, "grandparentTitle", artist, sizeof(artist));
      if (!artist[0])
        (void)str(obj, "parentTitle", artist, sizeof(artist));
      append_joined(item.subtitle, sizeof(item.subtitle),
                    artist[0] ? artist : year_buf);
      append_joined(item.subtitle, sizeof(item.subtitle), dur_buf);
      copy_str_cap(item.metadata, sizeof(item.metadata), item.subtitle);
    } else {
      copy_str_cap(item.subtitle, sizeof(item.subtitle),
                   year_buf[0] ? year_buf : "Photo");
      copy_str_cap(item.metadata, sizeof(item.metadata), item.subtitle);
    }

    items[n++] = item;
  }
  *count = n;
  return MPX_OK;
}

static MpxStatus append_continue_rows(MpxCatalogShelf *shelf,
                                      CatalogCollection rows) {
  if (!rows.xml) {
    MpxStatus st = mpx_json_find_value(rows.cursor, "Metadata", &rows.cursor);
    if (st != MPX_OK)
      return st == MPX_ERR_NOT_FOUND ? MPX_OK : st;
  }
  return append_items(rows, NULL, shelf->items, MPX_APP_MAX_ITEMS_PER_SHELF,
                      &shelf->item_count);
}

MpxStatus mpx_plex_load_continue_watching(MpxPlexClient *c, MpxApp *app) {
  if (!c || !app)
    return MPX_ERR_INVALID_ARG;
  CatalogCollection container;
  MpxStatus st = media_container(c, "/hubs/continueWatching", &container, NULL);
  if (st != MPX_OK)
    return st;
  MpxCatalogShelf shelf = {.heading = "Continue Watching"};
  /* PMS can return Hub[].Metadata, flat Metadata, or both. */
  if (!container.xml) {
    MpxStrSlice hubs, hub;
    st = mpx_json_find_value(container.cursor, "Hub", &hubs);
    if (st == MPX_OK) {
      bool first = true;
      while (shelf.item_count < MPX_APP_MAX_ITEMS_PER_SHELF &&
             (st = mpx_json_array_next(&hubs, &first, &hub)) == MPX_OK) {
        st = append_continue_rows(
            &shelf, (CatalogCollection){.cursor = hub, .first = true});
        if (st != MPX_OK)
          return st;
      }
    }
    if (st != MPX_OK && st != MPX_ERR_NOT_FOUND)
      return st;
  }
  if (shelf.item_count < MPX_APP_MAX_ITEMS_PER_SHELF) {
    st = append_continue_rows(&shelf, container);
    if (st != MPX_OK)
      return st;
  }
  if (shelf.item_count) {
    shelf.kind = shelf.items[0].kind;
  } else if (app->active_shelf == MPX_APP_CONTINUE_SHELF) {
    for (uint8_t i = 0; i < MPX_APP_LIBRARY_COUNT; ++i) {
      if (app->shelves[i].item_count) {
        app->active_shelf = i;
        break;
      }
    }
  }
  app->shelves[MPX_APP_CONTINUE_SHELF] = shelf;
  app->shelf_focus_col[MPX_APP_CONTINUE_SHELF] = 0;
  app->shelf_scroll_from[MPX_APP_CONTINUE_SHELF] = 0;
  app->shelf_scroll_to[MPX_APP_CONTINUE_SHELF] = 0;
  return MPX_OK;
}

static MpxStatus history_request(MpxPlexClient *c, const char *key,
                                 const char *method, const char *prefix) {
  if (!identifier(key))
    return MPX_ERR_INVALID_ARG;
  char path[128];
  int n = snprintf(path, sizeof(path), "%s%s", prefix, key);
  if (n < 0 || (size_t)n >= sizeof(path))
    return MPX_ERR_BUFFER_TOO_SMALL;
  return request(c, PMS, method, path, NULL);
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

MpxStatus mpx_plex_apply_detail_history(MpxPlexClient *c, MpxApp *app) {
  if (!c || !app || app->detail_shelf >= MPX_APP_SHELF_COUNT ||
      app->detail_col >= app->shelves[app->detail_shelf].item_count)
    return MPX_ERR_INVALID_ARG;
  const char *key =
      app->shelves[app->detail_shelf].items[app->detail_col].rating_key;
  MpxHistoryAction action = app->history_request;
  app->history_request = MPX_HISTORY_NONE;
  MpxStatus st;
  switch (action) {
  case MPX_HISTORY_WATCHED:
    st = mpx_plex_scrobble(c, key);
    break;
  case MPX_HISTORY_UNWATCHED:
    st = mpx_plex_unscrobble(c, key);
    break;
  case MPX_HISTORY_REMOVE:
    st = mpx_plex_remove_from_continue_watching(c, key);
    break;
  default:
    return MPX_ERR_INVALID_ARG;
  }
  app->history_failed = st == MPX_OK ? MPX_HISTORY_NONE : action;
  if (st == MPX_OK) {
    mpx_app_apply_history(app, key, action);
    mpx_app_set_screen(app, MPX_SCREEN_HOME);
  }
  return st;
}

static bool path_id(const char *key) {
  return identifier(key) && strcmp(key, ".") && strcmp(key, "..");
}

MpxStatus mpx_plex_load_markers(MpxPlexClient *c, const char *key,
                                MpxMarker *markers, size_t capacity,
                                size_t *out_count) {
  if (!c || !path_id(key) || !markers || !capacity || !out_count)
    return MPX_ERR_INVALID_ARG;
  *out_count = 0;
  char path[128];
  int n = snprintf(path, sizeof(path), "/library/metadata/%s?includeMarkers=1",
                   key);
  if (n < 0 || (size_t)n >= sizeof(path))
    return MPX_ERR_BUFFER_TOO_SMALL;
  CatalogCollection arr;
  MpxStatus st = collection(c, path, "Metadata", &arr, NULL);
  if (st != MPX_OK)
    return st;
  if (!arr.xml) {
    MpxStrSlice item;
    st = catalog_next(&arr, NULL, &item);
    if (st != MPX_OK)
      return st;
    st = mpx_json_find_value(item, "Marker", &arr.cursor);
    if (st != MPX_OK)
      return st == MPX_ERR_NOT_FOUND ? MPX_OK : st;
    arr.first = true;
  }
  MpxStatus (*number)(MpxStrSlice, const char *, uint64_t *) =
      arr.xml ? mpx_xml_find_attr_u64 : mpx_json_find_u64;
  size_t count = 0;
  while (count < capacity) {
    MpxStrSlice obj;
    st = catalog_next(&arr, "Marker", &obj);
    if (st == MPX_ERR_NOT_FOUND)
      break;
    if (st != MPX_OK)
      return st;
    char type[16];
    uint64_t start, end;
    if ((arr.xml ? mpx_xml_find_attr : mpx_json_find_str)(
            obj, "type", type, sizeof(type)) != MPX_OK ||
        (strcmp(type, "intro") && strcmp(type, "credits")) ||
        number(obj, "startTimeOffset", &start) != MPX_OK ||
        number(obj, "endTimeOffset", &end) != MPX_OK || start >= end ||
        end > UINT32_MAX)
      continue;
    markers[count++] = (MpxMarker){!strcmp(type, "intro") ? MPX_MARKER_INTRO
                                                          : MPX_MARKER_CREDITS,
                                   (uint32_t)start, (uint32_t)end};
  }
  *out_count = count;
  return MPX_OK;
}

MpxStatus mpx_plex_prepare_playback(MpxPlexClient *c, MpxApp *app,
                                    const MpxCatalogItem *item) {
  if (!c || !app || !item)
    return MPX_ERR_INVALID_ARG;
  app->marker_count = 0;
  app->scrobble = MPX_SCROBBLE_PENDING;
  if (item->kind != MPX_MEDIA_MOVIE && item->kind != MPX_MEDIA_TV)
    return MPX_OK;
  return mpx_plex_load_markers(c, item->rating_key, app->markers,
                               MPX_APP_MAX_MARKERS, &app->marker_count);
}

MpxStatus mpx_plex_auto_scrobble(MpxPlexClient *c, MpxApp *app,
                                 const MpxCatalogItem *item) {
  if (!c || !app || !item)
    return MPX_ERR_INVALID_ARG;
  if (app->scrobble != MPX_SCROBBLE_PENDING || !item->duration_ms ||
      (item->kind != MPX_MEDIA_MOVIE && item->kind != MPX_MEDIA_TV) ||
      app->player_pos_ms < item->duration_ms - item->duration_ms / 10u)
    return MPX_OK;
  MpxStatus st = mpx_plex_scrobble(c, item->rating_key);
  /* A timeout may have committed on PMS. Never increment twice on retry. */
  app->scrobble = st == MPX_OK ? MPX_SCROBBLE_DONE : MPX_SCROBBLE_FAILED;
  return st;
}

static MpxStatus load_lists(MpxPlexClient *c, const char *path, bool playlist,
                            MpxPlexListItem *items, size_t capacity,
                            size_t *out_count) {
  if (!c || !items || !capacity || !out_count)
    return MPX_ERR_INVALID_ARG;
  *out_count = 0;
  CatalogCollection arr;
  MpxStatus st = collection(c, path, "Metadata", &arr, NULL);
  if (st != MPX_OK)
    return st;
  size_t count = 0;
  while (count < capacity) {
    MpxStrSlice obj;
    st = catalog_next(&arr, playlist ? "Playlist" : "Directory", &obj);
    if (st == MPX_ERR_NOT_FOUND)
      break;
    if (st != MPX_OK)
      return st;
    MpxPlexListItem item = {0};
    st = catalog_id(arr.xml, obj, "ratingKey", item.rating_key);
    if (st == MPX_ERR_NOT_FOUND || st == MPX_ERR_PARSE)
      continue;
    if (st != MPX_OK)
      return st;
    if ((arr.xml ? mpx_xml_find_attr : mpx_json_find_str)(
            obj, "title", item.title, sizeof(item.title)) != MPX_OK ||
        !item.title[0])
      continue;
    uint64_t size = 0;
    st = (arr.xml ? mpx_xml_find_attr_u64 : mpx_json_find_u64_or_string)(
        obj, playlist ? "leafCount" : "childCount", &size);
    if ((st != MPX_OK && st != MPX_ERR_NOT_FOUND) || size > UINT32_MAX)
      continue;
    item.item_count = (uint32_t)size;
    items[count++] = item;
  }
  *out_count = count;
  return MPX_OK;
}

MpxStatus mpx_plex_load_collections(MpxPlexClient *c, const char *section,
                                    MpxPlexListItem *items, size_t capacity,
                                    size_t *out_count) {
  if (!path_id(section))
    return MPX_ERR_INVALID_ARG;
  char path[128];
  int n =
      snprintf(path, sizeof(path), "/library/sections/%s/collections", section);
  if (n < 0 || (size_t)n >= sizeof(path))
    return MPX_ERR_BUFFER_TOO_SMALL;
  return load_lists(c, path, false, items, capacity, out_count);
}

MpxStatus mpx_plex_load_playlists(MpxPlexClient *c, MpxPlexListItem *items,
                                  size_t capacity, size_t *out_count) {
  return load_lists(c, "/playlists", true, items, capacity, out_count);
}

MpxStatus mpx_plex_fetch_section_page(MpxPlexClient *c, const char *key,
                                      MpxMediaKind kind, uint32_t start,
                                      uint32_t size, MpxCatalogItem *items,
                                      size_t max_items, size_t *out_count,
                                      uint32_t *out_total) {
  if (!c || !path_id(key) || (unsigned)kind >= SECTION_TYPE_COUNT || !size ||
      !items || !out_count || !out_total)
    return MPX_ERR_INVALID_ARG;
  if (size > max_items)
    return MPX_ERR_BUFFER_TOO_SMALL;
  char path[128];
  int n = snprintf(path, sizeof(path),
                   "/library/sections/%s/all?X-Plex-Container-Start=%" PRIu32
                   "&X-Plex-Container-Size=%" PRIu32,
                   key, start, size);
  if (n < 0 || (size_t)n >= sizeof(path))
    return MPX_ERR_BUFFER_TOO_SMALL;
  CatalogCollection arr;
  uint32_t total;
  MpxStatus st = collection(c, path, "Metadata", &arr, &total);
  if (st != MPX_OK)
    return st;
  size_t count = 0;
  st = append_items(arr, &kind, items, size, &count);
  if (st != MPX_OK)
    return st;
  if (count && (start >= total || count > total - start))
    return MPX_ERR_PARSE;
  *out_count = count;
  *out_total = total;
  return MPX_OK;
}

static void merge_items(MpxCatalogShelf *shelf, const MpxCatalogItem *items,
                        size_t count) {
  for (size_t j = 0;
       j < count && shelf->item_count < MPX_APP_MAX_ITEMS_PER_SHELF; j++) {
    size_t i = 0;
    while (i < shelf->item_count &&
           strcmp(shelf->items[i].rating_key, items[j].rating_key))
      i++;
    if (i == shelf->item_count)
      shelf->item_count++;
    shelf->items[i] = items[j];
  }
}

static MpxStatus fetch_channels(MpxPlexClient *c, MpxCatalogShelf *shelf) {
  CatalogCollection arr;
  MpxStatus st;
  const MpxMediaKind live = MPX_MEDIA_LIVE_TV;
  MpxCatalogItem items[MPX_APP_MAX_ITEMS_PER_SHELF];
  size_t item_count = 0;
  /* Query real PMS Live TV DVRs -> EPG channels first; only fall back to the
   * emulator-only /livetv/epg path on local emulator hosts. */
  CatalogCollection dvr_arr;
  st = collection(c, "/livetv/dvrs", "Dvr", &dvr_arr, NULL);
  if (st == MPX_OK) {
    MpxStrSlice dvr_obj;
    if (catalog_next(&dvr_arr, "Dvr", &dvr_obj) == MPX_OK) {
      char lineup[128] = {0}, encoded[384] = {0}, ch_path[448];
      (void)(dvr_arr.xml ? mpx_xml_find_attr : mpx_json_find_str)(
          dvr_obj, "lineup", lineup, sizeof(lineup));
      if (lineup[0] &&
          percent_encode(lineup, encoded, sizeof(encoded)) == MPX_OK) {
        snprintf(ch_path, sizeof(ch_path), "/livetv/epg/channels?lineup=%s",
                 encoded);
      } else {
        copy_str_cap(ch_path, sizeof(ch_path), "/livetv/epg/channels");
      }
      st = collection(c, ch_path, "Channel", &arr, NULL);
      if (st == MPX_OK) {
        st = append_items(arr, &live, items, MPX_APP_MAX_ITEMS_PER_SHELF,
                          &item_count);
        if (st != MPX_OK)
          return st;
        merge_items(shelf, items, item_count);
      } else if (st == MPX_ERR_UNAUTHORIZED || st == MPX_ERR_IO ||
                 st == MPX_ERR_TIMEOUT) {
        return st;
      }
    }
  } else if (st == MPX_ERR_UNAUTHORIZED || st == MPX_ERR_IO ||
             st == MPX_ERR_TIMEOUT) {
    /* Live TV is optional: shared accounts and servers without a DVR return
     * 403/404 here, which must not discard the Movies/TV/Music shelves. */
    return st;
  }
  if (!shelf->item_count && is_local_emulator_url(c->server_base_url)) {
    st = collection(c, "/livetv/epg", "Metadata", &arr, NULL);
    if (st == MPX_OK) {
      st = append_items(arr, &live, items, MPX_APP_MAX_ITEMS_PER_SHELF,
                        &item_count);
      if (st != MPX_OK)
        return st;
      merge_items(shelf, items, item_count);
    } else if (st == MPX_ERR_UNAUTHORIZED || st == MPX_ERR_IO ||
               st == MPX_ERR_TIMEOUT) {
      return st;
    }
  }
  if (shelf->item_count && !shelf->section_key[0]) {
    shelf->kind = MPX_MEDIA_LIVE_TV;
    strcpy(shelf->heading, "Live TV");
  }
  return MPX_OK;
}

typedef struct {
  char key[16], title[32];
  MpxMediaKind kind;
} LibrarySection;

static size_t order_sections(MpxPlexClient *c, LibrarySection *sections,
                             size_t count) {
  MpxPlexPinnedSource pins[MPX_PLEX_MAX_PINNED_SOURCES];
  size_t pin_count;
  if (mpx_plex_fetch_pinned_sources(c, pins, MPX_PLEX_MAX_PINNED_SOURCES,
                                    &pin_count) != MPX_OK)
    return 0;
  /* Move each match to the end of the pinned prefix. The remaining sections
   * retain PMS order, and duplicate pins cannot select the same shelf twice. */
  size_t pinned = 0;
  for (size_t i = 0; i < pin_count; ++i) {
    if (strcmp(pins[i].machine_id, c->machine_id) ||
        strcmp(pins[i].provider_id, library_id))
      continue;
    for (size_t j = pinned; j < count; ++j) {
      if (strcmp(pins[i].directory_id, sections[j].key))
        continue;
      LibrarySection match = sections[j];
      memmove(sections + pinned + 1, sections + pinned,
              (j - pinned) * sizeof(match));
      sections[pinned++] = match;
      break;
    }
  }
  return pinned;
}

static MpxStatus fetch_catalog(MpxPlexClient *c, MpxApp *app) {
  if (!c || !app || !identifier(c->token))
    return MPX_ERR_INVALID_ARG;
  CatalogCollection arr;
  MpxStatus st = collection(c, "/library/sections", "Directory", &arr, NULL);
  if (st != MPX_OK)
    return st;
  LibrarySection sections[32];
  size_t count = 0;
  while (count < sizeof(sections) / sizeof(*sections)) {
    MpxStrSlice obj;
    st = catalog_next(&arr, "Directory", &obj);
    if (st == MPX_ERR_NOT_FOUND)
      break;
    if (st != MPX_OK)
      return st;
    char type[24];
    MpxStatus (*str)(MpxStrSlice, const char *, char *, size_t) =
        arr.xml ? mpx_xml_find_attr : mpx_json_find_str;
    if (str(obj, "type", type, sizeof(type)) != MPX_OK)
      return MPX_ERR_PARSE;
    size_t kind = 0;
    while (kind < SECTION_TYPE_COUNT && strcmp(type, section_types[kind]))
      ++kind;
    if (kind == SECTION_TYPE_COUNT)
      continue;
    LibrarySection *section = &sections[count++];
    section->kind = (MpxMediaKind)kind;
    st = catalog_id(arr.xml, obj, "key", section->key);
    if (st != MPX_OK)
      return st;
    /* Leave one byte of lookahead to avoid splitting UTF-8 in a pin title. */
    char title[sizeof(section->title) + 1];
    if (str(obj, "title", title, sizeof(title)) != MPX_OK || !title[0])
      strcpy(title, section->key);
    size_t len = sizeof(section->title) - 1;
    if (strlen(title) > len) {
      while (len && ((unsigned char)title[len] & 0xc0u) == 0x80u)
        --len;
      title[len] = 0;
    }
    strcpy(section->title, title);
  }
  size_t pinned = order_sections(c, sections, count);
  MpxCatalogShelf shelves[MPX_APP_LIBRARY_COUNT] = {0};
  MpxCatalogShelf *live = NULL;
  size_t used = 0;
  for (; used < count && used < MPX_APP_LIBRARY_COUNT; ++used) {
    MpxCatalogShelf *shelf = &shelves[used];
    shelf->kind = sections[used].kind;
    shelf->pinned = used < pinned;
    strcpy(shelf->heading, sections[used].title);
    strcpy(shelf->section_key, sections[used].key);
    uint32_t total;
    st = mpx_plex_fetch_section_page(
        c, shelf->section_key, shelf->kind, 0, MPX_APP_MAX_ITEMS_PER_SHELF,
        shelf->items, MPX_APP_MAX_ITEMS_PER_SHELF, &shelf->item_count, &total);
    if (st != MPX_OK)
      return st;
    if (shelf->kind == MPX_MEDIA_LIVE_TV)
      live = shelf;
  }
  if (live || used < MPX_APP_LIBRARY_COUNT) {
    st = fetch_channels(c, live ? live : &shelves[used]);
    if (st != MPX_OK)
      return st;
  }
  size_t active = 0;
  while (active < MPX_APP_LIBRARY_COUNT && !shelves[active].item_count)
    active++;
  if (active == MPX_APP_LIBRARY_COUNT)
    return MPX_ERR_NOT_FOUND;
  memcpy(app->shelves, shelves, sizeof(shelves));
  memset(&app->shelves[MPX_APP_CONTINUE_SHELF], 0, sizeof(*shelves));
  memset(app->shelf_focus_col, 0, sizeof(app->shelf_focus_col));
  memset(app->shelf_scroll_from, 0, sizeof(app->shelf_scroll_from));
  memset(app->shelf_scroll_to, 0, sizeof(app->shelf_scroll_to));
  app->is_demo_mode = false;
  app->active_shelf = (uint8_t)active;
  app->authenticated = true;
  return mpx_app_set_screen(app, MPX_SCREEN_HOME);
}

MpxStatus mpx_plex_fetch_catalog(MpxPlexClient *c, MpxApp *app) {
  MpxStatus st = fetch_catalog(c, app);
  if (st == MPX_ERR_UNAUTHORIZED)
    app->authenticated = false;
  return st;
}

MpxStatus mpx_plex_start_playback(MpxPlexClient *c, MpxMediaHal *media,
                                  const char *key, MpxMediaKind kind,
                                  uint64_t start) {
  if (!c || !media || !media->open_stream || !media->play || !identifier(key) ||
      !identifier(c->token) ||
      unsafe_server(c->auth_base_url, c->server_base_url))
    return MPX_ERR_INVALID_ARG;
  char url[MPX_HLS_URI_MAX];
  MpxStatus st =
      mpx_hls_build_plex_start_url(c->server_base_url, key, c->client_id,
                                   c->token, 4000, 1280, 720, url, sizeof(url));
  if (st != MPX_OK)
    return st;
  if (start) {
    size_t len = strlen(url);
    int n = snprintf(url + len, sizeof(url) - len, "&offset=%" PRIu64 ".%03u",
                     start / 1000, (unsigned)(start % 1000));
    if (n < 0 || (size_t)n >= sizeof(url) - len)
      return MPX_ERR_BUFFER_TOO_SMALL;
  }
  st = media->open_stream(media->ctx, kind, url, start);
  if (st == MPX_ERR_UNAUTHORIZED)
    unauthorized(c);
  return st == MPX_OK ? media->play(media->ctx) : st;
}

MpxStatus mpx_plex_report_timeline(MpxPlexClient *c, const char *key,
                                   const char *state, uint64_t pos,
                                   uint64_t duration) {
  if (!c || !identifier(key) || !state || !duration || !identifier(c->token) ||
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
  return request(c, PMS, "GET", path, NULL);
}

static const char library_provider[] = "/com.plexapp.plugins.library";

MpxStatus mpx_plex_build_source_uri(const char *machine_id, const char *key,
                                    char *out, size_t cap) {
  if (!identifier(machine_id) || !identifier(key) || !out || !cap)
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
  return request_at(c, RESOURCES, base, method, "/rooms", json, body);
}

static MpxStatus room_value(MpxStrSlice obj, const char *key,
                            MpxStrSlice *val) {
  MpxStatus st = mpx_json_find_value(obj, key, val);
  if (st == MPX_OK && val->len == 4 && !memcmp(val->ptr, "null", 4))
    return MPX_ERR_NOT_FOUND;
  return st;
}

/* Never match or trust a truncated source URI, URL or hostname. */
static MpxStatus room_string(MpxStrSlice obj, const char *key, char *out,
                             size_t cap) {
  MpxStrSlice val;
  MpxStatus st = room_value(obj, key, &val);
  if (st == MPX_ERR_NOT_FOUND)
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
  uint64_t port = 443;
  MpxStrSlice val;
  st = room_value(obj, "syncplayPort", &val);
  if (st == MPX_OK)
    st = mpx_json_find_u64(obj, "syncplayPort", &port);
  if ((st != MPX_OK && st != MPX_ERR_NOT_FOUND) || !port || port > UINT16_MAX)
    return MPX_ERR_PARSE;
  int n = port == 443 ? snprintf(url, cap, "https://%s", host)
                      : snprintf(url, cap, "https://%s:%" PRIu64, host, port);
  if (n < 0 || (size_t)n >= cap)
    return MPX_ERR_BUFFER_TOO_SMALL;
  return parse_origin(url, &parts) ? MPX_OK : MPX_ERR_PARSE;
}

static MpxStatus read_room(MpxStrSlice obj, MpxPlexRoom *out) {
  MpxPlexRoom room = {0};
  MpxStatus st = read_id(obj, "code", room.code, sizeof(room.code));
  if (st == MPX_ERR_NOT_FOUND)
    st = read_id(obj, "id", room.code, sizeof(room.code));
  if (st != MPX_OK)
    return st == MPX_ERR_NOT_FOUND ? MPX_ERR_PARSE : st;
  MpxStrSlice val;
  st = room_value(obj, "title", &val);
  if (st == MPX_OK)
    st = mpx_json_find_str(obj, "title", room.title, sizeof(room.title));
  if (st != MPX_OK && st != MPX_ERR_NOT_FOUND)
    return st;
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
    while (room.user_count < MPX_PLEX_MAX_ROOM_USERS &&
           mpx_json_array_next(&users_arr, &ufirst, &uobj) == MPX_OK) {
      MpxPlexRoomUser u = {0};
      (void)mpx_json_find_u64(uobj, "id", &u.plex_user_id);
      (void)mpx_json_find_str(uobj, "username", u.username, sizeof(u.username));
      if (mpx_json_find_str(uobj, "title", u.display_name,
                            sizeof(u.display_name)) != MPX_OK ||
          !u.display_name[0]) {
        if (mpx_json_find_str(uobj, "friendlyName", u.display_name,
                              sizeof(u.display_name)) != MPX_OK ||
            !u.display_name[0]) {
          copy_str_cap(u.display_name, sizeof(u.display_name), u.username);
        }
      }
      if (!u.username[0])
        copy_str_cap(u.username, sizeof(u.username), u.display_name);
      if (u.plex_user_id || u.username[0] || u.display_name[0])
        room.users[room.user_count++] = u;
    }
  }
  (void)mpx_json_find_u64(obj, "createdBy", &room.created_by);
  *out = room;
  return MPX_OK;
}

/* When a host leaves, Plex takes only the host off the room and keeps listing
 * it to everyone invited until it expires. With nobody else there, there is
 * nothing to join. */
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
                               const char *local_device_id) {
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
      copy_str_cap(seat->participant.device_id,
                   sizeof(seat->participant.device_id),
                   u->username[0] ? u->username : u->display_name);
      seat->participant.can_create_room = (i == 0);
      seat->participant.is_present = true;
      copy_str_cap(seat->display_name, sizeof(seat->display_name),
                   u->display_name[0] ? u->display_name : u->username);
      seat->ready = false;
      if (local_device_id && local_device_id[0] &&
          (!strcmp(seat->participant.device_id, local_device_id) ||
           !strcmp(seat->display_name, local_device_id))) {
        app->local_seat_index = app->seat_count;
        found_local = true;
      }
      app->seat_count++;
    }
  }
  if (!found_local && local_device_id && local_device_id[0] &&
      app->seat_count < 8u) {
    MpxRoomSeat *seat = &app->seats[app->seat_count];
    copy_str_cap(seat->participant.device_id,
                 sizeof(seat->participant.device_id), local_device_id);
    copy_str_cap(seat->display_name, sizeof(seat->display_name),
                 local_device_id);
    seat->participant.can_create_room = (app->seat_count == 0u);
    seat->participant.is_present = true;
    seat->ready = false;
    app->local_seat_index = app->seat_count;
    app->seat_count++;
  }
}

MpxStatus mpx_plex_leave_room(MpxPlexClient *c, const char *together,
                              const char *room_code) {
  if (!c || !together || !identifier(room_code))
    return MPX_ERR_INVALID_ARG;
  char base[256];
  MpxStatus st = endpoint(together, false, base);
  if (st != MPX_OK)
    return st;
  MpxUrlParts origin;
  if (!parse_origin(base, &origin))
    return MPX_ERR_INVALID_ARG;
  char path[128];
  bool is_live = plex_tv(origin.host);
  int n = is_live ? snprintf(path, sizeof(path), "/rooms/%s", room_code)
                  : snprintf(path, sizeof(path), "/rooms/%s/leave", room_code);
  if (n < 0 || (size_t)n >= sizeof(path))
    return MPX_ERR_BUFFER_TOO_SMALL;
  return request_at(c, RESOURCES, base, is_live ? "DELETE" : "POST", path, NULL,
                    NULL);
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
  if (mpx_json_find_value(body, "rooms", &arr) != MPX_OK)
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

MpxStatus mpx_plex_create_room_for_media(MpxPlexClient *c, const char *together,
                                         const char *title, const char *source,
                                         MpxPlexRoom *room) {
  if (!room)
    return MPX_ERR_INVALID_ARG;
  static const char prefix[] = "{\"title\":\"",
                    middle[] = "\",\"sourceUri\":\"", end[] = "\"}";
  char json[sizeof(prefix) + sizeof(middle) + sizeof(end) +
            6 * (sizeof(room->title) + sizeof(room->source_uri))];
  bool media = (title && *title) || (source && *source);
  if (media) {
    if (!title || !source)
      return MPX_ERR_INVALID_ARG;
    if (strlen(title) >= sizeof(room->title) ||
        strlen(source) >= sizeof(room->source_uri))
      return MPX_ERR_BUFFER_TOO_SMALL;
    memcpy(json, prefix, sizeof(prefix) - 1);
    char *p = escape_json(json + sizeof(prefix) - 1, title);
    memcpy(p, middle, sizeof(middle) - 1);
    p = escape_json(p + sizeof(middle) - 1, source);
    memcpy(p, end, sizeof(end));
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
  if (!c || c->ws_connected || !identifier(room) || !identifier(c->token) ||
      !c->net.ws_connect || !c->net.ws_send || !c->net.ws_close ||
      !c->net.ws_poll)
    return MPX_ERR_INVALID_ARG;
  if (source_uri && strlen(source_uri) >= sizeof(c->ws_source_uri))
    return MPX_ERR_BUFFER_TOO_SMALL;
  char url[560], hello[256];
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
                   plex ? "" : "?X-Plex-Token=", plex ? "" : account_token(c));
  if (n < 0 || (size_t)n >= sizeof(url))
    return MPX_ERR_BUFFER_TOO_SMALL;
  n = snprintf(hello, sizeof(hello),
               "{\"Hello\":{\"version\":\"1.6.4\",\"username\":\"%s\",\"room\":"
               "{\"name\":\"%s\"}}}",
               c->client_id, room);
  if (n < 0 || (size_t)n >= sizeof(hello))
    return MPX_ERR_BUFFER_TOO_SMALL;
  MpxStatus st = c->net.ws_connect(c->net.ctx, url, &c->ws_handle);
  if (st != MPX_OK)
    return st;
  c->ws_connected = true;
  c->ws_last_command = 0;
  c->ws_clock_started = false;
  c->ws_last_rx_ms = c->ws_ping_sent_ms = 0;
  c->ws_measured = c->ws_has_local_position = c->ws_stamp_pending = false;
  c->ws_round_trip_ms = c->ws_forward_ms = 0;
  copy_str_cap(c->ws_room, sizeof(c->ws_room), room);
  copy_str_cap(c->ws_source_uri, sizeof(c->ws_source_uri),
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
    char *p = escape_json(set_file + sizeof(file_prefix) - 1, c->ws_source_uri);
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

/* Decode decimal seconds directly so position never depends on locale. */
static MpxStatus milliseconds(MpxStrSlice value, uint64_t *out) {
  uint64_t n = 0;
  size_t i = 0;
  while (i < value.len && value.ptr[i] >= '0' && value.ptr[i] <= '9') {
    unsigned d = (unsigned)(value.ptr[i++] - '0');
    if (n > (UINT64_MAX - d) / 10)
      return MPX_ERR_PARSE;
    n = n * 10 + d;
  }
  if (!i || n > UINT64_MAX / 1000)
    return MPX_ERR_PARSE;
  n *= 1000;
  if (i < value.len) {
    if (value.ptr[i++] != '.' || i == value.len)
      return MPX_ERR_PARSE;
    for (unsigned scale = 100; i < value.len; i++, scale /= 10) {
      unsigned d = (unsigned)(value.ptr[i] - '0');
      if (d > 9 || n > UINT64_MAX - d * scale)
        return MPX_ERR_PARSE;
      n += d * scale;
    }
  }
  *out = n;
  return MPX_OK;
}

static MpxRoomSeat *find_seat(MpxApp *app, const char *username) {
  if (!app || !username || !username[0])
    return NULL;
  for (size_t i = 0; i < app->seat_count && i < 8u; ++i) {
    if (!strcmp(app->seats[i].participant.device_id, username) ||
        !strcmp(app->seats[i].display_name, username))
      return &app->seats[i];
  }
  return NULL;
}

static MpxRoomSeat *find_or_add_seat(MpxPlexClient *c, MpxApp *app,
                                     const char *username) {
  if (!app || !username || !username[0])
    return NULL;
  bool is_local = c && c->client_id[0] && !strcmp(username, c->client_id);
  for (size_t i = 0; i < app->seat_count && i < 8u; ++i) {
    if (!strcmp(app->seats[i].participant.device_id, username) ||
        !strcmp(app->seats[i].display_name, username)) {
      if (is_local)
        app->local_seat_index = i;
      return &app->seats[i];
    }
  }
  if (app->seat_count >= 8u)
    return NULL;
  size_t idx = app->seat_count++;
  MpxRoomSeat *seat = &app->seats[idx];
  memset(seat, 0, sizeof(*seat));
  copy_str_cap(seat->participant.device_id, sizeof(seat->participant.device_id),
               username);
  copy_str_cap(seat->display_name, sizeof(seat->display_name), username);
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
  bool ufirst = true;
  char username[MPX_DEVICE_ID_MAX];
  MpxStrSlice uval;
  while (mpx_json_object_next(&room_users, &ufirst, username, sizeof(username),
                              &uval) == MPX_OK) {
    MpxRoomSeat *seat = find_or_add_seat(c, app, username);
    if (!seat)
      continue;
    seat->participant.is_present = true;
    bool ready = false;
    if (mpx_json_find_bool(uval, "isReady", &ready) == MPX_OK) {
      seat->ready = ready;
    } else {
      MpxStrSlice rval;
      if (mpx_json_find_value(uval, "isReady", &rval) == MPX_OK &&
          rval.len == 4 && !memcmp(rval.ptr, "null", 4))
        seat->ready = false;
    }
  }
}

static void apply_ws_set(MpxPlexClient *c, MpxApp *app, MpxStrSlice set_obj) {
  if (!app)
    return;
  MpxStrSlice ready_obj;
  if (mpx_json_find_value(set_obj, "ready", &ready_obj) == MPX_OK) {
    char username[MPX_DEVICE_ID_MAX] = {0};
    if (mpx_json_find_str(ready_obj, "username", username, sizeof(username)) ==
            MPX_OK &&
        username[0]) {
      MpxRoomSeat *seat = find_or_add_seat(c, app, username);
      if (seat) {
        seat->participant.is_present = true;
        bool ready = false;
        if (mpx_json_find_bool(ready_obj, "isReady", &ready) == MPX_OK)
          seat->ready = ready;
        else
          seat->ready = false;
      }
    }
  }
  MpxStrSlice user_obj;
  if (mpx_json_find_value(set_obj, "user", &user_obj) == MPX_OK) {
    bool ufirst = true;
    char username[MPX_DEVICE_ID_MAX];
    MpxStrSlice info;
    while (mpx_json_object_next(&user_obj, &ufirst, username, sizeof(username),
                                &info) == MPX_OK) {
      MpxStrSlice ev;
      if (mpx_json_find_value(info, "event", &ev) != MPX_OK)
        continue;
      bool left = false, joined = false;
      if (mpx_json_find_bool(ev, "left", &left) == MPX_OK && left) {
        MpxRoomSeat *seat = find_seat(app, username);
        if (seat) {
          seat->participant.is_present = false;
          seat->ready = false;
        }
      } else if (mpx_json_find_bool(ev, "joined", &joined) == MPX_OK &&
                 joined) {
        MpxRoomSeat *seat = find_or_add_seat(c, app, username);
        if (seat)
          seat->participant.is_present = true;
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
      milliseconds(value, &server) != MPX_OK || sent > now ||
      now - sent > MAX_ROUND_TRIP_MS)
    return;
  /* Each stamp measures one trip, however often a server repeats it. */
  c->ws_stamp_pending = false;
  double trip = (double)(now - sent);
  c->ws_average_ms =
      c->ws_measured ? c->ws_average_ms * 0.85 + trip * 0.15 : trip;
  c->ws_measured = true;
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

static MpxStatus acknowledge_state(MpxPlexClient *c, MpxStrSlice state,
                                   const MpxSyncEvent *event, uint64_t server) {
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
  uint64_t position = reported_position(c, event, server);
  char json[384];
  int n =
      snprintf(json, sizeof(json),
               "{\"State\":{\"playstate\":{\"paused\":%s,\"position\":%" PRIu64
               ".%03u,\"doSeek\":false},\"ignoringOnTheFly\":"
               "{\"client\":0,\"server\":%" PRIu64 "}%s}}",
               event->paused ? "true" : "false", position / 1000,
               (unsigned)(position % 1000), server, tail);
  if (n < 0 || (size_t)n >= sizeof(json))
    return MPX_ERR_BUFFER_TOO_SMALL;
  if (tail[0])
    c->ws_stamp_pending = true;
  return send_json(c, json, (size_t)n);
}

static MpxStatus map_command(MpxPlexClient *c, const MpxSyncState *sync,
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
  if (!explicit_id || server) {
    st = acknowledge_state(c, state, event, server);
    if (st != MPX_OK)
      return st;
  }
  if (explicit_id)
    return MPX_OK;

  /* Live counters acknowledge changes, they are not command IDs. */
  event->command_id = sync ? sync->command_id : c->ws_last_command;
  if (server) {
    if (event->command_id == UINT64_MAX)
      return MPX_ERR_CAPACITY;
    event->command_id++;
  } else if (client) {
    if (client != event->command_id)
      return MPX_ERR_INCOMPLETE;
    memcpy(event->from_device_id,
           sync && sync->local_device_id[0] ? sync->local_device_id
                                            : c->client_id,
           sizeof(event->from_device_id));
  } else if (sync && sync->authority == MPX_AUTH_CLAIMED)
    return MPX_ERR_INCOMPLETE;
  return MPX_OK;
}

static MpxStatus decode_frame(MpxPlexClient *c, const MpxSyncState *sync,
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
    st = mpx_json_find_str(playstate, "setBy", event.from_device_id,
                           sizeof(event.from_device_id));
    if (st != MPX_OK)
      return st;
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
