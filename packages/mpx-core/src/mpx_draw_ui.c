#include "mpx_ui.h"
#include "mpx_font_atlas.h"

#include <stdio.h>
#include <string.h>

/* The frame every page shares: canvas, artwork, title block, tabs, tiles and
 * shelves. Sizes come from the Frame and tier tokens, scaled by height. */

static int16_t even(int32_t v) { return (int16_t)(v & ~1); }

int16_t mpx_ui_px(const MpxUi *ui, int32_t reference) {
  int32_t v = (reference * ui->vp.h + MPX_TIER2_LOGICAL_H / 2) /
              (int32_t)MPX_TIER2_LOGICAL_H;
  return ui->sd ? even(v) : (int16_t)v;
}

int16_t mpx_ui_line(uint8_t font_px) { return even(font_px * 5 / 4 + 1); }

/* Whose shapes characters get when a title does not tell: the open library's,
 * or on pages of several, those of the first one kept in Chinese. */
static MpxCjkForm language_of(const MpxApp *app) {
  if ((app->screen == MPX_SCREEN_LIBRARY || app->screen == MPX_SCREEN_LIST) &&
      app->library < app->library_count)
    return app->libraries[app->library].form;
  for (size_t i = 0u; i < app->library_count; ++i)
    if (app->libraries[i].form != MPX_CJK_FORM_JAPAN)
      return app->libraries[i].form;
  return MPX_CJK_FORM_JAPAN;
}

MpxUi mpx_ui_begin(MpxApp *app, MpxDrawList *list) {
  MpxUi ui = {.app = app, .list = list};
  ui.status = mpx_drawlist_reset(list, app->tier);
  list->layout = mpx_app_layout(app);
  list->cjk_form = language_of(app);
  const MpxLayoutMetrics *m = &list->layout;
  ui.vp = m->viewport;
  ui.safe = m->safe_rect;
  ui.sd = app->tier == MPX_TIER_4;
  ui.glass = app->tier == MPX_TIER_2 || app->tier == MPX_TIER_1;
  ui.font =
      ui.sd ? (MpxFont){MPX_TIER4_FONT_PX_OVERLINE, MPX_TIER4_FONT_PX_CAPTION,
                        MPX_TIER4_FONT_PX_BODY, MPX_TIER4_FONT_PX_TITLE,
                        MPX_TIER4_FONT_PX_DISPLAY}
      : app->tier == MPX_TIER_3
          ? (MpxFont){MPX_TIER3_FONT_PX_OVERLINE, MPX_TIER3_FONT_PX_CAPTION,
                      MPX_TIER3_FONT_PX_BODY, MPX_TIER3_FONT_PX_TITLE,
                      MPX_TIER3_FONT_PX_DISPLAY}
          : (MpxFont){MPX_TIER2_FONT_PX_OVERLINE, MPX_TIER2_FONT_PX_CAPTION,
                      MPX_TIER2_FONT_PX_BODY, MPX_TIER2_FONT_PX_TITLE,
                      MPX_TIER2_FONT_PX_DISPLAY};
  ui.backdrop = ui.tint = MPX_COLOR_CANVAS_RGBA8;
  ui.layer = 1u;
  ui.gap = m->poster_gap;
  ui.radius = mpx_ui_px(&ui, (int32_t)MPX_TILE_RADIUS_PX);
  ui.stroke = m->min_stroke_px;
  /* Even on 480i, so an outline never falls on a single scanline. */
  ui.rim = ui.sd ? 4 : (int16_t)MPX_FOCUS_OUTLINE_WIDTH_PX + 1;
  ui.lift = ui.sd ? 2
                  : (int16_t)(m->poster_w *
                              ((int32_t)MPX_FOCUS_SCALE_Q16 - MPX_Q16_ONE) /
                              (2 * MPX_Q16_ONE));
  ui.rail = mpx_ui_px(&ui, MPX_FRAME_RAIL_ITEM_PX);
  ui.x = mpx_ui_px(&ui, MPX_FRAME_CONTENT_INSET_PX);
  /* The rail keeps to the safe edge, and the first tile leaves air beside it
   * even when it is lifted. */
  ui.rail_x = ui.safe.x;
  const int16_t air = ui.sd ? 14 : mpx_ui_px(&ui, 16);
  int16_t clear = (int16_t)(ui.rail_x + ui.rail + air + ui.rim + ui.lift);
  if (ui.x < clear)
    ui.x = even(clear + 1);
  ui.w = (int16_t)(ui.safe.x + ui.safe.w - ui.x);
  ui.top = even(ui.safe.y + (ui.sd ? 0 : mpx_ui_px(&ui, 8)));
  ui.tab_h = mpx_ui_px(&ui, MPX_FRAME_TAB_HEIGHT_PX);
  /* Two lines of a filled tab stay under the tail of a y. */
  if (ui.tab_h < ui.font.caption + 12)
    ui.tab_h = even(ui.font.caption + 12);
  /* Tall enough for descenders, which the safe area would cut, and on SD off its
   * edge by what the deeper ones of Georgian and Armenian add. */
  ui.hint_h = even(ui.font.caption + (ui.sd ? 4 : 8));
  ui.hint_y = even(ui.safe.y + ui.safe.h - ui.hint_h - (ui.sd ? 2 : 0));
  ui.floor = even(ui.hint_y - (ui.sd ? ui.hint_h / 2 : mpx_ui_px(&ui, 32)));
  /* The places of the other TV apps, so a page is the same page there. A console
   * only ends sooner, over its hints. */
  ui.head_y = even(mpx_ui_px(&ui, 50));
  ui.page_y = even(mpx_ui_px(&ui, 64));
  ui.title_y = even(mpx_ui_px(&ui, 108));
  ui.shelf_y = even(mpx_ui_px(&ui, MPX_FRAME_SHELF_TOP_PX));
  ui.logo_h = mpx_ui_px(&ui, MPX_FRAME_SHELF_TOP_PX / 5);
  if (ui.sd) {
    ui.head_y = ui.page_y = ui.top;
    ui.title_y = even(ui.top + ui.tab_h + mpx_ui_px(&ui, 28));
    /* Right under the tallest title block, since the lines saved below it are
     * what keeps tiles, their names and the hints apart. */
    ui.shelf_y = even(ui.title_y + mpx_ui_line(ui.font.display) +
                      3 * mpx_ui_line(ui.font.body) + 12);
  }
  /* Lines enough between the header's descenders and the focus outline that no
   * single dark one is left between them on a CRT. */
  const int16_t lifted =
      (int16_t)(ui.rim + ui.lift * m->poster_h / m->poster_w);
  ui.tile_y = even(ui.shelf_y + mpx_ui_line(ui.font.title) + lifted +
                   (ui.sd ? 6 : -4));
  if (!ui.sd && ui.tile_y < ui.shelf_y + mpx_ui_px(&ui, 64))
    ui.tile_y = even(ui.shelf_y + mpx_ui_px(&ui, 64));
  ui.copy_w = mpx_ui_px(&ui, MPX_FRAME_COPY_MAX_WIDTH_PX);
  ui.action = mpx_ui_px(&ui, MPX_FRAME_ACTION_BUTTON_PX);
  ui.menu_row = mpx_ui_px(&ui, MPX_FRAME_MENU_ITEM_HEIGHT_PX);
  ui.menu_w = mpx_ui_px(&ui, MPX_FRAME_MENU_WIDTH_PX);
  ui.panel_w = mpx_ui_px(&ui, MPX_FRAME_PANEL_WIDTH_PX);
  if (ui.sd) {
    /* Text does not shrink with the picture on a CRT, so what holds it grows. */
    ui.action = even(ui.font.body + 14);
    ui.menu_row = even(ui.font.body + 12);
    const int32_t page = ui.vp.h * 4 / 3; /* The same words on a wide TV. */
    ui.menu_w = even(page * 2 / 5);
    ui.panel_w = even(page * 5 / 8);
    ui.copy_w = even(page * 11 / 16);
  }
  ui.row = -1;
  app->touch.count = 0u;
  app->touch.floor = ui.hint_y;
  return ui;
}

int16_t mpx_ui_frame(const MpxUi *ui) {
  return (int16_t)(ui->rim + ui->lift + (ui->glass ? MPX_FOCUS_GLOW_RADIUS_PX : 0));
}

MpxRect mpx_ui_tile_size(const MpxUi *ui, MpxTileShape shape) {
  const MpxLayoutMetrics *m = &ui->list->layout;
  int16_t w;
  switch (shape) {
  case MPX_SHAPE_STILL:
    w = mpx_ui_px(ui, MPX_FRAME_STILL_WIDTH_PX);
    return (MpxRect){0, 0, w,
                     even(w * (int32_t)MPX_TILE_STILL_ASPECT_H /
                          (int32_t)MPX_TILE_STILL_ASPECT_W)};
  case MPX_SHAPE_AVATAR:
    w = mpx_ui_px(ui, MPX_FRAME_AVATAR_PX);
    return (MpxRect){0, 0, w, w};
  case MPX_SHAPE_CARD:
    w = (int16_t)((ui->w - 2 * m->poster_gap) / 3);
    /* Air around two lines, which SD sets large. */
    return (MpxRect){0, 0, w,
                     even(ui->sd ? 2 * mpx_ui_line(ui->font.body) + 16
                                 : w * 3 / 10)};
  case MPX_SHAPE_ALBUM:
    return (MpxRect){0, 0, m->poster_w, even(m->poster_w)};
  case MPX_SHAPE_PHOTO: {
    const int16_t columns = (int16_t)mpx_nav_grid_columns(ui->app);
    w = (int16_t)((ui->w - mpx_ui_frame(ui) - (columns - 1) * m->poster_gap) /
                  columns);
    return (MpxRect){0, 0, w,
                     even(w * (int32_t)MPX_TILE_PHOTO_ASPECT_H /
                          (int32_t)MPX_TILE_PHOTO_ASPECT_W)};
  }
  case MPX_SHAPE_POSTER:
  default:
    return (MpxRect){0, 0, m->poster_w, m->poster_h};
  }
}

/* ---- Primitives ---------------------------------------------------------- */

static void keep(MpxUi *ui, MpxStatus st) {
  if (ui->status == MPX_OK)
    ui->status = st;
}

MpxColor mpx_ui_alpha(MpxColor color, uint8_t alpha) {
  return (color & UINT32_C(0xFFFFFF00)) | alpha;
}

MpxColor mpx_ui_mix(MpxColor from, MpxColor to, uint32_t t_q16) {
  if (t_q16 > (uint32_t)MPX_Q16_ONE)
    t_q16 = (uint32_t)MPX_Q16_ONE;
  MpxColor out = 0u;
  for (int shift = 0; shift < 32; shift += 8) {
    int32_t a = (int32_t)((from >> shift) & 0xFFu);
    int32_t b = (int32_t)((to >> shift) & 0xFFu);
    out |= (uint32_t)mpx_lerp_i32_q16(a, b, (mpx_q16_t)t_q16) << shift;
  }
  return out;
}

MpxColor mpx_ui_surface(const MpxUi *ui, MpxColor opaque, uint8_t glass_alpha) {
  return mpx_ui_alpha(opaque, ui->glass ? glass_alpha : 0xFFu);
}

void mpx_ui_fill(MpxUi *ui, MpxRect r, MpxColor color, int16_t radius) {
  if (ui->status == MPX_OK && r.w > 0 && r.h > 0)
    keep(ui, mpx_draw_round_rect(ui->list, r, color, color, 0u,
                                 (uint16_t)radius, 4u, ui->layer));
}

void mpx_ui_fade(MpxUi *ui, MpxRect r, MpxColor tl, MpxColor tr, MpxColor bl,
                 MpxColor br) {
  if (ui->status == MPX_OK && r.w > 0 && r.h > 0)
    keep(ui, mpx_draw_gradient_quad(ui->list, r, tl, tr, bl, br, 0u,
                                    MPX_CORNER_ALL, MPX_DRAW_FLAG_FULL_BLEED,
                                    ui->layer));
}

