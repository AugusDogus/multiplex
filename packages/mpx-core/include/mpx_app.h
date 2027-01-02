#ifndef MPX_APP_H
#define MPX_APP_H

#include "mpx_core.h"
#include "mpx_standstill.h"
#include "mpx_succession.h"
#include "mpx_hal.h"
#include "mpx_hls.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Deterministic zero-malloc console interface (MpxApp), as designed in
 * spec/design/tv.md. This header is the state. Input changes it in
 * mpx_app_tick, mpx_loader.h fills it from Plex, and mpx_app_render draws it.
 * Nothing here touches the network.
 * ============================================================================
 */

enum {
  MPX_APP_KEY_MAX = 32,
  /* In bytes. A Chinese, Japanese or Korean letter takes three. */
  MPX_APP_TITLE_MAX = 112,
  MPX_APP_SUBTITLE_MAX = 112,
  MPX_APP_META_MAX = 144,
  MPX_APP_SUMMARY_MAX = 384,
  MPX_APP_NAME_MAX = 64,
  MPX_APP_PATH_MAX = 128,
  MPX_APP_INFO_ROWS = 128,
  MPX_INFO_VALUE_MAX = 112,
  MPX_APP_CHAPTERS = 400, /* A long book was seen to have 368. */
  MPX_APP_FILTERS = 32,
  MPX_APP_QUALITIES = 5,
  MPX_APP_VALUES = 48, /* As many of a filter's as are loaded at once. */
  /* From here on a track is a book or a mix, and goes on where it was left. */
  MPX_APP_LONG_TRACK_MS = 20 * 60 * 1000,
  /* A longer list is not looked through for its length. */
  MPX_APP_LIST_WALK = 1000,
  MPX_APP_PIN_CODE_MAX = 8,
  MPX_APP_ROOM_CODE_MAX = 64,
  MPX_APP_QUERY_MAX = 96, /* 47 Cyrillic letters, or 31 Georgian ones. */
  MPX_APP_RECENTS = 5,       /* Searches remembered for a profile, */
  MPX_APP_RECENTS_KEPT = 20, /* and for all of them. */
  MPX_APP_BROWSE = 3,        /* Libraries whose categories show before typing, */
  MPX_APP_BROWSE_ITEMS = 6,  /* and how many of each. */
  MPX_APP_MAX_MARKERS = 8,
  MPX_APP_LIBRARIES = 16,
  /* A list keeps a window of its rows: item i lives in slot i % capacity, so a
   * page can arrive in any order and a library of any size costs the same. */
  MPX_APP_SHELF_ITEMS = 18,
  MPX_APP_SHELF_PAGE = 6,
  MPX_APP_GRID_ITEMS = 48,
  MPX_APP_GRID_PAGE = 12,
  MPX_APP_HOME_SHELVES = 10,
  MPX_APP_PAGE_SHELVES = 7,
  MPX_APP_STACK_DEPTH = 8,
  MPX_APP_LETTERS = 96, /* Kana and first characters go past the alphabet. */
  MPX_APP_STREAMS = 24,
  /* As many as fit with the settings in what a console stores under one name. */
  MPX_APP_PICKS = 100,
  MPX_APP_CHANNELS = 192,
  MPX_APP_DVRS = 4,
  MPX_APP_GUIDE_ROWS = 12,
  MPX_APP_GUIDE_PROGRAMS = 10,
  MPX_APP_GUIDE_SPAN_S = 4 * 3600, /* Loaded from the window's left edge. */
  MPX_APP_ROOMS = 6,
  MPX_APP_ROOM_USERS = 8,
  MPX_APP_PEOPLE = 24,
  MPX_APP_PANEL_DEPTH = 4,
  MPX_APP_ART_SLOTS = 40,
  MPX_APP_ART_WANTS = 32,
  MPX_APP_ART_FIRST_ID = 2000, /* Lower IDs belong to the offline catalog. */
  MPX_APP_PHOTO_FIRST_ID = MPX_APP_ART_FIRST_ID + MPX_APP_ART_SLOTS,
  MPX_APP_PHOTO_TILES = 12
};

typedef enum MpxScreen {
  MPX_SCREEN_PIN_AUTH = 0,
  MPX_SCREEN_HOME = 1,
  MPX_SCREEN_DETAIL = 2, /* Movie, episode or show. */
  MPX_SCREEN_PLAYER = 3,
  MPX_SCREEN_ROOM = 4, /* Watch Together lobby. */
  MPX_SCREEN_LIBRARY = 5,
  MPX_SCREEN_LIST = 6, /* A collection, playlist, category or whole hub. */
  MPX_SCREEN_SEASON = 7,
  MPX_SCREEN_SEARCH = 8,
  MPX_SCREEN_GUIDE = 9,
  MPX_SCREEN_LIBRARIES = 10,
  MPX_SCREEN_ALBUM = 11, /* An album or a playlist of songs. */
  MPX_SCREEN_MUSIC = 12, /* The song that plays, large. */
  MPX_SCREEN_REACH = 13, /* Signed in, and the server does not answer. */
  MPX_SCREEN_PHOTO = 14  /* A photo of the grid under it, as large as it goes. */
} MpxScreen;

/* Why Home is not there yet. The sign-in is kept through all of them. */
typedef enum MpxReachWhy {
  MPX_REACH_FIRST = 0, /* The first try is still running. */
  MPX_REACH_NETWORK,   /* Neither the server nor plex.tv answers. */
  MPX_REACH_SERVER,    /* The server does not answer. */
  MPX_REACH_ERROR,     /* It answers, with an error. */
  MPX_REACH_NO_SERVERS, /* plex.tv answers that this account has none. */
  MPX_REACH_UNSAFE,     /* It answers, but not over a secure connection. */
  /* The console's own network, before anything is asked of it. */
  MPX_REACH_NO_ADAPTER, /* It has no adapter, or none that works. */
  MPX_REACH_NO_CABLE,   /* The adapter has no link. */
  MPX_REACH_NO_ADDRESS, /* Nobody gives it an address. */
  MPX_REACH_NO_NETWORK  /* It is not there, and the console does not say why. */
} MpxReachWhy;

typedef struct MpxReach {
  bool waiting; /* Signed in, and the server has yet to answer for the first time. */
  bool nobody;  /* Nobody is signed in, and plex.tv has yet to give a code. */
  MpxReachWhy why;
  /* What failed, in small type: a status of this app, and the number the console,
   * the server or the TLS library gave for it, or 0. */
  MpxStatus status;
  int32_t code;
  bool trying;
  bool again; /* Asked for. The runner tries and clears this. */
  bool profiles; /* plex.tv lists more than one to choose from. */
  uint64_t since_ms, next_ms; /* When it began, and the next try. */
} MpxReach;

