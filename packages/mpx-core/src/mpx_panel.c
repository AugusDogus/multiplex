#include "mpx_recall.h"
#include "mpx_settings.h"
#include "mpx_ui.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* The side panel: options, pickers, long summaries and player settings. Each
 * level is a list of rows. Choosing one either acts or opens the next level. */

typedef enum RowAction {
  ROW_NONE,
  ROW_OPEN,
  ROW_PLAY,
  ROW_RESTART,
  ROW_ROOM,
  ROW_LEAVE_ROOM,
  ROW_HISTORY,
  ROW_SHOW,
  ROW_DETAILS,
  ROW_NEW_PLAYLIST,
  ROW_PLAYLIST,
  ROW_DELETE_PLAYLIST,
  ROW_SEASON,
  ROW_PIN,
  ROW_SORT,
  ROW_FILTER,
  ROW_VALUES,
  ROW_QUALITY,
  ROW_SPEED,
  ROW_AUTO_PLAY,
  ROW_SETTING,
  ROW_STREAM,
  ROW_PERSON,
  ROW_DIGIT,
  ROW_SIGN_OUT
} RowAction;

typedef struct Row {
  const char *label, *value;
  const char *icon; /* Every row of a panel has one, or none has. */
  RowAction action;
  uint32_t arg;
  bool checked, locked;
  const char *heading; /* Over this row and those after it, or NULL. */
  bool under;          /* Its value has a line of its own, except on SD. */
} Row;

enum { ROWS_MAX = MPX_LANGUAGES + 1 }; /* The filters are fewer. */

static const char *const sort_labels[] = {"Title", "Date Added", "Year",
                                          "Rating"};
static const char *const sort_ways[][2] = {{"A to Z", "Z to A"},
                                           {"Highest First", "Lowest First"}};

MpxPanelKind mpx_panel_top(const MpxApp *app) {
  return app->panel_depth > 0u ? app->panel[app->panel_depth - 1u].kind
                               : MPX_PANEL_NONE;
}

static const char *stream_label(const MpxApp *app, int type) {
  for (size_t i = 0u; i < app->detail.stream_count; ++i)
    if ((int)app->detail.streams[i].type == type &&
        app->detail.streams[i].selected)
      return app->detail.streams[i].label;
  return type == MPX_STREAM_SUBTITLE ? "Off" : "Default";
}

static size_t streams_of(const MpxApp *app, int type) {
  size_t n = 0u;
  for (size_t i = 0u; i < app->detail.stream_count; ++i)
    n += (int)app->detail.streams[i].type == type;
  return n;
}

static void add(Row *rows, size_t *n, Row row) {
  if (*n < ROWS_MAX)
    rows[(*n)++] = row;
}

static void item_rows(const MpxApp *app, const MpxCatalogItem *item, bool page,
                      Row *rows, size_t *n) {
  const bool plays =
      item->type == MPX_ITEM_MOVIE || item->type == MPX_ITEM_EPISODE;
  const bool titled = plays || item->type == MPX_ITEM_SHOW ||
                      item->type == MPX_ITEM_SEASON;
  const bool music = item->kind == MPX_MEDIA_MUSIC;
  const bool song = item->type == MPX_ITEM_TRACK;
  /* A page has buttons for the most common of these. */
  const bool list =
      item->type == MPX_ITEM_COLLECTION || item->type == MPX_ITEM_PLAYLIST;
  if (item->type == MPX_ITEM_ROOM) {
    add(rows, n, (Row){.label = "Join",
                       .icon = MPX_ICON_PLAY,
                       .action = ROW_DETAILS});
    add(rows, n, (Row){.label = "Leave Room",
                       .icon = MPX_ICON_LEAVE,
                       .action = ROW_LEAVE_ROOM});
    return;
  }
  if ((titled || music || list) && mpx_play_list_plays(app, item) && !page)
    add(rows, n, (Row){.label = mpx_item_started(item) ? "Resume" : "Play",
                       .icon = MPX_ICON_PLAY,
                       .action = ROW_PLAY});
  if (!page && !song)
    add(rows, n, (Row){.label = "Details",
                       .icon = MPX_ICON_INFO,
                       .action = ROW_DETAILS});
  if ((plays || song) && mpx_item_started(item))
    add(rows, n, (Row){.label = "Start Over",
                       .icon = MPX_ICON_AGAIN,
                       .action = ROW_RESTART});
  if (page && item->summary[0] != '\0')
    add(rows, n, (Row){.label = "Read Summary",
                       .icon = MPX_ICON_TEXT,
                       .action = ROW_OPEN,
                       .arg = MPX_PANEL_SUMMARY});
  if (titled && !page)
    add(rows, n, (Row){.label = "Watch Together",
                       .icon = MPX_ICON_PEOPLE,
                       .action = ROW_ROOM});
  if ((plays || song || item->type == MPX_ITEM_ALBUM) && !app->is_demo_mode)
    add(rows, n, (Row){.label = "Add to Playlist",
                       .icon = MPX_ICON_LIBRARY,
                       .action = ROW_OPEN,
                       .arg = MPX_PANEL_PLAYLISTS});
  if (item->type == MPX_ITEM_PLAYLIST && !app->is_demo_mode)
    add(rows, n, (Row){.label = app->panel_sure ? "Press again to delete"
                                                : "Delete Playlist",
                       .icon = MPX_ICON_CROSS,
                       .action = ROW_DELETE_PLAYLIST});
  if (titled && !app->is_demo_mode) {
    if (!item->watched && !page)
      add(rows, n, (Row){.label = "Mark Watched",
                         .icon = MPX_ICON_CHECK,
                         .action = ROW_HISTORY,
                         .arg = MPX_HISTORY_WATCHED});
    if (item->watched ? !page : page && mpx_item_started(item))
      add(rows, n, (Row){.label = "Mark Unwatched",
                         .icon = MPX_ICON_CIRCLE,
                         .action = ROW_HISTORY,
                         .arg = MPX_HISTORY_UNWATCHED});
  }
  if (song && item->parent_key[0] != '\0')
    add(rows, n, (Row){.label = "Go to Album",
                       .icon = MPX_ICON_LIBRARY,
                       .action = ROW_SEASON});
  if ((song || item->type == MPX_ITEM_ALBUM) && item->show_key[0] != '\0')
    add(rows, n, (Row){.label = "Go to Artist",
                       .icon = MPX_ICON_PERSON,
                       .action = ROW_SHOW});
  if (item->type == MPX_ITEM_EPISODE && item->show_key[0] != '\0')
    add(rows, n, (Row){.label = "Go to Show",
                       .icon = MPX_ICON_SCREEN,
                       .action = ROW_SHOW});
  if (item->type == MPX_ITEM_EPISODE && item->parent_key[0] != '\0')
    add(rows, n, (Row){.label = "Go to Season",
                       .icon = MPX_ICON_LIBRARY,
                       .action = ROW_SEASON});
  if ((plays || song) && !app->is_demo_mode)
    add(rows, n, (Row){.label = "Get Info",
                       .icon = MPX_ICON_INFO,
                       .action = ROW_OPEN,
                       .arg = MPX_PANEL_INFO});
  if (titled && !app->is_demo_mode && item->view_offset_ms > 0u)
    add(rows, n, (Row){.label = "Remove from Continue Watching",
                       .icon = MPX_ICON_CROSS,
                       .action = ROW_HISTORY,
                       .arg = MPX_HISTORY_REMOVE});
}

/* What a panel of choices sets. NULL for any other panel. */
static uint8_t *setting_of(MpxSettings *s, MpxPanelKind kind) {
  switch (kind) {
  case MPX_PANEL_QUALITY_HOME:
    return &s->quality_home;
  case MPX_PANEL_QUALITY_AWAY:
    return &s->quality_away;
  case MPX_PANEL_AUDIO_LANGUAGE:
    return &s->audio;
  case MPX_PANEL_SUBTITLE_LANGUAGE:
    return &s->subtitles;
  case MPX_PANEL_SHOW_SUBTITLES:
    return &s->show;
  default:
    return NULL;
  }
}

static const char *choice_label(const MpxApp *app, MpxPanelKind kind, size_t i) {
  return kind == MPX_PANEL_SHOW_SUBTITLES ? mpx_show_subtitles_name(i)
         : kind == MPX_PANEL_QUALITY_HOME || kind == MPX_PANEL_QUALITY_AWAY
             ? app->quality_labels[i]
             : mpx_language_name(i);
}

