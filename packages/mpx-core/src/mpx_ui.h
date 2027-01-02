#ifndef MPX_UI_H
#define MPX_UI_H

/* Shared by the interface sources only (mpx_app.c, mpx_nav.c, mpx_draw_ui.c,
 * mpx_panel.c and mpx_page_*.c). */

#include "../../tokens/generated/mpx_tokens.h"
#include "mpx_app.h"

#define MPX_NOT_AFFILIATED "Multiplex is not affiliated with or endorsed by Plex."

/* ---- Drawing ------------------------------------------------------------ */

typedef struct MpxFont {
  uint8_t note;    /* The second line under a tile. */
  uint8_t caption; /* Facts, summaries, tabs and the names under tiles. */
  uint8_t body;    /* What controls say. */
  uint8_t title, display;
} MpxFont;

/* One frame being drawn. The first failure sticks and turns every later call
 * into a no-op, so pages read top to bottom without a check on each line. */
typedef struct MpxUi {
  MpxApp *app;
  MpxDrawList *list;
  MpxStatus status;
  MpxRect vp, safe;
  bool sd;    /* Tier 4: 640x480, even rows, no motion. */
  bool glass; /* Tier 2: translucent surfaces and eased motion. */
  MpxFont font;
  /* What the artwork makes of the canvas at its strongest, and in the middle. */
  MpxColor tint, backdrop;
  uint8_t layer;
  int16_t x, w;    /* Content column. */
  int16_t rail_x, rail; /* Rail icons. */
  /* The first line of a page: its tabs, a small title such as All Libraries, or
   * the title block. title_y is that block under tabs. */
  int16_t top, head_y, page_y, title_y;
  int16_t tab_h, shelf_y, tile_y, hint_y, hint_h;
  int16_t floor; /* Where tiles end, which leaves the hints air of their own. */
  int16_t gap, rim, lift, radius, stroke;
  int16_t copy_w, action, menu_w, menu_row, panel_w;
  int16_t hint_end; /* Where the drawn button hints stop. */
  int16_t row; /* The page row a tap on what is drawn next selects, or -1. */
  bool unnamed; /* The next shelf draws no heading: something else names it. */
  int16_t logo_h;     /* The room for a title drawn as its logo. */
  const char *logo;   /* The next title block's, before its item's, or NULL. */
  /* Go with the facts of the next title block, or NULL. */
  const char *genres, *score;
  bool chips; /* Buttons are the small ones over a grid. */
  bool round; /* Buttons with only a symbol are circles. */
  bool uncaptioned; /* Nor names under its tiles, which the title block has. */
  int16_t leading; /* Air between the lines of a paragraph. */
} MpxUi;

MpxUi mpx_ui_begin(MpxApp *app, MpxDrawList *list);
/* Reference pixels at 1920x1080 to this tier, even on Tier 4. */
int16_t mpx_ui_px(const MpxUi *ui, int32_t reference);
int16_t mpx_ui_line(uint8_t font_px);
MpxRect mpx_ui_tile_size(const MpxUi *ui, MpxTileShape shape);
/* What a grid leaves free at its right edge for the frame of the last tile, as
 * nothing is drawn where not every television shows it. */
int16_t mpx_ui_frame(const MpxUi *ui);

void mpx_ui_fill(MpxUi *ui, MpxRect r, MpxColor color, int16_t radius);
void mpx_ui_fade(MpxUi *ui, MpxRect r, MpxColor tl, MpxColor tr, MpxColor bl,
                 MpxColor br);
int16_t mpx_ui_width(const MpxUi *ui, const char *text, uint8_t font_px);
void mpx_ui_text(MpxUi *ui, MpxRect r, const char *text, MpxColor color,
                 uint8_t font_px, MpxTextAlign align);
/* Wraps between words and ends with an ellipsis. Returns the height used. */
/* How high it would be. */
int16_t mpx_ui_paragraph_h(MpxUi *ui, int16_t w, const char *text,
                           uint8_t font_px, int lines);
int16_t mpx_ui_paragraph(MpxUi *ui, MpxRect r, const char *text, MpxColor color,
                         uint8_t font_px, int lines);
