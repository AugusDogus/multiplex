#ifndef MPX_SUCCESSION_H
#define MPX_SUCCESSION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Going on to the next episode together, by the rules in
 * spec/conformance/README.md that every app shares. A room's item never
 * changes, so the next episode needs a room of its own. Every seat works out by
 * itself, from what all of them see, who makes it and who starts it. */

enum {
  MPX_NEXT_LOOK_MS = 1500, /* Between two looks at the list of rooms. */
  /* How long each seat gives the one before it to make the room. */
  MPX_NEXT_TURN_MS = 2500,
  /* How long a room made at the same moment can take to be listed. */
  MPX_NEXT_SETTLE_MS = 1000,
  /* How long others have to come, who may stay behind on purpose, */
  MPX_NEXT_COME_MS = 2500,
  MPX_NEXT_GRACE_MS = 5000, /* and those who came to load. */
  /* How long each seat gives the one before it to start the room. */
  MPX_NEXT_START_MS = 2000,
  MPX_NEXT_SEATS = 16
};

/* Everybody connected to a room, and whether their players can play. */
typedef struct MpxNextSeats {
  const char *names[MPX_NEXT_SEATS];
  bool ready[MPX_NEXT_SEATS];
  size_t count;
  const char *own;
  uint64_t host; /* The account that made the room, or 0. */
} MpxNextSeats;

/* Whether a seat goes on to the next episode by itself, as every app of ours
 * does. */
bool mpx_next_goes_on(const char *name);
/* The other seats that go on by themselves. */
size_t mpx_next_others(const MpxNextSeats *seats);
/* When it is this seat's turn to act for all: 0 is first. */
uint32_t mpx_next_turn(const MpxNextSeats *seats);
/* A name without the underscores SyncPlay appends to one that is taken, as a
 * number to remember it by. */
uint64_t mpx_next_name(const char *name);

/* ---- Finding or making the room ------------------------------------------- */

typedef enum MpxNextStep {
  MPX_NEXT_WAIT = 0,
  MPX_NEXT_LOOK,       /* At the list of rooms. */
  MPX_NEXT_MAKE,       /* A room for everybody. */
  MPX_NEXT_MAKE_FOR_FRIENDS, /* Plex refused the others. */
  MPX_NEXT_DONE        /* The room is there. */
} MpxNextStep;

typedef struct MpxNextOpening {
  uint8_t phase;
  uint32_t others, left_ms; /* Until the turn, or for another to make it. */
  uint64_t due_ms;
} MpxNextOpening;

/* asked: the viewer pressed Play Now, or follows the others later. */
void mpx_next_open(MpxNextOpening *o, const MpxNextSeats *seats, bool asked,
                   uint64_t now_ms);
MpxNextStep mpx_next_step(const MpxNextOpening *o, uint64_t now_ms);
/* What a look came to. Returns false when the room cannot be made now. */
bool mpx_next_looked(MpxNextOpening *o, bool answered, bool found,
                     uint64_t now_ms);
void mpx_next_made(MpxNextOpening *o, uint64_t now_ms);
/* Plex understood and said no: somebody is no friend of this viewer's. */
void mpx_next_refused(MpxNextOpening *o, uint64_t now_ms);
/* The answer never came, so the room can be there or not. */
void mpx_next_lost(MpxNextOpening *o, uint64_t now_ms);

/* ---- Starting it ----------------------------------------------------------- */

typedef struct MpxNextArrival {
  uint64_t awaited[MPX_NEXT_SEATS]; /* mpx_next_name of who was there before. */
  size_t awaited_count;
  uint8_t phase;
  uint64_t since_ms;
} MpxNextArrival;

void mpx_next_arrive(MpxNextArrival *a, const MpxNextSeats *before);
bool mpx_next_complete(const MpxNextSeats *seats, const uint64_t *awaited,
                       size_t awaited_count);
/* Whether this seat starts the room now, which it says once. To be asked every
 * frame. */
bool mpx_next_starts(MpxNextArrival *a, const MpxNextSeats *seats,
                     bool has_started, uint64_t now_ms);

#ifdef __cplusplus
}
#endif
#endif