int16_t mpx_ui_width(const MpxUi *ui, const char *text, uint8_t font_px) {
  return (int16_t)(mpx_measure_text_px(ui->app->tier, text, font_px) + 2);
}

void mpx_ui_text(MpxUi *ui, MpxRect r, const char *text, MpxColor color,
                 uint8_t font_px, MpxTextAlign align) {
  if (align == MPX_ALIGN_RIGHT && text != NULL) {
    /* A last letter such as f reaches a pixel past its width, and past the edge
     * it is aligned to. */
    const int16_t w = mpx_ui_width(ui, text, font_px);
    if (w <= r.w) {
      r.x = (int16_t)(r.x + r.w - w + 2);
      r.w = w;
      align = MPX_ALIGN_LEFT;
    }
  }
  if (ui->status == MPX_OK && text != NULL && r.w > 0 && r.h > 0)
    keep(ui, mpx_draw_glyph_run_ellipsized(ui->list, r, text, color, font_px,
                                           align, ui->layer));
}

/* How much of a text goes on one line: up to a space, or between two characters
 * where their script allows it. */
static size_t line_end(const MpxUi *ui, const char *text, size_t len, int16_t w,
                       uint8_t font_px) {
  const char *p = text, *end = text + len;
  size_t fits = 0u, whole = 0u, part = 0u;
  int32_t wide = 2;
  uint32_t before = ' ';
  bool letters = false;
  while (p < end) {
    const char *from = p;
    const uint32_t cp = mpx_cjk_next(&p, end);
    if (cp == ' ' || cp == '\n' || mpx_cjk_breaks(before, cp))
      whole = (size_t)(from - text);
    wide += mpx_font_measure_text_px(from, (size_t)(p - from), font_px, ui->sd);
    if (wide > w && whole > 0u)
      return whole;
    if (wide > w && part > 0u)
      return part; /* A path or a file name breaks after a mark. */
    if (wide > w && letters)
      return fits; /* Korean without a space; a Latin word is ellipsized. */
    letters = mpx_cjk_wide(cp);
    fits = (size_t)(p - text);
    if (cp == '/' || cp == '\\' || cp == '.' || cp == '_' || cp == '-')
      part = fits;
    if (wide > w)
      return fits + strcspn(p, " \n");
    before = cp == '\n' ? ' ' : cp;
  }
  return len;
}

static int16_t paragraph(MpxUi *ui, MpxRect r, const char *text, MpxColor color,
                         uint8_t font_px, int lines, MpxTextAlign align) {
  const int16_t h = (int16_t)(mpx_ui_line(font_px) + ui->leading);
  int16_t y = r.y;
  int32_t before = -h; /* How far the line above goes past its own height. */
  while (text != NULL && *text != '\0' && lines-- > 0) {
    char line[MPX_TEXT_LINE_MAX];
    size_t take = strlen(text);
    if (lines > 0)
      take = line_end(ui, text, take, r.w, font_px);
    if (take >= sizeof(line))
      take = sizeof(line) - 1u;
    memcpy(line, text, take);
    line[take] = '\0';
    mpx_copy_text(line, sizeof(line), line);
    text += take;
    text += strspn(text, " \n");
    /* A capital with two accents moves off the line above, if that has a letter
     * that goes down to it. */
    int32_t over, under;
    mpx_font_outgrows(line, strlen(line), font_px, ui->sd, h, &over, &under);
    const int32_t air = over + before + (ui->sd ? 2 : 1);
    if (air > 0)
      y = (int16_t)(y + (ui->sd ? (air + 1) & ~1 : air));
    before = under;
    mpx_ui_text(ui, (MpxRect){r.x, y, r.w, h}, line, color, font_px, align);
    y = (int16_t)(y + h);
  }
  return (int16_t)(y - r.y);
}

int16_t mpx_ui_paragraph(MpxUi *ui, MpxRect r, const char *text, MpxColor color,
                         uint8_t font_px, int lines) {
  return paragraph(ui, r, text, color, font_px, lines, MPX_ALIGN_LEFT);
}

int16_t mpx_ui_centered(MpxUi *ui, MpxRect r, const char *text, MpxColor color,
                        uint8_t font_px, int lines) {
  return paragraph(ui, r, text, color, font_px, lines, MPX_ALIGN_CENTER);
}

int16_t mpx_ui_paragraph_h(MpxUi *ui, int16_t w, const char *text,
                           uint8_t font_px, int lines) {
  const size_t cmds = ui->list->cmd_count, used = ui->list->text_used;
  const int16_t h =
      mpx_ui_paragraph(ui, (MpxRect){ui->x, ui->safe.y, w, 0}, text,
                       MPX_COLOR_TEXT_PRIMARY_RGBA8, font_px, lines);
  ui->list->cmd_count = cmds;
  ui->list->text_used = used;
  return h;
}

static void icon_at(MpxUi *ui, MpxRect r, const char *icon, MpxColor color,
                    uint8_t px) {
  /* A symbol's width counts the space after it, which would pull it left. */
  if ((uint8_t)icon[0] == 0xEEu)
    r.x = (int16_t)(r.x + (px / 8 + 1) / 2);
  /* Never ellipsized: an icon a pixel too wide is still that icon. */
  if (ui->status == MPX_OK && r.w > 0 && r.h > 0)
    keep(ui, mpx_draw_glyph_run(ui->list, r, icon, color, px, MPX_ALIGN_CENTER,
                                ui->layer));
}

void mpx_ui_icon(MpxUi *ui, MpxRect r, const char *icon, MpxColor color) {
  icon_at(ui, r, icon, color, ui->font.body);
}

void mpx_ui_spinner(MpxUi *ui, MpxRect r, MpxColor color) {
  /* Eight dots around a circle, in Q8; the lit one leads a fading tail. */
  static const int16_t ring[8][2] = {{0, -256},  {181, -181}, {256, 0},
                                     {181, 181}, {0, 256},    {-181, 181},
                                     {-256, 0},  {-181, -181}};
  enum { DOTS = 8, TURN_MS = 5 * MPX_MOTION_LIFT_MS };
  int16_t size = r.w < r.h ? r.w : r.h;
  int16_t dot = even(size / 6 < 4 ? 4 : size / 6);
  int16_t radius = (int16_t)((size - dot) / 2);
  unsigned lit =
      (unsigned)(ui->app->now_ms * DOTS / TURN_MS % (unsigned)DOTS);
  for (unsigned i = 0u; i < DOTS; ++i) {
    unsigned age = (lit + DOTS - i) % DOTS;
    MpxRect d = {
        (int16_t)(r.x + (r.w - dot) / 2 + ring[i][0] * radius / 256),
        even(r.y + (r.h - dot) / 2 + ring[i][1] * radius / 256), dot, dot};
    /* Square on SD, where a round dot of four lines would flicker. */
    mpx_ui_fill(ui, d, mpx_ui_alpha(color, (uint8_t)(255u - age * 28u)),
                ui->sd ? 0 : (int16_t)(dot / 2));
  }
}

void mpx_ui_progress(MpxUi *ui, MpxRect track, uint32_t done, uint32_t total) {
  if (total == 0u)
    return;
  int16_t radius = (int16_t)(track.h / 2);
  mpx_ui_fill(ui, track, mpx_ui_alpha(MPX_COLOR_TEXT_PRIMARY_RGBA8, 0x50u),
              radius);
  uint64_t at = done > total ? total : done;
  track.w = (int16_t)((uint64_t)track.w * at / total);
  if (at > 0u && track.w < track.h)
    track.w = track.h;
  mpx_ui_fill(ui, track, MPX_COLOR_ACCENT_RGBA8, radius);
}

/* ---- Artwork ------------------------------------------------------------- */

static uint32_t hash_path(const char *path, MpxArtForm form, int16_t w, int16_t h) {
  uint32_t hash = UINT32_C(2166136261);
  for (const char *p = path; *p != '\0'; ++p)
    hash = (hash ^ (uint8_t)*p) * UINT32_C(16777619);
  hash = (hash ^ (uint32_t)w) * UINT32_C(16777619);
  hash = (hash ^ (uint32_t)h) * UINT32_C(16777619);
  hash = (hash ^ (uint32_t)form) * UINT32_C(16777619);
  return hash != 0u ? hash : 1u;
}

/* The slot holding this artwork. Asks for it when there is none. */
static const MpxArtSlot *find_picture(MpxUi *ui, const char *path, MpxArtForm form,
                                      int16_t w, int16_t h, uint32_t *id) {
  MpxApp *app = ui->app;
  uint32_t hash = hash_path(path, form, w, h);
  for (size_t i = 0u; i < mpx_app_art_slots(app->tier); ++i) {
    MpxArtSlot *slot = &app->art[i];
    if (slot->hash != hash)
      continue;
    slot->used_frame = app->perf.frame_index;
    *id = MPX_APP_ART_FIRST_ID + (uint32_t)i;
    return slot;
  }
  for (size_t i = 0u; i < app->want_count; ++i)
    if (app->wants[i].hash == hash)
      return NULL;
  if (app->want_count < MPX_APP_ART_WANTS) {
    MpxArtWant *want = &app->wants[app->want_count++];
    want->hash = hash;
    want->w = (uint16_t)w;
    want->h = (uint16_t)h;
    want->form = form;
    mpx_copy_text(want->path, sizeof(want->path), path);
  }
  return NULL;
}

static uint32_t art_id_as(MpxUi *ui, const char *path, MpxArtForm form, int16_t w,
                          int16_t h, uint32_t *rgb) {
  if (path == NULL || path[0] == '\0')
    return 0u;
  uint32_t id = 0u;
  if (path[0] == '#') {
    for (const char *p = path + 1; *p >= '0' && *p <= '9'; ++p)
      id = id * 10u + (uint32_t)(*p - '0');
    return id;
  }
  const MpxArtSlot *slot = find_picture(ui, path, form, w, h, &id);
  if (slot == NULL || !slot->ready)
    return 0u;
  if (rgb != NULL)
    *rgb = slot->rgb;
  return id;
}

static uint32_t art_id(MpxUi *ui, const char *path, int16_t w, int16_t h,
                       uint32_t *rgb) {
  return art_id_as(ui, path, MPX_ART_FILLS, w, h, rgb);
}

/* A mosaic of what is in a library or a playlist is busy behind a page, and a wash
 * of its colors is not. Any other picture stays sharp. */
static uint32_t backdrop_id(MpxUi *ui, const char *path, int16_t w, int16_t h,
                            uint32_t *rgb) {
  return art_id_as(ui, path,
                   strstr(path, "/composite/") != NULL ? MPX_ART_BLURRED
                                                       : MPX_ART_FILLS,
                   w, h, rgb);
}

/* The server has no picture, or the one it named did not load. */
static bool art_missing(MpxUi *ui, const char *path, MpxRect ask) {
  uint32_t id;
  if (path == NULL || path[0] == '\0')
    return true;
  if (path[0] == '#')
    return false;
  const MpxArtSlot *slot =
      find_picture(ui, path, MPX_ART_FILLS, ask.w, ask.h, &id);
  return slot != NULL && !slot->ready;
}

/* The last tile of a shelf runs on to the edge of the screen. SD keeps it where
 * every television shows it. */
static bool past_safe(const MpxUi *ui, MpxRect r) {
  return !ui->sd && r.x + r.w > ui->safe.x + ui->safe.w;
}

bool mpx_ui_picture(MpxUi *ui, MpxRect r, const char *path, int16_t radius,
                    MpxRect ask) {
  uint32_t id = art_id(ui, path, ask.w, ask.h, NULL);
  if (ui->status != MPX_OK || id == 0u)
    return false;
  keep(ui, (past_safe(ui, r) ? mpx_draw_texture_quad_rounded_bleed
                             : mpx_draw_texture_quad_rounded)(
               ui->list, r, id, MPX_COLOR_TEXT_PRIMARY_RGBA8, (uint16_t)radius,
               ui->layer));
  return true;
}

