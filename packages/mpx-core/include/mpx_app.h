#ifndef MPX_APP_H
#define MPX_APP_H

#include "mpx_core.h"
#include "mpx_hal.h"
#include "mpx_hls.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Deterministic Zero-Malloc Console Application Controller (MpxApp)
 * Drives PIN Auth, Home (libraries + Continue Watching), Detail Sheet,
 * Media Player Transport (VOD / Live TV / Music / Photo), and Watch Together
 * Room (SyncPlay v1.6.4 + roster + pause / leave controls).
 * ============================================================================
 */

enum {
  MPX_APP_LIBRARY_COUNT = 5,
  MPX_APP_CONTINUE_SHELF = MPX_APP_LIBRARY_COUNT,
  MPX_APP_SHELF_COUNT = MPX_APP_LIBRARY_COUNT + 1,
  MPX_APP_MAX_MARKERS = 8,
  MPX_APP_MAX_ITEMS_PER_SHELF = 6,
  MPX_APP_TITLE_MAX = 48,
  MPX_APP_SUBTITLE_MAX = 48,
  MPX_APP_META_MAX = 72,
  MPX_APP_PIN_CODE_MAX = 8,
  MPX_APP_ROOM_CODE_MAX = 64,
  MPX_APP_DETAIL_OPTIONS = 7
};

typedef enum MpxScreen {
  MPX_SCREEN_PIN_AUTH = 0,
  MPX_SCREEN_HOME = 1,
  MPX_SCREEN_DETAIL = 2,
  MPX_SCREEN_PLAYER = 3,
  MPX_SCREEN_ROOM = 4
} MpxScreen;

typedef enum MpxHomeFocusZone {
  MPX_HOME_FOCUS_HERO_PLAY = 0,
  MPX_HOME_FOCUS_HERO_ROOM = 1,
  MPX_HOME_FOCUS_SHELF = 2
} MpxHomeFocusZone;

typedef enum MpxRoomFocusZone {
  MPX_ROOM_FOCUS_SYNC_PLAY = 0,
  MPX_ROOM_FOCUS_LEAVE = 1
} MpxRoomFocusZone;

typedef enum MpxHistoryAction {
  MPX_HISTORY_NONE,
  MPX_HISTORY_WATCHED,
  MPX_HISTORY_UNWATCHED,
  MPX_HISTORY_REMOVE
} MpxHistoryAction;

typedef struct MpxMarker {
  enum { MPX_MARKER_INTRO, MPX_MARKER_CREDITS } type;
  uint32_t start_ms, end_ms;
} MpxMarker;

typedef struct MpxCatalogItem {
  MpxMediaKind kind;
  union {
    uint32_t texture_id;
    uint32_t poster_texture_id;
  };
  uint32_t backdrop_texture_id;
  uint32_t duration_ms, view_offset_ms;
  uint8_t progress_pct;
  bool watched;
  uint16_t channel_number;
  char title[MPX_APP_TITLE_MAX];
  char subtitle[MPX_APP_SUBTITLE_MAX];
  char metadata[MPX_APP_META_MAX];
  char rating_key[16];
  char thumb[128];
  char art[128];
} MpxCatalogItem;

typedef struct MpxCatalogShelf {
  MpxMediaKind kind;
  char heading[32];
  char section_key[16];
  bool pinned;
  MpxCatalogItem items[MPX_APP_MAX_ITEMS_PER_SHELF];
  size_t item_count;
} MpxCatalogShelf;

typedef struct MpxRoomSeat {
  MpxParticipant participant;
  char display_name[24];
  bool ready;
} MpxRoomSeat;

typedef struct MpxAppConfig {
  const char *platform_name;
  const char *local_device_id;
  MpxTier tier;
  uint64_t mem_budget_bytes;
} MpxAppConfig;

