/* Two threads that send through the Broadband Adapter. One sends all the time;
 * the other has a higher priority and wakes in the middle, as the network's own
 * thread does when a frame comes in. Then both stop, and the adapter must have
 * sent everything: it takes its four slots strictly in order, so a slot that
 * was passed over holds back whatever is behind it. Runs in Flycast:
 * scripts/test-two-senders.sh. */
#include <arch/arch.h>
#include <dc/g2bus.h>
#include <kos/init.h>
#include <kos/net.h>
#include <kos/sem.h>
#include <kos/thread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

KOS_INIT_FLAGS(INIT_DEFAULT | INIT_NET);

enum {
  ROUNDS = 500, /* The fault shows within the first ten. */
  SLOTS = 4,
  TX_STATUS = 0xa1001710, /* one register for each slot */
  TX_HOST_OWNS = 0x2000   /* the adapter is done with the slot */
};
static uint8_t frame[64] __attribute__((aligned(4)));
static semaphore_t go = SEM_INITIALIZER(0);
static volatile bool woke;

static void send_one(void) {
  (void)net_default_dev->if_tx(net_default_dev, frame, sizeof(frame), NETIF_BLOCK);
}

static void *interrupt(void *unused) {
  (void)unused;
  for (;;) {
    sem_wait(&go);
    thd_sleep(1);
    send_one();
    woke = true;
  }
  return NULL;
}

int main(void) {
  if (net_default_dev == NULL) {
    printf("MPX_TWO_SENDERS FAIL no network\n");
    return 1;
  }
  /* To itself, of a kind kept for experiments. */
  memcpy(frame, net_default_dev->mac_addr, 6u);
  memcpy(frame + 6, net_default_dev->mac_addr, 6u);
  frame[12] = 0x88u;
  frame[13] = 0xb5u;
  kthread_t *other = thd_create(true, interrupt, NULL);
  thd_set_prio(other, PRIO_DEFAULT - 1);
  uint32_t frames = 0u;
  int stuck = -1;
  for (uint32_t round = 0u; round < ROUNDS && stuck < 0; ++round) {
    woke = false;
    sem_signal(&go);
    for (; !woke; ++frames)
      send_one();
    thd_sleep(2);
    /* To go on sending would hang both threads in the end. */
    for (int slot = 0; slot < (int)SLOTS && stuck < 0; ++slot)
      if ((g2_read_32(TX_STATUS + 4 * slot) & TX_HOST_OWNS) == 0u)
        stuck = slot;
    if (round % 100u == 0u)
      printf("MPX_TWO_SENDERS round=%lu\n", (unsigned long)round);
  }
  if (stuck < 0)
    printf("MPX_TWO_SENDERS PASS frames=%lu\n", (unsigned long)frames);
  else
    printf("MPX_TWO_SENDERS FAIL frames=%lu: slot %d is never sent\n",
           (unsigned long)frames, stuck);
  thd_sleep(500);
  arch_exit();
}