/* Which symbols the platform prints on its buttons. */
typedef enum MpxPad {
  MPX_PAD_XBOX = 0,
  MPX_PAD_PLAYSTATION,       /* PS4 and PS5 */
  MPX_PAD_PLAYSTATION_START, /* PS2 and PS3 have no Options button. */
  MPX_PAD_SWITCH,
  MPX_PAD_GAMECUBE,
  MPX_PAD_WII,
  MPX_PAD_DREAMCAST,
  MPX_PAD_WII_SIDEWAYS, /* The Remote on its side, like a NES pad. */
  MPX_PAD_WII_CLASSIC,
  MPX_PAD_XBOX_ORIGINAL,
  MPX_PAD_XBOX_360
} MpxPad;

typedef enum MpxItemType {
  MPX_ITEM_UNKNOWN = 0, /* Only holds its place in a list. */
  MPX_ITEM_MOVIE,
  MPX_ITEM_SHOW,
  MPX_ITEM_SEASON,
  MPX_ITEM_EPISODE,
  MPX_ITEM_CHANNEL,
  MPX_ITEM_ARTIST,
  MPX_ITEM_ALBUM,
  MPX_ITEM_TRACK,
  MPX_ITEM_COLLECTION,
  MPX_ITEM_PLAYLIST,
  MPX_ITEM_CATEGORY,
  MPX_ITEM_PERSON,
  MPX_ITEM_ROOM,
  MPX_ITEM_PHOTO,
  MPX_ITEM_PHOTO_ALBUM
} MpxItemType;

typedef enum MpxTileShape {
  MPX_SHAPE_POSTER = 0,
  MPX_SHAPE_STILL,
  MPX_SHAPE_AVATAR,
  MPX_SHAPE_ALBUM, /* A square cover. */
  MPX_SHAPE_PHOTO,
  MPX_SHAPE_ROW,   /* A line of a list, for songs. */
  MPX_SHAPE_CARD /* A name on a surface, for categories and libraries. */
} MpxTileShape;

typedef enum MpxLoad {
  MPX_LOAD_IDLE = 0,
  MPX_LOAD_WANTED,
  MPX_LOAD_READY,
  MPX_LOAD_FAILED
} MpxLoad;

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

/* Artwork paths starting with '#' name a built-in texture ID. */
typedef struct MpxCatalogItem {
  uint32_t slot; /* Index in its list plus one; 0 is an empty slot. */
  MpxItemType type;
  MpxItemType holds; /* What a collection does, if its server says. */
  MpxMediaKind kind;
  uint32_t duration_ms, view_offset_ms;
  uint32_t season, episode, leaf_count;
  uint8_t progress_pct;
  bool watched;
  bool on_plex; /* plex.tv knows it, so it can go on the Watchlist. */
  char rating_key[MPX_APP_KEY_MAX];
  char parent_key[16], show_key[16]; /* A person's rating_key is what lists the
                                        titles they are in, such as actor=5,
                                        and parent_key the library, or "1,2"
                                        for the libraries. */
  char title[MPX_APP_TITLE_MAX];
  char show_title[MPX_APP_SUBTITLE_MAX];
  char subtitle[MPX_APP_SUBTITLE_MAX]; /* Second line under a tile. */
  char metadata[MPX_APP_META_MAX];     /* Facts line of the title block, */
  char rating[12];                     /* and the badge after it. */
  char summary[MPX_APP_SUMMARY_MAX];
  char thumb[MPX_APP_PATH_MAX], poster[MPX_APP_PATH_MAX], art[MPX_APP_PATH_MAX];
  char logo[MPX_APP_PATH_MAX]; /* The title as its artwork spells it. */
} MpxCatalogItem;

typedef enum MpxListSource {
  MPX_SOURCE_NONE = 0, /* Filled by the interface, never fetched. */
  MPX_SOURCE_SERVER,
  MPX_SOURCE_DISCOVER,  /* The account's watchlist. */
  MPX_SOURCE_FIRST_HUB, /* Rows of the first hub in the answer. */
  MPX_SOURCE_ON_NOW     /* The guide's current programs. */
} MpxListSource;

/* What a list shows is from before, and its answer is still to come. */
typedef enum MpxAgain {
  MPX_AGAIN_NO = 0,
  MPX_AGAIN_SAME, /* The same list, read again in place. */
  MPX_AGAIN_OTHER /* Another sort or filter, which replaces all of it. */
} MpxAgain;

typedef struct MpxList {
  char heading[MPX_APP_SUBTITLE_MAX];
  char path[224]; /* Request path and query, without paging. */
  MpxListSource source;
  MpxItemType assume; /* For rows that do not name their type. */
  MpxTileShape shape;
  MpxLoad load;
  MpxAgain again;
  uint32_t again_at; /* How far MPX_AGAIN_SAME has come. */
  bool numbered; /* Episodes of one season: a badge instead of captions. */
  uint32_t total, focus;
  uint16_t cap, page;
  int32_t scroll_from, scroll_to; /* Pixels on a shelf, rows on a grid. */
  uint64_t scroll_ms, retry_ms;
} MpxList;

typedef struct MpxShelf {
  MpxList list;
  MpxCatalogItem items[MPX_APP_SHELF_ITEMS];
} MpxShelf;

typedef struct MpxGrid {
  MpxList list;
  MpxCatalogItem items[MPX_APP_GRID_ITEMS];
} MpxGrid;

/* The first categories of a library, as the search page shows them. */
typedef struct MpxBrowse {
  uint16_t library;
  MpxList list;
  MpxCatalogItem items[MPX_APP_BROWSE_ITEMS];
} MpxBrowse;

typedef struct MpxRecent {
  uint32_t who; /* Which profile searched for it. */
  char words[MPX_APP_QUERY_MAX];
} MpxRecent;

/* What is known of the titles of an album, a collection or a playlist, from the
 * first up to next. */
typedef struct MpxPlayList {
  uint32_t next;
  uint32_t first; /* The one Play starts, counted from one. 0 is none. */
  uint32_t photo; /* The first photo, which it does in an album of them. */
  bool begun;     /* That one has been begun, */
  bool at_place;  /* and is the chapter a spoken book is at. */
  bool all_songs, all_albums, all_play, all_long;
  uint64_t ms;
} MpxPlayList;

/* The alphabets the search keyboard types. */
typedef enum MpxKeys {
  MPX_KEYS_LATIN = 0,
  MPX_KEYS_CYRILLIC,
  MPX_KEYS_GREEK,
  MPX_KEYS_GEORGIAN,
  MPX_KEYS_ARMENIAN,
  MPX_KEYS_KOREAN,
  MPX_KEYS_COUNT
} MpxKeys;
/* Its keys that are not letters, after any number of those. */
enum {
  MPX_KEY_SPACE = 64,
  MPX_KEY_DELETE,
  MPX_KEY_CLEAR,
  MPX_KEY_ALPHABET, /* Goes on to the next one. */
  MPX_KEY_DONE      /* Under a name being typed. */
};

