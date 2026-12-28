#define _POSIX_C_SOURCE 200809L
/*
 * PlayStation 5 ps5-payload-dev/sdk HAL
 *  - Real libSceVideoOut double-buffered 1920x1080 tiled RGBA8 direct-memory
 *    scanout rendered by the pure-C11 zero-malloc MpxFbRenderer
 *  - Real DualSense input via libSceUserService + libScePad
 *  - Real 48 kHz stereo S16LE PCM audio via libSceAudioOut
 *  - Persistent /data/multiplex storage with RAM fallback
 * Clean-room MIT C11 implementation (zero malloc).
 */
#include "ps5_hal.h"
#include "../shared/mpx_console_audio.h"
#include "../shared/mpx_console_bands.h"
#include "ps5_tiles.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"

#include <string.h>

#if defined(__PROSPERO__) && !defined(MPX_HOST_CONTRACT_CHECK)
#define MPX_PS5_TARGET 1
#endif

#if defined(MPX_PS5_TARGET)
#include <errno.h>
#include <pthread.h>
#include <ps5/kernel.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>

/* ============================================================================
 * Verified Prospero C ABI declarations for libkernel_web, libSceVideoOut,
 * libSceUserService, libScePad, and libSceAudioOut (symbols verified via nm -D
 * against /opt/ps5-payload-sdk/target/lib/libSce*.so and libkernel_web.so).
 * ============================================================================ */

enum {
  PS5_KERNEL_WC_GARLIC = 0x3,
  PS5_KERNEL_PROT_CPU_RW = 0x03,
  PS5_KERNEL_PROT_GPU_ALL = 0x30,

  PS5_VIDEO_USER_MAIN = 0xFF,
  PS5_VIDEO_OUT_BUS_MAIN = 0,
  PS5_VIDEO_OUT_FLIP_VSYNC = 1,
  PS5_VIDEO_OUT_FLIP_60HZ = 0,
  PS5_VIDEO_OUT_TILED = 0,

  PS5_USER_SERVICE_USER_ID_SYSTEM = 0xFF,
  PS5_USER_SERVICE_USER_ID_INVALID = -1,
  PS5_KERNEL_PRIO_FIFO_NORMAL = 0x2BC,

  PS5_PAD_PORT_TYPE_STANDARD = 0,
  PS5_PAD_BUTTON_OPTIONS = 0x0008,
  PS5_PAD_BUTTON_UP = 0x0010,
  PS5_PAD_BUTTON_RIGHT = 0x0020,
  PS5_PAD_BUTTON_DOWN = 0x0040,
  PS5_PAD_BUTTON_LEFT = 0x0080,
  PS5_PAD_BUTTON_L2 = 0x0100,
  PS5_PAD_BUTTON_R2 = 0x0200,
  PS5_PAD_BUTTON_L1 = 0x0400,
  PS5_PAD_BUTTON_R1 = 0x0800,
  PS5_PAD_BUTTON_TRIANGLE = 0x1000,
  PS5_PAD_BUTTON_CIRCLE = 0x2000,
  PS5_PAD_BUTTON_CROSS = 0x4000,
  PS5_PAD_BUTTON_SQUARE = 0x8000,
  PS5_PAD_BUTTON_TOUCH_PAD = 0x100000,

  PS5_AUDIO_OUT_PORT_TYPE_MAIN = 0,
  PS5_AUDIO_OUT_PARAM_FORMAT_S16_STEREO = 1
};

typedef uint64_t Ps5KernelEqueue;

typedef struct Ps5KernelEvent {
  uintptr_t ident;
  short filter;
  uint16_t flags;
  uint32_t fflags;
  intptr_t data;
  void *udata;
  uint64_t ext[4];
} Ps5KernelEvent;

/* Filled in by sceVideoOutSetBufferAttribute2(). */
typedef struct Ps5VideoOutBufferAttribute {
  uint8_t opaque[80];
} Ps5VideoOutBufferAttribute;

typedef struct Ps5VideoOutBuffer {
  void *data;
  void *metadata; /* None without compression. */
  void *reserved[2];
} Ps5VideoOutBuffer;

typedef struct Ps5VideoOutFlipStatus {
  uint64_t num;
  uint64_t ptime;
  uint64_t stime;
  int64_t flip_arg;
  uint64_t reserved[2];
  int32_t num_gpu_flip_pending;
  int32_t num_flip_pending;
  int32_t current_buffer;
  uint32_t reserved1;
} Ps5VideoOutFlipStatus;

typedef struct Ps5UserServiceInitParams {
  uint32_t priority;
} Ps5UserServiceInitParams;

typedef struct Ps5PadData {
  uint32_t buttons;
  uint8_t left_stick_x;
  uint8_t left_stick_y;
  uint8_t right_stick_x;
  uint8_t right_stick_y;
  uint8_t analog_l2;
  uint8_t analog_r2;
  uint16_t padding;
  float quat[4];
  float vel[3];
  float accel[3];
  uint8_t touch_data[24];
  uint8_t connected;
  uint64_t timestamp;
  uint8_t ext[16];
  uint8_t count;
  uint8_t reserved[31];
} Ps5PadData;

