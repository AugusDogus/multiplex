#ifndef MPX_PS2_CARD_H
#define MPX_PS2_CARD_H

/*
 * Keeps the sign-in on a PS2 memory card. What is stored, and when, is the
 * Dreamcast's (../dreamcast/dreamcast_vmu.h).
 *
 * A card can be pulled out in the middle of a save, so there are two copies and
 * each save replaces the older one. A copy counts only if its length and
 * checksum are right, and of two good ones the newer is used. No PS2 calls are
 * made here, so tests/test_card.c can pull the card at every step.
 */

#include "../dreamcast/dreamcast_vmu.h"

enum { MPX_PS2_CARD_PORTS = 2, MPX_PS2_CARD_COPIES = 2 };

typedef struct MpxPs2CardIo {
  /* Whether a formatted PS2 card is there. */
  bool (*ready)(int port);
  /* MPX_ERR_NOT_FOUND without the file. */
  MpxStatus (*read)(int port, int copy, uint8_t *out, size_t cap, size_t *len);
  /* Creates or replaces the file. MPX_ERR_CAPACITY on a full card. */
  MpxStatus (*write)(int port, int copy, const uint8_t *data, size_t len);
  MpxStatus (*remove)(int port, int copy);
} MpxPs2CardIo;

/* Uses the first card holding a good copy. Without any card the sign-in lasts
 * until the console is switched off. io must outlive the storage. */
MpxStatus mpx_ps2_card_init(MpxDcVmuStorage *s, const MpxPs2CardIo *io,
                            MpxStorageHal *out);

/* The console's own cards (ps2_card_io.c). NULL if its drivers do not load. */
const MpxPs2CardIo *mpx_ps2_card_io(void);

#endif /* MPX_PS2_CARD_H */
