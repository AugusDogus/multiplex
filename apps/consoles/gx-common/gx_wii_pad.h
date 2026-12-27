#ifndef MPX_GX_WII_PAD_H
#define MPX_GX_WII_PAD_H

/*
 * What the Wii's controllers do, without libogc so that the host can test it.
 *
 *            Remote    held sideways  Classic Controller
 *   accept   A         2              a
 *   back     B         1              b
 *   menu     HOME      HOME           HOME
 *   play     -         -              +
 *   L1 / R1  - / +     - / +          L / R
 *   L2 / R2  -         -              ZL / ZR
 *
 * A Remote cannot tell how it is held, but the hand can: 1 and 2 are only in
 * reach sideways, A and B only upright. Whichever is pressed settles it. A
 * Nunchuk adds its stick, and keeps the Remote upright.
 */
#include "mpx_app.h"

/* Bits of WPAD_ButtonsHeld. The upper half depends on what is plugged in. */
enum {
  MPX_WII_2 = 0x0001,
  MPX_WII_1 = 0x0002,
  MPX_WII_B = 0x0004,
  MPX_WII_A = 0x0008,
  MPX_WII_MINUS = 0x0010,
  MPX_WII_HOME = 0x0080,
  MPX_WII_LEFT = 0x0100,
  MPX_WII_RIGHT = 0x0200,
  MPX_WII_DOWN = 0x0400,
  MPX_WII_UP = 0x0800,
  MPX_WII_PLUS = 0x1000,
  MPX_WII_CLASSIC_UP = 0x0001,
  MPX_WII_CLASSIC_LEFT = 0x0002,
  MPX_WII_CLASSIC_ZR = 0x0004,
  MPX_WII_CLASSIC_A = 0x0010,
  MPX_WII_CLASSIC_B = 0x0040,
  MPX_WII_CLASSIC_ZL = 0x0080,
  MPX_WII_CLASSIC_R = 0x0200,
  MPX_WII_CLASSIC_PLUS = 0x0400,
  MPX_WII_CLASSIC_HOME = 0x0800,
  MPX_WII_CLASSIC_L = 0x2000,
  MPX_WII_CLASSIC_DOWN = 0x4000,
  MPX_WII_CLASSIC_RIGHT = 0x8000
};

typedef enum MpxWiiPlugged {
  MPX_WII_PLUGGED_NONE = 0,
  MPX_WII_PLUGGED_NUNCHUK,
  MPX_WII_PLUGGED_CLASSIC
} MpxWiiPlugged;

typedef struct MpxWiiButton {
  uint32_t bit, action;
} MpxWiiButton;

static inline uint32_t mpx_wii_map(uint32_t held, const MpxWiiButton *map,
                                   size_t count) {
  uint32_t out = 0u;
  for (size_t i = 0u; i < count; ++i)
    if ((held & map[i].bit) != 0u)
      out |= map[i].action;
  return out;
}

/* MPX_BTN_* for what is held. pad is how the Remote was held so far, and
 * becomes the controller last used, for the hints on screen. */
static inline uint32_t mpx_wii_buttons(uint32_t held, MpxWiiPlugged plugged,
                                       MpxPad *pad) {
  static const MpxWiiButton upright[] = {
      {MPX_WII_UP, MPX_BTN_UP},       {MPX_WII_DOWN, MPX_BTN_DOWN},
      {MPX_WII_LEFT, MPX_BTN_LEFT},   {MPX_WII_RIGHT, MPX_BTN_RIGHT},
      {MPX_WII_A, MPX_BTN_ACCEPT},    {MPX_WII_B, MPX_BTN_BACK},
      {MPX_WII_HOME, MPX_BTN_MENU},   {MPX_WII_MINUS, MPX_BTN_L1},
      {MPX_WII_PLUS, MPX_BTN_R1}};
  /* The pointing end is on the left, so the pad's Up points there. */
  static const MpxWiiButton sideways[] = {
      {MPX_WII_UP, MPX_BTN_LEFT},     {MPX_WII_DOWN, MPX_BTN_RIGHT},
      {MPX_WII_LEFT, MPX_BTN_DOWN},   {MPX_WII_RIGHT, MPX_BTN_UP},
      {MPX_WII_2, MPX_BTN_ACCEPT},    {MPX_WII_1, MPX_BTN_BACK},
      {MPX_WII_HOME, MPX_BTN_MENU},   {MPX_WII_MINUS, MPX_BTN_L1},
      {MPX_WII_PLUS, MPX_BTN_R1}};
  static const MpxWiiButton classic[] = {
      {MPX_WII_CLASSIC_UP, MPX_BTN_UP},
      {MPX_WII_CLASSIC_DOWN, MPX_BTN_DOWN},
      {MPX_WII_CLASSIC_LEFT, MPX_BTN_LEFT},
      {MPX_WII_CLASSIC_RIGHT, MPX_BTN_RIGHT},
      {MPX_WII_CLASSIC_A, MPX_BTN_ACCEPT},
      {MPX_WII_CLASSIC_B, MPX_BTN_BACK},
      {MPX_WII_CLASSIC_HOME, MPX_BTN_MENU},
      {MPX_WII_CLASSIC_PLUS, MPX_BTN_PLAY_PAUSE},
      {MPX_WII_CLASSIC_L, MPX_BTN_L1},
      {MPX_WII_CLASSIC_R, MPX_BTN_R1},
      {MPX_WII_CLASSIC_ZL, MPX_BTN_L2},
      {MPX_WII_CLASSIC_ZR, MPX_BTN_R2}};
  const uint32_t remote = held & 0xFFFFu, extra = held >> 16;
  if (plugged == MPX_WII_PLUGGED_CLASSIC && extra != 0u) {
    *pad = MPX_PAD_WII_CLASSIC;
    return mpx_wii_map(extra, classic, sizeof(classic) / sizeof(classic[0]));
  }
  if (plugged == MPX_WII_PLUGGED_NUNCHUK || (remote & (MPX_WII_A | MPX_WII_B)))
    *pad = MPX_PAD_WII;
  else if ((remote & (MPX_WII_1 | MPX_WII_2)) != 0u)
    *pad = MPX_PAD_WII_SIDEWAYS;
  else if (remote != 0u && *pad != MPX_PAD_WII_SIDEWAYS)
    *pad = MPX_PAD_WII;
  return *pad == MPX_PAD_WII_SIDEWAYS
             ? mpx_wii_map(remote, sideways,
                           sizeof(sideways) / sizeof(sideways[0]))
             : mpx_wii_map(remote, upright,
                           sizeof(upright) / sizeof(upright[0]));
}

#endif
