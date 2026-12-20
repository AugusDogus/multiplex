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
  uint64_t pin_id;
  uint32_t ws_handle;
  bool ws_connected;
  MpxNetHal net;
  MpxStorageHal storage;
  uint8_t *io_buf;
  size_t io_cap;
} MpxPlexClient;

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
MpxStatus mpx_plex_start_playback(MpxPlexClient *client, MpxMediaHal *media,
                                  const char *rating_key, MpxMediaKind kind,
                                  uint64_t start_ms);
MpxStatus mpx_plex_report_timeline(MpxPlexClient *client,
                                   const char *rating_key, const char *state,
                                   uint64_t position_ms, uint64_t duration_ms);
/* Connect sends the SyncPlay Hello for an existing room. Poll returns
 * MPX_ERR_INCOMPLETE until a State arrives. Times in the API are ms. */
MpxStatus mpx_plex_ws_connect(MpxPlexClient *client, const char *room);
MpxStatus mpx_plex_ws_poll(MpxPlexClient *client, uint64_t now_ms,
                           MpxSyncEvent *event);
MpxStatus mpx_plex_ws_send_state(MpxPlexClient *client, uint64_t command_id,
                                 uint64_t position_ms, bool paused);
MpxStatus mpx_plex_ws_close(MpxPlexClient *client);
#ifdef __cplusplus
}
#endif
#endif