/* ask is the size to fetch: the same for a tile at rest and lifted. */
static bool image(MpxUi *ui, MpxRect r, const char *path, int16_t radius,
                  MpxRect ask) {
  if (mpx_ui_picture(ui, r, path, radius, ask))
    return true;
  if (ui->status != MPX_OK)
    return false;
  keep(ui, mpx_draw_gradient_quad(
               ui->list, r, MPX_COLOR_SURFACE3_RGBA8, MPX_COLOR_SURFACE2_RGBA8,
               MPX_COLOR_SURFACE2_RGBA8, MPX_COLOR_SURFACE1_RGBA8,
               (uint16_t)radius, MPX_CORNER_ALL,
               past_safe(ui, r) ? MPX_DRAW_FLAG_FULL_BLEED : MPX_DRAW_FLAG_NONE,
               ui->layer));
  return false;
}

/* The artwork's color, dark enough that every text color keeps its contrast. */
static MpxColor dim(uint32_t rgb) {
  enum { BRIGHTEST = 0x78 };
  uint32_t r = rgb >> 24, g = rgb >> 16 & 0xFFu, b = rgb >> 8 & 0xFFu;
  uint32_t top = r > g ? r : g;
  top = top > b ? top : b;
  if (top > BRIGHTEST) {
    r = r * BRIGHTEST / top;
    g = g * BRIGHTEST / top;
    b = b * BRIGHTEST / top;
  }
  return r << 24 | g << 16 | b << 8 | 0xFFu;
}

MpxColor mpx_ui_backdrop_at(const MpxUi *ui, int32_t x, int32_t y) {
  /* A third of the tint in the top left corner, behind the title, and all of it
   * in the bottom right one. Straight down on SD, where a CPU that fills whole
   * lines with one color saves most of the time a page takes. */
  const int64_t down = (int64_t)y * MPX_Q16_ONE / ui->vp.h;
  const int64_t along =
      ui->sd ? down : (down + (int64_t)x * MPX_Q16_ONE / ui->vp.w) / 2;
  const int64_t t = along < 0 ? 0 : along > MPX_Q16_ONE ? MPX_Q16_ONE : along;
  return mpx_ui_mix(mpx_ui_mix(MPX_COLOR_CANVAS_RGBA8, ui->tint, MPX_Q16_ONE / 3),
                    ui->tint, (uint32_t)t);
}

/* Where it is whole, the canvas beside it goes on without an edge. */
void mpx_ui_shade(MpxUi *ui, MpxRect r, uint8_t tl, uint8_t tr, uint8_t bl,
                  uint8_t br) {
  const int32_t right = r.x + r.w, low = r.y + r.h;
  mpx_ui_fade(ui, r, mpx_ui_alpha(mpx_ui_backdrop_at(ui, r.x, r.y), tl),
              mpx_ui_alpha(mpx_ui_backdrop_at(ui, right, r.y), tr),
              mpx_ui_alpha(mpx_ui_backdrop_at(ui, r.x, low), bl),
              mpx_ui_alpha(mpx_ui_backdrop_at(ui, right, low), br));
}

/* What keeps secondary text at 4.5:1 over a pure white picture. */
#define COPY_SHADE 0.74f

/* How much of the canvas covers the picture `x` columns into it, of `w`. The copy
 * ends after `copy` of them, and up to there the shade never drops below that. A line shows wherever the
 * shade changes its pace at once, so it never does: it eases away from the canvas,
 * and is gone at the edge of the screen. */
static uint8_t copy_shade(float x, float w, float copy) {
  const float least = COPY_SHADE, given = 1.0f - least;
  const float free_at = 0.55f * w, u = x < free_at ? x / free_at : 1.0f;
  const float early = copy < free_at ? copy / free_at : 1.0f;
  float shade;
  if (early * early * (3.0f - 2.0f * early) <= given) {
    /* The copy hardly reaches the picture, which opens up before the edge. */
    shade = 1.0f - u * u * (3.0f - 2.0f * u);
  } else if (x <= copy) {
    shade = 1.0f - given * (x / copy) * (x / copy);
  } else {
    const float v = (x - copy) / (w - copy);
    const float pace = 2.0f * given / copy * (w - copy) / least;
    const float k = pace < 1.0f ? pace : 1.0f;
    shade = least * (1.0f - k * v - (1.0f - k) * v * v);
  }
  return (uint8_t)(shade * 255.0f + 0.5f);
}

static void shade_copy(MpxUi *ui, MpxRect art) {
  enum { UNDER = 4, BESIDE = 8 }; /* Straight pieces that make the curve. */
  const int32_t copy = ui->x + ui->copy_w - art.x;
  int32_t from = 0;
  uint8_t left = 255u;
  for (int32_t i = 1; i <= UNDER + BESIDE; ++i) {
    const int32_t to = i <= UNDER
                           ? copy * i / UNDER
                           : copy + (art.w - copy) * (i - UNDER) / BESIDE;
    const uint8_t right = copy_shade((float)to, (float)art.w, (float)copy);
    /* The first one covers what rounding leaves of the picture's edge. */
    const int32_t before = i == 1 ? 2 : 0;
    mpx_ui_shade(ui,
                 (MpxRect){(int16_t)(art.x + from - before), art.y,
                           (int16_t)(to - from + before), art.h},
                 left, right, left, right);
    from = to;
    left = right;
  }
}

static void ambient(MpxUi *ui, bool picture, bool tiles) {
  MpxApp *app = ui->app;
  const uint8_t layer = ui->layer;
  ui->layer = 0u;
  /* The picture is 16:9 against the top right corner. */
  const int16_t h = even(
      (int32_t)(((int64_t)ui->vp.h * MPX_HERO_HEIGHT_VH_Q16 / 100) >> 16));
  const int16_t w = even(h * (int32_t)MPX_HERO_BACKDROP_ASPECT_W /
                         (int32_t)MPX_HERO_BACKDROP_ASPECT_H);
  const int16_t ask_w = ui->sd ? 240 : ui->glass ? 960 : 640;
  const int16_t ask_h = ui->sd ? 136 : ui->glass ? 540 : 360;
  uint32_t rgb = 0u, last_rgb = 0u;
  uint32_t id = backdrop_id(ui, app->ambient, ask_w, ask_h, &rgb);
  uint32_t last =
      ui->glass ? backdrop_id(ui, app->ambient_last, ask_w, ask_h, &last_rgb) : 0u;
  uint32_t t = (uint32_t)MPX_Q16_ONE;
  if (ui->glass && app->now_ms - app->ambient_ms < MPX_MOTION_SHEET_MS)
    t = (uint32_t)((app->now_ms - app->ambient_ms) * MPX_Q16_ONE /
                   MPX_MOTION_SHEET_MS);
  if (rgb != 0u)
    ui->tint = mpx_ui_mix(MPX_COLOR_CANVAS_RGBA8, dim(rgb),
                          MPX_FRAME_AMBIENT_TINT_Q16);
  if (last_rgb != 0u && t < (uint32_t)MPX_Q16_ONE)
    ui->tint = mpx_ui_mix(mpx_ui_mix(MPX_COLOR_CANVAS_RGBA8, dim(last_rgb),
                                     MPX_FRAME_AMBIENT_TINT_Q16),
                          ui->tint, t);
  ui->backdrop = mpx_ui_backdrop_at(ui, ui->vp.w / 2, ui->vp.h / 2);
  mpx_ui_shade(ui, ui->vp, 255u, 255u, 255u, 255u);
  if (!picture || (id == 0u && last == 0u)) {
    ui->layer = layer;
    return;
  }
  const MpxRect art = {(int16_t)(ui->vp.w - w), 0, w, h};
  if (last != 0u && t < (uint32_t)MPX_Q16_ONE && ui->status == MPX_OK)
    keep(ui, mpx_draw_texture_quad_full_bleed(
                 ui->list, art, last, MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->layer));
  if (id != 0u && ui->status == MPX_OK)
    keep(ui,
         mpx_draw_texture_quad_full_bleed(
             ui->list, art, id,
             mpx_ui_alpha(MPX_COLOR_TEXT_PRIMARY_RGBA8, (uint8_t)(t * 255u >> 16)),
             ui->layer));
  /* It goes into the canvas below, */
  const int16_t half = even(h * 11 / 20), left = (int16_t)(art.x - 2);
  const uint8_t over = tiles ? (uint8_t)(COPY_SHADE * 255.0f + 1.0f) : 0u;
  if (tiles) {
    /* No page has a name under a tile in its first quarter. */
    const int16_t from = even(ui->vp.h / 4);
    mpx_ui_shade(ui, (MpxRect){left, 0, (int16_t)(w + 2), from}, 0u, 0u, over, over);
    mpx_ui_shade(ui, (MpxRect){left, from, (int16_t)(w + 2), (int16_t)(half - from)},
                 over, over, over, over);
  }
  mpx_ui_shade(ui, (MpxRect){left, half, (int16_t)(w + 2), (int16_t)(h - half + 2)},
               over, over, 255u, 255u);
  /* and on the left. Last, so that its edge there is exactly the canvas beside it. */
  shade_copy(ui, art);
  ui->layer = layer;
}

void mpx_ui_ambient(MpxUi *ui, bool picture) { ambient(ui, picture, false); }

static void ambient_beside(MpxUi *ui, int16_t words, bool tiles) {
  const int16_t copy = ui->copy_w;
  ui->copy_w = words;
  ambient(ui, true, tiles);
  ui->copy_w = copy;
}

void mpx_ui_ambient_beside(MpxUi *ui, int16_t words) {
  ambient_beside(ui, words, false);
}

void mpx_ui_ambient_tiles(MpxUi *ui, int16_t words) { ambient_beside(ui, words, true); }

/* ---- Page parts ---------------------------------------------------------- */

static void outline(MpxUi *ui, MpxRect r, MpxColor color, int16_t radius) {
  if (ui->status == MPX_OK)
    keep(ui, mpx_draw_round_rect(ui->list, r, 0u, color, (uint8_t)ui->stroke,
                                 (uint16_t)radius, 4u, ui->layer));
}

/* Where the fact at from ends. "S2 \xC2\xB7 E4" is one. */
static const char *fact_end(const char *from) {
  static const char sep[] = " \xC2\xB7 ";
  const char *end = strstr(from, sep);
  if (end != NULL && from[0] == 'S' && from[1] >= '0' && from[1] <= '9' &&
      !strncmp(end + sizeof(sep) - 1u, "E", 1u))
    end = strstr(end + sizeof(sep) - 1u, sep);
  return end != NULL ? end : from + strlen(from);
}

/* Year, length and the like side by side, who it is for in a frame of its own, and
 * what people think of it. draw is false to measure. */
static int16_t facts_at(MpxUi *ui, int16_t x, int16_t y, const char *facts,
                        bool draw) {
  const uint8_t px = ui->font.caption;
  const int16_t gap = ui->sd ? 12 : mpx_ui_px(ui, 24), line = mpx_ui_line(px);
  const int16_t right = (int16_t)(ui->x + ui->copy_w);
  while (*facts != '\0') {
    const char *end = fact_end(facts);
    char fact[MPX_APP_META_MAX + 64];
    size_t n = (size_t)(end - facts);
    n = n < sizeof(fact) ? n : sizeof(fact) - 1u;
    memcpy(fact, facts, n);
    fact[n] = '\0';
    int16_t w = mpx_ui_width(ui, fact, px);
    if (draw && x + w > right)
      w = (int16_t)(right - x);
    if (draw)
      mpx_ui_text(ui, (MpxRect){x, y, w, line}, fact,
                  MPX_COLOR_TEXT_SECONDARY_RGBA8, px, MPX_ALIGN_LEFT);
    x = (int16_t)(x + w + gap);
    facts = *end != '\0' ? end + 4 : end;
  }
  return x;
}

