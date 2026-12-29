#include "mpx_ui.h"
#include "mpx_settings.h"

#include <stdio.h>
#include <string.h>

/* Movie, episode and show pages, and a season with its episodes. */

static const char *action_icon(const MpxApp *app, MpxItemAction action) {
  switch (action) {
  case MPX_ACTION_PLAY:
    return MPX_ICON_PLAY;
  case MPX_ACTION_ROOM:
    return MPX_ICON_PEOPLE;
  case MPX_ACTION_WATCHED:
    return MPX_ICON_CHECK;
  case MPX_ACTION_WATCHLIST:
    return app->detail.watchlist == MPX_WATCHLIST_ON ? MPX_ICON_BOOKMARK_ON
                                                     : MPX_ICON_BOOKMARK;
  case MPX_ACTION_MORE:
  default:
    return MPX_ICON_MORE;
  }
}

static bool action_busy(const MpxApp *app, MpxItemAction action) {
  const MpxRequest *request = &app->request;
  switch (action) {
  case MPX_ACTION_PLAY:
  case MPX_ACTION_ROOM:
    return request->kind == MPX_REQUEST_PLAY &&
           request->in_room == (action == MPX_ACTION_ROOM);
  case MPX_ACTION_WATCHED:
    return request->kind == MPX_REQUEST_HISTORY;
  case MPX_ACTION_WATCHLIST:
    return request->kind == MPX_REQUEST_WATCHLIST;
  default:
    return false;
  }
}

/* What a button says, with the episode that a show goes on with. */
static const char *action_label(const MpxApp *app, const MpxCatalogItem *item,
                                MpxItemAction action, char which[48]) {
  const char *label = mpx_nav_action_label(app, item, action);
  if (action != MPX_ACTION_PLAY || item->type != MPX_ITEM_SHOW ||
      app->detail.next[0] == '\0')
    return label;
  snprintf(which, 48u, "%s %s", label, app->detail.next);
  return which;
}

/* Where the actions end when the widest of them says what it does. */
static int16_t actions_end(const MpxUi *ui, const MpxCatalogItem *item) {
  MpxItemAction actions[5];
  const size_t n = mpx_nav_actions(ui->app, item, actions);
  int16_t most = ui->action;
  for (size_t i = 0u; i < n; ++i) {
    char which[48];
    const int16_t w = mpx_ui_button_w(
        ui, ui->action, true, action_label(ui->app, item, actions[i], which));
    most = w > most ? w : most;
  }
  return (int16_t)(ui->x + most +
                   ((int16_t)n - 1) * (ui->action + mpx_ui_px(ui, 16)));
}

int16_t mpx_ui_actions(MpxUi *ui, const MpxCatalogItem *item, int16_t y,
                       bool focused) {
  MpxApp *app = ui->app;
  MpxItemAction actions[5];
  size_t n = mpx_nav_actions(app, item, actions);
  int16_t x = ui->x;
  for (size_t i = 0u; i < n; ++i) {
    bool here = focused && i == app->col;
    /* Without focus in the row, its first action still reads as the way in. */
    char which[48];
    const char *label = here || (!focused && i == 0u)
                            ? action_label(app, item, actions[i], which)
                            : NULL;
    const int16_t w =
        mpx_ui_button(ui, x, y, ui->action, action_icon(app, actions[i]), label,
                      here, action_busy(app, actions[i]));
    mpx_ui_touch(ui, (MpxTouchTarget){.rect = {x, y, w, ui->action},
                                      .kind = MPX_TOUCH_CELL,
                                      .press = MPX_BTN_ACCEPT,
                                      .row = ui->row,
                                      .col = (int16_t)i});
    x = (int16_t)(x + mpx_ui_px(ui, 16) + w);
  }
  return x;
}