static size_t choice_count(const MpxApp *app, MpxPanelKind kind) {
  return kind == MPX_PANEL_SHOW_SUBTITLES ? (size_t)MPX_SUBTITLES_MODES
         : kind == MPX_PANEL_QUALITY_HOME || kind == MPX_PANEL_QUALITY_AWAY
             ? app->quality_count
             : (size_t)MPX_LANGUAGES + 1u;
}

static Row auto_play_row(const MpxApp *app) {
  return (Row){.label = "Auto Play",
               .value = app->settings.play_one ? "Off" : "On",
               .action = ROW_AUTO_PLAY};
}

static const char *panel_title(const MpxApp *app, MpxPanelKind kind);

/* The settings under the names, and in the order, every Multiplex app has. */
static void playback_rows(const MpxApp *app, Row *rows, size_t *n) {
  MpxSettings now = app->settings;
  for (MpxPanelKind kind = app->quality_count > 1u ? MPX_PANEL_QUALITY_HOME
                                                   : MPX_PANEL_AUDIO_LANGUAGE;
       kind <= MPX_PANEL_SHOW_SUBTITLES; kind = (MpxPanelKind)(kind + 1))
    add(rows, n, (Row){.label = panel_title(app, kind),
                       .value = choice_label(app, kind, *setting_of(&now, kind)),
                       .action = ROW_OPEN,
                       .arg = kind,
                       .under = true});
  add(rows, n, auto_play_row(app));
}

static size_t panel_rows(const MpxApp *app, MpxPanelKind kind, Row *rows) {
  size_t n = 0u;
  const MpxStream *streams = app->detail.streams;
  switch (kind) {
  case MPX_PANEL_PROFILE:
    add(rows, &n, (Row){.label = "Switch Profile",
                        .icon = MPX_ICON_PEOPLE,
                        .value = "",
                        .action = ROW_OPEN,
                        .arg = MPX_PANEL_PROFILES});
    add(rows, &n, (Row){.label = "Server",
                        .icon = MPX_ICON_SERVER,
                        .value = app->server_name,
                        .action = ROW_OPEN,
                        .arg = MPX_PANEL_SERVERS});
    add(rows, &n, (Row){.label = "Playback",
                        .heading = "Settings",
                        .value = "",
                        .icon = MPX_ICON_PLAY,
                        .action = ROW_OPEN,
                        .arg = MPX_PANEL_PLAYBACK});
    add(rows, &n, (Row){.label = "About Multiplex",
                        .value = "",
                        .icon = MPX_ICON_INFO,
                        .action = ROW_OPEN,
                        .arg = MPX_PANEL_ABOUT});
    add(rows, &n, (Row){.label = app->panel_sure ? "Press again to sign out"
                                                 : "Sign Out",
                        .heading = "Account",
                        .icon = MPX_ICON_LEAVE,
                        .action = ROW_SIGN_OUT});
    break;
  case MPX_PANEL_PROFILES:
  case MPX_PANEL_SERVERS:
  case MPX_PANEL_INVITE:
    for (size_t i = 0u; i < app->people_count; ++i)
      add(rows, &n, (Row){.label = app->people[i].name,
                          .action = ROW_PERSON,
                          .arg = (uint32_t)i,
                          .checked = app->people[i].chosen,
                          .locked = app->people[i].locked});
    break;
  case MPX_PANEL_PLAYLISTS:
    add(rows, &n, (Row){.label = "New Playlist", .action = ROW_NEW_PLAYLIST});
    for (size_t i = 0u; i < app->people_count; ++i)
      add(rows, &n, (Row){.label = app->people[i].name,
                          .value = app->people[i].note,
                          .action = ROW_PLAYLIST,
                          .arg = (uint32_t)i});
    break;
  case MPX_PANEL_ROOM:
    /* Plex lets only the host add people. */
    if (app->room_host && app->room_linked)
      add(rows, &n, (Row){.label = "Invite Friends",
                          .value = "",
                          .icon = MPX_ICON_INVITE,
                          .action = ROW_OPEN,
                          .arg = MPX_PANEL_INVITE});
    add(rows, &n, (Row){.label = "Leave Room",
                        .icon = MPX_ICON_LEAVE,
                        .action = ROW_LEAVE_ROOM});
    break;
  case MPX_PANEL_PROFILE_PIN:
  case MPX_PANEL_NAME:
  case MPX_PANEL_VALUES:
  case MPX_PANEL_CHAPTERS:
    break;
  case MPX_PANEL_ITEM:
    item_rows(app, &app->panel_item, app->panel_on_page, rows, &n);
    break;
  case MPX_PANEL_LIBRARY:
    if (app->panel_library < app->library_count)
      add(rows, &n,
          (Row){.label = app->libraries[app->panel_library].pinned
                             ? "Unpin Library"
                             : "Pin Library",
                .action = ROW_PIN});
    break;
  case MPX_PANEL_SORT:
    /* Artists have no year, and few have a rating. */
    for (uint32_t i = 0u;
         i < (app->libraries[app->library].type == MPX_ITEM_ARTIST ? 2u : 4u);
         ++i)
      /* Chosen again, the one in use turns around. */
      add(rows, &n, (Row){.label = sort_labels[i],
                          .value = app->sort == i
                                       ? sort_ways[i > 0u][app->sort_back]
                                       : NULL,
                          .action = ROW_SORT,
                          .arg = i,
                          .checked = app->sort == i});
    break;
  case MPX_PANEL_FILTER:
    add(rows, &n, (Row){.label = "All",
                        .action = ROW_FILTER,
                        .arg = MPX_APP_FILTERS,
                        .checked = !mpx_app_filtered(app)});
    /* Flags first. */
    for (int flag = 1; flag >= 0; --flag)
      for (uint32_t i = 0u; i < app->filter_count; ++i) {
        const MpxFilter *f = &app->filters[i];
        const bool set = f->set.key[0] != '\0';
        if (f->flag != (flag == 1))
          continue;
        add(rows, &n, (Row){.label = f->title,
                            .value = f->flag ? NULL : set ? f->set.title : "Any",
                            .action = f->flag ? ROW_FILTER : ROW_VALUES,
                            .arg = i,
                            .checked = f->flag && set});
      }
    break;
  case MPX_PANEL_PLAYER:
    if (app->quality_count > 1u)
      add(rows, &n, (Row){.label = "Quality",
                          .value = app->quality_labels[app->quality],
                          .action = ROW_OPEN,
                          .arg = MPX_PANEL_QUALITY});
    if (streams_of(app, MPX_STREAM_SUBTITLE) > 0u)
      add(rows, &n, (Row){.label = "Subtitles",
                          .value = stream_label(app, MPX_STREAM_SUBTITLE),
                          .action = ROW_OPEN,
                          .arg = MPX_PANEL_SUBTITLES});
    if (streams_of(app, MPX_STREAM_AUDIO) > 1u)
      add(rows, &n, (Row){.label = "Audio",
                          .value = stream_label(app, MPX_STREAM_AUDIO),
                          .action = ROW_OPEN,
                          .arg = MPX_PANEL_AUDIO});
    if (mpx_player_next(app) != NULL)
      add(rows, &n, auto_play_row(app));
    if (mpx_app_has_speeds(app))
      add(rows, &n, (Row){.label = "Speed",
                          .value = mpx_app_speed_at(mpx_app_speed(app)).label,
                          .action = ROW_OPEN,
                          .arg = MPX_PANEL_SPEED});
    break;
  case MPX_PANEL_SPEED:
    for (uint32_t i = 0u; i < MPX_APP_SPEEDS; ++i)
      add(rows, &n, (Row){.label = mpx_app_speed_at(i).label,
                          .action = ROW_SPEED,
                          .arg = i,
                          .checked = mpx_app_speed(app) == i});
    break;
  case MPX_PANEL_QUALITY:
    for (uint32_t i = 0u; i < app->quality_count; ++i)
      add(rows, &n, (Row){.label = app->quality_labels[i],
                          .action = ROW_QUALITY,
                          .arg = i,
                          .checked = app->quality == i});
    break;
  case MPX_PANEL_SUBTITLES:
  case MPX_PANEL_AUDIO: {
    const int type = kind == MPX_PANEL_SUBTITLES ? (int)MPX_STREAM_SUBTITLE
                                                 : (int)MPX_STREAM_AUDIO;
    if (type == (int)MPX_STREAM_SUBTITLE)
      add(rows, &n, (Row){.label = "Off",
                          .action = ROW_STREAM,
                          .arg = UINT32_MAX,
                          .checked = true});
    for (size_t i = 0u; i < app->detail.stream_count; ++i) {
      if ((int)streams[i].type != type)
        continue;
      if (streams[i].selected && type == (int)MPX_STREAM_SUBTITLE)
        rows[0].checked = false;
      add(rows, &n, (Row){.label = streams[i].label,
                          .action = ROW_STREAM,
                          .arg = (uint32_t)i,
                          .checked = streams[i].selected});
    }
    break;
  }
  case MPX_PANEL_PLAYBACK:
    playback_rows(app, rows, &n);
    break;
  case MPX_PANEL_QUALITY_HOME:
  case MPX_PANEL_QUALITY_AWAY:
  case MPX_PANEL_AUDIO_LANGUAGE:
  case MPX_PANEL_SUBTITLE_LANGUAGE:
  case MPX_PANEL_SHOW_SUBTITLES: {
    MpxSettings now = app->settings;
    const uint8_t set = *setting_of(&now, kind);
    for (uint32_t i = 0u; i < choice_count(app, kind); ++i)
      add(rows, &n, (Row){.label = choice_label(app, kind, i),
                          .action = ROW_SETTING,
                          .arg = i,
                          .checked = i == set});
    break;
  }
  case MPX_PANEL_SUMMARY:
  case MPX_PANEL_INFO:
  case MPX_PANEL_TRACKS:
  case MPX_PANEL_ABOUT:
  case MPX_PANEL_NONE:
    break;
  }
  return n;
}