void mpx_ui_bone(MpxUi *ui, MpxRect r) {
  /* As high as small letters are, in the middle of the line. */
  const int16_t h = even(r.h / 2);
  mpx_ui_fill(ui, (MpxRect){r.x, even(r.y + (r.h - h) / 2), r.w, h},
              MPX_UI_BONE, ui->radius < h / 2 ? ui->radius : (int16_t)(h / 2));
}

MpxShelf *mpx_ui_blank(MpxUi *ui, size_t index, MpxTileShape shape) {
  MpxShelf *shelf = &ui->app->shelves[MPX_APP_PAGE_SHELVES - 1u - index];
  mpx_list_init(&shelf->list, shelf->items, MPX_APP_SHELF_ITEMS, MPX_APP_SHELF_PAGE,
                shape, "");
  return shelf;
}

static void facts_line(MpxUi *ui, const MpxCatalogItem *item,
                       const char *metadata, int16_t y) {
  const uint8_t px = ui->font.caption;
  const int16_t line = mpx_ui_line(px), pad = ui->sd ? 6 : mpx_ui_px(ui, 8);
  const int16_t gap = ui->sd ? 12 : mpx_ui_px(ui, 24), star = ui->font.body;
  const int16_t badge = item->rating[0] == '\0'
                            ? 0
                            : (int16_t)(mpx_ui_width(ui, item->rating, px) + 2 * pad);
  const char *score = ui->score != NULL ? ui->score : "";
  const int16_t liked =
      score[0] == '\0' ? 0 : (int16_t)(star + pad / 2 + mpx_ui_width(ui, score, px));
  /* The genres go first when a line is full, and then the score. */
  char facts[MPX_APP_META_MAX + 64];
  mpx_copy_text(facts, sizeof(facts), metadata);
  const int16_t right = (int16_t)(ui->x + ui->copy_w);
  if (ui->genres != NULL) {
    mpx_join_text(facts, sizeof(facts), ui->genres);
    if (facts_at(ui, ui->x, y, facts, false) + badge + gap + liked > right)
      mpx_copy_text(facts, sizeof(facts), metadata);
  }
  int16_t room = badge > 0 ? (int16_t)(badge + gap) : 0;
  const int16_t all = ui->copy_w;
  ui->copy_w = (int16_t)(ui->copy_w - room);
  int16_t x = facts_at(ui, ui->x, y, facts, true);
  ui->copy_w = all;
  if (badge > 0) {
    const int16_t h = even(px + (ui->sd ? 4 : 10));
    const MpxRect r = {x, even(y + (line - h) / 2), badge, h};
    outline(ui, r, mpx_ui_surface(ui, MPX_COLOR_SURFACE4_RGBA8, 0xFFu), ui->sd ? 2 : 6);
    mpx_ui_text(ui, r, item->rating, MPX_COLOR_TEXT_PRIMARY_RGBA8, px,
                MPX_ALIGN_CENTER);
    x = (int16_t)(x + badge + gap);
  }
  if (liked == 0 || x + liked > right)
    return;
  mpx_ui_icon(ui, (MpxRect){x, y, star, line}, MPX_ICON_STAR,
              MPX_COLOR_TEXT_PRIMARY_RGBA8);
  x = (int16_t)(x + star + pad / 2);
  mpx_ui_text(ui, (MpxRect){x, y, (int16_t)(right - x), line}, score,
              MPX_COLOR_TEXT_PRIMARY_RGBA8, px, MPX_ALIGN_LEFT);
}

/* A CRT blurs small lettering, so SD keeps to its own type. */
static const char *logo_of(const MpxUi *ui, const MpxCatalogItem *item) {
  if (ui->sd || item == NULL)
    return "";
  return ui->logo != NULL && ui->logo[0] != '\0' ? ui->logo : item->logo;
}

static const MpxArtSlot *find_logo(MpxUi *ui, const char *path, uint32_t *id) {
  const int16_t w = even((int32_t)(
      ((int64_t)ui->vp.w * MPX_HERO_LOGO_MAX_WIDTH_PCT_Q16 / 100) >> 16));
  return find_picture(ui, path, MPX_ART_TITLE, w, ui->logo_h, id);
}

bool mpx_ui_has_logo(MpxUi *ui, const MpxCatalogItem *item) {
  const char *path = logo_of(ui, item);
  uint32_t id;
  if (path[0] == '\0')
    return false;
  const MpxArtSlot *slot = find_logo(ui, path, &id);
  return slot == NULL || slot->ready;
}

void mpx_ui_logos_near(MpxUi *ui, const MpxList *list,
                       const MpxCatalogItem *items) {
  for (uint32_t i = 0u; i < 3u; i += 2u) {
    const MpxCatalogItem *item =
        list->focus + i > 0u ? mpx_list_at(list, items, list->focus + i - 1u)
                             : NULL;
    (void)mpx_ui_has_logo(ui, item);
  }
}

void mpx_ui_logo(MpxUi *ui, MpxRect box, const char *path) {
  uint32_t id = 0u;
  const int16_t radius = ui->radius;
  const MpxArtSlot *slot =
      path[0] != '\0'
          ? find_picture(ui, path, MPX_ART_CHANNEL, box.w, box.h, &id)
          : NULL;
  if (slot == NULL || !slot->ready) {
    /* None yet, or none at all. */
    mpx_ui_fill(ui, box, mpx_ui_surface(ui, MPX_COLOR_SURFACE2_RGBA8, 0xD0u), radius);
    if (slot != NULL || path[0] == '\0')
      mpx_ui_icon(ui, box, MPX_ICON_TV, MPX_COLOR_TEXT_TERTIARY_RGBA8);
    return;
  }
  /* A dark one stands on a light ground. An SD console keeps no clear pixels, so
   * there the ground is part of every logo. */
  if (slot->dark || ui->sd)
    mpx_ui_fill(ui, box, slot->dark ? MPX_COLOR_TEXT_PRIMARY_RGBA8
                                    : MPX_COLOR_SURFACE2_RGBA8, radius);
  const int16_t inset = slot->dark ? (int16_t)(box.w / 10) : 0;
  MpxRect r = {0, 0, (int16_t)((box.w - 2 * inset) * slot->w / box.w),
               (int16_t)((box.h - 2 * inset) * slot->h / box.h)};
  r.w = r.w < 2 ? 2 : r.w;
  r.h = r.h < 2 ? 2 : even(r.h);
  r.x = (int16_t)(box.x + (box.w - r.w) / 2);
  r.y = even(box.y + (box.h - r.h) / 2);
  if (ui->status == MPX_OK)
    keep(ui, mpx_draw_texture_quad_rounded(
                 ui->list, r, id, MPX_COLOR_TEXT_PRIMARY_RGBA8,
                 (uint16_t)(slot->clear ? 0 : radius), ui->layer));
}

/* The name in type until its logo is there, then the logo, both standing on the
 * same line. */
static void title_logo(MpxUi *ui, const char *path, const char *name, int16_t y) {
  uint32_t id = 0u, t = 0u;
  const MpxArtSlot *slot = find_logo(ui, path, &id);
  if (slot != NULL) {
    const uint64_t age = ui->app->now_ms - slot->ready_ms;
    t = ui->glass && age < MPX_MOTION_LIFT_MS
            ? (uint32_t)(age * MPX_Q16_ONE / MPX_MOTION_LIFT_MS)
            : (uint32_t)MPX_Q16_ONE;
  }
  const uint8_t shown = (uint8_t)(t * 255u >> 16);
  if (t < (uint32_t)MPX_Q16_ONE) {
    const MpxColor color =
        mpx_ui_alpha(MPX_COLOR_TEXT_PRIMARY_RGBA8, (uint8_t)(255u - shown));
    const bool one = mpx_ui_width(ui, name, ui->font.display) <= ui->copy_w;
    const int16_t h =
        one ? mpx_ui_line(ui->font.display) : (int16_t)(2 * mpx_ui_line(ui->font.title));
    MpxRect r = {ui->x, even(y + ui->logo_h - h), ui->copy_w, h};
    if (one)
      mpx_ui_text(ui, r, name, color, ui->font.display, MPX_ALIGN_LEFT);
    else
      mpx_ui_paragraph(ui, r, name, color, ui->font.title, 2);
  }
  if (slot == NULL || shown == 0u || ui->status != MPX_OK)
    return;
  const MpxRect r = {ui->x, (int16_t)(y + ui->logo_h - slot->h), (int16_t)slot->w,
                     (int16_t)slot->h};
  keep(ui, mpx_draw_texture_quad_rounded(
               ui->list, r, id, mpx_ui_alpha(UINT32_C(0xFFFFFFFF), shown), 0u,
               ui->layer));
}

int16_t mpx_ui_title_block(MpxUi *ui, const MpxCatalogItem *item, int16_t y,
                           int lines) {
  const int16_t w = ui->copy_w;
  const int16_t display = mpx_ui_line(ui->font.display);
  const int16_t line = mpx_ui_line(ui->font.caption);
  const int16_t air = ui->sd ? 0 : mpx_ui_px(ui, 14);
  if (item == NULL) {
    /* Shaped like the text it stands in for. */
    mpx_ui_bone(ui, (MpxRect){ui->x, y, (int16_t)(w / 2), display});
    y = even(y + display + air);
    mpx_ui_bone(ui, (MpxRect){ui->x, y, (int16_t)(w / 3), line});
    y = even(y + line + (ui->sd ? 2 : air));
    for (int i = 1; i <= lines; ++i) {
      mpx_ui_bone(ui, (MpxRect){ui->x, y, (int16_t)(i < lines ? w : w * 2 / 3), line});
      y = even(y + line + (ui->glass ? 4 : 0));
    }
    return y;
  }
  const bool episode = item->type == MPX_ITEM_EPISODE && item->show_title[0];
  const char *name = episode ? item->show_title : item->title;
  if (mpx_ui_has_logo(ui, item)) {
    title_logo(ui, logo_of(ui, item), name, y);
    y = even(y + ui->logo_h + mpx_ui_px(ui, 20));
  } else if (mpx_ui_width(ui, name, ui->font.display) <= w) {
    mpx_ui_text(ui, (MpxRect){ui->x, y, w, display}, name,
                MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.display, MPX_ALIGN_LEFT);
    y = even(y + display + air);
  } else if (ui->glass && !episode) {
    y = even(y + air +
             mpx_ui_paragraph(ui, (MpxRect){ui->x, y, w, 0}, name,
                              MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.display, 2));
  } else {
    /* Two smaller lines, and one from the summary. */
    y = even(y + air / 2 +
             mpx_ui_paragraph(ui, (MpxRect){ui->x, y, w, 0}, name,
                              MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.title, 2));
    --lines;
  }
  const char *under = episode                        ? item->title
                      : item->type == MPX_ITEM_ALBUM ? item->show_title
                                                     : "";
  if (under[0] != '\0') {
    const uint8_t px = ui->sd ? ui->font.body : ui->font.title;
    const int16_t h = mpx_ui_line(px);
    mpx_ui_text(ui, (MpxRect){ui->x, y, w, h}, under, MPX_COLOR_TEXT_PRIMARY_RGBA8,
                px, MPX_ALIGN_LEFT);
    y = even(y + h + air);
    --lines;
  }
  /* Whose album it is stands in a line of its own already. */
  const char *facts = item->metadata;
  if (item->type == MPX_ITEM_ALBUM && under[0] != '\0' &&
      !strncmp(facts, under, strlen(under)))
    facts = *fact_end(facts) != '\0' ? fact_end(facts) + 4 : fact_end(facts);
  if (facts[0] != '\0' || item->rating[0] != '\0') {
    facts_line(ui, item, facts, y);
    y = even(y + line + (ui->sd ? 2 : air));
  }
  if (item->summary[0] == '\0' || lines <= 0)
    return y;
  ui->leading = ui->glass ? 4 : 0;
  y = even(y + mpx_ui_paragraph(ui, (MpxRect){ui->x, y, w, line}, item->summary,
                                ui->sd ? MPX_COLOR_TEXT_SECONDARY_RGBA8
                                       : MPX_COLOR_TEXT_PRIMARY_RGBA8,
                                ui->font.caption, lines));
  ui->leading = 0;
  return y;
}

