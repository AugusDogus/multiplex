/* Plays every case of spec/conformance/succession.vectors.json. */
#include "mpx_http.h"
#include "mpx_plex.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static int failures;
#define EXPECT(cond, ...)                                                      \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "FAIL: %s:%d: ", __FILE__, __LINE__);                    \
      fprintf(stderr, __VA_ARGS__);                                            \
      fputc('\n', stderr);                                                     \
      ++failures;                                                              \
    }                                                                          \
  } while (0)

enum { NAMES = 8, TIMES = 12, IDS = 8 };
static char file[128 * 1024];

static MpxStrSlice value(MpxStrSlice obj, const char *key) {
  MpxStrSlice out = {0};
  if (mpx_json_find_value(obj, key, &out) != MPX_OK)
    EXPECT(false, "a case without %s", key);
  return out;
}
static bool is_null(MpxStrSlice v) { return v.len == 4u && !memcmp(v.ptr, "null", 4u); }
static uint64_t number(MpxStrSlice obj, const char *key) {
  uint64_t n = 0u;
  (void)mpx_json_find_u64(obj, key, &n);
  return n;
}
static bool flag(MpxStrSlice obj, const char *key) {
  bool on = false;
  (void)mpx_json_find_bool(obj, key, &on);
  return on;
}
static void text(MpxStrSlice obj, const char *key, char *out, size_t cap) {
  out[0] = '\0';
  (void)mpx_json_find_str(obj, key, out, cap);
}
/* An element of a list of strings or numbers, by way of an object around it. */
static bool element(MpxStrSlice *list, bool *first, char *wrapped, size_t cap) {
  MpxStrSlice v;
  if (mpx_json_array_next(list, first, &v) != MPX_OK || v.len + 8u > cap)
    return false;
  snprintf(wrapped, cap, "{\"v\":%.*s}", (int)v.len, v.ptr);
  return true;
}
static size_t numbers(MpxStrSlice obj, const char *key, uint64_t *out, size_t cap) {
  MpxStrSlice list = value(obj, key);
  bool first = true;
  char one[64];
  size_t n = 0u;
  while (n < cap && element(&list, &first, one, sizeof(one)))
    out[n++] = number(mpx_slice_from_cstr(one), "v");
  return n;
}

typedef struct Names {
  char text[NAMES][MPX_PLEX_WS_NAME_MAX];
  size_t count;
} Names;
static void names(MpxStrSlice obj, const char *key, Names *out) {
  MpxStrSlice list = value(obj, key);
  bool first = true;
  char one[2 * MPX_PLEX_WS_NAME_MAX];
  for (out->count = 0u;
       out->count < NAMES && element(&list, &first, one, sizeof(one));
       ++out->count)
    text(mpx_slice_from_cstr(one), "v", out->text[out->count],
         sizeof(out->text[0]));
}
static MpxNextSeats seated(const Names *n, const char *own, uint64_t host) {
  MpxNextSeats seats = {.own = own, .host = host};
  for (size_t i = 0u; i < n->count; ++i) {
    seats.names[seats.count] = n->text[i];
    seats.ready[seats.count++] = true;
  }
  return seats;
}
/* {"name", "isReady"} each. */
static MpxNextSeats here(MpxStrSlice list, Names *kept, const char *own,
                         uint64_t host) {
  MpxNextSeats seats = {.own = own, .host = host};
  bool first = true;
  MpxStrSlice seat;
  kept->count = 0u;
  while (kept->count < NAMES && mpx_json_array_next(&list, &first, &seat) == MPX_OK) {
    text(seat, "name", kept->text[kept->count], sizeof(kept->text[0]));
    seats.names[seats.count] = kept->text[kept->count++];
    seats.ready[seats.count++] = flag(seat, "isReady");
  }
  return seats;
}
static MpxPlexRoom room(MpxStrSlice obj) {
  MpxPlexRoom out = {.created_by = number(obj, "createdBy"),
                     .starts_at = number(obj, "startsAt")};
  uint64_t users[MPX_APP_ROOM_USERS];
  text(obj, "id", out.code, sizeof(out.code));
  text(obj, "sourceUri", out.source_uri, sizeof(out.source_uri));
  out.user_count = numbers(obj, "users", users, MPX_APP_ROOM_USERS);
  for (size_t i = 0u; i < out.user_count; ++i)
    out.users[i].plex_user_id = users[i];
  return out;
}

