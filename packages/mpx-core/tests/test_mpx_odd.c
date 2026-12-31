/* What a server says about one title, library or person can make no sense. Only
 * that is missing then: never the list it is in, its page or the app. */
#include "mpx_app.h"
#include "mpx_plex.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(ok, what)                                                        \
  do {                                                                         \
    if (!(ok)) {                                                               \
      fprintf(stderr, "FAIL: %s (%s:%d): %s\n", what, __FILE__, __LINE__,      \
              #ok);                                                            \
      ++failures;                                                              \
    }                                                                          \
  } while (0)
static unsigned failures;

/* What no list should hold. */
#define NONSENSE "{\"odd\":true},7,null,\"text\",[[]],"

typedef struct {
  const char *path, *body;
} Answer;
static const Answer *answers;
static size_t answer_count;

/* The first answer whose path is in the address. */
static MpxStatus serve(void *ctx, const char *method, const char *url,
                       const char *headers, const uint8_t *body, size_t len,
                       uint8_t *buf, size_t cap, MpxHttpResponse *resp) {
  (void)ctx;
  (void)method;
  (void)headers;
  (void)body;
  (void)len;
  *resp = (MpxHttpResponse){.status_code = 404};
  for (size_t i = 0; i < answer_count; ++i) {
    if (strstr(url, answers[i].path) == NULL)
      continue;
    const size_t n = strlen(answers[i].body);
    if (n > cap)
      return MPX_ERR_BUFFER_TOO_SMALL;
    memcpy(buf, answers[i].body, n);
    *resp = (MpxHttpResponse){.status_code = 200, .body_len = n};
    return MPX_OK;
  }
  return MPX_OK;
}

static uint8_t io[32768];
static MpxPlexClient client;
static MpxApp app;

static MpxPlexClient *serving(const Answer *list, size_t count) {
  const MpxNetHal net = {.http_request = serve};
  answers = list;
  answer_count = count;
  if (mpx_plex_init(&client, net, (MpxStorageHal){0}, "https://pms.test", "odd-test", io,
                    sizeof(io)) != MPX_OK ||
      mpx_plex_set_endpoints(&client, "https://plex.tv", "https://pms.test",
                             "https://sync.test") != MPX_OK ||
      mpx_app_init(&app, NULL, 0) != MPX_OK)
    abort();
  strcpy(client.token, "server");
  strcpy(client.account_token, "account");
  client.account_id = 1;
  return &client;
}

/* Each reads one list and writes the keys it found, as "1 2 3 ". */
typedef MpxStatus (*Read)(MpxPlexClient *c, char *keys);

static void add(char *keys, const char *key) {
  strcat(keys, key);
  strcat(keys, " ");
}
static MpxStatus add_rows(MpxStatus st, const MpxCatalogItem *rows,
                          size_t count, char *keys) {
  for (size_t i = 0; st == MPX_OK && i < count; ++i)
    if (rows[i].type != MPX_ITEM_UNKNOWN)
      add(keys, rows[i].rating_key);
  return st;
}
static MpxStatus add_people(MpxStatus st, char *keys) {
  for (size_t i = 0; st == MPX_OK && i < app.people_count; ++i)
    add(keys, app.people[i].key);
  return st;
}

static MpxCatalogItem rows[12];

static MpxStatus fetch(MpxPlexClient *c, MpxListSource source, char *keys) {
  size_t count = 0;
  uint32_t total = 0;
  return add_rows(mpx_plex_fetch_rows(c, source, "/list", MPX_ITEM_MOVIE, 0, 12,
                                      rows, 12, &count, &total),
                  rows, count, keys);
}
static MpxStatus read_rows(MpxPlexClient *c, char *keys) {
  return fetch(c, MPX_SOURCE_SERVER, keys);
}
static MpxStatus read_watchlist(MpxPlexClient *c, char *keys) {
  return fetch(c, MPX_SOURCE_DISCOVER, keys);
}
static MpxStatus read_first_hub(MpxPlexClient *c, char *keys) {
  return fetch(c, MPX_SOURCE_FIRST_HUB, keys);
}
static MpxStatus read_page(MpxPlexClient *c, char *keys) {
  size_t count = 0;
  uint32_t total = 0;
  const MpxStatus st = mpx_plex_fetch_page(c, MPX_SOURCE_SERVER, "/list",
                                           MPX_ITEM_MOVIE, 0, 12, rows, 12,
                                           &count, &total);
  if (st == MPX_OK) {
    /* The nonsense keeps its place, so that later pages fit on. */
    CHECK(count == 8 && total == 8, "a page");
    CHECK(rows[1].type == MPX_ITEM_UNKNOWN && rows[1].title[0], "a page");
  }
  return add_rows(st, rows, count, keys);
}
static MpxStatus read_play_list(MpxPlexClient *c, char *keys) {
  static MpxPlayList list;
  uint32_t total = 0;
  memset(&list, 0, sizeof(list));
  const MpxStatus st =
      mpx_plex_look_through(c, "/list", MPX_ITEM_MOVIE, &list, &total);
  if (st == MPX_OK && total == 8 && list.next == 8)
    strcpy(keys, "1 2 3 "); /* It counts places and keeps no keys. */
  return st;
}
static MpxStatus read_libraries(MpxPlexClient *c, char *keys) {
  const MpxStatus st = mpx_plex_load_libraries(c, &app);
  for (size_t i = 0; st == MPX_OK && i < app.library_count; ++i)
    add(keys, app.libraries[i].key);
  return st;
}
static MpxStatus read_hubs(MpxPlexClient *c, char *keys) {
  static MpxPlexHub hubs[8];
  size_t count = 0;
  const MpxStatus st = mpx_plex_load_hubs(c, "/list", false, hubs, 8, &count);
  for (size_t i = 0; st == MPX_OK && i < count; ++i)
    add(keys, hubs[i].key + 1);
  return st;
}
static MpxStatus read_letters(MpxPlexClient *c, char *keys) {
  static MpxLetter letters[8];
  size_t count = 0;
  const MpxStatus st =
      mpx_plex_load_letters(c, "1", MPX_ITEM_MOVIE, letters, 8, &count);
  for (size_t i = 0; st == MPX_OK && i < count; ++i)
    add(keys, letters[i].label);
  return st;
}
static MpxStatus read_search(MpxPlexClient *c, char *keys) {
  strcpy(app.query, "x");
  const MpxStatus st = mpx_plex_search(c, &app);
  for (size_t i = 0; st == MPX_OK && i < app.shelf_count; ++i)
    (void)add_rows(MPX_OK, app.shelves[i].items, app.shelves[i].list.total,
                   keys);
  return st;
}
static MpxStatus read_channels(MpxPlexClient *c, char *keys) {
  const MpxStatus st = mpx_plex_load_channels(c, &app.guide);
  for (size_t i = 0; st == MPX_OK && i < app.guide.channel_count; ++i)
    add(keys, app.guide.channels[i].key);
  return st;
}
static MpxStatus read_programs(MpxPlexClient *c, char *keys) {
  static MpxGuideRow row;
  app.guide = (MpxGuide){.window_s = 1000, .channel_count = 1, .dvr_count = 1};
  strcpy(app.guide.dvrs[0].epg, "epg");
  strcpy(app.guide.channels[0].key, "c1");
  const MpxStatus st = mpx_plex_load_programs(c, &app.guide, 0, &row);
  for (size_t i = 0; st == MPX_OK && i < row.count; ++i)
    add(keys, row.programs[i].title);
  return st;
}
static MpxStatus read_values(MpxPlexClient *c, char *keys) {
  static MpxFilterValue values[12];
  const MpxFilter filter = {.path = "/list"};
  size_t count = 0;
  uint32_t total = 0;
  const MpxStatus st =
      mpx_plex_load_values(c, &filter, 0, values, 12, &count, &total);
  for (size_t i = 0; st == MPX_OK && i < count; ++i) {
    CHECK(values[i].title[0], "a value has something to show");
    if (values[i].key[0])
      add(keys, values[i].key);
  }
  return st;
}
static MpxStatus read_filters(MpxPlexClient *c, char *keys) {
  static MpxFilter filters[MPX_APP_FILTERS];
  size_t count = 0;
  const MpxStatus st = mpx_plex_load_filters(c, "1", MPX_ITEM_MOVIE, filters,
                                             MPX_APP_FILTERS, &count);
  for (size_t i = 0; st == MPX_OK && i < count; ++i)
    add(keys, filters[i].name);
  return st;
}
static MpxStatus read_playlists(MpxPlexClient *c, char *keys) {
  return add_people(mpx_plex_load_playlists(c, false, app.people,
                                            MPX_APP_PEOPLE, &app.people_count),
                    keys);
}
static MpxStatus read_profiles(MpxPlexClient *c, char *keys) {
  return add_people(mpx_plex_load_profiles(c, app.people, MPX_APP_PEOPLE,
                                           &app.people_count),
                    keys);
}
static MpxStatus read_servers(MpxPlexClient *c, char *keys) {
  return add_people(
      mpx_plex_load_servers(c, app.people, MPX_APP_PEOPLE, &app.people_count),
      keys);
}
static MpxStatus read_friends(MpxPlexClient *c, char *keys) {
  const MpxStatus st =
      mpx_plex_load_friends(c, app.people, MPX_APP_PEOPLE, &app.people_count);
  for (size_t i = 0; st == MPX_OK && i < app.people_count; ++i)
    snprintf(keys + strlen(keys), 32, "%u ", (unsigned)app.people[i].id);
  return st;
}
static MpxStatus read_rooms(MpxPlexClient *c, char *keys) {
  static MpxPlexRoom rooms[4];
  size_t count = 0;
  const MpxStatus st =
      mpx_plex_list_rooms(c, "https://together.test", rooms, 4, &count);
  for (size_t i = 0; st == MPX_OK && i < count; ++i)
    add(keys, rooms[i].code);
  return st;
}

#define TITLE(id, more)                                                        \
  "{\"ratingKey\":\"" id "\",\"type\":\"movie\",\"title\":\"Film " id "\"" more "}"
#define ODD_DETAILS                                                            \
  ",\"year\":{\"odd\":1},\"thumb\":null,\"summary\":[1],\"rating\":\"great\"," \
  "\"duration\":\"?\",\"Image\":\"none\",\"Genre\":4,\"leafCount\":-1"
#define TITLES                                                                 \
  "[" TITLE("1", "") "," NONSENSE TITLE("2", ODD_DETAILS) "," TITLE("3", "") "]"
#define NAMED(id, more)                                                        \
  "{\"key\":\"" id "\",\"title\":\"" id "\",\"type\":\"movie\"" more "}"
#define NAMES(odd)                                                             \
  "[" NAMED("1", ",\"size\":2") "," NONSENSE NAMED("2", odd) "," NAMED("3", "") "]"
#define IN(name, list) "{\"MediaContainer\":{\"size\":8,\"" name "\":" list "}}"
#define HUB(id, size)                                                          \
  "{\"title\":\"Hub\",\"type\":\"movie\",\"key\":\"/" id "\",\"size\":" size   \
  ",\"Metadata\":[" TITLE(id, "") "]}"
#define PROFILE(id, more) "{\"uuid\":\"" id "\",\"title\":\"Kim\"" more "}"
#define SERVER(id, more)                                                       \
  "{\"clientIdentifier\":\"" id "\",\"provides\":\"server\"" more "}"
#define ROOM(id, more)                                                         \
  "{\"id\":\"" id "\",\"title\":\"Film\",\"createdBy\":2,\"users\":"           \
  "[{\"id\":1},{\"id\":2}]" more "}"
#define PLAYLIST(id, more)                                                     \
  "{\"ratingKey\":\"" id "\",\"title\":\"Mix\",\"playlistType\":\"video\"" more "}"
#define PROGRAM(title, more)                                                   \
  "{\"title\":\"" title "\",\"Media\":[null,{\"beginsAt\":" title              \
  "000,\"endsAt\":\"" title "900\"}]" more "}"
#define FILTER(name, more)                                                     \
  "{\"filter\":\"" name "\",\"title\":\"By\",\"filterType\":\"boolean\"" more "}"

static const struct {
  const char *name, *path;
  Read read;
  const char *good, *none; /* An answer, and one that is no such list. */
} lists[] = {
    {"rows", "/list", read_rows, IN("Metadata", TITLES), IN("Metadata", "\"x\"")},
    {"a page", "/list", read_page, IN("Metadata", TITLES), IN("Metadata", "\"x\"")},
    {"a list that plays", "/list", read_play_list, IN("Metadata", TITLES),
     IN("Metadata", "\"x\"")},
    {"the watchlist", "/list", read_watchlist, IN("Metadata", TITLES),
     IN("Metadata", "\"x\"")},
    {"the first hub", "/list", read_first_hub,
     IN("Hub", "[7,null,{\"size\":\"?\",\"Metadata\":" TITLES "}]"),
     IN("Hub", "\"x\"")},
    {"libraries", "/library/sections", read_libraries,
     IN("Directory", NAMES(",\"language\":3")), IN("Directory", "\"x\"")},
    {"hubs", "/list", read_hubs,
     IN("Hub", "[" HUB("1", "1") "," NONSENSE HUB("2", "[]") "," HUB("3", "\"1\"") "]"),
     IN("Hub", "\"x\"")},
    {"search", "/hubs/search", read_search,
     IN("Hub", "[" NONSENSE "{\"type\":\"movie\",\"Metadata\":\"x\"},"
               "{\"type\":\"show\",\"Metadata\":7},"
               "{\"type\":\"movie\",\"Metadata\":" TITLES "}]"),
     IN("Hub", "\"x\"")},
    {"people", "/hubs/search", read_search,
     IN("Hub",
        "[{\"type\":\"movie\",\"Metadata\":[" TITLE("1", "") "]},"
        "{\"type\":\"actor\",\"Directory\":[" NONSENSE
        "{\"tag\":\"Ana\",\"thumb\":7,\"librarySectionTitle\":null,"
        "\"key\":\"/library/sections/1/all?2\"},"
        "{\"tag\":\"Bo\",\"key\":\"/library/sections/1/all?3\"}]}]"),
     IN("Hub", "\"x\"")},
    {"channels", "/livetv/epg/channels", read_channels,
     IN("Channel", NAMES(",\"thumb\":4,\"vcn\":{}")), NULL},
    {"programs", "/grid", read_programs,
     IN("Metadata", "[" PROGRAM("1", "") "," NONSENSE PROGRAM("2", ",\"art\":5")
        "," PROGRAM("3", "") "]"),
     IN("Metadata", "\"x\"")},
    {"values of a filter", "/list", read_values,
     IN("Directory", "[" NAMED("1", "") "," NONSENSE
        "{\"key\":\"9\",\"title\":[]}," NAMED("2", "") "," NAMED("3", "") "]"),
     IN("Directory", "\"x\"")},
    {"filters", "/library/sections/1/all", read_filters,
     IN("Meta", "{\"Type\":[" NONSENSE "{\"type\":\"movie\",\"Filter\":["
        FILTER("1", "") "," NONSENSE FILTER("2", ",\"key\":4") ","
        FILTER("3", "") "]}]}"),
     IN("Meta", "\"x\"")},
    {"playlists", "/playlists", read_playlists,
     IN("Metadata", "[" PLAYLIST("1", "") "," NONSENSE
        PLAYLIST("2", ",\"smart\":[],\"leafCount\":\"?\"") ","
        PLAYLIST("3", "") "]"),
     IN("Metadata", "\"x\"")},
    {"profiles", "/home/users", read_profiles,
     "{\"users\":[" PROFILE("1", "") "," NONSENSE
     PROFILE("2", ",\"id\":\"x\",\"protected\":7") "," PROFILE("3", "") "]}",
     "{\"users\":\"x\"}"},
    {"servers", "/resources", read_servers,
     "[" SERVER("1", "") "," NONSENSE SERVER("2", ",\"name\":{}") ","
     SERVER("3", "") "]",
     "{\"resources\":[]}"},
    {"friends", "/api/users", read_friends,
     "<MediaContainer><User id=\"1\" title=\"A\"/><User id=\"x\" title=\"?\"/>"
     "<User/><User id=\"2\" username=\"B\"/><User id=\"3\" title=\"C\"/>"
     "</MediaContainer>",
     "<html><body>Not here</body></html>"},
    {"rooms", "/rooms", read_rooms,
     "{\"rooms\":[" ROOM("1", "") "," NONSENSE
     ROOM("2", ",\"startsAt\":{},\"syncplayHost\":\"sp.test\","
               "\"syncplayPort\":\"x\",\"sourceUri\":[1]") ","
     ROOM("3", "") "]}",
     "{\"rooms\":\"x\"}"},
};

static void test_lists(void) {
  static char keys[4096];
  for (size_t i = 0; i < sizeof(lists) / sizeof(*lists); ++i) {
    /* A list of channels is behind the DVRs it belongs to. */
    const Answer good[] = {
        {lists[i].path, lists[i].good},
        {"/livetv/dvrs",
         IN("Dvr", "[" NONSENSE "{\"key\":4,\"lineup\":\"l\",\"epgIdentifier\":{}}]")}};
    keys[0] = '\0';
    MpxStatus st = lists[i].read(serving(good, 2), keys);
    if (st != MPX_OK)
      fprintf(stderr, "%s: status %d\n", lists[i].name, (int)st);
    if (strcmp(keys, "1 2 3 "))
      fprintf(stderr, "%s: \"%s\"\n", lists[i].name, keys);
    CHECK(st == MPX_OK && !strcmp(keys, "1 2 3 "), lists[i].name);
    if (lists[i].none == NULL)
      continue;
    const Answer none[] = {{lists[i].path, lists[i].none}};
    keys[0] = '\0';
    st = lists[i].read(serving(none, 1), keys);
    CHECK(st != MPX_OK && !keys[0], lists[i].name);
  }
}

/* The letters lead to places in a list, so they end where counting does. */
static void test_letters(void) {
  char keys[64] = "";
  const Answer good[] = {{"/firstCharacter", IN("Directory", NAMES(""))}};
  CHECK(read_letters(serving(good, 1), keys) == MPX_OK && !strcmp(keys, "1 "),
        "letters");
}

static void test_opening(void) {
#define HERE                                                                   \
  "\"connections\":[null,{\"uri\":7},{\"uri\":\"https://pms.test\",\"local\":3}]"
  static const char *const odd_servers[] = {
      SERVER("a", ",\"connections\":\"x\""),
      SERVER("a", ",\"connections\":null"),
      SERVER("a", ",\"accessToken\":{},\"httpsRequired\":[],\"connections\":[1]"),
      "{\"clientIdentifier\":\"a\",\"provides\":{\"odd\":1}}",
      "{\"clientIdentifier\":{},\"provides\":\"server\"}",
      "null",
  };
  static char servers[2048];
  for (size_t i = 0; i < sizeof(odd_servers) / sizeof(*odd_servers); ++i) {
    snprintf(servers, sizeof(servers), "[%s,%s]", odd_servers[i],
             SERVER("den", ",\"name\":[],\"accessToken\":null,"
                           "\"httpsRequired\":\"?\"," HERE));
    const Answer good[] = {
        {"/resources", servers},
        {"/identity", "{\"MediaContainer\":{\"machineIdentifier\":\"den\"}}"}};
    MpxPlexClient *c = serving(good, 2);
    CHECK(mpx_plex_discover_server(c) == MPX_OK, odd_servers[i]);
    CHECK(!strcmp(c->machine_id, "den") && !strcmp(c->server_name, "den"),
          odd_servers[i]);
  }
  const Answer none[] = {{"/resources", "{\"resources\":[]}"}};
  const MpxStatus st = mpx_plex_discover_server(serving(none, 1));
  CHECK(st != MPX_OK && st != MPX_ERR_NOT_FOUND, "no list of servers");
}

static void test_rooms(void) {
  static const char *const nameless[] = {
      "{\"id\":2}", "{\"id\":2,\"title\":null}",
      "{\"id\":\"2\",\"title\":{\"odd\":1},\"username\":[]}"};
  static char body[512];
  for (size_t i = 0; i < 3; ++i) {
    snprintf(body, sizeof(body),
             "{\"rooms\":[{\"id\":\"r\",\"title\":\"Film\",\"createdBy\":\"2\","
             "\"users\":[{\"id\":1,\"title\":\"me\"},null,%s]}]}",
             nameless[i]);
    const Answer good[] = {{"/rooms", body}};
    MpxPlexRoom room;
    size_t count = 0;
    CHECK(mpx_plex_list_rooms(serving(good, 1), "https://together.test", &room,
                              1, &count) == MPX_OK &&
              count == 1,
          nameless[i]);
    CHECK(count == 1 && room.user_count == 2 &&
              room.users[1].plex_user_id == 2 &&
              !strcmp(room.users[1].display_name, "Someone"),
          nameless[i]);
  }
}

static void test_title(void) {
  const Answer good[] = {
      {"/library/metadata/1",
       IN("Metadata",
          "[" NONSENSE
          "{\"ratingKey\":\"1\",\"type\":\"movie\",\"title\":\"Film\","
          "\"rating\":\"great\",\"Genre\":\"Drama\",\"librarySectionID\":1,"
          "\"Director\":[null,{\"tag\":\"Mara Voss\"}],"
          "\"Role\":[{\"role\":\"Nobody\"},5,{\"tag\":\"Ana\",\"id\":\"x y\"}],"
          "\"Marker\":[{\"type\":\"credits\"},null,{\"type\":\"intro\","
          "\"startTimeOffset\":0,\"endTimeOffset\":9}],\"Chapter\":[7],"
          "\"Media\":[null,{\"videoResolution\":\"1080\",\"Part\":[4,{\"id\":5,"
          "\"key\":\"/p\",\"Stream\":[{\"id\":7,\"streamType\":2,"
          "\"selected\":\"?\",\"title\":{}},{\"id\":\"x\",\"streamType\":3},"
          "null,{\"id\":8,\"streamType\":3,\"language\":4}]}]}]}]")}};
  MpxPlexClient *c = serving(good, 1);
  static MpxCatalogItem item;
  static MpxDetail detail;
  static MpxShelf cast;
  CHECK(mpx_plex_load_detail(c, "1", &item, &detail, &cast, &app) == MPX_OK,
        "a title");
  CHECK(!strcmp(item.title, "Film") && strstr(detail.director, "Mara Voss"),
        "a title");
  CHECK(detail.part_id == 5 && detail.stream_count == 2, "its tracks");
  CHECK(cast.list.total == 1 && app.marker_count == 1, "its cast and markers");
  size_t count = 0;
  CHECK(mpx_plex_load_info(c, "1", app.info, MPX_APP_INFO_ROWS, &count) ==
                MPX_OK &&
            count > 2 && !strcmp(app.info[0].value, "Media"),
        "its files");
}

int main(void) {
  test_lists();
  test_letters();
  test_opening();
  test_rooms();
  test_title();
  if (failures > 0u) {
    fprintf(stderr, "%u checks failed\n", failures);
    return 1;
  }
  puts("PASS: one odd entry never hides the rest, and no error looks empty");
  return 0;
}
