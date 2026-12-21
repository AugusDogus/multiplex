#ifndef MPX_CORE_H
#define MPX_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Core Constants & Explicit Status Codes (Zero-Malloc Console Core)
 * ============================================================================ */

enum {
  MPX_DEVICE_ID_MAX = 48,
  MPX_MAX_PARTICIPANTS = 16,
  MPX_SOCIAL_MAX_CHAT = 32,
  MPX_SOCIAL_MAX_REACTIONS = 16,
  MPX_MSG_ID_MAX = 32,
  MPX_AUTHOR_MAX = 32,
  MPX_BODY_MAX = 160,
  MPX_EMOJI_MAX = 24,
  MPX_DRAWLIST_MAX_CMDS = 384,
  MPX_DRAWLIST_TEXT_ARENA = 4096,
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
  MPX_ERR_UNAUTHORIZED = 16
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

uint64_t mpx_sync_projected_position_ms(const MpxSyncState *state,
                                        uint64_t now_ms);

MpxSyncOutcome mpx_sync_apply(MpxSyncState *state, const MpxSyncEvent *event);

const char *mpx_sync_action_name(MpxSyncAction action);

size_t mpx_elect_leaders(const MpxParticipant *participants, size_t count,
                         size_t *out_indices, size_t max_out);

uint64_t mpx_leader_failover_delay_ms(size_t rank, uint32_t create_stagger_ms);

/* ============================================================================
 * Bounded Deduplicated Watch Together Social Ring (Chat + Reactions)
 * ============================================================================ */

typedef struct MpxChatMessage {
  char id[MPX_MSG_ID_MAX];
  uint64_t user_id;
  char author[MPX_AUTHOR_MAX];
  char body[MPX_BODY_MAX];
  uint64_t sent_at_ms;
} MpxChatMessage;

typedef struct MpxReactionEvent {
  char id[MPX_MSG_ID_MAX];
  uint64_t user_id;
  char emoji[MPX_EMOJI_MAX];
  uint64_t sent_at_ms;
} MpxReactionEvent;

typedef struct MpxSocialRing {
  MpxChatMessage chats[MPX_SOCIAL_MAX_CHAT];
  size_t chat_capacity;
  size_t chat_head;
  size_t chat_count;

  MpxReactionEvent reactions[MPX_SOCIAL_MAX_REACTIONS];
  size_t reaction_capacity;
  size_t reaction_head;
  size_t reaction_count;
} MpxSocialRing;

MpxStatus mpx_social_init(MpxSocialRing *ring, size_t max_messages,
                          size_t max_reactions);

bool mpx_social_push_chat(MpxSocialRing *ring, const MpxChatMessage *message);

bool mpx_social_push_reaction(MpxSocialRing *ring,
                              const MpxReactionEvent *reaction);

size_t mpx_social_chat_count(const MpxSocialRing *ring);

const MpxChatMessage *mpx_social_chat_at(const MpxSocialRing *ring,
                                         size_t oldest_index);

const MpxReactionEvent *mpx_social_last_reaction(const MpxSocialRing *ring);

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
MpxColor mpx_media_kind_accent(MpxMediaKind kind);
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
  uint8_t posters_visible_tenths; /* e.g. 45 = 4.5 posters on Tier 4 */
  uint8_t min_stroke_px;          /* >= 2px on Tier 4 */
  uint8_t radius_px;
  uint8_t font_title_px;
  uint8_t font_body_px;
  bool even_scanlines;
} MpxLayoutMetrics;

MpxLayoutMetrics mpx_layout_for_tier(MpxTier tier);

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
  /* Non-interactive backdrop texture or gradient scrim allowed to bleed to viewport edges */
  MPX_DRAW_FLAG_FULL_BLEED = 1u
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

MpxStatus mpx_draw_texture_quad(MpxDrawList *list, MpxRect rect,
                                uint32_t texture_id, MpxColor tint,
                                uint8_t layer);

MpxStatus mpx_draw_texture_quad_rounded(MpxDrawList *list, MpxRect rect,
                                        uint32_t texture_id, MpxColor tint,
                                        uint16_t radius_px, uint8_t layer);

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

uint8_t mpx_glyph_advance_px(MpxTier tier, uint8_t font_size_px);

