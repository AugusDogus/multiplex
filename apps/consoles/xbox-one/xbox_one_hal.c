/*
 * Xbox One (1080p60) & Xbox One X (4K60 HDR10) Win32/GDK HAL
 * Clean-room MIT C11 implementation (zero malloc).
 *
 * Every frame renders through mpx_fb_render into a static 1920x1080
 * ARGB8888 framebuffer. On _WIN32 (Xbox GDK, Windows, Wine) that buffer is a
 * top-down BI_RGB 32bpp DIB scaled into the window with StretchDIBits, input
 * comes from XInput plus the focused-window keyboard, audio drains the PCM
 * ring into waveOut, and storage persists under %LOCALAPPDATA%\Multiplex.
 * MPX_HOST_CONTRACT_CHECK keeps the pure software path (no window, input
 * reports MPX_ERR_UNSUPPORTED, RAM storage).
 *
 * That Win32 layer is for a PC. On the console the app is a UWP app, and
 * xbox_one_uwp.cpp takes the place of the window, the pad and the sound.
 */
#include "xbox_one_hal.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <string.h>

#if defined(_WIN32) && !defined(MPX_HOST_CONTRACT_CHECK)
#define MPX_X1_WINDOWS 1
/* windows.h must precede mmsystem.h and xinput.h. */
#include <windows.h>

#include <stdio.h>
#if WINAPI_FAMILY_PARTITION(WINAPI_PARTITION_DESKTOP)
#define MPX_X1_WIN32 1
#include <mmsystem.h>
#include <xinput.h>
#else
#define MPX_X1_UWP 1
#include "../../../packages/mpx-core/src/mpx_fb_prims.h"
#include "xbox_one_uwp.h"
#endif
#endif

static MpxPlayerBuffer g_xbox_one_media_buf;
static uint32_t g_x1_fb[MPX_XBOX_ONE_FB_W * MPX_XBOX_ONE_FB_H];
static uint8_t g_x1_tex_pool[MPX_XBOX_ONE_TEX_POOL_BYTES];

MpxXboxOneModel mpx_xbox_one_detect_model(void) {
#if defined(MPX_X1_UWP)
  return x1_uwp_is_one_x()   ? MPX_XBOX_ONE_X
         : x1_uwp_is_one_s() ? MPX_XBOX_ONE_S
                             : MPX_XBOX_ONE_ORIGINAL;
#elif defined(_XBOX_ONE_X)
  return MPX_XBOX_ONE_X;
#else
  return MPX_XBOX_ONE_ORIGINAL;
#endif
}

/* ============================================================================
 * Drawing on several cores (see mpx_console_bands.h).
 * ============================================================================ */
#if defined(MPX_X1_WINDOWS)

/* The console gives a game six cores. The main thread draws too, and the video
 * decoder needs the last one. */
enum { X1_DRAW_HELPERS = 4 };
static HANDLE g_x1_draw_threads[X1_DRAW_HELPERS];
static HANDLE g_x1_draw_go, g_x1_draw_done;
static LONG g_x1_draw_helpers;
static MpxAtomicUInt g_x1_drawing;

static DWORD WINAPI x1_draw_main(void *arg) {
  for (;;) {
    (void)WaitForSingleObjectEx(g_x1_draw_go, INFINITE, FALSE);
    if (!atomic_load_explicit(&g_x1_drawing, memory_order_acquire)) {
      return 0u;
    }
    /* The main thread draws the same list and reports what is wrong. */
    (void)mpx_bands_draw(arg);
    (void)ReleaseSemaphore(g_x1_draw_done, 1, NULL);
  }
}

static void x1_draw_stop(void) {
  atomic_store_explicit(&g_x1_drawing, 0u, memory_order_release);
  if (g_x1_draw_helpers > 0) {
    (void)ReleaseSemaphore(g_x1_draw_go, g_x1_draw_helpers, NULL);
  }
  while (g_x1_draw_helpers > 0) {
    HANDLE thread = g_x1_draw_threads[--g_x1_draw_helpers];
    (void)WaitForSingleObjectEx(thread, INFINITE, FALSE);
    (void)CloseHandle(thread);
  }
  if (g_x1_draw_go != NULL) {
    (void)CloseHandle(g_x1_draw_go);
  }
  if (g_x1_draw_done != NULL) {
    (void)CloseHandle(g_x1_draw_done);
  }
  g_x1_draw_go = g_x1_draw_done = NULL;
}

/* With no helpers the main thread draws every band itself. */
static void x1_draw_start(MpxXboxOneContext *ctx) {
  SYSTEM_INFO info;
  GetNativeSystemInfo(&info);
  g_x1_draw_go = CreateSemaphoreExW(NULL, 0, X1_DRAW_HELPERS, NULL, 0u,
                                    SEMAPHORE_ALL_ACCESS);
  g_x1_draw_done = CreateSemaphoreExW(NULL, 0, X1_DRAW_HELPERS, NULL, 0u,
                                      SEMAPHORE_ALL_ACCESS);
  if (g_x1_draw_go != NULL && g_x1_draw_done != NULL) {
    atomic_store_explicit(&g_x1_drawing, 1u, memory_order_release);
    while (g_x1_draw_helpers < X1_DRAW_HELPERS &&
           (DWORD)g_x1_draw_helpers + 1u < info.dwNumberOfProcessors) {
      HANDLE thread = CreateThread(NULL, 0u, x1_draw_main, &ctx->bands, 0u, NULL);
      if (thread == NULL) {
        break;
      }
      g_x1_draw_threads[g_x1_draw_helpers++] = thread;
    }
  }
  ctx->draw_threads = (uint32_t)g_x1_draw_helpers + 1u;
}

