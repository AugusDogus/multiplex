#include "mpx_app.h"
#include <stdio.h>

int main(void) {
  static MpxApp app;
  static MpxDrawList list;
  const MpxAppConfig config = {"gamecube", "strobe", MPX_TIER_4,
                               UINT64_C(24) * 1024u * 1024u, MPX_PAD_GAMECUBE};
  if (mpx_app_init(&app, &config, 0) != MPX_OK ||
      mpx_app_seed_demo(&app) != MPX_OK) {
    fputs("Could not seed the C11 host catalog.\n", stderr);
    return 1;
  }

  const MpxScreen screens[] = {MPX_SCREEN_HOME, MPX_SCREEN_DETAIL,
                               MPX_SCREEN_PLAYER, MPX_SCREEN_ROOM};
  for (size_t i = 0; i < sizeof(screens) / sizeof(screens[0]); ++i) {
    if (mpx_app_set_screen(&app, screens[i]) != MPX_OK) {
      fprintf(stderr, "Could not enter screen %d.\n", screens[i]);
      return 1;
    }
    for (unsigned frame = 0; frame < 10000; ++frame) {
      if (mpx_app_render(&app, &list, 0) != MPX_OK || list.cmd_count == 0) {
        fprintf(stderr, "Invalid draw list on screen %d, frame %u.\n",
                screens[i], frame);
        return 1;
      }
    }
  }
  return 0;
}