typedef struct MpxApp {
  char platform_name[MPX_PLATFORM_NAME_MAX];
  MpxTier tier;
  MpxScreen screen;
  MpxScreen prev_screen;
  uint64_t now_ms;
  uint64_t last_frame_ms;

  /* PIN Auth state */
  char pin_code[MPX_APP_PIN_CODE_MAX];
  uint32_t pin_expires_sec;
  uint8_t pin_focus_idx;
  bool authenticated;

  /* Libraries in sidebar order, then the optional Continue Watching shelf. */
  MpxCatalogShelf shelves[MPX_APP_SHELF_COUNT];

  /* Home D-pad focus graph + per-shelf focus memory */
  MpxHomeFocusZone home_zone;
  uint8_t active_shelf;
  uint8_t shelf_focus_col[MPX_APP_SHELF_COUNT];
  int16_t shelf_scroll_from[MPX_APP_SHELF_COUNT];
  int16_t shelf_scroll_to[MPX_APP_SHELF_COUNT];
  uint64_t shelf_scroll_start_ms[MPX_APP_SHELF_COUNT];

  /* Item Detail Sheet state */
  uint8_t detail_shelf;
  uint8_t detail_col;
  uint8_t detail_option_idx;
  bool library_pin_requested;
  MpxStatus library_pin_status;
  MpxHistoryAction history_request, history_failed;

  /* True ONLY when populated via mpx_app_seed_demo (offline fallback / visual oracle). */
  bool is_demo_mode;

  /* Media Player Transport state (VOD, Live TV, Music, Photo) */
  MpxMediaKind player_kind;
  uint8_t player_shelf;
  uint8_t player_col;
  uint64_t player_pos_ms;
  uint64_t player_dur_ms;
  bool player_paused;
  bool player_in_room;
  bool marker_seek;
  enum {
    MPX_SCROBBLE_PENDING,
    MPX_SCROBBLE_FAILED,
    MPX_SCROBBLE_DONE
  } scrobble;
  MpxMarker markers[MPX_APP_MAX_MARKERS];
  size_t marker_count;
  MpxHlsSegmentRing hls_ring;

  /* Watch Together Room (SyncPlay v1.6.4) */
  char room_code[MPX_APP_ROOM_CODE_MAX];
  MpxSyncState sync;
  int32_t last_drift_ms;
  bool sync_ok;
  MpxRoomSeat seats[8];
  size_t seat_count;
  size_t local_seat_index;
  MpxRoomFocusZone room_zone;

  /* Live Performance Telemetry */
  MpxPerfFrame perf;
} MpxApp;

/* Initializes MpxApp with clean, empty production state (PIN Auth screen). */
MpxStatus mpx_app_init(MpxApp *app, const MpxAppConfig *cfg, uint64_t now_ms);

/*
 * Populates MpxApp with offline demo catalog and room seats.
 * Intended for host-sim visual oracle and offline UI tests, not production boot.
 */
MpxStatus mpx_app_seed_demo(MpxApp *app);

/* Advances deterministic app state given input edges and current time. */
MpxStatus mpx_app_tick(MpxApp *app, const MpxInputState *input, uint64_t now_ms);

/* Navigates directly to a screen (useful for host-sim / automation). */
MpxStatus mpx_app_set_screen(MpxApp *app, MpxScreen screen);

/* Applies a remote SyncPlay state update into the Watch Together room. */
MpxSyncOutcome mpx_app_apply_remote_sync(MpxApp *app, const MpxSyncEvent *evt);

/* Emits a complete MpxDrawList for the current screen and updates MpxPerfFrame. */
MpxStatus mpx_app_render(MpxApp *app, MpxDrawList *out_list,
                         uint32_t frame_time_us);

/* Serializes current live telemetry as `MPX_PERF {...}` single-line JSON. */
MpxStatus mpx_app_format_perf_json(const MpxApp *app, char *out_buf,
                                   size_t out_cap, size_t *out_written);

/* Returns the currently focused catalog item on Home. */
const MpxCatalogItem *mpx_app_focused_item(const MpxApp *app);

/* Update duplicate catalog entries and repair focus after a successful write.
 */
void mpx_app_apply_history(MpxApp *app, const char *key,
                           MpxHistoryAction action);

/* Cross-client formatting helpers (spec/conformance/parity.contract.json). */
size_t mpx_format_episode_code(uint32_t season, uint32_t episode, char *out,
                               size_t out_cap);
size_t mpx_format_duration(uint64_t duration_ms, char *out, size_t out_cap);
size_t mpx_format_remaining_time(uint64_t duration_ms, uint64_t view_offset_ms,
                                 char *out, size_t out_cap);
size_t mpx_format_item_count(size_t count, char *out, size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif /* MPX_APP_H */