#endif /* MPX_X1_WINDOWS */

static MpxStatus x1_draw(MpxXboxOneContext *ctx, const MpxFbTarget *target,
                         const MpxDrawList *list) {
  MpxStatus st = mpx_bands_begin(&ctx->bands, &ctx->fb_renderer, target, list);
  if (st != MPX_OK || !ctx->bands.any_stale) {
    return st;
  }
#if defined(MPX_X1_WINDOWS)
  const LONG helpers = g_x1_draw_helpers;
  if (helpers > 0) {
    (void)ReleaseSemaphore(g_x1_draw_go, helpers, NULL);
  }
  st = mpx_bands_draw(&ctx->bands);
  for (LONG i = 0; i < helpers; ++i) {
    (void)WaitForSingleObjectEx(g_x1_draw_done, INFINITE, FALSE);
  }
  return st;
#else
  return mpx_bands_draw(&ctx->bands);
#endif
}

/* ============================================================================
 * Storage under the app data folder, on a PC and on the console.
 * ============================================================================ */
#if defined(MPX_X1_WINDOWS)

static char g_x1_storage_dir[256];

/* Same key grammar as mpx_console_io's file store. */
static bool x1_valid_key(const char *key) {
  if (key == NULL || key[0] == '\0') {
    return false;
  }
  size_t n = strspn(
      key, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-");
  return key[n] == '\0' && n < MPX_KV_KEY_MAX;
}

/* The CRT rename() cannot replace an existing file on Windows, so writes go
 * to <key>.tmp and MoveFileExA(MOVEFILE_REPLACE_EXISTING) swaps them in.
 * Reads and deletes use the shared mpx_console_io file store. */
static MpxStatus x1_storage_write(void *vctx, const char *key,
                                  const uint8_t *data, size_t len) {
  (void)vctx;
  if (!x1_valid_key(key) || (data == NULL && len != 0u)) {
    return MPX_ERR_INVALID_ARG;
  }
  char path[sizeof(g_x1_storage_dir) + MPX_KV_KEY_MAX + 8];
  char tmp[sizeof(path)];
  int n = snprintf(path, sizeof(path), "%s\\%s", g_x1_storage_dir, key);
  int t = snprintf(tmp, sizeof(tmp), "%s\\%s.tmp", g_x1_storage_dir, key);
  if (n < 0 || (size_t)n >= sizeof(path) || t < 0 || (size_t)t >= sizeof(tmp)) {
    return MPX_ERR_BUFFER_TOO_SMALL;
  }
  FILE *f = fopen(tmp, "wb");
  if (f == NULL) {
    return MPX_ERR_IO;
  }
  bool failed = len != 0u && fwrite(data, 1u, len, f) != len;
  if (fclose(f) != 0 || failed ||
      !MoveFileExA(tmp, path,
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    (void)DeleteFileA(tmp);
    return MPX_ERR_IO;
  }
  return MPX_OK;
}

static void x1_storage_init(MpxXboxOneContext *ctx, MpxStorageHal *out) {
  char base[200];
#if defined(MPX_X1_UWP)
  const bool found = x1_uwp_storage_dir(base, sizeof(base));
#else
  const DWORD n = GetEnvironmentVariableA("LOCALAPPDATA", base, sizeof(base));
  const bool found = n != 0u && n < sizeof(base);
#endif
  if (!found) {
    printf("MPX_X1 storage=ram reason=no app data folder; sign-in will not "
           "persist across runs\n");
    return;
  }
  int w = snprintf(g_x1_storage_dir, sizeof(g_x1_storage_dir),
                   "%s\\Multiplex", base);
  if (w < 0 || (size_t)w >= sizeof(g_x1_storage_dir)) {
    return;
  }
  if (!CreateDirectoryA(g_x1_storage_dir, NULL) &&
      GetLastError() != ERROR_ALREADY_EXISTS) {
    printf("MPX_X1 storage=ram reason=CreateDirectoryA(%s) error=%lu; sign-in "
           "will not persist across runs\n",
           g_x1_storage_dir, (unsigned long)GetLastError());
    return;
  }
  MpxStorageHal file_hal;
  if (mpx_kv_storage_init_posix(&ctx->storage_ctx, g_x1_storage_dir,
                                &file_hal) != MPX_OK) {
    (void)mpx_kv_storage_init_ram(&ctx->storage_ctx, out);
    return;
  }
  *out = file_hal;
  out->write_blob = x1_storage_write;
  ctx->storage_persistent = true;
}

#endif /* MPX_X1_WINDOWS */

/* ============================================================================
 * Win32 platform layer: window, present, frame pacing, waveOut.
 * ============================================================================ */
#if defined(MPX_X1_WIN32)

enum {
  X1_WINDOW_W = 1280,
  X1_WINDOW_H = 720,
  X1_FRAME_US = 16667,
  X1_WAVE_RATE = 48000,
  X1_WAVE_CHANNELS = 2,
  X1_WAVE_BUFFERS = 2,
  X1_WAVE_FRAMES = 4096,
  X1_TRIGGER_PRESSED = 128,
  X1_STICK_NAV = 16384
};

static const char X1_WINDOW_CLASS[] = "MultiplexXboxOne";

typedef struct X1Win32 {
  MpxXboxOneContext *ctx;
  HWND hwnd;
  bool class_registered;
  BITMAPINFO bmi;
  LARGE_INTEGER qpc_freq;
  LARGE_INTEGER last_present;
  bool timer_period;
  HWAVEOUT wave;
  WAVEHDR wave_hdr[X1_WAVE_BUFFERS];
  bool wave_prepared[X1_WAVE_BUFFERS];
  int16_t wave_pcm[X1_WAVE_BUFFERS][X1_WAVE_FRAMES * X1_WAVE_CHANNELS];
} X1Win32;

static X1Win32 g_x1_win;

static void x1_win32_blit(HDC dc) {
  MpxXboxOneContext *ctx = g_x1_win.ctx;
  RECT rc;
  if (ctx == NULL || !GetClientRect(g_x1_win.hwnd, &rc)) {
    return;
  }
  (void)SetStretchBltMode(dc, HALFTONE);
  (void)SetBrushOrgEx(dc, 0, 0, NULL);
  (void)StretchDIBits(dc, 0, 0, rc.right - rc.left, rc.bottom - rc.top, 0, 0,
                      (int)ctx->fb_width, (int)ctx->fb_height, ctx->fb_pixels,
                      &g_x1_win.bmi, DIB_RGB_COLORS, SRCCOPY);
}

static LRESULT CALLBACK x1_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
  case WM_CLOSE:
    if (g_x1_win.ctx != NULL) {
      g_x1_win.ctx->quit_requested = true;
    }
    (void)DestroyWindow(hwnd);
    return 0;
  case WM_DESTROY:
    if (g_x1_win.hwnd == hwnd) {
      g_x1_win.hwnd = NULL;
      if (g_x1_win.ctx != NULL) {
        g_x1_win.ctx->window_open = false;
      }
    }
    PostQuitMessage(0);
    return 0;
  case WM_ERASEBKGND:
    return 1;
  case WM_PAINT: {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    if (dc != NULL) {
      x1_win32_blit(dc);
      (void)EndPaint(hwnd, &ps);
    }
    return 0;
  }
  default:
    return DefWindowProcA(hwnd, msg, wp, lp);
  }
}