typedef struct MpxLibrary {
  char key[16], title[MPX_APP_NAME_MAX];
  MpxItemType type; /* MOVIE, SHOW or ARTIST: what a grid of it lists. */
  MpxMediaKind kind;
  bool pinned;
  MpxCjkForm form; /* The language it is kept in, */
  MpxKeys keys;    /* and the alphabet of that. */
  char art[MPX_APP_PATH_MAX];
} MpxLibrary;

typedef enum MpxLibraryTab {
  MPX_TAB_RECOMMENDED = 0,
  MPX_TAB_LIBRARY,
  MPX_TAB_COLLECTIONS,
  MPX_TAB_PLAYLISTS,
  MPX_TAB_CATEGORIES,
  MPX_TAB_COUNT
} MpxLibraryTab;

typedef struct MpxLetter {
  char label[4];
  uint32_t offset;
} MpxLetter;

/* One value of a filter, such as a year. The key is ready for a query. */
typedef struct MpxFilterValue {
  char key[64], title[48];
} MpxFilterValue;

/* Something to narrow a library by. A flag is on or off. */
typedef struct MpxFilter {
  char name[24], title[32], path[72];
  bool flag;
  MpxFilterValue set; /* What it is set to. No key is anything. */
} MpxFilter;

typedef struct MpxStream {
  enum { MPX_STREAM_AUDIO, MPX_STREAM_SUBTITLE } type;
  uint32_t id;
  bool selected;
  char label[MPX_APP_NAME_MAX];
  uint8_t language; /* See mpx_settings.h. 0 is unknown. */
  bool usual;       /* What the file itself starts with. */
  bool forced, hearing_impaired, commentary;
} MpxStream;

typedef enum MpxShowSubtitles {
  MPX_SUBTITLES_PLEX = 0, /* Whatever the server has set for the title. */
  MPX_SUBTITLES_ALWAYS,
  MPX_SUBTITLES_FOREIGN, /* Over a language that is not the viewer's. */
  MPX_SUBTITLES_NEVER,
  MPX_SUBTITLES_MODES
} MpxShowSubtitles;

/* What titles start with. It stays on this console and is never sent to Plex. */
typedef struct MpxSettings {
  uint8_t quality_home, quality_away; /* Of MpxApp.qualities. */
  uint8_t audio, subtitles; /* Languages of mpx_settings.h. 0 leaves it to Plex. */
  uint8_t show;             /* MpxShowSubtitles */
  bool play_one;            /* The next episode waits to be asked for. */
  /* Titles whose tracks were chosen in the player, newest last. */
  uint8_t pick_count;
  uint32_t picks[MPX_APP_PICKS];
} MpxSettings;

/* What only an item's own metadata carries. */
typedef struct MpxDetail {
  MpxLoad load;
  char score[8], director[112], genres[64], picture[32];
  char next[24]; /* The episode that Play starts on a show. */
  char guid[72];
  uint32_t part_id;
  MpxStream streams[MPX_APP_STREAMS];
  size_t stream_count;
  enum {
    MPX_WATCHLIST_UNKNOWN,
    MPX_WATCHLIST_OFF,
    MPX_WATCHLIST_ON
  } watchlist;
  bool watchlist_asked;
  bool watchlist_wanted; /* Pressed before it was known whether it is on it. */
  bool again;            /* It is from before, and is read again in place. */
} MpxDetail;

typedef struct MpxChannel {
  char key[64]; /* Guide key; it also tunes the channel. */
  char title[MPX_APP_NAME_MAX], number[10];
  char thumb[MPX_APP_PATH_MAX]; /* Its logo. */
  uint8_t dvr; /* Index into MpxGuide.dvrs. */
} MpxChannel;

typedef struct MpxDvr {
  char key[16], epg[64], lineup[160];
} MpxDvr;

typedef struct MpxProgram {
  uint32_t begins_s, ends_s; /* Unix time. */
  char title[96], episode[96];
  char summary[240], art[MPX_APP_PATH_MAX];
} MpxProgram;

typedef struct MpxGuideRow {
  uint16_t channel; /* Index plus one; 0 is empty. */
  uint32_t window_s;
  uint64_t retry_ms; /* When to ask again for one that did not load, or 0. */
  uint8_t count;
  MpxProgram programs[MPX_APP_GUIDE_PROGRAMS];
} MpxGuideRow;

typedef struct MpxGuide {
  MpxLoad load;
  MpxDvr dvrs[MPX_APP_DVRS];
  size_t dvr_count;
  MpxChannel channels[MPX_APP_CHANNELS];
  uint16_t channel_count, focus;
  uint32_t window_s; /* Left edge; whole half hours. */
  uint32_t cursor_s; /* The focused time; its program has focus. */
  MpxGuideRow rows[MPX_APP_GUIDE_ROWS];
} MpxGuide;

typedef struct MpxPlexRoomUser {
  uint64_t plex_user_id;
  char username[MPX_DEVICE_ID_MAX];
  char display_name[MPX_APP_NAME_MAX];
} MpxPlexRoomUser;

typedef struct MpxPlexRoom {
  char code[MPX_APP_ROOM_CODE_MAX];
  char title[128];
  char source_uri[256];
  char syncplay_url[256];
  MpxPlexRoomUser users[MPX_APP_ROOM_USERS];
  size_t user_count;
  uint64_t created_by; /* 0 when the server does not say, */
  uint64_t starts_at;  /* and so is this, in seconds. */
} MpxPlexRoom;

typedef struct MpxRoomSeat {
  MpxParticipant participant;
  char display_name[MPX_APP_NAME_MAX];
  bool ready;
} MpxRoomSeat;

/* How a room goes on to its next episode, in a room of its own. */
typedef struct MpxGoingOn {
  MpxLoad load; /* Of item: what follows the episode of the room. */
  MpxCatalogItem item;
  bool asked, opening; /* The room for it is being found or made. */
  bool begun;          /* The loader has worked out whose turn it is. */
  bool ended;          /* This episode has played out, and is closed. */
  bool look;  /* Somebody left, maybe to go on. */
  bool gone;  /* They did, and this viewer was not in the player. */
  bool arriving; /* Everybody comes from the episode before, */
  bool linked;   /* and this console has reached the new room. */
  MpxNextOpening open;
  MpxNextArrival arrival;
  MpxPlexRoom room; /* Found or made so far, if it has a code. */
  char twins[4][MPX_APP_ROOM_CODE_MAX]; /* Made twice, to be left. */
  uint8_t twin_count;
  char left_out[96]; /* Whom Plex did not let this viewer invite. */
  char behind[MPX_APP_ROOM_CODE_MAX]; /* The room before, to be left. */
} MpxGoingOn;

