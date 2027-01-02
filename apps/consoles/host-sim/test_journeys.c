#define _POSIX_C_SOURCE 200809L
/*
 * What it is like to hold the controller: real journeys through the shared
 * console runner, with button presses only, against a server that can be slow,
 * large or gone (journey-server.ts). Every press is timed to the frame that
 * shows its effect.
 */
#include "../console_app.h"
#include "../../../packages/tokens/generated/mpx_tokens.h"
#include "mpx_console_io.h"
#include "../../../packages/mpx-core/src/mpx_ui.h"

#define CHECK(ok, ...)                                                         \
  do {                                                                         \
    if (!(ok)) {                                                               \
      fprintf(stderr, "FAIL %s:%d ", __FILE__, __LINE__);                      \
      fprintf(stderr, __VA_ARGS__);                                            \
      fprintf(stderr, "\n");                                                   \
      exit(1);                                                                 \
    }                                                                          \
  } while (0)

enum {
  /* Every answer takes 700 ms, so a press that shows something within this did
   * not wait for one, even on a busy machine under sanitizers. */
  PROMPT_MS = 500,
  PATIENCE_MS = 10000
};

typedef bool (*Goal)(void);

static char g_server[64], g_control[64], g_syncplay[64], g_plex[64];
static bool g_discovers; /* Finds its server through plex.tv. */
static unsigned g_left; /* Frames that showed that nobody is signed in. */
static MpxPlatformHal g_hal;
static MpxSockNetContext g_net, g_control_net;
static MpxNetHal g_control_hal;
static MpxKeyValueStorage g_kv;
static MpxMediaPlayer g_player;
static MpxPlayerBuffer g_player_buffer;
static const MpxAppConfig g_cfg = {"journey", "mpx-journey", MPX_TIER_2, 0u,
                                   MPX_PAD_PLAYSTATION, false};

/* The controller: one press each time the runner looks, and what is held. */
static uint32_t g_press, g_held;
static uint64_t g_press_at_us, g_pressed_us;
/* Holds a press back until then, also in the middle of a frame that waits. */
static bool (*g_press_when)(void);
static Goal g_goal;
static uint64_t g_goal_us, g_last_draw_us, g_longest_gap_us;
/* Or a finger, which taps here until it has been down for TAP_MS. */
enum { TAP_MS = 70 };
static bool g_tapping;
static int16_t g_tap_x, g_tap_y;

static MpxConsoleAppState *state(void) { return &mpx_console_state; }
static MpxApp *app(void) { return &mpx_console_state.app; }

static MpxStatus poll_pad(void *ctx, MpxInputState *out) {
  (void)ctx;
  *out = (MpxInputState){.buttons_held = g_held};
  if (g_press != 0u && mpx_console_now_us() >= g_press_at_us &&
      (g_press_when == NULL || g_press_when())) {
    out->buttons_pressed = g_press;
    out->buttons_held |= g_press;
    g_press = 0u;
    g_pressed_us = mpx_console_now_us();
  }
  if (g_tapping && mpx_console_now_us() >= g_press_at_us) {
    out->touching = mpx_console_now_us() < g_press_at_us + TAP_MS * 1000u;
    out->touch_x = g_tap_x;
    out->touch_y = g_tap_y;
    if (!out->touching) {
      g_tapping = false;
      g_pressed_us = mpx_console_now_us();
    }
  }
  return MPX_OK;
}

static MpxStatus begin_frame(void *ctx, MpxRect *out) {
  (void)ctx;
  *out = (MpxRect){0, 0, 1920, 1080};
  return MPX_OK;
}

/* A frame has reached the screen. */
static const MpxDrawList *g_list;
static MpxStatus submit(void *ctx, const MpxDrawList *list) {
  (void)ctx;
  g_list = list;
  const uint64_t now = mpx_console_now_us();
  if (g_last_draw_us != 0u && now - g_last_draw_us > g_longest_gap_us)
    g_longest_gap_us = now - g_last_draw_us;
  g_last_draw_us = now;
  if (app()->screen == MPX_SCREEN_PIN_AUTH || app()->reach.nobody)
    ++g_left;
  if (g_goal != NULL && g_goal_us == 0u && g_press == 0u && !g_tapping &&
      g_goal())
    g_goal_us = now;
  return MPX_OK;
}

static MpxStatus end_frame(void *ctx) {
  (void)ctx;
  return MPX_OK;
}

static MpxStatus upload(void *ctx, uint32_t id, uint16_t w, uint16_t h,
                        const uint8_t *px, size_t len) {
  (void)ctx, (void)id, (void)w, (void)h, (void)px, (void)len;
  return MPX_OK;
}

static MpxStatus destroy(void *ctx, uint32_t id) {
  (void)ctx, (void)id;
  return MPX_OK;
}

static void frame(void) {
  MpxInputState input;
  (void)poll_pad(NULL, &input);
  mpx_console_app_frame(state(), &g_hal, &g_cfg, input, mpx_console_now_us());
  const struct timespec nap = {0, 8000000L};
  (void)nanosleep(&nap, NULL);
}

static void run_ms(uint64_t ms) {
  const uint64_t end = mpx_console_now_us() + ms * 1000u;
  while (mpx_console_now_us() < end)
    frame();
}

/* Milliseconds until a frame shows the goal, or PATIENCE_MS. */
static uint32_t until(Goal goal) {
  const uint64_t from = mpx_console_now_us();
  g_goal = goal;
  g_goal_us = 0u;
  while (g_goal_us == 0u && mpx_console_now_us() - from < PATIENCE_MS * 1000ull)
    frame();
  g_goal = NULL;
  if (g_goal_us == 0u)
    return PATIENCE_MS;
  /* The last frame can end a little late, and it did show the goal. */
  const uint32_t ms = (uint32_t)((g_goal_us - from) / 1000u);
  return ms < PATIENCE_MS ? ms : PATIENCE_MS - 1u;
}

/* A thumb does not wait for the frame to end: the press comes a little later,
 * most likely while a request is running. */
static uint32_t press_until(uint32_t button, Goal goal) {
  g_press_at_us = mpx_console_now_us() + 60000u;
  g_press = button;
  (void)until(goal);
  return g_goal_us == 0u ? PATIENCE_MS
                         : (uint32_t)((g_goal_us - g_pressed_us) / 1000u);
}

static void press(uint32_t button) {
  g_press = button;
  while (g_press != 0u)
    frame();
  frame();
}

static bool says(const char *text) {
  for (size_t i = 0u; g_list != NULL && i < g_list->cmd_count; ++i) {
    const MpxDrawCmd *cmd = &g_list->cmds[i];
    if (cmd->type == MPX_DRAW_GLYPH_RUN &&
        strstr(&g_list->text_arena[cmd->data.glyph_run.text_offset], text))
      return true;
  }
  return false;
}

static void prompt(uint32_t button, Goal goal, const char *what) {
  const uint32_t ms = press_until(button, goal);
  printf("  %5u ms  %s\n", (unsigned)ms, what);
  if (getenv("MEASURE") == NULL)
    CHECK(ms <= PROMPT_MS, "%s took %u ms (screen %d row %u)", what,
          (unsigned)ms, (int)app()->screen, (unsigned)app()->row);
}

/* A tap in the middle of r, timed from when the finger leaves. */
static void taps(MpxRect r, Goal goal, const char *what) {
  g_tap_x = (int16_t)(r.x + r.w / 2);
  g_tap_y = (int16_t)(r.y + r.h / 2);
  g_tapping = true;
  prompt(0u, goal, what);
}

static MpxRect text_at(const char *text) {
  for (size_t i = 0u; i < g_list->cmd_count; ++i) {
    const MpxDrawCmd *cmd = &g_list->cmds[i];
    if (cmd->type == MPX_DRAW_GLYPH_RUN &&
        !strcmp(&g_list->text_arena[cmd->data.glyph_run.text_offset], text))
      return cmd->rect;
  }
  CHECK(false, "'%s' is on screen (screen %d)", text, (int)app()->screen);
  return (MpxRect){0};
}

static MpxRect touch_at(MpxTouchKind kind, uint32_t index) {
  for (size_t i = app()->touch.count; i > 0u; --i) {
    const MpxTouchTarget *t = &app()->touch.targets[i - 1u];
    if (t->kind == kind && t->index == index)
      return t->rect;
  }
  CHECK(false, "target %d of kind %d", (int)index, (int)kind);
  return (MpxRect){0};
}

static void eventually(Goal goal, const char *what) {
  const uint32_t ms = until(goal);
  printf("  %5u ms  %s (waits for the server)\n", (unsigned)ms, what);
  CHECK(ms < PATIENCE_MS, "%s never happened (screen %d)", what,
        (int)app()->screen);
}

/* What plays waits for its server first, for MPX_CONSOLE_STALL_MAX_MS. */
static void gives_up(Goal goal, const char *what) {
  uint32_t ms = 0u, once = PATIENCE_MS;
  while (once == PATIENCE_MS && ms < MPX_CONSOLE_STALL_MAX_MS + PATIENCE_MS) {
    once = until(goal);
    ms += once;
  }
  printf("  %5u ms  %s (gives the server up)\n", (unsigned)ms, what);
  CHECK(once < PATIENCE_MS, "%s never happened (screen %d)", what,
        (int)app()->screen);
}

static void post(const char *url, const char *body) {
  static uint8_t buf[8192];
  MpxHttpResponse response = {0};
  mpx_sock_set_idle(NULL, NULL);
  MpxStatus st = g_control_hal.http_request(
      g_control_hal.ctx, "POST", url, "Content-Type: application/json\r\n",
      (const uint8_t *)body, strlen(body), buf, sizeof(buf), &response);
  CHECK(st == MPX_OK && response.status_code == 200, "POST %s: %d %u", url,
        (int)st, (unsigned)response.status_code);
}

static void server(const char *settings) { post(g_control, settings); }

/* ---- Goals ---------------------------------------------------------------- */

static bool has_code(void) {
  return app()->screen == MPX_SCREEN_PIN_AUTH && app()->pin_code[0] != '\0';
}
static bool at_home(void) { return app()->screen == MPX_SCREEN_HOME; }
static bool home_ready(void) {
  return at_home() && app()->home_load == MPX_LOAD_READY;
}
static bool menu_open(void) { return app()->menu_open; }
static bool menu_closed(void) { return !app()->menu_open; }
static bool in_library(void) { return app()->screen == MPX_SCREEN_LIBRARY; }
static bool on_grid(void) {
  return in_library() && app()->tab == MPX_TAB_LIBRARY;
}
static bool grid_ready(void) {
  uint32_t from, count;
  mpx_app_grid_window(app(), &from, &count);
  return on_grid() && app()->grid.list.load == MPX_LOAD_READY &&
         mpx_list_missing(&app()->grid.list, app()->grid.items, from, count) ==
             app()->grid.list.total;
}
static bool on_detail(void) { return app()->screen == MPX_SCREEN_DETAIL; }
static bool detail_ready(void) {
  return on_detail() && app()->detail.load == MPX_LOAD_READY;
}
static bool in_player(void) { return app()->screen == MPX_SCREEN_PLAYER; }
static bool playing(void) {
  return in_player() && g_player.state == MPX_PLAYER_PLAYING &&
         !app()->player_waiting;
}

static uint32_t g_was;
static uint32_t focus_now(void) {
  const MpxApp *a = app();
  return a->screen == MPX_SCREEN_SEARCH  ? a->key_index + 1000u * a->row
         : a->screen == MPX_SCREEN_GUIDE ? a->guide.focus
         : on_grid() ? a->grid.list.focus + 10000u * a->row
         : a->screen == MPX_SCREEN_HOME && a->home_count > 0u
             ? a->home[a->home_row].list.focus + 1000u * a->home_row
             : (uint32_t)a->row * 1000u + a->col;
}
static bool focus_moved(void) { return focus_now() != g_was; }
static void moves(uint32_t button, const char *what) {
  g_was = focus_now();
  prompt(button, focus_moved, what);
}

static void no_freeze(const char *what) {
  const unsigned ms = (unsigned)(g_longest_gap_us / 1000u);
  printf("  %5u ms  longest freeze %s\n", ms, what);
  if (getenv("MEASURE") == NULL)
    CHECK(ms <= PROMPT_MS, "%u ms freeze %s", ms, what);
  g_longest_gap_us = 0u;
}

/* ---- Journeys ------------------------------------------------------------- */

/* How much time the player was given to play in. */
static uint64_t g_given_ms;
static MpxStatus step_media(void *ctx, uint32_t step_ms) {
  (void)ctx;
  g_given_ms += step_ms;
  return mpx_player_step(&g_player, step_ms);
}

static void start(void) {
  state()->hooks.step_media = step_media;
  g_hal.gfx = (MpxGfxHal){NULL, begin_frame, submit, end_frame, upload, destroy};
  g_hal.input.poll = poll_pad;
  CHECK(mpx_sock_net_init(&g_net, 15000u, &g_hal.net) == MPX_OK &&
            mpx_sock_net_init(&g_control_net, 5000u, &g_control_hal) == MPX_OK &&
            mpx_kv_storage_init_ram(&g_kv, &g_hal.storage) == MPX_OK &&
            mpx_player_init(&g_player, g_hal.net, NULL, g_player_buffer.net_buf,
                            sizeof(g_player_buffer.net_buf),
                            &g_hal.media) == MPX_OK,
        "setup");
  setenv("MPX_PLEX_AUTH_URL", g_server, 1);
  setenv("MPX_PLEX_TOGETHER_URL", g_server, 1);
  setenv("MPX_PLEX_SYNCPLAY_URL", g_syncplay, 1);
}