/* The same, with every line in the middle. */
int16_t mpx_ui_centered(MpxUi *ui, MpxRect r, const char *text, MpxColor color,
                        uint8_t font_px, int lines);
/* An icon centered in r. */
void mpx_ui_icon(MpxUi *ui, MpxRect r, const char *icon, MpxColor color);
void mpx_ui_spinner(MpxUi *ui, MpxRect r, MpxColor color);
/* Artwork, or a skeleton of the same shape while it loads. False if it has not
 * loaded. */
MpxColor mpx_ui_alpha(MpxColor color, uint8_t alpha);
MpxColor mpx_ui_mix(MpxColor from, MpxColor to, uint32_t t_q16);
/* Raised and floating surfaces: glass on Tier 2, opaque below. */
MpxColor mpx_ui_surface(const MpxUi *ui, MpxColor opaque, uint8_t glass_alpha);
void mpx_ui_progress(MpxUi *ui, MpxRect track, uint32_t done, uint32_t total);

/* The canvas tinted by the focused item's artwork, with the picture in its top
 * right corner. Pages without either leave the picture out. */
void mpx_ui_ambient(MpxUi *ui, bool picture);
/* The same, on a page whose words over the picture are this wide. */
void mpx_ui_ambient_beside(MpxUi *ui, int16_t words);
/* The same, on a page of tiles with names under them: from above the first names
 * the picture is dim enough for them all, whatever it is. */
void mpx_ui_ambient_tiles(MpxUi *ui, int16_t words);
/* The canvas color at a height, for fades that end in it. */
MpxColor mpx_ui_backdrop_at(const MpxUi *ui, int32_t x, int32_t y);
/* The canvas over a part of the page, this opaque at each corner. */
void mpx_ui_shade(MpxUi *ui, MpxRect r, uint8_t tl, uint8_t tr, uint8_t bl,
                  uint8_t br);
/* The logo of the item, for as long as its picture may still come. */
bool mpx_ui_has_logo(MpxUi *ui, const MpxCatalogItem *item);
/* Asks for the logos on both sides of the focused tile, so moving shows them. */
void mpx_ui_logos_near(MpxUi *ui, const MpxList *list,
                       const MpxCatalogItem *items);
/* Title, facts and summary. Returns the y below it. */
int16_t mpx_ui_title_block(MpxUi *ui, const MpxCatalogItem *item, int16_t y,
                           int lines);
/* A category on the search page: its picture, and its name in the bottom left
 * corner, unless the page cuts it. */
void mpx_ui_category(MpxUi *ui, MpxRect r, const MpxCatalogItem *item, bool focused,
                     bool whole);
void mpx_ui_tabs(MpxUi *ui, const char *const *labels, size_t count,
                 size_t selected, bool focused);
/* A pill with an icon, a label, or both. Returns its width. */
int16_t mpx_ui_button_w(const MpxUi *ui, int16_t h, bool marked,
                        const char *label);
int16_t mpx_ui_button(MpxUi *ui, int16_t x, int16_t y, int16_t h,
                      const char *icon, const char *label, bool focused,
                      bool busy);
/* A tile the edge of its row cuts is not whole, and shows only its picture. */
void mpx_ui_tile(MpxUi *ui, MpxRect r, MpxTileShape shape,
                 const MpxCatalogItem *item, bool focused, bool whole);
/* How far a title was watched, along the bottom edge of its picture. */
void mpx_ui_tile_progress(MpxUi *ui, MpxRect r, int16_t radius, uint32_t pct);
/* How far what focus stepped to still is from its place, on its way there. */
int16_t mpx_ui_slide(const MpxUi *ui);
/* Tells an album and a video from the photos they lie among. */
void mpx_ui_kind_badge(MpxUi *ui, MpxRect r, const MpxCatalogItem *item);
/* From a tile's bottom to the name under it, past the outline when lifted. */
int16_t mpx_ui_name_drop(const MpxUi *ui, MpxRect size);
const char *mpx_ui_tile_name(const MpxUi *ui, MpxTileShape shape,
                             const MpxCatalogItem *item);
/* The name under a tile, from at.y and as wide as at.w, and what it is. */
void mpx_ui_caption(MpxUi *ui, MpxRect at, MpxTileShape shape,
                    const MpxCatalogItem *item, bool focused,
                    MpxTextAlign align);