static void touch_tab(MpxUi *ui, MpxRect r, int away) {
  mpx_ui_touch(ui, (MpxTouchTarget){.rect = r,
                                    .kind = MPX_TOUCH_TAB,
                                    .row = -1,
                                    .col = (int16_t)away});
}

void mpx_ui_tabs(MpxUi *ui, const char *const *labels, size_t count,
                 size_t selected, bool focused) {
  const int16_t inset = ui->sd ? 2 : 4;
  const int16_t pad = ui->sd ? 8 : even(ui->tab_h / 2);
  const int16_t mark = ui->font.body;
  int16_t widths[16];
  if (count == 0u || count > 16u || selected >= count)
    return;
  const int16_t room = (int16_t)(ui->w - 2 * inset);
  int32_t total = 0;
  for (size_t i = 0u; i < count; ++i) {
    widths[i] =
        (int16_t)(mpx_ui_width(ui, labels[i], ui->font.caption) + 2 * pad);
    total += widths[i];
  }
  /* When they do not fit, only whole ones show, and an arrow stands for the
   * rest. The one after the selected tab shows too, since it is a press away. */
  size_t first = 0u, last = count;
  if (total > room) {
    const int16_t shown = (int16_t)(room - 2 * mark);
    const size_t next = selected + 1u < count ? selected + 1u : selected;
    total = 0;
    for (size_t i = 0u; i <= next; ++i)
      total += widths[i];
    while (first < selected && total > shown)
      total -= widths[first++];
    last = next + 1u;
    if (total > shown) {
      total -= next > selected ? widths[next] : 0;
      last = selected + 1u;
    }
    while (last < count && total + widths[last] <= shown)
      total += widths[last++];
    if (total > shown)
      widths[selected] = (int16_t)(total = shown);
  }
  const int16_t before = first > 0u ? mark : 0, after = last < count ? mark : 0;
  MpxRect pill = {ui->x, ui->top, (int16_t)(total + before + after + 2 * inset),
                  ui->tab_h};
  mpx_ui_fill(ui, pill, mpx_ui_surface(ui, MPX_COLOR_SURFACE2_RGBA8, 0xE0u),
              (int16_t)(pill.h / 2));
  MpxRect tab = {(int16_t)(pill.x + inset), even(pill.y + inset), before,
                 (int16_t)(pill.h - 2 * inset)};
  if (before > 0) {
    mpx_ui_icon(ui, tab, MPX_ICON_LEFT, MPX_COLOR_TEXT_SECONDARY_RGBA8);
    touch_tab(ui, tab, -1);
  }
  for (size_t i = first; i < last; ++i) {
    tab.x = (int16_t)(tab.x + tab.w);
    tab.w = widths[i];
    touch_tab(ui, tab, (int)i - (int)selected);
    const bool on = i == selected;
    /* A thin line around it would flicker on a CRT. */
    if (on && !focused && !ui->sd)
      outline(ui, tab, MPX_COLOR_TEXT_PRIMARY_RGBA8, (int16_t)(tab.h / 2));
    else if (on)
      mpx_ui_fill(ui, tab,
                  focused ? MPX_COLOR_ACCENT_RGBA8
                          : mpx_ui_surface(ui, MPX_COLOR_SURFACE4_RGBA8, 0xFFu),
                  (int16_t)(tab.h / 2));
    mpx_ui_text(ui,
                (MpxRect){(int16_t)(tab.x + pad), tab.y,
                          (int16_t)(tab.w - 2 * pad), tab.h},
                labels[i],
                on && focused ? MPX_COLOR_ON_ACCENT_RGBA8
                : on          ? MPX_COLOR_TEXT_PRIMARY_RGBA8
                              : MPX_COLOR_TEXT_SECONDARY_RGBA8,
                ui->font.caption, MPX_ALIGN_CENTER);
  }
  if (after > 0) {
    tab.x = (int16_t)(tab.x + tab.w);
    tab.w = after;
    mpx_ui_icon(ui, tab, MPX_ICON_RIGHT, MPX_COLOR_TEXT_SECONDARY_RGBA8);
    touch_tab(ui, tab, 1);
  }
}

static uint8_t button_px(const MpxUi *ui) {
  return ui->chips ? ui->font.caption : ui->font.body;
}

int16_t mpx_ui_button_w(const MpxUi *ui, int16_t h, bool marked,
                        const char *label) {
  const int16_t pad = even(h * 2 / 5);
  return label == NULL
             ? ui->sd || ui->round ? h : (int16_t)(h * 5 / 4)
             : (int16_t)(2 * pad + mpx_ui_width(ui, label, button_px(ui)) +
                         (marked ? ui->font.body + 2 + pad / 2 : 0));
}

int16_t mpx_ui_button(MpxUi *ui, int16_t x, int16_t y, int16_t h,
                      const char *icon, const char *label, bool focused,
                      bool busy) {
  focused = focused && !ui->app->on_song;
  const int16_t pad = even(h * 2 / 5);
  const int16_t mark = (int16_t)(ui->font.body + 2);
  const bool marked = icon != NULL || busy;
  int16_t text = label != NULL ? mpx_ui_width(ui, label, button_px(ui)) : 0;
  const int16_t w = mpx_ui_button_w(ui, h, marked, label);
  MpxRect r = {x, y, w, h};
  MpxColor ink =
      focused ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8;
  mpx_ui_fill(ui, r,
              focused ? MPX_COLOR_ACCENT_RGBA8
                      : mpx_ui_surface(ui, MPX_COLOR_SURFACE3_RGBA8, 0xFFu),
              (int16_t)(h / 2));
  if (marked) {
    MpxRect at = label == NULL ? r : (MpxRect){(int16_t)(x + pad), y, mark, h};
    if (label == NULL && icon != NULL && !strcmp(icon, MPX_ICON_PLAY))
      at.x = (int16_t)(at.x + mark / 10); /* A letter's triangle leans left. */
    if (busy)
      mpx_ui_spinner(ui,
                     (MpxRect){(int16_t)(at.x + (at.w - mark) / 2),
                               even(y + (h - mark) / 2), mark, mark},
                     ink);
    else
      mpx_ui_icon(ui, at, icon, ink);
  }
  if (label != NULL)
    mpx_ui_text(ui, (MpxRect){(int16_t)(x + w - pad - text), y, text, h}, label,
                ink, button_px(ui), MPX_ALIGN_LEFT);
  return w;
}

/* A library: its symbol, its name, and whether it is pinned to the menu. */
static void tile_library(MpxUi *ui, MpxRect r, const MpxCatalogItem *item,
                         bool focused) {
  const MpxApp *app = ui->app;
  mpx_ui_fill(ui, r,
              focused ? MPX_COLOR_ACCENT_RGBA8
                      : mpx_ui_surface(ui, MPX_COLOR_SURFACE2_RGBA8, 0xFFu),
              (int16_t)(2 * ui->radius));
  if (item == NULL)
    return;
  const MpxLibrary *library =
      item->slot <= app->library_count ? &app->libraries[item->slot - 1u] : NULL;
  const MpxColor ink =
      focused ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8;
  const int16_t pad = ui->sd ? 10 : mpx_ui_px(ui, 32), mark = ui->font.body;
  mpx_ui_icon(ui, (MpxRect){(int16_t)(r.x + pad), r.y, mark, r.h},
              library != NULL ? mpx_nav_library_icon(library->type) : MPX_ICON_TV,
              ink);
  int16_t right = (int16_t)(r.x + r.w - pad);
  if (library != NULL && library->pinned) {
    right = (int16_t)(right - mark);
    mpx_ui_icon(ui, (MpxRect){right, r.y, mark, r.h}, MPX_ICON_PIN, ink);
  }
  const int16_t x = (int16_t)(r.x + pad + mark + (ui->sd ? 8 : mpx_ui_px(ui, 28)));
  mpx_ui_text(ui, (MpxRect){x, r.y, (int16_t)(right - 4 - x), r.h}, item->title,
              ink, ui->font.body, MPX_ALIGN_LEFT);
}

/* The light around the focused tile. */
static void rim(MpxUi *ui, MpxRect r, int16_t radius) {
  const MpxRect around = {(int16_t)(r.x - ui->rim), even(r.y - ui->rim),
                          (int16_t)(r.w + 2 * ui->rim), even(r.h + 2 * ui->rim)};
  if (ui->glass && ui->status == MPX_OK)
    keep(ui, mpx_draw_shadow_rect(ui->list, around, MPX_FOCUS_GLOW_RGBA8,
                                  (uint16_t)(radius + ui->rim),
                                  MPX_FOCUS_GLOW_RADIUS_PX, 0, 0, ui->layer));
  if (ui->status == MPX_OK)
    keep(ui, mpx_draw_round_rect(ui->list, around, MPX_FOCUS_OUTLINE_RGBA8,
                                 MPX_FOCUS_OUTLINE_RGBA8, 0u,
                                 (uint16_t)(radius + ui->rim), 8u, ui->layer));
}

static MpxRect lifted(const MpxUi *ui, MpxRect r) {
  const int16_t dy = even((int32_t)ui->lift * r.h / r.w + 1);
  return (MpxRect){(int16_t)(r.x - ui->lift), even(r.y - dy),
                   (int16_t)(r.w + 2 * ui->lift), even(r.h + 2 * dy)};
}

/* A category: a picture of what is in it, dark enough for its name to read over
 * any. */
static void tile_category(MpxUi *ui, MpxRect r, const MpxCatalogItem *item,
                          bool focused) {
  const MpxRect ask = {0, 0, r.w, r.h};
  if (focused) {
    r = lifted(ui, r);
    rim(ui, r, ui->radius);
  }
  if (item != NULL && mpx_ui_picture(ui, r, item->thumb, ui->radius, ask))
    mpx_ui_fill(ui, r, mpx_ui_alpha(MPX_COLOR_CANVAS_RGBA8, 0x73u), ui->radius);
  else
    mpx_ui_fill(ui, r, mpx_ui_surface(ui, MPX_COLOR_SURFACE2_RGBA8, 0xFFu),
                ui->radius);
  /* The page may end above its name. */
  const int16_t end = ui->sd ? ui->floor : (int16_t)(ui->hint_y - mpx_ui_px(ui, 6));
  if (item != NULL && r.y + (r.h + mpx_ui_line(ui->font.title)) / 2 <= end)
    mpx_ui_text(ui, (MpxRect){(int16_t)(r.x + 6), r.y, (int16_t)(r.w - 12), r.h},
                item->title, MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.title,
                MPX_ALIGN_CENTER);
}

