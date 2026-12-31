#include "mpx_ui.h"

#include <stdio.h>
#include <string.h>

/* The Watch Together lobby: what will play, who is here, and Start. As in
 * Plex's own apps anyone may start and nobody is waited for. Starting takes
 * everyone in it to the player. */

typedef enum LobbyAction {
  LOBBY_START,
  LOBBY_INVITE,
  LOBBY_LEAVE,
  LOBBY_NEXT /* The next episode, after the others or before them. */
} LobbyAction;

/* What the lobby offers to go on with, once this episode is behind somebody. */
static const MpxCatalogItem *offered(const MpxApp *app) {
  return app->next.gone || mpx_app_room_is_over(app) ? mpx_player_next(app)
                                                     : NULL;
}

static size_t lobby_actions(const MpxApp *app, LobbyAction out[3]) {
  size_t n = 0u;
  const bool leads = app->room_linked && offered(app) != NULL;
  if (leads)
    out[n++] = LOBBY_NEXT;
  if (app->playing.rating_key[0] != '\0' && app->room_linked)
    out[n++] = LOBBY_START;
  /* Plex lets only the host add people. */
  if (app->room_host && app->room_linked && !leads)
    out[n++] = LOBBY_INVITE;
  out[n++] = LOBBY_LEAVE;
  return n;
}

MpxPresence mpx_room_presence(const MpxApp *app) {
  MpxPresence room = {0};
  for (size_t i = 0u; i < app->seat_count && i < MPX_APP_ROOM_USERS; ++i) {
    const MpxRoomSeat *seat = &app->seats[i];
    if (!seat->participant.is_present)
      continue;
    ++room.present;
    if (!seat->ready) {
      ++room.waiting;
      room.slow = seat;
    }
  }
  return room;
}

/* Where Start begins: where the room is, or, in one that has not begun, where the
 * viewer was when they made it. */
static uint64_t starts_at(const MpxApp *app) {
  return app->sync.paused && app->sync.position_ms == 0u
             ? app->room_from_ms
             : mpx_sync_projected_position_ms(&app->sync, app->now_ms);
}

static void start(MpxApp *app) {
  uint64_t at = starts_at(app);
  if (app->player_dur_ms > 0u && at >= app->player_dur_ms)
    at = 0u;
  const bool playing = !app->sync.paused;
  MpxSyncEvent evt = {.kind = playing && at > 0u ? MPX_SYNC_EVT_REMOTE_STATE
                                                 : MPX_SYNC_EVT_LOCAL_PLAY,
                      .now_ms = app->now_ms,
                      .position_ms = at};
  /* Joining what already plays claims nothing; starting does. */
  if (evt.kind == MPX_SYNC_EVT_LOCAL_PLAY)
    (void)mpx_sync_apply(&app->sync, &evt);
  app->room_away = false;
  mpx_app_play(app, &app->playing, (uint32_t)at);
  /* What waits behind the lobby is at the room's beginning. */
  app->player_seek = at > 0u && at == app->room_from_ms;
  app->room_from_ms = 0u;
}

void mpx_page_room_tick(MpxApp *app, uint32_t pressed) {
  LobbyAction actions[3];
  size_t n = lobby_actions(app, actions);
  if (app->col >= n)
    app->col = (uint8_t)(n - 1u);
  if ((pressed & MPX_BTN_BACK) != 0u) {
    mpx_app_leave_room(app);
  } else if ((pressed & MPX_BTN_LEFT) != 0u) {
    if (app->col > 0u)
      --app->col;
  } else if ((pressed & MPX_BTN_RIGHT) != 0u) {
    if (app->col + 1u < n)
      ++app->col;
  } else if ((pressed & (MPX_BTN_ACCEPT | MPX_BTN_PLAY_PAUSE)) != 0u) {
    LobbyAction action =
        (pressed & MPX_BTN_PLAY_PAUSE) != 0u ? actions[0] : actions[app->col];
    if (action == LOBBY_NEXT)
      mpx_app_go_on(app, true);
    else if (action == LOBBY_START)
      start(app);
    else if ((pressed & MPX_BTN_PLAY_PAUSE) != 0u)
      return;
    else if (action == LOBBY_INVITE)
      mpx_panel_open(app, MPX_PANEL_INVITE);
    else
      mpx_app_leave_room(app);
  }
}

void mpx_room_name(const MpxRoomSeat *seat, char *out, size_t cap) {
  mpx_copy_text(out, cap, seat->display_name);
  char *sep = strstr(out, " \xC2\xB7 ");
  if (sep != NULL)
    *sep = '\0';
}