/* A server's picture, asked for at one size. False, and nothing drawn, until it
 * has loaded. */
bool mpx_ui_picture(MpxUi *ui, MpxRect r, const char *path, int16_t radius,
                    MpxRect ask);
/* A channel's logo, whole, in the middle of a box. */
void mpx_ui_logo(MpxUi *ui, MpxRect box, const char *path);
/* The shelf that has focus and, where there is room under it, the top of the next
 * one. next is NULL for the last. True when it shows. */
bool mpx_ui_shelves(MpxUi *ui, MpxShelf *here, MpxShelf *next, bool focused);
/* A header and one row of tiles, across [x, x + w). */
void mpx_ui_shelf(MpxUi *ui, MpxList *list, const MpxCatalogItem *items,
                  int16_t x, int16_t w, int16_t y, bool focused);
void mpx_ui_empty(MpxUi *ui, const char *title, const char *text);
/* Light enough to see on a canvas of any tint. */
#define MPX_UI_BONE mpx_ui_alpha(MPX_COLOR_TEXT_PRIMARY_RGBA8, 0x20u)
/* A line of text that is still to come. */
void mpx_ui_bone(MpxUi *ui, MpxRect r);
/* A shelf that is still to come. There is room for two at once, 0 and 1, on pages
 * that have no more than five of their own. */
MpxShelf *mpx_ui_blank(MpxUi *ui, size_t index, MpxTileShape shape);
void mpx_ui_message(MpxUi *ui);

typedef enum MpxHintButton {
  MPX_HINT_CONFIRM,
  MPX_HINT_BACK,
  MPX_HINT_MENU,
  MPX_HINT_PLAY,
  MPX_HINT_SHOULDERS
} MpxHintButton;
typedef struct MpxHint {
  MpxHintButton button;
  const char *label;
} MpxHint;
/* Records what was just drawn as something to tap. */
void mpx_ui_touch(MpxUi *ui, MpxTouchTarget target);
/* A sheet over the page: nothing under it can be reached. */
void mpx_ui_touch_only(MpxUi *ui, MpxRect sheet);
/* Whether mpx_ui_hints() would draw them all. */
bool mpx_ui_hints_fit(MpxUi *ui, const MpxHint *hints, size_t count);
void mpx_ui_hints(MpxUi *ui, const MpxHint *hints, size_t count);
/* What Down leads to, at the other end of the hint line. Call it after them. */
void mpx_ui_below(MpxUi *ui, const char *heading);
/* As many of them as leave room for the name of the page in the same place. */
void mpx_ui_hints_beside(MpxUi *ui, const char *name, const MpxHint *hints,
                         size_t count);
void mpx_ui_rail(MpxUi *ui);
void mpx_ui_menu(MpxUi *ui);
void mpx_ui_panel(MpxUi *ui);

/* ---- Navigation --------------------------------------------------------- */

/* The menu, top to bottom. */
typedef enum MpxMenuKind {
  MPX_MENU_PROFILE,
  MPX_MENU_SEARCH,
  MPX_MENU_HOME,
  MPX_MENU_WATCHLIST,
  MPX_MENU_LIBRARY,
  MPX_MENU_LIVE,
  MPX_MENU_ALL,
  MPX_MENU_SONG /* What plays. */
} MpxMenuKind;
typedef struct MpxMenuRow {
  MpxMenuKind kind;
  uint16_t library;
  const char *label, *icon;
} MpxMenuRow;
enum { MPX_MENU_ROWS = MPX_APP_LIBRARIES + 7 };
size_t mpx_nav_menu_rows(const MpxApp *app, MpxMenuRow rows[MPX_MENU_ROWS]);
size_t mpx_nav_menu_here(const MpxApp *app);
void mpx_nav_tick_menu(MpxApp *app, uint32_t pressed);
void mpx_nav_open_menu(MpxApp *app);

void mpx_nav_push(MpxApp *app);
/* False at the bottom of the stack. */
bool mpx_nav_back(MpxApp *app);
void mpx_nav_go(MpxApp *app, MpxScreen screen);
void mpx_nav_open_library(MpxApp *app, uint16_t library);
void mpx_nav_set_tab(MpxApp *app, uint8_t tab);
void mpx_nav_open_list(MpxApp *app, const char *path, const char *heading,
                       MpxItemType type);