void mpx_ui_category(MpxUi *ui, MpxRect r, const MpxCatalogItem *item, bool focused,
                     bool whole) {
  const MpxRect ask = {0, 0, r.w, r.h};
  if (focused) {
    r = lifted(ui, r);
    rim(ui, r, ui->radius);
  }
  (void)image(ui, r, item != NULL ? item->thumb : NULL, ui->radius, ask);
  if (item == NULL || !whole)
    return;
  const int16_t pad = ui->sd ? 8 : mpx_ui_px(ui, 20);
  const int16_t w = (int16_t)(r.w - 2 * pad);
  const int16_t h = mpx_ui_paragraph_h(ui, w, item->title, ui->font.body, 2);
  const int16_t low = (int16_t)(r.y + r.h), y = even(low - h - (ui->sd ? 4 : pad * 2 / 3));
  /* Dark enough from its first line down for the name to read over any picture. */
  const int16_t rise = y - r.y < r.h / 2 ? (int16_t)(y - r.y) : even(r.h / 2);
  const MpxColor none = mpx_ui_alpha(MPX_COLOR_CANVAS_RGBA8, 0u),
                 over = mpx_ui_alpha(MPX_COLOR_CANVAS_RGBA8, 0x98u),
                 /* A CRT would show the last line of a light picture by itself. */
                 most = mpx_ui_alpha(MPX_COLOR_CANVAS_RGBA8, ui->sd ? 0xD8u : 0xB0u);
  if (ui->status == MPX_OK)
    keep(ui, mpx_draw_gradient_quad(
                 ui->list, (MpxRect){r.x, even(y - rise), r.w, rise}, none, none, over,
                 over, 0u, MPX_CORNER_ALL, MPX_DRAW_FLAG_NONE, ui->layer));
  if (ui->status == MPX_OK)
    keep(ui, mpx_draw_gradient_quad(ui->list, (MpxRect){r.x, y, r.w, (int16_t)(low - y)},
                                    over, over, most, most,
                                    /* A CRT shows the one line of a round corner. */
                                    (uint16_t)(ui->sd ? 0 : ui->radius),
                                    MPX_CORNER_BL | MPX_CORNER_BR, MPX_DRAW_FLAG_NONE,
                                    ui->layer));
  mpx_ui_paragraph(ui, (MpxRect){(int16_t)(r.x + pad), y, w, h}, item->title,
                   MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.body, 2);
}

/* How far something was watched, along the bottom edge of its picture. */
void mpx_ui_tile_progress(MpxUi *ui, MpxRect r, int16_t radius, uint32_t pct) {
  if (ui->sd)
    radius = 0; /* A round corner is one line high, which flickers on a CRT. */
  const int16_t h = ui->sd ? 4 : mpx_ui_px(ui, 8);
  const uint8_t flags = past_safe(ui, r) ? (uint8_t)MPX_DRAW_FLAG_FULL_BLEED
                                         : (uint8_t)MPX_DRAW_FLAG_NONE;
  const MpxColor track = mpx_ui_alpha(MPX_COLOR_CANVAS_RGBA8, 0xB0u);
  MpxRect bar = {r.x, even(r.y + r.h - h), r.w, h};
  if (ui->status == MPX_OK)
    keep(ui, mpx_draw_gradient_quad(ui->list, bar, track, track, track, track,
                                    (uint16_t)radius,
                                    MPX_CORNER_BL | MPX_CORNER_BR, flags,
                                    ui->layer));
  bar.w = (int16_t)((int32_t)r.w * (int32_t)(pct < 100u ? pct : 100u) / 100);
  if (bar.w < h)
    bar.w = h;
  const MpxColor done = MPX_COLOR_ACCENT_RGBA8;
  if (ui->status == MPX_OK)
    keep(ui, mpx_draw_gradient_quad(
                 ui->list, bar, done, done, done, done, (uint16_t)radius,
                 pct < 100u ? MPX_CORNER_BL : MPX_CORNER_BL | MPX_CORNER_BR, flags,
                 ui->layer));
}

void mpx_ui_tile(MpxUi *ui, MpxRect r, MpxTileShape shape,
                 const MpxCatalogItem *item, bool focused, bool whole) {
  focused = focused && !ui->app->on_song;
  if (shape == MPX_SHAPE_CARD && ui->app->screen == MPX_SCREEN_LIBRARIES) {
    tile_library(ui, r, item, focused);
    return;
  }
  if (shape == MPX_SHAPE_CARD) {
    tile_category(ui, r, item, focused);
    return;
  }
  /* Asked for at one size, so a grid that shrinks its posters shares the
   * pictures of the shelves. SD draws every picture at its own size. */
  const MpxRect ask = mpx_ui_tile_size(ui, shape);
  if (focused)
    r = lifted(ui, r);
  const int16_t radius =
      shape == MPX_SHAPE_AVATAR ? (int16_t)(r.w / 2) : ui->radius;
  if (focused)
    rim(ui, r, radius);
  /* A wide tile shows an episode's own still, and a movie's backdrop. */
  const char *path = item == NULL                ? NULL
                     : shape == MPX_SHAPE_POSTER ? item->poster
                     : shape == MPX_SHAPE_STILL &&
                             item->type != MPX_ITEM_EPISODE &&
                             item->type != MPX_ITEM_ROOM
                         ? item->art
                         : item->thumb;
  const size_t wanted = ui->app->want_count;
  bool drawn;
  if (shape == MPX_SHAPE_AVATAR && r.x + r.w > ui->vp.w) {
    /* Cut by the screen, half a circle stays half a circle. */
    const uint32_t id = art_id(ui, path, ask.w, ask.h, NULL);
    if (ui->status == MPX_OK)
      keep(ui, mpx_draw_circle_overhang(ui->list, r, id,
                                        id != 0u ? MPX_COLOR_TEXT_PRIMARY_RGBA8
                                                 : MPX_COLOR_SURFACE4_RGBA8,
                                        ui->layer));
    drawn = true;
  } else {
    drawn = image(ui, r, path, radius, ask);
  }
  if (focused && ui->app->want_count > wanted) {
    /* Drawn last, on top of its neighbours, but looked at first. */
    MpxArtWant *wants = ui->app->wants;
    const MpxArtWant first = wants[wanted];
    memmove(&wants[1], &wants[0], wanted * sizeof(wants[0]));
    wants[0] = first;
  }
  if (item == NULL)
    return;
  const int16_t mark = (int16_t)(ui->font.body + 2);
  const bool ticked = item->watched && item->progress_pct == 0u;
  /* Without artwork the tile names itself, unless the edge would cut words. */
  if (whole && !drawn && (ui->sd || art_missing(ui, path, ask))) {
    int16_t pad = ui->sd ? 6 : 12;
    if (shape == MPX_SHAPE_AVATAR) {
      mpx_ui_avatar(ui, r, item->title);
    } else {
      int16_t line = mpx_ui_line(ui->font.body);
      /* Under the number an episode row adds. */
      const int16_t y = even(
          r.y + pad +
          (item->type == MPX_ITEM_EPISODE && shape == MPX_SHAPE_STILL ? line + 4
                                                                      : 0));
      const int most = r.h / line > 4 ? 4 : 2, fit = (ui->floor - y) / line;
      if (fit > 0)
        mpx_ui_paragraph(
            ui,
            (MpxRect){(int16_t)(r.x + pad), y,
                      (int16_t)(r.w - 2 * pad - (ticked ? mark : 0)), line},
            item->title, MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.body,
            fit < most ? fit : most);
    }
  }
  const int16_t inset = ui->sd ? 8 : (int16_t)(r.w / 18);
  if (item->progress_pct > 0u)
    mpx_ui_tile_progress(ui, r, radius, item->progress_pct);
  if (ticked && whole) {
    mpx_ui_icon(ui,
                (MpxRect){(int16_t)(r.x + r.w - mark - inset / 2),
                          even(r.y + inset / 2), mark, mark},
                MPX_ICON_CHECK_ON, MPX_COLOR_TEXT_PRIMARY_RGBA8);
  }
}

int16_t mpx_ui_name_drop(const MpxUi *ui, MpxRect size) {
  return even((int32_t)ui->lift * size.h / size.w + ui->rim + 5);
}

const char *mpx_ui_tile_name(const MpxUi *ui, MpxTileShape shape,
                             const MpxCatalogItem *item) {
  /* Episodes in a poster row are found by their show, and so are seasons anywhere
   * but on its page. */
  const bool own = item->type == MPX_ITEM_SHOW ||
                   (item->type == MPX_ITEM_SEASON &&
                    ui->app->screen == MPX_SCREEN_DETAIL);
  return shape == MPX_SHAPE_POSTER && item->show_title[0] != '\0' && !own
             ? item->show_title
             : item->title;
}

void mpx_ui_caption(MpxUi *ui, MpxRect at, MpxTileShape shape,
                    const MpxCatalogItem *item, bool focused,
                    MpxTextAlign align) {
  const int16_t line = mpx_ui_line(ui->font.caption);
  if (at.y + line > ui->floor)
    return;
  if (item == NULL) {
    const int16_t note = mpx_ui_line(ui->font.note);
    const bool two = (ui->glass || shape == MPX_SHAPE_AVATAR) &&
                     even(at.y + line) + note <= ui->floor;
    for (int i = 0; i < (two ? 2 : 1); ++i) {
      const int16_t w = (int16_t)(at.w * (i == 0 ? 7 : 4) / 8);
      mpx_ui_bone(ui, (MpxRect){(int16_t)(at.x + (align == MPX_ALIGN_CENTER
                                                      ? (at.w - w) / 2
                                                      : 0)),
                                even(at.y + i * line), w, i == 0 ? line : note});
    }
    return;
  }
  const char *name = mpx_ui_tile_name(ui, shape, item);
  int32_t over, under;
  mpx_font_outgrows(name, strlen(name), ui->font.caption, ui->sd, line, &over,
                    &under);
  /* Two dark lines on a CRT between the focus outline and a capital's accents. */
  if (ui->sd && over > 2)
    at.y = (int16_t)(at.y + 2);
  at.h = line;
  mpx_ui_text(ui, at, name,
              focused || !ui->sd ? MPX_COLOR_TEXT_PRIMARY_RGBA8
                      : MPX_COLOR_TEXT_SECONDARY_RGBA8,
              ui->font.caption, align);
  at.y = even(at.y + line);
  at.h = mpx_ui_line(ui->font.note);
  /* SD and 720p have room for the name only, except under a person. */
  if ((ui->glass || shape == MPX_SHAPE_AVATAR) && at.y + at.h <= ui->floor)
    mpx_ui_text(ui, at, item->subtitle, MPX_COLOR_TEXT_SECONDARY_RGBA8,
                ui->font.note, align);
}

/* The dark corner that a tile's number or kind is on. */
static MpxRect badge(MpxUi *ui, MpxRect r, int16_t w, int16_t h) {
  const int16_t inset = ui->sd ? 6 : 12;
  const MpxRect at = {(int16_t)(r.x + inset), even(r.y + inset), w, h};
  mpx_ui_fill(ui, at, mpx_ui_surface(ui, MPX_COLOR_CANVAS_RGBA8, 0xD0u),
              (int16_t)(h / 4));
  return at;
}

void mpx_ui_kind_badge(MpxUi *ui, MpxRect r, const MpxCatalogItem *item) {
  const char *icon = item->type == MPX_ITEM_PHOTO_ALBUM ? MPX_ICON_GRID
                     : item->type == MPX_ITEM_MOVIE     ? MPX_ICON_PLAY
                                                        : NULL;
  if (icon == NULL)
    return;
  const int16_t h = even(ui->font.body + (ui->sd ? 8 : 14));
  mpx_ui_icon(ui, badge(ui, r, h, h), icon, MPX_COLOR_TEXT_PRIMARY_RGBA8);
}

/* "E4" in the corner, for rows whose names are in the title block, and "S1" on
 * SD, which has no line for a season's name. */
static void number_badge(MpxUi *ui, MpxRect r, char kind, uint32_t number) {
  char text[12];
  snprintf(text, sizeof(text), "%c%u", kind, (unsigned)number);
  const int16_t h = even(ui->font.caption + (ui->sd ? 6 : 10));
  const int16_t w =
      (int16_t)(mpx_ui_width(ui, text, ui->font.caption) + h * 2 / 3);
  mpx_ui_text(ui, badge(ui, r, w, h), text, MPX_COLOR_TEXT_PRIMARY_RGBA8,
              ui->font.caption, MPX_ALIGN_CENTER);
}

/* Photos in a row are smaller than those of a grid, which fills the page. */
static MpxRect shelf_tile(const MpxUi *ui, MpxTileShape shape) {
  if (shape != MPX_SHAPE_PHOTO)
    return mpx_ui_tile_size(ui, shape);
  const int16_t w = (int16_t)(ui->list->layout.poster_w * 3 / 2);
  return (MpxRect){0, 0, w,
                   even(w * (int32_t)MPX_TILE_PHOTO_ASPECT_H /
                        (int32_t)MPX_TILE_PHOTO_ASPECT_W)};
}

