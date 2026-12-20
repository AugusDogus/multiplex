#include "mpx_ws.h"
#include <stdio.h>
#include <string.h>

static const char alphabet[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void base64(const uint8_t *src, size_t n, char *out) {
  for (size_t i = 0; i < n; i += 3) {
    uint32_t v = (uint32_t)src[i] << 16;
    if (i + 1 < n)
      v |= (uint32_t)src[i + 1] << 8;
    if (i + 2 < n)
      v |= src[i + 2];
    *out++ = alphabet[v >> 18];
    *out++ = alphabet[(v >> 12) & 63];
    *out++ = i + 1 < n ? alphabet[(v >> 6) & 63] : '=';
    *out++ = i + 2 < n ? alphabet[v & 63] : '=';
  }
  *out = 0;
}

MpxStatus mpx_ws_client_key(const uint8_t nonce[16], char out_key[25]) {
  if (!nonce || !out_key)
    return MPX_ERR_INVALID_ARG;
  base64(nonce, 16, out_key);
  return MPX_OK;
}

static uint32_t rol(uint32_t v, unsigned n) {
  return (v << n) | (v >> (32 - n));
}

static uint8_t byte_at(uint32_t word, size_t i) {
  return (uint8_t)(word >> (24 - 8 * (i % 4)));
}

static void sha1_block(uint32_t h[5], const uint8_t *block) {
  uint32_t w[80] = {0};
  for (size_t i = 0; i < 64; i++)
    w[i / 4] = (w[i / 4] << 8) | block[i];
  for (size_t i = 16; i < 80; i++)
    w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
  uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
  for (size_t i = 0; i < 80; i++) {
    uint32_t f;
    if (i < 20)
      f = ((b & c) | (~b & d)) + 0x5a827999u;
    else if (i < 40)
      f = (b ^ c ^ d) + 0x6ed9eba1u;
    else if (i < 60)
      f = ((b & c) | (b & d) | (c & d)) + 0x8f1bbcdcu;
    else
      f = (b ^ c ^ d) + 0xca62c1d6u;
    uint32_t next = rol(a, 5) + f + e + w[i];
    e = d;
    d = c;
    c = rol(b, 30);
    b = a;
    a = next;
  }
  h[0] += a;
  h[1] += b;
  h[2] += c;
  h[3] += d;
  h[4] += e;
}

static bool valid_key(const char *key) {
  return key && strlen(key) == 24 && strspn(key, alphabet) == 22 &&
         !strcmp(key + 22, "==");
}

MpxStatus mpx_ws_compute_accept(const char *key, char *out, size_t cap) {
  if (!valid_key(key) || !out)
    return MPX_ERR_INVALID_ARG;
  if (cap < 29)
    return MPX_ERR_BUFFER_TOO_SMALL;
  /* The RFC 6455 nonce and GUID always occupy 60 bytes before SHA-1 padding. */
  uint8_t padded[128] = {0}, digest[20];
  memcpy(padded, key, 24);
  memcpy(padded + 24, "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", 36);
  padded[60] = 0x80;
  padded[126] = 1;
  padded[127] = 0xe0;
  uint32_t h[] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u,
                  0xc3d2e1f0u};
  sha1_block(h, padded);
  sha1_block(h, padded + 64);
  for (size_t i = 0; i < 20; i++)
    digest[i] = byte_at(h[i / 4], i);
  base64(digest, 20, out);
  return MPX_OK;
}

MpxStatus mpx_ws_build_handshake(const char *host, uint16_t port,
                                 const char *path, const char *key, char *out,
                                 size_t cap, size_t *len) {
  if (!host || !*host || !port || !path || *path != '/' || !valid_key(key) ||
      !out || !len || strpbrk(host, " \r\n\t/") || strpbrk(path, " \r\n\t"))
    return MPX_ERR_INVALID_ARG;
  int n = snprintf(out, cap,
                   "GET %s HTTP/1.1\r\nHost: %s:%u\r\nUpgrade: websocket\r\n"
                   "Connection: Upgrade\r\nSec-WebSocket-Version: "
                   "13\r\nSec-WebSocket-Key: %s\r\n\r\n",
                   path, host, (unsigned)port, key);
  if (n < 0 || (size_t)n >= cap)
    return MPX_ERR_BUFFER_TOO_SMALL;
  *len = (size_t)n;
  return MPX_OK;
}

static bool equal_ci(const char *s, size_t n, const char *lower) {
  if (n != strlen(lower))
    return false;
  for (size_t i = 0; i < n; i++) {
    char ch = s[i];
    if (ch >= 'A' && ch <= 'Z')
      ch = (char)(ch + 32);
    if (ch != lower[i])
      return false;
  }
  return true;
}

static bool has_token(const char *p, const char *end, const char *token) {
  while (p < end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == ','))
      p++;
    const char *start = p;
    while (p < end && *p != ',')
      p++;
    const char *last = p;
    while (last > start && (last[-1] == ' ' || last[-1] == '\t'))
      last--;
    if (equal_ci(start, (size_t)(last - start), token))
      return true;
  }
  return false;
}