/* Films, channels and rooms all ask the server for the chosen quality. */
static MpxStatus (*g_open_stream)(void *, MpxMediaKind, const char *, uint64_t);
static unsigned g_opened;
static MpxStatus open_as_chosen(void *ctx, MpxMediaKind kind, const char *url,
                                uint64_t start_ms) {
  const MpxQuality q = mpx_app_quality(app());
  char rate[40], size[40];
  snprintf(rate, sizeof(rate), "&maxVideoBitrate=%u&", (unsigned)q.kbps);
  snprintf(size, sizeof(size), "&videoResolution=%ux%u&", (unsigned)q.w,
           (unsigned)q.h);
  CHECK(kind == MPX_MEDIA_MUSIC || (strstr(url, rate) && strstr(url, size)),
        "asks for %s and %s", rate, size);
  g_opened++;
  return g_open_stream(ctx, kind, url, start_ms);
}

static void boot(void) {
  if (g_hal.media.open_stream != open_as_chosen) {
    g_open_stream = g_hal.media.open_stream;
    g_hal.media.open_stream = open_as_chosen;
  }
  g_last_draw_us = mpx_console_now_us();
  g_longest_gap_us = 0u;
  CHECK(mpx_console_app_start(state(), &g_hal, &g_player, &g_net, &g_cfg,
                              g_discovers ? NULL : g_server) == MPX_OK,
        "start");
}

static void approve(void) {
  char url[160];
  snprintf(url, sizeof(url), "%s/emulate/pins/%" PRIu64 "/approve", g_syncplay,
           state()->plex.pin_id);
  post(url, "{}");
}

/* Until nothing on screen is still loading. */
static bool settled(void) {
  static int calm;
  const MpxConsoleAppState *s = state();
  const bool busy = mpx_loader_wants(&s->loader, &s->app) ||
                    s->app.want_count > 0u || s->app.search_due_ms != 0u ||
                    s->app.home_load != MPX_LOAD_READY;
  calm = busy ? 0 : calm + 1;
  return calm > 5;
}
static void settle(void) { CHECK(until(settled) < PATIENCE_MS, "settles"); }

static void sign_in(void) {
  boot();
  eventually(has_code, "a sign-in code");
  approve();
  eventually(home_ready, "Home is complete");
  settle();
}

/* Opens the menu and chooses a row, as a viewer would. */
static void go(MpxMenuKind kind, uint16_t library) {
  MpxMenuRow rows[MPX_MENU_ROWS];
  for (int i = 0; i < 30 && !app()->menu_open; ++i)
    press(app()->stack_depth > 0u ? MPX_BTN_BACK : MPX_BTN_LEFT);
  CHECK(app()->menu_open, "the menu opens (screen %d)", (int)app()->screen);
  const size_t n = mpx_nav_menu_rows(app(), rows);
  size_t to = 0u;
  while (to < n && (rows[to].kind != kind || rows[to].library != library))
    ++to;
  CHECK(to < n, "the menu has row kind %d", (int)kind);
  while (app()->menu_focus != to)
    press(app()->menu_focus < to ? MPX_BTN_DOWN : MPX_BTN_UP);
  press(MPX_BTN_ACCEPT);
}

static uint16_t shows(void) {
  uint16_t i = 0u;
  while (app()->libraries[i].type != MPX_ITEM_SHOW)
    ++i;
  return i;
}

static void open_grid(uint16_t library) {
  bool pinned = app()->libraries[library].pinned, any = false;
  for (size_t i = 0u; i < app()->library_count; ++i)
    any = any || app()->libraries[i].pinned;
  if (pinned || !any) {
    go(MPX_MENU_LIBRARY, library);
  } else {
    go(MPX_MENU_ALL, 0u);
    while (app()->grid.list.focus < library)
      press(MPX_BTN_RIGHT);
    press(MPX_BTN_ACCEPT);
  }
  press(MPX_BTN_R1);
  CHECK(until(grid_ready) < PATIENCE_MS, "the library lists");
  while (app()->row < 2u)
    press(MPX_BTN_DOWN);
}

static void slow(void) {
  server("{\"delayMs\":700}");
  g_longest_gap_us = 0u;
  g_last_draw_us = mpx_console_now_us();
}

static void journey_first_start(void) {
  puts("First start, slow server");
  slow();
  boot();
  eventually(has_code, "a sign-in code");
  run_ms(2500);
  no_freeze("from power on to the code");
  approve();
  g_last_draw_us = mpx_console_now_us();
  eventually(at_home, "Home appears");
  for (int i = 0; i < 4; ++i)
    prompt(i % 2 == 0 ? MPX_BTN_LEFT : MPX_BTN_RIGHT,
           i % 2 == 0 ? menu_open : menu_closed, "the menu while Home loads");
  eventually(home_ready, "Home is complete");
  no_freeze("while Home loads");
}

static void journey_browse(void) {
  puts("A library of 2000 movies, slow server");
  server("{\"movies\":2000}");
  sign_in();
  slow();
  go(MPX_MENU_LIBRARY, 0u);
  prompt(MPX_BTN_R1, on_grid, "R1 changes tab");
  moves(MPX_BTN_UP, "Up while the grid loads");
  press(MPX_BTN_DOWN);
  eventually(grid_ready, "the grid is filled");
  for (int i = 0; i < 3; ++i)
    moves(MPX_BTN_RIGHT, "Right in the grid");
  for (int i = 0; i < 3; ++i)
    moves(MPX_BTN_DOWN, "Down in the grid");
  const uint32_t from = app()->grid.list.focus;
  g_held = MPX_BTN_DOWN;
  press(MPX_BTN_DOWN);
  run_ms(5000);
  g_held = 0u;
  const unsigned rows = (unsigned)((app()->grid.list.focus - from) / 6u);
  printf("  %5u rows in 5 s of holding Down\n", rows);
  CHECK(rows >= 40u, "holding Down is quick: %u rows", rows);
  eventually(grid_ready, "the grid is filled where it stopped");
  const uint32_t kept = app()->grid.list.focus;
  prompt(MPX_BTN_ACCEPT, on_detail, "a title opens");
  prompt(MPX_BTN_BACK, on_grid, "Back, before the title has loaded");
  CHECK(app()->grid.list.focus == kept, "Back keeps the place: %u is %u",
        (unsigned)kept, (unsigned)app()->grid.list.focus);
  no_freeze("while browsing");
}

/* The title block's own picture: the only one drawn against the column's edge
 * above the actions. */
static bool logo_shown(void) {
  if (!detail_ready() || says(app()->item.title))
    return false;
  for (size_t i = 0u; i < g_list->cmd_count; ++i) {
    const MpxDrawCmd *cmd = &g_list->cmds[i];
    if (cmd->type == MPX_DRAW_TEXTURE_QUAD && (cmd->color & 0xFFu) == 255u &&
        cmd->rect.h > 0 && cmd->rect.h <= (int16_t)MPX_FRAME_SHELF_TOP_PX / 5 &&
        cmd->rect.w > cmd->rect.h)
      return true;
  }
  return false;
}
static bool name_shown(void) {
  return detail_ready() && says(app()->item.title) && !logo_shown();
}

static void journey_logos(void) {
  puts("Titles with and without a logo");
  sign_in();
  open_grid(0u);
  while (strcmp(app()->grid.items[app()->grid.list.focus].title, "Afterglow"))
    moves(MPX_BTN_RIGHT, "Right in the grid");
  prompt(MPX_BTN_ACCEPT, on_detail, "a title opens");
  eventually(logo_shown, "its logo in place of its name");
  press(MPX_BTN_BACK);
  moves(MPX_BTN_RIGHT, "Right in the grid");
  prompt(MPX_BTN_ACCEPT, on_detail, "a title without one opens");
  eventually(name_shown, "its name");
}

static bool lists_playlists(void) {
  return says("New Playlist") && says("Friday Night");
}
static bool names_one(void) { return says("Create"); }
static bool added(void) {
  return app()->panel_depth == 0u && says("Added Afterglow to ");
}
static bool on_playlists(void) {
  return in_library() && app()->tab == MPX_TAB_PLAYLISTS &&
         app()->grid.list.load == MPX_LOAD_READY && app()->grid.list.total == 2u;
}
static bool one_left(void) {
  return app()->panel_depth == 0u && app()->grid.list.total == 1u;
}
static bool sure(void) { return says("Press again to delete"); }
static bool finds_collection(void) {
  return app()->shelf_count > 0u && says("Collections") && !app()->search_due_ms;
}
static bool lists_collection(void) {
  return app()->screen == MPX_SCREEN_LIST && says("Sci-Fi Classics") &&
         says("2 items") && says("4m") && app()->grid.list.total == 2u;
}

static void choose_row(const char *label) {
  for (int i = 0; i < 50 && !mpx_panel_focused(app(), label); ++i)
    press(MPX_BTN_DOWN);
  CHECK(mpx_panel_focused(app(), label), "'%s' is there", label);
}

static bool offers_decade(void) { return says("Decade") && says("Director"); }
static bool lists_decades(void) {
  return mpx_panel_top(app()) == MPX_PANEL_VALUES && says("2020s");
}
static bool narrowed(void) {
  return mpx_panel_top(app()) == MPX_PANEL_FILTER && says("2020s") &&
         strstr(app()->grid.list.path, "&decade=2020") != NULL &&
         app()->grid.list.load == MPX_LOAD_READY;
}
static bool all_again(void) {
  return grid_ready() && !mpx_app_filtered(app()) && says("All");
}

static void journey_filters(void) {
  puts("A library narrowed by decade and rating");
  sign_in();
  open_grid(0u);
  const uint32_t all = app()->grid.list.total;
  press(MPX_BTN_UP);
  press(MPX_BTN_ACCEPT);
  eventually(offers_decade, "the filters its server offers");
  choose_row("Decade");
  press(MPX_BTN_ACCEPT);
  eventually(lists_decades, "the decades");
  press(MPX_BTN_ACCEPT);
  eventually(narrowed, "it lists that decade");
  CHECK(app()->grid.list.total == all, "both are from then");
  choose_row("Content Rating");
  press(MPX_BTN_ACCEPT);
  while (app()->value_total == 0u)
    frame();
  press(MPX_BTN_ACCEPT);
  while (app()->grid.list.load != MPX_LOAD_READY)
    frame();
  CHECK(app()->grid.list.total < all, "a rating leaves fewer: %u",
        (unsigned)app()->grid.list.total);
  for (int i = 0; i < 20 && app()->panel[0].focus > 0u; ++i)
    press(MPX_BTN_UP);
  choose_row("Unwatched");
  press(MPX_BTN_ACCEPT);
  for (int i = 0; i < 20 && app()->panel[0].focus > 0u; ++i)
    press(MPX_BTN_UP);
  prompt(MPX_BTN_ACCEPT, all_again, "All lets go of them");
  CHECK(app()->grid.list.total == all, "and lists everything");
}

static void journey_playlists(void) {
  puts("A playlist from beginning to end, and a collection from a search");
  sign_in();
  open_grid(0u);
  while (strcmp(app()->grid.items[app()->grid.list.focus].title, "Afterglow"))
    press(MPX_BTN_RIGHT);
  for (int fresh = 1; fresh >= 0; --fresh) {
    press(MPX_BTN_MENU);
    choose_row("Add to Playlist");
    press(MPX_BTN_ACCEPT);
    eventually(lists_playlists, "the playlists there are");
    if (fresh == 1) {
      prompt(MPX_BTN_ACCEPT, names_one, "a new one needs a name");
      press(MPX_BTN_ACCEPT); /* a */
      for (int i = 0; i < 8; ++i)
        press(MPX_BTN_DOWN);
    } else {
      choose_row("Friday Night");
    }
    press(MPX_BTN_ACCEPT);
    eventually(added, fresh ? "it is made with the title in it"
                            : "added to one there was");
  }
  while (app()->tab != MPX_TAB_PLAYLISTS)
    press(MPX_BTN_R1);
  eventually(on_playlists, "both are in the library");
  while (app()->row < 2u)
    press(MPX_BTN_DOWN);
  if (strcmp(app()->grid.items[app()->grid.list.focus].title, "A"))
    press(MPX_BTN_RIGHT);
  press(MPX_BTN_MENU);
  choose_row("Delete Playlist");
  prompt(MPX_BTN_ACCEPT, sure, "it asks once more");
  press(MPX_BTN_ACCEPT);
  eventually(one_left, "and is gone");
  CHECK(!strcmp(app()->grid.items[0].title, "Friday Night"), "not the other one");
  go(MPX_MENU_SEARCH, 0u);
  /* "sci", from a: three rows down, then two up and to the left. */
  static const uint32_t to_s[] = {MPX_BTN_DOWN, MPX_BTN_DOWN, MPX_BTN_DOWN},
                        to_c[] = {MPX_BTN_UP, MPX_BTN_UP, MPX_BTN_UP,
                                  MPX_BTN_RIGHT, MPX_BTN_RIGHT},
                        to_i[] = {MPX_BTN_DOWN};
  for (size_t i = 0u; i < 3u; ++i)
    press(to_s[i]);
  press(MPX_BTN_ACCEPT);
  for (size_t i = 0u; i < 5u; ++i)
    press(to_c[i]);
  press(MPX_BTN_ACCEPT);
  press(to_i[0]);
  press(MPX_BTN_ACCEPT);
  eventually(finds_collection, "a search finds a collection");
  while (app()->row == 0u)
    press(MPX_BTN_RIGHT);
  /* It finds music as well, above it. */
  while (strcmp(app()->shelves[app()->row - 1u].list.heading, "Collections"))
    press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  eventually(lists_collection, "which opens, and says how long it is");
  /* Its first film has been begun on this server. */
  CHECK(app()->row == 0u && says("Resume"), "with focus on Resume");
  char first[MPX_APP_KEY_MAX];
  strcpy(first, app()->grid.items[0].rating_key);
  prompt(MPX_BTN_ACCEPT, in_player, "which plays");
  eventually(playing, "its first film");
  CHECK(!strcmp(app()->playing.rating_key, first), "not %s",
        app()->playing.title);
  while (in_player())
    press(MPX_BTN_BACK);
  eventually(lists_collection, "Back returns to it");
  press(MPX_BTN_BACK);
  while (strcmp(app()->shelves[app()->row - 1u].list.heading, "Collections"))
    press(MPX_BTN_DOWN);
  press(MPX_BTN_MENU);
  choose_row("Play");
  press(MPX_BTN_ACCEPT);
  eventually(playing, "and its options play it too");
}