static void gone_on(const MpxApp *app, char *out, size_t cap) {
  const MpxCatalogItem *next = &app->next.item;
  char code[24] = "";
  if (next->season > 0u && next->episode > 0u)
    (void)mpx_format_episode_code(next->season, next->episode, code,
                                  sizeof(code));
  snprintf(out, cap, "%s have gone on to %s.",
           mpx_room_presence(app).present > 1u ? "Others" : "The others",
           code[0] != '\0' ? code : next->title);
}

/* Who has not come yet. */
static void lobby_hint(const MpxApp *app, char *out, size_t cap) {
  char names[2][MPX_APP_NAME_MAX];
  size_t others = 0u, missing = 0u;
  for (size_t i = 0u; i < app->seat_count && i < MPX_APP_ROOM_USERS; ++i) {
    const MpxRoomSeat *seat = &app->seats[i];
    if (i == app->local_seat_index)
      continue;
    ++others;
    if (seat->participant.is_present)
      continue;
    if (missing < 2u)
      mpx_room_name(seat, names[missing], sizeof(names[missing]));
    ++missing;
  }
  static const char rest[] = "not joined yet. You can start without them.";
  if (others == 0u)
    mpx_copy_text(out, cap, "Nobody else is invited yet. Invite friends, or "
                            "start alone.");
  else if (missing == 0u)
    mpx_copy_text(out, cap, "Everyone is here. Start when you like.");
  else if (missing == 1u)
    snprintf(out, cap, "%s has %s", names[0], rest);
  else if (missing == 2u)
    snprintf(out, cap, "%s and %s have %s", names[0], names[1], rest);
  else
    snprintf(out, cap, "%u friends have %s", (unsigned)missing, rest);
}