void mpx_ui_shelf(MpxUi *ui, MpxList *list, const MpxCatalogItem *items,
                  int16_t x, int16_t w, int16_t y, bool focused) {
  const MpxApp *app = ui->app;
  MpxRect size = shelf_tile(ui, list->shape);
  const int32_t step = size.w + ui->gap;
  if (ui->sd && size.w + ui->lift + ui->rim > w) {
    /* Beside the keys of search there is less room than one episode takes. */
    const int16_t wide = even(w - ui->lift - ui->rim);
    size.h = even(size.h * wide / size.w);
    size.w = wide;
  }
  const int16_t head = mpx_ui_line(ui->font.title);
  /* Its lower letters stay clear of the light around a lifted tile. */
  const int16_t head_y = ui->sd ? y : (int16_t)(y - mpx_ui_px(ui, 4));
  if (!ui->unnamed && list->heading[0] == '\0' && list->load != MPX_LOAD_READY)
    mpx_ui_bone(ui, (MpxRect){x, head_y, (int16_t)(size.w * 2 / 3), head});
  else if (!ui->unnamed)
    mpx_ui_text(ui, (MpxRect){x, head_y, w, head}, list->heading,
                MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.title, MPX_ALIGN_LEFT);
  const int16_t top = even(y + (ui->tile_y - ui->shelf_y));
  int32_t scroll = list->scroll_to;
  uint64_t age = app->now_ms - list->scroll_ms;
  if (ui->glass && age < MPX_MOTION_LIFT_MS)
    scroll = mpx_lerp_i32_q16(
        list->scroll_from, list->scroll_to,
        mpx_ease_out_cubic_q16((mpx_q16_t)(age * MPX_Q16_ONE / MPX_MOTION_LIFT_MS)));
  /* The lift may pass the column's left edge, never the rail. */
  const int16_t reach = (int16_t)(ui->lift + ui->rim + (ui->glass ? 12 : 0));
  const int16_t clip_top = even(top - reach - 4);
  const int16_t edge = ui->sd ? (int16_t)(x + w) : ui->vp.w;
  /* A lifted poster may come as near to the hints as its light needs. */
  const int16_t end = ui->sd ? ui->floor : even(ui->hint_y - mpx_ui_px(ui, 6));
  MpxRect clip = {(int16_t)(x - reach), clip_top, (int16_t)(edge - x + reach),
                  (int16_t)(end - clip_top)};
  if (ui->status == MPX_OK)
    keep(ui, mpx_draw_clip_push_bleed(ui->list, clip, ui->layer));
  /* Until the first page says how many there are, show a full row of shapes. */
  const uint32_t total = list->load == MPX_LOAD_READY
                             ? list->total
                             : (uint32_t)((edge - x + step - 1) / step);
  /* The focused tile goes last, over its neighbours. */
  for (int pass = 0; pass < 2; ++pass) {
    for (uint32_t i = (uint32_t)(scroll / step); i < total; ++i) {
      int32_t at = x + (int32_t)i * step - scroll;
      if (at >= edge)
        break;
      bool here = focused && i == list->focus;
      if (at + size.w <= clip.x || here != (pass == 1))
        continue;
      /* SD ends where every television shows it, and half a circle there would
       * come out as a narrow card, so an arrow says that there are more. */
      if (ui->sd && list->shape == MPX_SHAPE_AVATAR && at + size.w > x + w) {
        const int16_t left = (int16_t)(x + w - at);
        if (pass == 0 && left >= ui->font.body)
          mpx_ui_icon(ui, (MpxRect){(int16_t)at, top, left, size.h},
                      MPX_ICON_RIGHT, MPX_COLOR_TEXT_SECONDARY_RGBA8);
        break;
      }
      MpxRect r = {(int16_t)at, top, size.w, size.h};
      bool whole = at >= x - 1 && at + size.w <= x + w;
      const MpxCatalogItem *item = mpx_list_at(list, items, i);
      mpx_ui_tile(ui, r, list->shape, item, here, whole);
      mpx_ui_touch(ui, (MpxTouchTarget){.rect = r,
                                        .kind = MPX_TOUCH_TILE,
                                        .press = MPX_BTN_ACCEPT,
                                        .row = ui->row,
                                        .col = -1,
                                        .index = i,
                                        .list = list});
      if (whole && !list->numbered && !ui->uncaptioned &&
          list->shape != MPX_SHAPE_CARD) {
        const bool person = list->shape == MPX_SHAPE_AVATAR;
        /* A name may use most of the gap beside a circle. */
        const int16_t spread = person ? (int16_t)(ui->gap / 2 - 3) : 0;
        mpx_ui_caption(ui,
                       (MpxRect){(int16_t)(r.x - spread),
                                 (int16_t)(top + size.h + mpx_ui_name_drop(ui, size)),
                                 (int16_t)(r.w + 2 * spread), 0},
                       list->shape, item, here,
                       person ? MPX_ALIGN_CENTER : MPX_ALIGN_LEFT);
      }
      if (list->shape == MPX_SHAPE_PHOTO && item != NULL && whole)
        mpx_ui_kind_badge(ui, r, item);
      if (ui->sd && list->numbered && item != NULL && item->episode > 0u && whole)
        number_badge(ui, r, 'E', item->episode);
      if (ui->sd && item != NULL && item->type == MPX_ITEM_SEASON &&
          item->season > 0u && whole)
        number_badge(ui, r, 'S', item->season);
    }
  }
  if (ui->status == MPX_OK)
    keep(ui, mpx_draw_clip_pop(ui->list, ui->layer));
}

int16_t mpx_ui_slide(const MpxUi *ui) {
  const MpxApp *app = ui->app;
  const uint64_t age = app->now_ms - app->shelf_ms;
  if (!ui->glass || app->shelf_way == 0 || age >= MPX_MOTION_LIFT_MS)
    return 0;
  return (int16_t)mpx_lerp_i32_q16(
      app->shelf_way * mpx_ui_px(ui, 96), 0,
      mpx_ease_out_cubic_q16((mpx_q16_t)(age * MPX_Q16_ONE / MPX_MOTION_LIFT_MS)));
}

bool mpx_ui_shelves(MpxUi *ui, MpxShelf *here, MpxShelf *next, bool focused) {
  const MpxRect size = shelf_tile(ui, here->list.shape);
  /* The title block names the focused title, so only people, seasons and albums
   * have names of their own. SD says every name while there is a line for it. */
  const MpxCatalogItem *first = mpx_list_at(&here->list, here->items, 0u);
  const bool named = here->list.shape == MPX_SHAPE_AVATAR ||
                     here->list.shape == MPX_SHAPE_ALBUM ||
                     here->list.assume == MPX_ITEM_SEASON ||
                     (first != NULL && first->type == MPX_ITEM_SEASON);
  int16_t y = (int16_t)(ui->tile_y + size.h + ui->gap);
  if (named)
    y = (int16_t)(y + mpx_ui_name_drop(ui, size) + mpx_ui_line(ui->font.caption) +
                  mpx_ui_line(ui->font.note));
  y = even(y);
  const int16_t tiles = (int16_t)(y + ui->tile_y - ui->shelf_y);
  /* The next shelf goes on under the hints on other televisions. Here it melts
   * before them. */
  const int16_t floor = ui->floor, end = even(ui->hint_y - mpx_ui_px(ui, 6));
  const bool peeks =
      !ui->sd && next != NULL && y + mpx_ui_line(ui->font.title) <= end;
  const bool shows = peeks && tiles + mpx_ui_px(ui, 40) <= end;
  const int16_t from = mpx_ui_slide(ui);
  const int16_t row = ui->row;
  ui->uncaptioned = !ui->sd && !named;
  mpx_ui_shelf(ui, &here->list, here->items, ui->x, ui->w,
               (int16_t)(ui->shelf_y + from), focused);
  ui->uncaptioned = true;
  if (shows) {
    ui->floor = end;
    ui->row = row < 0 ? row : (int16_t)(row + 1);
    mpx_ui_shelf(ui, &next->list, next->items, ui->x, ui->w,
                 (int16_t)(y + from), false);
    /* The cut melts instead of ending in a hard line. */
    const int16_t melt = mpx_ui_px(ui, 48);
    mpx_ui_shade(ui, (MpxRect){0, (int16_t)(end - melt), ui->vp.w, melt}, 0u, 0u,
                 255u, 255u);
    ui->floor = floor;
  } else if (peeks) {
    const int16_t head = mpx_ui_line(ui->font.title);
    if (next->list.heading[0] == '\0')
      mpx_ui_bone(ui, (MpxRect){ui->x, (int16_t)(y + from), (int16_t)(size.w * 2 / 3),
                                head});
    mpx_ui_text(ui, (MpxRect){ui->x, (int16_t)(y + from), ui->w, head},
                next->list.heading, MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.title,
                MPX_ALIGN_LEFT);
  }
  ui->uncaptioned = false;
  ui->row = row;
  return peeks;
}

void mpx_ui_empty(MpxUi *ui, const char *title, const char *text) {
  const int16_t y = even(ui->vp.h * 2 / 5);
  mpx_ui_text(ui, (MpxRect){ui->x, y, ui->w, mpx_ui_line(ui->font.title)},
              title, MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.title,
              MPX_ALIGN_CENTER);
  mpx_ui_centered(ui,
                  (MpxRect){ui->x, even(y + mpx_ui_line(ui->font.title) + 4),
                            ui->w, 0},
                  text, MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.body, 3);
}

/* Takes the hint line's place, over a fade that hides what it covers. */
void mpx_ui_message(MpxUi *ui) {
  const MpxApp *app = ui->app;
  if (app->message[0] == '\0' || app->now_ms >= app->message_ms)
    return;
  if (mpx_panel_top(app) == MPX_PANEL_PROFILE_PIN)
    return; /* Beside the digits. */
  if (app->panel_depth == 0u && mpx_app_gone(app))
    return; /* The page itself says it. */
  /* An open panel covers the page, so the message is at its foot. */
  const bool panel = app->panel_depth > 0u;
  const int16_t pad = ui->sd ? 14 : mpx_ui_px(ui, 56);
  const int16_t end = (int16_t)(ui->safe.x + ui->safe.w);
  const int16_t x =
      panel ? (int16_t)((ui->sd ? end : ui->vp.w) - ui->panel_w + pad) : ui->x;
  const int16_t w = panel ? (int16_t)(end - x) : ui->w;
  const int most = panel ? 7 : 3;
  const int16_t h = mpx_ui_paragraph_h(ui, w, app->message, ui->font.body, most);
  const int16_t y = even(ui->safe.y + ui->safe.h - h);
  if (panel) {
    const int16_t top = even(y - pad);
    const MpxColor face = mpx_ui_surface(ui, MPX_COLOR_SURFACE2_RGBA8, 0xFFu);
    /* To the edges of the screen, as the panel. */
    mpx_ui_fade(ui,
                (MpxRect){(int16_t)(x - pad), top, (int16_t)(ui->vp.w - x + pad),
                          (int16_t)(ui->vp.h - top)},
                face, face, face, face);
    mpx_ui_paragraph(ui, (MpxRect){x, y, w, h}, app->message,
                     MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.body, most);
    return;
  }
  const int16_t rise = even(ui->vp.h / 12);
  mpx_ui_shade(ui, (MpxRect){0, even(y - rise), ui->vp.w, rise}, 0u, 0u, 255u,
               255u);
  mpx_ui_shade(ui, (MpxRect){0, y, ui->vp.w, (int16_t)(ui->vp.h - y)}, 255u, 255u,
               255u, 255u);
  mpx_ui_paragraph(ui, (MpxRect){x, y, w, h}, app->message,
                   MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.body, most);
}

