#ifndef MPX_HAL_H
#define MPX_HAL_H

#include "mpx_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * 6-Interface Console Hardware Abstraction Layer (Zero Heap Allocations)
 * ============================================================================ */

/* 1. Graphics HAL */
typedef struct MpxGfxHal {
  void *ctx;
  MpxStatus (*begin_frame)(void *ctx, MpxRect *out_viewport);
  MpxStatus (*submit_drawlist)(void *ctx, const MpxDrawList *list);
  MpxStatus (*end_frame)(void *ctx);
  MpxStatus (*upload_texture)(void *ctx, uint32_t texture_id, uint16_t width,
                              uint16_t height, const uint8_t *rgba_pixels,
                              size_t byte_len);
  MpxStatus (*destroy_texture)(void *ctx, uint32_t texture_id);
} MpxGfxHal;

/* 2. Media Decode / Demux HAL */
typedef struct MpxMediaHal {
  void *ctx;
  MpxStatus (*open_stream)(void *ctx, MpxMediaKind kind, const char *url,
                           uint64_t start_offset_ms);
  MpxStatus (*play)(void *ctx);
  MpxStatus (*pause)(void *ctx);
  MpxStatus (*seek_ms)(void *ctx, uint64_t target_ms);
  MpxStatus (*set_rate_milli)(void *ctx, int32_t rate_milli);
  MpxStatus (*get_position_ms)(void *ctx, uint64_t *out_position_ms);
  MpxStatus (*close)(void *ctx);
} MpxMediaHal;

/* 3. Audio Output HAL */
typedef struct MpxAudioHal {
  void *ctx;
  MpxStatus (*open_pcm)(void *ctx, uint32_t sample_rate_hz, uint8_t channels);
  MpxStatus (*submit_pcm16)(void *ctx, const int16_t *samples,
                            size_t frame_count);
  MpxStatus (*set_volume_milli)(void *ctx, int32_t volume_milli);
  MpxStatus (*close)(void *ctx);
  /* May be NULL. For when nothing more comes: true while some of it is still to
   * be heard, which close would cut off. */
  bool (*drain)(void *ctx);
} MpxAudioHal;

/* 4. Network (HTTP/TLS + WebSocket) HAL */
typedef struct MpxHttpResponse {
  uint16_t status_code;
  size_t body_len;
  uint32_t date_unix_s; /* The server's clock, or 0. */
} MpxHttpResponse;

/* Borrowed, de-chunked data. A non-OK result aborts the transfer. */
typedef MpxStatus (*MpxHttpBodySink)(void *ctx, const uint8_t *data,
                                     size_t len);

/* A GET may be sent twice, if the server closes the connection it went over
 * without answering. One that must not be has "Connection: close" among its
 * headers, and a connection of its own. */
typedef struct MpxNetHal {
  void *ctx;
  MpxStatus (*http_request)(void *ctx, const char *method, const char *url,
                            const char *headers, const uint8_t *req_body,
                            size_t req_len, uint8_t *resp_buf, size_t resp_cap,
                            MpxHttpResponse *out_resp);
  MpxStatus (*ws_connect)(void *ctx, const char *url, uint32_t *out_handle);
  MpxStatus (*ws_send)(void *ctx, uint32_t handle, const uint8_t *payload,
                       size_t len);
  MpxStatus (*ws_poll)(void *ctx, uint32_t handle, uint8_t *out_buf,
                       size_t out_cap, size_t *out_len);
  MpxStatus (*ws_close)(void *ctx, uint32_t handle);
  /* Optional. Only successful responses are delivered to the sink. */
  MpxStatus (*http_stream)(void *ctx, const char *method, const char *url,
                           const char *headers, const uint8_t *req_body,
                           size_t req_len, MpxHttpBodySink sink, void *sink_ctx,
                           MpxHttpResponse *out_resp);
  /* Optional. Bounds each later request; 0 restores the default. */
  void (*set_timeout)(void *ctx, uint32_t timeout_ms);
} MpxNetHal;