bool mpx_nav_move_actions(MpxApp *app, const MpxCatalogItem *item,
                          uint32_t pressed) {
  MpxItemAction actions[5];
  size_t n = mpx_nav_actions(app, item, actions);
  if (n == 0u)
    return (pressed & MPX_BTN_LEFT) == 0u;
  if (app->col >= n)
    app->col = (uint8_t)(n - 1u);
  if ((pressed & MPX_BTN_LEFT) != 0u) {
    if (app->col == 0u)
      return false;
    --app->col;
  } else if ((pressed & MPX_BTN_RIGHT) != 0u) {
    if (app->col + 1u < n)
      ++app->col;
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    mpx_nav_act(app, item, actions[app->col]);
  }
  return true;
}

/* Where the actions sit on an item page. */
static int16_t actions_y(const MpxUi *ui) {
  return (int16_t)((ui->shelf_y - ui->action - mpx_ui_px(ui, 20)) & ~1);
}

/* ---- Movie, episode, show ------------------------------------------------- */

void mpx_page_item_tick(MpxApp *app, uint32_t pressed) {
  MpxShelf *shelf = app->row > 0u && app->row <= app->shelf_count
                        ? &app->shelves[app->row - 1u]
                        : NULL;
  /* Nothing can be done with somebody but look at what they are in. */
  const bool person = app->item.type == MPX_ITEM_PERSON;
  if ((pressed & MPX_BTN_BACK) != 0u) {
    if (!mpx_nav_back(app))
      (void)mpx_app_set_screen(app, MPX_SCREEN_HOME);
  } else if ((pressed & MPX_BTN_MENU) != 0u) {
    const MpxCatalogItem *item =
        shelf != NULL ? mpx_list_at(&shelf->list, shelf->items,
                                    shelf->list.focus)
                      : &app->item;
    if (item != NULL && item->type != MPX_ITEM_PERSON)
      mpx_panel_options(app, item, shelf == NULL);
  } else if ((pressed & MPX_BTN_PLAY_PAUSE) != 0u) {
    mpx_nav_act(app, person ? mpx_nav_shelf_item(app) : &app->item,
                MPX_ACTION_PLAY);
  } else if ((pressed & MPX_BTN_UP) != 0u) {
    /* The first shelf is in view under the actions already, and does not move. */
    if (app->row > 1u)
      mpx_nav_step_shelf(app, &app->row, -1);
    else if (!person)
      app->row = 0u;
  } else if ((pressed & MPX_BTN_DOWN) != 0u) {
    if (app->row == 0u && app->shelf_count > 0u)
      app->row = 1u;
    else if (app->row < app->shelf_count)
      mpx_nav_step_shelf(app, &app->row, 1);
  } else if (shelf == NULL) {
    if (!mpx_nav_move_actions(app, &app->item, pressed))
      mpx_nav_open_menu(app);
  } else if ((pressed & (MPX_BTN_LEFT | MPX_BTN_RIGHT)) != 0u) {
    if (!mpx_nav_move_shelf(app, &shelf->list, pressed))
      mpx_nav_open_menu(app);
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    mpx_app_open_item(app, mpx_list_at(&shelf->list, shelf->items,
                                       shelf->list.focus));
  }
}

/* Picture, audio and subtitle facts, beside the actions, where they stay when
 * focus makes one of those wider. SD has no room for that and puts them at the
 * right edge. */
