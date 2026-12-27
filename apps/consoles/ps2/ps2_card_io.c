/*
 * Memory cards through the console's own drivers, and the entry the console's
 * browser shows for the sign-in.
 */
#include "ps2_card.h"

#include "../../../packages/tokens/generated/mpx_tokens.h"
#include "mpx_font_atlas.h"

#include <libmc.h>
#include <loadfile.h>
#include <sjis.h>
#include <stdio.h>
#include <string.h>

#define CARD_DIR "/MULTIPLEX"
static const char *const k_names[MPX_PS2_CARD_COPIES] = {
    CARD_DIR "/SIGNIN.0", CARD_DIR "/SIGNIN.1"};

/* Every call only starts the work. */
static int finish(int started) {
  int result = 0;
  if (started != 0 || mcSync(0, NULL, &result) < 0)
    return sceMcResFailDetect;
  return result;
}

static bool card_ready(int port) {
  int type = 0, free_kib = 0, format = 0;
  const int rc = finish(mcGetInfo(port, 0, &type, &free_kib, &format));
  return (rc == sceMcResSucceed || rc == sceMcResChangedCard) &&
         type == sceMcTypePS2;
}

static MpxStatus card_read(int port, int copy, uint8_t *out, size_t cap,
                           size_t *len) {
  const int fd = finish(mcOpen(port, 0, k_names[copy], sceMcFileAttrReadable));
  if (fd < 0)
    return fd == sceMcResNoEntry ? MPX_ERR_NOT_FOUND : MPX_ERR_IO;
  const int got = finish(mcRead(fd, out, (int)cap));
  if (finish(mcClose(fd)) < 0 || got < 0)
    return MPX_ERR_IO;
  *len = (size_t)got;
  return MPX_OK;
}

static MpxStatus write_file(int port, const char *name, const void *data,
                            size_t len) {
  /* What is there may be longer than what replaces it. */
  int rc = finish(mcDelete(port, 0, name));
  if (rc < 0 && rc != sceMcResNoEntry)
    return MPX_ERR_IO;
  const int fd = finish(mcOpen(port, 0, name,
                               sceMcFileCreateFile | sceMcFileAttrWriteable));
  if (fd < 0)
    return fd == sceMcResFullDevice ? MPX_ERR_CAPACITY : MPX_ERR_IO;
  rc = finish(mcWrite(fd, data, (int)len));
  const int closed = finish(mcClose(fd));
  if (rc == sceMcResFullDevice || closed == sceMcResFullDevice)
    return MPX_ERR_CAPACITY;
  return rc == (int)len && closed >= 0 ? MPX_OK : MPX_ERR_IO;
}

/* ---- The browser's entry ------------------------------------------------- */

#define ICON_FILE "mark.icn"
enum { ICON_DIM = 128, ICON_CORNERS = 12 };

typedef struct IconVertex {
  int16_t at[4], normal[4]; /* 4096 is one unit. Up is negative. */
  int16_t uv[2];
  uint8_t rgba[4];
} IconVertex;

/* One flat card with a front and a back, and the Multiplex mark on both. */
typedef struct IconFile {
  uint32_t magic, shapes, texture_type;
  float reserved;
  uint32_t vertex_count;
  IconVertex vertices[ICON_CORNERS];
  uint32_t anim_magic, frame_length;
  float anim_speed;
  uint32_t play_offset, frame_count;
  uint32_t shape, keys;
  float key_time, key_value;
  uint16_t texture[ICON_DIM * ICON_DIM];
} IconFile;
_Static_assert(sizeof(IconVertex) == 24 &&
                   sizeof(IconFile) == 20 + 24 * ICON_CORNERS + 36 + 32768,
               "the browser reads this layout");

static uint16_t grey16(uint32_t shade) {
  const uint16_t c = (uint16_t)(shade >> 3);
  return (uint16_t)(0x8000u | c << 10 | c << 5 | c);
}

static void paint_mark(uint16_t *texture) {
  const uint32_t canvas = MPX_COLOR_CANVAS_RGBA8 >> 24;
  const MpxFontFace *face = mpx_font_atlas_select(65u, 0u, NULL);
  const MpxFontGlyph *g = &face->glyphs[mpx_font_atlas_slot(0x2318u)];
  for (size_t i = 0u; i < (size_t)ICON_DIM * ICON_DIM; ++i)
    texture[i] = grey16(canvas);
  if (g->width > ICON_DIM || g->height > ICON_DIM)
    return;
  const uint8_t *ink = mpx_font_atlas_pixels() + g->offset;
  const size_t left = (ICON_DIM - g->width) / 2u;
  const size_t top = (ICON_DIM - g->height) / 2u;
  for (size_t y = 0u; y < g->height; ++y)
    for (size_t x = 0u; x < g->width; ++x) {
      const uint32_t a = ink[y * g->width + x];
      texture[(top + y) * ICON_DIM + left + x] =
          grey16(canvas + (255u - canvas) * a / 255u);
    }
}

