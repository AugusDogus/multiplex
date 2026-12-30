#ifndef MPX_PLACES_H
#define MPX_PLACES_H

#include "mpx_app.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Where titles stopped while their server could not be told, until it can. A
 * title has one place for each server and profile, the last one. */
enum { MPX_PLACES = 8 };
typedef struct MpxPlace {
  uint64_t owner; /* See mpx_place_owner. */
  char key[MPX_APP_KEY_MAX];
  uint32_t at_ms, of_ms;
  uint32_t left_s; /* When it stopped, by the server's own clock. 0: unknown. */
  bool finished;   /* So far in that the server is to count a view. */
} MpxPlace;
typedef struct MpxPlaces {
  MpxPlace list[MPX_PLACES]; /* Oldest first. */
  size_t count;
} MpxPlaces;

/* One number for a server and who is signed in there. */
uint64_t mpx_place_owner(const char *machine_id, const char *profile);
/* Takes the place of an earlier one of the same title. When there is no room, the
 * oldest goes. */
void mpx_places_keep(MpxPlaces *places, const MpxPlace *place);
/* False when there was none. */
bool mpx_places_forget(MpxPlaces *places, uint64_t owner, const char *key);
/* The oldest of this owner's, but not of the title that plays. Or NULL. */
const MpxPlace *mpx_places_next(const MpxPlaces *places, uint64_t owner,
                                const char *playing);

/* What the server knows of a title. */
typedef struct MpxPlexView {
  uint32_t viewed_s, at_ms, count;
} MpxPlexView;
typedef enum MpxPlaceNews {
  MPX_PLACE_OLD,  /* It has a later one, or this one already. */
  MPX_PLACE_STOP, /* Tell it where the title stopped. */
  MPX_PLACE_COUNT /* Tell it that the title was watched. */
} MpxPlaceNews;
MpxPlaceNews mpx_place_news(const MpxPlace *place, const MpxPlexView *view);

/* As lines of text, for storage. Never longer than MPX_PLACES_TEXT. */
enum { MPX_PLACES_TEXT = 1000 };
size_t mpx_places_write(const MpxPlaces *places, char out[MPX_PLACES_TEXT]);
/* A line that makes no sense is left out. */
void mpx_places_read(MpxPlaces *places, const char *text);

#ifdef __cplusplus
}
#endif
#endif