static const char *panel_title(const MpxApp *app, MpxPanelKind kind) {
  switch (kind) {
  case MPX_PANEL_PROFILE:
    return app->profile_name[0] != '\0' ? app->profile_name : "Profile";
  case MPX_PANEL_PROFILES:
    return "Switch Profile";
  case MPX_PANEL_PROFILE_PIN:
    return app->panel_person < app->people_count
               ? app->people[app->panel_person].name
               : "Profile PIN";
  case MPX_PANEL_SERVERS:
    return "Choose Server";
  case MPX_PANEL_ITEM:
  case MPX_PANEL_SUMMARY:
    return app->panel_item.title;
  case MPX_PANEL_LIBRARY:
    return app->panel_library < app->library_count
               ? app->libraries[app->panel_library].title
               : "";
  case MPX_PANEL_SORT:
    return "Sort By";
  case MPX_PANEL_INFO:
    return "Get Info";
  case MPX_PANEL_TRACKS:
    return app->info[app->info_open].label;
  case MPX_PANEL_PLAYLISTS:
    return "Add to Playlist";
  case MPX_PANEL_NAME:
    return "New Playlist";
  case MPX_PANEL_FILTER:
    return "Filter";
  case MPX_PANEL_VALUES:
    return app->filters[app->panel_filter].title;
  case MPX_PANEL_CHAPTERS:
    return "Chapters";
  case MPX_PANEL_PLAYER:
    return "Settings";
  case MPX_PANEL_QUALITY:
    return "Quality";
  case MPX_PANEL_SPEED:
    return "Speed";
  case MPX_PANEL_SUBTITLES:
    return "Subtitles";
  case MPX_PANEL_AUDIO:
    return "Audio";
  case MPX_PANEL_PLAYBACK:
    return "Playback";
  case MPX_PANEL_QUALITY_HOME:
    return "Quality at Home";
  case MPX_PANEL_QUALITY_AWAY:
    return "Quality Away";
  case MPX_PANEL_AUDIO_LANGUAGE:
    return "Audio Language";
  case MPX_PANEL_SUBTITLE_LANGUAGE:
    return "Subtitle Language";
  case MPX_PANEL_SHOW_SUBTITLES:
    return "Show Subtitles";
  case MPX_PANEL_ABOUT:
    return "About Multiplex";
  case MPX_PANEL_ROOM:
    return "Room";
  case MPX_PANEL_INVITE:
    return "Invite Friends";
  case MPX_PANEL_NONE:
  default:
    return "";
  }
}

/* A line or two between the title and the rows. */
static const char *panel_note(MpxPanelKind kind) {
  switch (kind) {
  case MPX_PANEL_PLAYBACK:
    return "For this device only. What you pick in the player is used for that "
           "video instead.";
  case MPX_PANEL_QUALITY_HOME:
    return "On the same network as your server";
  case MPX_PANEL_QUALITY_AWAY:
    return "Everywhere else";
  case MPX_PANEL_PROFILE_PIN:
    return "Enter this profile's PIN.";
  default:
    return NULL;
  }
}

bool mpx_panel_has_options(const MpxApp *app, const MpxCatalogItem *item,
                           bool on_page) {
  Row rows[ROWS_MAX];
  size_t n = 0u;
  item_rows(app, item, on_page, rows, &n);
  return n > 0u;
}

void mpx_panel_options(MpxApp *app, const MpxCatalogItem *item, bool on_page) {
  if (!mpx_panel_has_options(app, item, on_page))
    return;
  app->panel_item = *item;
  app->panel_on_page = on_page;
  mpx_panel_open(app, MPX_PANEL_ITEM);
}

void mpx_panel_open(MpxApp *app, MpxPanelKind kind) {
  if (app->panel_depth == MPX_APP_PANEL_DEPTH ||
      (kind == MPX_PANEL_ITEM && app->panel_item.type == MPX_ITEM_UNKNOWN))
    return;
  if (app->panel_depth == 0u)
    app->panel_ms = app->now_ms;
  MpxPanelLevel *level = &app->panel[app->panel_depth++];
  *level = (MpxPanelLevel){.kind = kind};
  app->panel_failed[0] = '\0';
  app->panel_sure = false;
  app->people_count = kind == MPX_PANEL_PROFILE_PIN || kind == MPX_PANEL_NAME
                          ? app->people_count
                          : 0u;
  if (kind == MPX_PANEL_PROFILES)
    mpx_nav_request(app, MPX_REQUEST_PROFILES);
  else if (kind == MPX_PANEL_SERVERS)
    mpx_nav_request(app, MPX_REQUEST_SERVERS);
  else if (kind == MPX_PANEL_INVITE)
    mpx_nav_request(app, MPX_REQUEST_FRIENDS);
  else if (kind == MPX_PANEL_PROFILE_PIN)
    app->panel_pin[0] = '\0';
  else if (kind == MPX_PANEL_PLAYLISTS)
    mpx_nav_request(app, MPX_REQUEST_PLAYLISTS);
  else if (kind == MPX_PANEL_VALUES) {
    app->value_first = app->value_count = app->value_total = 0u;
    mpx_nav_request(app, MPX_REQUEST_VALUES);
    app->request.index = 0u;
  } else if (kind == MPX_PANEL_CHAPTERS) {
    level->at = mpx_player_chapter(app, app->player_pos_ms);
  } else if (kind == MPX_PANEL_SPEED) {
    level->focus = (uint8_t)mpx_app_speed(app);
  } else if (kind == MPX_PANEL_NAME) {
    app->panel_name[0] = '\0';
    app->composing = false;
    mpx_keys_offer(app);
  } else if (kind == MPX_PANEL_INFO) {
    app->info_count = 0u;
    mpx_nav_request(app, MPX_REQUEST_INFO);
    mpx_copy_text(app->request.key, sizeof(app->request.key),
                  app->panel_item.rating_key);
  }
  /* A picker opens on the current choice. */
  Row rows[ROWS_MAX];
  size_t n = panel_rows(app, kind, rows);
  for (size_t i = 0u; i < n; ++i)
    if (rows[i].checked)
      level->focus = (uint8_t)i;
}