static MpxStatus write_icon(int port) {
  static _Alignas(64) IconFile icon;
  static _Alignas(64) mcIcon entry;
  static const int8_t corners[6][2] = {{-1, -1}, {1, -1}, {1, 1},
                                       {-1, -1}, {1, 1},  {-1, 1}};
  icon = (IconFile){.magic = 0x00010000u, .shapes = 1u, .texture_type = 7u,
                    .reserved = 1.0f, .vertex_count = ICON_CORNERS,
                    .anim_magic = 1u, .frame_length = 1u, .anim_speed = 1.0f,
                    .frame_count = 1u, .keys = 1u, .key_value = 1.0f};
  for (int i = 0; i < ICON_CORNERS; ++i) {
    const bool back = i >= 6;
    const int8_t *c = corners[i % 6];
    icon.vertices[i] = (IconVertex){
        .at = {(int16_t)((back ? -c[0] : c[0]) * 9216),
               (int16_t)(c[1] * 9216 - 10240), 0, 4096},
        .normal = {0, 0, (int16_t)(back ? 4096 : -4096), 4096},
        .uv = {(int16_t)((c[0] + 1) * 2048), (int16_t)((c[1] + 1) * 2048)},
        .rgba = {128u, 128u, 128u, 128u}};
  }
  paint_mark(icon.texture);

  memset(&entry, 0, sizeof(entry));
  memcpy(entry.head, "PS2D", 4u);
  entry.type = MCICON_TYPE_SETTINGS_DATA;
  entry.nlOffset = 18u; /* bytes of "Multiplex", two for each letter */
  entry.trans = 0x60u;
  for (int corner = 0; corner < 4; ++corner)
    for (int c = 0; c < 3; ++c)
      entry.bgCol[corner][c] =
          (int)(MPX_COLOR_SURFACE2_RGBA8 >> (24 - 8 * c) & 0xffu) / 2;
  for (int light = 0; light < 3; ++light)
    entry.lightDir[light][2] = 1.0f;
  for (int c = 0; c < 3; ++c)
    entry.lightAmbient[c] = 1.0f;
  (void)strcpy_sjis((short *)(void *)entry.title, "MultiplexPlex sign-in");
  strcpy((char *)entry.view, ICON_FILE);
  strcpy((char *)entry.copy, ICON_FILE);
  strcpy((char *)entry.del, ICON_FILE);
  MpxStatus st = write_file(port, CARD_DIR "/" ICON_FILE, &icon, sizeof(icon));
  return st == MPX_OK
             ? write_file(port, CARD_DIR "/icon.sys", &entry, sizeof(entry))
             : st;
}

static MpxStatus card_write(int port, int copy, const uint8_t *data,
                            size_t len) {
  /* An error here also means that it exists. */
  const bool made = finish(mcMkDir(port, 0, CARD_DIR)) == sceMcResSucceed;
  MpxStatus st = write_file(port, k_names[copy], data, len);
  printf("MPX_CARD save=%d port=%d copy=%d bytes=%u\n", (int)st, port + 1, copy,
         (unsigned)len);
  if (st == MPX_OK && made)
    /* The sign-in counts without it. The browser then calls it damaged. */
    printf("MPX_CARD icon=%d\n", (int)write_icon(port));
  return st;
}

static MpxStatus card_remove(int port, int copy) {
  const int rc = finish(mcDelete(port, 0, k_names[copy]));
  printf("MPX_CARD remove=%d port=%d copy=%d\n", rc, port + 1, copy);
  if (rc < 0 && rc != sceMcResNoEntry)
    return MPX_ERR_IO;
  /* Leaves nothing behind once neither copy is left. The directory goes only
   * when it is empty. */
  size_t len;
  static _Alignas(64) uint8_t first[64];
  if (card_read(port, 1 - copy, first, sizeof(first), &len) ==
      MPX_ERR_NOT_FOUND) {
    (void)finish(mcDelete(port, 0, CARD_DIR "/" ICON_FILE));
    (void)finish(mcDelete(port, 0, CARD_DIR "/icon.sys"));
    (void)finish(mcDelete(port, 0, CARD_DIR));
  }
  return rc < 0 ? MPX_ERR_NOT_FOUND : MPX_OK;
}

const MpxPs2CardIo *mpx_ps2_card_io(void) {
  static const MpxPs2CardIo io = {card_ready, card_read, card_write,
                                  card_remove};
  /* rom0:SIO2MAN is there already: the controllers need it too. */
  if (SifLoadModule("rom0:MCMAN", 0, NULL) < 0 ||
      SifLoadModule("rom0:MCSERV", 0, NULL) < 0 || mcInit(MC_TYPE_MC) < 0) {
    printf("MPX_CARD drivers=0\n");
    return NULL;
  }
  return &io;
}
