#include "mpx_places.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint64_t mpx_place_owner(const char *machine_id, const char *profile) {
  uint64_t hash = UINT64_C(14695981039346656037);
  const char *const parts[] = {machine_id, "\n", profile};
  for (size_t i = 0u; i < 3u; ++i)
    for (const char *p = parts[i]; *p; ++p)
      hash = (hash ^ (uint8_t)*p) * UINT64_C(1099511628211);
  return hash;
}

bool mpx_places_forget(MpxPlaces *places, uint64_t owner, const char *key) {
  for (size_t i = 0u; i < places->count; ++i) {
    const MpxPlace *at = &places->list[i];
    if (at->owner != owner || strcmp(at->key, key) != 0)
      continue;
    --places->count;
    memmove(&places->list[i], &places->list[i + 1u],
            (places->count - i) * sizeof(places->list[0]));
    return true;
  }
  return false;
}

void mpx_places_keep(MpxPlaces *places, const MpxPlace *place) {
  (void)mpx_places_forget(places, place->owner, place->key);
  if (places->count == MPX_PLACES)
    memmove(&places->list[0], &places->list[1],
            --places->count * sizeof(places->list[0]));
  places->list[places->count++] = *place;
}

const MpxPlace *mpx_places_next(const MpxPlaces *places, uint64_t owner,
                                const char *playing) {
  for (size_t i = 0u; i < places->count; ++i)
    if (places->list[i].owner == owner &&
        strcmp(places->list[i].key, playing) != 0)
      return &places->list[i];
  return NULL;
}

MpxPlaceNews mpx_place_news(const MpxPlace *place, const MpxPlexView *view) {
  /* Both times are the server's, but the console reads its clock only from
   * answers, to the second and as late as they come. */
  enum { CLOCK_SLACK_S = 5 };
  if (view->viewed_s != 0u &&
      (place->left_s == 0u || view->viewed_s > place->left_s + CLOCK_SLACK_S))
    return MPX_PLACE_OLD;
  if (!place->finished)
    return MPX_PLACE_STOP;
  /* A title that is under way has a place. Watched and without one, this viewing
   * has been counted, and saying it again would count another. */
  return view->count > 0u && view->at_ms == 0u ? MPX_PLACE_OLD : MPX_PLACE_COUNT;
}

size_t mpx_places_write(const MpxPlaces *places, char out[MPX_PLACES_TEXT]) {
  size_t n = 0u;
  out[0] = '\0';
  for (size_t i = 0u; i < places->count; ++i) {
    const MpxPlace *at = &places->list[i];
    n += (size_t)snprintf(out + n, MPX_PLACES_TEXT - n,
                          "%016" PRIx64 " %" PRIu32 " %" PRIu32 " %" PRIu32
                          " %c %s\n",
                          at->owner, at->at_ms, at->of_ms, at->left_s,
                          at->finished ? 'w' : 'p', at->key);
  }
  return n;
}

/* The number before the next space. */
static bool read_number(const char **text, int base, uint64_t most,
                        uint64_t *out) {
  char *end;
  if (**text == ' ' || **text == '\n')
    return false;
  *out = strtoull(*text, &end, base);
  if (end == *text || *end != ' ' || *out > most)
    return false;
  *text = end + 1;
  return true;
}

void mpx_places_read(MpxPlaces *places, const char *text) {
  places->count = 0u;
  for (; *text != '\0'; text += strcspn(text, "\n"), text += *text == '\n') {
    const char *at = text;
    uint64_t owner, pos, of, left;
    if (!read_number(&at, 16, UINT64_MAX, &owner) ||
        !read_number(&at, 10, UINT32_MAX, &pos) ||
        !read_number(&at, 10, UINT32_MAX, &of) ||
        !read_number(&at, 10, UINT32_MAX, &left) || of == 0u ||
        (*at != 'w' && *at != 'p') || at[1] != ' ')
      continue;
    MpxPlace place = {.owner = owner,
                      .at_ms = (uint32_t)pos,
                      .of_ms = (uint32_t)of,
                      .left_s = (uint32_t)left,
                      .finished = *at == 'w'};
    at += 2;
    const size_t len = strcspn(at, "\n");
    if (len == 0u || len >= sizeof(place.key))
      continue;
    memcpy(place.key, at, len);
    mpx_places_keep(places, &place);
  }
}