static void open_related(MpxApp *app, bool season) {
  const MpxCatalogItem from = app->panel_item;
  MpxCatalogItem item = {.type = season ? MPX_ITEM_SEASON : MPX_ITEM_SHOW,
                         .kind = MPX_MEDIA_TV};
  mpx_copy_text(item.rating_key, sizeof(item.rating_key),
                season ? from.parent_key : from.show_key);
  mpx_copy_text(item.show_key, sizeof(item.show_key), from.show_key);
  mpx_copy_text(item.show_title, sizeof(item.show_title), from.show_title);
  mpx_copy_text(item.art, sizeof(item.art), from.art);
  if (from.kind == MPX_MEDIA_MUSIC) {
    /* The song's own row names both of them, and its cover is the album's. */
    item.type = season ? MPX_ITEM_ALBUM : MPX_ITEM_ARTIST;
    item.kind = MPX_MEDIA_MUSIC;
    if (season)
      memcpy(item.thumb, from.thumb, sizeof(item.thumb));
    else
      item.show_title[0] = item.show_key[0] = '\0';
  }
  if (item.type == MPX_ITEM_ALBUM)
    mpx_copy_text(item.title, sizeof(item.title), from.subtitle);
  else if (season)
    snprintf(item.title, sizeof(item.title), "Season %" PRIu32, from.season);
  else
    mpx_copy_text(item.title, sizeof(item.title), from.show_title);
  mpx_app_open_item(app, &item);
}

/* The PIN pad: 1 to 9, then delete, 0 and nothing. */
static void tick_pin_pad(MpxApp *app, MpxPanelLevel *level, uint32_t pressed) {
  int at = level->focus;
  if ((pressed & MPX_BTN_LEFT) != 0u && at % 3 > 0)
    --at;
  else if ((pressed & MPX_BTN_RIGHT) != 0u && at % 3 < 2 && at != 10)
    ++at;
  else if ((pressed & MPX_BTN_UP) != 0u && at > 2)
    at -= 3;
  else if ((pressed & MPX_BTN_DOWN) != 0u && at < 9)
    at = at == 8 ? 10 : at + 3;
  level->focus = (uint8_t)at;
  if ((pressed & MPX_BTN_ACCEPT) == 0u ||
      app->request.kind != MPX_REQUEST_NONE)
    return;
  size_t len = strlen(app->panel_pin);
  if (at == 9) {
    if (len > 0u)
      app->panel_pin[len - 1u] = '\0';
    return;
  }
  if (len < 4u) {
    app->panel_pin[len++] = (char)(at == 10 ? '0' : '1' + at);
    app->panel_pin[len] = '\0';
  }
  if (len == 4u) {
    mpx_nav_request(app, MPX_REQUEST_SWITCH_PROFILE);
    app->request.index = app->panel_person;
    mpx_copy_text(app->request.pin, sizeof(app->request.pin), app->panel_pin);
  }
}

/* Whether the row goes on to the title whose options these are. */
static bool opens_title(const Row *row) {
  return row->action == ROW_PLAY || row->action == ROW_ROOM ||
         row->action == ROW_RESTART || row->action == ROW_DETAILS ||
         row->action == ROW_SHOW || row->action == ROW_SEASON;
}

static void choose(MpxApp *app, MpxPanelKind kind, const Row *row) {
  if (app->screen == MPX_SCREEN_SEARCH && opens_title(row))
    mpx_recents_add(app, app->query);
  switch (row->action) {
  case ROW_OPEN:
    mpx_panel_open(app, (MpxPanelKind)row->arg);
    return;
  case ROW_PLAY:
  case ROW_ROOM: {
    const MpxCatalogItem item = app->panel_item;
    app->panel_depth = 0u;
    mpx_nav_act(app, &item,
                row->action == ROW_PLAY ? MPX_ACTION_PLAY : MPX_ACTION_ROOM);
    return;
  }
  case ROW_RESTART: {
    const MpxCatalogItem item = app->panel_item;
    if (item.type == MPX_ITEM_TRACK) {
      app->panel_depth = 0u;
      mpx_nav_act(app, &item, MPX_ACTION_PLAY);
      app->player_pos_ms = 0u;
      return;
    }
    mpx_app_play(app, &item, 0u);
    return;
  }
  case ROW_LEAVE_ROOM:
    if (kind == MPX_PANEL_ROOM) {
      mpx_app_stop_player(app);
      mpx_app_leave_room(app);
      return;
    }
    if (app->panel_item.episode >= app->room_total)
      return;
    mpx_nav_request(app, MPX_REQUEST_LEAVE_ROOM);
    mpx_copy_text(app->request.key, sizeof(app->request.key),
                  app->rooms[app->panel_item.episode].code);
    return;
  case ROW_HISTORY:
    mpx_nav_request(app, MPX_REQUEST_HISTORY);
    app->request.history = (MpxHistoryAction)row->arg;
    mpx_copy_text(app->request.key, sizeof(app->request.key),
                  app->panel_item.rating_key);
    return;
  case ROW_NEW_PLAYLIST:
    mpx_panel_open(app, MPX_PANEL_NAME);
    return;
  case ROW_PLAYLIST:
    mpx_nav_request(app, MPX_REQUEST_PLAYLIST_ADD);
    app->request.index = row->arg;
    return;
  case ROW_DELETE_PLAYLIST:
    if (app->panel_sure)
      mpx_nav_request(app, MPX_REQUEST_PLAYLIST_DELETE);
    app->panel_sure = !app->panel_sure;
    return;
  case ROW_DETAILS: {
    const MpxCatalogItem item = app->panel_item;
    app->panel_depth = 0u;
    mpx_app_open_item(app, &item);
    return;
  }
  case ROW_SHOW:
  case ROW_SEASON:
    open_related(app, row->action == ROW_SEASON);
    return;
  case ROW_PIN:
    mpx_nav_request(app, MPX_REQUEST_PIN_LIBRARY);
    app->request.index = app->panel_library;
    app->request.on = !app->libraries[app->panel_library].pinned;
    return;
  case ROW_SORT:
    app->sort_back = app->sort == row->arg && !app->sort_back;
    app->sort = (uint8_t)row->arg;
    app->panel_depth = 0u;
    mpx_nav_renew_grid(app, 1u);
    return;
  case ROW_FILTER:
    /* The panel stays, for another. */
    if (row->arg >= app->filter_count) {
      for (size_t i = 0u; i < app->filter_count; ++i)
        app->filters[i].set = (MpxFilterValue){0};
      app->panel_depth = 0u;
    } else {
      MpxFilterValue *set = &app->filters[row->arg].set;
      *set = set->key[0] != '\0' ? (MpxFilterValue){0} : (MpxFilterValue){.key = "1"};
    }
    mpx_nav_renew_grid(app, 0u);
    return;
  case ROW_VALUES:
    app->panel_filter = (uint8_t)row->arg;
    mpx_panel_open(app, MPX_PANEL_VALUES);
    return;
  case ROW_AUTO_PLAY:
    app->settings.play_one = !app->settings.play_one;
    app->settings_changed = true;
    return;
  case ROW_SETTING: {
    uint8_t *set = setting_of(&app->settings, kind);
    app->settings_changed = app->settings_changed || *set != row->arg;
    *set = (uint8_t)row->arg;
    --app->panel_depth;
    return;
  }
  case ROW_QUALITY:
    if (app->quality != row->arg) {
      app->quality = (uint8_t)row->arg;
      app->player_reopen = true;
    }
    app->panel_depth = 0u; /* The picture shows what was chosen. */
    return;
  case ROW_SPEED:
    mpx_app_set_speed(app, row->arg);
    app->panel_depth = 0u;
    return;
  case ROW_STREAM:
    app->panel_depth = 0u;
    if (row->checked)
      return;
    mpx_nav_request(app, MPX_REQUEST_STREAM);
    app->request.index = row->arg;
    app->request.on = kind == MPX_PANEL_SUBTITLES;
    return;
  case ROW_PERSON:
    if (kind == MPX_PANEL_PROFILES && app->people[row->arg].locked) {
      app->panel_person = row->arg;
      mpx_panel_open(app, MPX_PANEL_PROFILE_PIN);
      return;
    }
    if (kind != MPX_PANEL_INVITE && app->people[row->arg].chosen) {
      app->panel_depth = 0u;
      return;
    }
    mpx_nav_request(app, kind == MPX_PANEL_PROFILES
                             ? MPX_REQUEST_SWITCH_PROFILE
                         : kind == MPX_PANEL_SERVERS
                             ? MPX_REQUEST_SWITCH_SERVER
                             : MPX_REQUEST_INVITE);
    app->request.index = row->arg;
    return;
  case ROW_SIGN_OUT:
    if (app->panel_sure)
      mpx_nav_request(app, MPX_REQUEST_SIGN_OUT);
    app->panel_sure = !app->panel_sure;
    return;
  case ROW_DIGIT:
  case ROW_NONE:
    return;
  }
}