/* A row of a picker filled from the account: profile, server or friend. */
typedef struct MpxPerson {
  uint64_t id;
  char key[64], name[MPX_APP_NAME_MAX];
  char note[16]; /* How much a playlist holds. */
  bool locked, chosen;
} MpxPerson;

typedef enum MpxPanelKind {
  MPX_PANEL_NONE = 0,
  MPX_PANEL_PROFILE,
  MPX_PANEL_PROFILES,
  MPX_PANEL_PROFILE_PIN,
  MPX_PANEL_SERVERS,
  MPX_PANEL_ITEM,
  MPX_PANEL_SUMMARY,
  MPX_PANEL_INFO,
  MPX_PANEL_TRACKS, /* Those a line of Get Info stands for. */
  MPX_PANEL_PLAYLISTS,
  MPX_PANEL_NAME,
  MPX_PANEL_LIBRARY,
  MPX_PANEL_SORT,
  MPX_PANEL_FILTER,
  MPX_PANEL_VALUES,
  MPX_PANEL_CHAPTERS,
  MPX_PANEL_PLAYER,
  MPX_PANEL_QUALITY,
  MPX_PANEL_SPEED,
  MPX_PANEL_SUBTITLES,
  MPX_PANEL_AUDIO,
  MPX_PANEL_PLAYBACK, /* The settings, and the choices of each. */
  MPX_PANEL_QUALITY_HOME,
  MPX_PANEL_QUALITY_AWAY,
  MPX_PANEL_AUDIO_LANGUAGE,
  MPX_PANEL_SUBTITLE_LANGUAGE,
  MPX_PANEL_SHOW_SUBTITLES,
  MPX_PANEL_ABOUT,
  MPX_PANEL_ROOM, /* Who watches along, from the player. */
  MPX_PANEL_INVITE
} MpxPanelKind;

typedef struct MpxChapter {
  uint32_t start_ms;
  char title[48], thumb[80];
} MpxChapter;

/* A line of Get Info. Without a label it is a heading. */
typedef struct MpxInfoRow {
  char label[16], value[MPX_INFO_VALUE_MAX];
  uint8_t tracks; /* It stands for so many tracks, which come right after it, */
  bool folded;    /* and this is one of those. */
} MpxInfoRow;

typedef struct MpxPanelLevel {
  MpxPanelKind kind;
  uint8_t focus, scroll;
  uint32_t at; /* The focused value of a filter, which can have thousands. */
} MpxPanelLevel;

/* Work the interface asks the loader for. The control that asked shows a
 * spinner until it is done, and one is in flight at a time. */
typedef enum MpxRequestKind {
  MPX_REQUEST_NONE = 0,
  MPX_REQUEST_HISTORY,
  MPX_REQUEST_WATCHLIST,
  MPX_REQUEST_PIN_LIBRARY,
  MPX_REQUEST_PLAY, /* Find what a show or season would play, then play it. */
  MPX_REQUEST_TUNE,
  MPX_REQUEST_OPEN_WATCHLISTED,
  MPX_REQUEST_ROOM,      /* Find or make the room for an item. */
  MPX_REQUEST_ROOM_ITEM, /* Load the item of a listed room. */
  MPX_REQUEST_LEAVE_ROOM, /* One of the list, by its code in key. */
  MPX_REQUEST_STREAM,    /* Save an audio or subtitle choice. */
  MPX_REQUEST_PLAYLISTS, /* Those a title can go in, into people. */
  MPX_REQUEST_PLAYLIST_ADD,    /* To people[index]. */
  MPX_REQUEST_PLAYLIST_CREATE, /* Named panel_name, with the title in it. */
  MPX_REQUEST_PLAYLIST_DELETE,
  MPX_REQUEST_VALUES, /* Of panel_filter, from index on. */
  MPX_REQUEST_INFO,      /* What an item's files are made of. */
  MPX_REQUEST_PROFILES,
  MPX_REQUEST_SWITCH_PROFILE,
  MPX_REQUEST_SERVERS,
  MPX_REQUEST_SWITCH_SERVER,
  MPX_REQUEST_FRIENDS,
  MPX_REQUEST_INVITE,
  MPX_REQUEST_SIGN_OUT
} MpxRequestKind;

typedef struct MpxRequest {
  MpxRequestKind kind;
  bool shown; /* The spinner has been on screen, so it may block now. */
  MpxHistoryAction history;
  bool on, in_room;
  uint32_t index;
  /* MPX_REQUEST_PLAY: only an episode after this one will do. 0 is any. */
  uint32_t after_season, after_episode;
  MpxItemType list; /* And if key is a list of that type, its first title. */
  char key[64], pin[8];
} MpxRequest;

/* Where Back returns to, exactly. */
typedef struct MpxPageRef {
  MpxScreen screen;
  uint8_t row, tab;
  uint16_t library;
  uint32_t col;
  char list_path[224], list_heading[MPX_APP_SUBTITLE_MAX];
  MpxItemType list_type;
  MpxCatalogItem item;
  uint32_t person_without;
} MpxPageRef;

typedef enum MpxHud {
  MPX_HUD_HIDDEN = 0,
  MPX_HUD_BAR,     /* The scrubber has focus. */
  MPX_HUD_BUTTONS, /* Subtitles, people and settings. */
  MPX_HUD_EPISODES,
  MPX_HUD_CHAPTERS
} MpxHud;

/* Why a title stopped, for as long as the player asks what to do about it. */
typedef enum MpxPlayerFailure {
  MPX_FAILURE_NONE = 0,
  MPX_FAILURE_LINK,   /* The server cannot be reached. */
  MPX_FAILURE_SERVER, /* It would not send the stream, */
  MPX_FAILURE_PICTURE /* or sent one this console cannot play. */
} MpxPlayerFailure;

typedef struct MpxArtSlot {
  uint32_t hash; /* 0 is empty. */
  uint32_t rgb;  /* Average color, 0xRRGGBB00. */
  uint64_t used_frame, ready_ms;
  uint16_t w, h; /* A logo's own size, which is within what was asked. */
  bool ready;
  bool dark;  /* Too dark to read on our pages. */
  bool clear; /* It has a clear background. */
} MpxArtSlot;

typedef enum MpxArtForm {
  MPX_ART_FILLS = 0, /* Cut to exactly that size. */
  MPX_ART_BLURRED,   /* The same, as a soft wash of its colors. */
  MPX_ART_TITLE,     /* A title's logo: whole, within that size, on a clear
                      * background, and refused when it is dark. */
  MPX_ART_CHANNEL    /* A channel's, which may be dark and may be opaque. */
} MpxArtForm;

typedef struct MpxArtWant {
  uint32_t hash;
  uint16_t w, h;
  MpxArtForm form;
  char path[MPX_APP_PATH_MAX];
} MpxArtWant;

