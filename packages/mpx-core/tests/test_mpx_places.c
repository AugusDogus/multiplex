/* Where titles stopped while the server was away: which are kept, what is
 * stored, and what the server is told later. */
#include "mpx_places.h"

#include <stdio.h>
#include <string.h>

static int g_failures;
#define EXPECT(cond, ...)                                                      \
  do {                                                                         \
    if (!(cond)) {                                                             \
      ++g_failures;                                                            \
      fprintf(stderr, "FAIL: %s:%d: ", __FILE__, __LINE__);                    \
      fprintf(stderr, __VA_ARGS__);                                            \
      fputc('\n', stderr);                                                     \
    }                                                                          \
  } while (0)

static MpxPlace place_of(uint64_t owner, const char *key, uint32_t at_ms) {
  MpxPlace p = {.owner = owner, .at_ms = at_ms, .of_ms = 5400000u, .left_s = 1000u};
  snprintf(p.key, sizeof(p.key), "%s", key);
  return p;
}

static void test_one_place_a_title(void) {
  MpxPlaces all = {0};
  const uint64_t ana = mpx_place_owner("pms", "Ana"),
                 ben = mpx_place_owner("pms", "Ben"),
                 other = mpx_place_owner("pms2", "Ana");
  EXPECT(ana != ben && ana != other, "a place is of one profile on one server");
  MpxPlace p = place_of(ana, "7", 10u);
  mpx_places_keep(&all, &p);
  p = place_of(ben, "7", 20u);
  mpx_places_keep(&all, &p);
  p = place_of(other, "7", 30u);
  mpx_places_keep(&all, &p);
  p = place_of(ana, "7", 40u);
  mpx_places_keep(&all, &p);
  EXPECT(all.count == 3u, "%u places", (unsigned)all.count);
  EXPECT(mpx_places_next(&all, ana, "")->at_ms == 40u, "the last one counts");
  EXPECT(mpx_places_next(&all, ben, "")->at_ms == 20u, "others keep theirs");
  EXPECT(mpx_places_next(&all, ana, "7") == NULL, "not of what plays");
  EXPECT(mpx_places_forget(&all, ana, "7") && !mpx_places_forget(&all, ana, "7") &&
             all.count == 2u,
         "one is forgotten once");
}

static void test_the_oldest_goes(void) {
  MpxPlaces all = {0};
  char key[8];
  for (unsigned i = 0u; i < MPX_PLACES + 2u; ++i) {
    snprintf(key, sizeof(key), "%u", i);
    const MpxPlace p = place_of(1u, key, i);
    mpx_places_keep(&all, &p);
  }
  EXPECT(all.count == MPX_PLACES && !strcmp(all.list[0].key, "2") &&
             !strcmp(all.list[MPX_PLACES - 1].key, "9"),
         "the newest stay");
}

static void test_storage(void) {
  MpxPlaces all = {0}, back;
  for (unsigned i = 0u; i < MPX_PLACES; ++i) {
    MpxPlace p = {.owner = UINT64_MAX - i,
                  .at_ms = UINT32_MAX,
                  .of_ms = UINT32_MAX,
                  .left_s = UINT32_MAX,
                  .finished = i % 2u == 0u};
    memset(p.key, 'k', sizeof(p.key) - 1u);
    p.key[0] = (char)('a' + i);
    mpx_places_keep(&all, &p);
  }
  char text[MPX_PLACES_TEXT];
  const size_t len = mpx_places_write(&all, text);
  EXPECT(len == strlen(text) && len + 1u < sizeof(text), "the longest fit: %u",
         (unsigned)len);
  mpx_places_read(&back, text);
  EXPECT(back.count == all.count, "all come back");
  for (size_t i = 0u; i < back.count; ++i)
    EXPECT(back.list[i].owner == all.list[i].owner &&
               back.list[i].at_ms == all.list[i].at_ms &&
               back.list[i].of_ms == all.list[i].of_ms &&
               back.list[i].left_s == all.list[i].left_s &&
               back.list[i].finished == all.list[i].finished &&
               !strcmp(back.list[i].key, all.list[i].key),
           "place %u", (unsigned)i);
  EXPECT(mpx_places_write(&(MpxPlaces){0}, text) == 0u && text[0] == '\0',
         "none is no text");
  mpx_places_read(&back, "nonsense\n\n1 2\n0000000000000001 5 0 7 p 3\n"
                         "0000000000000001 5 9 7 x 3\n"
                         "0000000000000001 5 99999999999 7 p 3\n"
                         "0000000000000001 5 9 7 p \n"
                         "0000000000000001 5 9 7 p 0123456789012345678901234567890123\n"
                         "0000000000000002 5 9 7 p 4");
  EXPECT(back.count == 1u && back.list[0].owner == 2u &&
             !strcmp(back.list[0].key, "4"),
         "what makes no sense is left out: %u", (unsigned)back.count);
}

static MpxPlaceNews news(bool finished, uint32_t left_s, MpxPlexView view) {
  MpxPlace p = place_of(1u, "7", 1800000u);
  p.left_s = left_s;
  p.finished = finished;
  return mpx_place_news(&p, &view);
}

static void test_what_the_server_is_told(void) {
  EXPECT(news(false, 1000u, (MpxPlexView){980u, 1700000u, 0u}) == MPX_PLACE_STOP,
         "its last report is older");
  EXPECT(news(false, 1000u, (MpxPlexView){1002u, 1700000u, 0u}) == MPX_PLACE_STOP,
         "the clocks differ by a second or two");
  EXPECT(news(false, 1000u, (MpxPlexView){1060u, 60000u, 0u}) == MPX_PLACE_OLD,
         "watched elsewhere since, even from an earlier place");
  EXPECT(news(true, 1000u, (MpxPlexView){1060u, 60000u, 0u}) == MPX_PLACE_OLD,
         "or begun again");
  EXPECT(news(false, 1000u, (MpxPlexView){0}) == MPX_PLACE_STOP,
         "the server knows nothing of it");
  EXPECT(news(false, 0u, (MpxPlexView){980u, 1700000u, 0u}) == MPX_PLACE_OLD,
         "without a time nothing is overwritten");
  EXPECT(news(true, 1000u, (MpxPlexView){980u, 4700000u, 0u}) == MPX_PLACE_COUNT,
         "a film seen to its end counts");
  EXPECT(news(true, 1000u, (MpxPlexView){980u, 4700000u, 2u}) == MPX_PLACE_COUNT,
         "and so does the third time");
  EXPECT(news(true, 1000u, (MpxPlexView){980u, 0u, 1u}) == MPX_PLACE_OLD,
         "but not twice");
}

int main(void) {
  test_one_place_a_title();
  test_the_oldest_goes();
  test_storage();
  test_what_the_server_is_told();
  if (g_failures != 0) {
    fprintf(stderr, "%d place checks failed\n", g_failures);
    return 1;
  }
  puts("places: PASS");
  return 0;
}