static uint64_t g_mark_ms;
static bool played_on(void) {
  return playing() && g_player.position_ms > g_mark_ms;
}
static bool paused_now(void) { return app()->player_paused; }
static bool scrubbing(void) { return app()->scrubbing; }
static bool panel_open(void) { return app()->panel_depth > 0u; }
static bool spinner(void) { return app()->player_waiting; }
static bool requested(void) {
  return app()->request.kind == MPX_REQUEST_STREAM;
}
static bool sought(void) {
  return playing() && !app()->scrubbing && !app()->player_seek &&
         !state()->late_seek;
}

static bool runs(void) {
  return g_player.state == MPX_PLAYER_PLAYING && !app()->player_waiting;
}

/* Twice as much is played as time passes. A busy computer can keep the console
 * waiting for a segment longer than it makes up for, so a time in which it stood
 * still is measured again, for so many tries. What stands still by itself does so
 * in all of them. */
static void double_speed(const char *what, unsigned tries) {
  if (app()->screen == MPX_SCREEN_MUSIC) {
    for (int i = 0; i < 4; ++i)
      press(MPX_BTN_RIGHT);
  } else {
    const char *labels[8];
    press(MPX_BTN_MENU);
    (void)mpx_app_panel_labels(app(), labels, 8u);
    while (strcmp(labels[app()->panel[0].focus], "Speed") != 0)
      press(MPX_BTN_DOWN);
  }
  press(MPX_BTN_ACCEPT);
  CHECK(says("Normal"), "%s has speeds", what);
  for (int i = 0; i < 4; ++i)
    press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  eventually(runs, "it plays on");
  run_ms(500);
  for (bool calm = false; !calm; --tries) {
    const uint64_t from = g_player.position_ms, given = g_given_ms,
                   began = mpx_console_now_us();
    run_ms(4000);
    const uint64_t played = g_player.position_ms - from,
                   had = g_given_ms - given,
                   took = (mpx_console_now_us() - began) / 1000u;
    CHECK(played + 20u >= 2u * had && played <= 2u * had + 20u,
          "%u ms play %u ms of it", (unsigned)had, (unsigned)played);
    CHECK(had <= took + 100u, "%u ms cannot play for %u ms", (unsigned)took,
          (unsigned)had);
    calm = had + 250u >= took;
    if (!calm)
      printf("%7u ms  still in %u ms at twice the speed\n",
             (unsigned)(took - had), (unsigned)took);
    CHECK(calm || tries > 1u, "%s stands still every time", what);
  }
}

static bool any_room(void *ctx, uint32_t ms) {
  (void)ctx, (void)ms;
  return true;
}

/* At twice the speed, with the reserve a console with a decoder keeps, one
 * segment's connection dies without a word. The film plays on. */
static void lose_a_connection(void) {
  g_player.ahead_ms = 4000u;
  g_player.has_room = any_room;
  run_ms(5000);
  /* Once more if it stood still, as in double_speed. */
  for (int tries = 2; tries > 0; --tries) {
    server("{\"silent\":true}");
    const uint64_t from = g_player.position_ms, began = mpx_console_now_us();
    run_ms(9000);
    const uint64_t took = (mpx_console_now_us() - began) / 1000u;
    const uint64_t played = (g_player.position_ms - from) / 2u;
    const uint64_t still = took > played ? took - played : 0u;
    printf("%7u ms  still after a connection died\n", (unsigned)still);
    if (still < 500u)
      break;
    CHECK(tries > 1, "stood still for %u of %u ms", (unsigned)still,
          (unsigned)took);
  }
  g_player.ahead_ms = 0u;
  g_player.has_room = NULL;
}

static bool fetches(void) {
  return state()->wait == MPX_CONSOLE_WAIT_MEDIA && state()->playing_key[0] != '\0' &&
         state()->app.now_ms > state()->wait_since_ms + 300u;
}

/* Presses once the next segment has been on its way for a while, out of the 4
 * seconds it takes. Then it must be called off for what the press is for. */
static void during_a_segment(uint32_t button, Goal seen, const char *what,
                             Goal there) {
  run_ms(1500);
  server("{\"holdMs\":4000}");
  g_opened = 0u;
  g_press_when = fetches;
  prompt(button, seen, what);
  g_press_when = NULL;
  if (there == NULL)
    return;
  (void)until(there);
  const uint32_t ms = g_goal_us == 0u
                          ? PATIENCE_MS
                          : (uint32_t)((g_goal_us - g_pressed_us) / 1000u);
  printf("  %5u ms  until it plays that\n", (unsigned)ms);
  if (getenv("MEASURE") == NULL)
    CHECK(ms < 2000u, "%s waited for a segment: %u ms", what, (unsigned)ms);
}

static bool jumped(void) {
  const uint64_t at = g_player.position_ms;
  return playing() && (at > g_mark_ms ? at - g_mark_ms : g_mark_ms - at) > 6000u;
}

/* Puts focus on the subtitles that are not on. */
static void choose_track(void) {
  press(MPX_BTN_MENU);
  choose_row("Subtitles");
  press(MPX_BTN_ACCEPT);
  press(app()->panel[app()->panel_depth - 1u].focus == 0u ? MPX_BTN_DOWN
                                                          : MPX_BTN_UP);
}

static bool answered(void) { return spinner() || g_opened > 0u; }
static bool reopened(void) { return g_opened > 0u && played_on(); }

/* What the viewer wants of the film counts more than its next segment. */
static void journey_held(void) {
  puts("Presses while the next segment is on its way");
  sign_in();
  open_grid(0u);
  press(MPX_BTN_ACCEPT);
  eventually(on_detail, "a title opens");
  press(MPX_BTN_ACCEPT);
  g_mark_ms = 0u;
  eventually(played_on, "a picture");
  g_player.has_room = any_room;
  for (int reserve = 0; reserve <= 1; ++reserve) {
    printf("  %s a reserve\n", reserve ? "With" : "Without");
    g_player.ahead_ms = reserve ? 4000u : 0u;

    press(MPX_BTN_MENU);
    press(MPX_BTN_ACCEPT); /* Quality */
    press(app()->quality == 0u ? MPX_BTN_DOWN : MPX_BTN_UP);
    g_mark_ms = 0u;
    during_a_segment(MPX_BTN_ACCEPT, answered, "a new quality", reopened);
    choose_track();
    during_a_segment(MPX_BTN_ACCEPT, answered, "other subtitles or sound",
                     reopened);
    run_ms(500);
    g_mark_ms = g_player.position_ms;
    during_a_segment(reserve ? MPX_BTN_L1 : MPX_BTN_R1, scrubbing, "the bar moves",
                     jumped);
  }
  while (app()->hud != MPX_HUD_HIDDEN)
    press(MPX_BTN_BACK);
  during_a_segment(MPX_BTN_BACK, on_detail, "Back leaves the player", NULL);
  g_player.ahead_ms = 0u;
  g_player.has_room = NULL;
}

static void journey_speed(void) {
  puts("A film at twice the speed");
  sign_in();
  open_grid(0u);
  press(MPX_BTN_ACCEPT);
  eventually(on_detail, "a title opens");
  press(MPX_BTN_ACCEPT);
  g_mark_ms = 0u;
  eventually(played_on, "a picture");
  double_speed("a film", 3u); /* It is two minutes long. */
  lose_a_connection();
}

static void journey_play(void) {
  puts("Playing, slow server");
  /* As on a console whose decoder takes a small picture only. */
  state()->hooks.qualities[0] = (MpxQuality){300u, 256u, 192u};
  state()->hooks.qualities[1] = (MpxQuality){200u, 192u, 144u};
  state()->hooks.quality_count = 2u;
  sign_in();
  open_grid(0u);
  slow();
  prompt(MPX_BTN_ACCEPT, on_detail, "a title opens");
  prompt(MPX_BTN_ACCEPT, in_player, "Play, before the title has loaded");
  prompt(MPX_BTN_BACK, on_detail, "Back, before there is a picture");
  prompt(MPX_BTN_ACCEPT, in_player, "Play again");
  g_mark_ms = 0u;
  eventually(played_on, "a picture");
  run_ms(4000);
  prompt(MPX_BTN_PLAY_PAUSE, paused_now, "Pause");
  press(MPX_BTN_PLAY_PAUSE);
  prompt(MPX_BTN_R1, scrubbing, "R1 moves the bar");
  g_mark_ms = 30000u;
  eventually(played_on, "it plays 30 seconds on");
  g_held = MPX_BTN_R2;
  prompt(MPX_BTN_R2, scrubbing, "a trigger moves the bar");
  run_ms(1200);
  g_held = 0u;
  g_mark_ms = app()->scrub_ms;
  CHECK(g_mark_ms > 45000u, "the trigger scrubbed to %" PRIu64, g_mark_ms);
  eventually(sought, "it plays from there");
  const uint64_t at = g_player.position_ms;
  CHECK(at + 200u >= g_mark_ms && at < g_mark_ms + 5000u,
        "scrubbing lands where the bar was: %" PRIu64 " for %" PRIu64, at,
        g_mark_ms);
  prompt(MPX_BTN_MENU, panel_open, "settings open");
  press(MPX_BTN_ACCEPT); /* Quality */
  press(MPX_BTN_DOWN);
  g_opened = 0u;
  prompt(MPX_BTN_ACCEPT, spinner, "a new quality");
  CHECK(app()->quality == 1u, "the quality changed");
  CHECK(!strcmp(app()->quality_labels[1], "192x144 \xC2\xB7 200 kbps"), "to %s",
        app()->quality_labels[1]);
  CHECK(!panel_open(), "the panel makes way for the picture");
  g_mark_ms = at;
  eventually(played_on, "it plays on");
  CHECK(g_player.position_ms < at + 9000u, "from the same place");
  CHECK(g_opened == 1u, "in a new stream");
  if (app()->detail.stream_count > 0u) {
    press(MPX_BTN_MENU);
    press(MPX_BTN_DOWN);
    press(MPX_BTN_ACCEPT);
    press(app()->panel[app()->panel_depth - 1u].focus == 0u ? MPX_BTN_DOWN
                                                            : MPX_BTN_UP);
    prompt(MPX_BTN_ACCEPT, requested, "other subtitles or sound");
    eventually(spinner, "the stream starts over with them");
    CHECK(!panel_open(), "and the panel is out of the way");
    g_mark_ms = at;
    eventually(played_on, "it plays on");
  }
  no_freeze("while playing");
  const uint64_t left = g_player.position_ms;
  if (app()->hud != MPX_HUD_HIDDEN)
    press(MPX_BTN_BACK);
  if (in_player())
    prompt(MPX_BTN_BACK, on_detail, "Back leaves the player");
  run_ms(2500);
  CHECK(app()->item.view_offset_ms + 3000u > left,
        "the page knows the place: %u of %" PRIu64,
        (unsigned)app()->item.view_offset_ms, left);
}

static char g_key[MPX_APP_KEY_MAX];
static bool counts_down(void) { return says("Up Next in ") && says("Play Now"); }
static bool next_plays(void) {
  return playing() && strcmp(app()->playing.rating_key, g_key) != 0;
}

/* To two seconds before the end of the 120 second fixture. */
static void run_to_end(void) {
  g_mark_ms = 100u;
  eventually(played_on, "it plays");
  app()->player_dur_ms = 118000u; /* The bar ends where the clip does. */
  g_held = MPX_BTN_R2;
  press(MPX_BTN_R2);
  while (app()->scrub_ms < 118000u && g_held != 0u)
    frame();
  g_held = 0u;
}

static void journey_episodes(void) {
  puts("One episode after another");
  sign_in();
  open_grid(shows());
  press(MPX_BTN_ACCEPT);
  eventually(detail_ready, "a show");
  settle();
  press(MPX_BTN_ACCEPT);
  eventually(playing, "Play finds its first episode");
  MpxCatalogItem first = app()->playing;
  CHECK(first.type == MPX_ITEM_EPISODE, "an episode plays");
  memcpy(g_key, first.rating_key, sizeof(g_key));
  run_to_end();
  /* A little back from there, as a finger on the bar would. */
  mpx_page_player_scrub(app(), 114u, 118u);
  eventually(counts_down, "Up Next counts down");
  eventually(next_plays, "the next one follows");
  const MpxCatalogItem second = app()->playing;
  printf("  S%uE%u then S%uE%u\n", (unsigned)first.season,
         (unsigned)first.episode, (unsigned)second.season,
         (unsigned)second.episode);
  CHECK(second.season > first.season ||
            (second.season == first.season && second.episode > first.episode),
        "in order");
  /* The first season has two. The show goes on with the next season. */
  memcpy(g_key, second.rating_key, sizeof(g_key));
  mpx_page_player_scrub(app(), 1u, 1u); /* To the very end. */
  eventually(next_plays, "then the next season");
  CHECK(app()->playing.season == second.season + 1u, "season %u",
        (unsigned)app()->playing.season);
  for (int i = 0; i < 4 && in_player(); ++i)
    press(MPX_BTN_BACK);
  CHECK(on_detail(), "Back returns to the show, not to the last episode");
}