/* Headless runs (no display, e.g. MPX_DUMP_FRAME under a bare Wine) keep
 * rendering into fb_pixels when the window cannot be created. */
static void x1_win32_open_window(MpxXboxOneContext *ctx) {
  HINSTANCE inst = GetModuleHandleA(NULL);
  WNDCLASSEXA wc;
  memset(&wc, 0, sizeof(wc));
  wc.cbSize = sizeof(wc);
  wc.style = CS_HREDRAW | CS_VREDRAW;
  wc.lpfnWndProc = x1_wndproc;
  wc.hInstance = inst;
  wc.hCursor = LoadCursorA(NULL, MAKEINTRESOURCEA(32512)); /* IDC_ARROW */
  wc.lpszClassName = X1_WINDOW_CLASS;
  if (RegisterClassExA(&wc) == 0 &&
      GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    printf("MPX_X1 window=unavailable RegisterClassExA error=%lu; rendering "
           "headless into fb_pixels\n",
           (unsigned long)GetLastError());
    return;
  }
  g_x1_win.class_registered = true;

  DWORD style = WS_OVERLAPPEDWINDOW;
  RECT rc = {0, 0, X1_WINDOW_W, X1_WINDOW_H};
  (void)AdjustWindowRect(&rc, style, FALSE);
  const char *title = ctx->model == MPX_XBOX_ONE_X ? "Multiplex - Xbox One X"
                                                   : "Multiplex - Xbox One";
  HWND hwnd = CreateWindowExA(0, X1_WINDOW_CLASS, title, style, CW_USEDEFAULT,
                              CW_USEDEFAULT, rc.right - rc.left,
                              rc.bottom - rc.top, NULL, NULL, inst, NULL);
  if (hwnd == NULL) {
    printf("MPX_X1 window=unavailable CreateWindowExA error=%lu; rendering "
           "headless into fb_pixels\n",
           (unsigned long)GetLastError());
    return;
  }
  g_x1_win.hwnd = hwnd;
  ctx->window_open = true;
  (void)ShowWindow(hwnd, SW_SHOW);
  (void)UpdateWindow(hwnd);
}

