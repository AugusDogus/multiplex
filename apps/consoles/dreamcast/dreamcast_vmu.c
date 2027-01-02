/*
 * VMU-backed MpxStorageHal. The payload codec is portable for host tests.
 */
#include "dreamcast_vmu.h"
#include "mpx_font_atlas.h"

#include <string.h>

#if defined(__DREAMCAST__) && !defined(MPX_HOST_CONTRACT_CHECK)
#define MPX_DC_VMU_HW 1
#include <dc/maple.h>
#include <dc/vmu_pkg.h>
#include <dc/vmufs.h>
#include <stdio.h>
#include <stdlib.h>
#else
#define MPX_DC_VMU_HW 0
#endif

static const uint8_t k_magic[4] = {'M', 'P', 'X', '1'};

size_t mpx_dc_vmu_encode(const MpxKeyValueStorage *kv,
                         uint8_t out[MPX_DC_VMU_BYTES]) {
  memcpy(out, k_magic, sizeof(k_magic));
  out[4] = 0u;
  size_t n = 5u;
  for (size_t i = 0u; i < MPX_KV_SLOTS; ++i) {
    const MpxKeyValueSlot *slot = &kv->slots[i];
    size_t key = strlen(slot->key);
    if (key == 0u)
      continue;
    out[4]++;
    out[n++] = (uint8_t)key;
    out[n++] = (uint8_t)(slot->len & 255u);
    out[n++] = (uint8_t)(slot->len >> 8);
    memcpy(out + n, slot->key, key);
    n += key;
    memcpy(out + n, slot->data, slot->len);
    n += slot->len;
  }
  return n;
}

MpxStatus mpx_dc_vmu_decode(MpxKeyValueStorage *kv, const uint8_t *data,
                            size_t len) {
  memset(kv->slots, 0, sizeof(kv->slots));
  size_t n = 5u, count = 0u;
  bool ok = len >= n && memcmp(data, k_magic, sizeof(k_magic)) == 0 &&
            (count = data[4]) <= MPX_KV_SLOTS;
  for (size_t i = 0u; ok && i < count; ++i) {
    ok = len - n >= 3u;
    if (!ok)
      break;
    size_t key = data[n], size = data[n + 1u] | (size_t)data[n + 2u] << 8;
    n += 3u;
    ok = key > 0u && key < MPX_KV_KEY_MAX && size <= MPX_KV_VALUE_MAX &&
         len - n >= key + size && memchr(data + n, 0, key) == NULL;
    if (!ok)
      break;
    MpxKeyValueSlot *slot = &kv->slots[i];
    memcpy(slot->key, data + n, key);
    memcpy(slot->data, data + n + key, size);
    slot->len = size;
    n += key + size;
  }
  if (!ok || n != len) {
    memset(kv->slots, 0, sizeof(kv->slots));
    return MPX_ERR_PARSE;
  }
  return MPX_OK;
}

#if MPX_DC_VMU_HW
enum { VMU_ICON_DIM = 32, VMU_FULL = -7 };
static const char k_file[] = "MULTIPLEX";

/* The BIOS file manager shows the Multiplex command mark. */
static void paint_icon(uint8_t icon[VMU_ICON_DIM * VMU_ICON_DIM / 2],
                       uint16_t palette[16]) {
  for (uint32_t i = 0u; i < 16u; ++i)
    palette[i] = (uint16_t)(0xf000u | i * 0x111u);
  memset(icon, 0, VMU_ICON_DIM * VMU_ICON_DIM / 2);
  const MpxFontFace *face = mpx_font_atlas_select(28u, 1u, NULL);
  const MpxFontGlyph *g = &face->glyphs[mpx_font_atlas_slot(0x2318u)];
  if (g->width > VMU_ICON_DIM || g->height > VMU_ICON_DIM)
    return;
  const uint8_t *src = mpx_font_atlas_pixels() + g->offset;
  uint32_t left = (VMU_ICON_DIM - g->width) / 2u;
  uint32_t top = (VMU_ICON_DIM - g->height) / 2u;
  for (uint32_t y = 0u; y < g->height; ++y)
    for (uint32_t x = 0u; x < g->width; ++x) {
      uint32_t at = (top + y) * VMU_ICON_DIM + left + x;
      uint8_t shade = src[y * g->width + x] >> 4;
      icon[at / 2u] |= (uint8_t)((at & 1u) != 0u ? shade : shade << 4);
    }
}

