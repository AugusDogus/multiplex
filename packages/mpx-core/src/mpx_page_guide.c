#include "mpx_ui.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Live TV opens on the guide: channels down the side, half-hour columns, a
 * line at the current time. Choosing a program that is on tunes it. */

enum { SLOT_S = MPX_EPG_SLOT_MINUTES * 60 };

/* Half hours on screen. */
static uint32_t slots_shown(MpxTier tier) { return tier == MPX_TIER_4 ? 3u : 4u; }

const MpxGuideRow *mpx_guide_row(const MpxApp *app, uint16_t channel) {
  const MpxGuideRow *row = &app->guide.rows[channel % MPX_APP_GUIDE_ROWS];
  /* Loaded past the edge, so stepping half an hour needs nothing new. */
  const uint32_t end =
      app->guide.window_s + slots_shown(app->tier) * SLOT_S;
  return row->channel == channel + 1u &&
                 row->window_s <= app->guide.window_s &&
                 end <= row->window_s + MPX_APP_GUIDE_SPAN_S
             ? row
             : NULL;
}

static const MpxProgram *program_at(const MpxGuideRow *row, uint32_t at_s) {
  if (row == NULL)
    return NULL;
  for (uint8_t i = 0u; i < row->count; ++i)
    if (row->programs[i].begins_s <= at_s && at_s < row->programs[i].ends_s)
      return &row->programs[i];
  return NULL;
}

const MpxProgram *mpx_guide_on_air(const MpxApp *app) {
  if (app->live_channel == 0u)
    return NULL;
  /* What was read for the guide still holds when its window has moved on. */
  const MpxGuideRow *row =
      &app->guide.rows[(app->live_channel - 1u) % MPX_APP_GUIDE_ROWS];
  return row->channel == app->live_channel
             ? program_at(row, mpx_app_unix_s(app) -
                                   (uint32_t)(mpx_app_live_lag_ms(app) / 1000u))
             : NULL;
}

/* One cell of a channel: a program, or a time without any. */
typedef struct Slot {
  const MpxProgram *program;
  uint32_t from_s, to_s;
} Slot;

/* A program goes on through the minutes that no cell would fit in. */
static Slot slot_at(const MpxGuideRow *row, uint32_t at_s) {
  enum { SHORT_S = 5 * 60 };
  Slot slot = {.to_s = UINT32_MAX};
  const MpxProgram *before = NULL;
  for (uint8_t i = 0u; row != NULL && i < row->count; ++i) {
    const MpxProgram *p = &row->programs[i];
    if (p->begins_s > at_s) {
      if (p->begins_s < slot.to_s)
        slot.to_s = p->begins_s;
    } else if (p->ends_s > slot.from_s) {
      before = p;
      slot.from_s = p->ends_s;
    }
  }
  if (before != NULL && slot.from_s > at_s)
    slot = (Slot){before, before->begins_s,
                  slot.to_s > before->ends_s && slot.to_s - before->ends_s < SHORT_S
                      ? slot.to_s
                      : before->ends_s};
  else if (before != NULL && slot.to_s - slot.from_s < SHORT_S)
    slot = (Slot){before, before->begins_s, slot.to_s};
  return slot;
}

static Slot focused_slot(const MpxApp *app) {
  return slot_at(mpx_guide_row(app, app->guide.focus), app->guide.cursor_s);
}

const MpxProgram *mpx_guide_focused(const MpxApp *app) {
  return focused_slot(app).program;
}

static void keep_cursor(MpxApp *app) {
  MpxGuide *guide = &app->guide;
  const uint32_t now = mpx_app_unix_s(app);
  if (guide->window_s == 0u && now > 0u)
    guide->window_s = now - now % SLOT_S;
  if (guide->cursor_s < now)
    guide->cursor_s = now;
  /* Follow the cursor by whole half hours. */
  const uint32_t width = slots_shown(app->tier) * SLOT_S;
  while (guide->cursor_s >= guide->window_s + width)
    guide->window_s += SLOT_S;
  while (guide->window_s > guide->cursor_s)
    guide->window_s -= SLOT_S;
}

