/*
 * A QEMU plugin that estimates how long another CPU takes over the code the
 * bench times: see estimate.sh. It counts instructions, and follows each load
 * and store through caches of that CPU's sizes.
 *
 *   time = (instructions * cpi + L2 hits * l2 + memory reads * mem
 *           + reads a hardware prefetcher sees coming * stream) / mhz
 *
 * The bench asks for the time so far with a system call no kernel has. The
 * answer is left in a file, since a plugin cannot write the guest's memory.
 */
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <qemu-plugin.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

enum { COST_SYSCALL = 0x7E57, STREAMS = 16, MAX_WAYS = 16 };

typedef struct Cache {
  uint32_t sets, ways;
  uint64_t *lines; /* sets * ways, the last used first. 0 is empty. */
} Cache;

static Cache l1, l2;
static uint32_t line_bytes = 64;
static uint64_t streams[STREAMS];
static unsigned next_stream;
static bool counting;
static struct qemu_plugin_scoreboard *board;
static qemu_plugin_u64 instructions;
static uint64_t counted_from, counted;
static uint64_t l2_hits, mem_reads, stream_reads;
static double cpi = 1, l2_cycles = 10, mem_cycles = 200, stream_cycles = 200;
static double mhz = 1000;
static int answer = -1;

static bool look_up(Cache *c, uint64_t line) {
  if (c->sets == 0u) {
    return false;
  }
  uint64_t *set = c->lines + line % c->sets * c->ways;
  uint32_t i = 0u;
  while (i < c->ways - 1u && set[i] != line) {
    i++;
  }
  const bool hit = set[i] == line;
  memmove(set + 1, set, i * sizeof(*set));
  set[0] = line;
  return hit;
}

static bool foreseen(uint64_t line) {
  for (unsigned i = 0u; i < STREAMS; ++i) {
    if (streams[i] == line) {
      streams[i] = line + 1u;
      return true;
    }
  }
  streams[next_stream++ % STREAMS] = line + 1u;
  return false;
}

static void on_memory(unsigned cpu, qemu_plugin_meminfo_t info, uint64_t at,
                      void *data) {
  (void)cpu, (void)data;
  if (!counting) {
    return;
  }
  const uint64_t bytes = UINT64_C(1) << qemu_plugin_mem_size_shift(info);
  for (uint64_t line = at / line_bytes; line <= (at + bytes - 1u) / line_bytes;
       ++line) {
    if (look_up(&l1, line)) {
      continue;
    }
    if (look_up(&l2, line)) {
      l2_hits++;
    } else if (foreseen(line)) {
      stream_reads++;
    } else {
      mem_reads++;
    }
  }
}

static void on_block(qemu_plugin_id_t id, struct qemu_plugin_tb *block) {
  (void)id;
  const size_t n = qemu_plugin_tb_n_insns(block);
  qemu_plugin_register_vcpu_tb_exec_inline_per_vcpu(
      block, QEMU_PLUGIN_INLINE_ADD_U64, instructions, n);
  for (size_t i = 0u; i < n; ++i) {
    qemu_plugin_register_vcpu_mem_cb(qemu_plugin_tb_get_insn(block, i),
                                     on_memory, QEMU_PLUGIN_CB_NO_REGS,
                                     QEMU_PLUGIN_MEM_RW, NULL);
  }
}

static void on_syscall(qemu_plugin_id_t id, unsigned cpu, int64_t number,
                       uint64_t a, uint64_t b, uint64_t c, uint64_t d,
                       uint64_t e, uint64_t f, uint64_t g, uint64_t h) {
  (void)id, (void)cpu, (void)b, (void)c, (void)d, (void)e, (void)f, (void)g,
      (void)h;
  if (number != COST_SYSCALL) {
    return;
  }
  const uint64_t now = qemu_plugin_u64_sum(instructions);
  if (counting) {
    counted += now - counted_from;
  }
  counted_from = now;
  counting = a != 0u;
  const double cycles =
      (double)counted * cpi + (double)l2_hits * l2_cycles +
      (double)mem_reads * mem_cycles + (double)stream_reads * stream_cycles;
  char text[32];
  snprintf(text, sizeof(text), "%020" PRIu64 "\n",
           (uint64_t)(cycles * 1000.0 / mhz));
  if (pwrite(answer, text, 21, 0) != 21) {
    abort();
  }
}

static bool cache_option(Cache *c, const char *value) {
  unsigned kib = 0u, ways = 0u;
  if (sscanf(value, "%u/%u", &kib, &ways) != 2 || ways > MAX_WAYS) {
    return false;
  }
  if (kib != 0u && ways != 0u) {
    c->ways = ways;
    c->sets = kib * 1024u / line_bytes / ways;
    c->lines = calloc((size_t)c->sets * ways, sizeof(*c->lines));
  }
  return true;
}

/* line= comes before l1=KiB/ways and l2=KiB/ways. No second cache is 0/0. */
QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id,
                                           const qemu_info_t *info, int argc,
                                           char **argv) {
  (void)info;
  bool ok = true;
  for (int i = 0; i < argc; ++i) {
    char *value = strchr(argv[i], '=');
    if (value == NULL) {
      return 1;
    }
    *value++ = '\0';
    const char *key = argv[i];
    if (!strcmp(key, "line")) {
      line_bytes = (uint32_t)atoi(value);
    } else if (!strcmp(key, "l1")) {
      ok = ok && cache_option(&l1, value);
    } else if (!strcmp(key, "l2")) {
      ok = ok && cache_option(&l2, value);
    } else if (!strcmp(key, "answer")) {
      answer = open(value, O_CREAT | O_WRONLY | O_TRUNC, 0600);
    } else {
      double *number = !strcmp(key, "cpi")        ? &cpi
                       : !strcmp(key, "l2cycles") ? &l2_cycles
                       : !strcmp(key, "mem")      ? &mem_cycles
                       : !strcmp(key, "stream")   ? &stream_cycles
                       : !strcmp(key, "mhz")      ? &mhz
                                                  : NULL;
      if (number == NULL) {
        return 1;
      }
      *number = atof(value);
    }
  }
  if (!ok || answer < 0) {
    return 1;
  }
  board = qemu_plugin_scoreboard_new(sizeof(uint64_t));
  instructions = qemu_plugin_scoreboard_u64(board);
  qemu_plugin_register_vcpu_tb_trans_cb(id, on_block);
  qemu_plugin_register_vcpu_syscall_cb(id, on_syscall);
  return 0;
}
