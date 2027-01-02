#ifndef MPX_CORE_H
#define MPX_CORE_H

#include "mpx_cjk.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MPX_VERSION "2.0.0"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Core Constants & Explicit Status Codes (Zero-Malloc Console Core)
 * ============================================================================ */

enum {
  MPX_DEVICE_ID_MAX = 48,
  MPX_MAX_PARTICIPANTS = 16,
  MPX_TEXT_LINE_MAX = 256,
  MPX_DRAWLIST_MAX_CMDS = 384,
  MPX_DRAWLIST_TEXT_ARENA = 8192,
  MPX_MAX_CLIP_DEPTH = 8,
  MPX_Q16_ONE = 65536
};

typedef int32_t mpx_q16_t;

typedef enum MpxStatus {
  MPX_OK = 0,
  MPX_ERR_INVALID_ARG = 1,
  MPX_ERR_CAPACITY = 2,
  MPX_ERR_STALE_COMMAND = 3,
  MPX_ERR_SELF_ECHO = 4,
  MPX_ERR_NOT_FOUND = 5,
  MPX_ERR_OUT_OF_SAFE_AREA = 6,
  MPX_ERR_BUFFER_TOO_SMALL = 7,
  MPX_ERR_INVALID_STROKE = 8,
  MPX_ERR_UNBALANCED_CLIP = 9,
  MPX_ERR_PARSE = 10,
  MPX_ERR_INCOMPLETE = 11,
  MPX_ERR_UNSUPPORTED = 12,
  MPX_ERR_PROTOCOL = 13,
  MPX_ERR_IO = 14,
  MPX_ERR_TIMEOUT = 15,
  MPX_ERR_UNAUTHORIZED = 16,
  MPX_ERR_CANCELLED = 17 /* The viewer called it off. */
} MpxStatus;

typedef enum MpxMediaKind {
  MPX_MEDIA_MOVIE = 0,
  MPX_MEDIA_TV = 1,
  MPX_MEDIA_LIVE_TV = 2,
  MPX_MEDIA_MUSIC = 3,
  MPX_MEDIA_PHOTO = 4
} MpxMediaKind;

typedef enum MpxTier {
  MPX_TIER_1 = 1,
  MPX_TIER_2 = 2,
  MPX_TIER_3 = 3,
  MPX_TIER_4 = 4
} MpxTier;

/* ============================================================================
 * SyncPlay Arbitration & Capability-Based Leader Election
 * ============================================================================ */

typedef struct MpxDriftConfig {
  uint32_t soft_threshold_ms;
  uint32_t hard_seek_threshold_ms;
  int32_t min_rate_milli; /* e.g., 970 = 0.97x */
  int32_t max_rate_milli; /* e.g., 1030 = 1.03x */
} MpxDriftConfig;

typedef enum MpxSyncAction {
  MPX_SYNC_ACTION_NONE = 0,
  MPX_SYNC_ACTION_SOFT_NUDGE = 1,
  MPX_SYNC_ACTION_HARD_SEEK = 2,
  MPX_SYNC_ACTION_BROADCAST = 3
} MpxSyncAction;

typedef enum MpxSyncAuthority {
  MPX_AUTH_CONFIRMED = 0,
  MPX_AUTH_CLAIMED = 1
} MpxSyncAuthority;

typedef enum MpxSyncEventKind {
  MPX_SYNC_EVT_REMOTE_STATE = 0,
  MPX_SYNC_EVT_LOCAL_SEEK = 1,
  MPX_SYNC_EVT_LOCAL_PAUSE = 2,
  MPX_SYNC_EVT_LOCAL_PLAY = 3
} MpxSyncEventKind;

typedef struct MpxSyncEvent {
  MpxSyncEventKind kind;
  uint64_t now_ms;
  uint64_t command_id;
  uint64_t position_ms;
  bool has_local_position;
  uint64_t local_position_ms;
  bool paused;
  char from_device_id[MPX_DEVICE_ID_MAX];
} MpxSyncEvent;