void mpx_page_guide_tick(MpxApp *app, uint32_t pressed) {
  MpxGuide *guide = &app->guide;
  const uint32_t now = mpx_app_unix_s(app);
  keep_cursor(app);
  const Slot slot = focused_slot(app);
  const MpxProgram *program = slot.program;
  if ((pressed & MPX_BTN_BACK) != 0u) {
    if (mpx_nav_back(app))
      return;
    if (guide->focus > 0u || guide->window_s + SLOT_S <= now) {
      guide->focus = 0u;
      guide->cursor_s = now;
      guide->window_s = now - now % SLOT_S;
    } else {
      mpx_nav_open_menu(app);
    }
  } else if ((pressed & MPX_BTN_UP) != 0u) {
    if (guide->focus > 0u)
      --guide->focus;
  } else if ((pressed & MPX_BTN_DOWN) != 0u) {
    if (guide->focus + 1u < guide->channel_count)
      ++guide->focus;
  } else if ((pressed & (MPX_BTN_L1 | MPX_BTN_R1)) != 0u) {
    /* A page of channels at a time. */
    enum { PAGE = 5 };
    int to = (int)guide->focus + ((pressed & MPX_BTN_L1) != 0u ? -PAGE : PAGE);
    int last = (int)guide->channel_count - 1;
    guide->focus = (uint16_t)(to < 0 ? 0 : to > last ? (last < 0 ? 0 : last) : to);
  } else if ((pressed & MPX_BTN_LEFT) != 0u) {
    /* Through a long time without programs by what is on screen. */
    const uint32_t from = program != NULL || slot.from_s > guide->window_s
                              ? slot.from_s
                              : guide->window_s;
    if (from <= now || guide->cursor_s <= now) {
      mpx_nav_open_menu(app);
      return;
    }
    guide->cursor_s = from - 1u > now ? from - 1u : now;
    if (guide->window_s > guide->cursor_s)
      guide->window_s = guide->cursor_s - guide->cursor_s % SLOT_S;
  } else if ((pressed & MPX_BTN_RIGHT) != 0u) {
    enum { AHEAD_S = 12 * 3600 };
    const uint32_t end = guide->window_s + slots_shown(app->tier) * SLOT_S;
    const uint32_t next =
        program != NULL || slot.to_s < end ? slot.to_s : end;
    if (next < now + AHEAD_S)
      guide->cursor_s = next;
  } else if ((pressed & (MPX_BTN_ACCEPT | MPX_BTN_PLAY_PAUSE)) != 0u) {
    if (guide->channel_count == 0u)
      return;
    if (program != NULL && program->begins_s > now) {
      char when[24], text[144];
      (void)mpx_format_time(program->begins_s, app->utc_offset_min, when,
                            sizeof(when));
      snprintf(text, sizeof(text), "%s starts at %s.", program->title, when);
      mpx_app_say(app, text);
      return;
    }
    mpx_nav_request(app, MPX_REQUEST_TUNE);
    app->request.index = guide->focus;
  }
  keep_cursor(app);
}

static int16_t time_x(const MpxGuide *guide, MpxRect area, uint32_t slots,
                      uint32_t at_s) {
  if (at_s <= guide->window_s)
    return area.x;
  uint64_t offset = at_s - guide->window_s;
  uint64_t width = (uint64_t)slots * SLOT_S;
  return offset >= width ? (int16_t)(area.x + area.w)
                         : (int16_t)(area.x + (int64_t)(offset * (uint64_t)area.w /
                                                        width));
}

/* The current time's stretch of one cell. Where a name is in the way, the line
 * stops above it and goes on below. */
static void now_line(MpxUi *ui, MpxRect cell, int16_t x, int16_t gap,
                     MpxRect name) {
  const int16_t w = (int16_t)MPX_EPG_NOW_LINE_WIDTH_PX;
  if (x < cell.x || x + w > cell.x + cell.w)
    return;
  MpxRect line = {x, (int16_t)(cell.y - gap), w, (int16_t)(cell.h + gap)};
  const int16_t air = ui->sd ? 6 : 10;
  if (x + w + air > name.x && x < name.x + name.w + air) {
    line.h = (int16_t)((name.y - line.y) & ~1);
    mpx_ui_fill(ui, line, MPX_COLOR_LIVE_RGBA8, 0);
    line.y = (int16_t)((name.y + name.h + 3) & ~1);
    line.h = (int16_t)(cell.y + cell.h - line.y);
  }
  mpx_ui_fill(ui, line, MPX_COLOR_LIVE_RGBA8, 0);
}