/* libkernel_web */
size_t sceKernelGetDirectMemorySize(void);
int32_t sceKernelAllocateDirectMemory(off_t search_start, off_t search_end,
                                      size_t len, size_t alignment,
                                      int32_t mem_type, off_t *phys_addr_out);
int32_t sceKernelMapDirectMemory(void **addr, size_t len, int32_t prot,
                                 int32_t flags, off_t direct_memory_start,
                                 size_t alignment);
int32_t sceKernelMunmap(void *addr, size_t len);
int32_t sceKernelReleaseDirectMemory(off_t start, size_t len);
int32_t sceKernelCreateEqueue(Ps5KernelEqueue *eq, const char *name);
int32_t sceKernelDeleteEqueue(Ps5KernelEqueue eq);
int32_t sceKernelWaitEqueue(Ps5KernelEqueue eq, Ps5KernelEvent *ev, int32_t num,
                            int32_t *out, uint32_t *timeout);
int32_t sceKernelUsleep(uint32_t microseconds);
int32_t sceKernelCreateSema(void **sema, const char *name, uint32_t attr,
                            int32_t initial, int32_t most, const void *option);
int32_t sceKernelDeleteSema(void *sema);
int32_t sceKernelSignalSema(void *sema, int32_t count);
int32_t sceKernelWaitSema(void *sema, int32_t count, uint32_t *timeout);

/* libSceSystemService */
int32_t sceSystemServiceHideSplashScreen(void);
int32_t sceSystemServicePowerTick(void);

/* libSceVideoOut */
int32_t sceVideoOutOpen(int32_t user_id, int32_t bus_type, int32_t index,
                        const void *param);
int32_t sceVideoOutClose(int32_t handle);
/* The calls without the 2 are the PS4's, and take rows of pixels. */
void sceVideoOutSetBufferAttribute2(Ps5VideoOutBufferAttribute *attr,
                                    uint64_t pixel_format, uint32_t tiling_mode,
                                    uint32_t width, uint32_t height,
                                    uint64_t option, uint32_t dcc_control,
                                    uint64_t dcc_clear_color);
int32_t sceVideoOutRegisterBuffers2(int32_t handle, int32_t set_index,
                                    int32_t start_index,
                                    const Ps5VideoOutBuffer *buffers,
                                    int32_t buffer_num,
                                    const Ps5VideoOutBufferAttribute *attr,
                                    int32_t category, void *option);
int32_t sceVideoOutUnregisterBuffers(int32_t handle, int32_t attr_index);
int32_t sceVideoOutSetFlipRate(int32_t handle, int32_t flip_rate);
int32_t sceVideoOutAddFlipEvent(Ps5KernelEqueue eq, int32_t handle,
                                void *udata);
int32_t sceVideoOutSubmitFlip(int32_t handle, int32_t buffer_index,
                              uint32_t flip_mode, int64_t flip_arg);
int32_t sceVideoOutGetFlipStatus(int32_t handle,
                                 Ps5VideoOutFlipStatus *status);

/* libSceUserService */
int32_t sceUserServiceInitialize(const Ps5UserServiceInitParams *params);
int32_t sceUserServiceGetInitialUser(int32_t *user_id);
int32_t sceUserServiceTerminate(void);

/* libScePad */
int32_t scePadInit(void);
int32_t scePadOpen(int32_t user_id, int32_t type, int32_t index,
                   const void *param);
int32_t scePadClose(int32_t handle);
int32_t scePadReadState(int32_t handle, Ps5PadData *data);

/* libSceAudioOut */
int32_t sceAudioOutInit(void);
int32_t sceAudioOutOpen(int32_t user_id, int32_t type, int32_t index,
                        uint32_t len, uint32_t freq, uint32_t param);
int32_t sceAudioOutOutput(int32_t handle, const void *ptr);
int32_t sceAudioOutClose(int32_t handle);

/* libSceRandom: at most 64 bytes a call */
int32_t sceRandomGetRandomNumber(void *out, size_t len);
#endif

#define MPX_PS5_PIXEL_FORMAT_RGBA8_SRGB UINT64_C(0x8000000022000000)

enum {
  MPX_PS5_TEX_POOL_BYTES = MPX_ART_POOL_FHD,
  MPX_PS5_AUDIO_GRAIN_FRAMES = 256u,
  MPX_PS5_AUDIO_QUEUED_MS = 8, /* a grain, and half of the one that plays */
  MPX_PS5_DMEM_ALIGN = 0x200000u
};

static MpxPlayerBuffer g_ps5_media_buf;
static uint8_t g_ps5_tex_pool[MPX_PS5_TEX_POOL_BYTES];

/* Drawing reads what is under it, which is slow in the memory on screen. The
 * frame is kept here, and copied out when it changed. */
static uint32_t g_ps5_pixels[MPX_TIER2_LOGICAL_W * MPX_TIER2_LOGICAL_H];
static MpxBands g_ps5_bands;