typedef struct MpxSyncState {
  char local_device_id[MPX_DEVICE_ID_MAX];
  MpxSyncAuthority authority;
  uint64_t command_id;
  uint64_t position_ms;
  uint64_t last_update_ms;
  int32_t rate_milli;
  double playback_rate;
  bool paused;
  MpxDriftConfig drift;
  /* Saved once for a chain of outstanding local commands. */
  uint64_t confirmed_command_id, confirmed_position_ms, confirmed_update_ms;
  double confirmed_playback_rate;
  bool confirmed_paused;
} MpxSyncState;

typedef struct MpxSyncOutcome {
  bool accepted;
  MpxStatus status;
  MpxSyncAuthority authority;
  uint64_t command_id;
  uint64_t position_ms;
  int32_t rate_milli;
  double playback_rate;
  int64_t drift_ms;
  bool paused;
  MpxSyncAction action;
} MpxSyncOutcome;

typedef struct MpxParticipant {
  uint64_t plex_user_id;
  char device_id[MPX_DEVICE_ID_MAX];
  bool can_create_room;
  bool is_present;
} MpxParticipant;

MpxDriftConfig mpx_drift_config_default(void);

MpxStatus mpx_sync_init(MpxSyncState *state, const char *local_device_id,
                        uint64_t command_id, bool paused, uint64_t position_ms,
                        uint64_t last_update_ms, MpxDriftConfig drift);

void mpx_sync_set_authority(MpxSyncState *state, MpxSyncAuthority authority);
void mpx_sync_rollback_unacked(MpxSyncState *state);

/* How long a claim waits for its receipt before a tick wins. The real server
 * answers within its round trip; one that never will has dropped the claim, and
 * the room is where the ticks say. */
enum { MPX_SYNC_CLAIM_WAIT_MS = 2000 };

/* The claim goes out once more: from where the timeline is by now, and waiting
 * anew. */
void mpx_sync_send_again(MpxSyncState *state, uint64_t now_ms);

/* Gives up a claim that has waited that long, so that it does not keep us
 * apart. The room is at command_id. */
void mpx_sync_give_up_unanswered(MpxSyncState *state, uint64_t now_ms,
                                 uint64_t command_id);

uint64_t mpx_sync_projected_position_ms(const MpxSyncState *state,
                                        uint64_t now_ms);

MpxSyncOutcome mpx_sync_apply(MpxSyncState *state, const MpxSyncEvent *event);

const char *mpx_sync_action_name(MpxSyncAction action);

size_t mpx_elect_leaders(const MpxParticipant *participants, size_t count,
                         size_t *out_indices, size_t max_out);

uint64_t mpx_leader_failover_delay_ms(size_t rank, uint32_t create_stagger_ms);

/* ============================================================================
 * Multiplex Semantic Palette, Fixed-Point Motion, Safe-Area Layout & GPU DrawList
 * ============================================================================ */

typedef uint32_t MpxColor; /* Packed RGBA8888 */

typedef struct MpxMultiplexPalette {
  MpxColor bg_canvas;
  MpxColor surface_card;
  MpxColor surface_elevated;
  MpxColor scrim_overlay;
  MpxColor text_primary;
  MpxColor text_muted;
  MpxColor accent_focus;
  MpxColor accent_movie;
  MpxColor accent_tv;
  MpxColor accent_live_tv;
  MpxColor accent_music;
  MpxColor accent_photo;
  MpxColor border_subtle;
} MpxMultiplexPalette;

MpxMultiplexPalette mpx_multiplex_palette(void);
const char *mpx_media_kind_label(MpxMediaKind kind);

/* Fixed-point Q16.16 eased motion */
mpx_q16_t mpx_ease_out_cubic_q16(mpx_q16_t t_q16);
int32_t mpx_lerp_i32_q16(int32_t a, int32_t b, mpx_q16_t t_q16);