static maple_device_t *card_at(int index) {
  return maple_enum_type(index, MAPLE_FUNC_MEMCARD);
}

static MpxStatus load_card(MpxDcVmuStorage *s) {
  maple_device_t *card;
  for (int i = 0; (card = card_at(i)) != NULL; ++i) {
    void *file = NULL;
    int size = 0;
    if (vmufs_read(card, k_file, &file, &size) < 0)
      continue;
    vmu_pkg_t pkg;
    MpxStatus st = MPX_ERR_PARSE;
    /* The parser checks the CRC, but its length sum can wrap around. */
    if (size >= (int)sizeof(vmu_hdr_t) &&
        vmu_pkg_parse(file, (size_t)size, &pkg) == 0) {
      size_t at = (size_t)(pkg.data - (const uint8_t *)file);
      if (at <= (size_t)size && pkg.data_len >= 0 &&
          (size_t)pkg.data_len <= (size_t)size - at)
        st = mpx_dc_vmu_decode(&s->ram, pkg.data, (size_t)pkg.data_len);
    }
    free(file);
    printf("MPX_VMU load=%d card=%c%d\n", (int)st, 'a' + card->port,
           card->unit);
    if (st == MPX_OK)
      return st;
  }
  return MPX_ERR_NOT_FOUND;
}

/* Rewrites the card that already has the file, or else the first one. */
static MpxStatus save_card(MpxDcVmuStorage *s) {
  static uint8_t payload[MPX_DC_VMU_BYTES];
  uint8_t icon[VMU_ICON_DIM * VMU_ICON_DIM / 2];
  size_t len = mpx_dc_vmu_encode(&s->ram, payload);
  bool empty = payload[4] == 0u;
  maple_device_t *card = NULL;
  bool exists = false;
  for (int i = 0; !exists && card_at(i) != NULL; ++i) {
    vmu_dir_t *dir = NULL;
    int count = 0;
    if (vmufs_readdir(card_at(i), &dir, &count) < 0)
      continue;
    for (int f = 0; f < count; ++f)
      exists = exists || strncmp(dir[f].filename, k_file,
                                 sizeof(dir[f].filename)) == 0;
    free(dir);
    if (card == NULL || exists)
      card = card_at(i);
  }
  if (card == NULL) {
    printf("MPX_VMU save=ram_only\n");
    return s->saved ? MPX_ERR_IO : MPX_OK;
  }
  int rc = 0;
  if (empty) {
    if (exists)
      rc = vmufs_delete(card, k_file);
    else if (s->saved)
      rc = -1; /* the card with the credentials was removed */
  } else {
    vmu_pkg_t pkg;
    memset(&pkg, 0, sizeof(pkg));
    strcpy(pkg.desc_short, "Multiplex");
    strcpy(pkg.desc_long, "Plex sign-in");
    strcpy(pkg.app_id, "MULTIPLEX");
    pkg.icon_cnt = 1;
    pkg.icon_data = icon;
    pkg.data = payload;
    pkg.data_len = (int)len;
    paint_icon(icon, pkg.icon_pal);
    uint8_t *file = NULL;
    int size = 0;
    rc = vmu_pkg_build(&pkg, &file, &size);
    if (rc == 0)
      rc = vmufs_write(card, k_file, file, size, VMUFS_OVERWRITE);
    free(file);
  }
  printf("MPX_VMU %s=%d card=%c%d\n", empty ? "delete" : "save", rc,
         'a' + card->port, card->unit);
  if (rc < 0)
    return rc == VMU_FULL ? MPX_ERR_CAPACITY : MPX_ERR_IO;
  s->saved = !empty;
  return MPX_OK;
}
#elif defined(MPX_DC_VMU_OTHER_CARD)
/* ../ps2/ps2_card.c includes this file and has cards of its own. */
static MpxStatus load_card(MpxDcVmuStorage *s);
static MpxStatus save_card(MpxDcVmuStorage *s);
#else
static MpxStatus load_card(MpxDcVmuStorage *s) {
  (void)s;
  return MPX_ERR_NOT_FOUND;
}
static MpxStatus save_card(MpxDcVmuStorage *s) {
  (void)s;
  return MPX_OK;
}
#endif