int32_t mpx_measure_text_px(MpxTier tier, const char *text,
                            uint8_t font_size_px);

MpxStatus mpx_draw_glyph_run(MpxDrawList *list, MpxRect rect, const char *text,
                             MpxColor color, uint8_t font_size_px,
                             MpxTextAlign align, uint8_t layer);

MpxStatus mpx_draw_glyph_run_ellipsized(MpxDrawList *list, MpxRect rect,
                                        const char *text, MpxColor color,
                                        uint8_t font_size_px,
                                        MpxTextAlign align, uint8_t layer);

MpxStatus mpx_draw_video_plane(MpxDrawList *list, MpxRect rect,
                               uint16_t plane_id, uint16_t aspect_num,
                               uint16_t aspect_den, MpxColor letterbox_color,
                               uint8_t layer);

MpxStatus mpx_draw_video_plane_rounded(MpxDrawList *list, MpxRect rect,
                                       uint16_t plane_id, uint16_t aspect_num,
                                       uint16_t aspect_den,
                                       MpxColor letterbox_color,
                                       uint16_t radius_px, uint8_t layer);

MpxStatus mpx_draw_clip_push(MpxDrawList *list, MpxRect rect, uint8_t layer);

MpxStatus mpx_draw_clip_pop(MpxDrawList *list, uint8_t layer);

MpxStatus mpx_drawlist_validate_safe_area(const MpxDrawList *list);

/* ============================================================================
 * 6 Multiplex UI Primitives (Tile, Shelf, Hero, Sheet, Transport, Room)
 * supporting all 5 Media Kinds (Movie, TV, Live TV, Music, Photo)
 * ============================================================================ */

typedef struct MpxTileSpec {
  MpxMediaKind media_kind;
  const char *title;
  const char *subtitle;
  uint32_t texture_id;
  uint8_t progress_pct; /* 0..100 */
  bool focused;
} MpxTileSpec;

typedef struct MpxShelfSpec {
  MpxMediaKind media_kind;
  const char *heading;
  const MpxTileSpec *tiles;
  size_t tile_count;
  int16_t row_y_offset;    /* Offset inside safe_rect */
  int16_t scroll_from_px;
  int16_t scroll_to_px;
  mpx_q16_t scroll_t_q16;  /* Eased with mpx_ease_out_cubic_q16 */
} MpxShelfSpec;

typedef struct MpxHeroSpec {
  MpxMediaKind media_kind;
  const char *title;
  const char *metadata;
  const char *cta_label;
  uint32_t backdrop_texture_id;
  bool cta_focused;
} MpxHeroSpec;

typedef struct MpxSheetSpec {
  MpxMediaKind media_kind;
  const char *title;
  const char *const *options;
  size_t option_count;
  size_t selected_index;
} MpxSheetSpec;

typedef struct MpxTransportSpec {
  MpxMediaKind media_kind;
  const char *title;
  const char *status_text;
  uint64_t position_ms;
  uint64_t duration_ms;
  bool paused;
  uint16_t video_plane_id;
} MpxTransportSpec;

typedef struct MpxRoomSpec {
  MpxMediaKind media_kind;
  const char *room_name;
  const MpxParticipant *participants;
  size_t participant_count;
  const MpxSocialRing *social;
  int32_t drift_ms;
  bool synced;
} MpxRoomSpec;

MpxStatus mpx_ui_emit_tile(MpxDrawList *list, MpxRect bounds,
                           const MpxTileSpec *tile, uint8_t layer);

MpxStatus mpx_ui_emit_shelf(MpxDrawList *list, const MpxShelfSpec *shelf,
                            uint8_t layer);

MpxStatus mpx_ui_emit_hero(MpxDrawList *list, const MpxHeroSpec *hero,
                           uint8_t layer);

MpxStatus mpx_ui_emit_sheet(MpxDrawList *list, const MpxSheetSpec *sheet,
                            uint8_t layer);

MpxStatus mpx_ui_emit_transport(MpxDrawList *list,
                                const MpxTransportSpec *transport,
                                uint8_t layer);

MpxStatus mpx_ui_emit_room(MpxDrawList *list, const MpxRoomSpec *room,
                           uint8_t layer);

#ifdef __cplusplus
}
#endif

#endif /* MPX_CORE_H */