#if defined(MPX_PS5_TARGET)
/* Sound has its own thread, so a slow frame or download is not heard. */
static int16_t g_ps5_audio_chunk[MPX_PS5_AUDIO_GRAIN_FRAMES * 2u];
static pthread_t g_ps5_audio_thread;
static pthread_mutex_t g_ps5_audio_lock;
static MpxAtomicUInt g_ps5_audio_running;
static MpxAudioHal g_ps5_ring; /* the ring's own calls, behind the lock */
static int g_ps5_copies_due; /* buffers that do not have the frame yet */

enum { MPX_PS5_DRAW_HELPERS = 4 };
static pthread_t g_ps5_draw_threads[MPX_PS5_DRAW_HELPERS];
static int g_ps5_draw_helpers;
static MpxAtomicUInt g_ps5_drawing;
static void *g_ps5_draw_go, *g_ps5_draw_done;

static void *ps5_draw_main(void *arg) {
  (void)arg;
  while (sceKernelWaitSema(g_ps5_draw_go, 1, NULL) == 0 &&
         atomic_load_explicit(&g_ps5_drawing, memory_order_acquire)) {
    /* The main thread draws the same list and reports what is wrong. */
    (void)mpx_bands_draw(&g_ps5_bands);
    (void)sceKernelSignalSema(g_ps5_draw_done, 1);
  }
  return NULL;
}

/* With no helpers the main thread draws every band itself. */
static void ps5_draw_start(void) {
  if (sceKernelCreateSema(&g_ps5_draw_go, "mpx_draw_go", 0u, 0,
                          MPX_PS5_DRAW_HELPERS, NULL) != 0) {
    return;
  }
  if (sceKernelCreateSema(&g_ps5_draw_done, "mpx_draw_done", 0u, 0,
                          MPX_PS5_DRAW_HELPERS, NULL) != 0) {
    (void)sceKernelDeleteSema(g_ps5_draw_go);
    return;
  }
  atomic_store_explicit(&g_ps5_drawing, 1u, memory_order_release);
  while (g_ps5_draw_helpers < MPX_PS5_DRAW_HELPERS &&
         pthread_create(&g_ps5_draw_threads[g_ps5_draw_helpers], NULL,
                        ps5_draw_main, NULL) == 0) {
    g_ps5_draw_helpers++;
  }
}

static void ps5_draw_stop(void) {
  if (!atomic_exchange(&g_ps5_drawing, 0u)) {
    return;
  }
  if (g_ps5_draw_helpers > 0) {
    (void)sceKernelSignalSema(g_ps5_draw_go, g_ps5_draw_helpers);
  }
  while (g_ps5_draw_helpers > 0) {
    (void)pthread_join(g_ps5_draw_threads[--g_ps5_draw_helpers], NULL);
  }
  (void)sceKernelDeleteSema(g_ps5_draw_go);
  (void)sceKernelDeleteSema(g_ps5_draw_done);
}
#endif

static MpxStatus ps5_draw(MpxFbRenderer *renderer, const MpxFbTarget *target,
                          const MpxDrawList *list) {
  MpxStatus st = mpx_bands_begin(&g_ps5_bands, renderer, target, list);
  if (st != MPX_OK || !g_ps5_bands.any_stale) {
    return st;
  }
#if defined(MPX_PS5_TARGET)
  g_ps5_copies_due = MPX_PS5_FB_COUNT;
  if (g_ps5_draw_helpers > 0) {
    (void)sceKernelSignalSema(g_ps5_draw_go, g_ps5_draw_helpers);
  }
  st = mpx_bands_draw(&g_ps5_bands);
  if (g_ps5_draw_helpers > 0) {
    (void)sceKernelWaitSema(g_ps5_draw_done, g_ps5_draw_helpers, NULL);
  }
  return st;
#else
  return mpx_bands_draw(&g_ps5_bands);
#endif
}

#if defined(MPX_PS5_TARGET)
/* The system generator. A payload cannot rely on /dev/urandom. */
static MpxStatus ps5_random_bytes(uint8_t *out, size_t len) {
  enum { MAX_CALL = 64 };
  if (out == NULL && len != 0u) {
    return MPX_ERR_INVALID_ARG;
  }
  while (len > 0u) {
    size_t n = len < MAX_CALL ? len : MAX_CALL;
    if (sceRandomGetRandomNumber(out, n) != 0) {
      return MPX_ERR_IO;
    }
    out += n;
    len -= n;
  }
  return MPX_OK;
}

/* Where Mbed TLS gets its entropy (MBEDTLS_ENTROPY_HARDWARE_ALT). */
int mbedtls_hardware_poll(void *ctx, unsigned char *out, size_t len,
                          size_t *out_len);
int mbedtls_hardware_poll(void *ctx, unsigned char *out, size_t len,
                          size_t *out_len) {
  (void)ctx;
  *out_len = 0u;
  if (ps5_random_bytes(out, len) != MPX_OK) {
    return -1;
  }
  *out_len = len;
  return 0;
}