static void check_times(MpxStrSlice t) {
  EXPECT(number(t, "lookMs") == MPX_NEXT_LOOK_MS &&
             number(t, "turnMs") == MPX_NEXT_TURN_MS &&
             number(t, "settleMs") == MPX_NEXT_SETTLE_MS &&
             number(t, "comeMs") == MPX_NEXT_COME_MS &&
             number(t, "graceMs") == MPX_NEXT_GRACE_MS &&
             number(t, "startMs") == MPX_NEXT_START_MS,
         "the times are the shared ones");
}

static void check_seat(MpxStrSlice c, const char *id) {
  char name[MPX_PLEX_WS_NAME_MAX];
  text(c, "seat", name, sizeof(name));
  EXPECT(mpx_next_goes_on(name) == flag(c, "goesOn"), "%s goes on", id);
  EXPECT(mpx_plex_seat_account(name) == number(c, "account"), "%s account", id);
}

static void check_turn(MpxStrSlice c, const char *id) {
  Names all, order, turned = {0};
  names(c, "seats", &all);
  names(c, "order", &order);
  turned.count = all.count;
  for (size_t i = 0u; i < all.count; ++i)
    memcpy(turned.text[i], all.text[all.count - 1u - i], sizeof(all.text[0]));
  for (size_t i = 0u; i < order.count; ++i) {
    const MpxNextSeats one = seated(&all, order.text[i], number(c, "hostId"));
    const MpxNextSeats back = seated(&turned, order.text[i], number(c, "hostId"));
    EXPECT(mpx_next_turn(&one) == i && mpx_next_turn(&back) == i,
           "%s: turn %zu is %u", id, i, (unsigned)mpx_next_turn(&one));
    EXPECT(mpx_next_others(&one) + 1u == order.count, "%s: who has a turn", id);
  }
}

static void check_room(MpxStrSlice c, const char *id) {
  const MpxPlexRoom current = room(value(c, "current"));
  char source[256], first[MPX_APP_ROOM_CODE_MAX];
  text(c, "sourceUri", source, sizeof(source));
  text(c, "first", first, sizeof(first));
  MpxPlexNextRoom next = {0};
  MpxStrSlice list = value(c, "rooms"), one;
  bool at_first = true;
  while (mpx_json_array_next(&list, &at_first, &one) == MPX_OK) {
    const MpxPlexRoom listed = room(one);
    mpx_plex_consider_room(&next, &listed, &current, source, number(c, "ownId"));
  }
  EXPECT(next.found == (first[0] != '\0') &&
             !strcmp(next.found ? next.room.code : "", first),
         "%s takes %s", id, next.room.code);
  Names twins;
  names(c, "twins", &twins);
  EXPECT(twins.count == next.twin_count, "%s leaves %zu", id, next.twin_count);
  for (size_t i = 0u; i < twins.count; ++i) {
    bool left = false;
    for (size_t k = 0u; k < next.twin_count; ++k)
      left = left || !strcmp(twins.text[i], next.twins[k]);
    EXPECT(left, "%s leaves %s", id, twins.text[i]);
  }
}

static void check_complete(MpxStrSlice c, const char *id) {
  char own[MPX_PLEX_WS_NAME_MAX];
  Names kept, awaited;
  text(c, "own", own, sizeof(own));
  const MpxNextSeats seats = here(value(c, "seats"), &kept, own, 0u);
  names(c, "awaited", &awaited);
  uint64_t wanted[NAMES];
  for (size_t i = 0u; i < awaited.count; ++i)
    wanted[i] = mpx_next_name(awaited.text[i]);
  EXPECT(mpx_next_complete(&seats, wanted, awaited.count) == flag(c, "isComplete"),
         "%s", id);
}

