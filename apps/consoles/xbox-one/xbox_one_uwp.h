#ifndef MPX_XBOX_ONE_UWP_H
#define MPX_XBOX_ONE_UWP_H

/*
 * What xbox_one_hal.c needs from the Universal Windows Platform, the only kind
 * of app a retail Xbox One runs in Developer Mode. It has no GDI, no waveOut
 * and no USER32 windows. xbox_one_uwp.cpp implements this in C++/WinRT. Call
 * everything from the thread that runs mpx_x1_main().
 */
#include "mpx_hal.h"
#include "xbox_one_screen.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { X1_UWP_AUDIO_FRAMES = 1024 }; /* 21 ms at 48 kHz, eight queued */

/* Opens xbox_one_screen.h for w x h pixels. */
bool x1_uwp_open_screen(uint32_t w, uint32_t h);
/* 48 kHz stereo S16. False without a sound device. What is written then takes
 * as long as it would with one, and is not heard. */
bool x1_uwp_open_audio(void);
bool x1_uwp_audio_ready(void);
void x1_uwp_audio_write(const int16_t *stereo, size_t frames);
/* Frames written that have not been played, and how many frames after that a
 * sample is heard. */
uint32_t x1_uwp_audio_queued(void);
uint32_t x1_uwp_audio_device_lag(void);
void x1_uwp_close(void);
/* Keeps the console from dimming the screen, or no longer does. */
void x1_uwp_keep_bright(bool on);
/* Handles window events. False once the window closed. */
bool x1_uwp_pump(void);
/* All connected controllers and the keyboard as one. */
void x1_uwp_input(MpxInputState *out);
/* The app's own folder, which outlives updates. False if out is too small. */
bool x1_uwp_storage_dir(char *out, size_t cap);
bool x1_uwp_is_one_x(void);
bool x1_uwp_is_one_s(void);

/* main() of main.c, renamed by the build. */
int mpx_x1_main(int argc, char **argv);

#ifdef __cplusplus
}
#endif

#endif /* MPX_XBOX_ONE_UWP_H */