static bool asks(void) { return in_player() && says("Playback stopped"); }
static bool asks_no_more(void) { return in_player() && !says("Playback stopped"); }
static bool chapters_shown(void) {
  return app()->hud == MPX_HUD_CHAPTERS && says("Chapters") && says("The Signal");
}
static bool tells_info(void) {
  return says("Get Info") && says("Container") && says("H.264");
}
static bool on_title(void) { return on_detail() && app()->panel_depth == 0u; }

static void journey_trouble(void) {
  puts("Chapters, a video that breaks off, and what it is made of");
  sign_in();
  open_grid(0u);
  press(MPX_BTN_ACCEPT);
  eventually(detail_ready, "a title");
  press(MPX_BTN_ACCEPT);
  g_mark_ms = 2500u;
  eventually(played_on, "it plays");
  for (int i = 0; i < 3 && app()->hud != MPX_HUD_CHAPTERS; ++i)
    press(MPX_BTN_DOWN);
  eventually(chapters_shown, "Down shows its chapters");
  press(MPX_BTN_RIGHT);
  g_mark_ms = 30500u;
  press(MPX_BTN_ACCEPT);
  eventually(played_on, "it goes on from the second one");
  CHECK(g_player.position_ms < 40000u, "and not further");
  for (int i = 0; i < 2; ++i) {
    server("{\"broken\":true}");
    eventually(spinner, "it waits for the server");
    gives_up(asks, "it stops and asks");
    const uint64_t at = app()->player_pos_ms;
    CHECK(at >= 2500u, "at its place: %u", (unsigned)at);
    server("{\"broken\":false}");
    const uint8_t quality = app()->quality;
    if (i == 1)
      press(MPX_BTN_RIGHT);
    prompt(MPX_BTN_ACCEPT, asks_no_more, i == 0 ? "Try Again" : "Lower Quality");
    g_mark_ms = at + 1000u;
    eventually(played_on, "it goes on from there");
    CHECK(g_player.position_ms < at + 20000u, "not from further on");
    CHECK(app()->quality == quality + i, "quality %u", (unsigned)app()->quality);
  }
  for (int i = 0; i < 4 && in_player(); ++i)
    press(MPX_BTN_BACK);
  prompt(MPX_BTN_MENU, panel_open, "its options");
  while (!mpx_panel_focused(app(), "Get Info"))
    press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  eventually(tells_info, "Get Info");
  press(MPX_BTN_BACK);
  prompt(MPX_BTN_BACK, on_title, "Back closes them");
}

static bool song_plays(void) {
  return app()->music_on && g_player.state == MPX_PLAYER_PLAYING &&
         g_player.position_ms > g_mark_ms && !app()->player_waiting;
}
static bool plays_it(const char *title) {
  return !strcmp(app()->playing.title, title) && song_plays();
}
static bool plays_first(void) { return plays_it("Third Harmonic"); }
static bool plays_second(void) { return plays_it("Slow Envelope"); }
static bool plays_third(void) { return plays_it("Carrier Wave"); }
static bool on_album(void) {
  return app()->screen == MPX_SCREEN_ALBUM &&
         app()->grid.list.load == MPX_LOAD_READY && says("Third Harmonic");
}
static bool album_ready(void) {
  return app()->screen == MPX_SCREEN_ALBUM &&
         app()->grid.list.load == MPX_LOAD_READY;
}
static bool on_home(void) {
  return app()->screen == MPX_SCREEN_HOME && !app()->menu_open;
}
static bool in_large(void) { return app()->screen == MPX_SCREEN_MUSIC; }
static bool silent(void) { return !app()->music_on; }
static bool song_stopped(void) {
  return app()->player_failed != MPX_FAILURE_NONE && says("The music stopped");
}
static bool closed(void) { return state()->playing_key[0] == '\0'; }

static void journey_music(void) {
  puts("Music, while going on browsing");
  sign_in();
  uint16_t library = 0u;
  while (app()->libraries[library].type != MPX_ITEM_ARTIST)
    ++library;
  open_grid(library);
  prompt(MPX_BTN_ACCEPT, on_detail, "an artist opens");
  eventually(detail_ready, "with the albums");
  while (app()->row == 0u)
    press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  eventually(on_album, "an album lists its tracks");
  press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  g_mark_ms = 300u;
  eventually(plays_first, "a track plays");
  CHECK(on_album() && g_player.ts.audio_pes_count > 0u &&
            g_player.ts.video_pes_count == 0u && g_player.ts.video_bytes == 0u,
        "on its page, and nothing but sound arrives");
  eventually(plays_second, "the next one follows by itself");
  go(MPX_MENU_HOME, 0u);
  g_mark_ms = g_player.position_ms + 700u;
  slow();
  for (int i = 0; i < 6; ++i)
    press(i % 2 ? MPX_BTN_UP : MPX_BTN_DOWN);
  eventually(plays_second, "it plays on while Home is browsed, slow server");
  no_freeze("while it plays");
  server("{\"delayMs\":0}");
  prompt(MPX_BTN_PLAY_PAUSE, paused_now, "Play/Pause belongs to the music");
  const uint64_t at = g_player.position_ms;
  run_ms(800);
  CHECK(g_player.position_ms < at + 100u, "it stays where it is");
  CHECK(on_home(), "and the page as well");
  press(MPX_BTN_PLAY_PAUSE);
  g_mark_ms = at + 300u;
  eventually(plays_second, "and goes on");
  for (int i = 0; i < 20 && !app()->on_song; ++i)
    press(MPX_BTN_DOWN);
  CHECK(app()->on_song, "Down leads to the bar in the end");
  press(MPX_BTN_UP);
  CHECK(!app()->on_song && on_home(), "Up leaves it");
  press(MPX_BTN_DOWN);
  prompt(MPX_BTN_ACCEPT, in_large, "the bar opens the song that plays");
  g_mark_ms = 300u;
  press(MPX_BTN_R1);
  eventually(plays_third, "R1 goes on to the next");
  server("{\"broken\":true}");
  gives_up(song_stopped, "a track that breaks off says so");
  server("{\"broken\":false}");
  press(MPX_BTN_ACCEPT);
  eventually(plays_third, "Play goes on with it");
  prompt(MPX_BTN_BACK, on_home, "Back leaves it playing");
  CHECK(app()->music_on, "the music is still there");
  open_grid(0u);
  press(MPX_BTN_ACCEPT);
  eventually(detail_ready, "a film");
  press(MPX_BTN_ACCEPT);
  eventually(playing, "plays in place of the music");
  CHECK(silent() && g_player.ts.video_pes_count > 0u, "which has ended");
  while (in_player())
    press(MPX_BTN_BACK);
  open_grid(library);
  press(MPX_BTN_ACCEPT);
  eventually(detail_ready, "the artist again");
  press(MPX_BTN_ACCEPT);
  g_mark_ms = 100u;
  eventually(plays_first, "Play starts with the first track");
  prompt(MPX_BTN_BACK, on_grid, "back to the library");
  go(MPX_MENU_SONG, 0u);
  CHECK(in_large(), "the menu leads to it as well");
  for (int i = 0; i < 4; ++i)
    press(MPX_BTN_R1);
  eventually(silent, "past the last track it ends");
  eventually(closed, "and is closed");
  CHECK(on_grid(), "back where it was opened from");
}

static bool plays_book(void) { return plays_it("Low Water"); }
static bool plays_year(void) { return plays_it("The Whole Year Aloud"); }
static bool lists_chapters(void) {
  return mpx_panel_top(app()) == MPX_PANEL_CHAPTERS && says("Tide 1");
}
static void journey_book(void) {
  puts("A spoken book, in tracks of 90 minutes and of 31 hours");
  sign_in();
  server("{\"place\":3000000}");
  uint16_t library = 0u;
  while (app()->libraries[library].type != MPX_ITEM_ARTIST)
    ++library;
  open_grid(library);
  press(MPX_BTN_RIGHT);
  press(MPX_BTN_ACCEPT);
  eventually(detail_ready, "who reads it");
  press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  eventually(album_ready, "the book");
  press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  g_mark_ms = 3001000u;
  eventually(plays_book, "it goes on where it was left, 50 minutes in");
  CHECK(g_player.position_ms < 3010000u, "at %u",
        (unsigned)g_player.position_ms);
  /* 64 parts are listed at a time, and there are 5400. */
  g_mark_ms = g_player.position_ms + 3000u;
  eventually(plays_book, "and on");
  const uint64_t left = g_player.position_ms;
  while (!app()->on_song)
    press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  char rest[24] = "-";
  (void)mpx_format_clock(5400000u - app()->player_pos_ms, rest + 1,
                         sizeof(rest) - 1u);
  CHECK(app()->player_dur_ms == 5400000u && says(rest),
        "with how much is left of its hour and a half: %s", rest);
  press(MPX_BTN_BACK);
  while (app()->on_song || app()->grid.list.focus > 0u)
    press(MPX_BTN_UP);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  g_mark_ms = 500u;
  eventually(plays_year, "the next one, of 31 hours, plays too");
  while (!in_large()) {
    press(MPX_BTN_DOWN);
    if (app()->on_song)
      press(MPX_BTN_ACCEPT);
  }
  press(MPX_BTN_RIGHT);
  prompt(MPX_BTN_ACCEPT, lists_chapters, "its chapters");
  for (int i = 0; i < 122; ++i)
    press(MPX_BTN_DOWN);
  CHECK(says("Tide 123"), "one more than a day in");
  press(MPX_BTN_ACCEPT);
  g_mark_ms = 109800500u;
  eventually(plays_year, "plays from there");
  CHECK(g_player.position_ms < 109810000u && says("30:30:"), "at %u",
        (unsigned)g_player.position_ms);
  double_speed("a book", 6u);
  press(MPX_BTN_UP);
  g_held = MPX_BTN_LEFT;
  press(MPX_BTN_LEFT);
  run_ms(4000);
  g_held = 0u;
  const uint64_t to = app()->scrub_ms;
  CHECK(app()->scrubbing && to + 3600000u < 109800000u,
        "Left held on the bar runs back by hours: to %u s", (unsigned)(to / 1000u));
  run_ms(800); /* It goes there once the bar has rested. */
  g_mark_ms = to + 500u;
  eventually(plays_year, "and plays from where it is let go");
  CHECK(g_player.position_ms < to + 10000u, "not further on");
  CHECK(g_player.speed_milli == 2000, "still twice as fast");
  prompt(MPX_BTN_BACK, album_ready, "back to the book");
  press(MPX_BTN_UP);
  press(MPX_BTN_ACCEPT);
  g_mark_ms = left;
  eventually(plays_book, "back to the first, where it was just left");
  while (!in_large()) {
    press(MPX_BTN_DOWN);
    if (app()->on_song)
      press(MPX_BTN_ACCEPT);
  }
  press(MPX_BTN_L1);
  run_ms(1500);
  CHECK(g_player.position_ms < 5000u, "Previous leads to its beginning: %u",
        (unsigned)g_player.position_ms);
  g_mark_ms = g_player.position_ms + 1000u;
  eventually(plays_book, "which plays, too");
  CHECK(g_player.position_ms < 10000u, "from there");
}

/* What has focus, for comparing before and after. */
typedef struct Place {
  MpxScreen screen;
  uint8_t row, tab, col;
  uint32_t focus;
  char key[MPX_APP_KEY_MAX];
} Place;

static Place place(void) {
  const MpxApp *a = app();
  const MpxCatalogItem *item = mpx_app_focused_item(a);
  Place at = {.screen = a->screen,
              .row = a->screen == MPX_SCREEN_HOME ? a->home_row : a->row,
              .tab = a->tab,
              .focus = a->screen == MPX_SCREEN_GUIDE ? a->guide.focus : 0u};
  if (item != NULL)
    memcpy(at.key, item->rating_key, sizeof(at.key));
  return at;
}

static void there_and_back(const char *what) {
  settle();
  const Place from = place();
  press(MPX_BTN_ACCEPT);
  settle();
  CHECK(app()->screen != from.screen || app()->stack_depth > 0u,
        "%s opens something", what);
  press(MPX_BTN_BACK);
  settle();
  const Place to = place();
  CHECK(from.screen == to.screen && from.row == to.row && from.tab == to.tab &&
            from.focus == to.focus && !strcmp(from.key, to.key),
        "Back to %s: screen %d row %u tab %u '%s', was %d %u %u '%s'", what,
        (int)to.screen, (unsigned)to.row, (unsigned)to.tab, to.key,
        (int)from.screen, (unsigned)from.row, (unsigned)from.tab, from.key);
  printf("     ok     Back to %s\n", what);
}