#define MPX_PS5_STORAGE_DIR "/data/multiplex"

static bool ps5_ensure_dir(const char *path) {
  struct stat info;
  return mkdir(path, 0700) == 0 ||
         (errno == EEXIST && stat(path, &info) == 0 && S_ISDIR(info.st_mode));
}

static void ps5_video_shutdown(MpxPs5Context *ctx) {
  if (ctx->buffers_registered && ctx->video_handle >= 0) {
    (void)sceVideoOutUnregisterBuffers(ctx->video_handle, 0);
    ctx->buffers_registered = false;
  }
  if (ctx->flip_queue_ready) {
    (void)sceKernelDeleteEqueue((Ps5KernelEqueue)ctx->flip_queue);
    ctx->flip_queue = 0u;
    ctx->flip_queue_ready = false;
  }
  if (ctx->video_handle >= 0) {
    (void)sceVideoOutClose(ctx->video_handle);
    ctx->video_handle = -1;
  }
  if (ctx->dmem_addr != NULL && ctx->dmem_size > 0u) {
    (void)sceKernelMunmap(ctx->dmem_addr, ctx->dmem_size);
    ctx->dmem_addr = NULL;
  }
  if (ctx->dmem_size > 0u) {
    (void)sceKernelReleaseDirectMemory((off_t)ctx->dmem_offset, ctx->dmem_size);
    ctx->dmem_offset = 0;
    ctx->dmem_size = 0u;
  }
  ctx->video_buffers[0] = NULL;
  ctx->video_buffers[1] = NULL;
  ctx->fb_pixels = NULL;
}

static MpxStatus ps5_video_init(MpxPs5Context *ctx) {
  const size_t tiled = mpx_ps5_tiled_bytes(ctx->fb_width, ctx->fb_height);
  const size_t fb_bytes = (tiled + MPX_PS5_DMEM_ALIGN - 1u) /
                          MPX_PS5_DMEM_ALIGN * MPX_PS5_DMEM_ALIGN;
  const size_t alloc_size = fb_bytes * (size_t)MPX_PS5_FB_COUNT;

  /* A title's picture stays under its splash screen until it says so. */
  (void)sceSystemServiceHideSplashScreen();
  ctx->video_handle =
      sceVideoOutOpen(PS5_VIDEO_USER_MAIN, PS5_VIDEO_OUT_BUS_MAIN, 0, NULL);
  if (ctx->video_handle < 0) {
    return MPX_ERR_IO;
  }

  Ps5KernelEqueue eq = 0u;
  if (sceKernelCreateEqueue(&eq, "mpx_ps5_flip") >= 0) {
    ctx->flip_queue = (uint64_t)eq;
    ctx->flip_queue_ready = true;
    (void)sceVideoOutAddFlipEvent(eq, ctx->video_handle, NULL);
  }

  off_t dmem_off = 0;
  size_t max_dmem = sceKernelGetDirectMemorySize();
  if (sceKernelAllocateDirectMemory(0, (off_t)max_dmem, alloc_size,
                                    MPX_PS5_DMEM_ALIGN, PS5_KERNEL_WC_GARLIC,
                                    &dmem_off) < 0) {
    ps5_video_shutdown(ctx);
    return MPX_ERR_IO;
  }
  ctx->dmem_offset = (int64_t)dmem_off;
  ctx->dmem_size = alloc_size;

  void *mapped = NULL;
  if (sceKernelMapDirectMemory(
          &mapped, alloc_size,
          PS5_KERNEL_PROT_CPU_RW | PS5_KERNEL_PROT_GPU_ALL, 0, dmem_off,
          MPX_PS5_DMEM_ALIGN) < 0 ||
      mapped == NULL) {
    ps5_video_shutdown(ctx);
    return MPX_ERR_IO;
  }
  ctx->dmem_addr = mapped;

  uint8_t *base = (uint8_t *)mapped;
  ctx->video_buffers[0] = (uint32_t *)(void *)base;
  ctx->video_buffers[1] = (uint32_t *)(void *)(base + fb_bytes);

  Ps5VideoOutBufferAttribute attr;
  memset(&attr, 0, sizeof(attr));
  sceVideoOutSetBufferAttribute2(&attr, MPX_PS5_PIXEL_FORMAT_RGBA8_SRGB,
                                 PS5_VIDEO_OUT_TILED, ctx->fb_width,
                                 ctx->fb_height, 0u, 0u, 0u);

  const Ps5VideoOutBuffer buffers[MPX_PS5_FB_COUNT] = {
      {.data = ctx->video_buffers[0]}, {.data = ctx->video_buffers[1]}};
  if (sceVideoOutRegisterBuffers2(ctx->video_handle, 0, 0, buffers,
                                  MPX_PS5_FB_COUNT, &attr, 0, NULL) < 0) {
    ps5_video_shutdown(ctx);
    return MPX_ERR_IO;
  }
  ctx->buffers_registered = true;
  (void)sceVideoOutSetFlipRate(ctx->video_handle, PS5_VIDEO_OUT_FLIP_60HZ);

  ctx->active_fb = 0;
  ctx->flip_arg = 0;
  ctx->fb_pixels = g_ps5_pixels;
  ctx->fb_stride_px = ctx->fb_width;
  return MPX_OK;
}

