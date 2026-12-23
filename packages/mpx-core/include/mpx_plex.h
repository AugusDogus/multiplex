#ifndef MPX_PLEX_H
#define MPX_PLEX_H
#include "mpx_app.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct MpxPlexClient {
  char auth_base_url[256], server_base_url[256], syncplay_base_url[256];
  char token[256], account_token[256], client_id[MPX_DEVICE_ID_MAX];
  char machine_id[128], server_version[64], pin_code[MPX_APP_PIN_CODE_MAX];
  char ws_room[MPX_APP_ROOM_CODE_MAX];
  char ws_source_uri[256];
  uint64_t pin_id;
  uint64_t ws_last_command;
  uint64_t ws_last_rx_ms, ws_ping_sent_ms;
  uint32_t ws_idle_ping_ms, ws_pong_timeout_ms;
  uint32_t ws_handle;
  bool ws_connected, ws_clock_started;
  /* Network delay, measured from the pings both sides stamp. */
  bool ws_measured, ws_stamp_pending, ws_has_local_position;
  double ws_average_ms;
  uint32_t ws_round_trip_ms, ws_forward_ms;
  uint64_t ws_local_position_ms;
  /* The signed-in Plex account, once /api/v2/user has answered. */
  uint64_t account_id;
  char account_name[32];
  MpxNetHal net;
  MpxStorageHal storage;
  uint8_t *io_buf;
  size_t io_cap;
} MpxPlexClient;

enum { MPX_PLEX_MAX_ROOM_USERS = 8, MPX_PLEX_MAX_PINNED_SOURCES = 16 };

typedef struct MpxPlexListItem {
  char rating_key[16], title[MPX_APP_TITLE_MAX];
  uint32_t item_count;
} MpxPlexListItem;

typedef struct MpxPlexPinnedSource {
  char machine_id[64], provider_id[48], directory_id[16];
  char title[32], source_type[16], key[160];
} MpxPlexPinnedSource;

typedef struct MpxPlexRoomUser {
  uint64_t plex_user_id;
  char username[MPX_DEVICE_ID_MAX];
  char display_name[24];
} MpxPlexRoomUser;

typedef struct MpxPlexRoom {
  char code[MPX_APP_ROOM_CODE_MAX];
  char title[128];
  char source_uri[256];
  char syncplay_url[256];
  MpxPlexRoomUser users[MPX_PLEX_MAX_ROOM_USERS];
  size_t user_count;
  uint64_t created_by; /* 0 when the server does not say. */
} MpxPlexRoom;

MpxStatus mpx_plex_init(MpxPlexClient *client, MpxNetHal net,
                        MpxStorageHal storage, const char *server_base_url,
                        const char *client_id, uint8_t *io_buf, size_t io_cap);
MpxStatus mpx_plex_set_endpoints(MpxPlexClient *client,
                                 const char *auth_base_url,
                                 const char *server_base_url,
                                 const char *syncplay_base_url);
MpxStatus mpx_plex_discover_server(MpxPlexClient *client);
/* Check identity or discover a server before accessing persistent tokens. */
MpxStatus mpx_plex_clear_token(MpxPlexClient *client);
MpxStatus mpx_plex_load_token(MpxPlexClient *client);
MpxStatus mpx_plex_save_token(MpxPlexClient *client);
MpxStatus mpx_plex_check_identity(MpxPlexClient *client);
/* Request sets pin_code and pin_id. Poll sets token when approved and
 * returns MPX_ERR_INCOMPLETE while authorization is pending. */
MpxStatus mpx_plex_pin_request(MpxPlexClient *client);
MpxStatus mpx_plex_pin_poll(MpxPlexClient *client);
/* Zero-based start. Provide space for size items. out_total is the full
 * section size, including items outside this page. */
MpxStatus mpx_plex_fetch_section_page(MpxPlexClient *client,
                                      const char *section_key,
                                      MpxMediaKind kind, uint32_t start,
                                      uint32_t size, MpxCatalogItem *out_items,
                                      size_t max_items, size_t *out_count,
                                      uint32_t *out_total);
MpxStatus mpx_plex_fetch_catalog(MpxPlexClient *client, MpxApp *app);
MpxStatus mpx_plex_load_continue_watching(MpxPlexClient *client, MpxApp *app);
MpxStatus mpx_plex_remove_from_continue_watching(MpxPlexClient *client,
                                                 const char *rating_key);
MpxStatus mpx_plex_scrobble(MpxPlexClient *client, const char *rating_key);
MpxStatus mpx_plex_unscrobble(MpxPlexClient *client, const char *rating_key);
MpxStatus mpx_plex_apply_detail_history(MpxPlexClient *client, MpxApp *app);
MpxStatus mpx_plex_load_markers(MpxPlexClient *client, const char *rating_key,
                                MpxMarker *markers, size_t capacity,
                                size_t *out_count);
MpxStatus mpx_plex_prepare_playback(MpxPlexClient *client, MpxApp *app,
                                    const MpxCatalogItem *item);
MpxStatus mpx_plex_auto_scrobble(MpxPlexClient *client, MpxApp *app,
                                 const MpxCatalogItem *item);
MpxStatus mpx_plex_load_collections(MpxPlexClient *client, const char *section,
                                    MpxPlexListItem *items, size_t capacity,
                                    size_t *out_count);