static bool same(const uint64_t *a, size_t n, const uint64_t *b, size_t m) {
  return n == m && !memcmp(a, b, n * sizeof(*a));
}

/* Plex, on a clock of its own. Requests take no time. */
static void check_open(MpxStrSlice c, const char *id) {
  char own[MPX_PLEX_WS_NAME_MAX], why[8], takes[MPX_APP_ROOM_CODE_MAX];
  Names all, leaves;
  text(c, "own", own, sizeof(own));
  text(c, "why", why, sizeof(why));
  names(c, "seats", &all);
  const MpxNextSeats seats = seated(&all, own, number(c, "hostId"));
  const uint64_t account = mpx_plex_seat_account(own);
  uint64_t members[IDS], friends[IDS], looks[TIMES], left = 0u;
  const size_t member_count = numbers(c, "members", members, IDS);
  const size_t friend_count = numbers(c, "friends", friends, IDS);
  const char *source = "server://pms/library/metadata/204";
  MpxPlexRoom current = {.code = "now", .starts_at = 900u,
                         .created_by = number(c, "hostId")};
  for (size_t i = 0u; i < member_count; ++i)
    current.users[current.user_count++].plex_user_id = members[i];
  MpxPlexRoom mine = {.code = "mine", .starts_at = 1000u, .created_by = account};
  strcpy(mine.source_uri, source);

  const MpxStrSlice expect = value(c, "expect");
  MpxStrSlice makes = value(expect, "makes");
  bool first_make = true, made = false;
  size_t look_count = 0u, make_count = 0u;
  names(expect, "leaves", &leaves);
  MpxPlexNextRoom next = {0};
  MpxNextOpening o;
  uint64_t now = 0u;
  mpx_next_open(&o, &seats, !strcmp(why, "Asked"), now);
  for (; mpx_next_step(&o, now) != MPX_NEXT_DONE && now < 60000u;) {
    const MpxNextStep step = mpx_next_step(&o, now);
    if (step == MPX_NEXT_WAIT) {
      now += 50u;
    } else if (step == MPX_NEXT_LOOK) {
      if (look_count < TIMES)
        looks[look_count++] = now;
      MpxStrSlice listed = value(c, "listed"), one;
      bool first = true;
      MpxPlexNextRoom seen = {0};
      while (mpx_json_array_next(&listed, &first, &one) == MPX_OK) {
        const MpxPlexRoom other = room(value(one, "room"));
        if (number(one, "atMs") <= now)
          mpx_plex_consider_room(&seen, &other, &current, source, account);
      }
      if (made)
        mpx_plex_consider_room(&seen, &mine, &current, source, account);
      for (size_t i = 0u; i < seen.twin_count; ++i, ++left)
        EXPECT(left < leaves.count && !strcmp(leaves.text[left], seen.twins[i]),
               "%s leaves %s", id, seen.twins[i]);
      if (seen.found)
        next = seen;
      EXPECT(mpx_next_looked(&o, true, seen.found, now), "%s goes on", id);
    } else {
      uint64_t users[IDS], wanted[IDS];
      size_t n = 0u;
      bool refused = false;
      for (size_t i = 0u; i < member_count; ++i) {
        bool is_friend = false;
        for (size_t f = 0u; f < friend_count; ++f)
          is_friend = is_friend || friends[f] == members[i];
        if (members[i] == account ||
            (step == MPX_NEXT_MAKE_FOR_FRIENDS && !is_friend))
          continue;
        users[n++] = members[i];
        refused = refused || (flag(c, "refusesOthers") && !is_friend);
      }
      MpxStrSlice make;
      const bool known = mpx_json_array_next(&makes, &first_make, &make) == MPX_OK;
      EXPECT(known && number(make, "atMs") == now &&
                 same(users, n, wanted, numbers(make, "users", wanted, IDS)),
             "%s makes a room at %" PRIu64, id, now);
      ++make_count;
      if (refused) {
        mpx_next_refused(&o, now);
        continue;
      }
      made = next.found = true;
      next.room = mine;
      mpx_next_made(&o, now);
    }
  }
  uint64_t wanted[TIMES];
  text(expect, "takes", takes, sizeof(takes));
  EXPECT(!strcmp(next.room.code, takes), "%s takes %s", id, next.room.code);
  EXPECT(same(looks, look_count, wanted,
              numbers(expect, "looksAtMs", wanted, TIMES)),
         "%s looks %zu times", id, look_count);
  EXPECT(now == number(expect, "doneAtMs"), "%s is done at %" PRIu64, id, now);
  EXPECT(left == leaves.count, "%s leaves %" PRIu64, id, left);
  MpxStrSlice more;
  EXPECT(mpx_json_array_next(&makes, &first_make, &more) != MPX_OK,
         "%s makes only %zu", id, make_count);
}