static void journey_back(void) {
  puts("Back lands where you were");
  sign_in();
  press(MPX_BTN_DOWN);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_RIGHT);
  there_and_back("a shelf on Home");
  go(MPX_MENU_LIBRARY, 0u);
  settle();
  press(MPX_BTN_RIGHT);
  there_and_back("a shelf in a library");
  open_grid(0u);
  press(MPX_BTN_RIGHT);
  there_and_back("a library");
  press(MPX_BTN_ACCEPT);
  settle();
  while (app()->row < app()->shelf_count &&
         app()->shelves[app()->shelf_count - 1u].list.total > 0u)
    press(MPX_BTN_DOWN);
  if (mpx_app_focused_item(app())->type == MPX_ITEM_MOVIE &&
      app()->row > 0u && app()->shelves[app()->row - 1u].items[0].type ==
                             MPX_ITEM_MOVIE)
    there_and_back("a related title");
  open_grid(shows());
  press(MPX_BTN_ACCEPT);
  settle();
  press(MPX_BTN_DOWN);
  press(MPX_BTN_RIGHT);
  there_and_back("a show's second season");
  go(MPX_MENU_SEARCH, 0u);
  press(MPX_BTN_RIGHT); /* b, then right, down, down: o */
  press(MPX_BTN_RIGHT);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  settle();
  CHECK(app()->shelf_count > 0u, "'%s' finds something", app()->query);
  for (int i = 0; i < 6 && app()->row == 0u; ++i)
    press(MPX_BTN_RIGHT);
  if (app()->row < app()->shelf_count)
    press(MPX_BTN_DOWN);
  if (app()->shelves[app()->row - 1u].list.total > 1u)
    press(MPX_BTN_RIGHT);
  there_and_back("a search result");
}

static char g_typed[32];
static bool typed(void) { return !strcmp(app()->query, g_typed); }
static bool results(void) {
  return app()->shelf_count > 0u && app()->shelves_load == MPX_LOAD_READY &&
         app()->search_due_ms == 0u;
}
static bool on_results(void) { return app()->row > 0u; }

static bool finds_ana(void) {
  for (size_t i = 0u; i < app()->shelf_count; ++i)
    if (!strcmp(app()->shelves[i].list.heading, "People"))
      return app()->shelves[i].list.total == 1u &&
             !strcmp(app()->shelves[i].items[0].subtitle,
                     "Movies \xC2\xB7 TV Shows");
  return false;
}
static bool in_both(void) {
  return app()->shelf_count == 2u && app()->shelves[0].list.total > 0u &&
         app()->shelves[1].list.total > 0u;
}

static void journey_search(void) {
  puts("Searching, slow server");
  sign_in();
  slow();
  go(MPX_MENU_SEARCH, 0u);
  press(MPX_BTN_RIGHT);
  press(MPX_BTN_RIGHT);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_DOWN);
  strcpy(g_typed, "o");
  prompt(MPX_BTN_ACCEPT, typed, "the first letter");
  run_ms(600); /* The search for it is on its way. */
  for (int i = 0; i < 3; ++i)
    moves(MPX_BTN_RIGHT, "the next key");
  strcpy(g_typed, "or");
  prompt(MPX_BTN_ACCEPT, typed, "the second letter");
  eventually(results, "results");
  CHECK(typed(), "for what was typed");
  prompt(MPX_BTN_RIGHT, on_results, "Right leads to the results");
  prompt(MPX_BTN_ACCEPT, on_detail, "a result opens");
  no_freeze("while searching");
  server("{\"delayMs\":0}");
  go(MPX_MENU_SEARCH, 0u);
  /* "ana": n is two rows down and one to the right of a. */
  press(MPX_BTN_ACCEPT);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_RIGHT);
  press(MPX_BTN_ACCEPT);
  press(MPX_BTN_LEFT);
  press(MPX_BTN_UP);
  press(MPX_BTN_UP);
  press(MPX_BTN_ACCEPT);
  eventually(finds_ana, "Ana Reyes, once for both libraries she is in");
  while (app()->row == 0u)
    press(MPX_BTN_RIGHT);
  while (strcmp(app()->shelves[app()->row - 1u].list.heading, "People"))
    press(MPX_BTN_DOWN);
  prompt(MPX_BTN_ACCEPT, on_detail, "her page opens");
  eventually(in_both, "with a shelf of each");
  press(MPX_BTN_ACCEPT);
  eventually(detail_ready, "a film she is in");
  while (app()->row == 0u ||
         strcmp(app()->shelves[app()->row - 1u].list.heading, "Cast"))
    press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  eventually(in_both, "from its cast, films and shows as well");
  CHECK(app()->item.type == MPX_ITEM_PERSON && app()->row == 1u,
        "with focus on the first");
}

static const char *g_letter;
static bool letter_on(void) { return says(g_letter); }
static bool in_cyrillic(void) {
  return app()->keys == MPX_KEYS_CYRILLIC && says("ж");
}
static bool in_latin(void) {
  return app()->keys == MPX_KEYS_LATIN && says("w");
}

/* The key that a letter is drawn on. */
static uint32_t key_of(const char *letter) {
  const MpxRect r = text_at(letter);
  for (size_t i = 0u; i < app()->touch.count; ++i) {
    const MpxTouchTarget *t = &app()->touch.targets[i];
    if (t->kind == MPX_TOUCH_KEY && r.x + r.w / 2 >= t->rect.x &&
        r.x + r.w / 2 < t->rect.x + t->rect.w && r.y + r.h / 2 >= t->rect.y &&
        r.y + r.h / 2 < t->rect.y + t->rect.h)
      return t->index;
  }
  CHECK(false, "'%s' is on a key", letter);
  return 0u;
}

/* Along the keyboard to a key, one arrow at a time. */
static void steer(uint32_t key) {
  for (int i = 0; i < 30 && app()->key_index != key; ++i) {
    const MpxRect at = touch_at(MPX_TOUCH_KEY, app()->key_index),
                  to = touch_at(MPX_TOUCH_KEY, key);
    press(to.y + to.h <= at.y   ? MPX_BTN_UP
          : to.y >= at.y + at.h ? MPX_BTN_DOWN
          : to.x < at.x         ? MPX_BTN_LEFT
                                : MPX_BTN_RIGHT);
  }
  CHECK(app()->key_index == key, "key %u is reached", (unsigned)key);
}

static void journey_letters(void) {
  puts("Searching for a Russian title, slow server");
  server("{\"title\":\"Сталкер\"}");
  sign_in();
  slow();
  go(MPX_MENU_SEARCH, 0u);
  CHECK(app()->keys == MPX_KEYS_LATIN, "one Russian title among many");
  steer(MPX_KEY_ALPHABET);
  prompt(MPX_BTN_ACCEPT, in_cyrillic, "the Cyrillic keys");
  static const char *const letters[] = {"с", "т", "а", "л"};
  g_typed[0] = '\0';
  for (size_t i = 0u; i < 4u; ++i) {
    steer(key_of(letters[i]));
    strcat(g_typed, letters[i]);
    prompt(MPX_BTN_ACCEPT, typed, "a letter");
  }
  eventually(results, "results");
  CHECK(typed() && says("Сталкер"), "the title, for what was typed");
  while (app()->row == 0u)
    press(MPX_BTN_RIGHT);
  prompt(MPX_BTN_ACCEPT, on_detail, "it opens");
  server("{\"delayMs\":0}");
  eventually(detail_ready, "all of it");
  CHECK(!strcmp(app()->item.title, "Сталкер"), "the same: %s",
        app()->item.title);
  press(MPX_BTN_BACK);
  CHECK(app()->screen == MPX_SCREEN_SEARCH && typed() && in_cyrillic(),
        "Back finds the search as it was");
  slow();
  press(MPX_BTN_BACK); /* From the results to the keys. */
  strcpy(g_typed, "ста");
  prompt(MPX_BTN_BACK, typed, "Back deletes one letter");

  /* The same with a finger, in the alphabet of the last time. */
  server("{\"delayMs\":0}");
  go(MPX_MENU_HOME, 0u);
  go(MPX_MENU_SEARCH, 0u);
  CHECK(until(in_cyrillic) < PATIENCE_MS, "still Cyrillic");
  g_typed[0] = '\0';
  for (size_t i = 0u; i < 3u; ++i) {
    g_letter = letters[i];
    CHECK(until(letter_on) < PATIENCE_MS, "the keys");
    strcat(g_typed, letters[i]);
    taps(touch_at(MPX_TOUCH_KEY, key_of(letters[i])), typed, "a tapped letter");
  }
  taps(touch_at(MPX_TOUCH_KEY, MPX_KEY_ALPHABET), in_latin,
       "one tap back to Latin");
  eventually(results, "results");
  taps(touch_at(MPX_TOUCH_TILE, 0u), on_detail, "a tap opens it");
  CHECK(!strcmp(app()->item.title, "Сталкер"), "it is %s", app()->item.title);
  no_freeze("while searching");
}

static bool in_korean(void) {
  return app()->keys == MPX_KEYS_KOREAN && says("ㅎ");
}
static bool on_keys(void) { return app()->row == 0u; }

static void journey_korean(void) {
  puts("Searching for a Korean title, slow server");
  server("{\"title\":\"기생충\"}");
  sign_in();
  slow();
  go(MPX_MENU_SEARCH, 0u);
  steer(MPX_KEY_ALPHABET);
  for (int i = 0; i < MPX_KEYS_COUNT && !in_korean(); ++i)
    press(MPX_BTN_ACCEPT);
  CHECK(in_korean(), "the Korean keys");
  static const struct {
    const char *key, *text;
  } keys[] = {{"ㄱ", "ㄱ"}, {"ㅣ", "기"}, {"ㅅ", "깃"}, {"ㅐ", "기새"},
              {"ㅇ", "기생"}, {"ㅊ", "기생ㅊ"}};
  for (size_t i = 0u; i < sizeof(keys) / sizeof(keys[0]); ++i) {
    strcpy(g_typed, keys[i].text);
    steer(key_of(keys[i].key));
    prompt(MPX_BTN_ACCEPT, typed, "a letter goes in its place");
  }
  eventually(results, "results before the word is finished");
  CHECK(typed() && says("기생충"), "the title, for '%s'", app()->query);
  while (app()->row == 0u)
    press(MPX_BTN_RIGHT);
  prompt(MPX_BTN_ACCEPT, on_detail, "it opens");
  CHECK(!strcmp(app()->item.title, "기생충"), "it is %s", app()->item.title);
  press(MPX_BTN_BACK);
  prompt(MPX_BTN_BACK, on_keys, "Back to the keys");
  strcpy(g_typed, "기생");
  prompt(MPX_BTN_BACK, typed, "Back takes the last letter");
  strcpy(g_typed, "기");
  prompt(MPX_BTN_BACK, typed, "and then the syllable before it");
  no_freeze("while searching");
}

static bool guide_ready(void) {
  return app()->screen == MPX_SCREEN_GUIDE &&
         app()->guide.load == MPX_LOAD_READY && app()->guide.window_s != 0u &&
         mpx_guide_row(app(), app()->guide.focus) != NULL;
}
static bool tuning(void) { return app()->request.kind == MPX_REQUEST_TUNE; }
static bool on_guide(void) {
  return app()->screen == MPX_SCREEN_GUIDE && !tuning();
}
static bool behind_live(void) { return says(" behind live"); }
static bool says_live(void) { return says("LIVE") && !behind_live(); }

static bool on_photo_shelf(void) {
  return app()->screen == MPX_SCREEN_LIBRARY && app()->tab == MPX_TAB_RECOMMENDED &&
         app()->shelf_count > 0u && app()->shelves[0].list.load == MPX_LOAD_READY &&
         mpx_app_focused_item(app()) != NULL;
}
static bool on_photos(void) {
  return (app()->screen == MPX_SCREEN_LIST ||
          (app()->screen == MPX_SCREEN_LIBRARY && app()->tab == MPX_TAB_LIBRARY)) &&
         app()->grid.list.load == MPX_LOAD_READY;
}
static bool photo_ready(void) {
  return app()->screen == MPX_SCREEN_PHOTO &&
         app()->photo.load == MPX_LOAD_READY && app()->photo.tiles > 0u;
}

static void journey_photos(void) {
  puts("An album of photos");
  sign_in();
  uint16_t library = 0u;
  while (app()->libraries[library].type != MPX_ITEM_PHOTO)
    ++library;
  mpx_nav_open_library(app(), library);
  eventually(on_photo_shelf, "what was added lately");
  press(MPX_BTN_RIGHT);
  press(MPX_BTN_ACCEPT);
  eventually(photo_ready, "a photo of a shelf fills the screen");
  press(MPX_BTN_BACK);
  eventually(on_photo_shelf, "Back to the shelf");
  CHECK(app()->shelves[0].list.focus == 1u, "on that photo");
  press(MPX_BTN_R1);
  eventually(on_photos, "its albums");
  while (app()->row < 2u)
    press(MPX_BTN_DOWN);
  CHECK(app()->grid.list.total == 4u,
        "a video and an album lie between two photos");
  press(MPX_BTN_ACCEPT);
  eventually(photo_ready, "the first of them");
  CHECK(says("1 of 2"), "which are counted without them");
  press(MPX_BTN_RIGHT);
  eventually(photo_ready, "past both to the other");
  CHECK(app()->grid.list.focus == 3u && says("2 of 2"), "the last one");
  press(MPX_BTN_BACK);
  press(MPX_BTN_LEFT);
  CHECK(app()->grid.items[2].type == MPX_ITEM_PHOTO_ALBUM && says("Test Images"),
        "the album between them");
  press(MPX_BTN_ACCEPT);
  eventually(on_photos, "what is in it");
  const uint32_t photos = app()->grid.list.total;
  CHECK(photos == 3u && app()->row == 0u && says("Play"), "%u in it, under Play",
        (unsigned)photos);
  press(MPX_BTN_ACCEPT);
  eventually(photo_ready, "which shows the first photo");
  press(MPX_BTN_BACK);
  press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  eventually(photo_ready, "a photo fills the screen");
  CHECK(says("1 of 2"), "with its number");
  char first[MPX_APP_PATH_MAX];
  memcpy(first, app()->photo.path, sizeof(first));
  const uint8_t tiles = app()->photo.tiles;
  printf("        %ux%u in %u tiles\n", app()->photo.w, app()->photo.h, tiles);
  press(MPX_BTN_RIGHT);
  eventually(photo_ready, "the next one");
  CHECK(strcmp(first, app()->photo.path) != 0 && says("2 of 2") &&
            app()->photo.tiles == tiles,
        "is another, and the first was dropped");
  press(MPX_BTN_RIGHT);
  run_ms(3500);
  CHECK(photo_ready() && !says("2 of 2"), "it is the last, and the caption goes");
  press(MPX_BTN_BACK);
  run_ms(500);
  CHECK(on_photos() && app()->grid.list.focus == 1u && app()->photo.tiles == 0u,
        "Back leads to the one that was last shown");
  press(MPX_BTN_RIGHT);
  CHECK(says("Harbor Walk"), "a home video beside them");
  prompt(MPX_BTN_ACCEPT, on_detail, "has a page of its own");
  CHECK(app()->item.art[0] != '\0', "with its own picture behind it");
  prompt(MPX_BTN_ACCEPT, in_player, "and plays");
  g_mark_ms = 3000u;
  eventually(played_on, "for a while");
  if (app()->hud != MPX_HUD_HIDDEN)
    press(MPX_BTN_BACK);
  if (in_player())
    prompt(MPX_BTN_BACK, on_detail, "Back leaves the player");
  /* From the server: the page asks again, as for any title. */
  run_ms(2500);
  CHECK(app()->item.view_offset_ms >= 3000u && says("Resume"),
        "which kept its place: %u", (unsigned)app()->item.view_offset_ms);
  press(MPX_BTN_BACK);
  eventually(on_photos, "Back to the album");
  no_freeze("among photos");
}