void mpx_nav_reload_grid(MpxApp *app);
void mpx_nav_request(MpxApp *app, MpxRequestKind kind);
bool mpx_nav_busy(const MpxApp *app, MpxRequestKind kind);

void mpx_nav_scroll_shelf(MpxApp *app, MpxList *list);
/* Focus goes to the shelf below, or above, which then slides into place. */
void mpx_nav_step_shelf(MpxApp *app, uint8_t *row, int way);
/* Moves along a shelf. False at the left end, where the menu opens. */
bool mpx_nav_move_shelf(MpxApp *app, MpxList *list, uint32_t pressed);
int mpx_nav_grid_columns(const MpxApp *app);
/* The title that focus is on in the shelves of a page, or NULL. */
const MpxCatalogItem *mpx_nav_shelf_item(const MpxApp *app);
const char *mpx_nav_library_icon(MpxItemType type);
/* Something can be done with it besides opening it. */
bool mpx_nav_has_options(const MpxCatalogItem *item);

/* The account's Watchlist, which is a list like any other but on plex.tv. */
extern const char mpx_watchlist_path[];
/* Whether its page is open. */
bool mpx_nav_on_watchlist(const MpxApp *app);
/* The open library sorted or narrowed in another way: what it shows stays until the
 * answer is there. chip is the button that says which, 0 or 1. */
void mpx_nav_renew_grid(MpxApp *app, uint8_t chip);
/* The answer to that takes the place of all there was. */
void mpx_list_renewed(MpxApp *app, MpxList *list, MpxCatalogItem *items);

/* What pages seen before showed (mpx_known.c). recall fills in the open page. */
void mpx_known_recall(MpxApp *app);
/* rows are those of list from start on. */
void mpx_known_put_rows(MpxApp *app, const MpxList *list, uint32_t start,
                        const MpxCatalogItem *rows, size_t count);
/* The open title, and its cast unless that is NULL. */
void mpx_known_put_item(MpxApp *app, const MpxShelf *cast);
/* What the open library recommends. */
void mpx_known_put_recommended(MpxApp *app);
/* What is known of the open library itself. */
MpxKnownLibrary *mpx_known_library(MpxApp *app);
/* The shelves of a title's page, once its cast is known. */
void mpx_item_shelves(MpxApp *app, const MpxShelf *cast);

/* A drawn keyboard, for search and for names. */
typedef enum MpxKeysEdge {
  MPX_KEYS_STAY,
  MPX_KEYS_LEFT,
  MPX_KEYS_RIGHT,
  MPX_KEYS_DOWN
} MpxKeysEdge;
/* What key does to text. Words of a name begin with a capital. */
void mpx_keys_type(MpxApp *app, unsigned key, char *text, size_t cap,
                   bool name);
/* Chooses the alphabet to start in, and which other is a press away. */
void mpx_keys_offer(MpxApp *app);
/* Moves *at, or says over which edge the press leads. */
MpxKeysEdge mpx_keys_move(const MpxApp *app, uint8_t *at, uint32_t pressed);
/* The field and the keys under it. key has focus, or none has below 0. Returns
 * how wide it is. */
int16_t mpx_ui_keyboard(MpxUi *ui, MpxRect area, const char *text,
                        const char *prompt, int key, MpxTouchKind kind);
uint32_t mpx_ui_capital(uint32_t cp);

/* Side panel */
void mpx_panel_open(MpxApp *app, MpxPanelKind kind);
/* From a grid with its focus on a photo. */
void mpx_photo_open(MpxApp *app);
/* Whether mpx_panel_options would have a row. */
bool mpx_panel_has_options(const MpxApp *app, const MpxCatalogItem *item,
                           bool on_page);
/* The options of item. on_page: from its own page, which has buttons too. */
void mpx_panel_options(MpxApp *app, const MpxCatalogItem *item, bool on_page);
MpxPanelKind mpx_panel_top(const MpxApp *app);
/* The focused row of the open panel says label. */
bool mpx_panel_focused(const MpxApp *app, const char *label);
void mpx_panel_tick(MpxApp *app, uint32_t pressed);

