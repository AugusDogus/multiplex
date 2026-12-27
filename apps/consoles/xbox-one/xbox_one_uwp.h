#ifndef MPX_XBOX_ONE_UWP_H
#define MPX_XBOX_ONE_UWP_H

/*
 * What xbox_one_hal.c needs from the Universal Windows Platform, the only kind
 * of app a retail Xbox One runs in Developer Mode. It has no GDI, no waveOut
 * and no USER32 windows. xbox_one_uwp.cpp implements this in C++/WinRT. Call
 * everything from the thread that runs mpx_x1_main().
 */
#include "mpx_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { X1_UWP_AUDIO_FRAMES = 1024 }; /* 21 ms at 48 kHz, four queued */

/* A swap chain of w x h BGRA8 pixels, scaled to the screen. */
bool x1_uwp_open_screen(uint32_t w, uint32_t h);
/* Shows top-down rows and waits for the display. */
void x1_uwp_present(const uint32_t *pixels, uint32_t stride_px);
/* 48 kHz stereo S16. */
bool x1_uwp_open_audio(void);
bool x1_uwp_audio_ready(void);
void x1_uwp_audio_write(const int16_t *stereo, size_t frames);
void x1_uwp_close(void);
/* Handles window events. False once the window closed. */
bool x1_uwp_pump(void);
/* All connected controllers as one. */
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
