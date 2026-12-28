/* The Wii's controllers and widescreen, as test-gx.sh runs them on the host. */
#include "gx_hal.h"
#include "gx_wii_pad.h"
#include "../shared/mpx_wide.h"
#include <assert.h>
#include <stdio.h>

static bool widens(MpxRect from, int x, int w) {
  const MpxDrawCmd cmd = {.rect = from, .flags = MPX_DRAW_FLAG_FULL_BLEED};
  MpxRect to = mpx_wide_rect(&cmd, 640);
  return to.x == x && to.w == w && to.y == from.y && to.h == from.h;
}

int main(void) {
  assert(widens((MpxRect){0, 0, 640, 480}, -107, 854));
  assert(widens((MpxRect){0, 0, 200, 480}, -107, 307));
  assert(widens((MpxRect){212, 0, 428, 270}, 212, 535)); /* The backdrop. */
  assert(widens((MpxRect){212, 0, 300, 270}, 212, 300)); /* A shade inside. */

  MpxPad pad = MPX_PAD_WII;
  const MpxWiiPlugged none = MPX_WII_PLUGGED_NONE;
  assert(mpx_wii_buttons(MPX_WII_UP, none, &pad) == MPX_BTN_UP);
  assert(mpx_wii_buttons(MPX_WII_MINUS, none, &pad) == MPX_BTN_L1);
  assert(mpx_wii_buttons(MPX_WII_PLUS, none, &pad) == MPX_BTN_R1);

  /* 2 turns the Remote on its side, and it stays there until A or B. */
  assert(mpx_wii_buttons(MPX_WII_2, none, &pad) == MPX_BTN_ACCEPT);
  assert(pad == MPX_PAD_WII_SIDEWAYS);
  assert(mpx_wii_buttons(MPX_WII_RIGHT, none, &pad) == MPX_BTN_UP);
  assert(mpx_wii_buttons(MPX_WII_LEFT, none, &pad) == MPX_BTN_DOWN);
  assert(mpx_wii_buttons(MPX_WII_UP, none, &pad) == MPX_BTN_LEFT);
  assert(mpx_wii_buttons(MPX_WII_DOWN, none, &pad) == MPX_BTN_RIGHT);
  assert(mpx_wii_buttons(0u, none, &pad) == 0u && pad == MPX_PAD_WII_SIDEWAYS);
  assert(mpx_wii_buttons(MPX_WII_1, none, &pad) == MPX_BTN_BACK);
  assert(mpx_wii_buttons(MPX_WII_A, none, &pad) == MPX_BTN_ACCEPT);
  assert(pad == MPX_PAD_WII);

  /* The Nunchuk's Z and C have the bits of the Classic's Up and Left. */
  const uint32_t z = 0x0001u << 16, c = 0x0002u << 16;
  assert(mpx_wii_buttons(z | c, MPX_WII_PLUGGED_NUNCHUK, &pad) == 0u);
  assert(mpx_wii_buttons(MPX_WII_2, MPX_WII_PLUGGED_NUNCHUK, &pad) == 0u);
  assert(pad == MPX_PAD_WII);

  const MpxWiiPlugged classic = MPX_WII_PLUGGED_CLASSIC;
  assert(mpx_wii_buttons((uint32_t)MPX_WII_CLASSIC_UP << 16, classic, &pad) ==
         MPX_BTN_UP);
  assert(pad == MPX_PAD_WII_CLASSIC);
  assert(mpx_wii_buttons((uint32_t)MPX_WII_CLASSIC_L << 16, classic, &pad) ==
         MPX_BTN_L1);
  assert(mpx_wii_buttons((uint32_t)MPX_WII_CLASSIC_ZR << 16, classic, &pad) ==
         MPX_BTN_R2);
  /* The Remote it hangs from still works. */
  assert(mpx_wii_buttons(MPX_WII_A, classic, &pad) == MPX_BTN_ACCEPT);
  assert(pad == MPX_PAD_WII);
  puts("PASS: Wii widescreen, Remote, sideways, Nunchuk and Classic Controller");
}
