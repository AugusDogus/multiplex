#include "mpx_succession.h"

#include "mpx_plex_internal.h"

#include <string.h>

/* ---- Whose turn it is ----------------------------------------------------- */

bool mpx_next_goes_on(const char *name) {
  static const char ours[] = "Multiplex";
  const size_t n = sizeof(ours) - 1u;
  char app[MPX_PLEX_WS_NAME_MAX];
  if (name == NULL || mpx_plex_seat_account(name) == 0u ||
      mpx_json_find_str(mpx_slice_from_cstr(name), "deviceName", app,
                        sizeof(app)) != MPX_OK)
    return false;
  return !strncmp(app, ours, n) && (app[n] == '\0' || app[n] == ' ');
}

static bool other(const MpxNextSeats *seats, size_t i) {
  return strcmp(seats->names[i], seats->own) != 0 &&
         mpx_next_goes_on(seats->names[i]);
}

size_t mpx_next_others(const MpxNextSeats *seats) {
  size_t n = 0u;
  for (size_t i = 0u; i < seats->count; ++i)
    n += other(seats, i);
  return n;
}

uint32_t mpx_next_turn(const MpxNextSeats *seats) {
  const uint64_t host = seats->host;
  const bool first = host != 0u && mpx_plex_seat_account(seats->own) == host;
  uint32_t turn = 0u;
  for (size_t i = 0u; i < seats->count; ++i) {
    if (!other(seats, i))
      continue;
    const char *name = seats->names[i];
    const bool theirs = host != 0u && mpx_plex_seat_account(name) == host;
    turn += theirs != first ? theirs : strcmp(name, seats->own) < 0;
  }
  return turn;
}

uint64_t mpx_next_name(const char *name) {
  size_t n = strlen(name);
  while (n > 0u && name[n - 1u] == '_')
    --n;
  uint64_t hash = UINT64_C(14695981039346656037);
  for (size_t i = 0u; i < n; ++i)
    hash = (hash ^ (uint8_t)name[i]) * UINT64_C(1099511628211);
  return hash;
}

/* ---- Finding or making the room ------------------------------------------- */

enum {
  TURN = 0,    /* A seat before this one makes it. */
  LAST_LOOK,   /* It also finds the room of a try whose answer got lost. */
  MAKE,
  THEIRS,      /* Refused here. Another seat may be allowed to. */
  FOR_FRIENDS,
  SETTLE,      /* Another one can have been made at the same moment. */
  DONE
};

/* Looks from now on for as long as left_ms last, then goes on with next. */
static void look_for(MpxNextOpening *o, uint8_t phase, uint32_t turns,
                     uint64_t now_ms) {
  o->phase = phase;
  o->left_ms = turns * (uint32_t)MPX_NEXT_TURN_MS;
  o->due_ms = now_ms;
  if (o->left_ms == 0u)
    ++o->phase;
}

void mpx_next_open(MpxNextOpening *o, const MpxNextSeats *seats, bool asked,
                   uint64_t now_ms) {
  *o = (MpxNextOpening){.others = (uint32_t)mpx_next_others(seats)};
  look_for(o, TURN, asked ? 0u : mpx_next_turn(seats), now_ms);
}

MpxNextStep mpx_next_step(const MpxNextOpening *o, uint64_t now_ms) {
  if (o->phase == DONE)
    return MPX_NEXT_DONE;
  if (now_ms < o->due_ms)
    return MPX_NEXT_WAIT;
  return o->phase == MAKE          ? MPX_NEXT_MAKE
         : o->phase == FOR_FRIENDS ? MPX_NEXT_MAKE_FOR_FRIENDS
                                   : MPX_NEXT_LOOK;
}

static void settle(MpxNextOpening *o, uint32_t least, uint64_t now_ms) {
  o->phase = o->others >= least ? SETTLE : DONE;
  o->due_ms = now_ms + MPX_NEXT_SETTLE_MS;
}

bool mpx_next_looked(MpxNextOpening *o, bool answered, bool found,
                     uint64_t now_ms) {
  if (o->phase == SETTLE || (found && o->phase == THEIRS)) {
    o->phase = DONE;
  } else if (found) {
    settle(o, 2u, now_ms);
  } else if (o->phase == LAST_LOOK) {
    if (!answered)
      return false;
    o->phase = MAKE;
  } else if (o->left_ms <= MPX_NEXT_LOOK_MS) {
    o->due_ms = now_ms + o->left_ms;
    ++o->phase;
  } else {
    o->due_ms = now_ms + MPX_NEXT_LOOK_MS;
    o->left_ms -= MPX_NEXT_LOOK_MS;
  }
  return true;
}

void mpx_next_made(MpxNextOpening *o, uint64_t now_ms) {
  settle(o, 1u, now_ms);
}

void mpx_next_refused(MpxNextOpening *o, uint64_t now_ms) {
  look_for(o, THEIRS, o->others, now_ms);
}

void mpx_next_lost(MpxNextOpening *o, uint64_t now_ms) {
  o->phase = LAST_LOOK;
  o->due_ms = now_ms;
}

/* ---- Starting it ----------------------------------------------------------- */

enum { LOADING = 0, COMING, GRACE, TURNS, OVER };

void mpx_next_arrive(MpxNextArrival *a, const MpxNextSeats *before) {
  *a = (MpxNextArrival){0};
  for (size_t i = 0u; i < before->count; ++i)
    if (other(before, i))
      a->awaited[a->awaited_count++] = mpx_next_name(before->names[i]);
}

bool mpx_next_complete(const MpxNextSeats *seats, const uint64_t *awaited,
                       size_t awaited_count) {
  size_t came = 0u;
  for (size_t i = 0u; i < seats->count; ++i)
    if (other(seats, i) && !seats->ready[i])
      return false;
  for (size_t a = 0u; a < awaited_count; ++a)
    for (size_t i = 0u; i < seats->count; ++i)
      if (other(seats, i) && mpx_next_name(seats->names[i]) == awaited[a]) {
        ++came;
        break;
      }
  return came == awaited_count;
}

static bool own_ready(const MpxNextSeats *seats) {
  for (size_t i = 0u; i < seats->count; ++i)
    if (seats->ready[i] && !strcmp(seats->names[i], seats->own))
      return true;
  return false;
}

bool mpx_next_starts(MpxNextArrival *a, const MpxNextSeats *seats,
                     bool has_started, uint64_t now_ms) {
  if (has_started)
    a->phase = OVER;
  if (a->phase == LOADING && own_ready(seats)) {
    a->phase = COMING;
    a->since_ms = now_ms;
  }
  if (a->phase == COMING &&
      (now_ms - a->since_ms >= MPX_NEXT_COME_MS ||
       mpx_next_complete(seats, a->awaited, a->awaited_count))) {
    a->phase = GRACE;
    a->since_ms = now_ms;
  }
  if (a->phase == GRACE && (now_ms - a->since_ms >= MPX_NEXT_GRACE_MS ||
                            mpx_next_complete(seats, NULL, 0u))) {
    a->phase = TURNS;
    a->since_ms = now_ms + mpx_next_turn(seats) * (uint64_t)MPX_NEXT_START_MS;
  }
  if (a->phase != TURNS || now_ms < a->since_ms)
    return false;
  a->phase = OVER;
  return true;
}