static void create_playlist(MpxApp *app) {
  size_t len = strlen(app->panel_name);
  while (len > 0u && app->panel_name[len - 1u] == ' ')
    app->panel_name[--len] = '\0';
  if (len == 0u)
    mpx_app_say(app, "Name the playlist first. Nothing was created.");
  else
    mpx_nav_request(app, MPX_REQUEST_PLAYLIST_CREATE);
}

/* The keyboard of search, and Create under it. False when Back leaves. */
static bool tick_name(MpxApp *app, MpxPanelLevel *level, uint32_t pressed) {
  if (app->request.kind != MPX_REQUEST_NONE)
    return (pressed & MPX_BTN_BACK) == 0u;
  if ((pressed & MPX_BTN_BACK) != 0u) {
    if (app->panel_name[0] == '\0')
      return false;
    mpx_keys_type(app, MPX_KEY_DELETE, app->panel_name, sizeof(app->panel_name),
                  true);
  } else if ((pressed & MPX_BTN_PLAY_PAUSE) != 0u) {
    mpx_keys_type(app, MPX_KEY_SPACE, app->panel_name, sizeof(app->panel_name),
                  true);
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    if (level->focus == MPX_KEY_DONE)
      create_playlist(app);
    else
      mpx_keys_type(app, level->focus, app->panel_name, sizeof(app->panel_name),
                    true);
  } else if (level->focus == MPX_KEY_DONE) {
    if ((pressed & MPX_BTN_UP) != 0u)
      level->focus = MPX_KEY_SPACE;
  } else if (mpx_keys_move(app, &level->focus, pressed) == MPX_KEYS_DOWN) {
    level->focus = MPX_KEY_DONE;
  }
  return true;
}

static const MpxFilterValue *value_at(const MpxApp *app, uint32_t i) {
  return i >= app->value_first && i - app->value_first < app->value_count
             ? &app->values[i - app->value_first]
             : NULL;
}

/* A filter can have thousands of values, so only those around the focused one
 * are loaded. */
static void tick_chapters(MpxApp *app, MpxPanelLevel *level, uint32_t pressed) {
  if (level->at >= app->chapter_count) {
    --app->panel_depth; /* Another track has begun. */
    return;
  }
  if ((pressed & MPX_BTN_UP) != 0u && level->at > 0u)
    --level->at;
  else if ((pressed & MPX_BTN_DOWN) != 0u && level->at + 1u < app->chapter_count)
    ++level->at;
  if ((pressed & MPX_BTN_ACCEPT) == 0u)
    return;
  mpx_player_seek(app, app->chapters[level->at].start_ms);
  --app->panel_depth;
}

static void tick_values(MpxApp *app, MpxPanelLevel *level, uint32_t pressed) {
  if (app->value_total == 0u)
    return;
  if ((pressed & MPX_BTN_UP) != 0u && level->at > 0u)
    --level->at;
  else if ((pressed & MPX_BTN_DOWN) != 0u && level->at + 1u < app->value_total)
    ++level->at;
  const MpxFilterValue *value = value_at(app, level->at);
  if (value == NULL) {
    if (app->request.kind == MPX_REQUEST_NONE) {
      mpx_nav_request(app, MPX_REQUEST_VALUES);
      app->request.index =
          level->at > MPX_APP_VALUES / 2u ? level->at - MPX_APP_VALUES / 2u : 0u;
    }
    return;
  }
  if ((pressed & MPX_BTN_ACCEPT) == 0u || value->key[0] == '\0')
    return;
  MpxFilterValue *set = &app->filters[app->panel_filter].set;
  /* Chosen again, it is let go. */
  *set = strcmp(set->key, value->key) ? *value : (MpxFilterValue){0};
  --app->panel_depth;
  mpx_nav_renew_grid(app, 0u);
}

/* The rows of Get Info that this panel lists: all but the tracks behind a line, or
 * only those. */
static void info_range(const MpxApp *app, MpxPanelKind kind, size_t *from,
                       size_t *to) {
  const bool tracks = kind == MPX_PANEL_TRACKS;
  *from = tracks ? app->info_open + 1u : 0u;
  *to = tracks ? *from + app->info[app->info_open].tracks : app->info_count;
}

static bool listed(const MpxApp *app, MpxPanelKind kind, size_t i) {
  return kind == MPX_PANEL_TRACKS || !app->info[i].folded;
}

/* Up and Down go to the next line that opens while it is on screen, and scroll
 * otherwise. */
static void tick_info(MpxApp *app, MpxPanelLevel *level, uint32_t pressed) {
  const MpxPanelKind kind = level->kind;
  size_t from, to;
  info_range(app, kind, &from, &to);
  const int way = (pressed & MPX_BTN_UP) != 0u     ? -1
                  : (pressed & MPX_BTN_DOWN) != 0u ? 1
                                                   : 0;
  if ((pressed & MPX_BTN_ACCEPT) != 0u && level->focus < app->info_count &&
      app->info[level->focus].tracks > 0u && kind == MPX_PANEL_INFO) {
    app->info_open = level->focus;
    mpx_panel_open(app, MPX_PANEL_TRACKS);
    return;
  }
  if (way == 0 || app->info_count == 0u)
    return;
  const size_t top = from + level->scroll;
  for (size_t i = level->focus + (size_t)way;
       i >= top && i < app->info_shown && i < to; i += (size_t)way)
    if (app->info[i].tracks > 0u) {
      level->focus = (uint8_t)i;
      return;
    }
  if (way > 0 && app->info_end)
    return;
  size_t at = top;
  for (int step = 0; step < 2; ++step)
    do
      at += (size_t)way;
    while (at > from && at < to && !listed(app, kind, at));
  if (at < to || (way < 0 && top > from))
    level->scroll = (uint8_t)(at < to && at > from ? at - from : 0u);
}

void mpx_panel_tick(MpxApp *app, uint32_t pressed) {
  MpxPanelLevel *level = &app->panel[app->panel_depth - 1u];
  if (level->kind == MPX_PANEL_NAME && (pressed & MPX_BTN_MENU) == 0u &&
      (pressed == 0u || tick_name(app, level, pressed)))
    return;
  if (pressed != 0u && (pressed & MPX_BTN_ACCEPT) == 0u)
    app->panel_sure = false;
  if ((pressed & (MPX_BTN_BACK | MPX_BTN_MENU)) != 0u) {
    app->panel_depth = (pressed & MPX_BTN_MENU) != 0u
                           ? 0u
                           : (uint8_t)(app->panel_depth - 1u);
    /* A list that was only for the closed level is not wanted any more. */
    switch (app->request.kind) {
    case MPX_REQUEST_PROFILES:
    case MPX_REQUEST_SERVERS:
    case MPX_REQUEST_FRIENDS:
    case MPX_REQUEST_INFO:
    case MPX_REQUEST_PLAYLISTS:
    case MPX_REQUEST_VALUES:
      app->request.kind = MPX_REQUEST_NONE;
      break;
    default:
      break;
    }
    return;
  }
  if (level->kind == MPX_PANEL_PROFILE_PIN) {
    tick_pin_pad(app, level, pressed);
    return;
  }
  if (level->kind == MPX_PANEL_VALUES) {
    tick_values(app, level, pressed);
    return;
  }
  if (level->kind == MPX_PANEL_CHAPTERS) {
    tick_chapters(app, level, pressed);
    return;
  }
  if (level->kind == MPX_PANEL_INFO || level->kind == MPX_PANEL_TRACKS) {
    tick_info(app, level, pressed);
    return;
  }
  Row rows[ROWS_MAX];
  size_t n = panel_rows(app, level->kind, rows);
  if (level->kind == MPX_PANEL_SUMMARY || n == 0u)
    return;
  if (level->focus >= n)
    level->focus = (uint8_t)(n - 1u);
  if ((pressed & MPX_BTN_UP) != 0u && level->focus > 0u)
    --level->focus;
  else if ((pressed & MPX_BTN_DOWN) != 0u && level->focus + 1u < n)
    ++level->focus;
  else if ((pressed & MPX_BTN_ACCEPT) != 0u &&
           app->request.kind == MPX_REQUEST_NONE)
    choose(app, level->kind, &rows[level->focus]);
}

bool mpx_panel_focused(const MpxApp *app, const char *label) {
  Row rows[ROWS_MAX];
  const size_t n = panel_rows(app, mpx_panel_top(app), rows);
  const size_t at = n > 0u ? app->panel[app->panel_depth - 1u].focus : 0u;
  return at < n && !strcmp(rows[at].label, label);
}