static MpxStatus save(MpxDcVmuStorage *s) {
  s->changed = s->held;
  return s->held ? MPX_OK : save_card(s);
}

static MpxStatus vmu_together(void *ctx, bool on) {
  MpxDcVmuStorage *s = ctx;
  if (s == NULL)
    return MPX_ERR_INVALID_ARG;
  s->held = on;
  return !on && s->changed ? save(s) : MPX_OK;
}

static MpxStatus vmu_read(void *ctx, const char *key, uint8_t *out, size_t cap,
                          size_t *len) {
  MpxDcVmuStorage *s = ctx;
  return s == NULL ? MPX_ERR_INVALID_ARG
                   : s->ram_hal.read_blob(&s->ram, key, out, cap, len);
}

static MpxStatus vmu_write(void *ctx, const char *key, const uint8_t *data,
                           size_t len) {
  MpxDcVmuStorage *s = ctx;
  if (s == NULL)
    return MPX_ERR_INVALID_ARG;
  uint8_t old[MPX_KV_VALUE_MAX];
  size_t old_len = 0u;
  if (key != NULL && data != NULL &&
      s->ram_hal.read_blob(&s->ram, key, old, sizeof(old), &old_len) ==
          MPX_OK &&
      old_len == len && memcmp(old, data, len) == 0)
    return MPX_OK; /* spare the card's flash */
  MpxStatus st = s->ram_hal.write_blob(&s->ram, key, data, len);
  return st == MPX_OK ? save(s) : st;
}

/* Without a sign-in nothing leads to a server, so its address, its libraries and its Home go
 * with the last one. What is left is the viewer's own: settings, places and
 * searches. Without any the file goes. */
static MpxStatus vmu_delete(void *ctx, const char *key) {
  MpxDcVmuStorage *s = ctx;
  if (s == NULL)
    return MPX_ERR_INVALID_ARG;
  MpxStatus st = s->ram_hal.delete_blob(&s->ram, key);
  if (st != MPX_OK)
    return st;
  bool credentials = false;
  for (size_t i = 0u; i < MPX_KV_SLOTS; ++i) {
    const char *name = s->ram.slots[i].key;
    credentials = credentials || (name[0] != '\0' &&
                                  strcmp(name, MPX_KV_LAST_SERVER_KEY) != 0 &&
                                  strcmp(name, MPX_KV_PLACES_KEY) != 0 &&
                                  strcmp(name, MPX_KV_RECENTS_KEY) != 0 &&
                                  strcmp(name, MPX_KV_MENU_KEY) != 0 &&
                                  strcmp(name, MPX_KV_HOME_KEY) != 0 &&
                                  strcmp(name, MPX_KV_HOME_NEXT_KEY) != 0 &&
                                  strcmp(name, MPX_KV_SETTINGS_KEY) != 0);
  }
  if (!credentials) {
    (void)s->ram_hal.delete_blob(&s->ram, MPX_KV_LAST_SERVER_KEY);
    (void)s->ram_hal.delete_blob(&s->ram, MPX_KV_MENU_KEY);
    (void)s->ram_hal.delete_blob(&s->ram, MPX_KV_HOME_KEY);
    (void)s->ram_hal.delete_blob(&s->ram, MPX_KV_HOME_NEXT_KEY);
  }
  return save(s);
}

MpxStatus mpx_dc_vmu_storage_init(MpxDcVmuStorage *s, MpxStorageHal *out) {
  if (s == NULL || out == NULL)
    return MPX_ERR_INVALID_ARG;
  memset(s, 0, sizeof(*s));
  MpxStatus st = mpx_kv_storage_init_ram(&s->ram, &s->ram_hal);
  if (st != MPX_OK)
    return st;
  s->saved = load_card(s) == MPX_OK;
  *out = (MpxStorageHal){s, vmu_read, vmu_write, vmu_delete, false, vmu_together};
  return MPX_OK;
}