static void ps5_user_pad_audio_init(MpxPs5Context *ctx) {
  Ps5UserServiceInitParams user_params = {PS5_KERNEL_PRIO_FIFO_NORMAL};
  if (sceUserServiceInitialize(&user_params) >= 0) {
    ctx->user_service_ready = true;
  }

  ctx->user_id = PS5_USER_SERVICE_USER_ID_INVALID;
  if (sceUserServiceGetInitialUser(&ctx->user_id) < 0) {
    ctx->user_id = PS5_USER_SERVICE_USER_ID_SYSTEM;
  }

  ctx->pad_handle = -1;
  if (scePadInit() >= 0 && ctx->user_id != PS5_USER_SERVICE_USER_ID_INVALID) {
    ctx->pad_handle =
        scePadOpen(ctx->user_id, PS5_PAD_PORT_TYPE_STANDARD, 0, NULL);
  }

  ctx->audio_handle = -1;
  if (sceAudioOutInit() >= 0) {
    int32_t handle = sceAudioOutOpen(
        ctx->user_id, PS5_AUDIO_OUT_PORT_TYPE_MAIN, 0,
        MPX_PS5_AUDIO_GRAIN_FRAMES, 48000u,
        PS5_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
    if (handle >= 0) {
      ctx->audio_handle = handle;
    }
  }
}

static void ps5_audio_stop(MpxPs5Context *ctx);

static void ps5_user_pad_audio_shutdown(MpxPs5Context *ctx) {
  ps5_audio_stop(ctx);
  if (ctx->audio_handle >= 0) {
    (void)sceAudioOutClose(ctx->audio_handle);
    ctx->audio_handle = -1;
  }
  if (ctx->pad_handle >= 0) {
    (void)scePadClose(ctx->pad_handle);
    ctx->pad_handle = -1;
  }
  if (ctx->user_service_ready) {
    (void)sceUserServiceTerminate();
    ctx->user_service_ready = false;
  }
}

static void *ps5_audio_main(void *arg) {
  MpxPs5Context *ctx = arg;
  while (atomic_load_explicit(&g_ps5_audio_running, memory_order_acquire)) {
    (void)pthread_mutex_lock(&g_ps5_audio_lock);
    mpx_audio_next_grain(&ctx->audio_ctx, g_ps5_audio_chunk,
                         MPX_PS5_AUDIO_GRAIN_FRAMES);
    (void)pthread_mutex_unlock(&g_ps5_audio_lock);
    /* Returns once the grain before this one has been played. */
    if (sceAudioOutOutput(ctx->audio_handle, g_ps5_audio_chunk) < 0) {
      (void)sceKernelUsleep(5000u);
    }
  }
  return NULL;
}

static MpxStatus ps5_open_pcm(void *ring, uint32_t rate, uint8_t channels) {
  (void)pthread_mutex_lock(&g_ps5_audio_lock);
  MpxStatus st = g_ps5_ring.open_pcm(ring, rate, channels);
  (void)pthread_mutex_unlock(&g_ps5_audio_lock);
  return st;
}

static MpxStatus ps5_close_pcm(void *ring) {
  (void)pthread_mutex_lock(&g_ps5_audio_lock);
  MpxStatus st = g_ps5_ring.close(ring);
  (void)pthread_mutex_unlock(&g_ps5_audio_lock);
  return st;
}

/* Without it there is no sound, and the picture keeps its own time. */
static void ps5_audio_start(MpxPs5Context *ctx, MpxAudioHal *hal) {
  if (ctx->audio_handle < 0 ||
      pthread_mutex_init(&g_ps5_audio_lock, NULL) != 0) {
    return;
  }
  atomic_store_explicit(&g_ps5_audio_running, 1u, memory_order_release);
  if (pthread_create(&g_ps5_audio_thread, NULL, ps5_audio_main, ctx) != 0) {
    (void)pthread_mutex_destroy(&g_ps5_audio_lock);
    return;
  }
  g_ps5_ring = *hal;
  hal->open_pcm = ps5_open_pcm;
  hal->close = ps5_close_pcm;
  ctx->audio_out_ready = true;
}

static void ps5_audio_stop(MpxPs5Context *ctx) {
  if (ctx->audio_out_ready) {
    atomic_store_explicit(&g_ps5_audio_running, 0u, memory_order_release);
    (void)pthread_join(g_ps5_audio_thread, NULL);
    (void)pthread_mutex_destroy(&g_ps5_audio_lock);
    ctx->audio_out_ready = false;
  }
}

static uint32_t ps5_map_buttons(const Ps5PadData *data) {
  uint32_t mapped = 0u;
  uint32_t b = data->buttons;

  if ((b & PS5_PAD_BUTTON_UP) != 0u || data->left_stick_y < 64u) {
    mapped |= MPX_BTN_UP;
  }
  if ((b & PS5_PAD_BUTTON_DOWN) != 0u || data->left_stick_y > 192u) {
    mapped |= MPX_BTN_DOWN;
  }
  if ((b & PS5_PAD_BUTTON_LEFT) != 0u || data->left_stick_x < 64u) {
    mapped |= MPX_BTN_LEFT;
  }
  if ((b & PS5_PAD_BUTTON_RIGHT) != 0u || data->left_stick_x > 192u) {
    mapped |= MPX_BTN_RIGHT;
  }
  if ((b & PS5_PAD_BUTTON_CROSS) != 0u) {
    mapped |= MPX_BTN_ACCEPT;
  }
  if ((b & PS5_PAD_BUTTON_CIRCLE) != 0u) {
    mapped |= MPX_BTN_BACK;
  }
  if ((b & (PS5_PAD_BUTTON_OPTIONS | PS5_PAD_BUTTON_TRIANGLE)) != 0u) {
    mapped |= MPX_BTN_PLAY_PAUSE;
  }
  if ((b & (PS5_PAD_BUTTON_SQUARE | PS5_PAD_BUTTON_TOUCH_PAD)) != 0u) {
    mapped |= MPX_BTN_MENU;
  }
  if ((b & PS5_PAD_BUTTON_L1) != 0u) {
    mapped |= MPX_BTN_L1;
  }
  if ((b & PS5_PAD_BUTTON_R1) != 0u) {
    mapped |= MPX_BTN_R1;
  }
  if ((b & PS5_PAD_BUTTON_L2) != 0u) {
    mapped |= MPX_BTN_L2;
  }
  if ((b & PS5_PAD_BUTTON_R2) != 0u) {
    mapped |= MPX_BTN_R2;
  }
  return mapped;
}
#endif

/* Writable /data directory storage for payloads. Falls back to RAM (tokens lost
 * on exit) when unavailable. */
static MpxStatus ps5_storage_init(MpxPs5Context *ctx, MpxStorageHal *out) {
#if defined(MPX_PS5_TARGET)
  if (ps5_ensure_dir(MPX_PS5_STORAGE_DIR) &&
      mpx_kv_storage_init_posix(&ctx->storage_ctx, MPX_PS5_STORAGE_DIR, out) ==
          MPX_OK) {
    return MPX_OK;
  }
#endif
  return mpx_kv_storage_init_ram(&ctx->storage_ctx, out);
}

static void ps5_push_quad(MpxPs5Context *ctx, MpxRect r, MpxColor rgba,
                          uint32_t tex_id) {
  if (ctx->submitted_quads >= MPX_PS5_MAX_QUADS) {
    return;
  }
  ctx->quads[ctx->submitted_quads++] = (MpxPs5Quad){r, rgba, tex_id};
}

static MpxStatus ps5_begin_frame(void *vctx, MpxRect *out_vp) {
  MpxPs5Context *ctx = (MpxPs5Context *)vctx;
  if (ctx == NULL || out_vp == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->submitted_quads = 0u;
  ctx->submitted_video_planes = 0u;
  ctx->fb_pixels = g_ps5_pixels;
  ctx->fb_stride_px = ctx->fb_width;
  out_vp->x = 0;
  out_vp->y = 0;
  out_vp->w = (int16_t)ctx->fb_width;
  out_vp->h = (int16_t)ctx->fb_height;
  return MPX_OK;
}

static MpxStatus ps5_submit_drawlist(void *vctx, const MpxDrawList *list) {
  MpxPs5Context *ctx = (MpxPs5Context *)vctx;
  if (ctx == NULL || list == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxStatus vst = mpx_drawlist_validate_safe_area(list);
  if (vst != MPX_OK) {
    return vst;
  }
  for (size_t i = 0u; i < list->cmd_count; ++i) {
    const MpxDrawCmd *c = &list->cmds[i];
    switch ((MpxDrawCmdType)c->type) {
    case MPX_DRAW_FILL_RECT:
    case MPX_DRAW_ROUND_RECT_9SLICE:
    case MPX_DRAW_GRADIENT_QUAD:
    case MPX_DRAW_SHADOW_RECT:
    case MPX_DRAW_GLYPH_RUN:
      ps5_push_quad(ctx, c->rect, c->color, 0u);
      break;
    case MPX_DRAW_TEXTURE_QUAD:
      ps5_push_quad(ctx, c->rect, c->color, c->data.texture_quad.texture_id);
      break;
    case MPX_DRAW_VIDEO_PLANE:
      if (ctx->videodec2_hook.present_hdr10_plane != NULL) {
        (void)ctx->videodec2_hook.present_hdr10_plane(ctx->videodec2_hook.ctx,
                                                      c->rect);
      }
      ps5_push_quad(ctx, c->rect, c->color, 0u);
      ctx->submitted_video_planes += 1u;
      break;
    case MPX_DRAW_CLIP_PUSH:
    case MPX_DRAW_CLIP_POP:
      break;
    }
  }
  if (ctx->fb_pixels != NULL) {
    MpxFbTarget target = {ctx->fb_pixels,
                          ctx->fb_width,
                          ctx->fb_height,
                          ctx->fb_stride_px != 0u ? ctx->fb_stride_px
                                                  : ctx->fb_width,
                          MPX_FB_PIX_ABGR8888,
                          false};
    mpx_fb_renderer_set_video_position_ms(
        &ctx->fb_renderer,
        mpx_player_heard_ms(&ctx->media_ctx,
                            ctx->audio_out_ready
                                ? mpx_audio_lead_ms(&ctx->audio_ctx,
                                                    MPX_PS5_AUDIO_QUEUED_MS)
                                : 0u));
    return ps5_draw(&ctx->fb_renderer, &target, list);
  }
  return MPX_OK;
}

static MpxStatus ps5_end_frame(void *vctx) {
  MpxPs5Context *ctx = (MpxPs5Context *)vctx;
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
#if defined(MPX_PS5_TARGET)
  if (ctx->flip_arg % 64 == 0 && mpx_player_shows_film(&ctx->media_ctx)) {
    /* As a press would, once a second. The system darkens the picture without
     * one. */
    (void)sceSystemServicePowerTick();
  }
  if (ctx->video_handle >= 0 && ctx->buffers_registered) {
    if (g_ps5_copies_due > 0) {
      mpx_ps5_tile_picture(ctx->video_buffers[ctx->active_fb], g_ps5_pixels,
                           ctx->fb_width, ctx->fb_height);
      g_ps5_copies_due--;
    }
    ctx->flip_arg += 1;
    int64_t expected_arg = ctx->flip_arg;
    if (sceVideoOutSubmitFlip(ctx->video_handle, ctx->active_fb,
                              PS5_VIDEO_OUT_FLIP_VSYNC, expected_arg) < 0) {
      return MPX_ERR_IO;
    }
    for (int tries = 0; tries < 60; ++tries) {
      Ps5VideoOutFlipStatus status;
      memset(&status, 0, sizeof(status));
      if (sceVideoOutGetFlipStatus(ctx->video_handle, &status) < 0) {
        break;
      }
      if (status.flip_arg >= expected_arg) {
        break;
      }
      if (ctx->flip_queue_ready) {
        Ps5KernelEvent ev;
        int32_t count = 0;
        uint32_t timeout = 50000u;
        if (sceKernelWaitEqueue((Ps5KernelEqueue)ctx->flip_queue, &ev, 1, &count,
                                &timeout) < 0) {
          break;
        }
      } else {
        (void)sceKernelUsleep(1000u);
      }
    }
    ctx->active_fb = (ctx->active_fb + 1) % MPX_PS5_FB_COUNT;
  }
#endif
  return MPX_OK;
}

static MpxStatus ps5_upload_tex(void *vctx, uint32_t id, uint16_t w, uint16_t h,
                                const uint8_t *px, size_t n) {
  MpxPs5Context *ctx = (MpxPs5Context *)vctx;
  return ctx != NULL ? mpx_fb_upload_texture(&ctx->fb_renderer, id, w, h, px, n)
                     : MPX_ERR_INVALID_ARG;
}

static MpxStatus ps5_destroy_tex(void *vctx, uint32_t id) {
  MpxPs5Context *ctx = (MpxPs5Context *)vctx;
  return ctx != NULL ? mpx_fb_destroy_texture(&ctx->fb_renderer, id)
                     : MPX_ERR_INVALID_ARG;
}

static MpxStatus ps5_input_poll(void *vctx, MpxInputState *out) {
  MpxPs5Context *ctx = (MpxPs5Context *)vctx;
  if (ctx == NULL || out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(out, 0, sizeof(*out));
#if defined(MPX_PS5_TARGET)
  if (ctx->pad_handle < 0 && ctx->user_id != PS5_USER_SERVICE_USER_ID_INVALID) {
    ctx->pad_handle =
        scePadOpen(ctx->user_id, PS5_PAD_PORT_TYPE_STANDARD, 0, NULL);
  }
  if (ctx->pad_handle < 0) {
    ctx->prev_buttons = 0u;
    return MPX_OK;
  }
  Ps5PadData data;
  memset(&data, 0, sizeof(data));
  if (scePadReadState(ctx->pad_handle, &data) < 0 || !data.connected) {
    ctx->prev_buttons = 0u;
    return MPX_OK;
  }
  uint32_t held = ps5_map_buttons(&data);
  out->buttons_held = held;
  out->buttons_pressed = held & ~ctx->prev_buttons;
  out->stick_x = (int16_t)(((int)data.left_stick_x - 128) * 256);
  out->stick_y = (int16_t)(((int)data.left_stick_y - 128) * 256);
  ctx->prev_buttons = held;
  return MPX_OK;
#else
  return MPX_ERR_UNSUPPORTED;
#endif
}

MpxStatus mpx_ps5_hal_init(MpxPs5Context *ctx, bool hdr10_output,
                           MpxPlatformHal *out_hal) {
  if (ctx == NULL || out_hal == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(ctx, 0, sizeof(*ctx));
  memset(out_hal, 0, sizeof(*out_hal));
  memset(&g_ps5_bands, 0, sizeof(g_ps5_bands));
  ctx->hdr10_output = hdr10_output;
  ctx->fb_width = MPX_TIER2_LOGICAL_W;
  ctx->fb_height = MPX_TIER2_LOGICAL_H;
  ctx->video_handle = -1;
  ctx->user_id = -1;
  ctx->pad_handle = -1;
  ctx->audio_handle = -1;

  mpx_fb_renderer_init(&ctx->fb_renderer, g_ps5_tex_pool,
                       sizeof(g_ps5_tex_pool));

#if defined(MPX_PS5_TARGET)
  ps5_user_pad_audio_init(ctx);
  MpxStatus vst = ps5_video_init(ctx);
  if (vst != MPX_OK) {
    ps5_user_pad_audio_shutdown(ctx);
    return vst;
  }
#else
  ctx->fb_pixels = g_ps5_pixels;
  ctx->fb_stride_px = ctx->fb_width;
#endif

  /* Payloads run inside a process whose FreeBSD socket stack is already up,
   * so no libSceNet bring-up is required. */
  ctx->network_ready = true;
  MpxStatus st = mpx_sock_net_init(&ctx->net_ctx, 5000u, &out_hal->net);
  if (st != MPX_OK) {
#if defined(MPX_PS5_TARGET)
    ps5_video_shutdown(ctx);
    ps5_user_pad_audio_shutdown(ctx);
#endif
    return st;
  }
#if defined(MPX_PS5_TARGET)
  ctx->net_ctx.random_bytes = ps5_random_bytes;
#endif
  st = mpx_pcm_ring_init(&ctx->audio_ctx, &out_hal->audio);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
#if defined(MPX_PS5_TARGET)
    ps5_video_shutdown(ctx);
    ps5_user_pad_audio_shutdown(ctx);
#endif
    return st;
  }
#if defined(MPX_PS5_TARGET)
  ps5_audio_start(ctx, &out_hal->audio);
#endif
  st = ps5_storage_init(ctx, &out_hal->storage);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
#if defined(MPX_PS5_TARGET)
    ps5_video_shutdown(ctx);
    ps5_user_pad_audio_shutdown(ctx);
#endif
    return st;
  }
  st = mpx_player_init(&ctx->media_ctx, out_hal->net, &out_hal->audio,
                       g_ps5_media_buf.net_buf, sizeof(g_ps5_media_buf.net_buf),
                       &out_hal->media);
  if (st != MPX_OK) {
    mpx_sock_net_shutdown(&ctx->net_ctx);
#if defined(MPX_PS5_TARGET)
    ps5_video_shutdown(ctx);
    ps5_user_pad_audio_shutdown(ctx);
#endif
    return st;
  }
  ctx->media_ctx.stretches_sound = true; /* ps5_audio_main does. */
  ctx->media_hal = out_hal->media;
  ctx->audio_hal = out_hal->audio;

  out_hal->gfx.ctx = ctx;
  out_hal->gfx.begin_frame = ps5_begin_frame;
  out_hal->gfx.submit_drawlist = ps5_submit_drawlist;
  out_hal->gfx.end_frame = ps5_end_frame;
  out_hal->gfx.upload_texture = ps5_upload_tex;
  out_hal->gfx.destroy_texture = ps5_destroy_tex;

  out_hal->input.ctx = ctx;
  out_hal->input.poll = ps5_input_poll;

#if defined(MPX_PS5_TARGET)
  ps5_draw_start();
#endif
  ctx->initialized = true;
  return MPX_OK;
}

MpxStatus mpx_ps5_hal_attach_videodec2(MpxPs5Context *ctx,
                                       MpxPs5Videodec2Hook hook) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ctx->videodec2_hook = hook;
  return MPX_OK;
}

MpxStatus mpx_ps5_hal_shutdown(MpxPs5Context *ctx) {
  if (ctx == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  if (ctx->initialized) {
#if defined(MPX_PS5_TARGET)
    ps5_draw_stop();
#endif
    if (ctx->media_hal.close != NULL &&
        ctx->media_ctx.state != MPX_PLAYER_IDLE) {
      (void)ctx->media_hal.close(ctx->media_hal.ctx);
    }
    if (ctx->audio_hal.close != NULL && ctx->audio_ctx.open) {
      (void)ctx->audio_hal.close(ctx->audio_hal.ctx);
    }
    mpx_sock_net_shutdown(&ctx->net_ctx);
#if defined(MPX_PS5_TARGET)
    ps5_video_shutdown(ctx);
    ps5_user_pad_audio_shutdown(ctx);
#endif
    ctx->initialized = false;
  }
  return MPX_OK;
}
