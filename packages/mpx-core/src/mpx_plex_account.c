#include "mpx_plex_internal.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* The Plex account: pinned libraries, Home profiles, servers, friends and the
 * watchlist. */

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
  MpxStatus st = mpx_px_request_at(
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
    if (value.ptr || mpx_px_read_id(entry, "type", type, sizeof(type)) != MPX_OK ||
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
  if (mpx_px_read_id(obj, "machineIdentifier", source->machine_id,
              sizeof(source->machine_id)) != MPX_OK ||
      mpx_px_read_id(obj, "providerIdentifier", source->provider_id,
              sizeof(source->provider_id)) != MPX_OK ||
      mpx_px_read_id(obj, "directoryID", source->directory_id,
              sizeof(source->directory_id)) != MPX_OK)
    return false;
  (void)mpx_json_find_str(obj, "title", source->title, sizeof(source->title));
  (void)mpx_json_find_str(obj, "sourceType", source->source_type,
                          sizeof(source->source_type));
  (void)mpx_json_find_str(obj, "key", source->key, sizeof(source->key));
  return true;
}

MpxStatus mpx_plex_know_account(MpxPlexClient *c) {
  if (!c)
    return MPX_ERR_INVALID_ARG;
  if (c->account_id)
    return MPX_OK;
  SidebarSettings settings;
  MpxStatus st = read_sidebar(c, &settings);
  return c->account_id ? MPX_OK : st != MPX_OK ? st : MPX_ERR_NOT_FOUND;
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
  strcpy(mpx_px_escape_json(buf + strlen(prefix), src), suffix);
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
  *mpx_px_escape_json(title, source->title) = 0;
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
      !mpx_px_identifier(source->machine_id) || !mpx_px_identifier(source->provider_id) ||
      !mpx_px_identifier(source->directory_id))
    return MPX_ERR_INVALID_ARG;
  if (pin && (!memchr(source->title, 0, sizeof(source->title)) ||
              !memchr(source->source_type, 0, sizeof(source->source_type)) ||
              !mpx_px_identifier(source->source_type)))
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
  return mpx_px_request_at(c, SETTINGS, clients_url(c), "POST",
                    "/api/v2/user/settings?sharedSettings=1", buf, NULL);
}


/* ---- Profiles, servers and friends ---------------------------------------- */

static void read_text(MpxStrSlice obj, const char *key, char *out, size_t cap) {
  if (mpx_json_find_str(obj, key, out, cap) != MPX_OK)
    out[0] = 0;
  mpx_copy_text(out, cap, out);
}

MpxStatus mpx_plex_load_profiles(MpxPlexClient *c, MpxPerson *people,
                                 size_t cap, size_t *out_count) {
  if (!c || !people || !out_count)
    return MPX_ERR_INVALID_ARG;
  *out_count = 0;
  MpxStrSlice body, users, user;
  MpxStatus st = mpx_px_request_at(c, RESOURCES, c->auth_base_url, "GET",
                                   "/api/v2/home/users", NULL, &body);
  /* Accounts outside a Plex Home answer 400 or 404. */
  if (st == MPX_ERR_NOT_FOUND ||
      (st == MPX_ERR_PROTOCOL && c->last_status == 400))
    return MPX_OK;
  if (st != MPX_OK)
    return st;
  if (mpx_json_find_list(body, "users", &users) != MPX_OK)
    return MPX_ERR_PARSE;
  bool first = true;
  while (*out_count < cap &&
         mpx_json_array_next(&users, &first, &user) == MPX_OK) {
    MpxPerson person = {0};
    (void)mpx_json_find_u64(user, "id", &person.id);
    if (mpx_px_read_id(user, "uuid", person.key, sizeof(person.key)) != MPX_OK)
      continue;
    read_text(user, "title", person.name, sizeof(person.name));
    if (!person.name[0])
      read_text(user, "username", person.name, sizeof(person.name));
    (void)mpx_json_find_bool(user, "protected", &person.locked);
    person.chosen = person.id && person.id == c->account_id;
    if (person.name[0])
      people[(*out_count)++] = person;
  }
  return MPX_OK;
}

