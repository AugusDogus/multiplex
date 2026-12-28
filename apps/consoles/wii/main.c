#include "gx_app.h"

int main(void) {
  const MpxAppConfig cfg = {"wii", "wii-rvl001-ios", MPX_TIER_4,
                            UINT64_C(88) * 1024u * 1024u, MPX_PAD_WII, false};
  return mpx_gx_run(MPX_GX_MODEL_WII, &cfg);
}
