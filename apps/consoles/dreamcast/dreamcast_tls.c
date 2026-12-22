/*
 * Mbed TLS client setup and entropy for the Dreamcast.
 */
#include "dreamcast_tls.h"
#include "dreamcast_jitter.h"
#include "mpx_tls_mbedtls.h"

#include <arch/timer.h>
#include <dc/g2bus.h>
#include <dc/perfctr.h>
#include <dc/pvr.h>
#include <dc/spu.h>
#include <kos/net.h>
#include <mbedtls/entropy.h>
#include <mbedtls/platform_time.h>
#include <mbedtls/sha256.h>
#include <psa/crypto.h>
#include <string.h>
#include <time.h>

enum {
  SCANLINE_MASK = 0x3ff,
  /* 64 us on a console. Flycast only moves the scanline every few ms. */
  SCANLINE_TIMEOUT_US = 40 * 1000,
  AICA_CLOCK = 0x021000 /* millisecond counter kept by the sound driver */
};

static MpxMbedTlsContext g_tls;
static MpxTlsOps g_tls_ops;

mbedtls_ms_time_t mbedtls_ms_time(void) {
  return (mbedtls_ms_time_t)timer_ms_gettime64();
}

/* Waits for the next scanline. The video clock and the CPU clock are not
 * locked together, so the CPU time it takes varies from line to line. */
static bool scanline_time(uint32_t *out) {
  uint32_t line = PVR_GET(PVR_SYNC_STATUS) & SCANLINE_MASK;
  uint64_t begin = timer_us_gettime64();
  while ((PVR_GET(PVR_SYNC_STATUS) & SCANLINE_MASK) == line)
    if (timer_us_gettime64() - begin > SCANLINE_TIMEOUT_US)
      return false;
  *out = (uint32_t)perf_cntr_timer_ns();
  return true;
}

/* The Dreamcast has no hardware random generator, so seed from clock jitter
 * and fail closed when it looks stuck. The MAC address, wall clock and sound
 * driver clock only make consoles differ: they are observable and count for
 * nothing. */
int mbedtls_hardware_poll(void *data, unsigned char *out, size_t len,
                          size_t *out_len) {
  (void)data;
  *out_len = 0;
  uint8_t digest[32];
  mbedtls_sha256_context hash;
  mbedtls_sha256_init(&hash);
  int rc = mbedtls_sha256_starts(&hash, 0);
  time_t wall = time(NULL);
  if (rc == 0)
    rc = mbedtls_sha256_update(&hash, (const uint8_t *)&wall, sizeof(wall));
  if (rc == 0 && net_default_dev != NULL)
    rc = mbedtls_sha256_update(&hash, net_default_dev->mac_addr,
                               sizeof(net_default_dev->mac_addr));
  MpxDcJitter health = {0};
  uint32_t last = 0u;
  bool ok = scanline_time(&last);
  for (int i = 0; ok && rc == 0 && i < MPX_DC_JITTER_SAMPLES; ++i) {
    uint32_t now;
    ok = scanline_time(&now) && mpx_dc_jitter_add(&health, now - last);
    if (!ok)
      break;
    /* This read waits on the sound chip, which has a clock of its own. */
    uint32_t begin = (uint32_t)perf_cntr_timer_ns();
    uint32_t aica = g2_read_32(SPU_RAM_UNCACHED_BASE + AICA_CLOCK);
    uint32_t raw[3] = {now - last, aica,
                       (uint32_t)perf_cntr_timer_ns() - begin};
    last = now;
    rc = mbedtls_sha256_update(&hash, (const uint8_t *)raw, sizeof(raw));
  }
  if (rc == 0)
    rc = mbedtls_sha256_finish(&hash, digest);
  mbedtls_sha256_free(&hash);
  if (rc != 0 || !ok)
    return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
  *out_len = len < sizeof(digest) ? len : sizeof(digest);
  memcpy(out, digest, *out_len);
  memset(digest, 0, sizeof(digest));
  return 0;
}

static MpxStatus tls_random(uint8_t *out, size_t len) {
  return psa_generate_random(out, len) == PSA_SUCCESS ? MPX_OK : MPX_ERR_IO;
}

#ifdef MPX_DC_EXTRA_CA_HEADER
/* Emulator smoke builds only: one more root, as a PEM string literal. */
static const unsigned char g_extra_ca[] =
#include MPX_DC_EXTRA_CA_HEADER
    ;
#endif

MpxStatus mpx_dreamcast_tls_init(MpxSockNetContext *net) {
  MpxStatus st = mpx_tls_mbedtls_init(&g_tls, NULL, 0u, &g_tls_ops);
#ifdef MPX_DC_EXTRA_CA_HEADER
  if (st == MPX_OK && mbedtls_x509_crt_parse(&g_tls.ca, g_extra_ca,
                                             sizeof(g_extra_ca)) != 0) {
    mpx_tls_mbedtls_free(&g_tls);
    st = MPX_ERR_PARSE;
  }
#endif
  if (st != MPX_OK)
    return st;
  net->tls_ops = &g_tls_ops;
  net->random_bytes = tls_random;
  return MPX_OK;
}

void mpx_dreamcast_tls_shutdown(void) { mpx_tls_mbedtls_free(&g_tls); }