static void x1_win32_pump(MpxXboxOneContext *ctx) {
  MSG msg;
  while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
    if (msg.message == WM_QUIT) {
      ctx->quit_requested = true;
      continue;
    }
    (void)TranslateMessage(&msg);
    (void)DispatchMessageA(&msg);
  }
}

static void x1_win32_present(void) {
  if (g_x1_win.hwnd == NULL) {
    return;
  }
  HDC dc = GetDC(g_x1_win.hwnd);
  if (dc != NULL) {
    x1_win32_blit(dc);
    (void)ReleaseDC(g_x1_win.hwnd, dc);
  }
}

/* GDI has no vsync: sleep out the rest of a 60 Hz frame. */
static void x1_win32_pace(void) {
  if (g_x1_win.qpc_freq.QuadPart <= 0) {
    return;
  }
  LARGE_INTEGER now;
  (void)QueryPerformanceCounter(&now);
  if (g_x1_win.last_present.QuadPart != 0) {
    LONGLONG elapsed_us = (now.QuadPart - g_x1_win.last_present.QuadPart) *
                          1000000 / g_x1_win.qpc_freq.QuadPart;
    if (elapsed_us >= 0 && elapsed_us < X1_FRAME_US) {
      Sleep((DWORD)((X1_FRAME_US - elapsed_us) / 1000));
      (void)QueryPerformanceCounter(&now);
    }
  }
  g_x1_win.last_present = now;
}

static void x1_wave_open(MpxXboxOneContext *ctx) {
  WAVEFORMATEX wfx;
  memset(&wfx, 0, sizeof(wfx));
  wfx.wFormatTag = WAVE_FORMAT_PCM;
  wfx.nChannels = X1_WAVE_CHANNELS;
  wfx.nSamplesPerSec = X1_WAVE_RATE;
  wfx.wBitsPerSample = 16;
  wfx.nBlockAlign = (WORD)(X1_WAVE_CHANNELS * 2);
  wfx.nAvgBytesPerSec = X1_WAVE_RATE * wfx.nBlockAlign;
  MMRESULT mr =
      waveOutOpen(&g_x1_win.wave, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL);
  if (mr != MMSYSERR_NOERROR) {
    g_x1_win.wave = NULL;
    printf("MPX_X1 audio=unavailable waveOutOpen error=%u; playback continues "
           "silently\n",
           (unsigned)mr);
    return;
  }
  ctx->audio_open = true;
}

/* Refills every idle buffer (never written, or WHDR_DONE) from the ring. */
static void x1_wave_drain(MpxXboxOneContext *ctx) {
  if (!ctx->audio_open || !ctx->audio_ctx.open) {
    return;
  }
  uint8_t channels = ctx->audio_ctx.channels;
  if (channels != 1u && channels != 2u) {
    return;
  }
  for (size_t i = 0u; i < X1_WAVE_BUFFERS; ++i) {
    WAVEHDR *hdr = &g_x1_win.wave_hdr[i];
    if (g_x1_win.wave_prepared[i] && (hdr->dwFlags & WHDR_DONE) == 0u) {
      continue;
    }
    int16_t *pcm = g_x1_win.wave_pcm[i];
    size_t frames = mpx_pcm_ring_pop(&ctx->audio_ctx, pcm, X1_WAVE_FRAMES);
    if (frames == 0u) {
      return;
    }
    if (channels == 1u) {
      for (size_t f = frames; f-- > 0u;) {
        pcm[f * 2u + 1u] = pcm[f];
        pcm[f * 2u] = pcm[f];
      }
    }
    if (g_x1_win.wave_prepared[i]) {
      (void)waveOutUnprepareHeader(g_x1_win.wave, hdr, sizeof(*hdr));
      g_x1_win.wave_prepared[i] = false;
    }
    memset(hdr, 0, sizeof(*hdr));
    hdr->lpData = (LPSTR)(void *)pcm;
    hdr->dwBufferLength = (DWORD)(frames * X1_WAVE_CHANNELS * sizeof(int16_t));
    if (waveOutPrepareHeader(g_x1_win.wave, hdr, sizeof(*hdr)) !=
        MMSYSERR_NOERROR) {
      return;
    }
    g_x1_win.wave_prepared[i] = true;
    if (waveOutWrite(g_x1_win.wave, hdr, sizeof(*hdr)) != MMSYSERR_NOERROR) {
      (void)waveOutUnprepareHeader(g_x1_win.wave, hdr, sizeof(*hdr));
      g_x1_win.wave_prepared[i] = false;
      return;
    }
  }
}

static void x1_wave_close(MpxXboxOneContext *ctx) {
  if (!ctx->audio_open) {
    return;
  }
  (void)waveOutReset(g_x1_win.wave);
  for (size_t i = 0u; i < X1_WAVE_BUFFERS; ++i) {
    if (g_x1_win.wave_prepared[i]) {
      (void)waveOutUnprepareHeader(g_x1_win.wave, &g_x1_win.wave_hdr[i],
                                   sizeof(g_x1_win.wave_hdr[i]));
      g_x1_win.wave_prepared[i] = false;
    }
  }
  (void)waveOutClose(g_x1_win.wave);
  g_x1_win.wave = NULL;
  ctx->audio_open = false;
}

