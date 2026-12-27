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
             ? program_at(row, mpx_app_unix_s(app))
             : NULL;
}

const MpxProgram *mpx_guide_focused(const MpxApp *app) {
  return program_at(mpx_guide_row(app, app->guide.focus), app->guide.cursor_s);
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
  const MpxProgram *program = mpx_guide_focused(app);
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
    uint32_t from = program != NULL ? program->begins_s : guide->cursor_s;
    if (from <= now || guide->cursor_s <= now) {
      mpx_nav_open_menu(app);
      return;
    }
    guide->cursor_s = from - 1u > now ? from - 1u : now;
    if (guide->window_s > guide->cursor_s)
      guide->window_s = guide->cursor_s - guide->cursor_s % SLOT_S;
  } else if ((pressed & MPX_BTN_RIGHT) != 0u) {
    enum { AHEAD_S = 12 * 3600 };
    uint32_t next = program != NULL ? program->ends_s
                                    : guide->cursor_s - guide->cursor_s % SLOT_S +
                                          SLOT_S;
    if (next < now + AHEAD_S)
      guide->cursor_s = next;
  } else if ((pressed & (MPX_BTN_ACCEPT | MPX_BTN_PLAY_PAUSE)) != 0u) {
    if (guide->channel_count == 0u)
      return;
    if (program != NULL && program->begins_s > now) {
      char when[24], text[96];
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

/* The current time's stretch of one cell, under the cell's own text. */
static void now_line(MpxUi *ui, MpxRect cell, int16_t x, int16_t gap) {
  const int16_t w = (int16_t)MPX_EPG_NOW_LINE_WIDTH_PX;
  if (x >= cell.x && x + w <= cell.x + cell.w)
    mpx_ui_fill(ui,
                (MpxRect){x, (int16_t)(cell.y - gap), w, (int16_t)(cell.h + gap)},
                MPX_COLOR_LIVE_RGBA8, 0);
}

void mpx_page_guide_render(MpxUi *ui) {
  static const MpxHint hints[] = {{MPX_HINT_CONFIRM, "Watch"},
                                  {MPX_HINT_BACK, "Back"},
                                  {MPX_HINT_SHOULDERS, "Page"}};
  MpxApp *app = ui->app;
  MpxGuide *guide = &app->guide;
  keep_cursor(app);
  mpx_ui_ambient(ui, true);
  if ((guide->load == MPX_LOAD_READY && guide->channel_count == 0u) ||
      guide->load == MPX_LOAD_FAILED) {
    mpx_ui_empty(ui, "No channels",
                 "Set up a tuner and guide in this server's Live TV settings.");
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

  /* The grid: a time header, then channels. */
  const uint32_t slots = slots_shown(app->tier);
  const int16_t head = (int16_t)((ui->font.caption + (ui->sd ? 8 : 16)) & ~1);
  const int16_t top = (int16_t)(mpx_ui_px(ui, ui->sd ? 330 : 400) & ~1);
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
                        (int16_t)(ui->hint_y - 6 - top - head)};
  const int16_t rows = (int16_t)(area.h / (row_h + gap));
  for (uint32_t s = 0u; s < slots; ++s) {
    char label[24];
    (void)mpx_format_time(guide->window_s + s * SLOT_S, app->utc_offset_min,
                          label, sizeof(label));
    int16_t x = time_x(guide, area, slots, guide->window_s + s * SLOT_S);
    if (guide->window_s == 0u)
      continue;
    /* A surface of its own, whatever the artwork behind it. */
    const int16_t wide = (int16_t)(area.w / (int16_t)slots - gap);
    mpx_ui_fill(ui, (MpxRect){x, top, wide, (int16_t)(head - gap)},
                MPX_COLOR_SURFACE1_RGBA8, (int16_t)(ui->radius / 2));
    mpx_ui_text(ui,
                  (MpxRect){(int16_t)(x + 6), top, (int16_t)(wide - 8),
                            (int16_t)(head - gap)},
                  label, MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.caption,
                  MPX_ALIGN_LEFT);
  }
  uint16_t first = guide->focus > 1u ? (uint16_t)(guide->focus - 1u) : 0u;
  if (ready && first + rows > guide->channel_count)
    first = guide->channel_count > rows
                ? (uint16_t)(guide->channel_count - rows)
                : 0u;
  const int16_t pad = ui->sd ? 6 : 12;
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
    if (ready) {
      const MpxChannel *c = &guide->channels[index];
      MpxRect text = {(int16_t)(name.x + pad), y, (int16_t)(side - 2 * pad),
                      row_h};
      if (!ui->sd) {
        text.h = (int16_t)(row_h / 2);
        text.y = (int16_t)(y + 4);
        mpx_ui_text(ui,
                    (MpxRect){text.x, (int16_t)(y + row_h / 2), text.w,
                              (int16_t)(row_h / 2 - 4)},
                    c->number, MPX_COLOR_TEXT_SECONDARY_RGBA8, ui->font.caption,
                    MPX_ALIGN_LEFT);
      }
      mpx_ui_text(ui, text, c->title, MPX_COLOR_TEXT_PRIMARY_RGBA8,
                  ui->font.body, MPX_ALIGN_LEFT);
    }
    const MpxGuideRow *row = ready ? mpx_guide_row(app, index) : NULL;
    const bool here = ready && index == guide->focus;
    if (row == NULL || row->count == 0u) {
      /* No listings: the channel can still be watched. */
      MpxRect cell = {area.x, y, area.w, row_h};
      const bool on = here;
      mpx_ui_fill(ui, cell,
                  on ? MPX_COLOR_ACCENT_RGBA8
                     : mpx_ui_surface(ui, MPX_COLOR_SURFACE1_RGBA8, 0xC0u),
                  (int16_t)(ui->radius / 2));
      now_line(ui, cell, now_x, gap);
      if (row != NULL && row->retry_ms == 0u)
        mpx_ui_text(ui,
                    (MpxRect){(int16_t)(cell.x + pad), y,
                              (int16_t)(cell.w - 2 * pad), row_h},
                    "No listings",
                    on ? MPX_COLOR_ON_ACCENT_RGBA8
                       : MPX_COLOR_TEXT_SECONDARY_RGBA8,
                    ui->font.body, MPX_ALIGN_LEFT);
      if (on && tuning)
        mpx_ui_spinner(ui,
                       (MpxRect){(int16_t)(cell.x + cell.w - row_h),
                                 (int16_t)((y + row_h / 4) & ~1),
                                 (int16_t)(row_h / 2), (int16_t)(row_h / 2)},
                       MPX_COLOR_ON_ACCENT_RGBA8);
      continue;
    }
    for (uint8_t p = 0u; p < row->count; ++p) {
      const MpxProgram *cell_program = &row->programs[p];
      int16_t x0 = time_x(guide, area, slots, cell_program->begins_s);
      int16_t x1 = time_x(guide, area, slots, cell_program->ends_s);
      if (x1 - x0 <= gap + 2)
        continue;
      MpxRect cell = {x0, y, (int16_t)(x1 - x0 - gap), row_h};
      const bool on = here && cell_program == program;
      const bool live = cell_program->begins_s <= now;
      mpx_ui_fill(ui, cell,
                  on ? MPX_COLOR_ACCENT_RGBA8
                     : mpx_ui_surface(ui,
                                      live ? MPX_COLOR_SURFACE3_RGBA8
                                           : MPX_COLOR_SURFACE2_RGBA8,
                                      0xD0u),
                  (int16_t)(ui->radius / 2));
      now_line(ui, cell, now_x, gap);
      const MpxColor ink =
          on ? MPX_COLOR_ON_ACCENT_RGBA8 : MPX_COLOR_TEXT_PRIMARY_RGBA8;
      MpxRect text = {(int16_t)(cell.x + pad), y, (int16_t)(cell.w - 2 * pad),
                      row_h};
      const bool spins = on && tuning;
      if (spins)
        text.w = (int16_t)(text.w - row_h / 2);
      if (text.w < ui->font.body)
        continue;
      if (!ui->sd) {
        char note[40];
        if (live) {
          (void)mpx_format_remaining_time(
              (uint64_t)(cell_program->ends_s - now) * 1000u, 0u, note,
              sizeof(note));
        } else {
          (void)mpx_format_time(cell_program->begins_s, app->utc_offset_min,
                                note, sizeof(note));
        }
        mpx_ui_text(ui,
                    (MpxRect){text.x, (int16_t)(y + row_h / 2), text.w,
                              (int16_t)(row_h / 2 - 4)},
                    note, on ? ink : MPX_COLOR_TEXT_SECONDARY_RGBA8,
                    ui->font.caption, MPX_ALIGN_LEFT);
        text.y = (int16_t)(y + 4);
        text.h = (int16_t)(row_h / 2);
      }
      mpx_ui_text(ui, text, cell_program->title, ink, ui->font.body,
                  MPX_ALIGN_LEFT);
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