/* A cell's name, and what is under it where there is room for two lines. */
static void cell_text(MpxUi *ui, MpxRect cell, int16_t now_x, int16_t gap,
                      const char *name, const char *note, MpxColor ink,
                      MpxColor soft) {
  const int16_t pad = ui->sd ? 6 : 12;
  const int16_t line = mpx_ui_line(ui->font.body);
  const int16_t under = note != NULL ? mpx_ui_line(ui->font.caption) : 0;
  MpxRect r = {(int16_t)(cell.x + pad),
               (int16_t)((cell.y + (cell.h - line - under) / 2) & ~1),
               (int16_t)(cell.w - 2 * pad), line};
  /* At a cell's start the line pushes them along. */
  const int16_t past =
      (int16_t)(MPX_EPG_NOW_LINE_WIDTH_PX + (ui->sd ? 6 : 10));
  if (now_x >= cell.x && now_x < r.x + past && now_x + past > r.x) {
    r.w = (int16_t)(r.w - (now_x + past - r.x));
    r.x = (int16_t)(now_x + past);
  }
  const bool fits = r.w >= ui->font.body;
  int16_t wide = fits ? mpx_ui_width(ui, name, ui->font.body) : 0;
  const int16_t below =
      fits && note != NULL ? mpx_ui_width(ui, note, ui->font.caption) : 0;
  wide = wide > below ? wide : below;
  /* Letters stand well inside their line, and the line comes up to them. */
  const int16_t slack = (int16_t)(ui->sd ? 1 : (line - ui->font.body) / 2);
  now_line(ui, cell, now_x, gap,
           (MpxRect){r.x, (int16_t)(r.y + slack), wide < r.w ? wide : r.w,
                     (int16_t)(line + under - 2 * slack)});
  if (!fits)
    return;
  mpx_ui_text(ui, r, name, ink, ui->font.body, MPX_ALIGN_LEFT);
  r.y = (int16_t)(r.y + line);
  r.h = under;
  mpx_ui_text(ui, r, note, soft, ui->font.caption, MPX_ALIGN_LEFT);
}

/* The logo when the server has one, then the name and number. */
static void channel_cell(MpxUi *ui, MpxRect r, const MpxChannel *channel) {
  /* Station logos come 4:3. SD has no width for one beside the name. */
  const int16_t high = (int16_t)((r.h - 24) & ~1);
  const MpxRect logo = {(int16_t)(r.x + 12), (int16_t)(r.y + 12),
                        (int16_t)(high * 4 / 3), high};
  if (!ui->sd && channel->thumb[0] != '\0') {
    if (!mpx_ui_picture(ui, logo, channel->thumb, (int16_t)(ui->radius / 2),
                        logo))
      mpx_ui_fill(ui, logo, mpx_ui_surface(ui, MPX_COLOR_SURFACE4_RGBA8, 0xD0u),
                  (int16_t)(ui->radius / 2));
    r.w = (int16_t)(r.w - logo.w - 12);
    r.x = (int16_t)(logo.x + logo.w);
  }
  cell_text(ui, r, INT16_MAX, 0, channel->title,
            ui->sd || channel->number[0] == '\0' ? NULL : channel->number,
            MPX_COLOR_TEXT_PRIMARY_RGBA8, MPX_COLOR_TEXT_SECONDARY_RGBA8);
}