static uint32_t x1_xinput_buttons(const XINPUT_GAMEPAD *pad) {
  static const struct {
    WORD xi;
    uint32_t mpx;
  } map[] = {
      {XINPUT_GAMEPAD_DPAD_UP, MPX_BTN_UP},
      {XINPUT_GAMEPAD_DPAD_DOWN, MPX_BTN_DOWN},
      {XINPUT_GAMEPAD_DPAD_LEFT, MPX_BTN_LEFT},
      {XINPUT_GAMEPAD_DPAD_RIGHT, MPX_BTN_RIGHT},
      {XINPUT_GAMEPAD_A, MPX_BTN_ACCEPT},
      {XINPUT_GAMEPAD_B, MPX_BTN_BACK},
      {XINPUT_GAMEPAD_START, MPX_BTN_MENU}, /* the Menu button */
      {XINPUT_GAMEPAD_X, MPX_BTN_PLAY_PAUSE},
      {XINPUT_GAMEPAD_BACK, MPX_BTN_MENU},
      {XINPUT_GAMEPAD_Y, MPX_BTN_MENU},
      {XINPUT_GAMEPAD_LEFT_SHOULDER, MPX_BTN_L1},
      {XINPUT_GAMEPAD_RIGHT_SHOULDER, MPX_BTN_R1},
  };
  uint32_t out = 0u;
  for (size_t i = 0u; i < sizeof(map) / sizeof(map[0]); ++i) {
    if ((pad->wButtons & map[i].xi) != 0u) {
      out |= map[i].mpx;
    }
  }
  out |= pad->bLeftTrigger > X1_TRIGGER_PRESSED ? MPX_BTN_L2 : 0u;
  out |= pad->bRightTrigger > X1_TRIGGER_PRESSED ? MPX_BTN_R2 : 0u;
  /* The app navigates by buttons only, so a deflected stick acts as a D-pad. */
  if (pad->sThumbLY > X1_STICK_NAV) {
    out |= MPX_BTN_UP;
  } else if (pad->sThumbLY < -X1_STICK_NAV) {
    out |= MPX_BTN_DOWN;
  }
  if (pad->sThumbLX > X1_STICK_NAV) {
    out |= MPX_BTN_RIGHT;
  } else if (pad->sThumbLX < -X1_STICK_NAV) {
    out |= MPX_BTN_LEFT;
  }
  return out;
}

static uint32_t x1_keyboard_buttons(void) {
  if (g_x1_win.hwnd == NULL || GetForegroundWindow() != g_x1_win.hwnd) {
    return 0u;
  }
  static const struct {
    int vk;
    uint32_t mpx;
  } map[] = {
      {VK_UP, MPX_BTN_UP},         {VK_DOWN, MPX_BTN_DOWN},
      {VK_LEFT, MPX_BTN_LEFT},     {VK_RIGHT, MPX_BTN_RIGHT},
      {VK_RETURN, MPX_BTN_ACCEPT}, {VK_ESCAPE, MPX_BTN_BACK},
      {VK_BACK, MPX_BTN_BACK},     {VK_SPACE, MPX_BTN_PLAY_PAUSE},
      {'M', MPX_BTN_MENU},         {'Q', MPX_BTN_L1},
      {'E', MPX_BTN_R1},
  };
  uint32_t out = 0u;
  for (size_t i = 0u; i < sizeof(map) / sizeof(map[0]); ++i) {
    if ((GetAsyncKeyState(map[i].vk) & 0x8000) != 0) {
      out |= map[i].mpx;
    }
  }
  return out;
}

static void x1_platform_init(MpxXboxOneContext *ctx, MpxStorageHal *storage) {
  memset(&g_x1_win, 0, sizeof(g_x1_win));
  g_x1_win.ctx = ctx;
  BITMAPINFOHEADER *bh = &g_x1_win.bmi.bmiHeader;
  bh->biSize = sizeof(*bh);
  bh->biWidth = (LONG)ctx->fb_width;
  bh->biHeight = -(LONG)ctx->fb_height; /* negative: top-down rows */
  bh->biPlanes = 1;
  bh->biBitCount = 32;
  bh->biCompression = BI_RGB;
  (void)QueryPerformanceFrequency(&g_x1_win.qpc_freq);
  g_x1_win.timer_period = timeBeginPeriod(1u) == TIMERR_NOERROR;
  x1_storage_init(ctx, storage);
  x1_wave_open(ctx);
  x1_win32_open_window(ctx);
  x1_draw_start(ctx);
  printf("MPX_X1 platform window=%d audio=%d storage=%s\n",
         (int)ctx->window_open, (int)ctx->audio_open,
         ctx->storage_persistent ? g_x1_storage_dir : "ram");
}