static void render_tracks(MpxUi *ui, int16_t left, int16_t y) {
  const MpxDetail *detail = &ui->app->detail;
  const MpxTracks tracks = mpx_app_tracks(ui->app);
  const char *facts[3] = {
      detail->picture, tracks.audio != NULL ? tracks.audio->label : NULL,
      tracks.subtitle != NULL ? tracks.subtitle->label : NULL};
  const int16_t h = (int16_t)((ui->font.caption + (ui->sd ? 10 : 12)) & ~1);
  const int16_t pad = (int16_t)(h / 3);
  int16_t widths[3] = {0, 0, 0};
  int32_t total = 0;
  size_t shown = 0u;
  /* As many as fit, picture first. */
  for (size_t i = 0u; i < 3u; ++i) {
    if (facts[i] != NULL && facts[i][0] != '\0')
      widths[i] =
          (int16_t)(mpx_ui_width(ui, facts[i], ui->font.caption) + 2 * pad);
    if (left + total + widths[i] > ui->safe.x + ui->safe.w)
      break;
    total += widths[i] > 0 ? widths[i] + pad : 0;
    shown = i + 1u;
  }
  int16_t x = ui->sd ? (int16_t)(ui->safe.x + ui->safe.w - total + pad) : left;
  for (size_t i = 0u; i < shown; ++i) {
    if (widths[i] == 0)
      continue;
    MpxRect r = {x, (int16_t)((y + (ui->action - h) / 2) & ~1), widths[i], h};
    /* Solid: a bright picture may be behind it. */
    mpx_ui_fill(ui, r, mpx_ui_surface(ui, MPX_COLOR_SURFACE1_RGBA8, 0xFFu),
                (int16_t)(h / 4));
    mpx_ui_text(ui, r, facts[i], MPX_COLOR_TEXT_SECONDARY_RGBA8,
                ui->font.caption, MPX_ALIGN_CENTER);
    x = (int16_t)(x + widths[i] + pad);
  }
}

void mpx_page_item_render(MpxUi *ui) {
  static const MpxHint hints[] = {{MPX_HINT_CONFIRM, "Select"},
                                  {MPX_HINT_PLAY, "Play"},
                                  {MPX_HINT_BACK, "Back"}};
  MpxApp *app = ui->app;
  const MpxCatalogItem *item = &app->item;
  const MpxDetail *detail = &app->detail;
  mpx_ui_ambient(ui, true);
  if (item->type == MPX_ITEM_PERSON && app->shelf_count == 0u) {
    char text[MPX_APP_NAME_MAX + MPX_APP_TITLE_MAX + 32];
    snprintf(text, sizeof(text), "%s has nothing with %s in it.",
             app->server_name[0] != '\0' ? app->server_name : "This server",
             item->title);
    mpx_ui_empty(ui, item->title, text);
    mpx_ui_rail(ui);
    mpx_ui_hints(ui, hints + 2, 1u);
    return;
  }
  const int16_t y = actions_y(ui);
  const int16_t line = mpx_ui_line(ui->font.body);
  char credit[128] = "";
  mpx_join_text(credit, sizeof(credit), detail->ratings);
  mpx_join_text(credit, sizeof(credit), detail->director);
  if (detail->ratings[0] != '\0' &&
      mpx_ui_width(ui, credit, ui->font.body) > ui->copy_w)
    mpx_copy_text(credit, sizeof(credit), detail->ratings);
  /* The credits line keeps its place above the actions; the title block takes
   * what is left. It starts where Home's does, so opening a title from there
   * leaves the name where it was. */
  const int16_t credit_y = (int16_t)((y - line - mpx_ui_px(ui, 14)) & ~1);
  int16_t top = ui->top;
  const int16_t end = credit[0] != '\0' ? credit_y : y;
  const int16_t name = mpx_ui_has_logo(ui, item)
                           ? (int16_t)(ui->logo_h + mpx_ui_px(ui, 20))
                           : mpx_ui_line(ui->font.display);
  const int lines =
      (end - top - name - line -
       (ui->sd ? 2 : 4 + line / 4)) /
      line;
  /* An artist without a text has the name right above the buttons. */
  if (item->type == MPX_ITEM_ARTIST && item->summary[0] == '\0' &&
      credit[0] == '\0')
    top = (int16_t)((y - name - line -
                     (item->metadata[0] != '\0' ? line : 0)) &
                    ~1);
  if (item->type == MPX_ITEM_PERSON)
    top = (int16_t)((ui->shelf_y - name - mpx_ui_px(ui, 20)) & ~1);
  ui->genres = detail->genres[0] != '\0' ? detail->genres : NULL;
  (void)mpx_ui_title_block(ui, item, top, lines > 3 ? 3 : lines);
  ui->genres = NULL;
  mpx_ui_text(ui, (MpxRect){ui->x, credit_y, ui->copy_w, line}, credit,
              MPX_COLOR_TEXT_TERTIARY_RGBA8, ui->font.body, MPX_ALIGN_LEFT);
  ui->row = 0;
  int16_t x = mpx_ui_actions(ui, item, y, app->row == 0u);
  if (!ui->sd)
    x = (int16_t)(actions_end(ui, item) + mpx_ui_px(ui, 32));
  render_tracks(ui, x, y);
  size_t shelf = app->row > 0u ? app->row - 1u : 0u;
  ui->row = (int16_t)(shelf + 1u);
  const bool peeks =
      shelf < app->shelf_count &&
      mpx_ui_shelves(
          ui, &app->shelves[shelf],
          shelf + 1u < app->shelf_count ? &app->shelves[shelf + 1u] : NULL,
          app->row > 0u);
  mpx_ui_rail(ui);
  mpx_ui_hints(ui, hints, 3u);
  /* The first shelf is already in view under the actions. */
  if (!peeks && app->row > 0u && app->row < app->shelf_count)
    mpx_ui_below(ui, app->shelves[app->row].list.heading);
}