MpxStatus mpx_ws_verify_handshake(const uint8_t *resp, size_t len,
                                  const char *key, size_t *used) {
  char accept[29];
  if (!resp || !used ||
      mpx_ws_compute_accept(key, accept, sizeof(accept)) != MPX_OK)
    return MPX_ERR_INVALID_ARG;
  *used = 0;
  const char *s = (const char *)resp, *p = s, *end = s + len;
  bool upgrade = false, connection = false, accepted = false;
  while (p < end) {
    const char *nl = memchr(p, '\n', (size_t)(end - p));
    if (!nl)
      return MPX_ERR_INCOMPLETE;
    if (nl == p || nl[-1] != '\r')
      return MPX_ERR_PROTOCOL;
    const char *e = nl - 1;
    if (p == s) {
      if (e - p < 12 || memcmp(p, "HTTP/1.1 101", 12) ||
          (e - p > 12 && p[12] != ' '))
        return MPX_ERR_PROTOCOL;
    } else if (e == p) {
      if (!upgrade || !connection || !accepted)
        return MPX_ERR_PROTOCOL;
      *used = (size_t)(nl + 1 - s);
      return MPX_OK;
    } else {
      const char *colon = memchr(p, ':', (size_t)(e - p));
      if (!colon)
        return MPX_ERR_PROTOCOL;
      const char *v = colon + 1;
      while (v < e && (*v == ' ' || *v == '\t'))
        v++;
      while (e > v && (e[-1] == ' ' || e[-1] == '\t'))
        e--;
      size_t n = (size_t)(colon - p);
      if (equal_ci(p, n, "upgrade"))
        upgrade |= has_token(v, e, "websocket");
      if (equal_ci(p, n, "connection"))
        connection |= has_token(v, e, "upgrade");
      if (equal_ci(p, n, "sec-websocket-accept")) {
        if (accepted || e - v != 28 || memcmp(v, accept, 28))
          return MPX_ERR_PROTOCOL;
        accepted = true;
      }
    }
    p = nl + 1;
  }
  return MPX_ERR_INCOMPLETE;
}

static bool valid_frame(uint8_t op, bool fin, uint64_t n) {
  if (op <= 2)
    return n <= INT64_MAX;
  return op >= 8 && op <= 10 && fin && n <= 125 && !(op == 8 && n == 1);
}

MpxStatus mpx_ws_encode_frame(uint8_t op, bool masked, uint32_t mask,
                              const uint8_t *data, size_t n, uint8_t *out,
                              size_t cap, size_t *len) {
  if (!out || !len || (!data && n))
    return MPX_ERR_INVALID_ARG;
  if (!valid_frame(op, true, n))
    return MPX_ERR_PROTOCOL;
  size_t ext = n < 126 ? 0 : n <= 65535 ? 2 : 8;
  size_t header = 2 + ext + (masked ? 4 : 0);
  if (cap < header || n > cap - header)
    return MPX_ERR_BUFFER_TOO_SMALL;
  out[0] = 0x80 | op;
  out[1] = (uint8_t)((masked ? 128 : 0) | (ext == 0   ? n
                                           : ext == 2 ? 126
                                                      : 127));
  for (size_t i = 0; i < ext; i++)
    out[2 + i] = (uint8_t)((uint64_t)n >> (8 * (ext - 1 - i)));
  if (masked)
    for (size_t i = 0; i < 4; i++)
      out[2 + ext + i] = byte_at(mask, i);
  for (size_t i = 0; i < n; i++)
    out[header + i] = data[i] ^ (masked ? byte_at(mask, i) : 0);
  *len = header + n;
  return MPX_OK;
}

static MpxStatus decode_frame(bool from_client, const uint8_t *buf, size_t len,
                              MpxWsFrame *frame, uint8_t *out, size_t cap,
                              size_t *used) {
  if (!buf || !frame || !used)
    return MPX_ERR_INVALID_ARG;
  *used = 0;
  if (len < 2)
    return MPX_ERR_INCOMPLETE;
  uint8_t op = buf[0] & 15, code = buf[1] & 127;
  bool fin = (buf[0] & 128) != 0, masked = (buf[1] & 128) != 0;
  if (masked != from_client)
    return MPX_ERR_PROTOCOL;
  size_t ext = code == 126 ? 2 : code == 127 ? 8 : 0;
  size_t header = 2 + ext + (masked ? 4 : 0);
  if (len < header)
    return MPX_ERR_INCOMPLETE;
  uint64_t n = ext ? 0 : code;
  for (size_t i = 0; i < ext; i++)
    n = n << 8 | buf[2 + i];
  if ((buf[0] & 112) || !valid_frame(op, fin, n) || (ext == 2 && n < 126) ||
      (ext == 8 && n <= 65535))
    return MPX_ERR_PROTOCOL;
  if (n > len - header)
    return MPX_ERR_INCOMPLETE;
  if (n > cap)
    return MPX_ERR_BUFFER_TOO_SMALL;
  if (n && !out)
    return MPX_ERR_INVALID_ARG;
  uint32_t mask = 0;
  if (masked)
    for (size_t i = 0; i < 4; i++)
      mask = mask << 8 | buf[2 + ext + i];
  for (size_t i = 0; i < n; i++)
    out[i] = buf[header + i] ^ byte_at(mask, i);
  *frame = (MpxWsFrame){fin, masked, op, mask, (size_t)n};
  *used = header + (size_t)n;
  return MPX_OK;
}

MpxStatus mpx_ws_decode_frame(const uint8_t *buf, size_t buf_len,
                              MpxWsFrame *out_frame, uint8_t *payload_out,
                              size_t payload_cap, size_t *out_consumed) {
  return decode_frame(false, buf, buf_len, out_frame, payload_out, payload_cap,
                      out_consumed);
}

MpxStatus mpx_ws_decode_client_frame(const uint8_t *buf, size_t buf_len,
                                     MpxWsFrame *out_frame,
                                     uint8_t *payload_out, size_t payload_cap,
                                     size_t *out_consumed) {
  return decode_frame(true, buf, buf_len, out_frame, payload_out, payload_cap,
                      out_consumed);
}