typedef struct MpxRect {
  int16_t x;
  int16_t y;
  int16_t w;
  int16_t h;
} MpxRect;

/* Tier 4 CRT action-safe rect on the 640x480 canvas: 5% horizontal (32px)
 * and 5% vertical (24px). Tighter than the token title-safe rect so consumer
 * CRT overscan never crops interactive UI. Must stay centered. */
enum {
  MPX_TIER4_ACTION_SAFE_X = 32,
  MPX_TIER4_ACTION_SAFE_Y = 24,
  MPX_TIER4_ACTION_SAFE_W = 576,
  MPX_TIER4_ACTION_SAFE_H = 432
};

typedef struct MpxLayoutMetrics {
  MpxTier tier;
  MpxRect viewport;
  MpxRect safe_rect;
  int16_t poster_w;
  int16_t poster_h;
  int16_t poster_gap;
  uint8_t min_stroke_px;          /* >= 2px on Tier 4 */
  bool even_scanlines;
} MpxLayoutMetrics;

/* An SD page on a 16:9 TV, which stretches the console's 640 columns over as much
 * as 854 square pixels take. It is laid out in those, and the renderer squeezes
 * it. */
enum { MPX_WIDE_W = 854 };
MpxLayoutMetrics mpx_layout_for_tier(MpxTier tier);
MpxLayoutMetrics mpx_layout_wide(void);

typedef enum MpxDrawCmdType {
  MPX_DRAW_FILL_RECT = 0,
  MPX_DRAW_ROUND_RECT_9SLICE = 1,
  MPX_DRAW_TEXTURE_QUAD = 2,
  MPX_DRAW_GLYPH_RUN = 3,
  MPX_DRAW_VIDEO_PLANE = 4,
  MPX_DRAW_CLIP_PUSH = 5,
  MPX_DRAW_CLIP_POP = 6,
  MPX_DRAW_GRADIENT_QUAD = 7,
  MPX_DRAW_SHADOW_RECT = 8
} MpxDrawCmdType;

enum {
  MPX_DRAW_FLAG_NONE = 0u,
  /* Non-interactive textures, video and scrims may reach viewport edges. */
  MPX_DRAW_FLAG_FULL_BLEED = 1u,
  /* A circle that goes on past the screen, whose edge cuts it. */
  MPX_DRAW_FLAG_OVERHANG = 2u,
  /* The pointer goes anywhere, also beside the page of a wide screen. */
  MPX_DRAW_FLAG_ANYWHERE = 4u
};

enum {
  MPX_CORNER_TL = 1u << 0,
  MPX_CORNER_TR = 1u << 1,
  MPX_CORNER_BR = 1u << 2,
  MPX_CORNER_BL = 1u << 3,
  MPX_CORNER_ALL = 0x0Fu
};

typedef enum MpxTextAlign {
  MPX_ALIGN_LEFT = 0,
  MPX_ALIGN_CENTER = 1,
  MPX_ALIGN_RIGHT = 2
} MpxTextAlign;

typedef struct MpxDrawCmd {
  uint8_t type; /* MpxDrawCmdType */
  uint8_t layer;
  uint8_t stroke_px;
  uint8_t flags;
  MpxRect rect;
  MpxColor color;
  union {
    struct {
      MpxColor border_color;
    } fill_rect;
    struct {
      MpxColor border_color;
      uint16_t radius_px;
      uint16_t slice_px;
    } round_rect;
    struct {
      uint32_t texture_id;
      uint16_t u0_q12;
      uint16_t v0_q12;
      uint16_t u1_q12;
      uint16_t v1_q12;
      uint16_t radius_px;
      uint8_t corner_mask;
    } texture_quad;
    struct {
      uint16_t text_offset;
      uint16_t text_len;
      uint8_t font_size_px;
      uint8_t align;
      int8_t drop; /* How far below the middle of the box the text sits. */
    } glyph_run;
    struct {
      uint16_t plane_id;
      uint16_t aspect_num;
      uint16_t aspect_den;
      uint16_t radius_px;
      MpxColor letterbox_color;
    } video_plane;
    struct {
      MpxColor color_tl;
      MpxColor color_tr;
      MpxColor color_bl;
      MpxColor color_br;
      uint16_t radius_px;
      uint8_t corner_mask;
    } gradient_quad;
    struct {
      uint16_t radius_px;
      uint16_t spread_px;
      int8_t offset_x;
      int8_t offset_y;
    } shadow_rect;
  } data;
} MpxDrawCmd;

