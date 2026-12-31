/* Plays every case of spec/conformance/standstill.vectors.json, and what only a
 * console does: its clock of the room stops at the title's end. */
#include "mpx_http.h"
#include "mpx_standstill.h"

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

static char file[64 * 1024];

static MpxStrSlice value(MpxStrSlice obj, const char *key) {
  MpxStrSlice out = {0};
  EXPECT(mpx_json_find_value(obj, key, &out) == MPX_OK, "a case without %s", key);
  return out;
}
static uint64_t number(MpxStrSlice obj, const char *key) {
  uint64_t n = 0u;
  EXPECT(mpx_json_find_u64(obj, key, &n) == MPX_OK, "a case without %s", key);
  return n;
}

/* A seat that has said nothing counts as watching. */
static bool nobody_in(MpxStrSlice ready) {
  bool first = true, all = true;
  size_t count = 0u;
  char name[32];
  MpxStrSlice said;
  while (mpx_json_object_next(&ready, &first, name, sizeof(name), &said) == MPX_OK) {
    all = all && said.len == 5u && !memcmp(said.ptr, "false", 5u);
    ++count;
  }
  return count > 0u && all;
}

static void play(MpxStrSlice one) {
  char id[80] = "", kind[16];
  MpxStandstill still = {0};
  MpxSyncState room;
  bool nobody = false, first = true;
  MpxStrSlice steps = value(one, "steps"), step;
  (void)mpx_json_find_str(one, "id", id, sizeof(id));
  EXPECT(mpx_sync_init(&room, "alice", 0u, true, 0u, 0u,
                       mpx_drift_config_default()) == MPX_OK,
         "a room");
  while (mpx_json_array_next(&steps, &first, &step) == MPX_OK) {
    const uint64_t now = number(step, "nowMs");
    kind[0] = '\0';
    (void)mpx_json_find_str(step, "kind", kind, sizeof(kind));
    if (!strcmp(kind, "back")) {
      const MpxStrSlice wanted = value(step, "goesBackToMs");
      const bool stays = wanted.len == 4u && !memcmp(wanted.ptr, "null", 4u);
      uint64_t to = 0u;
      const bool goes = mpx_standstill_back(&still, now, &to);
      EXPECT(goes == !stays && (stays || to == number(step, "goesBackToMs")),
             "%s at %" PRIu64 ": %s %" PRIu64, id, now,
             goes ? "goes back to" : "stays", to);
      continue;
    }
    if (!strcmp(kind, "room")) {
      EXPECT(mpx_json_find_bool(step, "paused", &room.paused) == MPX_OK, "%s", id);
      room.position_ms = number(step, "positionMs");
      room.last_update_ms = now;
    } else {
      EXPECT(!strcmp(kind, "seats"), "%s has a step '%s'", id, kind);
      nobody = nobody_in(value(step, "ready"));
    }
    mpx_standstill_look(&still, nobody, &room, 0u, now);
  }
}

/* The server's clock of a room runs past the end. Here it is held there. */
static void test_past_the_end(void) {
  MpxStandstill still = {0};
  MpxSyncState room;
  uint64_t to = 0u;
  (void)mpx_sync_init(&room, "alice", 0u, false, 50000u, 0u,
                      mpx_drift_config_default());
  mpx_standstill_look(&still, true, &room, 60000u, 0u);
  mpx_standstill_look(&still, true, &room, 60000u, 15000u);
  room.position_ms = 60000u;
  room.last_update_ms = 40000u;
  mpx_standstill_look(&still, true, &room, 60000u, 40000u);
  EXPECT(mpx_standstill_back(&still, 40000u, &to) && to == 50000u,
         "a room that has run out goes back too, to %" PRIu64, to);
}

int main(int argc, char **argv) {
  FILE *f = argc > 1 ? fopen(argv[1], "rb") : NULL;
  const size_t n = f != NULL ? fread(file, 1u, sizeof(file) - 1u, f) : 0u;
  if (f != NULL)
    (void)fclose(f);
  EXPECT(n > 0u && n + 1u < sizeof(file), "read all of the cases");
  file[n] = '\0';
  const MpxStrSlice all = mpx_slice_from_cstr(file);
  const MpxStrSlice times = value(all, "times");
  EXPECT(number(times, "standsMs") == MPX_STANDS_MS &&
             number(times, "movedMs") == MPX_STANDS_MOVED_MS,
         "the times are the shared ones");
  MpxStrSlice cases = value(all, "standstillVectors"), one;
  bool first = true;
  size_t count = 0u;
  for (; mpx_json_array_next(&cases, &first, &one) == MPX_OK; ++count)
    play(one);
  EXPECT(count >= 12u, "%zu cases", count);
  test_past_the_end();
  if (failures != 0) {
    fprintf(stderr, "%d standstill checks failed\n", failures);
    return 1;
  }
  printf("standstill: PASS (%zu cases)\n", count);
  return 0;
}