size_t mpx_app_panel_labels(const MpxApp *app, const char **labels,
                            size_t cap) {
  Row rows[ROWS_MAX];
  size_t n = panel_rows(app, mpx_panel_top(app), rows);
  for (size_t i = 0u; i < n && i < cap; ++i)
    labels[i] = rows[i].label;
  return n;
}

static void touch_row(MpxUi *ui, MpxRect r, uint32_t index) {
  mpx_ui_touch(ui, (MpxTouchTarget){.rect = r,
                                    .kind = MPX_TOUCH_PANEL,
                                    .press = MPX_BTN_ACCEPT,
                                    .row = -1,
                                    .col = -1,
                                    .index = index});
}

static void render_pin_pad(MpxUi *ui, MpxRect area) {
  enum { PIN_LINES = 5 };
  static const char *const keys[] = {"1", "2", "3", "4", "5",
                                     "6", "7", "8", "9", MPX_ICON_DELETE,
                                     "0"};
  const MpxApp *app = ui->app;
  const uint8_t focus = app->panel[app->panel_depth - 1u].focus;
  const int16_t size = (int16_t)(ui->menu_row + (ui->sd ? 6 : 12));
  const int16_t gap = ui->sd ? 6 : 12;
  size_t len = strlen(app->panel_pin);
  int16_t dot = (int16_t)(ui->font.body & ~1);
  /* What went wrong is right above the digits it is about. */
  const char *said = app->now_ms < app->message_ms ? app->message : "";
  const int16_t words =
      mpx_ui_paragraph_h(ui, area.w, said, ui->font.body, PIN_LINES);
  mpx_ui_paragraph(ui, (MpxRect){area.x, area.y, area.w, 0}, said,
                   MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.body, PIN_LINES);
  area.y = (int16_t)((area.y + (words > 0 ? words + dot : 0)) & ~1);
  const int16_t dots = area.x;
  for (int16_t i = 0; i < 4; ++i) {
    MpxRect d = {(int16_t)(dots + i * 2 * dot), area.y, dot, dot};
    mpx_ui_fill(ui, d,
                (size_t)i < len ? MPX_COLOR_ACCENT_RGBA8
                                : MPX_COLOR_SURFACE4_RGBA8,
                (int16_t)(dot / 2));
  }
  if (mpx_nav_busy(app, MPX_REQUEST_SWITCH_PROFILE))
    mpx_ui_spinner(ui,
                   (MpxRect){(int16_t)(dots + 9 * dot), area.y, dot, dot},
                   MPX_COLOR_TEXT_PRIMARY_RGBA8);
  for (int16_t i = 0; i < 11; ++i) {
    MpxRect r = {(int16_t)(area.x + i % 3 * (size + gap)),
                 (int16_t)((area.y + 2 * dot + i / 3 * (size + gap)) & ~1),
                 size, (int16_t)(size & ~1)};
    touch_row(ui, r, (uint32_t)i);
    bool on = focus == i;
    mpx_ui_fill(ui, r, on ? MPX_COLOR_ACCENT_RGBA8 : MPX_COLOR_SURFACE3_RGBA8,
                ui->radius);
    mpx_ui_icon(ui, r, keys[i],
                on ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8);
  }
}

/* One row of a list in area, which its focus reaches out of. */
static void render_row(MpxUi *ui, const Row *row, MpxRect area, uint32_t index,
                       bool on) {
  const int16_t x = area.x, y = area.y, w = area.w, row_h = area.h;
  const MpxRequestKind busy = ui->app->request.kind;
  const int16_t inset = ui->sd ? (int16_t)(row_h / 3) : mpx_ui_px(ui, 26);
  /* The words line up with the title, and focus reaches out around them. */
  MpxRect r = {(int16_t)(x - inset), y, (int16_t)(w + inset), row_h};
  touch_row(ui, r, index);
  if (on)
    mpx_ui_fill(ui, r, MPX_COLOR_ACCENT_RGBA8, (int16_t)(2 * ui->radius));
  const MpxColor ink =
      on ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8;
  const int16_t mark = (int16_t)(ui->font.body + 2);
  int16_t right = (int16_t)(x + w - inset);
  const bool spins = on && busy != MPX_REQUEST_NONE;
  const bool opens = (row->action == ROW_OPEN || row->action == ROW_VALUES) &&
                     row->value != NULL;
  if (spins || row->checked || row->locked || opens) {
    right = (int16_t)(right - mark);
    MpxRect at = {right, y, mark, row_h};
    if (spins)
      mpx_ui_spinner(ui,
                     (MpxRect){right, (int16_t)((y + (row_h - mark) / 2) & ~1),
                               mark, mark},
                     ink);
    else
      mpx_ui_icon(ui, at,
                  row->checked  ? MPX_ICON_CHECK
                  : row->locked ? MPX_ICON_LOCK
                                : MPX_ICON_RIGHT,
                  ink);
    right = (int16_t)(right - inset / 2);
  }
  else if (row->value == NULL)
    right = (int16_t)(x + w - 6); /* A long name has the whole row. */
  int16_t start = x;
  if (row->icon != NULL) {
    mpx_ui_icon(ui, (MpxRect){x, y, mark, row_h}, row->icon, ink);
    start = (int16_t)(x + mark + inset);
  }
  int16_t label = mpx_ui_width(ui, row->label, ui->font.body);
  if (label > right - start)
    label = (int16_t)(right - start);
  const MpxColor quiet =
      on ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_SECONDARY_RGBA8;
  if (row->under && !ui->sd) {
    const int16_t line = mpx_ui_line(ui->font.body), small = mpx_ui_line(ui->font.note);
    const int16_t top = (int16_t)((y + (row_h - line - small) / 2) & ~1);
    mpx_ui_text(ui, (MpxRect){start, top, label, line}, row->label, ink,
                ui->font.body, MPX_ALIGN_LEFT);
    mpx_ui_text(ui, (MpxRect){start, (int16_t)(top + line), (int16_t)(right - start), small},
                row->value, quiet, ui->font.note, MPX_ALIGN_LEFT);
    return;
  }
  mpx_ui_text(ui, (MpxRect){start, y, label, row_h}, row->label, ink,
              ui->font.body, MPX_ALIGN_LEFT);
  if (row->value != NULL && row->value[0] != '\0')
    mpx_ui_text(ui,
                (MpxRect){(int16_t)(start + label + inset), y,
                          (int16_t)(right - start - label - inset), row_h},
                row->value, quiet, ui->font.caption, MPX_ALIGN_RIGHT);
}

/* In place of a list without rows: that it has none, or did not load. */
static void render_none(MpxUi *ui, MpxRect area, const char *none) {
  mpx_ui_paragraph(ui, area,
                   ui->app->panel_failed[0] != '\0' ? ui->app->panel_failed
                                                    : none,
                   MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.body, 7);
}

/* The values of a filter, as many as fit around the focused one. */
/* Which of a list longer than the panel its first line shows. */
static uint32_t first_line(uint32_t at, uint32_t fit, uint32_t total) {
  const uint32_t first = at + 2u > fit ? at + 2u - fit : 0u;
  return first + fit <= total ? first : total > fit ? total - fit : 0u;
}

static void render_chapters(MpxUi *ui, MpxRect area, uint32_t at) {
  const MpxApp *app = ui->app;
  const int16_t row_h = ui->menu_row, gap = ui->sd ? 2 : 0;
  const uint32_t total = (uint32_t)app->chapter_count;
  const uint32_t fit = (uint32_t)((ui->hint_y - area.y) / (row_h + gap));
  const uint32_t first = first_line(at, fit, total);
  const uint32_t now = mpx_player_chapter(app, app->player_pos_ms);
  for (uint32_t i = first; i < total && i < first + fit; ++i) {
    char when[24];
    (void)mpx_format_clock(app->chapters[i].start_ms, when, sizeof(when));
    const Row row = {.label = app->chapters[i].title,
                     .value = when,
                     .action = ROW_FILTER,
                     .checked = i == now};
    render_row(ui, &row,
               (MpxRect){area.x, (int16_t)(area.y + (int16_t)(i - first) * (row_h + gap)),
                         area.w, row_h},
               i, i == at);
  }
}

