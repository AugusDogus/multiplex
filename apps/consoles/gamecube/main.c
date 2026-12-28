#include "gx_app.h"

int main(void) {
  const MpxAppConfig cfg = {"gamecube", "gc-dol001-bba", MPX_TIER_4,
                            UINT64_C(24) * 1024u * 1024u, MPX_PAD_GAMECUBE, false};
  return mpx_gx_run(MPX_GX_MODEL_GAMECUBE, &cfg);
}
