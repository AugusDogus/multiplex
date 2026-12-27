#include "ps2_card.h"

/* The storage and the payload, with this file's cards behind them. */
#define MPX_DC_VMU_OTHER_CARD
#include "../dreamcast/dreamcast_vmu.c"

/* "MPS2", serial, payload length and checksum, little endian. */
enum { HEADER = 16, FILE_BYTES = HEADER + MPX_DC_VMU_BYTES };
static const uint8_t k_file_magic[4] = {'M', 'P', 'S', '2'};

static const MpxPs2CardIo *g_io;
static _Alignas(64) uint8_t g_file[FILE_BYTES], g_check[FILE_BYTES];

typedef struct Copy {
  int port, copy;
  uint32_t serial;
} Copy;

static void put32(uint8_t *p, uint32_t v) {
  for (int i = 0; i < 4; ++i)
    p[i] = (uint8_t)(v >> (8 * i));
}

static uint32_t get32(const uint8_t *p) {
  return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
         (uint32_t)p[3] << 24;
}

static uint32_t checksum(const uint8_t *file, size_t payload) {
  uint32_t h = UINT32_C(2166136261);
  for (size_t i = 4u; i < 12u; ++i)
    h = (h ^ file[i]) * UINT32_C(16777619);
  for (size_t i = 0u; i < payload; ++i)
    h = (h ^ file[HEADER + i]) * UINT32_C(16777619);
  return h;
}

/* Reads one copy into g_file. False if it is missing or damaged. */
static bool read_copy(int port, int copy, uint32_t *serial, size_t *payload) {
  size_t len = 0u;
  if (g_io->read(port, copy, g_file, sizeof(g_file), &len) != MPX_OK ||
      len < HEADER || memcmp(g_file, k_file_magic, 4u) != 0)
    return false;
  *serial = get32(g_file + 4);
  *payload = get32(g_file + 8);
  return *payload == len - HEADER &&
         get32(g_file + 12) == checksum(g_file, *payload);
}

/* The newest good copy on the first card that has one. */
static bool find_newest(Copy *out) {
  for (int port = 0; port < MPX_PS2_CARD_PORTS; ++port) {
    if (!g_io->ready(port))
      continue;
    bool found = false;
    for (int copy = 0; copy < MPX_PS2_CARD_COPIES; ++copy) {
      uint32_t serial;
      size_t payload;
      if (read_copy(port, copy, &serial, &payload) &&
          (!found || (int32_t)(serial - out->serial) > 0)) {
        *out = (Copy){port, copy, serial};
        found = true;
      }
    }
    if (found)
      return true;
  }
  return false;
}

static MpxStatus load_card(MpxDcVmuStorage *s) {
  Copy newest;
  uint32_t serial;
  size_t payload = 0u;
  if (g_io == NULL || !find_newest(&newest) ||
      !read_copy(newest.port, newest.copy, &serial, &payload))
    return MPX_ERR_NOT_FOUND;
  return mpx_dc_vmu_decode(&s->ram, g_file + HEADER, payload);
}

/* The older copy first: if the card goes in between, the newest is still
 * there and nothing older comes back. */
static MpxStatus forget(const Copy *newest) {
  const int order[] = {1 - newest->copy, newest->copy};
  for (int i = 0; i < MPX_PS2_CARD_COPIES; ++i) {
    MpxStatus st = g_io->remove(newest->port, order[i]);
    if (st != MPX_OK && st != MPX_ERR_NOT_FOUND)
      return st;
  }
  return MPX_OK;
}

static MpxStatus save_card(MpxDcVmuStorage *s) {
  const size_t payload = mpx_dc_vmu_encode(&s->ram, g_check + HEADER);
  const bool empty = g_check[HEADER + 4] == 0u;
  Copy at = {-1, 0, 0u};
  const bool exists = g_io != NULL && find_newest(&at);
  for (int port = 0; g_io != NULL && at.port < 0 && port < MPX_PS2_CARD_PORTS;
       ++port)
    if (g_io->ready(port))
      at.port = port;
  if (at.port < 0 || (empty && !exists))
    /* Only a problem if a card that is gone now holds the sign-in. */
    return s->saved ? MPX_ERR_IO : MPX_OK;
  if (empty) {
    MpxStatus st = forget(&at);
    s->saved = s->saved && st != MPX_OK;
    return st;
  }
  if (exists)
    at.copy = 1 - at.copy;
  memcpy(g_check, k_file_magic, 4u);
  put32(g_check + 4, at.serial + 1u);
  put32(g_check + 8, (uint32_t)payload);
  put32(g_check + 12, checksum(g_check, payload));
  MpxStatus st = g_io->write(at.port, at.copy, g_check, HEADER + payload);
  uint32_t serial;
  size_t len;
  /* Cards wear out, and not every one says so. */
  if (st == MPX_OK &&
      (!read_copy(at.port, at.copy, &serial, &len) || len != payload ||
       memcmp(g_file, g_check, HEADER + payload) != 0))
    st = MPX_ERR_IO;
  s->saved = s->saved || st == MPX_OK;
  return st;
}

MpxStatus mpx_ps2_card_init(MpxDcVmuStorage *s, const MpxPs2CardIo *io,
                            MpxStorageHal *out) {
  g_io = io;
  return mpx_dc_vmu_storage_init(s, out);
}