/* The photo on screen. No SD console holds one as a single texture, and none has
 * the memory to decode a large one at once, so it comes in rows of tiles, whose
 * textures count up from MPX_APP_PHOTO_FIRST_ID. */
typedef struct MpxPhoto {
  char path[MPX_APP_PATH_MAX];
  MpxLoad load;
  uint16_t w, h, tile_w, tile_h;
  uint8_t tiles;        /* Uploaded, whether or not it is still shown. */
  uint64_t asked_frame; /* Since when no frame draws the one before. */
  uint64_t caption_ms;  /* Until when its name shows. */
  int8_t way;           /* Which way the last step went. */
} MpxPhoto;

/* What a finger can reach: recorded while drawing, topmost last. */
typedef enum MpxTouchKind {
  MPX_TOUCH_PRESS,  /* Only presses. */
  MPX_TOUCH_CELL,   /* A button in a row of the page. */
  MPX_TOUCH_TILE,   /* An item of a shelf or grid. */
  MPX_TOUCH_TAB,    /* col tabs to the left (below 0) or right. */
  MPX_TOUCH_RAIL,   /* Opens the menu. */
  MPX_TOUCH_KEY,    /* A key of the search keyboard. */
  MPX_TOUCH_MENU,   /* A row of the menu. */
  MPX_TOUCH_PANEL,  /* A row or key of the side panel. */
  MPX_TOUCH_LETTER, /* Where a letter starts in the grid. */
  MPX_TOUCH_GUIDE,  /* A channel, and a time on it. */
  MPX_TOUCH_HUD,    /* A row of the player's controls. */
  MPX_TOUCH_PROMPT, /* A button of a card. */
  MPX_TOUCH_SEEK,   /* The player's track: how far along is the time. */
  MPX_TOUCH_SONG    /* The bar that says what plays. */
} MpxTouchKind;

typedef struct MpxTouchTarget {
  MpxRect rect;
  MpxTouchKind kind;
  uint32_t press;   /* Buttons a tap presses once focus is here. */
  int16_t row, col; /* Below 0 leaves the page's row or column alone. */
  uint32_t index, time_s;
  MpxList *list;
} MpxTouchTarget;

enum { MPX_APP_TOUCH_TARGETS = 96 };

typedef struct MpxTouchState {
  MpxTouchTarget targets[MPX_APP_TOUCH_TARGETS];
  size_t count;
  int16_t floor; /* Where the hints begin. A tile reaching past it is cut. */
  /* The finger now on the screen. from is where its next step counts from. */
  bool down, moved, held;
  int16_t x, y, from_x, from_y;
  uint64_t down_ms;
  /* What it did since the last tick. */
  uint32_t steps;
  enum { MPX_TAP_NONE, MPX_TAP_SHORT, MPX_TAP_LONG } tap;
  int16_t tap_x, tap_y;
} MpxTouchState;

/* What a remote points at. It takes a deliberate move to show it, and a
 * direction on the pad hides it again. Focus follows only while it moves. */
typedef struct MpxPointer {
  bool shown;
  int16_t x, y;
  bool on_focus;          /* What it last moved onto took focus. */
  bool tracked;           /* from is known. */
  int16_t from_x, from_y; /* What its next move counts from. */
  uint64_t moved_ms, seen_ms;
  uint32_t edge; /* The direction it rests at the edge of, and its next step. */
  uint64_t edge_ms;
  uint16_t panel_first, guide_first; /* Lists do not slide away under it. */
} MpxPointer;

/* What the server is asked to convert a video to. */
typedef struct MpxQuality {
  uint32_t kbps;
  uint16_t w, h;
} MpxQuality;

/* What was on the pages seen last, so that one opened again is there at once and
 * only brought up to date. The runner gives it as much room as the console has. */
typedef struct MpxKnownRows {
  uint32_t key; /* 0 is empty. */
  uint32_t count, total;
  uint64_t used;
  MpxCatalogItem rows[MPX_APP_GRID_PAGE];
} MpxKnownRows;
typedef struct MpxKnownShelf {
  MpxTileShape shape;
  char heading[MPX_APP_SUBTITLE_MAX], path[224];
} MpxKnownShelf;
typedef struct MpxKnownPage {
  uint32_t key;
  uint64_t used;
  MpxCatalogItem item; /* Of a title's page, */
  MpxDetail detail;
  MpxShelf cast;
  size_t shelf_count; /* or what a library recommends. */
  MpxKnownShelf shelves[MPX_APP_PAGE_SHELVES];
} MpxKnownPage;
typedef struct MpxKnownLibrary {
  uint32_t key;
  uint8_t tab_mask;
  size_t letter_count;
  MpxLetter letters[MPX_APP_LETTERS];
} MpxKnownLibrary;
typedef struct MpxKnown {
  MpxKnownRows *rows;
  MpxKnownPage *pages;
  size_t row_cap, page_cap;
  uint64_t clock;
  MpxKnownLibrary libraries[MPX_APP_LIBRARIES];
} MpxKnown;

typedef struct MpxAppConfig {
  const char *platform_name;
  const char *local_device_id;
  MpxTier tier;
  uint64_t mem_budget_bytes;
  MpxPad pad;
  bool wide; /* An SD console on a 16:9 TV. */
} MpxAppConfig;