MpxStatus mpx_plex_switch_profile(MpxPlexClient *c, const char *uuid,
                                  const char *pin) {
  if (!c || !mpx_px_identifier(uuid) || (pin && pin[0] && strlen(pin) != 4))
    return MPX_ERR_INVALID_ARG;
  char path[160];
  snprintf(path, sizeof(path), "/api/v2/home/users/%.64s/switch%s%s", uuid,
           pin && pin[0] ? "?pin=" : "", pin && pin[0] ? pin : "");
  MpxStrSlice body;
  MpxStatus st = mpx_px_request_at(c, RESOURCES, c->auth_base_url, "POST", path,
                                   NULL, &body);
  if (st != MPX_OK)
    return st;
  char token[sizeof(c->token)];
  st = mpx_px_read_id(body, "authToken", token, sizeof(token));
  if (st != MPX_OK)
    return st;
  (void)mpx_json_find_u64(body, "id", &c->account_id);
  read_text(body, "title", c->account_name, sizeof(c->account_name));
  if (!c->account_name[0])
    read_text(body, "username", c->account_name, sizeof(c->account_name));
  /* Discovery trades the account token for this profile's server token. */
  memcpy(c->account_token, token, sizeof(token));
  memcpy(c->token, token, sizeof(token));
  return MPX_OK;
}

MpxStatus mpx_plex_load_servers(MpxPlexClient *c, MpxPerson *people, size_t cap,
                                size_t *out_count) {
  if (!c || !people || !out_count)
    return MPX_ERR_INVALID_ARG;
  *out_count = 0;
  MpxStrSlice arr, obj;
  MpxStatus st = mpx_px_request_at(
      c, RESOURCES, c->auth_base_url, "GET",
      "/api/v2/resources?includeHttps=1&includeRelay=1", NULL, &arr);
  if (st != MPX_OK)
    return st;
  bool first = true;
  while (*out_count < cap &&
         (st = mpx_json_array_next(&arr, &first, &obj)) == MPX_OK) {
    char provides[64];
    MpxPerson server = {0};
    read_text(obj, "provides", provides, sizeof(provides));
    if (strstr(provides, "server") == NULL ||
        mpx_px_read_id(obj, "clientIdentifier", server.key,
                       sizeof(server.key)) != MPX_OK)
      continue;
    read_text(obj, "name", server.name, sizeof(server.name));
    if (!server.name[0])
      mpx_copy_text(server.name, sizeof(server.name), server.key);
    server.chosen = !strcmp(server.key, c->machine_id);
    people[(*out_count)++] = server;
  }
  return st == MPX_ERR_NOT_FOUND ? MPX_OK : st;
}

MpxStatus mpx_plex_load_friends(MpxPlexClient *c, MpxPerson *people, size_t cap,
                                size_t *out_count) {
  if (!c || !people || !out_count)
    return MPX_ERR_INVALID_ARG;
  *out_count = 0;
  MpxStrSlice cursor, tag;
  MpxStatus st = mpx_px_request_at(c, RESOURCES, c->auth_base_url, "GET",
                                   "/api/users", NULL, &cursor);
  if (st != MPX_OK)
    return st;
  if (mpx_xml_next_tag(&cursor, "MediaContainer", &tag) != MPX_OK)
    return MPX_ERR_PARSE;
  while (*out_count < cap &&
         mpx_xml_next_tag(&cursor, "User", &tag) == MPX_OK) {
    MpxPerson person = {0};
    if (mpx_xml_find_attr_u64(tag, "id", &person.id) != MPX_OK || !person.id)
      continue;
    if (mpx_xml_find_attr(tag, "title", person.name, sizeof(person.name)) !=
            MPX_OK ||
        !person.name[0])
      (void)mpx_xml_find_attr(tag, "username", person.name,
                              sizeof(person.name));
    mpx_copy_text(person.name, sizeof(person.name), person.name);
    if (person.name[0])
      people[(*out_count)++] = person;
  }
  return MPX_OK;
}