/* 5. Controller / Remote Input HAL */
enum {
  MPX_BTN_UP = 1u << 0,
  MPX_BTN_DOWN = 1u << 1,
  MPX_BTN_LEFT = 1u << 2,
  MPX_BTN_RIGHT = 1u << 3,
  MPX_BTN_ACCEPT = 1u << 4,
  MPX_BTN_BACK = 1u << 5,
  MPX_BTN_PLAY_PAUSE = 1u << 6,
  MPX_BTN_MENU = 1u << 7,
  MPX_BTN_L1 = 1u << 8,
  MPX_BTN_R1 = 1u << 9,
  /* Analog triggers, pressed past halfway. Pads with only one pair of
   * shoulders report them as L1 and R1, and holding one scrubs. */
  MPX_BTN_L2 = 1u << 10,
  MPX_BTN_R2 = 1u << 11
};

typedef struct MpxInputState {
  uint32_t buttons_held;
  uint32_t buttons_pressed;
  int16_t stick_x;
  int16_t stick_y;
  /* The first finger on a touch screen, in the pixels of the tier's layout. */
  bool touching;
  int16_t touch_x;
  int16_t touch_y;
  /* Where a remote points, in the same pixels. On a wide screen that can be
   * beside the page: below 0, or past its width. */
  bool pointing;
  int16_t pointer_x;
  int16_t pointer_y;
} MpxInputState;

typedef struct MpxInputHal {
  void *ctx;
  MpxStatus (*poll)(void *ctx, MpxInputState *out_state);
} MpxInputHal;

/* 6. Persistent Storage HAL (Memory Card / NAND / Flash) */
typedef struct MpxStorageHal {
  void *ctx;
  MpxStatus (*read_blob)(void *ctx, const char *key, uint8_t *out_buf,
                         size_t out_cap, size_t *out_len);
  MpxStatus (*write_blob)(void *ctx, const char *key, const uint8_t *data,
                          size_t len);
  MpxStatus (*delete_blob)(void *ctx, const char *key);
  /* A disk, which has room for pictures too, and for values of any length. A
   * memory card takes what MPX_KV_SLOTS and MPX_KV_VALUE_MAX say. */
  bool roomy;
  /* NULL where each value is a file of its own. A card that holds one file writes
   * all of it each time, and the app stands still meanwhile: what changes between
   * true and false goes in with a single write, whose result false returns. */
  MpxStatus (*together)(void *ctx, bool on);
} MpxStorageHal;

/* Aggregate Console Platform HAL */
typedef struct MpxPlatformHal {
  MpxGfxHal gfx;
  MpxMediaHal media;
  MpxAudioHal audio;
  MpxNetHal net;
  MpxInputHal input;
  MpxStorageHal storage;
} MpxPlatformHal;

/* ============================================================================
 * Unified Performance Telemetry (MPX_PERF Single-Line JSON for `motel`)
 * ============================================================================ */

enum { MPX_PLATFORM_NAME_MAX = 32 };

typedef struct MpxPerfFrame {
  char platform[MPX_PLATFORM_NAME_MAX];
  MpxTier tier;
  uint64_t frame_index;
  uint64_t timestamp_ms;
  uint32_t fps_milli;
  uint32_t frame_time_us;
  uint32_t draw_cmd_count;
  uint64_t mem_used_bytes;
  uint64_t mem_budget_bytes;
  int32_t drift_ms;
  uint32_t buffer_health_ms;
  uint32_t dropped_frames;
  MpxMediaKind active_media_kind;
} MpxPerfFrame;

/* Formats one single-line `MPX_PERF {...}` JSON record into out_buf (zero malloc). */
MpxStatus mpx_perf_format_json(const MpxPerfFrame *frame, char *out_buf,
                               size_t out_cap, size_t *out_written);

#ifdef __cplusplus
}
#endif

#endif /* MPX_HAL_H */