typedef struct MpxApp {
  char platform_name[MPX_PLATFORM_NAME_MAX];
  MpxTier tier;
  bool wide; /* See mpx_layout_wide(). */
  MpxPad pad;
  bool system_dims; /* The console does it for pages that stand still. */
  /* When the viewer last did anything, or a film last played. */
  uint64_t used_ms;
  bool waking;            /* The press that woke the page has not ended. */
  int16_t idle_x, idle_y; /* Where the remote pointed then. */
  MpxScreen screen, prev_screen;
  uint64_t now_ms;
  /* Unix time at now_ms == 0, from the server's Date header; 0 is unknown. */
  int64_t unix_origin_s;
  int32_t utc_offset_min;
  uint64_t repeat_ms; /* When a held direction moves again. */
  uint64_t held_since_ms;
  uint32_t held;  /* Buttons down now. */
  bool repeating; /* This tick's direction is held, not pressed. */
  MpxTouchState touch;
  MpxPointer pointer;

  /* PIN sign-in */
  char pin_code[MPX_APP_PIN_CODE_MAX];
  bool new_code; /* Asked for. The runner gets it and clears this. */
  bool authenticated;
  MpxReach reach;
  /* The same for a page inside the app: why is FIRST while the server answers. */
  MpxReach gone;
  char profile_name[MPX_APP_NAME_MAX], server_name[MPX_APP_NAME_MAX];
  bool server_local;    /* It is on this console's own network. */
  uint32_t server_hash; /* Of its machine identifier. */

  MpxSettings settings;
  bool settings_changed; /* The runner stores them and clears this. */
  uint8_t language;      /* The console's own, or 0 when it does not say. */

  /* True only after mpx_app_seed_demo, for pictures and tests without a server. */
  bool is_demo_mode;

  /* Page stack, menu and side panel */
  MpxPageRef stack[MPX_APP_STACK_DEPTH];
  uint8_t stack_depth;
  bool menu_open;
  uint8_t menu_focus;
  MpxPanelLevel panel[MPX_APP_PANEL_DEPTH];
  uint8_t panel_depth;
  uint64_t panel_ms;
  MpxCatalogItem panel_item;
  bool panel_on_page; /* Its own page shows it, with buttons for most. */
  MpxInfoRow info[MPX_APP_INFO_ROWS];
  size_t info_count;
  size_t info_open; /* The line whose tracks are listed. */
  bool info_end; /* The last row has been drawn. */
  size_t info_shown; /* Up to which they are on screen. */
  uint16_t panel_library;
  uint32_t panel_person;
  char panel_pin[8];
  char panel_name[MPX_APP_NAME_MAX]; /* Of a playlist being made. */
  uint8_t panel_filter; /* Whose values are listed. */
  char panel_failed[224]; /* Why what it lists did not load. */
  bool panel_sure; /* Pressed once: the next press deletes, or signs out. */
  MpxPerson people[MPX_APP_PEOPLE];
  size_t people_count;
  MpxRequest request;
  char message[224]; /* What went wrong, until message_ms. */
  uint64_t message_ms;

  /* Focus inside the current page. row counts from the top; col is for rows
   * that are not lists, such as buttons and chips. */
  uint8_t row;
  uint8_t col;
  uint32_t restore_col; /* Focus of a shelf that is still being built. */

  /* Libraries and Home */
  MpxLibrary libraries[MPX_APP_LIBRARIES];
  size_t library_count;
  bool has_live_tv;
  bool live_late; /* Found out while the rail was on screen, which waits with it. */
  bool menu_changed; /* Either was loaded. The runner stores them and clears this. */
  MpxLoad libraries_load, home_load;
  MpxShelf home[MPX_APP_HOME_SHELVES];
  size_t home_count;
  uint8_t home_row;
  /* Its top is complete. Until then it takes shape, whatever has come. */
  bool home_shown;
  bool home_pushed;  /* A row came in over the first, where focus stayed. */
  bool home_changed; /* The runner stores what is at its top and clears this. */
  uint64_t home_refresh_ms;
  bool home_stale; /* Something was watched since Continue Watching loaded. */
  MpxPlexRoom rooms[MPX_APP_ROOMS];
  size_t room_total;

  /* The open library, and the shelves of whichever page is showing. */
  uint16_t library;
  uint8_t tab;
  uint8_t tab_mask; /* Tabs that have content; bit per MpxLibraryTab. */
  MpxLoad tabs_load, letters_load, filters_load;
  bool letters_due; /* For the list that grid.list.again waits for. */
  uint8_t chip;     /* Which of its two buttons asked for that. */
  uint8_t sort;
  MpxFilter filters[MPX_APP_FILTERS];
  size_t filter_count;
  MpxFilterValue values[MPX_APP_VALUES]; /* From value_first on. */
  uint32_t value_first, value_count, value_total;
  bool sort_back; /* The other way round than each sort usually goes. */
  MpxLetter letters[MPX_APP_LETTERS];
  size_t letter_count;
  MpxShelf shelves[MPX_APP_PAGE_SHELVES];
  size_t shelf_count;
  uint64_t shelf_ms; /* When focus went to another shelf, */
  int8_t shelf_way;  /* and whether that was under or above it. */
  MpxLoad shelves_load;
  bool shelves_again; /* Which there are is from before. */
  MpxGrid grid;
  struct {
    MpxPlayList is; /* What the page says of the grid's list. */
    MpxLoad load;
    bool stale;    /* It is to be looked through, again if it was ready. */
    uint32_t turn; /* Changes with that. */
  } play_list;

  /* Movie, episode, show and season pages */
  MpxCatalogItem item;
  MpxDetail detail;
  /* Listings that turned out to have nothing with the person whose page it is, a
   * bit each. */
  uint32_t person_without;

  /* Search */
  char query[MPX_APP_QUERY_MAX];
  uint8_t key_index;
  /* The keyboard's alphabet, and the one that comes after Latin. Once chosen by
   * hand it stays for as long as the app runs. One that has been typed in leads
   * back to Latin, others on to the next. */
  MpxKeys keys, keys_offered;
  bool keys_chosen, keys_used;
  bool composing; /* More letters may go into the last Korean syllable. */
  uint64_t search_due_ms;
  /* What shows before anything is typed. */
  MpxRecent recents[MPX_APP_RECENTS_KEPT]; /* Newest first. */
  uint8_t recent_count;
  bool recents_changed; /* The runner stores them and clears this. */
  MpxBrowse browse[MPX_APP_BROWSE];
  uint8_t browse_count;
  MpxLoad browse_load; /* IDLE until it follows from the libraries. */
  int16_t search_from, search_to; /* How far it is scrolled, in pixels. */
  uint64_t search_ms;

  MpxGuide guide;

  /* Artwork: the page asks while drawing, the runner uploads. */
  MpxArtSlot art[MPX_APP_ART_SLOTS];
  MpxArtWant wants[MPX_APP_ART_WANTS];
  size_t want_count;
  MpxPhoto photo;
  char ambient[MPX_APP_PATH_MAX], ambient_next[MPX_APP_PATH_MAX];
  char ambient_last[MPX_APP_PATH_MAX];
  uint64_t ambient_next_ms, ambient_ms;
  bool page_opened; /* Since the last frame, so the backdrop is its own. */

  /* Player: a copy of the title, so browsing data can change under it. */
  MpxCatalogItem playing;
  /* Music plays on behind the pages, with the player's own clock and state. The
   * song is one of the list it was chosen in, which plays on from there. */
  bool music_on;
  MpxShelf songs; /* list.focus is the one that plays. */
  bool on_song;   /* The bar with its name has focus. */
  char stream_path[96]; /* A tuned live session; empty for library items. */
  uint16_t live_channel; /* The channel it is, as an index plus one. */
  MpxMediaKind player_kind;
  uint64_t player_pos_ms, player_dur_ms;
  bool player_paused, player_in_room, player_reopen;
  bool player_waiting; /* For a picture: opening, after a seek, or stalled. */
  bool player_late;    /* The next segment is, so far only a little. */
  bool player_seek; /* player_pos_ms was changed by the viewer this tick. */
  /* Skips add up here and seek once, shortly after the last press. */
  bool scrubbing;
  uint64_t scrub_ms, scrub_due_ms;
  uint64_t shoulder_ms; /* How long L1 or R1 has been down. */
  uint64_t trigger_ms; /* How long a trigger has been scrubbing. */
  /* A channel, on the player's clock: the oldest moment the server has, the
   * nearest to live playback can go, and how far behind the broadcast it is. */
  uint64_t live_oldest_ms, live_edge_ms, live_behind_ms;
  MpxPlayerFailure player_failed;
  bool player_goes_on; /* The runner tries again by itself. */
  uint64_t failed_ms; /* When, in a lobby, which tries again a while later. */
  uint8_t prompt_col; /* The focused button of a card. */
  bool stay; /* Up Next was called off for this title. */
  MpxHud hud;
  uint64_t hud_until_ms;
  MpxQuality qualities[MPX_APP_QUALITIES]; /* Best first. */
  char quality_labels[MPX_APP_QUALITIES][40];
  uint8_t quality_count, quality;
  /* Of mpx_app_speed_at. A film's goes back to normal when the player closes,
   * and long tracks keep theirs for as long as the app runs. */
  uint8_t film_speed, book_speed;
  bool burn_subtitles;
  MpxShelf episodes; /* The playing episode's season. */
  MpxMarker markers[MPX_APP_MAX_MARKERS];
  size_t marker_count;
  MpxChapter chapters[MPX_APP_CHAPTERS];
  size_t chapter_count;
  MpxShelf chapter_row; /* Those around the focused one, as tiles. */

  /* Watch Together (SyncPlay 1.6.4). in_room lasts from the lobby to the
   * player and back until the viewer leaves. */
  bool in_room, room_host;
  bool room_away; /* Stepped back to the lobby while the room plays on. */
  uint64_t room_from_ms; /* Where Start begins a room made in the player. */
  MpxPlexRoom room;
  char room_code[MPX_APP_ROOM_CODE_MAX];
  MpxSyncState sync;
  MpxStandstill standstill; /* Whether anybody in the room has a picture. */
  int32_t last_drift_ms;
  bool sync_ok, room_linked;
  MpxRoomSeat seats[MPX_APP_ROOM_USERS];
  size_t seat_count, local_seat_index;
  MpxGoingOn next;

  MpxKnown known;

  MpxPerfFrame perf;
} MpxApp;