typedef struct MpxDrawList {
  MpxLayoutMetrics layout;
  MpxDrawCmd cmds[MPX_DRAWLIST_MAX_CMDS];
  size_t cmd_count;
  char text_arena[MPX_DRAWLIST_TEXT_ARENA];
  /* Whose shapes characters get where the text itself does not say. */
  MpxCjkForm cjk_form;
  size_t text_used;
  uint8_t clip_depth;
} MpxDrawList;

MpxStatus mpx_drawlist_reset(MpxDrawList *list, MpxTier tier);

MpxStatus mpx_draw_fill_rect(MpxDrawList *list, MpxRect rect, MpxColor fill,
                             MpxColor border, uint8_t stroke_px, uint8_t layer);

MpxStatus mpx_draw_round_rect(MpxDrawList *list, MpxRect rect, MpxColor fill,
                              MpxColor border, uint8_t stroke_px,
                              uint16_t radius_px, uint16_t slice_px,
                              uint8_t layer);

MpxStatus mpx_draw_texture_quad_rounded(MpxDrawList *list, MpxRect rect,
                                        uint32_t texture_id, MpxColor tint,
                                        uint16_t radius_px, uint8_t layer);

/* The same past the safe area, as far as the screen goes. */
MpxStatus mpx_draw_texture_quad_rounded_bleed(MpxDrawList *list, MpxRect rect,
                                              uint32_t texture_id,
                                              MpxColor tint, uint16_t radius_px,
                                              uint8_t layer);
/* A round picture, or a plain color when texture_id is 0, of which the right
 * part may lie past the screen. */
MpxStatus mpx_draw_circle_overhang(MpxDrawList *list, MpxRect rect,
                                   uint32_t texture_id, MpxColor color,
                                   uint8_t layer);

MpxStatus mpx_draw_texture_quad_full_bleed(MpxDrawList *list, MpxRect rect,
                                           uint32_t texture_id, MpxColor tint,
                                           uint8_t layer);

MpxStatus mpx_draw_gradient_quad(MpxDrawList *list, MpxRect rect,
                                 MpxColor color_tl, MpxColor color_tr,
                                 MpxColor color_bl, MpxColor color_br,
                                 uint16_t radius_px, uint8_t corner_mask,
                                 uint8_t flags, uint8_t layer);

MpxStatus mpx_draw_shadow_rect(MpxDrawList *list, MpxRect rect, MpxColor color,
                               uint16_t radius_px, uint16_t spread_px,
                               int8_t offset_x, int8_t offset_y, uint8_t layer);

/* Our icons in the font atlas, in ICONS order of generate-font-atlas.py. They
 * exist in the 20 px and 28 px faces only. */
