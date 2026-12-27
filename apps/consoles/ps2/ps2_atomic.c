/*
 * The EE has no atomic instructions, so GCC calls these for the reference
 * counts in FFmpeg. There is one core: nothing can come between a read and a
 * write while interrupts are off.
 */
#include <kernel.h>
#include <stdint.h>

#define PS2_ATOMIC(name, after)                                                \
  uint32_t ps2_atomic_##name(volatile void *ptr, uint32_t value, int order)    \
      __asm__("__atomic_" #name "_4");                                         \
  uint32_t ps2_atomic_##name(volatile void *ptr, uint32_t value, int order) {  \
    volatile uint32_t *word = ptr;                                             \
    (void)order;                                                               \
    const int enabled = DIntr();                                               \
    const uint32_t before = *word;                                             \
    *word = (after);                                                           \
    if (enabled) {                                                             \
      EIntr();                                                                 \
    }                                                                          \
    return before;                                                             \
  }

PS2_ATOMIC(fetch_add, before + value)
PS2_ATOMIC(fetch_sub, before - value)
PS2_ATOMIC(fetch_or, before | value)
PS2_ATOMIC(exchange, value)