/* Starts signed out and empty. */
MpxStatus mpx_app_init(MpxApp *app, const MpxAppConfig *cfg, uint64_t now_ms);

/* Fills in the offline catalog for host-sim and for a server that cannot be
 * reached. Nothing in it can play. */
MpxStatus mpx_app_seed_demo(MpxApp *app);

MpxStatus mpx_app_tick(MpxApp *app, const MpxInputState *input,
                       uint64_t now_ms);

/* Goes straight to a page, keeping no way back except to Home. */
MpxStatus mpx_app_set_screen(MpxApp *app, MpxScreen screen);

MpxSyncOutcome mpx_app_apply_remote_sync(MpxApp *app, const MpxSyncEvent *evt);

/* Follows the finger while a request holds up mpx_app_tick, which then does
 * what it asked for. */
void mpx_app_touch(MpxApp *app, const MpxInputState *input, uint64_t now_ms);
MpxStatus mpx_app_render(MpxApp *app, MpxDrawList *out_list,
                         uint32_t frame_time_us);
MpxStatus mpx_app_format_perf_json(const MpxApp *app, char *out_buf,
                                   size_t out_cap, size_t *out_written);

/* The item the title block describes, or NULL while it is still loading. */
const MpxCatalogItem *mpx_app_focused_item(const MpxApp *app);

/* Applies a finished history change to every copy of the item on screen and
 * keeps focus on the nearest neighbour when a row disappears. */
void mpx_app_apply_history(MpxApp *app, const char *key,
                           MpxHistoryAction action);

/* Where playback stopped, until the server's copy is read again. */
/* A playlist that was deleted leaves the grid. */
void mpx_app_drop_playlist(MpxApp *app, const char *key);
/* Shelf index of a person's page has nothing: it goes, and what else there is to
 * look through follows after the last one. */
void mpx_nav_drop_person_shelf(MpxApp *app, size_t index);
void mpx_app_apply_progress(MpxApp *app, const char *key, uint64_t at_ms);

/* How many bytes of the query to search for: all but a Korean letter that is not a
 * syllable yet. */
size_t mpx_app_query_len(const MpxApp *app);

/* The row of the search page that app->browse[at] is. */
size_t mpx_search_row(const MpxApp *app, size_t at);

/* Opens an item's page, or plays it if it has none. */
void mpx_app_open_item(MpxApp *app, const MpxCatalogItem *item);
/* Forgets what pages showed before: another server or profile is next. */
void mpx_known_forget(MpxApp *app);
/* How many shelves of Home may be shown. */
size_t mpx_app_home_rows(const MpxApp *app);
/* The libraries as the server lists them now. Every page keeps its own. */
void mpx_app_put_libraries(MpxApp *app, const MpxLibrary *libraries, size_t count);
/* The server has answered at last. What the viewer opened meanwhile stays open. */
void mpx_app_reached(MpxApp *app);
/* Opens the library item a watchlist entry was found as. */
void mpx_app_open_found(MpxApp *app, const MpxCatalogItem *item);
/* Plays a library item now. from_ms UINT32_MAX resumes. */
void mpx_app_play(MpxApp *app, const MpxCatalogItem *item, uint32_t from_ms);
/* Plays what follows by itself, in the quality of what was playing. */
void mpx_app_play_on(MpxApp *app, const MpxCatalogItem *item);
/* Takes in the next title of a list. */
void mpx_play_list_add(MpxPlayList *list, const MpxCatalogItem *item);
/* What Play starts will not change with what comes after, unless a spoken book
 * lies further down among films or songs. */
bool mpx_play_list_settled(const MpxPlayList *list);
/* "2 items · 18m", or only "31h 18m" for a spoken book. */
void mpx_play_list_text(const MpxPlayList *list, uint32_t total, char *out,
                        size_t cap);
/* What lists the titles of item. False if it is no list. */
bool mpx_play_list_path(const MpxCatalogItem *item, char *path, size_t cap);
/* Whether the open page waits to have its list looked through, and the result. */
bool mpx_play_list_wants(const MpxApp *app);
void mpx_play_list_put(MpxApp *app, const MpxPlayList *is);
/* Plays a song at a place of a listing, and those after it. */
void mpx_app_play_listed(MpxApp *app, const char *path, uint32_t total,
                         uint32_t index, const MpxCatalogItem *song);
/* Plays the songs of a list from this one on. */
void mpx_app_play_songs(MpxApp *app, const MpxList *list,
                        const MpxCatalogItem *items, uint32_t index);
/* The next song, or with by -1 the one before. Past the last the music ends. */
void mpx_app_step_song(MpxApp *app, int by);
void mpx_app_pause_song(MpxApp *app);
/* Songs around the one that plays that still have to be asked for. */
void mpx_app_song_window(const MpxApp *app, uint32_t *from, uint32_t *count);
/* Whether a server that is told a title stopped there counts it as watched and
 * forgets the place, for the interface to show at once. A server was seen to keep
 * the place in a track until past 98 in 100. Nobody clears one it still has. */