static void x1_platform_shutdown(MpxXboxOneContext *ctx) {
  x1_draw_stop();
  x1_wave_close(ctx);
  if (g_x1_win.hwnd != NULL) {
    HWND hwnd = g_x1_win.hwnd;
    g_x1_win.hwnd = NULL;
    (void)DestroyWindow(hwnd);
    x1_win32_pump(ctx);
  }
  ctx->window_open = false;
  if (g_x1_win.class_registered) {
    (void)UnregisterClassA(X1_WINDOW_CLASS, GetModuleHandleA(NULL));
    g_x1_win.class_registered = false;
  }
  if (g_x1_win.timer_period) {
    (void)timeEndPeriod(1u);
    g_x1_win.timer_period = false;
  }
  g_x1_win.ctx = NULL;
}

#endif /* MPX_X1_WIN32 */

#if defined(MPX_X1_UWP)
enum {
  /* Sound starts once this much waits, so that one late frame is not heard. */
  X1_SOUND_CUSHION = 2400, /* 50 ms */
  X1_SOUND_PER_MS = 48
};

static uint32_t x1_ring_frames(const MpxPcmRingAudio *ring) {
  return atomic_load_explicit(&ring->write_pos, memory_order_acquire) -
         atomic_load_explicit(&ring->read_pos, memory_order_relaxed);
}

static void x1_uwp_drain_audio(MpxXboxOneContext *ctx) {
  static int16_t pcm[X1_UWP_AUDIO_FRAMES * 2];
  uint32_t lag = 0u;
  if (ctx->audio_ctx.open) {
    const bool dry = x1_uwp_audio_queued() == 0u;
    if (!dry || x1_ring_frames(&ctx->audio_ctx) >= X1_SOUND_CUSHION) {
      ctx->sound_gaps += dry && ctx->sound_heard > 0u;
      while (x1_uwp_audio_ready()) {
        const size_t frames = mpx_pcm_ring_pop(&ctx->audio_ctx, pcm,
                                               (size_t)X1_UWP_AUDIO_FRAMES);
        if (frames == 0u) {
          break;
        }
        if (ctx->audio_ctx.channels == 1u) {
          for (size_t f = frames; f-- > 0u;) {
            pcm[f * 2u + 1u] = pcm[f];
            pcm[f * 2u] = pcm[f];
          }
        }
        for (size_t i = 0u; i < frames * 2u; ++i) {
          ctx->sound_heard += pcm[i] != 0;
        }
        x1_uwp_audio_write(pcm, frames);
      }
    }
    lag = x1_ring_frames(&ctx->audio_ctx) + x1_uwp_audio_queued() +
          x1_uwp_audio_device_lag();
  }
  /* The device reports in steps of 10 ms. Do not shake the picture with it. */
  const int32_t now_q4 = (int32_t)(lag * 16u / X1_SOUND_PER_MS);
  ctx->sound_lag_q4 += (now_q4 - ctx->sound_lag_q4) / 8;
}

/* Hands over what was drawn, and the picture that goes under it. */
static void x1_uwp_show(MpxXboxOneContext *ctx) {
  const MpxBands *b = &ctx->bands;
  const int32_t height = (int32_t)ctx->fb_height;
  for (int32_t i = 0; i * MPX_BANDS_ROWS < height; ++i) {
    if (b->stale[i]) {
      const int32_t y1 = (i + 1) * MPX_BANDS_ROWS;
      x1_screen_update(ctx->fb_pixels, ctx->fb_stride_px,
                       (X1Rect){b->x0[i], i * MPX_BANDS_ROWS, b->x1[i],
                                y1 < height ? y1 : height});
    }
  }
  const X1Rect at = {ctx->video_at[0], ctx->video_at[1], ctx->video_at[2],
                     ctx->video_at[3]};
  const bool playing =
      ctx->submitted_video_planes > 0u && b->video_status == MPX_OK;
  x1_screen_present(playing ? &b->video : NULL, at, ctx->video_behind);
}

static void x1_platform_init(MpxXboxOneContext *ctx, MpxStorageHal *storage) {
  x1_storage_init(ctx, storage);
  ctx->audio_open = x1_uwp_open_audio();
  ctx->window_open = x1_uwp_open_screen(ctx->fb_width, ctx->fb_height);
  x1_draw_start(ctx);
  printf("MPX_X1 platform window=%d audio=%d storage=%s model=%d "
         "draw_threads=%u\n",
         (int)ctx->window_open, (int)ctx->audio_open,
         ctx->storage_persistent ? g_x1_storage_dir : "ram", (int)ctx->model,
         (unsigned)ctx->draw_threads);
}

static void x1_platform_shutdown(MpxXboxOneContext *ctx) {
  x1_draw_stop();
  x1_uwp_close();
  ctx->audio_open = false;
  ctx->window_open = false;
}
#endif /* MPX_X1_UWP */

/* ============================================================================
 * MpxGfxHal / MpxInputHal
 * ============================================================================ */

static void x1_push_quad(MpxXboxOneContext *ctx, MpxRect r, MpxColor rgba,
                         uint32_t tex_id) {
  if (ctx->submitted_quads >= MPX_XBOX_ONE_MAX_QUADS) {
    return;
  }
  ctx->quads[ctx->submitted_quads++] = (MpxXboxOneQuad){r, rgba, tex_id};
}

