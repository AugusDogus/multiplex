#include "mpx_app.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static size_t written(int n, char *out, size_t cap) {
  if (n < 0) {
    out[0] = '\0';
    return 0u;
  }
  return (size_t)n < cap ? (size_t)n : cap - 1u;
}

size_t mpx_format_episode_code(uint32_t season, uint32_t episode, char *out,
                               size_t cap) {
  if (out == NULL || cap == 0u)
    return 0u;
  return written(snprintf(out, cap, "S%" PRIu32 " \xC2\xB7 E%" PRIu32, season,
                          episode),
                 out, cap);
}

size_t mpx_format_duration(uint64_t duration_ms, char *out, size_t cap) {
  if (out == NULL || cap == 0u)
    return 0u;
  uint64_t total = duration_ms == 0u ? 0u : (duration_ms - 1u) / 60000u + 1u;
  uint64_t hours = total / 60u, mins = total % 60u;
  int n = hours == 0u  ? snprintf(out, cap, "%" PRIu64 "m", mins)
          : mins == 0u ? snprintf(out, cap, "%" PRIu64 "h", hours)
                       : snprintf(out, cap, "%" PRIu64 "h %" PRIu64 "m", hours,
                                  mins);
  return written(n, out, cap);
}

size_t mpx_format_remaining_time(uint64_t duration_ms, uint64_t view_offset_ms,
                                 char *out, size_t cap) {
  if (out == NULL || cap == 0u)
    return 0u;
  char left[32];
  (void)mpx_format_duration(
      duration_ms > view_offset_ms ? duration_ms - view_offset_ms : 0u, left,
      sizeof(left));
  return written(snprintf(out, cap, "%s left", left), out, cap);
}

size_t mpx_format_item_count(size_t count, char *out, size_t cap) {
  if (out == NULL || cap == 0u)
    return 0u;
  return written(snprintf(out, cap, "%lu %s", (unsigned long)count,
                          count == 1u ? "item" : "items"),
                 out, cap);
}

size_t mpx_format_clock(uint64_t ms, char *out, size_t cap) {
  if (out == NULL || cap == 0u)
    return 0u;
  uint64_t s = ms / 1000u, h = s / 3600u, m = s / 60u % 60u;
  int n = h > 0u ? snprintf(out, cap, "%" PRIu64 ":%02" PRIu64 ":%02" PRIu64, h,
                            m, s % 60u)
                 : snprintf(out, cap, "%" PRIu64 ":%02" PRIu64, m, s % 60u);
  return written(n, out, cap);
}

size_t mpx_format_time(uint32_t unix_s, int32_t offset_min, char *out,
                       size_t cap) {
  if (out == NULL || cap == 0u)
    return 0u;
  int64_t minutes = ((int64_t)unix_s / 60 + offset_min) % 1440;
  if (minutes < 0)
    minutes += 1440;
  int hour = (int)(minutes / 60), minute = (int)(minutes % 60);
  return written(snprintf(out, cap, "%d:%02d %s",
                          hour % 12 == 0 ? 12 : hour % 12, minute,
                          hour < 12 ? "AM" : "PM"),
                 out, cap);
}

void mpx_copy_text(char *dst, size_t cap, const char *src) {
  if (dst == NULL || cap == 0u)
    return;
  size_t n = src != NULL ? strlen(src) : 0u;
  if (n >= cap)
    n = cap - 1u;
  if (n > 0u && src != dst)
    memmove(dst, src, n);
  dst[n] = '\0';
  /* Drop a character the copy, or an earlier reader, cut in half. */
  size_t start = n;
  while (start > 0u && ((unsigned char)dst[start - 1u] & 0xC0u) == 0x80u)
    --start;
  if (start == 0u)
    return;
  unsigned char lead = (unsigned char)dst[start - 1u];
  size_t need = lead >= 0xF0u ? 4u : lead >= 0xE0u ? 3u : lead >= 0xC0u ? 2u : 1u;
  if (need > 1u && n - (start - 1u) < need)
    dst[start - 1u] = '\0';
}

void mpx_join_text(char *dst, size_t cap, const char *segment) {
  static const char sep[] = " \xC2\xB7 ";
  if (dst == NULL || cap == 0u || segment == NULL || segment[0] == '\0')
    return;
  size_t len = strlen(dst);
  if (len > 0u) {
    if (len + sizeof(sep) >= cap)
      return;
    memcpy(dst + len, sep, sizeof(sep));
    len += sizeof(sep) - 1u;
  }
  mpx_copy_text(dst + len, cap - len, segment);
}