static void render_values(MpxUi *ui, MpxRect area, uint32_t at) {
  const MpxApp *app = ui->app;
  const int16_t row_h = ui->menu_row, gap = ui->sd ? 2 : 0;
  if (app->value_total == 0u) {
    if (mpx_nav_busy(app, MPX_REQUEST_VALUES))
      mpx_ui_spinner(ui, (MpxRect){area.x, area.y, row_h, row_h},
                     MPX_COLOR_TEXT_PRIMARY_RGBA8);
    else
      render_none(ui, (MpxRect){area.x, area.y, area.w, 0},
                  "This library has none to choose from.");
    return;
  }
  const uint32_t fit = (uint32_t)((ui->hint_y - area.y) / (row_h + gap));
  const uint32_t first = first_line(at, fit, app->value_total);
  const char *set = app->filters[app->panel_filter].set.key;
  for (uint32_t i = first; i < app->value_total && i < first + fit; ++i) {
    const MpxFilterValue *value = value_at(app, i);
    const MpxRect r = {area.x, (int16_t)(area.y + (int16_t)(i - first) * (row_h + gap)),
                       area.w, row_h};
    if (value != NULL) {
      const Row row = {.label = value->title,
                       .action = ROW_VALUES,
                       .checked = set[0] != '\0' && !strcmp(set, value->key)};
      render_row(ui, &row, r, i, i == at);
    } else {
      /* Shaped like the words on their way. */
      mpx_ui_fill(ui,
                  (MpxRect){r.x, (int16_t)((r.y + row_h / 4) & ~1),
                            (int16_t)(r.w / 2), (int16_t)((row_h / 2) & ~1)},
                  MPX_COLOR_SURFACE3_RGBA8, 4);
    }
  }
}

/* Up and Down scroll it, by rows. */
static void render_info(MpxUi *ui, MpxRect area, const MpxPanelLevel *level) {
  MpxApp *app = ui->app;
  const int16_t small = mpx_ui_line(ui->font.note);
  const int16_t line = mpx_ui_line(ui->font.caption);
  const int16_t gap = ui->sd ? (int16_t)(line / 3) : mpx_ui_px(ui, 32);
  const int16_t end = (int16_t)(ui->safe.y + ui->safe.h - line);
  int16_t y = area.y;
  if (app->info_count == 0u) {
    if (mpx_nav_busy(app, MPX_REQUEST_INFO))
      mpx_ui_spinner(ui, (MpxRect){area.x, y, ui->menu_row, ui->menu_row},
                     MPX_COLOR_TEXT_PRIMARY_RGBA8);
    else
      render_none(ui, (MpxRect){area.x, y, area.w, 0},
                  "No media information is available for this item.");
    return;
  }
  size_t i, count;
  info_range(app, level->kind, &i, &count);
  i += level->scroll;
  const size_t first = i;
  for (; i < count; ++i) {
    const MpxInfoRow *row = &app->info[i];
    if (!listed(app, level->kind, i))
      continue;
    if (row->tracks > 0u) {
      const int16_t above = i > first ? (int16_t)(gap / 2) : 0;
      if (y + above + ui->menu_row > end)
        break;
      y = (int16_t)((y + above + 1) & ~1);
      const Row line_row = {.label = row->label, .value = row->value, .action = ROW_OPEN};
      render_row(ui, &line_row, (MpxRect){area.x, y, area.w, ui->menu_row},
                 (uint32_t)i, i == level->focus);
      y = (int16_t)(y + ui->menu_row);
      continue;
    }
    const bool heading = row->label[0] == '\0';
    const bool facts = row->label[0] == ' '; /* What the line above is. */
    const uint8_t px = heading ? ui->font.body : ui->font.caption;
    const int16_t h = mpx_ui_paragraph_h(ui, area.w, row->value, px, 3);
    const int16_t above = heading && i > first ? gap : 0;
    /* SD has few lines, and words as large in both. */
    const bool beside =
        ui->sd && !heading && !facts &&
        mpx_ui_width(ui, row->label, ui->font.caption) + line +
                mpx_ui_width(ui, row->value, ui->font.caption) <=
            area.w;
    if (y + above + (heading || facts || beside ? 0 : small) + h > end)
      break;
    y = (int16_t)((y + above + 1) & ~1);
    if (beside) {
      mpx_ui_text(ui, (MpxRect){area.x, y, area.w, line}, row->label,
                  MPX_COLOR_TEXT_TERTIARY_RGBA8, ui->font.caption, MPX_ALIGN_LEFT);
      mpx_ui_text(ui, (MpxRect){area.x, y, area.w, line}, row->value,
                  MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.caption, MPX_ALIGN_RIGHT);
      y = (int16_t)((y + line + 1) & ~1);
      continue;
    }
    if (!heading && !facts) {
      mpx_ui_text(ui, (MpxRect){area.x, y, area.w, small}, row->label,
                  MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.note, MPX_ALIGN_LEFT);
      y = (int16_t)(y + small);
    }
    mpx_ui_paragraph(ui, (MpxRect){area.x, y, area.w, 0}, row->value,
                     facts ? MPX_COLOR_TEXT_SECONDARY_RGBA8
                           : MPX_COLOR_TEXT_PRIMARY_RGBA8,
                     px, 3);
    y = (int16_t)((y + h + (ui->sd ? gap / 2 : mpx_ui_px(ui, 14)) + 1) & ~1);
  }
  app->info_shown = i;
  app->info_end = i == count;
  if (!app->info_end)
    mpx_ui_icon(ui, (MpxRect){area.x, end, line, line}, MPX_ICON_DOWN,
                MPX_COLOR_TEXT_SECONDARY_RGBA8);
}

/* How many watch along, and how well each keeps up. Returns where it ends. */
static int16_t render_seats(MpxUi *ui, MpxRect area) {
  const MpxApp *app = ui->app;
  const int16_t note = mpx_ui_line(ui->font.caption), row_h = ui->menu_row;
  const unsigned here = mpx_room_presence(app).present;
  char many[16];
  snprintf(many, sizeof(many), "%u viewer%s", here, here == 1u ? "" : "s");
  mpx_ui_text(ui, (MpxRect){area.x, area.y, area.w, note}, many,
              MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.caption, MPX_ALIGN_LEFT);
  int16_t y = (int16_t)((area.y + note + (ui->sd ? 4 : mpx_ui_px(ui, 24))) & ~1);
  const int16_t face = (int16_t)((row_h * 3 / 4) & ~3), gap = (int16_t)(face / 3);
  const int16_t dot = (int16_t)((ui->font.note * 2 / 3) & ~1);
  for (size_t i = 0u; i < app->seat_count && i < MPX_APP_ROOM_USERS; ++i) {
    const MpxRoomSeat *seat = &app->seats[i];
    if (!seat->participant.is_present)
      continue;
    char name[MPX_APP_NAME_MAX];
    mpx_room_name(seat, name, sizeof(name));
    mpx_ui_avatar(ui, (MpxRect){area.x, (int16_t)((y + (row_h - face) / 2) & ~1), face, face},
                  name);
    const char *is = seat->ready ? "Ready" : "Buffering";
    const int16_t is_x =
        (int16_t)(area.x + area.w - gap - mpx_ui_width(ui, is, ui->font.caption));
    mpx_ui_text(ui, (MpxRect){is_x, y, (int16_t)(area.x + area.w - is_x), row_h}, is,
                MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.caption, MPX_ALIGN_LEFT);
    const int16_t dot_x = (int16_t)(is_x - gap - dot);
    mpx_ui_fill(ui, (MpxRect){dot_x, (int16_t)((y + (row_h - dot) / 2) & ~1), dot, dot},
                seat->ready ? MPX_COLOR_SYNC_ACTIVE_RGBA8 : MPX_COLOR_WARNING_RGBA8,
                (int16_t)(dot / 2));
    const int16_t x = (int16_t)(area.x + face + gap);
    /* A long name is cut before the word that says it is the viewer's own. */
    const char *you = i == app->local_seat_index && strcmp(name, "You") ? " (You)" : "";
    const int16_t you_w = mpx_ui_width(ui, you, ui->font.body);
    int16_t name_w = mpx_ui_width(ui, name, ui->font.body);
    if (name_w > dot_x - gap - you_w - x)
      name_w = (int16_t)(dot_x - gap - you_w - x);
    mpx_ui_text(ui, (MpxRect){x, y, name_w, row_h}, name, MPX_COLOR_TEXT_PRIMARY_RGBA8,
                ui->font.body, MPX_ALIGN_LEFT);
    if (you[0] != '\0')
      mpx_ui_text(ui, (MpxRect){(int16_t)(x + name_w), y, you_w, row_h}, you,
                  MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.body, MPX_ALIGN_LEFT);
    y = (int16_t)(y + row_h);
  }
  return (int16_t)((y + (ui->sd ? 4 : mpx_ui_px(ui, 24))) & ~1);
}