bool mpx_app_finished(MpxMediaKind kind, uint64_t at_ms, uint64_t of_ms);
/* What plays, or waits to: a video on its page, or music behind any other. */
bool mpx_app_playing(const MpxApp *app);
/* Opens the lobby for an item. The loader finds or makes its room. */
void mpx_app_open_room(MpxApp *app, const MpxCatalogItem *item,
                       const MpxPlexRoom *known);
void mpx_app_leave_room(MpxApp *app);
/* Takes this viewer, and whoever is offered the same, to the next episode of
 * the room. asked: they pressed it, and need not wait for their turn. */
void mpx_app_go_on(MpxApp *app, bool asked);
/* The room for it is there. Its player opens, and the old room is left. */
void mpx_app_enter_next(MpxApp *app, const MpxPlexRoom *room);
/* It could not be opened. The old room still works. */
void mpx_app_stay(MpxApp *app);
/* Whether whoever goes on now takes this viewer along. */
bool mpx_app_is_offered_next(const MpxApp *app);
/* Whether the room has played this title to its end. */
bool mpx_app_room_is_over(const MpxApp *app);
/* Finds the room again after its link was lost. */
void mpx_app_rejoin_room(MpxApp *app);
/* A finished title goes back to the page or lobby it was started from. */
void mpx_app_stop_player(MpxApp *app);
/* At the end of an episode the next one plays; otherwise as above. */
void mpx_app_finish_player(MpxApp *app);
/* Playback cannot go on. The player stays, to try again. */
void mpx_app_fail_player(MpxApp *app, MpxPlayerFailure why);
/* Tunes a channel anew, joins a room where it is, or goes on from the place. */
void mpx_app_retry_player(MpxApp *app);
void mpx_app_say(MpxApp *app, const char *message);
/* Changes when what the page has to load does. Moving focus keeps it. */
uint32_t mpx_app_page_key(const MpxApp *app);
/* How far behind live a channel plays, or 0 while it is as near as it gets. */
uint64_t mpx_app_live_lag_ms(const MpxApp *app);
/* How far into its program a channel is, and how long that lasts. Without a
 * guide these stay as they are. */
void mpx_app_live_times(const MpxApp *app, uint64_t *into_ms,
                        uint64_t *length_ms);
/* Unix time in seconds, or 0 when no server has said. */
uint32_t mpx_app_unix_s(const MpxApp *app);

/* The number a library request names a type by. */
unsigned mpx_item_type_number(MpxItemType type);

/* Lists */
void mpx_list_init(MpxList *list, MpxCatalogItem *items, uint16_t cap,
                   uint16_t page, MpxTileShape shape, const char *heading);
const MpxCatalogItem *mpx_list_at(const MpxList *list,
                                  const MpxCatalogItem *items, uint32_t index);
void mpx_list_put(MpxList *list, MpxCatalogItem *items, uint32_t index,
                  const MpxCatalogItem *item);
/* Takes a row out, and moves focus to what took its place. */
void mpx_list_drop(MpxList *list, MpxCatalogItem *items, uint32_t index);
/* First index in [from, from + count) with no row loaded, or total. */
uint32_t mpx_list_missing(const MpxList *list, const MpxCatalogItem *items,
                          uint32_t from, uint32_t count);
/* The rows a page shows, plus a little ahead. */
void mpx_app_shelf_window(const MpxApp *app, const MpxList *list,
                          uint32_t *from, uint32_t *count);
void mpx_app_grid_window(const MpxApp *app, uint32_t *from, uint32_t *count);

/* A channel's listings if they cover the guide's window, else NULL. */
const MpxGuideRow *mpx_guide_row(const MpxApp *app, uint16_t channel);
/* What the channel playing has on now, or NULL when the guide does not say. */
const MpxProgram *mpx_guide_on_air(const MpxApp *app);
/* Channels the guide shows around the focused one. */
enum { MPX_APP_GUIDE_SHOWN = 8 };

/* The library is narrowed by something. */
bool mpx_app_filtered(const MpxApp *app);
/* What the pages are laid out in, for the TV they are on. */
MpxLayoutMetrics mpx_app_layout(const MpxApp *app);
/* The server stopped answering before the open page had anything to show, so that is
 * what it says, with Try Again. */
bool mpx_app_gone(const MpxApp *app);

/* Artwork slots. The texture ID is MPX_APP_ART_FIRST_ID plus the slot. */
size_t mpx_app_art_slots(MpxTier tier);
void mpx_app_art_reset(MpxApp *app);

/* A side panel row, for the runner and tests. */
size_t mpx_app_panel_labels(const MpxApp *app, const char **labels, size_t cap);

/* Transcode limits of the chosen quality. */
MpxQuality mpx_app_quality(const MpxApp *app);
/* What this console can play, best first, instead of what its tier usually can.
 * Starts with the best. */
void mpx_app_set_qualities(MpxApp *app, const MpxQuality *qualities,
                           size_t count);
/* How fast what plays may be played, and is. Everyone in a room plays at one
 * speed, a channel has no other, and a song is not a book. */
typedef struct MpxSpeed {
  const char *label;
  int32_t rate_milli;
} MpxSpeed;
enum { MPX_APP_SPEEDS = 7, MPX_APP_SPEED_NORMAL = 2 };
MpxSpeed mpx_app_speed_at(size_t index);
bool mpx_app_has_speeds(const MpxApp *app);
size_t mpx_app_speed(const MpxApp *app);
void mpx_app_set_speed(MpxApp *app, size_t index);

/* Cross-client formatting (spec/conformance/parity.contract.json). */
size_t mpx_format_episode_code(uint32_t season, uint32_t episode, char *out,
                               size_t out_cap);
size_t mpx_format_duration(uint64_t duration_ms, char *out, size_t out_cap);
size_t mpx_format_remaining_time(uint64_t duration_ms, uint64_t view_offset_ms,
                                 char *out, size_t out_cap);
size_t mpx_format_item_count(size_t count, char *out, size_t out_cap);
/* "H:MM:SS", or "M:SS" under an hour. */
size_t mpx_format_clock(uint64_t ms, char *out, size_t out_cap);
/* "8:30 PM" at an offset from UTC. */
size_t mpx_format_time(uint32_t unix_s, int32_t utc_offset_min, char *out,
                       size_t out_cap);
/* Copies, truncating between characters rather than inside one. */
void mpx_copy_text(char *dst, size_t cap, const char *src);
/* Appends " · segment" unless either side is empty. */
void mpx_join_text(char *dst, size_t cap, const char *segment);

#ifdef __cplusplus
}
#endif

#endif /* MPX_APP_H */