static void check_start(MpxStrSlice c, const char *id) {
  char own[MPX_PLEX_WS_NAME_MAX];
  Names awaited, kept = {0};
  text(c, "own", own, sizeof(own));
  names(c, "awaited", &awaited);
  const uint64_t host = number(c, "hostId");
  const MpxNextSeats before = seated(&awaited, own, host);
  MpxNextArrival arrival;
  mpx_next_arrive(&arrival, &before);
  MpxNextSeats seats = {.own = own, .host = host};
  bool has_started = false;
  uint64_t starts = 0u;
  size_t count = 0u;
  for (uint64_t now = 0u; now < 60000u; now += 50u) {
    MpxStrSlice events = value(c, "events"), event, list;
    bool first = true;
    while (mpx_json_array_next(&events, &first, &event) == MPX_OK) {
      if (number(event, "atMs") != now)
        continue;
      if (mpx_json_find_value(event, "seats", &list) == MPX_OK)
        seats = here(list, &kept, own, host);
      has_started = has_started || flag(event, "hasStarted");
    }
    if (mpx_next_starts(&arrival, &seats, has_started, now)) {
      starts = now;
      ++count;
    }
  }
  const MpxStrSlice wanted = value(c, "startsAtMs");
  EXPECT(is_null(wanted) ? count == 0u
                         : count == 1u && starts == number(c, "startsAtMs"),
         "%s starts %zu times, at %" PRIu64, id, count, starts);
}

int main(int argc, char **argv) {
  const char *path =
      argc > 1 ? argv[1] : "spec/conformance/succession.vectors.json";
  FILE *f = fopen(path, "rb");
  const size_t len = f != NULL ? fread(file, 1u, sizeof(file) - 1u, f) : 0u;
  if (f != NULL)
    fclose(f);
  if (len == 0u || len == sizeof(file) - 1u) {
    fprintf(stderr, "FATAL: cannot read %s whole\n", path);
    return 1;
  }
  const MpxStrSlice spec = mpx_slice_from_cstr(file);
  check_times(value(spec, "times"));
  static const struct {
    const char *group;
    void (*check)(MpxStrSlice c, const char *id);
  } groups[] = {{"seatVectors", check_seat},   {"turnVectors", check_turn},
                {"nextRoomVectors", check_room}, {"completeVectors", check_complete},
                {"openVectors", check_open},   {"startVectors", check_start}};
  size_t total = 0u;
  for (size_t g = 0u; g < sizeof(groups) / sizeof(groups[0]); ++g) {
    MpxStrSlice list = value(spec, groups[g].group), one;
    bool first = true;
    size_t n = 0u;
    for (; mpx_json_array_next(&list, &first, &one) == MPX_OK; ++n) {
      char id[96];
      text(one, "id", id, sizeof(id));
      groups[g].check(one, id);
    }
    EXPECT(n > 0u, "no %s", groups[g].group);
    total += n;
  }
  if (failures != 0) {
    fprintf(stderr, "FAILED with %d check(s) on going on together.\n", failures);
    return 1;
  }
  printf("  [PASS] Going on to the next episode: %zu shared cases\n", total);
  return 0;
}