static void journey_live(void) {
  puts("Live TV");
  sign_in();
  go(MPX_MENU_LIVE, 0u);
  eventually(guide_ready, "the guide");
  CHECK(app()->guide.dvr_count == 2u && app()->guide.channel_count == 4u,
        "channels of both DVRs: %u from %u",
        (unsigned)app()->guide.channel_count, (unsigned)app()->guide.dvr_count);
  slow();
  prompt(MPX_BTN_ACCEPT, tuning, "a channel shows that it tunes");
  prompt(MPX_BTN_BACK, on_guide, "Back calls it off");
  moves(MPX_BTN_DOWN, "and the guide goes on");
  server("{\"delayMs\":0}");
  while (app()->guide.focus + 1u < app()->guide.channel_count)
    press(MPX_BTN_DOWN); /* The other DVR's. */
  press(MPX_BTN_ACCEPT);
  eventually(playing, "the other DVR's channel plays");
  const uint64_t begin = g_player.position_ms;
  printf("  begins %u ms behind the newest\n",
         (unsigned)(g_player.live_newest_ms - begin));
  CHECK(g_player.live_newest_ms - begin <= 8000u, "near live");
  run_ms(1500);
  press(MPX_BTN_UP);
  CHECK(until(says_live) < PATIENCE_MS, "it says Live");
  press(MPX_BTN_R1);
  CHECK(!app()->scrubbing, "forward has nowhere to go");
  const uint64_t before = g_player.position_ms;
  prompt(MPX_BTN_L1, behind_live, "L1 says how far behind");
  run_ms(1500);
  CHECK(g_player.position_ms + 7000u < before && playing(),
        "ten seconds back: %" PRIu64 " was %" PRIu64, g_player.position_ms,
        before);
  CHECK(behind_live(), "and it stays behind");
  press(MPX_BTN_R1);
  run_ms(1500);
  press(MPX_BTN_UP);
  CHECK(playing() && until(says_live) < PATIENCE_MS, "R1 returns to live");
  press(MPX_BTN_PLAY_PAUSE);
  CHECK(app()->player_paused, "a channel pauses");
  run_ms(4500);
  CHECK(behind_live(), "and falls behind");
  press(MPX_BTN_PLAY_PAUSE);
  g_mark_ms = g_player.position_ms + 1500u;
  eventually(played_on, "and plays on from there");
  server("{\"broken\":true}");
  gives_up(asks, "a channel that breaks off asks");
  server("{\"broken\":false}");
  char before_it[sizeof(app()->stream_path)];
  memcpy(before_it, app()->stream_path, sizeof(before_it));
  prompt(MPX_BTN_ACCEPT, asks_no_more, "Try Again");
  eventually(playing, "it plays again");
  CHECK(strcmp(app()->stream_path, before_it) != 0, "in a session of its own");
  g_mark_ms = g_player.position_ms + 1000u;
  eventually(played_on, "and goes on");
  for (int i = 0; i < 4 && in_player(); ++i)
    press(MPX_BTN_BACK);
  CHECK(app()->screen == MPX_SCREEN_GUIDE &&
            app()->guide.focus + 1u == app()->guide.channel_count,
        "Back returns to the channel in the guide");
}

static bool on_second(void) { return app()->grid.list.focus == 1u; }

static void journey_touch(void) {
  puts("With a finger only, slow server");
  sign_in();
  open_grid(0u);
  settle();
  slow();
  taps(touch_at(MPX_TOUCH_TILE, 1u), on_detail, "a tap opens a title");
  CHECK(on_second(), "the one under the finger");
  taps(text_at("Back"), on_grid, "Back, before the title has loaded");
  taps(touch_at(MPX_TOUCH_TILE, 1u), on_detail, "the title again");
  taps(text_at("Play"), in_player, "Play, before the title has loaded");
  taps(text_at("Back"), on_detail, "Back, before there is a picture");
  server("{\"delayMs\":0}");
  go(MPX_MENU_LIVE, 0u);
  eventually(guide_ready, "the guide");
  slow();
  taps(touch_at(MPX_TOUCH_GUIDE, 1u), tuning, "a channel shows that it tunes");
  taps(text_at("Back"), on_guide, "Back calls it off");
  no_freeze("while touching");
}

static bool in_lobby(void) {
  return app()->screen == MPX_SCREEN_ROOM && app()->room_linked;
}
static bool lobby_shown(void) { return app()->screen == MPX_SCREEN_ROOM; }

static void journey_room(void) {
  puts("Watch Together, slow server");
  sign_in();
  open_grid(0u);
  press(MPX_BTN_ACCEPT);
  settle();
  slow();
  press(MPX_BTN_RIGHT);
  prompt(MPX_BTN_ACCEPT, lobby_shown, "the lobby opens");
  eventually(in_lobby, "the room is joined");
  run_ms(1000);
  no_freeze("while joining");
  server("{\"delayMs\":0}");
  press(MPX_BTN_PLAY_PAUSE);
  g_mark_ms = 1500u;
  eventually(played_on, "Start plays it");
  server("{\"broken\":true}");
  gives_up(asks, "a video that breaks off asks");
  run_ms(MPX_STANDS_MS + 500);
  const uint64_t stood = app()->standstill.position_ms;
  CHECK(app()->standstill.nobody, "nobody in the room has a picture");
  server("{\"broken\":false}");
  if (asks()) /* It also tries by itself. */
    prompt(MPX_BTN_ACCEPT, asks_no_more, "Try Again");
  g_mark_ms = stood + 1000u;
  eventually(played_on, "the room goes back to where the picture stopped");
  CHECK(g_player.position_ms < stood + 15000u, "and not on from its clock: %u",
        (unsigned)g_player.position_ms);
  server("{\"broken\":true}");
  gives_up(asks, "it asks again");
  server("{\"broken\":false}");
  press(MPX_BTN_RIGHT);
  press(MPX_BTN_RIGHT);
  prompt(MPX_BTN_ACCEPT, in_lobby, "Back to Room");
  CHECK(app()->in_room && state()->plex.ws_connected, "still in the room");
  slow();
  prompt(MPX_BTN_BACK, on_detail, "Back leaves it");
  run_ms(2500);
  CHECK(!state()->plex.ws_connected && !app()->in_room, "and hangs up");
  no_freeze("while leaving");
}

static bool people_named(void) { return says("Room"); }
static bool together_named(void) { return says("Watch Together"); }
static bool people_shown(void) {
  return says("1 viewer") && says("(You)") && says("Ready") && says("Leave Room");
}
static bool friends_shown(void) {
  return app()->panel_depth == 2u && app()->people_count > 0u;
}
static bool invited(void) {
  return app()->request.kind == MPX_REQUEST_NONE && app()->people[0].chosen;
}
static bool hung_up(void) {
  return !state()->plex.ws_connected && g_player.state == MPX_PLAYER_IDLE;
}

static void journey_people(void) {
  puts("A room made in the player, slow server");
  sign_in();
  open_grid(0u);
  press(MPX_BTN_ACCEPT);
  settle();
  press(MPX_BTN_ACCEPT);
  g_mark_ms = 1000u;
  eventually(played_on, "a film plays alone");
  press(MPX_BTN_R1);
  g_mark_ms = 30000u;
  eventually(played_on, "further on");
  slow();
  press(MPX_BTN_UP);
  prompt(MPX_BTN_LEFT, together_named, "Watch Together beside settings");
  const uint64_t left = g_player.position_ms;
  prompt(MPX_BTN_ACCEPT, lobby_shown, "opens the lobby of the film");
  eventually(in_lobby, "the room is joined");
  run_ms(1000);
  CHECK(says("Resume"), "which goes on from where it was");
  no_freeze("while joining");
  server("{\"delayMs\":0}");
  press(MPX_BTN_ACCEPT);
  g_mark_ms = left;
  eventually(played_on, "and plays there");
  CHECK(g_player.position_ms < left + 15000u, "and not far on: %u of %u",
        (unsigned)g_player.position_ms, (unsigned)left);
  CHECK(app()->player_in_room, "in the room");
  press(MPX_BTN_UP);
  prompt(MPX_BTN_LEFT, people_named, "people beside settings");
  prompt(MPX_BTN_ACCEPT, panel_open, "open a panel");
  eventually(people_shown, "with who is here");
  press(MPX_BTN_ACCEPT);
  eventually(friends_shown, "the friends to invite");
  press(MPX_BTN_ACCEPT);
  eventually(invited, "one is invited");
  press(MPX_BTN_BACK);
  g_mark_ms = g_player.position_ms + 1000u;
  eventually(played_on, "the film plays on behind it");
  slow();
  press(MPX_BTN_DOWN);
  prompt(MPX_BTN_ACCEPT, on_detail, "Leave Room goes back to the film's page");
  CHECK(!app()->in_room, "out of the room");
  eventually(hung_up, "and it hangs up and stops the film");
  no_freeze("while leaving from the player");
}

static bool has_shelves(void) { return app()->shelf_count > 0u; }
/* Nobody is signed in, and the page says why there is no code. */
static bool no_code(void) {
  return app()->screen == MPX_SCREEN_REACH && says("Cannot reach Plex") &&
         says("plex.tv does not answer") && says("Error 14 (") &&
         !says("signed in") && !says("Sign Out");
}

static bool all_told(void) { return state()->places.count == 0u; }

/* In its own middle, as it has nothing else to show. */
static bool says_gone(void) {
  return mpx_app_gone(app()) && says("Cannot reach your Plex server") &&
         says("Try Again");
}

static void journey_away(void) {
  puts("The server goes away and comes back");
  server("{\"away\":true}");
  boot();
  eventually(no_code, "a page says that Plex does not answer");
  CHECK(says("Trying again in"), "and when it tries again");
  server("{\"away\":false}");
  uint32_t ms = until(has_code) + until(has_code);
  CHECK(ms <= 2u * PATIENCE_MS && has_code(), "the server is found again");
  printf("     ok     found the server again\n");
  approve();
  eventually(home_ready, "Home is complete");
  settle();
  open_grid(0u);
  press(MPX_BTN_ACCEPT);
  settle();
  press(MPX_BTN_ACCEPT);
  g_mark_ms = 2500u;
  eventually(played_on, "a title plays");
  server("{\"away\":true}");
  const uint64_t at = g_player.position_ms;
  eventually(spinner, "the picture stops with a spinner");
  run_ms(1500);
  server("{\"away\":false}");
  g_mark_ms = at + 3000u;
  eventually(played_on, "and goes on by itself");
  server("{\"away\":true}");
  press(MPX_BTN_R1);
  run_ms(1500);
  for (int i = 0; i < 4 && in_player(); ++i)
    press(MPX_BTN_BACK);
  CHECK(on_detail(), "back on the title");
  CHECK(app()->item.view_offset_ms == 0u || app()->item.view_offset_ms + 1000u >= at,
        "with its place kept: %u", (unsigned)app()->item.view_offset_ms);
  CHECK(!all_told(), "which the server has yet to hear");
  go(MPX_MENU_LIBRARY, shows());
  eventually(says_gone, "a page says the server is not answering");
  server("{\"away\":false}");
  eventually(has_shelves, "and fills in once it does");
  eventually(all_told, "and the server knows where the title stopped");
}

static bool stored(const char *key) {
  uint8_t text[MPX_KV_VALUE_MAX];
  size_t len = 0u;
  return g_hal.storage.read_blob(g_hal.storage.ctx, key, text, sizeof(text), &len) ==
         MPX_OK;
}

static void journey_revoked(void) {
  puts("The sign-in is revoked");
  sign_in();
  open_grid(0u);
  press(MPX_BTN_ACCEPT);
  settle();
  press(MPX_BTN_ACCEPT);
  g_mark_ms = 1500u;
  eventually(played_on, "a title plays");
  CHECK(stored(MPX_KV_MENU_KEY) && stored(MPX_KV_HOME_KEY) &&
            stored(MPX_KV_HOME_NEXT_KEY),
        "its libraries and the top of Home are remembered");
  server("{\"revoke\":true}");
  eventually(has_code, "a new code");
  CHECK(!stored(MPX_KV_MENU_KEY) && !stored(MPX_KV_HOME_KEY) &&
            !stored(MPX_KV_HOME_NEXT_KEY),
        "nothing of that server is");
  CHECK(until(settled) <= PATIENCE_MS && says("no longer accepts"),
        "and it says why");
  approve();
  eventually(home_ready, "Home is complete");
}