static void render_about(MpxUi *ui, MpxRect area) {
  static const char *const words[] = {
      ("Version " MPX_VERSION), MPX_NOT_AFFILIATED,
      "The source code is at github.com/AugusDogus/multiplex."};
  for (size_t i = 0u; i < sizeof(words) / sizeof(words[0]); ++i) {
    mpx_ui_paragraph(ui, area, words[i],
                     i == 0u ? MPX_COLOR_TEXT_SECONDARY_RGBA8
                             : MPX_COLOR_TEXT_PRIMARY_RGBA8,
                     ui->font.body, 4);
    area.y = (int16_t)((area.y +
                        mpx_ui_paragraph_h(ui, area.w, words[i], ui->font.body, 4) +
                        mpx_ui_line(ui->font.body) / 2) & ~1);
  }
}

void mpx_ui_panel(MpxUi *ui) {
  const MpxApp *app = ui->app;
  if (app->panel_depth == 0u)
    return;
  ui->layer = 8u;
  const MpxPanelLevel *level = &app->panel[app->panel_depth - 1u];
  const bool over_video = app->screen == MPX_SCREEN_PLAYER;
  const MpxColor dim =
      mpx_ui_alpha(MPX_COLOR_CANVAS_RGBA8, over_video ? 0x40u : 0xB0u);
  mpx_ui_fade(ui, ui->vp, dim, dim, dim, dim);
  /* The face slides in behind the text, which would otherwise be shortened on
   * the way. SD and 720p step straight to the end. */
  int16_t shift = 0;
  uint64_t age = app->now_ms - app->panel_ms;
  const int16_t pad = ui->sd ? 14 : mpx_ui_px(ui, 56);
  if (ui->glass && age < MPX_MOTION_SHEET_MS)
    shift = (int16_t)mpx_lerp_i32_q16(
        pad, 0,
        mpx_ease_out_cubic_q16(
            (mpx_q16_t)(age * MPX_Q16_ONE / MPX_MOTION_SHEET_MS)));
  const int16_t edge = (int16_t)(ui->safe.x + ui->safe.w);
  const int16_t rest = (int16_t)((ui->sd ? edge : ui->vp.w) - ui->panel_w);
  const int16_t left = (int16_t)(rest + shift);
  /* Solid on every tier: without a blur, the page's words show through glass. */
  const MpxColor face = mpx_ui_surface(ui, MPX_COLOR_SURFACE1_RGBA8, 0xFFu);
  const MpxRect sheet = {left, 0, (int16_t)(ui->vp.w - left), ui->vp.h};
  mpx_ui_touch_only(ui, sheet);
  mpx_ui_fade(ui, sheet, face, face, face, face);
  const int16_t x = (int16_t)(rest + pad), w = (int16_t)(edge - x);
  int16_t y = ui->sd ? (int16_t)((ui->safe.y + 4) & ~1) : ui->head_y;
  const int16_t head = mpx_ui_line(ui->font.title);
  mpx_ui_text(ui, (MpxRect){x, y, w, head}, panel_title(app, level->kind),
              MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.title, MPX_ALIGN_LEFT);
  y = (int16_t)(y + head);
  const char *note = panel_note(level->kind);
  if (note != NULL) {
    mpx_ui_paragraph(ui, (MpxRect){x, y, w, 0}, note,
                     MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.caption, 4);
    y = (int16_t)(y + mpx_ui_paragraph_h(ui, w, note, ui->font.caption, 4));
  }
  if (level->kind == MPX_PANEL_ROOM)
    y = render_seats(ui, (MpxRect){x, y, w, 0});
  else
    y = (int16_t)((y + (ui->sd ? pad / 2 : mpx_ui_px(ui, 32))) & ~1);

  if (level->kind == MPX_PANEL_PROFILE_PIN) {
    render_pin_pad(
        ui, (MpxRect){x, y, w, (int16_t)(ui->safe.y + ui->safe.h - y)});
    return;
  }
  if (level->kind == MPX_PANEL_NAME) {
    const int16_t foot = (int16_t)(ui->safe.y + ui->safe.h - ui->action);
    (void)mpx_ui_keyboard(ui, (MpxRect){x, y, w, (int16_t)(foot - 8 - y)},
                          app->panel_name, "Name", level->focus, MPX_TOUCH_PANEL);
    const int16_t bw =
        mpx_ui_button(ui, x, (int16_t)(foot & ~1), ui->action, NULL, "Create",
                      level->focus == MPX_KEY_DONE,
                      mpx_nav_busy(app, MPX_REQUEST_PLAYLIST_CREATE));
    touch_row(ui, (MpxRect){x, (int16_t)(foot & ~1), bw, ui->action},
              MPX_KEY_DONE);
    return;
  }
  if (level->kind == MPX_PANEL_VALUES) {
    render_values(ui, (MpxRect){x, y, w, 0}, level->at);
    return;
  }
  if (level->kind == MPX_PANEL_CHAPTERS) {
    render_chapters(ui, (MpxRect){x, y, w, 0}, level->at);
    return;
  }
  if (level->kind == MPX_PANEL_INFO || level->kind == MPX_PANEL_TRACKS) {
    render_info(ui, (MpxRect){x, y, w, 0}, level);
    return;
  }
  if (level->kind == MPX_PANEL_ABOUT) {
    render_about(ui, (MpxRect){x, y, w, 0});
    return;
  }
  if (level->kind == MPX_PANEL_SUMMARY) {
    const int lines = (ui->hint_y - y) / mpx_ui_line(ui->font.body);
    mpx_ui_paragraph(ui, (MpxRect){x, y, w, 0}, app->panel_item.summary,
                     MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.body, lines);
    return;
  }
  Row rows[ROWS_MAX];
  size_t n = panel_rows(app, level->kind, rows);
  const int16_t row_h = ui->menu_row, gap = ui->sd ? 2 : 0;
  const MpxRequestKind busy = app->request.kind;
  if (n == 0u) {
    bool waiting = busy == MPX_REQUEST_PROFILES ||
                   busy == MPX_REQUEST_SERVERS || busy == MPX_REQUEST_FRIENDS;
    if (waiting)
      mpx_ui_spinner(ui, (MpxRect){x, y, row_h, row_h},
                     MPX_COLOR_TEXT_PRIMARY_RGBA8);
    else
      render_none(ui, (MpxRect){x, y, w, 0},
                  level->kind == MPX_PANEL_INVITE
                      ? "Friends you add on Plex can be invited here."
                      : "Nothing to choose from on this account.");
    return;
  }
  const size_t fit = (size_t)((ui->hint_y - y) / (row_h + gap));
  size_t first = level->focus + 2u > fit ? level->focus + 2u - fit : 0u;
  if (first + fit > n)
    first = n > fit ? n - fit : 0u;
  first = mpx_pointer_first(ui->app, &ui->app->pointer.panel_first, first,
                            level->focus, fit, n);
  for (size_t i = first; i < n && i < first + fit; ++i) {
    if (rows[i].heading != NULL && !ui->sd) {
      const int16_t line = mpx_ui_line(ui->font.caption);
      y = (int16_t)((y + mpx_ui_px(ui, 24)) & ~1);
      mpx_ui_text(ui, (MpxRect){x, y, w, line}, rows[i].heading,
                  MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.caption, MPX_ALIGN_LEFT);
      y = (int16_t)((y + line + mpx_ui_px(ui, 8)) & ~1);
    }
    const int16_t h = rows[i].under && !ui->sd ? mpx_ui_px(ui, 80) : row_h;
    render_row(ui, &rows[i], (MpxRect){x, y, w, (int16_t)(h & ~1)}, (uint32_t)i,
               i == level->focus);
    y = (int16_t)(y + (h & ~1) + gap);
  }
  if (level->kind == MPX_PANEL_PROFILE && app->panel_sure)
    mpx_ui_paragraph(ui, (MpxRect){x, (int16_t)((y + row_h / 4) & ~1), w, 0},
                     "This console forgets your sign-in, your searches and your "
                     "Home. Your playback settings stay, and so does everything on "
                     "your server.",
                     MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.caption, 5);
}
