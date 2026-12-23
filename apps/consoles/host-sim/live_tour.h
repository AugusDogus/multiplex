#ifndef MPX_LIVE_TOUR_H
#define MPX_LIVE_TOUR_H
#include "sim_raster.h"

typedef struct TourOptions {
  const char *server, *out_dir;
  /* Tokens to start signed in with, or NULL to show the PIN. */
  const char *token, *account_token;
  bool auto_approve; /* Approve the PIN on the local emulator. */
  bool play;
} TourOptions;

bool live_tour(const TourOptions *options, MpxTier tier, MpxPad pad);
#endif
