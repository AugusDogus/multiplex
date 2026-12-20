#include "gx_tls.h"
#include "gx_ca_bundle.h"
#include "mpx_tls_mbedtls.h"
#include <gccore.h>
#include <mbedtls/sha256.h>
#include <network.h>
#include <ogc/lwp_watchdog.h>
#include <string.h>

static MpxMbedTlsContext g_tls;
static MpxTlsOps g_tls_ops;

/* The shared GX adapter supplies mbedtls_ms_time() and personalizes CTR_DRBG
 * with the MAC and wall clock. Collect timing variation across independent
 * VI scanlines and the CPU timebase. Fail closed on a stuck jitter source. */
static int gx_entropy(void *ctx, unsigned char *out, size_t len, size_t *used) {
  (void)ctx;
  *used = 0;
  uint8_t mac[6], digest[32];
  if (net_get_mac_address(mac) < 0)
    return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
  uint64_t rtc = SYS_Time();
  mbedtls_sha256_context hash;
  mbedtls_sha256_init(&hash);
  int rc = mbedtls_sha256_starts(&hash, 0);
  if (!rc)
    rc = mbedtls_sha256_update(&hash, mac, sizeof(mac));
  if (!rc)
    rc = mbedtls_sha256_update(&hash, (const uint8_t *)&rtc, sizeof(rtc));
  uint32_t last = 0, changes = 0;
  for (unsigned i = 0; i < 512 && !rc; i++) {
    uint32_t line = VIDEO_GetCurrentLine(), start = gettick();
    while (VIDEO_GetCurrentLine() == line) {
      if (ticks_to_millisecs(gettick() - start) > 2) {
        rc = MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
        break;
      }
    }
    uint32_t elapsed = gettick() - start;
    changes += elapsed != last;
    last = elapsed;
    if (!rc)
      rc = mbedtls_sha256_update(&hash, (const uint8_t *)&elapsed,
                                 sizeof(elapsed));
  }
  if (!rc)
    rc = mbedtls_sha256_finish(&hash, digest);
  mbedtls_sha256_free(&hash);
  if (rc || changes < 32)
    return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
  *used = len < sizeof(digest) ? len : sizeof(digest);
  memcpy(out, digest, *used);
  return 0;
}

static MpxStatus gx_random(uint8_t *out, size_t len) {
  return mbedtls_ctr_drbg_random(&g_tls.drbg, out, len) == 0 ? MPX_OK
                                                             : MPX_ERR_IO;
}

#if defined(__GAMECUBE__)
/* libbba has no gethostbyname. Use the local gateway's recursive DNS
 * service. TLS still authenticates the original hostname on every dial. */
static struct sockaddr_in dns;

static size_t skip_name(const uint8_t *p, size_t n, size_t i) {
  while (i < n) {
    uint8_t count = p[i++];
    if (!count)
      return i;
    if ((count & 0xc0) == 0xc0)
      return i + 1;
    if (count > 63)
      break;
    i += count;
  }
  return n;
}

static MpxStatus gx_resolve(const char *host, uint8_t out[4]) {
  if (!dns.sin_addr.s_addr)
    return MPX_ERR_NOT_FOUND;
  uint8_t query[12 + 255 + 4] = {[2] = 1, [5] = 1};
  if (gx_random(query, 2) != MPX_OK)
    return MPX_ERR_IO;
  size_t size = 12;
  while (*host) {
    size_t n = strcspn(host, ".");
    if (!n || n > 63 || size + n + 6 > sizeof(query))
      return MPX_ERR_PARSE;
    query[size++] = n;
    memcpy(query + size, host, n);
    size += n;
    host += n;
    if (*host)
      host++;
  }
  query[size + 2] = query[size + 4] = 1;
  size += 5;
  int fd = net_socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0)
    return MPX_ERR_IO;
  uint8_t reply[512];
  int received = -1;
  if (fd < FD_SETSIZE &&
      net_connect(fd, (struct sockaddr *)&dns, sizeof(dns)) == 0 &&
      net_send(fd, query, size, 0) == (int)size) {
    struct timeval timeout = {.tv_sec = 2};
    fd_set read;
    FD_ZERO(&read);
    FD_SET(fd, &read);
    received = net_select(fd + 1, &read, NULL, NULL, &timeout);
    if (received > 0)
      received = net_recv(fd, reply, sizeof(reply), 0);
  }
  net_close(fd);
  if (received <= 0)
    return received ? MPX_ERR_IO : MPX_ERR_TIMEOUT;
  size_t n = received;
  if (n < size || memcmp(query, reply, 2) || (reply[2] & 0xfa) != 0x80 ||
      (reply[3] & 15) || memcmp(query + 4, reply + 4, 2) ||
      memcmp(query + 12, reply + 12, size - 12))
    return MPX_ERR_NOT_FOUND;
  unsigned answers = (reply[6] << 8) | reply[7];
  for (unsigned a = 0; a < answers; a++) {
    size = skip_name(reply, n, size);
    if (size + 10 > n)
      return MPX_ERR_PARSE;
    const uint8_t *rr = reply + size;
    size_t length = (rr[8] << 8) | rr[9];
    size += 10 + length;
    if (size > n)
      return MPX_ERR_PARSE;
    if (!memcmp(rr, "\0\1\0\1", 4) && length == 4) {
      memcpy(out, rr + 10, 4);
      return MPX_OK;
    }
  }
  return MPX_ERR_NOT_FOUND;
}
#endif

MpxStatus mpx_gx_tls_init(MpxGxContext *gx) {
  MpxStatus st =
      mpx_tls_mbedtls_init_gx(&g_tls, NULL, 0, &g_tls_ops, gx_entropy, NULL);
  if (st != MPX_OK)
    return st;
#ifdef MPX_GX_EXTRA_CA_PEM_HEADER
  if (mbedtls_x509_crt_parse(&g_tls.ca, gx_extra_ca_pem,
                             sizeof(gx_extra_ca_pem))) {
    mpx_tls_mbedtls_free(&g_tls);
    return MPX_ERR_PARSE;
  }
#endif
  gx->net_ctx.tls_ops = &g_tls_ops;
  gx->net_ctx.random_bytes = gx_random;
#if defined(__GAMECUBE__)
  dns.sin_family = AF_INET;
  dns.sin_len = sizeof(dns);
  dns.sin_port = htons(53);
  if (mpx_parse_ipv4(gx->gateway_ip, (uint8_t *)&dns.sin_addr) == MPX_OK)
    gx->net_ctx.resolve_ipv4 = gx_resolve;
#endif
  return MPX_OK;
}