/* ---- A saved sign-in and a server that does not answer --------------------- */

static bool on_reach(void) { return app()->screen == MPX_SCREEN_REACH; }
/* Home as it was last, with its menu, and not a word about the server. */
static bool as_it_was(void) {
  const MpxTouchState *touch = &app()->touch;
  bool rail = false, first = false;
  for (size_t i = 0u; i < touch->count; ++i) {
    rail = rail || touch->targets[i].kind == MPX_TOUCH_RAIL;
    first = first || touch->targets[i].kind == MPX_TOUCH_TILE;
  }
  return state()->link == MPX_CONSOLE_LINK_WAITING &&
         app()->screen == MPX_SCREEN_HOME && rail && first && says("Continue Watching") &&
         !says("Multiplex Local") && !says("Signed in");
}
static bool card(void) {
  return on_reach() && says("Cannot reach") && says("still signed in as");
}
static bool counting(void) { return card() && says("Trying again in"); }
static bool network_card(void) { return card() && says("nor plex.tv"); }
static bool off_card(void) { return card() && says("does not answer"); }
static bool error_card(void) { return card() && says("with an error"); }
static bool offers_profiles(void) { return on_reach() && says("Switch Profile"); }
static bool offers_none(void) { return on_reach() && !says("Switch Profile"); }
static bool servers_listed(void) {
  return app()->panel_depth > 0u && app()->people_count > 1u;
}

static void sign_in_and_save(void) {
  g_discovers = true;
  setenv("MPX_PLEX_AUTH_URL", g_plex, 1);
  sign_in();
}

static void power_off(void) {
  mpx_console_app_finish(state(), &g_hal);
  mpx_sock_net_detach_tls(&g_net);
  mpx_console_app_release(state());
}

/* Off and on again. The app is there from the first frame. */
static void restart(void) {
  power_off();
  g_left = 0u;
  g_goal = as_it_was;
  g_goal_us = 0u;
  boot();
  CHECK(g_goal_us != 0u, "Home is as it was meanwhile");
  no_freeze("while it connects");
  g_goal = NULL;
}

static bool g_network;
static MpxConsoleFault g_fault; /* What the console says of it meanwhile. */
static bool network_up(void *ctx, MpxConsoleFault *fault) {
  (void)ctx;
  *fault = g_fault;
  return g_network;
}
static bool waits_for_network(void) {
  return on_reach() && says("Waiting for the network") && says("Connecting");
}
static bool no_adapter(void) {
  return on_reach() && says("No network adapter") && says("Error 14 (-1)") &&
         says("Trying again");
}
static bool no_cable(void) {
  return on_reach() && says("No network connection") && says("ends of the cable");
}

static void still_signed_in(void) {
  CHECK(g_left == 0u, "%u frames without a sign-in", g_left);
}

static void journey_reach_off(void) {
  puts("A saved sign-in, and the server is off");
  sign_in_and_save();
  server("{\"away\":true}");
  restart();
  eventually(off_card, "a card says that the server does not answer");
  eventually(counting, "and when it tries again");
  run_ms(9000);
  CHECK(off_card() && state()->reach_tries >= 2u, "it keeps trying");
  server("{\"away\":false}");
  CHECK(until(at_home) < PATIENCE_MS || until(at_home) < PATIENCE_MS,
        "Home appears by itself once the server is back");
  still_signed_in();
  eventually(home_ready, "Home is complete");

  puts("The same, and the viewer does not wait");
  server("{\"away\":true}");
  restart();
  run_ms(4000);
  eventually(counting, "the card");
  server("{\"away\":false}");
  press(MPX_BTN_ACCEPT);
  CHECK(until(at_home) < 1500u, "Try Again tries at once");
  still_signed_in();
}

static const char *g_library;
static bool library_open(void) {
  return app()->screen == MPX_SCREEN_LIBRARY && app()->library < app()->library_count &&
         !strcmp(app()->libraries[app()->library].title, g_library) &&
         app()->tab == MPX_TAB_LIBRARY;
}
static bool library_filled(void) { return library_open() && grid_ready(); }
static bool online(void) { return state()->link == MPX_CONSOLE_LINK_ONLINE; }

/* A page opened before the server answers is the one that stays. */
static void journey_start_page(void) {
  puts("A saved sign-in, a slow server, and a viewer who goes on");
  sign_in_and_save();
  const size_t rows = app()->library_count;
  const bool live = app()->has_live_tv;
  CHECK(live, "the server has Live TV");
  state()->hooks.network_up = network_up;
  g_network = false;
  power_off();
  g_left = 0u;
  boot();
  run_ms(300);
  CHECK(as_it_was(), "Home is as it was");
  CHECK(app()->library_count == rows && app()->has_live_tv == live,
        "with the menu it had");
  const uint16_t to = shows();
  char name[MPX_APP_NAME_MAX];
  memcpy(name, app()->libraries[to].title, sizeof(name));
  g_library = name;
  go(MPX_MENU_LIBRARY, to);
  press(MPX_BTN_R1);
  press(MPX_BTN_DOWN);
  CHECK(library_open(), "a library opens");
  server("{\"delayMs\":300}");
  g_network = true;
  eventually(online, "the server answers");
  CHECK(library_open(), "the library is still open");
  eventually(library_filled, "and fills");
  still_signed_in();
  server("{\"delayMs\":0}");

  puts("The same, and the server takes too long");
  g_network = false;
  power_off();
  boot();
  run_ms(300);
  go(MPX_MENU_SEARCH, 0u);
  press(MPX_BTN_ACCEPT);
  strcpy(g_typed, "a");
  CHECK(typed(), "a letter is typed");
  eventually(on_reach, "a card says that it takes long");
  CHECK(says("Try Again") && says("Sign Out"), "with the ways on");
  g_network = true;
  eventually(online, "the server answers");
  CHECK(app()->screen == MPX_SCREEN_SEARCH && typed(), "the search is still there");
  eventually(results, "and finds something");
}

static void journey_reach_error(void) {
  puts("A saved sign-in, and the server answers with a 500");
  sign_in_and_save();
  server("{\"failing\":true}");
  restart();
  eventually(error_card, "a card says that it answers with an error");
  eventually(offers_profiles, "with the other profiles, as plex.tv answers");
  server("{\"alone\":true}");
  eventually(offers_none, "not when there is only one");
  server("{\"failing\":false}");
  eventually(at_home, "Home appears");
  still_signed_in();
}

static void journey_reach_slow(void) {
  puts("A saved sign-in, and a server slower than a request may take");
  sign_in_and_save();
  g_net.default_timeout_ms = g_net.timeout_ms = 1000u;
  server("{\"delayMs\":1500}");
  restart();
  eventually(card, "a card");
  CHECK(until(at_home) < PATIENCE_MS || until(at_home) < PATIENCE_MS,
        "Home appears: the next try waits longer");
  no_freeze("meanwhile");
  still_signed_in();
}

static void journey_reach_network(void) {
  puts("A saved sign-in, and no network");
  sign_in_and_save();
  server("{\"away\":true,\"offline\":true}");
  restart();
  eventually(network_card, "a card says to check the network");
  run_ms(4000);
  CHECK(network_card() && !says("Switch Profile"), "and offers no other profile");
  server("{\"away\":false,\"offline\":false}");
  eventually(at_home, "Home appears once there is one");
  still_signed_in();

  puts("The network comes up after the interface");
  g_network = false;
  state()->hooks.network_up = network_up;
  power_off();
  g_left = 0u;
  boot();
  run_ms(4000);
  CHECK(as_it_was(), "Home takes shape until then");
  g_network = true;
  CHECK(until(at_home) < 1500u, "Home appears at once");
  still_signed_in();

  puts("Nobody is signed in, and it comes up later still");
  CHECK(g_hal.storage.delete_blob(g_hal.storage.ctx, MPX_KV_LAST_SERVER_KEY) ==
            MPX_OK,
        "forget the server");
  g_network = false;
  power_off();
  boot();
  run_ms(100);
  CHECK(waits_for_network(), "the page says what is waited for");
  run_ms(2000);
  CHECK(waits_for_network(), "and nothing else yet");
  g_fault = (MpxConsoleFault){MPX_REACH_NO_ADAPTER, MPX_ERR_IO, -1};
  eventually(no_adapter, "then what is wrong, with a number");
  press(MPX_BTN_ACCEPT);
  run_ms(300);
  CHECK(no_adapter(), "which a press does not change");
  g_network = true;
  CHECK(until(has_code) < 1500u, "and then a code, at once");

  puts("Somebody is, and the cable is out");
  approve();
  eventually(home_ready, "Home is complete");
  settle();
  g_fault = (MpxConsoleFault){MPX_REACH_NO_CABLE, MPX_ERR_IO, -1};
  g_network = false;
  power_off();
  g_left = 0u;
  boot();
  eventually(no_cable, "the page says so");
  CHECK(says("signed in"), "and that nobody is signed out");
  g_network = true;
  eventually(at_home, "Home appears once it is in");
  still_signed_in();
  g_fault = (MpxConsoleFault){0};
}

static void journey_reach_moved(void) {
  puts("A saved sign-in, and the server has another address");
  sign_in_and_save();
  char before[sizeof(state()->plex.server_base_url)];
  memcpy(before, state()->plex.server_base_url, sizeof(before));
  server("{\"moved\":true}");
  restart();
  eventually(home_ready, "Home is complete");
  still_signed_in();
  CHECK(strcmp(before, state()->plex.server_base_url) != 0, "at the new address");
  settle();
  server("{\"offline\":true}");
  restart();
  eventually(at_home, "The next start goes there without plex.tv");
  still_signed_in();
}

static void journey_reach_refused(void) {
  puts("A saved sign-in that the server refuses");
  sign_in_and_save();
  server("{\"revoke\":true}");
  restart();
  eventually(has_code, "a code");
  CHECK(says("no longer accepts"), "and it says why");
  approve();
  eventually(home_ready, "Home is complete");
  settle();

  puts("The server is off, and plex.tv refuses the sign-in");
  server("{\"away\":true,\"revoke\":true}");
  restart();
  eventually(has_code, "a code");
  CHECK(says("no longer accepts"), "and it says why");
}

static void journey_reach_other(void) {
  puts("The server is off, and the viewer has another one");
  sign_in_and_save();
  char first[sizeof(state()->plex.machine_id)];
  memcpy(first, state()->plex.machine_id, sizeof(first));
  server("{\"away\":true}");
  restart();
  eventually(card, "the card");
  press(MPX_BTN_RIGHT);
  press(MPX_BTN_ACCEPT);
  eventually(servers_listed, "the servers of the account");
  press(MPX_BTN_DOWN);
  press(MPX_BTN_ACCEPT);
  eventually(home_ready, "Home of the other server");
  CHECK(strcmp(first, state()->plex.machine_id) != 0, "it is another server");
  still_signed_in();
  settle();
  power_off();
  boot();
  eventually(at_home, "The next start goes there");
  CHECK(strcmp(first, state()->plex.machine_id) != 0, "it is still the other");
  still_signed_in();

}

static bool no_servers_card(void) {
  return on_reach() && says("No server to connect to") && says("has no server yet");
}
static bool profiles_listed(void) {
  return mpx_panel_top(app()) == MPX_PANEL_PROFILES && app()->people_count == 2u;
}
static bool on_pin_pad(void) { return mpx_panel_top(app()) == MPX_PANEL_PROFILE_PIN; }
static bool wrong_pin(void) { return on_pin_pad() && says("That PIN is not right"); }
static bool no_server_said(void) {
  return app()->now_ms < app()->message_ms &&
         strstr(app()->message, "That profile has no server.") != NULL;
}

/* The one who runs the Home, or the one with a PIN. */
static void choose_profile(bool locked) {
  const size_t to = app()->people[0].locked == locked ? 0u : 1u;
  choose_row(app()->people[to].name);
  press(MPX_BTN_ACCEPT);
}

static void type_pin(const char *digits) {
  for (; *digits != '\0'; ++digits) {
    const uint8_t to = (uint8_t)(*digits - '1');
    const uint8_t *at = &app()->panel[app()->panel_depth - 1u].focus;
    while (*at / 3 != to / 3)
      press(*at / 3 < to / 3 ? MPX_BTN_DOWN : MPX_BTN_UP);
    while (*at != to)
      press(*at < to ? MPX_BTN_RIGHT : MPX_BTN_LEFT);
    press(MPX_BTN_ACCEPT);
  }
}

static bool starts_over(void) { return app()->libraries_load == MPX_LOAD_WANTED; }
static bool home_stored(void) {
  uint8_t text[MPX_KV_VALUE_MAX];
  size_t len = 0u;
  return g_hal.storage.read_blob(g_hal.storage.ctx, MPX_KV_HOME_KEY, text,
                                 sizeof(text), &len) == MPX_OK;
}