/* The actions of a movie, episode or season page. */
typedef enum MpxItemAction {
  MPX_ACTION_PLAY,
  MPX_ACTION_ROOM,
  MPX_ACTION_WATCHED,
  MPX_ACTION_WATCHLIST,
  MPX_ACTION_MORE
} MpxItemAction;
size_t mpx_nav_actions(const MpxApp *app, const MpxCatalogItem *item,
                       MpxItemAction out[5]);
const char *mpx_nav_action_label(const MpxApp *app, const MpxCatalogItem *item,
                                 MpxItemAction action);
void mpx_nav_act(MpxApp *app, const MpxCatalogItem *item, MpxItemAction action);
/* The focused action says what it does; the rest are icons. Returns the x
 * after the last one. */
int16_t mpx_ui_actions(MpxUi *ui, const MpxCatalogItem *item, int16_t y,
                       bool focused);
/* Moves along the actions. False when Left leaves them. */
bool mpx_nav_move_actions(MpxApp *app, const MpxCatalogItem *item,
                          uint32_t pressed);
bool mpx_item_started(const MpxCatalogItem *item);

/* Touch. follow tracks the finger; take turns what it did into focus and the
 * buttons to press. only_back leaves everything else alone. */
void mpx_touch_follow(MpxApp *app, const MpxInputState *input, uint64_t now_ms);
uint32_t mpx_touch_take(MpxApp *app, bool only_back);
/* A remote that points. follow moves it, and focus too unless aim is false. It
 * returns the direction to step in, while the pointer rests at an edge. */
uint32_t mpx_pointer_follow(MpxApp *app, const MpxInputState *input,
                            uint64_t now_ms, bool aim);
/* Turns Accept into a tap on what is under the pointer. Returns what is left. */
uint32_t mpx_pointer_take(MpxApp *app, uint32_t pressed);
void mpx_pointer_draw(MpxUi *ui);
/* The first row to show of n: derived, unless a pointer is choosing one. */
size_t mpx_pointer_first(const MpxApp *app, uint16_t *kept, size_t derived,
                         size_t focus, size_t fit, size_t n);

/* The album, collection or playlist whose page is open, or NULL. */
const MpxCatalogItem *mpx_play_list_open(const MpxApp *app);
/* What its page says at the top. */
MpxCatalogItem mpx_play_list_head(const MpxApp *app);
/* Whether Play has something to start, as far as is known. */
bool mpx_play_list_plays(const MpxApp *app, const MpxCatalogItem *item);
void mpx_play_list_play(MpxApp *app, const MpxCatalogItem *item);
/* The open list is another, or a title in it was played. */
void mpx_play_list_changed(MpxApp *app);
/* Looks through a list that has loaded whole. */
void mpx_play_list_tick(MpxApp *app);

/* Music */
void mpx_music_tick(MpxApp *app);
void mpx_music_stop(MpxApp *app);
void mpx_music_failed(MpxApp *app, MpxPlayerFailure why);
/* The page of the song that plays. */
void mpx_music_open(MpxApp *app);
/* Whether Play/Pause is for the music, which it is wherever the viewer goes,
 * except on a keyboard, where it types a space. */
bool mpx_music_has_button(const MpxApp *app);
/* Whether the page has the bar, which is drawn at the end of the hint line. */
bool mpx_music_barred(const MpxApp *app);
void mpx_ui_song(MpxUi *ui);
void mpx_ui_cover(MpxUi *ui, MpxRect r, const char *path);
/* "The Oscillators · Signals" */
void mpx_ui_song_by(const MpxCatalogItem *song, char *out, size_t cap);

/* Notices when nobody uses the app, and takes away the press that wakes it. */
void mpx_idle_input(MpxApp *app, MpxInputState *input);
/* Whether only the song that plays is drawn, and no page. */
bool mpx_idle_replaces(const MpxApp *app);
void mpx_ui_idle(MpxUi *ui);

/* ---- Pages -------------------------------------------------------------- */

typedef void (*MpxPageTick)(MpxApp *app, uint32_t pressed);
typedef void (*MpxPageRender)(MpxUi *ui);