void mpx_page_room_render(MpxUi *ui) {
  static const MpxHint hints[] = {{MPX_HINT_CONFIRM, "Select"},
                                  {MPX_HINT_BACK, "Leave Room"}};
  MpxApp *app = ui->app;
  mpx_ui_ambient(ui, true);
  char status[2 * MPX_APP_NAME_MAX + 64];
  if (!app->room_linked)
    mpx_copy_text(status, sizeof(status), "Opening the room");
  else if (app->next.opening)
    mpx_copy_text(status, sizeof(status), "Opening the next episode");
  else if (app->next.gone && mpx_player_next(app) != NULL)
    gone_on(app, status, sizeof(status));
  else if (mpx_app_room_is_over(app))
    mpx_copy_text(status, sizeof(status), "This one has played to its end.");
  else if (!app->sync.paused)
    mpx_copy_text(status, sizeof(status), "Playing now");
  else
    lobby_hint(app, status, sizeof(status));
  const int16_t under = mpx_ui_title_block(
      ui, app->playing.title[0] != '\0' ? &app->playing : NULL, ui->page_y,
      ui->sd ? 0 : 3);
  /* The buttons, what the room waits for, and who is in it. */
  const int16_t y = ui->sd ? (int16_t)((under + 10) & ~1) : ui->shelf_y;
  const int16_t status_y =
      (int16_t)((y + ui->action + (ui->sd ? 8 : mpx_ui_px(ui, 30))) & ~1);
  /* Two long names take a second line. */
  const int16_t wide = ui->sd ? ui->w : (int16_t)(ui->w * 3 / 4);
  const int16_t high = mpx_ui_paragraph_h(ui, wide, status, ui->font.caption, 2);
  int16_t text_x = ui->x;
  if (!app->room_linked || app->next.opening) {
    const int16_t size = (int16_t)(ui->font.caption & ~1);
    mpx_ui_spinner(ui, (MpxRect){ui->x, (int16_t)((status_y + 2) & ~1), size, size},
                   MPX_COLOR_TEXT_PRIMARY_RGBA8);
    text_x = (int16_t)(ui->x + size + 10);
  }
  mpx_ui_paragraph(
      ui,
      (MpxRect){text_x, status_y, (int16_t)(ui->x + wide - text_x), high},
      status, MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.caption, 2);

  static const char *const icons[] = {MPX_ICON_PLAY, MPX_ICON_INVITE,
                                      MPX_ICON_LEAVE, MPX_ICON_PLAY};
  LobbyAction actions[3];
  size_t n = lobby_actions(app, actions);
  int16_t x = ui->x;
  for (size_t i = 0u; i < n; ++i) {
    const char *label = actions[i] == LOBBY_START
                            ? (app->sync.paused && starts_at(app) == 0u
                                   ? "Start"
                                   : "Resume")
                        : actions[i] == LOBBY_NEXT
                            ? (app->next.gone ? "Follow" : "Next Episode")
                        : actions[i] == LOBBY_INVITE ? "Invite" : "Leave";
    const int16_t w =
        mpx_ui_button(ui, x, y, ui->action, icons[actions[i]], label,
                      i == (app->col < n ? app->col : n - 1u), false);
    mpx_ui_touch(ui, (MpxTouchTarget){.rect = {x, y, w, ui->action},
                                      .kind = MPX_TOUCH_CELL,
                                      .press = MPX_BTN_ACCEPT,
                                      .row = -1,
                                      .col = (int16_t)i});
    x = (int16_t)(x + mpx_ui_px(ui, 16) + w);
  }

  const int16_t head_y =
      (int16_t)((status_y + high + (ui->sd ? 6 : mpx_ui_px(ui, 32))) & ~1);
  mpx_ui_text(ui, (MpxRect){ui->x, head_y, ui->w, mpx_ui_line(ui->font.title)},
              "Participants", MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.title,
              MPX_ALIGN_LEFT);
  const int16_t size = ui->sd ? 72 : mpx_ui_px(ui, 144);
  const int16_t step = ui->sd ? 122 : mpx_ui_px(ui, 192);
  const int16_t rim = ui->sd ? 4 : 3, line = mpx_ui_line(ui->font.caption);
  const int16_t seat_y =
      (int16_t)((head_y + mpx_ui_line(ui->font.title) + (ui->sd ? 4 : mpx_ui_px(ui, 28))) &
                ~1);
  for (size_t i = 0u; i < app->seat_count && i < MPX_APP_ROOM_USERS; ++i) {
    const MpxRoomSeat *person = &app->seats[i];
    const int16_t left = (int16_t)(ui->x + (int16_t)i * step);
    if (left + step > ui->safe.x + ui->safe.w)
      break;
    char name[MPX_APP_NAME_MAX];
    mpx_room_name(person, name, sizeof(name));
    const bool here = person->participant.is_present;
    const MpxColor state = !here           ? MPX_COLOR_TEXT_TERTIARY_RGBA8
                           : person->ready ? MPX_COLOR_SYNC_ACTIVE_RGBA8
                                           : MPX_COLOR_WARNING_RGBA8;
    /* A ring of that color, a gap, and who it is. */
    const MpxRect ring = {(int16_t)(left + (step - size) / 2), seat_y, size, size};
    const int16_t in = (int16_t)(2 * rim);
    mpx_ui_fill(ui, ring, state, (int16_t)(size / 2));
    mpx_ui_fill(ui,
                (MpxRect){(int16_t)(ring.x + rim), (int16_t)((ring.y + rim) & ~1),
                          (int16_t)(size - 2 * rim), (int16_t)(size - 2 * rim)},
                mpx_ui_backdrop_at(ui, ring.x, ring.y), (int16_t)(size / 2 - rim));
    mpx_ui_avatar(ui,
                  (MpxRect){(int16_t)(ring.x + in), (int16_t)(ring.y + in),
                            (int16_t)(size - 2 * in), (int16_t)(size - 2 * in)},
                  name);
    const int16_t name_y = (int16_t)((seat_y + size + (ui->sd ? 4 : 8)) & ~1);
    mpx_ui_text(ui, (MpxRect){(int16_t)(left + 4), name_y, (int16_t)(step - 8), line},
                name, MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.caption,
                MPX_ALIGN_CENTER);
    const char *is = !here ? "Invited" : person->ready ? "Ready" : "Preparing";
    const int16_t dot = (int16_t)((ui->font.note * 2 / 3) & ~1);
    const int16_t words = mpx_ui_width(ui, is, ui->font.note);
    const int16_t from = (int16_t)(left + (step - words - dot - 8) / 2);
    const int16_t is_y = (int16_t)((name_y + line + (ui->sd ? 0 : 6)) & ~1);
    const int16_t is_h = mpx_ui_line(ui->font.note);
    mpx_ui_fill(ui, (MpxRect){from, (int16_t)((is_y + (is_h - dot) / 2) & ~1), dot, dot},
                state, (int16_t)(dot / 2));
    mpx_ui_text(ui, (MpxRect){(int16_t)(from + dot + 8), is_y, words, is_h}, is,
                MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.note, MPX_ALIGN_LEFT);
  }
  mpx_ui_hints(ui, hints, 2u);
}
