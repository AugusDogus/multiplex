#ifndef MPX_XBOX_ONE_KEYS_H
#define MPX_XBOX_ONE_KEYS_H

/*
 * Key events, waiting for the frame that looks at them. A key can go down and
 * up again within one frame, or twice while a frame takes long. Each press is
 * seen by a frame of its own, so none is lost and two never count as one.
 */
#include <stdbool.h>
#include <stdint.h>

enum { X1_KEYS_WAITING = 32 };

typedef struct X1Keys {
  struct {
    uint32_t button;
    bool down;
  } events[X1_KEYS_WAITING];
  uint32_t first, count;
  uint32_t down; /* after all events */
  uint32_t held; /* as far as frames have looked */
} X1Keys;

/* Windows repeats the event of a key that stays down. The app has a pace of
 * its own for that. */
static inline void x1_keys_event(X1Keys *k, uint32_t button, bool down) {
  if (button == 0u || ((k->down & button) != 0u) == down) {
    return;
  }
  if (k->count == X1_KEYS_WAITING) {
    return;
  }
  k->down = down ? k->down | button : k->down & ~button;
  const uint32_t at = (k->first + k->count++) % X1_KEYS_WAITING;
  k->events[at].button = button;
  k->events[at].down = down;
}

/* The buttons one frame sees. */
static inline uint32_t x1_keys_frame(X1Keys *k) {
  uint32_t changed = 0u;
  while (k->count > 0u) {
    const uint32_t button = k->events[k->first].button;
    if ((changed & button) != 0u) {
      break;
    }
    changed |= button;
    k->held = k->events[k->first].down ? k->held | button : k->held & ~button;
    k->first = (k->first + 1u) % X1_KEYS_WAITING;
    --k->count;
  }
  return k->held;
}

#endif /* MPX_XBOX_ONE_KEYS_H */