/* ---- Season --------------------------------------------------------------- */

enum { SEASON_TABS = 0, SEASON_EPISODES = 1, SEASON_ACTIONS = 2 };

static uint32_t season_at(const MpxApp *app) {
  const MpxShelf *seasons = &app->shelves[1];
  if (app->shelf_count > 1u)
    for (uint32_t i = 0u; i < seasons->list.total; ++i) {
      const MpxCatalogItem *s = mpx_list_at(&seasons->list, seasons->items, i);
      if (s != NULL && !strcmp(s->rating_key, app->item.rating_key))
        return i;
    }
  return 0u;
}

void mpx_page_season_step(MpxApp *app, int by) {
  if (app->shelf_count < 2u)
    return;
  const MpxShelf *seasons = &app->shelves[1];
  const int64_t to = (int64_t)season_at(app) + by;
  if (by == 0 || to < 0 || to >= (int64_t)seasons->list.total)
    return;
  const MpxCatalogItem *next =
      mpx_list_at(&seasons->list, seasons->items, (uint32_t)to);
  if (next == NULL)
    return;
  uint8_t row = app->row;
  app->item = *next;
  mpx_nav_go(app, MPX_SCREEN_SEASON);
  app->row = row;
}

void mpx_page_season_tick(MpxApp *app, uint32_t pressed) {
  MpxShelf *episodes = &app->shelves[0];
  const MpxCatalogItem *episode =
      mpx_list_at(&episodes->list, episodes->items, episodes->list.focus);
  if ((pressed & MPX_BTN_BACK) != 0u) {
    if (!mpx_nav_back(app))
      (void)mpx_app_set_screen(app, MPX_SCREEN_HOME);
  } else if ((pressed & (MPX_BTN_L1 | MPX_BTN_R1)) != 0u) {
    mpx_page_season_step(app, (pressed & MPX_BTN_L1) != 0u ? -1 : 1);
  } else if ((pressed & MPX_BTN_UP) != 0u) {
    if (app->row > (app->shelf_count > 1u ? SEASON_TABS : SEASON_EPISODES))
      --app->row;
  } else if ((pressed & MPX_BTN_DOWN) != 0u) {
    if (app->row < SEASON_ACTIONS) {
      ++app->row;
      app->col = 0u;
    }
  } else if ((pressed & MPX_BTN_MENU) != 0u) {
    if (episode != NULL)
      mpx_panel_options(app, episode, true);
  } else if ((pressed & MPX_BTN_PLAY_PAUSE) != 0u) {
    mpx_nav_act(app, episode, MPX_ACTION_PLAY);
  } else if (app->row == SEASON_TABS) {
    if ((pressed & MPX_BTN_LEFT) != 0u && season_at(app) == 0u)
      mpx_nav_open_menu(app);
    else if ((pressed & (MPX_BTN_LEFT | MPX_BTN_RIGHT)) != 0u)
      mpx_page_season_step(app, (pressed & MPX_BTN_LEFT) != 0u ? -1 : 1);
    else if ((pressed & MPX_BTN_ACCEPT) != 0u)
      app->row = SEASON_EPISODES;
  } else if (app->row == SEASON_ACTIONS) {
    if (!mpx_nav_move_actions(app, episode, pressed))
      mpx_nav_open_menu(app);
  } else if ((pressed & (MPX_BTN_LEFT | MPX_BTN_RIGHT)) != 0u) {
    if (!mpx_nav_move_shelf(app, &episodes->list, pressed))
      mpx_nav_open_menu(app);
  } else if ((pressed & MPX_BTN_ACCEPT) != 0u) {
    mpx_nav_act(app, episode, MPX_ACTION_PLAY);
  }
}

