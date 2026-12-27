/*
 * Mbed TLS client setup and entropy for the original Xbox.
 */
#include "xbox_tls.h"
#include "../dreamcast/dreamcast_jitter.h"
#include "mpx_tls_mbedtls.h"

#include <lwip/netif.h>
#include <mbedtls/entropy.h>
#include <mbedtls/platform_time.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/sha256.h>
#include <psa/crypto.h>
#include <string.h>
#include <time.h>
#include <windows.h>

enum {
  PM_TIMER_PORT = 0x8008, /* nForce ACPI timer, 3.375 MHz */
  PM_TICKS = 32,          /* about 10 us a sample */
  PM_TIMEOUT_CYCLES = 733 * 1000 * 1000 /* one second: the timer is dead */
};

extern struct netif *g_pnetif; /* nxdk's network interface */

static MpxMbedTlsContext g_tls;
static MpxTlsOps g_tls_ops;

mbedtls_ms_time_t mbedtls_ms_time(void) {
  return (mbedtls_ms_time_t)GetTickCount();
}

/* TLS runs on the main thread only, so the C library's buffer is safe. */
struct tm *mbedtls_platform_gmtime_r(const mbedtls_time_t *tt,
                                     struct tm *tm_buf) {
  const struct tm *utc = gmtime(tt);
  if (utc == NULL) {
    return NULL;
  }
  *tm_buf = *utc;
  return tm_buf;
}

static uint32_t pm_timer(void) {
  uint32_t v;
  __asm__ volatile("inl %%dx, %0" : "=a"(v) : "d"(PM_TIMER_PORT));
  return v & UINT32_C(0xFFFFFF);
}

/* CPU cycles over a fixed span of the ACPI timer. The timer sits in the south
 * bridge behind a bus shared with every DMA device, so when each read lands
 * varies from sample to sample. */
static bool timer_sample(uint32_t *out) {
  const uint64_t begin = __builtin_ia32_rdtsc();
  const uint32_t start = pm_timer();
  while (((pm_timer() - start) & UINT32_C(0xFFFFFF)) < PM_TICKS) {
    if (__builtin_ia32_rdtsc() - begin > PM_TIMEOUT_CYCLES) {
      return false;
    }
  }
  *out = (uint32_t)(__builtin_ia32_rdtsc() - begin);
  return true;
}

/* The Xbox has no random generator nxdk can reach, so seed from clock jitter
 * and fail closed when it looks stuck. The MAC address and wall clock only
 * make consoles differ: they are observable and count for nothing. */
int mbedtls_hardware_poll(void *data, unsigned char *out, size_t len,
                          size_t *out_len) {
  (void)data;
  *out_len = 0;
  uint8_t digest[32];
  mbedtls_sha256_context hash;
  mbedtls_sha256_init(&hash);
  int rc = mbedtls_sha256_starts(&hash, 0);
  const time_t wall = time(NULL);
  if (rc == 0) {
    rc = mbedtls_sha256_update(&hash, (const uint8_t *)&wall, sizeof(wall));
  }
  if (rc == 0 && g_pnetif != NULL) {
    rc = mbedtls_sha256_update(&hash, g_pnetif->hwaddr, g_pnetif->hwaddr_len);
  }
  MpxDcJitter health = {0};
  bool ok = true;
  for (int i = 0; ok && rc == 0 && i < MPX_DC_JITTER_SAMPLES; ++i) {
    uint32_t sample;
    ok = timer_sample(&sample) && mpx_dc_jitter_add(&health, sample);
    if (ok) {
      rc = mbedtls_sha256_update(&hash, (const uint8_t *)&sample,
                                 sizeof(sample));
    }
  }
  if (rc == 0) {
    rc = mbedtls_sha256_finish(&hash, digest);
  }
  mbedtls_sha256_free(&hash);
  if (rc != 0 || !ok) {
    return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
  }
  *out_len = len < sizeof(digest) ? len : sizeof(digest);
  memcpy(out, digest, *out_len);
  mbedtls_platform_zeroize(digest, sizeof(digest));
  return 0;
}

static MpxStatus tls_random(uint8_t *out, size_t len) {
  return psa_generate_random(out, len) == PSA_SUCCESS ? MPX_OK : MPX_ERR_IO;
}

#ifdef MPX_XBOX_EXTRA_CA_HEADER
/* Emulator builds only: one more root, as a PEM string literal. */
static const unsigned char g_extra_ca[] =
#include MPX_XBOX_EXTRA_CA_HEADER
    ;
#endif

MpxStatus mpx_xbox_tls_init(MpxSockNetContext *net) {
  MpxStatus st = mpx_tls_mbedtls_init(&g_tls, NULL, 0u, &g_tls_ops);
#ifdef MPX_XBOX_EXTRA_CA_HEADER
  if (st == MPX_OK && mbedtls_x509_crt_parse(&g_tls.ca, g_extra_ca,
                                             sizeof(g_extra_ca)) != 0) {
    mpx_tls_mbedtls_free(&g_tls);
    st = MPX_ERR_PARSE;
  }
#endif
  if (st != MPX_OK) {
    return st;
  }
  net->tls_ops = &g_tls_ops;
  net->random_bytes = tls_random;
  return MPX_OK;
}

void mpx_xbox_tls_shutdown(void) { mpx_tls_mbedtls_free(&g_tls); }