/* A profile whose account has no server is no dead end. */
static void journey_reach_profile(void) {
  puts("Switching to a profile that has no server");
  sign_in_and_save();
  char owner[MPX_APP_NAME_MAX], kid[MPX_APP_NAME_MAX];
  memcpy(owner, app()->profile_name, sizeof(owner));
  server("{\"serverless\":true}");
  go(MPX_MENU_PROFILE, 0u);
  choose_row("Switch Profile");
  press(MPX_BTN_ACCEPT);
  eventually(profiles_listed, "the profiles");
  choose_profile(true);
  CHECK(on_pin_pad(), "it asks for the PIN");
  type_pin("1234");
  eventually(no_server_said, "it says that this profile has none");
  CHECK(online() && !strcmp(app()->profile_name, owner), "nothing has changed");

  puts("It had one, and its server is gone at the next start");
  server("{\"serverless\":false}");
  eventually(home_stored, "the first Home is stored");
  server("{\"delayMs\":700}"); /* Between one Home and the other. */
  type_pin("1234");
  eventually(starts_over, "another profile");
  CHECK(!home_stored(), "whose next start does not see it");
  server("{\"delayMs\":0}");
  eventually(home_ready, "Home of the other profile");
  settle();
  memcpy(kid, app()->profile_name, sizeof(kid));
  CHECK(strcmp(owner, kid) != 0, "it is another profile");
  server("{\"away\":true,\"serverless\":true}");
  restart();
  eventually(no_servers_card, "a card says that there is none");
  CHECK(!says("Choose Server"), "and offers no empty list of servers");
  eventually(offers_profiles, "it offers the other profiles");
  press(MPX_BTN_RIGHT);
  press(MPX_BTN_ACCEPT);
  eventually(profiles_listed, "the profiles");
  for (size_t i = 0u; i < 2u; ++i)
    CHECK(app()->people[i].chosen == !strcmp(app()->people[i].name, kid),
          "only the one signed in is marked");
  const unsigned tries = state()->reach_tries;
  run_ms(7000);
  CHECK(profiles_listed() && state()->reach_tries == tries,
        "no try takes the list away");
  choose_profile(true);
  type_pin("9999");
  eventually(wrong_pin, "a wrong PIN is said");
  run_ms(4000);
  CHECK(on_pin_pad() && state()->reach_tries == tries, "nor the PIN");
  press(MPX_BTN_BACK);
  press(MPX_BTN_BACK);
  CHECK(no_servers_card() || on_reach(), "Back returns to the card");
  eventually(offers_profiles, "with the button still there");
  press(MPX_BTN_ACCEPT);
  eventually(profiles_listed, "the profiles");
  choose_profile(false);
  eventually(home_ready, "Home of the first profile");
  CHECK(!strcmp(app()->profile_name, owner), "without signing out");
  still_signed_in();
  settle();
}

static void journey_reach_sign_out(void) {
  puts("The server is off, and the viewer signs out");
  sign_in_and_save();
  server("{\"away\":true}");
  restart();
  eventually(offers_profiles, "the card, with every button");
  for (int i = 0; i < 3; ++i)
    press(MPX_BTN_DOWN);
  press(MPX_BTN_RIGHT); /* The last one, in one row or in two. */
  press(MPX_BTN_ACCEPT);
  CHECK(says("Press Again"), "it asks once more");
  press(MPX_BTN_ACCEPT);
  eventually(has_code, "a code");
  power_off();
  boot();
  CHECK(has_code(), "the next start asks for one too");
}

static bool browses(void) {
  return app()->screen == MPX_SCREEN_SEARCH && app()->browse_count > 0u &&
         app()->browse[0].list.load == MPX_LOAD_READY && says("Browse") &&
         says(app()->browse[0].items[0].title);
}
static bool browses_nothing(void) {
  return app()->screen == MPX_SCREEN_SEARCH && app()->browse_count == 0u;
}
static bool in_category(void) {
  return app()->screen == MPX_SCREEN_LIST &&
         app()->grid.list.load == MPX_LOAD_READY && app()->grid.list.total > 0u;
}

/* What shows before typing: categories, and the last searches over them, which are
 * still there after a restart and gone after signing out. */
static void journey_search_start(void) {
  puts("Looking around without typing");
  sign_in_and_save();
  server("{\"failing\":true}");
  go(MPX_MENU_SEARCH, 0u);
  eventually(browses_nothing, "what fails is left out");
  CHECK(!says("Browse") && app()->message_ms <= app()->now_ms, "without a word");
  server("{\"failing\":false}");
  go(MPX_MENU_HOME, 0u);
  go(MPX_MENU_SEARCH, 0u);
  eventually(browses, "categories, the next time");
  CHECK(!says("Recent"), "no searches yet");
  while (app()->row == 0u)
    press(MPX_BTN_RIGHT);
  press(MPX_BTN_ACCEPT);
  eventually(in_category, "a category opens");
  press(MPX_BTN_BACK);
  CHECK(browses() && app()->row == 1u, "Back is at it again");
  press(MPX_BTN_BACK);
  CHECK(app()->row == 0u, "and then in the field");

  app()->key_index = 0u;
  press(MPX_BTN_ACCEPT); /* a */
  eventually(results, "results");
  while (app()->row == 0u)
    press(MPX_BTN_RIGHT);
  press(MPX_BTN_ACCEPT);
  eventually(on_detail, "a result opens");
  settle();
  restart();
  eventually(home_ready, "Home, after a restart");
  go(MPX_MENU_SEARCH, 0u);
  eventually(browses, "categories");
  CHECK(says("Recent") && says("Clear"), "what was searched for is remembered");
  while (app()->row == 0u)
    press(MPX_BTN_RIGHT);
  press(MPX_BTN_ACCEPT);
  strcpy(g_typed, "a");
  CHECK(typed(), "and searched for again");
  eventually(results, "results");
  CHECK(app()->row == 1u, "with focus on the first");

  go(MPX_MENU_PROFILE, 0u);
  choose_row("Sign Out");
  press(MPX_BTN_ACCEPT);
  press(MPX_BTN_ACCEPT);
  eventually(has_code, "signing out");
  approve();
  eventually(home_ready, "Home again");
  settle();
  go(MPX_MENU_SEARCH, 0u);
  eventually(browses, "categories");
  CHECK(!says("Recent"), "and no searches");
}

/* Opens the settings from the menu and leaves them as asked. */
static void set_playback(void) {
  static const char *const choices[][2] = {{"Quality at Home", NULL},
                                           {"Audio Language", "Japanese"},
                                           {"Show Subtitles", "Always"}};
  go(MPX_MENU_PROFILE, 0u);
  choose_row("Playback");
  press(MPX_BTN_ACCEPT);
  for (size_t i = 0u; i < 3u; ++i) {
    choose_row(choices[i][0]);
    press(MPX_BTN_ACCEPT);
    choose_row(choices[i][1] != NULL ? choices[i][1] : app()->quality_labels[1]);
    press(MPX_BTN_ACCEPT);
    CHECK(says("For this device only"), "%s is set", choices[i][0]);
  }
  for (int i = 0; i < 4 && (panel_open() || menu_open()); ++i)
    press(MPX_BTN_BACK);
}

/* The number the server gives the audio or subtitles that play. 0 is none. */
static uint32_t track(bool subtitles) {
  const MpxTracks now = mpx_tracks_of_server(app()->detail.streams,
                                             app()->detail.stream_count);
  const MpxStream *it = subtitles ? now.subtitle : now.audio;
  return it != NULL ? it->id : 0u;
}
enum { ENGLISH = 2, JAPANESE = 3, WRITTEN = 4 }; /* Of the emulator's films. */

static void play_title(void) {
  press(MPX_BTN_ACCEPT);
  g_mark_ms = app()->player_pos_ms;
  eventually(played_on, "a picture");
}
static void leave_player(void) {
  for (int i = 0; i < 4 && in_player(); ++i)
    press(MPX_BTN_BACK);
  settle();
}

static void journey_settings(void) {
  puts("What titles start with, changed and kept over a restart");
  sign_in_and_save();
  set_playback();
  restart();
  eventually(home_ready, "Home is complete");
  settle();
  open_grid(0u);
  press(MPX_BTN_ACCEPT);
  eventually(detail_ready, "a title");
  CHECK(says("Japanese (AAC Stereo)"), "its page says what will play");
  play_title();
  CHECK(app()->quality == 1u, "at home: quality %u", (unsigned)app()->quality);
  CHECK(track(false) == JAPANESE && track(true) == WRITTEN && app()->burn_subtitles,
        "in Japanese with subtitles, not %u and %u", (unsigned)track(false),
        (unsigned)track(true));
  leave_player();
  press(MPX_BTN_BACK);
  settle();
  press(MPX_BTN_ACCEPT);
  eventually(detail_ready, "the title again");
  CHECK(track(false) == JAPANESE, "the server knows of the track");

  puts("The same server, from somewhere else");
  MpxConsoleSaved saved = state()->saved;
  char text[sizeof(saved) + 5u];
  const int n = snprintf(text, sizeof(text), "%s\n%s\n%s\n%s\nremote", saved.url,
                         saved.machine, saved.server, saved.profile);
  CHECK(!strcmp(saved.network, "local") &&
            g_hal.storage.write_blob(g_hal.storage.ctx, MPX_KV_LAST_SERVER_KEY,
                                     (const uint8_t *)text, (size_t)n) == MPX_OK,
        "it was at home before");
  restart();
  eventually(home_ready, "Home is complete");
  settle();
  open_grid(0u);
  press(MPX_BTN_ACCEPT);
  eventually(detail_ready, "a title");
  play_title();
  CHECK(app()->quality == 0u, "away: quality %u", (unsigned)app()->quality);
}

static void journey_settings_picked(void) {
  puts("Tracks and a quality picked in the player");
  sign_in();
  set_playback();
  open_grid(0u);
  press(MPX_BTN_ACCEPT);
  eventually(detail_ready, "a title");
  server("{\"fixed\":true}");
  play_title();
  CHECK(track(false) == ENGLISH && says("the audio and subtitles Plex chose"),
        "a server that changes nothing: it plays, and says with what");
  choose_track();
  press(MPX_BTN_ACCEPT);
  run_ms(1000);
  CHECK(app()->settings.pick_count == 0u && track(true) == 0u,
        "a pick that failed does not count");
  server("{\"fixed\":false}");
  leave_player();
  play_title();
  CHECK(track(false) == JAPANESE && track(true) == WRITTEN, "so the settings do");
  press(MPX_BTN_MENU);
  choose_row("Audio");
  press(MPX_BTN_ACCEPT);
  press(MPX_BTN_UP);
  g_opened = 0u;
  press(MPX_BTN_ACCEPT);
  eventually(reopened, "English instead");
  press(MPX_BTN_MENU);
  press(MPX_BTN_ACCEPT); /* Quality */
  press(MPX_BTN_DOWN);
  g_opened = 0u;
  press(MPX_BTN_ACCEPT);
  eventually(reopened, "and less quality");
  CHECK(app()->quality == 2u && app()->settings.quality_home == 1u,
        "which is not the setting");
  leave_player();
  play_title();
  CHECK(track(false) == ENGLISH && track(true) == WRITTEN,
        "the pick is kept for this title: %u", (unsigned)track(false));
  CHECK(app()->quality == 1u, "and the quality is the setting's again");
}

int main(int argc, char **argv) {
  if (argc < 6) {
    fprintf(stderr, "usage: %s <port> <control> <emulator> <plex> <journey>\n",
            argv[0]);
    return 2;
  }
  setvbuf(stdout, NULL, _IOLBF, 0);
  snprintf(g_server, sizeof(g_server), "http://127.0.0.1:%s", argv[1]);
  snprintf(g_control, sizeof(g_control), "http://127.0.0.1:%s/journey", argv[2]);
  snprintf(g_syncplay, sizeof(g_syncplay), "http://127.0.0.1:%s", argv[3]);
  snprintf(g_plex, sizeof(g_plex), "http://127.0.0.1:%s", argv[4]);
  static const struct {
    const char *name;
    void (*run)(void);
  } journeys[] = {{"first-start", journey_first_start},
                  {"browse", journey_browse},
                  {"logos", journey_logos},
                  {"filters", journey_filters},
                  {"playlists", journey_playlists},
                  {"play", journey_play},
                  {"speed", journey_speed},
                  {"held", journey_held},
                  {"episodes", journey_episodes},
                  {"trouble", journey_trouble},
                  {"music", journey_music},
                  {"book", journey_book},
                  {"back", journey_back},
                  {"search", journey_search},
                  {"letters", journey_letters},
                  {"korean", journey_korean},
                  {"photos", journey_photos},
                  {"live", journey_live},
                  {"room", journey_room},
                  {"people", journey_people},
                  {"touch", journey_touch},
                  {"away", journey_away},
                  {"revoked", journey_revoked},
                  {"search-start", journey_search_start},
                  {"start-page", journey_start_page},
                  {"reach-off", journey_reach_off},
                  {"reach-error", journey_reach_error},
                  {"reach-slow", journey_reach_slow},
                  {"reach-network", journey_reach_network},
                  {"reach-moved", journey_reach_moved},
                  {"reach-refused", journey_reach_refused},
                  {"reach-other", journey_reach_other},
                  {"reach-sign-out", journey_reach_sign_out},
                  {"reach-profile", journey_reach_profile},
                  {"settings", journey_settings},
                  {"settings-picked", journey_settings_picked}};
  start();
  for (size_t i = 0u; i < sizeof(journeys) / sizeof(journeys[0]); ++i) {
    if (strcmp(argv[5], journeys[i].name) != 0)
      continue;
    journeys[i].run();
    server("{\"delayMs\":0,\"away\":false}");
    mpx_console_app_finish(state(), &g_hal);
    mpx_sock_net_shutdown(&g_net);
    mpx_sock_net_shutdown(&g_control_net);
    printf("PASS %s\n", argv[5]);
    return 0;
  }
  fprintf(stderr, "no journey named %s\n", argv[5]);
  return 2;
}