/* The capital of a Greek, Cyrillic or Armenian letter, or the letter itself. */
uint32_t mpx_ui_capital(uint32_t cp) {
  if ((cp >= 0x3B1u && cp <= 0x3C9u && cp != 0x3C2u) ||
      (cp >= 0x430u && cp <= 0x44Fu) || (cp >= 'a' && cp <= 'z'))
    return cp - 0x20u;
  if (cp >= 0x450u && cp <= 0x45Fu)
    return cp - 0x50u;
  return cp >= 0x561u && cp <= 0x586u ? cp - 0x30u : cp;
}

/* The first letter of a name, without its accent. Empty when there is none. */
static void initial_of(const char *name, char out[8]) {
  uint32_t spelled[MPX_FONT_SPELLING_MAX];
  out[0] = '\0';
  if (name == NULL || name[0] == '\0')
    return;
  const char *p = name;
  if (mpx_font_spell(mpx_cjk_next(&p, name + strlen(name)), spelled) == 0u)
    return;
  const uint32_t c = mpx_ui_capital(spelled[0]);
  /* Letters and digits, not marks or the box. */
  if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
        (c >= 0xC0u && (c < 0x2000u || mpx_cjk_wide(c)))))
    return;
  if (c < 0x80u) {
    out[0] = (char)c;
    out[1] = '\0';
    return;
  }
  size_t n = 0u;
  if (c < 0x800u) {
    out[n++] = (char)(0xC0u | c >> 6);
  } else {
    out[n++] = (char)(0xE0u | c >> 12);
    out[n++] = (char)(0x80u | (c >> 6 & 0x3Fu));
  }
  out[n++] = (char)(0x80u | (c & 0x3Fu));
  out[n] = '\0';
}

void mpx_ui_avatar(MpxUi *ui, MpxRect r, const char *name) {
  const bool large = r.h > 2 * ui->font.title;
  mpx_ui_fill(ui, r, large ? MPX_COLOR_SURFACE3_RGBA8 : MPX_COLOR_SURFACE4_RGBA8,
              (int16_t)(r.w / 2));
  char first[8], last[8] = "", both[16];
  initial_of(name, first);
  const char *word = name != NULL ? strrchr(name, ' ') : NULL;
  if (large && word != NULL)
    initial_of(word + 1, last);
  snprintf(both, sizeof(both), "%s%s", first, last);
  if (first[0] == '\0')
    mpx_ui_icon(ui, r, MPX_ICON_PERSON, MPX_COLOR_TEXT_PRIMARY_RGBA8);
  else
    mpx_ui_text(ui, r, both, MPX_COLOR_TEXT_PRIMARY_RGBA8,
                !large   ? ui->font.body
                : ui->sd ? ui->font.display
                         : ui->font.title,
                MPX_ALIGN_CENTER);
}

/* ---- Button hints -------------------------------------------------------- */

typedef enum PadShape { PAD_ROUND, PAD_WIDE, PAD_TALL } PadShape;
typedef struct PadButton {
  const char *mark;
  PadShape shape;
} PadButton;

/* Confirm, back, menu, play and shoulders, as each controller prints them and
 * as each HAL maps them to MPX_BTN_*. */
static const PadButton pads[][5] = {
    [MPX_PAD_XBOX] = {{"A", PAD_ROUND}, {"B", PAD_ROUND}, {"Menu", PAD_WIDE},
                      {"X", PAD_ROUND}, {"LB / RB", PAD_WIDE}},
    [MPX_PAD_PLAYSTATION] = {{MPX_ICON_CROSS, PAD_ROUND},
                             {MPX_ICON_CIRCLE, PAD_ROUND},
                             {"Options", PAD_WIDE},
                             {MPX_ICON_SQUARE, PAD_ROUND},
                             {"L1 / R1", PAD_WIDE}},
    [MPX_PAD_PLAYSTATION_START] = {{MPX_ICON_CROSS, PAD_ROUND},
                                   {MPX_ICON_CIRCLE, PAD_ROUND},
                                   {"START", PAD_WIDE},
                                   {MPX_ICON_SQUARE, PAD_ROUND},
                                   {"L1 / R1", PAD_WIDE}},
    [MPX_PAD_SWITCH] = {{"A", PAD_ROUND}, {"B", PAD_ROUND}, {"+", PAD_ROUND},
                        {"X", PAD_ROUND}, {"L / R", PAD_WIDE}},
    /* The GameCube's Y and X are long keys around a big round A. */
    [MPX_PAD_GAMECUBE] = {{"A", PAD_ROUND}, {"B", PAD_ROUND}, {"Y", PAD_WIDE},
                          {"START", PAD_WIDE}, {"L / R", PAD_WIDE}},
    /* The Remote has no button to spare for play: A does it in the player. */
    [MPX_PAD_WII] = {{"A", PAD_ROUND}, {"B", PAD_TALL}, {"HOME", PAD_WIDE},
                     {NULL, PAD_ROUND}, {"- / +", PAD_WIDE}},
    [MPX_PAD_WII_SIDEWAYS] = {{"2", PAD_ROUND}, {"1", PAD_ROUND},
                              {"HOME", PAD_WIDE}, {NULL, PAD_ROUND},
                              {"- / +", PAD_WIDE}},
    [MPX_PAD_WII_CLASSIC] = {{"a", PAD_ROUND}, {"b", PAD_ROUND},
                             {"HOME", PAD_WIDE}, {"+", PAD_ROUND},
                             {"L / R", PAD_WIDE}},
    [MPX_PAD_DREAMCAST] = {{"A", PAD_ROUND}, {"B", PAD_ROUND},
                           {"Y", PAD_ROUND}, {"START", PAD_WIDE},
                           {"L / R", PAD_WIDE}},
    /* Triggers where later pads have bumpers, and no Menu button. */
    [MPX_PAD_XBOX_ORIGINAL] = {{"A", PAD_ROUND}, {"B", PAD_ROUND},
                               {"Y", PAD_ROUND}, {"X", PAD_ROUND},
                               {"L / R", PAD_WIDE}},
    [MPX_PAD_XBOX_360] = {{"A", PAD_ROUND}, {"B", PAD_ROUND},
                          {"Y", PAD_ROUND}, {"X", PAD_ROUND},
                          {"LB / RB", PAD_WIDE}},
};

/* The hints are small to read and too small to hit, so what is around them
 * counts too. */
static void touch_hint(MpxUi *ui, int16_t x, int16_t w, uint32_t press) {
  const int16_t air = (int16_t)(ui->hint_h * 2 / 5);
  mpx_ui_touch(ui, (MpxTouchTarget){
                       .rect = {(int16_t)(x - air), (int16_t)(ui->hint_y - air),
                                (int16_t)(w + 2 * air),
                                (int16_t)(ui->vp.h - ui->hint_y + air)},
                       .press = press,
                       .row = -1,
                       .col = -1});
}

static int16_t mark_width(MpxUi *ui, PadButton b) {
  const int16_t h = ui->hint_h;
  if (b.shape != PAD_WIDE)
    return b.shape == PAD_ROUND ? h : (int16_t)(h * 3 / 4);
  return (int16_t)(mpx_ui_width(ui, b.mark, ui->font.caption) + h * 2 / 3);
}

bool mpx_ui_hints_fit(MpxUi *ui, const MpxHint *hints, size_t count) {
  int32_t x = ui->x, end = x;
  for (size_t i = 0u; i < count; ++i) {
    const PadButton b = pads[ui->app->pad][hints[i].button];
    if (b.mark == NULL)
      continue;
    end = x + mark_width(ui, b) + ui->hint_h / 3 +
          mpx_ui_width(ui, hints[i].label, ui->font.caption);
    x = end + ui->hint_h * 4 / 5;
  }
  return end <= ui->safe.x + ui->safe.w;
}

void mpx_ui_hints(MpxUi *ui, const MpxHint *hints, size_t count) {
  static const uint32_t presses[] = {MPX_BTN_ACCEPT, MPX_BTN_BACK, MPX_BTN_MENU,
                                     MPX_BTN_PLAY_PAUSE, MPX_BTN_R1};
  const MpxApp *app = ui->app;
  const int16_t h = ui->hint_h;
  int16_t x = ui->x;
  ui->hint_end = x;
  for (size_t i = 0u; i < count; ++i) {
    const PadButton b = pads[ui->app->pad][hints[i].button];
    if (b.mark == NULL)
      continue;
    /* That button belongs to the music while there is some. */
    const char *label = hints[i].button != MPX_HINT_PLAY || !mpx_music_has_button(app)
                            ? hints[i].label
                        : app->player_paused ? "Play Music"
                                             : "Pause Music";
    const int16_t text = mpx_ui_width(ui, label, ui->font.caption);
    const int16_t mark = mark_width(ui, b);
    if (x + mark + h / 3 + text > ui->safe.x + ui->safe.w)
      return;
    /* SD leaves two lines between the symbol and an outline above it. */
    const int16_t air = ui->sd ? 2 : 0;
    MpxRect r = {x, ui->hint_y, mark, h};
    touch_hint(ui, x, (int16_t)(mark + h / 3 + text), presses[hints[i].button]);
    mpx_ui_fill(ui, (MpxRect){x, (int16_t)(r.y + air), mark, (int16_t)(h - air)},
                MPX_COLOR_SURFACE4_RGBA8,
                (int16_t)(b.shape == PAD_TALL ? h / 4 : h / 2));
    /* Only some sizes carry the symbols. */
    icon_at(ui, r, b.mark, MPX_COLOR_TEXT_PRIMARY_RGBA8,
            ui->glass && (uint8_t)b.mark[0] == 0xEEu
                ? (uint8_t)MPX_TIER2_FONT_PX_OVERLINE
                : ui->font.caption);
    x = (int16_t)(x + mark + h / 3);
    mpx_ui_text(ui, (MpxRect){x, ui->hint_y, text, h}, label,
                MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.caption,
                MPX_ALIGN_LEFT);
    ui->hint_end = x = (int16_t)(x + text + h * 4 / 5);
  }
}

void mpx_ui_hints_beside(MpxUi *ui, const char *name, const MpxHint *hints,
                         size_t count) {
  const int16_t all = ui->safe.w, most = (int16_t)(ui->w * 2 / 5);
  int16_t w = mpx_ui_width(ui, name, ui->font.caption);
  w = w > most ? most : w;
  if (!mpx_music_barred(ui->app)) /* Else what plays is there. */
    ui->safe.w = (int16_t)(all - w - ui->hint_h / 2);
  mpx_ui_hints(ui, hints, count);
  if (ui->safe.w < all)
    mpx_ui_text(ui, (MpxRect){(int16_t)(ui->safe.x + all - w), ui->hint_y, w, ui->hint_h},
                name, MPX_COLOR_TEXT_PRIMARY_RGBA8, ui->font.caption, MPX_ALIGN_RIGHT);
  ui->safe.w = all;
}

void mpx_ui_below(MpxUi *ui, const char *heading) {
  if (mpx_music_barred(ui->app))
    return; /* What plays is there. */
  const int16_t right = (int16_t)(ui->safe.x + ui->safe.w);
  const int16_t mark = ui->font.body, gap = (int16_t)(ui->hint_h / 3);
  const int16_t room = (int16_t)(right - ui->hint_end - mark - gap);
  int16_t w = mpx_ui_width(ui, heading, ui->font.caption);
  if (room < 4 * mark)
    return;
  w = w > room ? room : w;
  touch_hint(ui, (int16_t)(right - mark - gap - w), (int16_t)(w + gap + mark),
             MPX_BTN_DOWN);
  mpx_ui_text(ui, (MpxRect){(int16_t)(right - mark - gap - w), ui->hint_y, w,
                            ui->hint_h},
              heading, MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.caption,
              MPX_ALIGN_RIGHT);
  mpx_ui_icon(ui, (MpxRect){(int16_t)(right - mark), ui->hint_y, mark,
                            ui->hint_h},
              MPX_ICON_DOWN, MPX_COLOR_TEXT_SECONDARY_RGBA8);
}