static MpxStatus x1_begin_frame(void *vctx, MpxRect *out_vp) {
  MpxXboxOneContext *ctx = (MpxXboxOneContext *)vctx;
  if (ctx == NULL || out_vp == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->submitted_quads = 0u;
  ctx->submitted_video_planes = 0u;
  out_vp->x = 0;
  out_vp->y = 0;
  out_vp->w = (int16_t)MPX_TIER2_LOGICAL_W;
  out_vp->h = (int16_t)MPX_TIER2_LOGICAL_H;
  return MPX_OK;
}

static MpxStatus x1_submit_drawlist(void *vctx, const MpxDrawList *list) {
  MpxXboxOneContext *ctx = (MpxXboxOneContext *)vctx;
  if (ctx == NULL || list == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxStatus vst = mpx_drawlist_validate_safe_area(list);
  if (vst != MPX_OK) {
    return vst;
  }
  const MpxDrawCmd *video = NULL;
  for (size_t i = 0u; i < list->cmd_count; ++i) {
    const MpxDrawCmd *c = &list->cmds[i];
    switch ((MpxDrawCmdType)c->type) {
    case MPX_DRAW_FILL_RECT:
    case MPX_DRAW_ROUND_RECT_9SLICE:
    case MPX_DRAW_GRADIENT_QUAD:
    case MPX_DRAW_SHADOW_RECT:
    case MPX_DRAW_GLYPH_RUN:
      x1_push_quad(ctx, c->rect, c->color, 0u);
      break;
    case MPX_DRAW_TEXTURE_QUAD:
      x1_push_quad(ctx, c->rect, c->color, c->data.texture_quad.texture_id);
      break;
    case MPX_DRAW_VIDEO_PLANE:
      x1_push_quad(ctx, c->rect, c->color, 0u);
      video = c;
      ctx->submitted_video_planes += 1u;
      break;
    case MPX_DRAW_CLIP_PUSH:
    case MPX_DRAW_CLIP_POP:
      break;
    }
  }
  const uint64_t position = ctx->media_ctx.position_ms;
  const uint64_t lag = (uint64_t)ctx->sound_lag_q4 / 16u;
  mpx_fb_renderer_set_video_position_ms(&ctx->fb_renderer,
                                        position > lag ? position - lag : 0u);
  MpxFbTarget target = {ctx->fb_pixels,    ctx->fb_width,       ctx->fb_height,
                        ctx->fb_stride_px, MPX_FB_PIX_ARGB8888, false};
#if defined(MPX_X1_UWP)
  /* The graphics chip draws the video, under the interface. */
  target.format = MPX_FB_PIX_ABGR8888_OVER_VIDEO;
  const MpxStatus st = x1_draw(ctx, &target, list);
  if (st == MPX_OK && video != NULL) {
    ctx->video_behind = video->data.video_plane.letterbox_color;
  }
  if (st == MPX_OK && video != NULL && ctx->bands.video_status == MPX_OK) {
    /* One unit of the interface is one pixel here. */
    const FbRectI32 plane = {video->rect.x, video->rect.y,
                             video->rect.x + video->rect.w,
                             video->rect.y + video->rect.h};
    const FbRectI32 at = mpx_fb_fit_video(plane, &ctx->bands.video);
    ctx->video_at[0] = at.x0;
    ctx->video_at[1] = at.y0;
    ctx->video_at[2] = at.x1;
    ctx->video_at[3] = at.y1;
  }
  return st;
#else
  (void)video;
  return x1_draw(ctx, &target, list);
#endif
}

static MpxStatus x1_end_frame(void *vctx) {
  MpxXboxOneContext *ctx = (MpxXboxOneContext *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if defined(MPX_X1_WIN32)
  x1_win32_present();
  x1_wave_drain(ctx);
  x1_win32_pump(ctx);
  x1_win32_pace();
#elif defined(MPX_X1_UWP)
  x1_uwp_show(ctx);
  x1_uwp_drain_audio(ctx);
  ctx->quit_requested = !x1_uwp_pump();
#endif
  return MPX_OK;
}

static MpxStatus x1_upload_tex(void *vctx, uint32_t id, uint16_t w, uint16_t h,
                               const uint8_t *px, size_t n) {
  MpxXboxOneContext *ctx = (MpxXboxOneContext *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  return mpx_fb_upload_texture(&ctx->fb_renderer, id, w, h, px, n);
}

static MpxStatus x1_destroy_tex(void *vctx, uint32_t id) {
  MpxXboxOneContext *ctx = (MpxXboxOneContext *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  return mpx_fb_destroy_texture(&ctx->fb_renderer, id);
}

static MpxStatus x1_input_poll(void *vctx, MpxInputState *out) {
  MpxXboxOneContext *ctx = (MpxXboxOneContext *)vctx;
  if (ctx == NULL || out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(out, 0, sizeof(*out));
#if defined(MPX_X1_WIN32)
  x1_win32_pump(ctx);
  uint32_t held = 0u;
  XINPUT_STATE xs;
  memset(&xs, 0, sizeof(xs));
  if (XInputGetState(0, &xs) == ERROR_SUCCESS) {
    held |= x1_xinput_buttons(&xs.Gamepad);
    out->stick_x = xs.Gamepad.sThumbLX;
    out->stick_y = xs.Gamepad.sThumbLY; /* positive = up (XInput) */
  }
  held |= x1_keyboard_buttons();
  out->buttons_held = held;
  out->buttons_pressed = held & ~ctx->input_prev_buttons;
  ctx->input_prev_buttons = held;
  return MPX_OK;
#elif defined(MPX_X1_UWP)
  x1_uwp_input(out);
  out->buttons_pressed = out->buttons_held & ~ctx->input_prev_buttons;
  ctx->input_prev_buttons = out->buttons_held;
  return MPX_OK;
#else
  return MPX_ERR_UNSUPPORTED;
#endif
}

MpxStatus mpx_xbox_one_hal_init(MpxXboxOneContext *ctx, MpxXboxOneModel model,
                                MpxPlatformHal *out_hal) {
  if (ctx == NULL || out_hal == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(ctx, 0, sizeof(*ctx));
  memset(out_hal, 0, sizeof(*out_hal));

  ctx->model = model;
  ctx->tier = MPX_TIER_2;
  if (model == MPX_XBOX_ONE_X) {
    ctx->hdr10_enabled = true;
    ctx->output_width = 3840u;
    ctx->output_height = 2160u;
    ctx->app_mem_budget_bytes = UINT64_C(9) * 1024u * 1024u * 1024u;
  } else if (model == MPX_XBOX_ONE_S) {
    ctx->hdr10_enabled = true;
    ctx->output_width = 1920u;
    ctx->output_height = 1080u;
    ctx->app_mem_budget_bytes = UINT64_C(5) * 1024u * 1024u * 1024u;
  } else {
    ctx->hdr10_enabled = false;
    ctx->output_width = 1920u;
    ctx->output_height = 1080u;
    ctx->app_mem_budget_bytes = UINT64_C(5) * 1024u * 1024u * 1024u;
  }

  mpx_fb_renderer_init(&ctx->fb_renderer, g_x1_tex_pool, sizeof(g_x1_tex_pool));
  ctx->fb_pixels = g_x1_fb;
  ctx->fb_width = MPX_XBOX_ONE_FB_W;
  ctx->fb_height = MPX_XBOX_ONE_FB_H;
  ctx->fb_stride_px = MPX_XBOX_ONE_FB_W;
  memset(g_x1_fb, 0, sizeof(g_x1_fb));

  MpxStatus st = mpx_sock_net_init(&ctx->net_ctx, 5000u, &out_hal->net);
  if (st != MPX_OK) {
    return st;
  }
  /* Winsock: mpx_sock_net_init runs WSAStartup and seeds WebSocket nonces
   * from BCryptGenRandom, so no extra network or entropy wiring is needed. */
  ctx->network_ready = true;
  st = mpx_pcm_ring_init(&ctx->audio_ctx, &out_hal->audio);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
  st = mpx_kv_storage_init_ram(&ctx->storage_ctx, &out_hal->storage);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
#if defined(MPX_X1_WINDOWS)
  /* Upgrades out_hal->storage to %LOCALAPPDATA%\Multiplex when available. */
  x1_platform_init(ctx, &out_hal->storage);
#endif
  st = mpx_player_init(&ctx->media_ctx, out_hal->net, &out_hal->audio,
                       g_xbox_one_media_buf.net_buf,
                       sizeof(g_xbox_one_media_buf.net_buf), &out_hal->media);
  if (st != MPX_OK) {
#if defined(MPX_X1_WINDOWS)
    x1_platform_shutdown(ctx);
#endif
    mpx_sock_net_shutdown(&ctx->net_ctx);
    return st;
  }
  ctx->media_hal = out_hal->media;
  ctx->audio_hal = out_hal->audio;

  out_hal->gfx.ctx = ctx;
  out_hal->gfx.begin_frame = x1_begin_frame;
  out_hal->gfx.submit_drawlist = x1_submit_drawlist;
  out_hal->gfx.end_frame = x1_end_frame;
  out_hal->gfx.upload_texture = x1_upload_tex;
  out_hal->gfx.destroy_texture = x1_destroy_tex;

  out_hal->input.ctx = ctx;
  out_hal->input.poll = x1_input_poll;

  ctx->initialized = true;
  return MPX_OK;
}

MpxStatus mpx_xbox_one_hal_shutdown(MpxXboxOneContext *ctx) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  if (ctx->initialized) {
    if (ctx->media_hal.close != NULL &&
        ctx->media_ctx.state != MPX_PLAYER_IDLE) {
      (void)ctx->media_hal.close(ctx->media_hal.ctx);
    }
    if (ctx->audio_hal.close != NULL && ctx->audio_ctx.open) {
      (void)ctx->audio_hal.close(ctx->audio_hal.ctx);
    }
#if defined(MPX_X1_WINDOWS)
    x1_platform_shutdown(ctx);
#endif
    mpx_sock_net_shutdown(&ctx->net_ctx);
    ctx->initialized = false;
  }
  return MPX_OK;
}