void mpx_page_season_render(MpxUi *ui) {
  static const MpxHint hints[] = {{MPX_HINT_CONFIRM, "Play"},
                                  {MPX_HINT_MENU, "More"},
                                  {MPX_HINT_BACK, "Back"},
                                  {MPX_HINT_SHOULDERS, "Season"}};
  MpxApp *app = ui->app;
  mpx_ui_ambient(ui, true);
  const char *labels[16];
  size_t n = 0u, selected = 0u;
  if (app->shelf_count > 1u) {
    /* A window of seasons around the open one, with more before it than fit,
     * so the tabs say that there are. */
    const MpxShelf *seasons = &app->shelves[1];
    uint32_t at = season_at(app), first = at > 9u ? at - 9u : 0u;
    for (uint32_t i = first; i < seasons->list.total && n < 16u; ++i) {
      const MpxCatalogItem *s = mpx_list_at(&seasons->list, seasons->items, i);
      if (s == NULL)
        break;
      if (i == at)
        selected = n;
      labels[n++] = s->title;
    }
  }
  if (n == 0u)
    labels[n++] = app->item.title;
  mpx_ui_tabs(ui, labels, n, selected, app->row == SEASON_TABS);
  MpxShelf *episodes = &app->shelves[0];
  const MpxCatalogItem *episode =
      mpx_list_at(&episodes->list, episodes->items, episodes->list.focus);
  if (episodes->list.load == MPX_LOAD_READY && episodes->list.total == 0u) {
    mpx_ui_empty(ui, "No episodes", "This season is empty on the server.");
  } else {
    ui->logo = app->item.logo;
    mpx_ui_title_block(ui, episode, ui->title_y, ui->glass ? 4 : 3);
    ui->logo = NULL;
    ui->row = SEASON_EPISODES;
    /* The selected tab names the season. SD gives that line to the summary. */
    ui->unnamed = ui->sd;
    mpx_ui_shelf(ui, &episodes->list, episodes->items, ui->x, ui->w,
                 ui->shelf_y, app->row == SEASON_EPISODES);
    ui->unnamed = false;
    if (episode != NULL) {
      MpxRect still = mpx_ui_tile_size(ui, MPX_SHAPE_STILL);
      int16_t y = (int16_t)((ui->tile_y + still.h + ui->rim + ui->lift +
                             mpx_ui_px(ui, 24)) &
                            ~1);
      int16_t last = (int16_t)((ui->floor - ui->action) & ~1);
      ui->row = SEASON_ACTIONS;
      (void)mpx_ui_actions(ui, episode, y < last ? y : last,
                           app->row == SEASON_ACTIONS);
    }
  }
  mpx_ui_rail(ui);
  mpx_ui_hints(ui, hints, app->shelf_count > 1u ? 4u : 3u);
}