MpxStatus mpx_plex_load_playlists(MpxPlexClient *client, MpxPlexListItem *items,
                                  size_t capacity, size_t *out_count);
MpxStatus mpx_plex_fetch_pinned_sources(MpxPlexClient *client,
                                        MpxPlexPinnedSource *sources,
                                        size_t capacity, size_t *out_count);
MpxStatus mpx_plex_toggle_pinned_source(MpxPlexClient *client,
                                        const MpxPlexPinnedSource *source,
                                        bool pin);
/* Consume a detail-menu request and update the shelf only on success. */
MpxStatus mpx_plex_toggle_detail_pin(MpxPlexClient *client, MpxApp *app);
MpxStatus mpx_plex_fetch_artwork(MpxPlexClient *client, const char *path,
                                 uint32_t width, uint32_t height,
                                 uint8_t *out_buf, size_t cap, size_t *out_len);
MpxStatus mpx_plex_start_playback(MpxPlexClient *client, MpxMediaHal *media,
                                  const char *rating_key, MpxMediaKind kind,
                                  uint64_t start_ms);
MpxStatus mpx_plex_report_timeline(MpxPlexClient *client,
                                   const char *rating_key, const char *state,
                                   uint64_t position_ms, uint64_t duration_ms);
MpxStatus mpx_plex_build_source_uri(const char *machine_id,
                                    const char *rating_key, char *out_uri,
                                    size_t out_cap);
bool mpx_plex_source_uri_matches(const char *a, const char *b);
/* Together uses the account token. List skips malformed memberships.
 * Discover returns the first or MPX_ERR_NOT_FOUND. An empty syncplay_url
 * means the room did not advertise an endpoint. These calls never change
 * the configured SyncPlay origin. Check the advertised origin against trusted
 * hosts before sending credentials to it. */
MpxStatus mpx_plex_list_rooms(MpxPlexClient *client, const char *together_url,
                              MpxPlexRoom *rooms, size_t capacity,
                              size_t *out_count);
MpxStatus mpx_plex_discover_room(MpxPlexClient *client,
                                 const char *together_url, MpxPlexRoom *room);
MpxStatus mpx_plex_create_room(MpxPlexClient *client, const char *together_url,
                               MpxPlexRoom *room);
MpxStatus mpx_plex_discover_room_for_media(MpxPlexClient *client,
                                           const char *together_url,
                                           const char *expected_source_uri,
                                           MpxPlexRoom *room);
MpxStatus mpx_plex_create_room_for_media(MpxPlexClient *client,
                                         const char *together_url,
                                         const char *title,
                                         const char *source_uri,
                                         MpxPlexRoom *room);
MpxStatus mpx_plex_resolve_syncplay_url(const MpxPlexClient *client,
                                        const char *advertised_url,
                                        char *out_url, size_t out_cap);
/* Plex account of the room's host, or 0. */
uint64_t mpx_plex_room_host(const MpxPlexRoom *room);
void mpx_plex_apply_room_users(const MpxPlexRoom *room, MpxApp *app,
                               const char *local_device_id);
/* Calls DELETE /rooms/{id} on live together.plex.tv or POST /rooms/{id}/leave
 * on local emulator hosts. */
MpxStatus mpx_plex_leave_room(MpxPlexClient *client, const char *together_url,
                              const char *room_code);
/* Connect sends SyncPlay Hello, optional Set.file (when source_uri is set),
 * and List. Poll returns MPX_ERR_INCOMPLETE until a State arrives. Times are
 * in ms. */
MpxStatus mpx_plex_ws_connect(MpxPlexClient *client, const char *room);
MpxStatus mpx_plex_ws_connect_for_media(MpxPlexClient *client, const char *room,
                                        const char *source_uri);
/* Idle timing starts at the first poll. Zero idle disables probing. */
void mpx_plex_ws_set_liveness(MpxPlexClient *client, uint32_t idle_ping_ms,
                              uint32_t pong_timeout_ms);
MpxStatus mpx_plex_ws_poll(MpxPlexClient *client, uint64_t now_ms,
                           MpxSyncEvent *event);
/* A disconnect during poll rolls back outstanding local claims in sync. */
MpxStatus mpx_plex_ws_poll_sync(MpxPlexClient *client, MpxSyncState *sync,
                                uint64_t now_ms, MpxSyncEvent *event);
/* Like mpx_plex_ws_poll_sync, plus updates app->seats from List and Set frames. */
MpxStatus mpx_plex_ws_poll_room(MpxPlexClient *client, MpxApp *app,
                                uint64_t now_ms, MpxSyncEvent *event);
/* Where the player really is, for answering server ticks. Call before polling;
 * measured is false while nothing is playing. */
void mpx_plex_ws_set_local_position(MpxPlexClient *client, bool measured,
                                    uint64_t position_ms);
MpxStatus mpx_plex_ws_send_ready(MpxPlexClient *client, bool is_ready);
MpxStatus mpx_plex_ws_send_state(MpxPlexClient *client, uint64_t command_id,
                                 uint64_t position_ms, bool paused);
MpxStatus mpx_plex_ws_send_state_ex(MpxPlexClient *client, uint64_t command_id,
                                    uint64_t position_ms, bool paused,
                                    bool do_seek, uint64_t now_ms);
MpxStatus mpx_plex_ws_close(MpxPlexClient *client);
#ifdef __cplusplus
}
#endif
#endif