MpxStatus mpx_plex_invite(MpxPlexClient *c, const char *together,
                          const char *room, uint64_t user_id) {
  if (!c || !together || !mpx_px_identifier(room) || !user_id)
    return MPX_ERR_INVALID_ARG;
  char path[MPX_APP_ROOM_CODE_MAX + 24], json[48], base[256];
  mpx_copy_text(base, sizeof(base), together);
  size_t len = strlen(base);
  if (len && base[len - 1] == '/')
    base[len - 1] = 0;
  snprintf(path, sizeof(path), "/rooms/%s/invite", room);
  snprintf(json, sizeof(json), "{\"users\":[%" PRIu64 "]}", user_id);
  return mpx_px_request_at(c, RESOURCES, base, "POST", path, json, NULL);
}

/* ---- Watchlist ------------------------------------------------------------ */

const char *mpx_plex_discover_url(const MpxPlexClient *c) {
  return strcmp(clients_url(c), c->auth_base_url)
             ? "https://discover.provider.plex.tv"
             : c->auth_base_url;
}

const char *mpx_plex_discover_id(const char *guid) {
  if (!guid || strncmp(guid, "plex://", 7))
    return NULL;
  const char *id = strrchr(guid, '/');
  return id && mpx_px_path_id(id + 1) ? id + 1 : NULL;
}

MpxStatus mpx_plex_watchlisted(MpxPlexClient *c, const char *id, bool *on) {
  if (!c || !mpx_px_path_id(id) || !on)
    return MPX_ERR_INVALID_ARG;
  *on = false;
  char path[128];
  snprintf(path, sizeof(path), "/library/metadata/%.48s/userState", id);
  MpxStrSlice body, container, state, at;
  MpxStatus st = mpx_px_request_at(c, RESOURCES, mpx_plex_discover_url(c),
                                   "GET", path, NULL, &body);
  if (st == MPX_OK) {
    if (mpx_json_find_value(body, "MediaContainer", &container) != MPX_OK ||
        mpx_json_find_value(container, "UserState", &state) != MPX_OK)
      return MPX_ERR_PARSE;
    *on = mpx_json_find_value(state, "watchlistedAt", &at) == MPX_OK &&
          at.len && at.ptr[0] != 'n';
  }
  return st;
}

MpxStatus mpx_plex_set_watchlisted(MpxPlexClient *c, const char *id, bool on) {
  if (!c || !mpx_px_path_id(id))
    return MPX_ERR_INVALID_ARG;
  char path[128];
  snprintf(path, sizeof(path), "/actions/%s?ratingKey=%.48s",
           on ? "addToWatchlist" : "removeFromWatchlist", id);
  return mpx_px_request_at(c, RESOURCES, mpx_plex_discover_url(c), "PUT", path,
                           NULL, NULL);
}

MpxStatus mpx_plex_find_watchlisted(MpxPlexClient *c,
                                    const MpxCatalogItem *entry,
                                    MpxCatalogItem *out) {
  if (!c || !entry || !out)
    return MPX_ERR_INVALID_ARG;
  char query[3 * MPX_APP_TITLE_MAX], path[1024];
  MpxStatus st = mpx_px_percent_encode(entry->title, query, sizeof(query));
  if (st != MPX_OK)
    return st;
  CatalogCollection hubs;
  st = MPX_ERR_BUFFER_TOO_SMALL;
  for (int limit = 8; limit && st == MPX_ERR_BUFFER_TOO_SMALL; limit /= 2) {
    snprintf(path, sizeof(path), "/hubs/search?query=%s&limit=%d&" MPX_PX_TRIM,
             query, limit, mpx_px_no_logos(c));
    st = mpx_px_collection(c, path, "Hub", &hubs, NULL);
  }
  if (st != MPX_OK)
    return st;
  MpxStrSlice hub, rows, row;
  while (!hubs.xml && mpx_px_catalog_next(&hubs, NULL, &hub) == MPX_OK) {
    bool first = true;
    if (mpx_json_find_value(hub, "Metadata", &rows) != MPX_OK)
      continue;
    while (mpx_json_array_next(&rows, &first, &row) == MPX_OK) {
      char guid[72];
      read_text(row, "guid", guid, sizeof(guid));
      const char *id = mpx_plex_discover_id(guid);
      if (id && !strcmp(id, entry->rating_key) &&
          mpx_px_read_item(false, row, MPX_ITEM_UNKNOWN, out) == MPX_OK)
        return MPX_OK;
    }
  }
  return MPX_ERR_NOT_FOUND;
}
