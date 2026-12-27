/* Memory card tests with two make-believe cards. Run scripts/test-host.sh. */
#include "ps2_card.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { ROOM = 16384 };
typedef struct Card {
  bool in, exists[2];
  uint8_t file[2][ROOM];
  size_t len[2];
} Card;
static Card cards[2];
static size_t space = ROOM;
/* Calls that change the card until it is pulled out. */
static int pull_after = -1;

static bool pulled(int port) {
  if (pull_after == 0)
    cards[port].in = false;
  pull_after -= pull_after > 0;
  return !cards[port].in;
}

static bool ready(int port) { return cards[port].in; }

static MpxStatus read_file(int port, int copy, uint8_t *out, size_t cap,
                           size_t *len) {
  const Card *c = &cards[port];
  if (!c->in)
    return MPX_ERR_IO;
  if (!c->exists[copy])
    return MPX_ERR_NOT_FOUND;
  *len = c->len[copy] < cap ? c->len[copy] : cap;
  memcpy(out, c->file[copy], *len);
  return MPX_OK;
}

/* Emptied, half written, then complete, as on a real card. */
static MpxStatus write_file(int port, int copy, const uint8_t *data,
                            size_t len) {
  Card *c = &cards[port];
  if (pulled(port))
    return MPX_ERR_IO;
  c->exists[copy] = true;
  c->len[copy] = 0u;
  if (len > space)
    return MPX_ERR_CAPACITY;
  if (pulled(port))
    return MPX_ERR_IO;
  memcpy(c->file[copy], data, len / 2u);
  c->len[copy] = len / 2u;
  if (pulled(port))
    return MPX_ERR_IO;
  memcpy(c->file[copy], data, len);
  c->len[copy] = len;
  return MPX_OK;
}

static MpxStatus remove_file(int port, int copy) {
  Card *c = &cards[port];
  if (pulled(port))
    return MPX_ERR_IO;
  if (!c->exists[copy])
    return MPX_ERR_NOT_FOUND;
  c->exists[copy] = false;
  return MPX_OK;
}

static const MpxPs2CardIo io = {ready, read_file, write_file, remove_file};
static MpxDcVmuStorage store;
static MpxStorageHal hal;

static void restart(void) {
  assert(mpx_ps2_card_init(&store, &io, &hal) == MPX_OK);
}

static MpxStatus put(const char *key, const char *value) {
  return hal.write_blob(hal.ctx, key, (const uint8_t *)value, strlen(value));
}

static bool has(const char *key, const char *value) {
  uint8_t out[64];
  size_t len = 0u;
  return hal.read_blob(hal.ctx, key, out, sizeof(out), &len) == MPX_OK &&
         len == strlen(value) && memcmp(out, value, len) == 0;
}

static void insert(void) {
  memset(cards, 0, sizeof(cards));
  cards[0].in = true;
  pull_after = -1;
  space = ROOM;
}

int main(void) {
  /* The sign-in survives being switched off. */
  insert();
  restart();
  assert(put("tok_1", "first") == MPX_OK && put("tok_1", "second") == MPX_OK);
  restart();
  assert(has("tok_1", "second") && store.saved);

  /* No card: it works until then, and forgetting it is no error. */
  insert();
  cards[0].in = false;
  restart();
  assert(put("tok_1", "a") == MPX_OK && has("tok_1", "a"));
  assert(hal.delete_blob(hal.ctx, "tok_1") == MPX_OK);

  /* A card in the second port will do, and one with a sign-in goes first. */
  cards[1].in = true;
  restart();
  assert(put("tok_1", "b") == MPX_OK && cards[1].exists[0]);
  cards[0].in = true;
  restart();
  assert(has("tok_1", "b") && put("tok_1", "c") == MPX_OK);
  assert(!cards[0].exists[0] && !cards[0].exists[1]);
  restart();
  assert(has("tok_1", "c"));

  /* Pulled at every step of a save: the old or the new sign-in, never none and
   * never a mix. Both keys change together only once both were saved. */
  for (int step = 0; step < 3; ++step) {
    insert();
    restart();
    assert(put("tok_1", "old") == MPX_OK && put("tok_1", "older") == MPX_OK);
    pull_after = step;
    assert(put("tok_1", "new") == MPX_ERR_IO);
    assert(has("tok_1", "new")); /* until the console is switched off */
    cards[0].in = true;
    pull_after = -1;
    restart();
    assert(has("tok_1", "older"));
    /* And the next save works again. */
    assert(put("tok_1", "new") == MPX_OK);
    restart();
    assert(has("tok_1", "new"));
  }

  /* Pulled while signing out: signed in still, or signed out, and what was
   * replaced long ago never comes back. */
  for (int step = 0; step < 2; ++step) {
    insert();
    restart();
    assert(put("tok_1", "old") == MPX_OK && put("tok_1", "now") == MPX_OK);
    pull_after = step;
    assert(hal.delete_blob(hal.ctx, "tok_1") == MPX_ERR_IO);
    cards[0].in = true;
    pull_after = -1;
    restart();
    assert(has("tok_1", "now"));
    assert(hal.delete_blob(hal.ctx, "tok_1") == MPX_OK);
    restart();
    assert(!has("tok_1", "now") && !cards[0].exists[0] && !cards[0].exists[1]);
  }

  /* The card with the sign-in is gone when it should be forgotten. */
  insert();
  restart();
  assert(put("tok_1", "a") == MPX_OK);
  cards[0].in = false;
  assert(hal.delete_blob(hal.ctx, "tok_1") == MPX_ERR_IO);

  /* A full card says so, keeps what it had, and the sign-in still works. */
  insert();
  restart();
  assert(put("tok_1", "a") == MPX_OK);
  space = 0u;
  assert(put("tok_1", "b") == MPX_ERR_CAPACITY && has("tok_1", "b"));
  restart();
  assert(has("tok_1", "a"));

  /* One damaged byte anywhere: the other copy is used. */
  insert();
  restart();
  assert(put("tok_1", "older") == MPX_OK && put("tok_1", "newer") == MPX_OK);
  for (size_t i = 0; i < cards[0].len[1]; ++i) {
    cards[0].file[1][i] ^= 0x10;
    restart();
    assert(has("tok_1", "older"));
    cards[0].file[1][i] ^= 0x10;
  }
  restart();
  assert(has("tok_1", "newer"));

  puts("ps2 card: PASS");
  return 0;
}