void mpx_page_home_tick(MpxApp *app, uint32_t pressed);
void mpx_page_album_tick(MpxApp *app, uint32_t pressed);
void mpx_page_album_render(MpxUi *ui);
void mpx_page_music_tick(MpxApp *app, uint32_t pressed);
void mpx_page_photo_tick(MpxApp *app, uint32_t pressed);
/* The buttons that scrub, and going there once they have rested. */
void mpx_player_scrubs(MpxApp *app, uint64_t delta_ms);
void mpx_player_skip(MpxApp *app, bool ahead);
void mpx_player_seek(MpxApp *app, uint64_t to_ms);
/* The one that plays now, or an earlier time. */
uint32_t mpx_player_chapter(const MpxApp *app, uint64_t at_ms);
void mpx_page_music_render(MpxUi *ui);
void mpx_page_photo_render(MpxUi *ui);
void mpx_page_home_render(MpxUi *ui);
void mpx_page_library_tick(MpxApp *app, uint32_t pressed);
void mpx_page_library_render(MpxUi *ui);
void mpx_page_libraries_tick(MpxApp *app, uint32_t pressed);
void mpx_page_libraries_render(MpxUi *ui);
void mpx_page_item_tick(MpxApp *app, uint32_t pressed);
void mpx_page_item_render(MpxUi *ui);
void mpx_page_season_tick(MpxApp *app, uint32_t pressed);
void mpx_page_season_render(MpxUi *ui);
/* Before the page is gone to: which alphabet its keyboard starts in. */
void mpx_page_search_open(MpxApp *app);
/* Something is typed that can be searched for. */
bool mpx_search_asks(const MpxApp *app);
/* Before that: which of app->browse has focus, or -1. */
int mpx_search_browsed(const MpxApp *app);
void mpx_page_search_tick(MpxApp *app, uint32_t pressed);
void mpx_page_search_render(MpxUi *ui);
void mpx_page_guide_tick(MpxApp *app, uint32_t pressed);
void mpx_page_guide_render(MpxUi *ui);
void mpx_page_room_tick(MpxApp *app, uint32_t pressed);
void mpx_page_room_render(MpxUi *ui);
void mpx_page_player_tick(MpxApp *app, uint32_t pressed, uint64_t delta_ms);
/* The episode after the one playing, once its season has loaded. */
const MpxCatalogItem *mpx_player_next(const MpxApp *app);
/* Goes on with a room whose clock has left this player behind. */
void mpx_player_follow_room(MpxApp *app);
void mpx_page_player_render(MpxUi *ui);
/* For touch: a tab so many places away, an item of the grid, and a point on
 * the player's track. */
void mpx_page_library_step(MpxApp *app, int by);
void mpx_page_season_step(MpxApp *app, int by);
void mpx_page_grid_focus(MpxApp *app, uint32_t index);
void mpx_page_player_scrub(MpxApp *app, uint32_t at, uint32_t of);
void mpx_page_pin_tick(MpxApp *app, uint32_t pressed);
void mpx_page_pin_render(MpxUi *ui);
void mpx_page_reach_tick(MpxApp *app, uint32_t pressed);
/* Puts that page over the open one once there is something to say. */
void mpx_reach_follow(MpxApp *app);
void mpx_page_reach_render(MpxUi *ui);
/* What a page says while mpx_app_gone(). tick returns whether it used the press. */
bool mpx_page_gone_tick(MpxApp *app, uint32_t pressed);
void mpx_page_gone_render(MpxUi *ui);
/* The tabs of the open library. */
void mpx_ui_library_tabs(MpxUi *ui);

/* The program under the guide's cursor. */
const MpxProgram *mpx_guide_focused(const MpxApp *app);
/* Room presence, shared by the lobby and the player's chip. */
typedef struct MpxPresence {
  unsigned present, waiting;
  const MpxRoomSeat *slow;
} MpxPresence;
MpxPresence mpx_room_presence(const MpxApp *app);
/* "Maya · Apple TV" is Maya. */
void mpx_room_name(const MpxRoomSeat *seat, char *out, size_t cap);
void mpx_ui_avatar(MpxUi *ui, MpxRect r, const char *name);

#endif