#define MPX_ICON_SEARCH "\xEE\x80\x80"
#define MPX_ICON_HOME "\xEE\x80\x81"
#define MPX_ICON_LIBRARY "\xEE\x80\x82"
#define MPX_ICON_TV "\xEE\x80\x83"
#define MPX_ICON_PERSON "\xEE\x80\x84"
#define MPX_ICON_PEOPLE "\xEE\x80\x85"
#define MPX_ICON_CHECK "\xEE\x80\x86"
#define MPX_ICON_BOOKMARK "\xEE\x80\x87"
#define MPX_ICON_BOOKMARK_ON "\xEE\x80\x88"
#define MPX_ICON_MORE "\xEE\x80\x89"
#define MPX_ICON_PAUSE "\xEE\x80\x8A"
#define MPX_ICON_SUBTITLES "\xEE\x80\x8B"
#define MPX_ICON_SETTINGS "\xEE\x80\x8C"
#define MPX_ICON_CROSS "\xEE\x80\x8D"
#define MPX_ICON_CIRCLE "\xEE\x80\x8E"
#define MPX_ICON_SQUARE "\xEE\x80\x8F"
#define MPX_ICON_STAR "\xEE\x80\x90"
#define MPX_ICON_DELETE "\xEE\x80\x91"
#define MPX_ICON_SPACE "\xEE\x80\x92"
#define MPX_ICON_LOCK "\xEE\x80\x93"
#define MPX_ICON_GRID "\xEE\x80\x94"
#define MPX_ICON_SERVER "\xEE\x80\x95"
#define MPX_ICON_LEAVE "\xEE\x80\x96"
#define MPX_ICON_INVITE "\xEE\x80\x97"
#define MPX_ICON_CHECK_ON "\xEE\x80\x98"
#define MPX_ICON_FILTER "\xEE\x80\x99"
#define MPX_ICON_LEFT "\xEE\x80\x9A"
#define MPX_ICON_RIGHT "\xEE\x80\x9B"
#define MPX_ICON_UP "\xEE\x80\x9C"
#define MPX_ICON_DOWN "\xEE\x80\x9D"
#define MPX_ICON_FILM "\xEE\x80\x9E"
#define MPX_ICON_SCREEN "\xEE\x80\x9F"
#define MPX_ICON_INFO "\xEE\x80\xA0"
#define MPX_ICON_AGAIN "\xEE\x80\xA1"
#define MPX_ICON_TEXT "\xEE\x80\xA2"
#define MPX_ICON_MUSIC "\xEE\x80\xA3"
#define MPX_ICON_NEXT "\xEE\x80\xA4"
#define MPX_ICON_PREVIOUS "\xEE\x80\xA5"
#define MPX_ICON_PLAYING "\xEE\x80\xA6"
#define MPX_ICON_PIN "\xEE\x80\xA7"
#define MPX_ICON_RECENT "\xEE\x80\xA8"
#define MPX_ICON_PLAY "\xE2\x96\xB6"

int32_t mpx_measure_text_px(MpxTier tier, const char *text,
                            uint8_t font_size_px);

MpxStatus mpx_draw_glyph_run(MpxDrawList *list, MpxRect rect, const char *text,
                             MpxColor color, uint8_t font_size_px,
                             MpxTextAlign align, uint8_t layer);

MpxStatus mpx_draw_glyph_run_ellipsized(MpxDrawList *list, MpxRect rect,
                                        const char *text, MpxColor color,
                                        uint8_t font_size_px,
                                        MpxTextAlign align, uint8_t layer);

/* A dot with a dark rim, centered on what a remote points at. */
MpxStatus mpx_draw_pointer(MpxDrawList *list, int16_t x, int16_t y,
                           int16_t size, MpxColor color, MpxColor rim,
                           uint8_t layer);

MpxStatus mpx_draw_video_plane_full_bleed(MpxDrawList *list, uint16_t plane_id,
                                          uint16_t aspect_num,
                                          uint16_t aspect_den,
                                          MpxColor letterbox_color,
                                          uint8_t layer);

MpxStatus mpx_draw_clip_push(MpxDrawList *list, MpxRect rect, uint8_t layer);
/* For what may pass the safe area: pictures and shades. */
MpxStatus mpx_draw_clip_push_bleed(MpxDrawList *list, MpxRect rect,
                                   uint8_t layer);

MpxStatus mpx_draw_clip_pop(MpxDrawList *list, uint8_t layer);

MpxStatus mpx_drawlist_validate_safe_area(const MpxDrawList *list);

#ifdef __cplusplus
}
#endif

#endif /* MPX_CORE_H */
