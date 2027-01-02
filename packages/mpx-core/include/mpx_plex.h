#ifndef MPX_PLEX_H
#define MPX_PLEX_H
#include "mpx_app.h"
#include "mpx_places.h"
#include "mpx_succession.h"
#ifdef __cplusplus
extern "C" {
#endif

enum { MPX_PLEX_WS_NAME_MAX = 256, MPX_PLEX_MAX_WS_LINKS = 16 };

typedef struct MpxPlexWsLink {
  char name[MPX_PLEX_WS_NAME_MAX];
  uint64_t person; /* Their Plex account, or a hash of a plain name. */
  bool ready;
  bool waits; /* Said that it is not. Before that it only has said nothing. */
} MpxPlexWsLink;

typedef struct MpxPlexClient {
  char auth_base_url[256], server_base_url[256], syncplay_base_url[256];
  char token[256], account_token[256], client_id[MPX_DEVICE_ID_MAX];
  char machine_id[128], server_version[64], pin_code[MPX_APP_PIN_CODE_MAX];
  char ws_room[MPX_APP_ROOM_CODE_MAX];
  char ws_source_uri[256];
  /* This connection's name in the room, from the server's Hello. It is not the
   * one asked for when another device of the same person, or our own lost
   * connection, still has that. */
  char ws_name[MPX_PLEX_WS_NAME_MAX];
  /* Every connection in the room. One person can be here on several devices,
   * and has one seat. */
  MpxPlexWsLink ws_links[MPX_PLEX_MAX_WS_LINKS];
  size_t ws_link_count;
  bool ws_listed;  /* The room has said who is in it since this connection. */
  bool ws_crowded; /* Somebody in it is not among ws_links. */
  uint64_t pin_id;
  uint64_t ws_last_command;
  uint64_t ws_last_rx_ms, ws_ping_sent_ms;
  uint32_t ws_idle_ping_ms, ws_pong_timeout_ms;
  uint32_t ws_handle;
  bool ws_connected, ws_clock_started;
  /* Network delay, measured from the pings both sides stamp. */
  bool ws_stamp_pending, ws_has_local_position;
  double ws_average_ms;
  uint32_t ws_round_trip_ms, ws_forward_ms;
  uint64_t ws_local_position_ms;
  /* The signed-in Plex account, once /api/v2/user has answered. */
  uint64_t account_id;
  char live_item[24]; /* Rating key of the channel tuned last. */
  char account_name[MPX_APP_NAME_MAX], server_name[MPX_APP_NAME_MAX];
  /* Discovery takes only this server when set. */
  char wanted_machine[128];
  bool no_servers; /* The last discovery was told that the account has none. */
  bool server_local; /* server_base_url is an address on this network. */
  bool logos; /* Ask for title logos, which make every list longer. */
  uint16_t last_status; /* Of the last answer, to explain a refusal, */
  bool last_plex; /* and whether plex.tv was asked, not the server. */
  /* The last request to the server failed as if it were away or still starting.
   * mpx_plex_confirm_server tells for sure. */
  bool server_away;
  uint32_t date_unix_s; /* From the last answer that carried a Date. */
  MpxNetHal net;
  MpxStorageHal storage;
  uint8_t *io_buf;
  size_t io_cap;
} MpxPlexClient;

enum { MPX_PLEX_MAX_PINNED_SOURCES = 16 };

/* A row of titles the server puts together, named by where to page it from. */
typedef struct MpxPlexHub {
  char title[MPX_APP_SUBTITLE_MAX], key[200];
  bool resumes; /* Continue Watching, which Home already shows. */
  bool music;   /* Covers, which are square. */
  bool photos;
} MpxPlexHub;

/* What to ask the transcoder for. path is a library item, or a tuned
 * /livetv/sessions/<uuid>. */
typedef struct MpxPlexStream {
  const char *path;
  MpxMediaKind kind;
  uint64_t start_ms;
  uint32_t kbps;
  uint16_t w, h;
  bool burn_subtitles;
} MpxPlexStream;

typedef struct MpxPlexPinnedSource {
  char machine_id[64], provider_id[48], directory_id[16];
  char title[32], source_type[16], key[160];
} MpxPlexPinnedSource;

MpxStatus mpx_plex_init(MpxPlexClient *client, MpxNetHal net,
                        MpxStorageHal storage, const char *server_base_url,
                        const char *client_id, uint8_t *io_buf, size_t io_cap);
MpxStatus mpx_plex_set_endpoints(MpxPlexClient *client,
                                 const char *auth_base_url,
                                 const char *server_base_url,
                                 const char *syncplay_base_url);
MpxStatus mpx_plex_discover_server(MpxPlexClient *client);
/* Puts a failure of the last request in words for a viewer, as every Multiplex
 * app does: what is as it was, why, and what to do. Numbers and addresses go to
 * the log only. What is tried again by itself says so. */
typedef enum MpxTryAgain { MPX_VIEWER_TRIES, MPX_ITSELF_TRIES } MpxTryAgain;
void mpx_plex_explain(const MpxPlexClient *client, MpxStatus status,
                      const char *what, MpxTryAgain again, char *out,
                      size_t cap);
/* Check identity or discover a server before accessing persistent tokens. */
MpxStatus mpx_plex_clear_token(MpxPlexClient *client);
MpxStatus mpx_plex_load_token(MpxPlexClient *client);
MpxStatus mpx_plex_save_token(MpxPlexClient *client);
MpxStatus mpx_plex_check_identity(MpxPlexClient *client);
/* Whether the server with this machine_id still answers at its address, asked
 * without the token and without giving it up. MPX_ERR_NOT_FOUND when something
 * else does. last_status is 0 when nothing does. */
MpxStatus mpx_plex_confirm_server(MpxPlexClient *client);
/* Request sets pin_code and pin_id. Poll sets token when approved and
 * returns MPX_ERR_INCOMPLETE while authorization is pending. */
MpxStatus mpx_plex_pin_request(MpxPlexClient *client);
MpxStatus mpx_plex_pin_poll(MpxPlexClient *client);
/* Rows [start, start + size) of a listing, with room for size of them in out.
 * total is the whole listing. path has no paging; assume types rows that do
 * not name theirs. MPX_ERR_BUFFER_TOO_SMALL can be retried with fewer rows. */
MpxStatus mpx_plex_fetch_rows(MpxPlexClient *client, MpxListSource source,
                              const char *path, MpxItemType assume,
                              uint32_t start, uint32_t size,
                              MpxCatalogItem *out, size_t cap,
                              size_t *out_count, uint32_t *out_total);
/* The same for a list that is paged by offset: a row nothing here can show
 * keeps its place as an item of type MPX_ITEM_UNKNOWN. */
MpxStatus mpx_plex_fetch_page(MpxPlexClient *client, MpxListSource source,
                              const char *path, MpxItemType assume,
                              uint32_t start, uint32_t size,
                              MpxCatalogItem *out, size_t cap,
                              size_t *out_count, uint32_t *out_total);
/* The categories of a library that are worth a look before the others: the ones most
 * people look for, in their own order, and then the first of the rest. Returns how
 * many there are. */
MpxStatus mpx_plex_load_browse(MpxPlexClient *client, const char *path,
                               MpxCatalogItem out[MPX_APP_BROWSE_ITEMS],
                               size_t *out_count);
/* Goes on with the titles of a list from list->next, as many as one answer has
 * room for. */
MpxStatus mpx_plex_look_through(MpxPlexClient *client, const char *path,
                                MpxItemType assume, MpxPlayList *list,
                                uint32_t *out_total);
/* How many rows a listing has. A missing listing has none. */
MpxStatus mpx_plex_count_rows(MpxPlexClient *client, const char *path,
                              uint32_t *out_total);
/* Movie and show libraries, pinned ones first in the account's order. Also
 * names the profile and server in the menu. */
MpxStatus mpx_plex_load_libraries(MpxPlexClient *client, MpxApp *app);
/* "/hubs" or "/hubs/sections/<key>", without empty hubs, and those of photos only
 * where they can be shown. */
MpxStatus mpx_plex_load_hubs(MpxPlexClient *client, const char *path, bool photos,
                             MpxPlexHub *hubs, size_t cap, size_t *out_count);
/* Where each first letter starts in a library sorted by title. */
MpxStatus mpx_plex_load_letters(MpxPlexClient *client, const char *section,
                                MpxItemType type, MpxLetter *letters,
                                size_t cap, size_t *out_count);
/* One title in full. Every output is optional. player gets its markers and
 * chapters. */
MpxStatus mpx_plex_load_detail(MpxPlexClient *client, const char *rating_key,
                               MpxCatalogItem *item, MpxDetail *detail,
                               MpxShelf *cast, MpxApp *player);
/* The episode a show or season would play. */
MpxStatus mpx_plex_find_next(MpxPlexClient *client, const char *rating_key,
                             MpxCatalogItem *out);
/* Fills the page shelves with what app->query finds, grouped. */
MpxStatus mpx_plex_search(MpxPlexClient *client, MpxApp *app);

/* Live TV. The guide names channels by a grid key, which also tunes them. */
MpxStatus mpx_plex_load_channels(MpxPlexClient *client, MpxGuide *guide);
MpxStatus mpx_plex_load_programs(MpxPlexClient *client, const MpxGuide *guide,
                                 uint16_t channel, MpxGuideRow *row);
/* What is on now, as channel items. */
MpxStatus mpx_plex_load_on_now(MpxPlexClient *client, const MpxGuide *guide,
                               uint32_t now_s, MpxShelf *shelf);
/* Writes the live session to stream. A tune can take over ten seconds. When
 * the server refuses, returns MPX_ERR_NOT_FOUND and says why in reason. */
MpxStatus mpx_plex_tune(MpxPlexClient *client, const MpxGuide *guide,
                        uint16_t channel, char *stream, size_t stream_cap,
                        char *reason, size_t reason_cap);
/* Hands back the tuner of a session mpx_plex_tune wrote. The server otherwise
 * keeps it for minutes after the last viewer is gone. */
MpxStatus mpx_plex_end_live(MpxPlexClient *client, const char *stream);
/* Keeps the tuner of a session while someone watches or has paused it. Times
 * are those of the program that is on. */
MpxStatus mpx_plex_report_live(MpxPlexClient *client, const char *stream,
                               const char *state, uint64_t into_ms,
                               uint64_t length_ms);

/* The account: Plex Home profiles, its servers, friends and watchlist. */
const char *mpx_plex_discover_url(const MpxPlexClient *client);
MpxStatus mpx_plex_load_profiles(MpxPlexClient *client, MpxPerson *people,
                                 size_t cap, size_t *out_count);
MpxStatus mpx_plex_switch_profile(MpxPlexClient *client, const char *uuid,
                                  const char *pin);
MpxStatus mpx_plex_load_servers(MpxPlexClient *client, MpxPerson *people,
                                size_t cap, size_t *out_count);
MpxStatus mpx_plex_load_friends(MpxPlexClient *client, MpxPerson *people,
                                size_t cap, size_t *out_count);
MpxStatus mpx_plex_invite(MpxPlexClient *client, const char *together_url,
                          const char *room_code, uint64_t user_id);
/* Discover's ID in a plex:// guid, or NULL for titles Discover does not know. */
const char *mpx_plex_discover_id(const char *guid);
MpxStatus mpx_plex_watchlisted(MpxPlexClient *client, const char *discover_id,
                               bool *out_on);
MpxStatus mpx_plex_set_watchlisted(MpxPlexClient *client,
                                   const char *discover_id, bool on);
/* The library item a watchlist entry stands for, if this server has it. */
MpxStatus mpx_plex_find_watchlisted(MpxPlexClient *client,
                                    const MpxCatalogItem *entry,
                                    MpxCatalogItem *out);

MpxStatus mpx_plex_remove_from_continue_watching(MpxPlexClient *client,
                                                 const char *rating_key);
MpxStatus mpx_plex_scrobble(MpxPlexClient *client, const char *rating_key);
MpxStatus mpx_plex_unscrobble(MpxPlexClient *client, const char *rating_key);
/* Markers and tracks of app->playing, before it opens, with the tracks that the
 * settings ask for. */
MpxStatus mpx_plex_prepare_playback(MpxPlexClient *client, MpxApp *app);
/* Saves the audio or subtitle choice for a part. Subtitle 0 is off. */
MpxStatus mpx_plex_select_stream(MpxPlexClient *client, uint32_t part_id,
                                 bool subtitles, uint32_t stream_id);
/* The same for the title in app->detail, which then says so too. A NULL track is
 * no subtitles. */
MpxStatus mpx_plex_choose_track(MpxPlexClient *client, MpxApp *app,
                                bool subtitles, const MpxStream *track);
/* What a library can be narrowed by. MPX_ERR_NOT_FOUND when the server does not
 * say. */
MpxStatus mpx_plex_load_filters(MpxPlexClient *client, const char *section,
                                MpxItemType type, MpxFilter *out, size_t cap,
                                size_t *count);
/* The values of one from start on, and how many there are. */
MpxStatus mpx_plex_load_values(MpxPlexClient *client, const MpxFilter *filter,
                               uint32_t start, MpxFilterValue *out, size_t cap,
                               size_t *count, uint32_t *total);
/* Playlists of films and episodes that a title can be added to. */
MpxStatus mpx_plex_load_playlists(MpxPlexClient *client, bool music, MpxPerson *out,
                                  size_t cap, size_t *count);
/* Adds the title to a playlist, or to a new one when playlist is NULL. */
MpxStatus mpx_plex_add_to_playlist(MpxPlexClient *client, const char *playlist,
                                   const char *name, const char *key, bool music);
MpxStatus mpx_plex_delete_playlist(MpxPlexClient *client, const char *playlist);
/* What Get Info lists. No rows for a title without files. */
MpxStatus mpx_plex_load_info(MpxPlexClient *client, const char *key,
                             MpxInfoRow *rows, size_t cap, size_t *count);
/* Asks for the account's id, unless it is known already: Home reads it too, but
 * goes on without when Plex does not answer. */
MpxStatus mpx_plex_know_account(MpxPlexClient *client);
MpxStatus mpx_plex_fetch_pinned_sources(MpxPlexClient *client,
                                        MpxPlexPinnedSource *sources,
                                        size_t capacity, size_t *out_count);
MpxStatus mpx_plex_toggle_pinned_source(MpxPlexClient *client,
                                        const MpxPlexPinnedSource *source,
                                        bool pin);
/* A JPEG that fills the size, blurred or not, or a logo: a PNG that fits in it, since a JPEG
 * would fill its clear background. */
MpxStatus mpx_plex_fetch_artwork(MpxPlexClient *client, const char *path,
                                 MpxArtForm form, uint32_t width,
                                 uint32_t height, uint8_t *out_buf, size_t cap,
                                 size_t *out_len);
/* A JPEG of all of a photo, within that size and in its own shape. */
MpxStatus mpx_plex_fetch_photo(MpxPlexClient *client, const char *path,
                               uint32_t width, uint32_t height,
                               uint8_t *out_buf, size_t cap, size_t *out_len);
MpxStatus mpx_plex_open_stream(MpxPlexClient *client, MpxMediaHal *media,
                               const MpxPlexStream *stream);
/* A library item at 720p and 4 Mbps. */
MpxStatus mpx_plex_start_playback(MpxPlexClient *client, MpxMediaHal *media,
                                  const char *rating_key, MpxMediaKind kind,
                                  uint64_t start_ms);
MpxStatus mpx_plex_report_timeline(MpxPlexClient *client,
                                   const char *rating_key, const char *state,
                                   uint64_t position_ms, uint64_t duration_ms);
/* What the server knows of where a title was left, and when. */
MpxStatus mpx_plex_load_view(MpxPlexClient *client, const char *rating_key,
                             MpxPlexView *out);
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
/* The Plex account in a seat's name, or 0 for a plain name. */
uint64_t mpx_plex_seat_account(const char *name);
/* Everybody connected to the open room. The names stay the client's. */
void mpx_plex_ws_seats(const MpxPlexClient *client, const MpxPlexRoom *room,
                       MpxNextSeats *out);
/* Whether somebody in the open room may be watching. Plex's own apps say that they
 * are ready once and never take it back, so one of them always may. */
typedef enum MpxRoomPicture {
  MPX_ROOM_UNKNOWN = 0, /* It has not said yet who is there. */
  MPX_ROOM_SOMEBODY,
  MPX_ROOM_NOBODY /* Every seat has said that it has no picture. */
} MpxRoomPicture;
/* has_picture is for this seat. */
MpxRoomPicture mpx_plex_ws_picture(const MpxPlexClient *client,
                                   bool has_picture);
/* A room this account is in. */
MpxStatus mpx_plex_load_room(MpxPlexClient *client, const char *together_url,
                             const char *room_code, MpxPlexRoom *room);

enum { MPX_PLEX_MAX_TWINS = 4 /* As in MpxGoingOn. */, MPX_PLEX_MAX_INVITED = 32 };
/* The room in which the people of the current one go on, among those listed, and
 * those made twice, which everybody leaves. */
typedef struct MpxPlexNextRoom {
  bool found, known; /* known: somebody made it whom this seat has met. */
  MpxPlexRoom room;
  char twins[MPX_PLEX_MAX_TWINS][MPX_APP_ROOM_CODE_MAX];
  size_t twin_count;
} MpxPlexNextRoom;
void mpx_plex_consider_room(MpxPlexNextRoom *next, const MpxPlexRoom *room,
                            const MpxPlexRoom *current, const char *source_uri,
                            uint64_t account_id);
MpxStatus mpx_plex_find_next_room(MpxPlexClient *client,
                                  const char *together_url,
                                  const MpxPlexRoom *current,
                                  const char *source_uri,
                                  MpxPlexNextRoom *next);
/* Everybody in a room, however many. */
MpxStatus mpx_plex_room_members(MpxPlexClient *client, const char *together_url,
                                const char *room_code, uint64_t *ids,
                                size_t capacity, size_t *count);
MpxStatus mpx_plex_create_room_with(MpxPlexClient *client,
                                    const char *together_url, const char *title,
                                    const char *source_uri,
                                    const uint64_t *users, size_t user_count,
                                    MpxPlexRoom *room);
/* Seats the room's people. The one with account_id is this console. */
void mpx_plex_apply_room_users(const MpxPlexRoom *room, MpxApp *app,
                               const char *local_device_id,
                               uint64_t account_id);
/* Takes this account out of a room for good, whoever made it. The others keep
 * the room, which ends with the last of them. Being out already is no failure. */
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
