#ifndef MPX_SCENES_H
#define MPX_SCENES_H
#include "mpx_app.h"

typedef struct Scene {
  const char *name;
  /* Starts from a freshly seeded offline catalog on Home. */
  void (*open)(MpxApp *app);
} Scene;
extern const Scene scenes[];
extern const size_t scene_count;
#endif