void mpx_page_guide_render(MpxUi *ui) {
  static const MpxHint hints[] = {{MPX_HINT_CONFIRM, "Watch"},
                                  {MPX_HINT_BACK, "Back"},
                                  {MPX_HINT_SHOULDERS, "Page"}};
  MpxApp *app = ui->app;
  MpxGuide *guide = &app->guide;
  keep_cursor(app);
  /* The grid: a time header, then channels. */
  const uint32_t slots = slots_shown(app->tier);
  const int16_t head = (int16_t)((ui->font.caption + (ui->sd ? 8 : 16)) & ~1);
  /* Right under the title block, so as many channels show as can. */
  const int16_t top =
      (int16_t)((ui->top + mpx_ui_line(ui->font.display) +
                 (ui->sd ? 2 : 3) * mpx_ui_line(ui->font.body) +
                 (ui->sd ? 12 : mpx_ui_px(ui, 72))) &
                ~1);
  ui->picture_end = top;
  mpx_ui_ambient(ui, true);
  const bool failed = guide->load == MPX_LOAD_FAILED;
  if ((guide->load == MPX_LOAD_READY && guide->channel_count == 0u) || failed) {
    mpx_ui_empty(ui, failed ? "Live TV could not be loaded" : "No channels",
                 failed ? "Your Plex server ran into a problem. Go back and try "
                          "again."
                        : "Set up a tuner in this server's Live TV settings.");
    mpx_ui_rail(ui);
    mpx_ui_hints(ui, hints, 2u);
    return;
  }
  const uint32_t now = mpx_app_unix_s(app);
  const MpxProgram *program = mpx_guide_focused(app);
  const MpxChannel *channel = &guide->channels[guide->focus];
  MpxCatalogItem about = {.type = MPX_ITEM_CHANNEL};
  mpx_copy_text(about.title, sizeof(about.title),
                program != NULL ? program->title : channel->title);
  char from[24], to[24], span[56];
  if (program != NULL) {
    (void)mpx_format_time(program->begins_s, app->utc_offset_min, from,
                          sizeof(from));
    (void)mpx_format_time(program->ends_s, app->utc_offset_min, to, sizeof(to));
    snprintf(span, sizeof(span), "%s to %s", from, to);
    /* The time first: it is what a narrow line must keep. */
    mpx_join_text(about.metadata, sizeof(about.metadata), span);
    mpx_join_text(about.metadata, sizeof(about.metadata), program->episode);
    mpx_copy_text(about.summary, sizeof(about.summary), program->summary);
  }
  const bool ready = guide->load == MPX_LOAD_READY;
  (void)mpx_ui_title_block(ui, ready ? &about : NULL, ui->top, ui->sd ? 1 : 2);

  int16_t row_h = (int16_t)(((int64_t)ui->vp.h * MPX_EPG_ROW_HEIGHT_VH_Q16 /
                             100) >>
                            16);
  const int16_t least = ui->sd ? (int16_t)(ui->font.body + 16)
                               : (int16_t)(2 * ui->font.body + 14);
  row_h = (int16_t)((row_h < least ? least : row_h) & ~1);
  const int16_t gap = ui->sd ? 2 : 4;
  /* SD text is larger for its picture, so names need more of the width. */
  int16_t side = (int16_t)(((int64_t)ui->w * MPX_EPG_CHANNEL_COLUMN_PCT_Q16 /
                            100) >>
                           16);
  if (ui->sd)
    side = (int16_t)(side * 3 / 2);
  const MpxRect area = {(int16_t)(ui->x + side + gap), (int16_t)(top + head),
                        (int16_t)(ui->w - side - gap),
                        (int16_t)(ui->floor - top - head)};
  int16_t rows = (int16_t)(area.h / (row_h + gap));
  if (rows > MPX_APP_GUIDE_SHOWN)
    rows = MPX_APP_GUIDE_SHOWN;
  /* The rows share what is left over, so the grid ends at the hints. */
  if (rows > 0)
    row_h = (int16_t)((area.h / rows - gap) & ~1);
  const int16_t pad = ui->sd ? 6 : 12;
  for (uint32_t s = 0u; s < slots; ++s) {
    char label[24];
    (void)mpx_format_time(guide->window_s + s * SLOT_S, app->utc_offset_min,
                          label, sizeof(label));
    int16_t x = time_x(guide, area, slots, guide->window_s + s * SLOT_S);
    if (guide->window_s == 0u)
      continue;
    const int16_t next = time_x(guide, area, slots,
                                guide->window_s + (s + 1u) * SLOT_S);
    const int16_t wide =
        (int16_t)(next - x - (s + 1u < slots ? gap : 0));
    /* A CRT needs a surface behind the line for the time, or its end flickers. */
    if (ui->sd)
      mpx_ui_fill(ui, (MpxRect){x, top, wide, (int16_t)(head - gap)},
                  MPX_COLOR_SURFACE1_RGBA8, (int16_t)(ui->radius / 2));
    mpx_ui_text(ui,
                  (MpxRect){(int16_t)(x + pad), top, (int16_t)(wide - 2 * pad),
                            (int16_t)(head - gap)},
                  label, MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.caption,
                  MPX_ALIGN_LEFT);
  }
  uint16_t first = guide->focus > 1u ? (uint16_t)(guide->focus - 1u) : 0u;
  if (ready && first + rows > guide->channel_count)
    first = guide->channel_count > rows
                ? (uint16_t)(guide->channel_count - rows)
                : 0u;
  if (ready)
    first = (uint16_t)mpx_pointer_first(app, &app->pointer.guide_first, first,
                                        guide->focus, (size_t)rows,
                                        guide->channel_count);
  const bool tuning = mpx_nav_busy(app, MPX_REQUEST_TUNE);
  const int16_t now_x = now > guide->window_s && guide->window_s != 0u
                            ? time_x(guide, area, slots, now)
                            : INT16_MAX;
  for (int16_t i = 0; i < rows; ++i) {
    const uint16_t index = (uint16_t)(first + i);
    if (ready && index >= guide->channel_count)
      break;
    const int16_t y = (int16_t)(area.y + i * (row_h + gap));
    MpxRect name = {ui->x, y, side, row_h};
    mpx_ui_fill(ui, name, mpx_ui_surface(ui, MPX_COLOR_SURFACE2_RGBA8, 0xD0u),
                (int16_t)(ui->radius / 2));
    if (ready)
      channel_cell(ui, name, &guide->channels[index]);
    /* The name is what is on now. */
    MpxTouchTarget channel_now = {.rect = {ui->x, y, ui->w, row_h},
                                  .kind = MPX_TOUCH_GUIDE,
                                  .press = MPX_BTN_ACCEPT,
                                  .row = -1,
                                  .col = -1,
                                  .index = index,
                                  .time_s = now};
    if (ready)
      mpx_ui_touch(ui, channel_now);
    const MpxGuideRow *row = ready ? mpx_guide_row(app, index) : NULL;
    const bool here = ready && index == guide->focus;
    /* A full row may have more after its last one. */
    const bool listed = row != NULL && row->retry_ms == 0u &&
                        row->count < MPX_APP_GUIDE_PROGRAMS;
    const uint32_t end = guide->window_s + slots * SLOT_S;
    Slot slot;
    for (uint32_t at = guide->window_s; at < end; at = slot.to_s) {
      slot = slot_at(row, at);
      const MpxProgram *shown = slot.program;
      const int16_t x0 = time_x(guide, area, slots, slot.from_s);
      const int16_t x1 = time_x(guide, area, slots, slot.to_s);
      if (x1 - x0 <= gap + 2)
        continue;
      /* Every row ends at the page's own edge. */
      const bool ends = x1 == area.x + area.w;
      const MpxRect cell = {x0, y, (int16_t)(x1 - x0 - (ends ? 0 : gap)), row_h};
      const bool on = here && slot.from_s <= guide->cursor_s &&
                      guide->cursor_s < slot.to_s;
      const bool live = slot.from_s <= now;
      MpxTouchTarget touch = channel_now;
      touch.rect = cell;
      touch.time_s = live ? now : slot.from_s;
      if (ready)
        mpx_ui_touch(ui, touch);
      const MpxColor face = shown == NULL ? MPX_COLOR_SURFACE1_RGBA8
                            : live        ? MPX_COLOR_SURFACE3_RGBA8
                                          : MPX_COLOR_SURFACE2_RGBA8;
      mpx_ui_fill(ui, cell,
                  on ? MPX_COLOR_ACCENT_RGBA8 : mpx_ui_surface(ui, face, 0xD0u),
                  (int16_t)(ui->radius / 2));
      const bool spins = on && tuning;
      MpxRect words = cell;
      if (spins)
        words.w = (int16_t)(words.w - row_h / 2 - pad);
      /* A channel can be watched without listings. */
      static const char none[] = "No listings";
      const char *name = shown != NULL ? shown->title
                         : listed && mpx_ui_width(ui, none, ui->font.body) <=
                                         words.w - 2 * pad
                             ? none
                             : "";
      char note[40];
      if (shown != NULL && live)
        (void)mpx_format_remaining_time(
            (uint64_t)(shown->ends_s > now ? shown->ends_s - now : 0u) * 1000u,
            0u, note, sizeof(note));
      else if (shown != NULL)
        (void)mpx_format_time(shown->begins_s, app->utc_offset_min, note,
                              sizeof(note));
      const MpxColor soft =
          on ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_SECONDARY_RGBA8;
      const MpxColor ink =
          on || shown == NULL ? soft : MPX_COLOR_TEXT_PRIMARY_RGBA8;
      cell_text(ui, words, now_x, gap, name,
                ui->sd || shown == NULL ? NULL : note, ink, soft);
      if (spins)
        mpx_ui_spinner(ui,
                       (MpxRect){(int16_t)(cell.x + cell.w - pad - row_h / 2),
                                 (int16_t)((y + row_h / 4) & ~1),
                                 (int16_t)(row_h / 2), (int16_t)(row_h / 2)},
                       ink);
    }
  }
  mpx_ui_rail(ui);
  mpx_ui_hints(ui, hints, 3u);
}
