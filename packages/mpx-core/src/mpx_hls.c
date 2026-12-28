#include "mpx_hls.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* ============================================================================
 * Helpers (Zero Malloc)
 * ============================================================================
 */

static void copy_n_cstr(char *dst, size_t dst_cap, const char *src,
                        size_t src_len) {
  if (dst == NULL || dst_cap == 0u) {
    return;
  }
  size_t n = src_len < (dst_cap - 1u) ? src_len : (dst_cap - 1u);
  if (n > 0u) {
    memcpy(dst, src, n);
  }
  dst[n] = '\0';
}

static bool starts_with(const char *s, size_t len, const char *prefix) {
  size_t plen = strlen(prefix);
  return len >= plen && memcmp(s, prefix, plen) == 0;
}

static bool parse_u64_slice(const char *s, size_t len, uint64_t *out) {
  if (len == 0u) {
    return false;
  }
  uint64_t v = 0u;
  size_t i = 0u;
  while (i < len && s[i] >= '0' && s[i] <= '9') {
    uint64_t d = (uint64_t)(s[i] - '0');
    if (v > (UINT64_MAX - d) / 10u) {
      return false;
    }
    v = v * 10u + d;
    i++;
  }
  if (i == 0u) {
    return false;
  }
  *out = v;
  return true;
}

/* Parses floating seconds (e.g. "4.004" or "6") into integer milliseconds. */
static bool parse_seconds_to_ms(const char *s, size_t len, uint32_t *out_ms) {
  size_t i = 0u;
  while (i < len && (s[i] == ' ' || s[i] == '\t')) {
    i++;
  }
  if (i >= len || s[i] < '0' || s[i] > '9') {
    return false;
  }
  uint64_t whole = 0u;
  while (i < len && s[i] >= '0' && s[i] <= '9') {
    whole = whole * 10u + (uint64_t)(s[i] - '0');
    if (whole > 3600000u) {
      return false;
    }
    i++;
  }
  uint64_t frac_ms = 0u;
  if (i < len && s[i] == '.') {
    i++;
    uint64_t scale = 100u;
    while (i < len && s[i] >= '0' && s[i] <= '9') {
      if (scale > 0u) {
        frac_ms += (uint64_t)(s[i] - '0') * scale;
        scale /= 10u;
      }
      i++;
    }
  }
  uint64_t total = whole * 1000u + frac_ms;
  if (total > UINT32_MAX) {
    return false;
  }
  *out_ms = (uint32_t)total;
  return true;
}

static bool next_line(const char **p, const char *end, const char **line_start,
                      size_t *line_len) {
  if (*p >= end) {
    return false;
  }
  const char *s = *p;
  const char *nl = (const char *)memchr(s, '\n', (size_t)(end - s));
  const char *e = nl != NULL ? nl : end;
  *p = nl != NULL ? nl + 1 : end;
  while (e > s && (e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t')) {
    e--;
  }
  while (s < e && (*s == ' ' || *s == '\t')) {
    s++;
  }
  *line_start = s;
  *line_len = (size_t)(e - s);
  return true;
}

/* ============================================================================
 * Plex waitForSegments=1 Enforcement & URI Resolution
 * ============================================================================
 */

static bool is_plex_universal_start_url(const char *url) {
  if (url == NULL) {
    return false;
  }
  const char *end = url + strlen(url);
  const char *q = strchr(url, '?');
  if (q != NULL && q < end) {
    end = q;
  }
  const char *frag = strchr(url, '#');
  if (frag != NULL && frag < end) {
    end = frag;
  }
  const char *needle = "/transcode/universal/start.m3u8";
  size_t needle_len = strlen(needle);
  size_t path_len = (size_t)(end - url);
  if (path_len < needle_len) {
    return false;
  }
  return memcmp(url + path_len - needle_len, needle, needle_len) == 0;
}

MpxStatus mpx_hls_validate_plex_url(const char *url) {
  if (url == NULL || url[0] == '\0') {
    return MPX_ERR_INVALID_ARG;
  }
  const char *q = strchr(url, '?');
  if (q == NULL) {
    return MPX_ERR_PROTOCOL;
  }
  const char *p = q + 1;
  while (*p != '\0') {
    const char *amp = strchr(p, '&');
    size_t seg_len = amp != NULL ? (size_t)(amp - p) : strlen(p);
    if (seg_len == 17u && memcmp(p, "waitForSegments=1", 17) == 0) {
      return MPX_OK;
    }
    if (seg_len >= 16u && memcmp(p, "waitForSegments=", 16) == 0) {
      return MPX_ERR_PROTOCOL;
    }
    if (amp == NULL) {
      break;
    }
    p = amp + 1;
  }
  return MPX_ERR_PROTOCOL;
}

/* Percent-encodes the few characters a PMS path can hold beside unreserved
 * ones, so it survives as one query value. */
static bool encode_path(const char *path, char *out, size_t cap) {
  static const char hex[] = "0123456789ABCDEF";
  size_t n = 0u;
  for (; *path != '\0'; ++path) {
    unsigned char ch = (unsigned char)*path;
    bool plain = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
                 (ch >= '0' && ch <= '9') || strchr("-_.~", ch) != NULL;
    if (n + (plain ? 1u : 3u) >= cap) {
      return false;
    }
    if (plain) {
      out[n++] = (char)ch;
    } else {
      out[n++] = '%';
      out[n++] = hex[ch >> 4];
      out[n++] = hex[ch & 15u];
    }
  }
  out[n] = '\0';
  return true;
}

MpxStatus mpx_hls_build_plex_url(const char *server_base_url, const char *path,
                                 const char *session_id, const char *plex_token,
                                 uint32_t max_bitrate_kbps, uint16_t max_w,
                                 uint16_t max_h, bool burn_subtitles,
                                 char *out_url, size_t out_cap) {
  char encoded[288];
  if (server_base_url == NULL || path == NULL || session_id == NULL ||
      plex_token == NULL || out_url == NULL || out_cap == 0u ||
      !encode_path(path, encoded, sizeof(encoded))) {
    return MPX_ERR_INVALID_ARG;
  }
  size_t base_len = strlen(server_base_url);
  while (base_len > 0u && server_base_url[base_len - 1u] == '/') {
    base_len--;
  }
  /* Burned-in subtitles need new pictures, so the video cannot be copied. */
  int n = snprintf(
      out_url, out_cap,
      "%.*s/video/:/transcode/universal/start.m3u8?"
      "path=%s&protocol=hls&directPlay=0"
      "&directStream=%d&directStreamAudio=0&subtitles=%s&waitForSegments=1&maxVideoBitrate=%" PRIu32
      "&videoQuality=100&videoResolution=%ux%u&X-Plex-Platform=Web"
      "&X-Plex-Client-Identifier=%s&session=%s&X-Plex-Token=%s",
      (int)base_len, server_base_url, encoded, burn_subtitles ? 0 : 1,
      burn_subtitles ? "burn" : "none", max_bitrate_kbps, (unsigned int)max_w,
      (unsigned int)max_h, session_id, session_id, plex_token);
  if (n < 0 || (size_t)n >= out_cap) {
    return MPX_ERR_BUFFER_TOO_SMALL;
  }
  return mpx_hls_validate_plex_url(out_url);
}

MpxStatus mpx_hls_build_music_url(const char *server_base_url, const char *path,
                                  const char *session_id,
                                  const char *plex_token, uint32_t kbps,
                                  char *out_url, size_t out_cap) {
  char encoded[288];
  if (server_base_url == NULL || path == NULL || session_id == NULL ||
      plex_token == NULL || out_url == NULL || out_cap == 0u ||
      !encode_path(path, encoded, sizeof(encoded))) {
    return MPX_ERR_INVALID_ARG;
  }
  size_t base_len = strlen(server_base_url);
  while (base_len > 0u && server_base_url[base_len - 1u] == '/') {
    base_len--;
  }
  int n = snprintf(out_url, out_cap,
                   "%.*s/music/:/transcode/universal/start.m3u8?"
                   "path=%s&protocol=hls&directPlay=0&directStream=1"
                   "&directStreamAudio=0&waitForSegments=1&musicBitrate=%" PRIu32
                   "&X-Plex-Platform=Web&X-Plex-Client-Identifier=%s"
                   "&session=%s&X-Plex-Token=%s",
                   (int)base_len, server_base_url, encoded, kbps, session_id,
                   session_id, plex_token);
  if (n < 0 || (size_t)n >= out_cap) {
    return MPX_ERR_BUFFER_TOO_SMALL;
  }
  return mpx_hls_validate_plex_url(out_url);
}

MpxStatus mpx_hls_build_plex_start_url(
    const char *server_base_url, const char *rating_key, const char *session_id,
    const char *plex_token, uint32_t max_bitrate_kbps, uint16_t max_w,
    uint16_t max_h, char *out_url, size_t out_cap) {
  char path[96];
  if (rating_key == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  int n = snprintf(path, sizeof(path), "/library/metadata/%s", rating_key);
  if (n < 0 || (size_t)n >= sizeof(path)) {
    return MPX_ERR_BUFFER_TOO_SMALL;
  }
  return mpx_hls_build_plex_url(server_base_url, path, session_id, plex_token,
                                max_bitrate_kbps, max_w, max_h, false, out_url,
                                out_cap);
}

MpxStatus mpx_hls_resolve_uri(const char *base_url, const char *rel_uri,
                              char *out_url, size_t out_cap) {
  if (rel_uri == NULL || out_url == NULL || out_cap == 0u) {
    return MPX_ERR_INVALID_ARG;
  }
  size_t rel_len = strlen(rel_uri);
  if (starts_with(rel_uri, rel_len, "http://") ||
      starts_with(rel_uri, rel_len, "https://")) {
    if (rel_len + 1u > out_cap) {
      return MPX_ERR_BUFFER_TOO_SMALL;
    }
    memcpy(out_url, rel_uri, rel_len + 1u);
    return MPX_OK;
  }
  if (base_url == NULL || base_url[0] == '\0') {
    if (rel_len + 1u > out_cap) {
      return MPX_ERR_BUFFER_TOO_SMALL;
    }
    memcpy(out_url, rel_uri, rel_len + 1u);
    return MPX_OK;
  }

  /* Strip query/fragment from base_url */
  const char *base_end = base_url + strlen(base_url);
  const char *q = strchr(base_url, '?');
  if (q != NULL && q < base_end) {
    base_end = q;
  }

  if (rel_uri[0] == '/') {
    /* Keep scheme://host[:port] */
    const char *scheme = strstr(base_url, "://");
    const char *origin_end = base_end;
    if (scheme != NULL) {
      const char *slash = strchr(scheme + 3, '/');
      if (slash != NULL && slash < base_end) {
        origin_end = slash;
      }
    }
    size_t prefix_len = (size_t)(origin_end - base_url);
    if (prefix_len + rel_len + 1u > out_cap) {
      return MPX_ERR_BUFFER_TOO_SMALL;
    }
    memcpy(out_url, base_url, prefix_len);
    memcpy(out_url + prefix_len, rel_uri, rel_len + 1u);
    return MPX_OK;
  }

  /* Directory-relative: keep up to and including last '/' */
  const char *last_slash = base_end;
  while (last_slash > base_url && last_slash[-1] != '/') {
    last_slash--;
  }
  size_t dir_len = (size_t)(last_slash - base_url);
  if (dir_len + rel_len + 1u > out_cap) {
    return MPX_ERR_BUFFER_TOO_SMALL;
  }
  memcpy(out_url, base_url, dir_len);
  memcpy(out_url + dir_len, rel_uri, rel_len + 1u);
  return MPX_OK;
}

/* ============================================================================
 * Master Playlist Parser
 * ============================================================================
 */

static void parse_stream_inf_attrs(const char *attrs, size_t len,
                                   MpxHlsVariant *v) {
  const char *p = attrs;
  const char *end = attrs + len;
  while (p < end) {
    while (p < end && (*p == ',' || *p == ' ' || *p == '\t')) {
      p++;
    }
    const char *kstart = p;
    while (p < end && *p != '=' && *p != ',') {
      p++;
    }
    if (p >= end || *p != '=') {
      break;
    }
    size_t klen = (size_t)(p - kstart);
    p++; /* '=' */

    const char *vstart = p;
    const char *vend = p;
    if (p < end && *p == '"') {
      p++;
      vstart = p;
      while (p < end && *p != '"') {
        p++;
      }
      vend = p;
      if (p < end && *p == '"') {
        p++;
      }
    } else {
      while (p < end && *p != ',') {
        p++;
      }
      vend = p;
    }
    size_t vlen = (size_t)(vend - vstart);

    if (klen == 9u && memcmp(kstart, "BANDWIDTH", 9) == 0) {
      uint64_t bw = 0u;
      if (parse_u64_slice(vstart, vlen, &bw) && bw <= UINT32_MAX) {
        v->bandwidth = (uint32_t)bw;
      }
    } else if (klen == 10u && memcmp(kstart, "RESOLUTION", 10) == 0) {
      const char *x = (const char *)memchr(vstart, 'x', vlen);
      if (x != NULL) {
        uint64_t w = 0u;
        uint64_t h = 0u;
        if (parse_u64_slice(vstart, (size_t)(x - vstart), &w) &&
            parse_u64_slice(x + 1, (size_t)(vend - (x + 1)), &h) &&
            w <= UINT16_MAX && h <= UINT16_MAX) {
          v->width = (uint16_t)w;
          v->height = (uint16_t)h;
        }
      }
    } else if (klen == 6u && memcmp(kstart, "CODECS", 6) == 0) {
      copy_n_cstr(v->codecs, sizeof(v->codecs), vstart, vlen);
    }
  }
}

MpxStatus mpx_hls_parse_master(const char *m3u8, size_t len,
                               const char *base_url, MpxHlsMaster *out_master) {
  if (m3u8 == NULL || out_master == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  if (is_plex_universal_start_url(base_url)) {
    MpxStatus vst = mpx_hls_validate_plex_url(base_url);
    if (vst != MPX_OK) {
      return vst;
    }
  }
  memset(out_master, 0, sizeof(*out_master));

  const char *p = m3u8;
  const char *end = m3u8 + len;
  const char *line = NULL;
  size_t line_len = 0u;

  bool saw_header = false;
  bool pending_variant = false;
  MpxHlsVariant cur;
  memset(&cur, 0, sizeof(cur));

  while (next_line(&p, end, &line, &line_len)) {
    if (line_len == 0u) {
      continue;
    }
    if (!saw_header) {
      if (!starts_with(line, line_len, "#EXTM3U")) {
        return MPX_ERR_PARSE;
      }
      saw_header = true;
      continue;
    }
    if (starts_with(line, line_len, "#EXT-X-STREAM-INF:")) {
      memset(&cur, 0, sizeof(cur));
      parse_stream_inf_attrs(line + 18, line_len - 18u, &cur);
      pending_variant = true;
    } else if (line[0] == '#') {
      continue;
    } else if (pending_variant) {
      pending_variant = false;
      if (out_master->variant_count < MPX_HLS_MAX_VARIANTS) {
        char rel[MPX_HLS_URI_MAX];
        if (line_len + 1u > sizeof(rel)) {
          return MPX_ERR_BUFFER_TOO_SMALL;
        }
        copy_n_cstr(rel, sizeof(rel), line, line_len);
        MpxStatus st =
            mpx_hls_resolve_uri(base_url, rel, cur.uri, sizeof(cur.uri));
        if (st != MPX_OK) {
          return st;
        }
        out_master->variants[out_master->variant_count++] = cur;
      }
    }
  }

  return saw_header ? MPX_OK : MPX_ERR_PARSE;
}

const MpxHlsVariant *mpx_hls_select_variant(const MpxHlsMaster *master,
                                            uint32_t max_bandwidth,
                                            uint16_t max_height) {
  if (master == NULL || master->variant_count == 0u) {
    return NULL;
  }
  const MpxHlsVariant *best = NULL;
  const MpxHlsVariant *lowest = &master->variants[0];
  for (size_t i = 0; i < master->variant_count; ++i) {
    const MpxHlsVariant *v = &master->variants[i];
    if (v->bandwidth < lowest->bandwidth) {
      lowest = v;
    }
    bool fits_bw = max_bandwidth == 0u || v->bandwidth <= max_bandwidth;
    bool fits_h =
        max_height == 0u || v->height == 0u || v->height <= max_height;
    if (fits_bw && fits_h) {
      if (best == NULL || v->bandwidth > best->bandwidth) {
        best = v;
      }
    }
  }
  return best != NULL ? best : lowest;
}

/* ============================================================================
 * Media Playlist Parser & Bounded Segment Ring
 * ============================================================================
 */

MpxStatus mpx_hls_ring_init(MpxHlsSegmentRing *ring) {
  if (ring == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(ring, 0, sizeof(*ring));
  return MPX_OK;
}

MpxStatus mpx_hls_ring_set_window(MpxHlsSegmentRing *ring, uint64_t start_seq) {
  if (ring == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  ring->head = 0u;
  ring->count = 0u;
  ring->window_start_seq = start_seq;
  ring->highest_seen_seq = 0u;
  ring->has_seen_seq = false;
  return MPX_OK;
}

static MpxStatus extract_quoted_uri(const char *s, size_t len, char *out,
                                    size_t out_cap) {
  const char *p = s;
  const char *end = s + len;
  while (p + 5 <= end) {
    if (memcmp(p, "URI=\"", 5) == 0) {
      p += 5;
      const char *q = (const char *)memchr(p, '"', (size_t)(end - p));
      if (q == NULL) {
        return MPX_ERR_PARSE;
      }
      size_t ulen = (size_t)(q - p);
      if (ulen + 1u > out_cap) {
        return MPX_ERR_BUFFER_TOO_SMALL;
      }
      copy_n_cstr(out, out_cap, p, ulen);
      return MPX_OK;
    }
    p++;
  }
  return MPX_ERR_NOT_FOUND;
}

static void ring_push_segment(MpxHlsSegmentRing *ring,
                              const MpxHlsSegment *seg) {
  size_t idx = 0u;
  if (ring->count < MPX_HLS_MAX_SEGMENTS) {
    idx = (ring->head + ring->count) % MPX_HLS_MAX_SEGMENTS;
    ring->count += 1u;
  } else {
    /* Overwrite oldest segment strictly for rolling live playlists */
    idx = ring->head;
    ring->head = (ring->head + 1u) % MPX_HLS_MAX_SEGMENTS;
  }
  ring->items[idx] = *seg;
}

static bool prescan_playlist_is_vod(const char *m3u8, size_t len) {
  const char *p = m3u8;
  const char *end = m3u8 + len;
  const char *line = NULL;
  size_t line_len = 0u;
  while (next_line(&p, end, &line, &line_len)) {
    if (starts_with(line, line_len, "#EXT-X-ENDLIST")) {
      return true;
    }
    if (starts_with(line, line_len, "#EXT-X-PLAYLIST-TYPE:") &&
        starts_with(line + 21, line_len - 21u, "VOD")) {
      return true;
    }
  }
  return false;
}

MpxStatus mpx_hls_parse_media(MpxHlsSegmentRing *ring, const char *m3u8,
                              size_t len, const char *base_url,
                              size_t *out_added) {
  if (ring == NULL || m3u8 == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  /* Enforce waitForSegments=1 ONLY on Plex universal start.m3u8 URLs */
  if (is_plex_universal_start_url(base_url)) {
    MpxStatus vst = mpx_hls_validate_plex_url(base_url);
    if (vst != MPX_OK) {
      return vst;
    }
  }

  bool vod_mode =
      ring->is_vod || ring->endlist || prescan_playlist_is_vod(m3u8, len);
  const uint64_t listed_before = ring->listed_to;
  bool any_listed = false;
  ring->listed_ms = ring->newer_ms = 0u;

  const char *p = m3u8;
  const char *end = m3u8 + len;
  const char *line = NULL;
  size_t line_len = 0u;

  bool saw_header = false;
  uint64_t cur_seq = 0u;
  bool pending_extinf = false;
  uint32_t pending_dur_ms = 0u;
  bool pending_discontinuity = false;
  size_t added = 0u;

  while (next_line(&p, end, &line, &line_len)) {
    if (line_len == 0u) {
      continue;
    }
    if (!saw_header) {
      if (!starts_with(line, line_len, "#EXTM3U")) {
        return MPX_ERR_PARSE;
      }
      saw_header = true;
      continue;
    }

    if (starts_with(line, line_len, "#EXT-X-TARGETDURATION:")) {
      uint64_t secs = 0u;
      if (!parse_u64_slice(line + 22, line_len - 22u, &secs) || secs > 3600u) {
        return MPX_ERR_PARSE;
      }
      ring->target_duration_ms = (uint32_t)(secs * 1000u);
    } else if (starts_with(line, line_len, "#EXT-X-MEDIA-SEQUENCE:")) {
      uint64_t seq = 0u;
      if (!parse_u64_slice(line + 22, line_len - 22u, &seq)) {
        return MPX_ERR_PARSE;
      }
      cur_seq = seq;
    } else if (starts_with(line, line_len, "#EXT-X-START:TIME-OFFSET=")) {
      uint32_t offset_ms = 0u;
      if (parse_seconds_to_ms(line + 25, line_len - 25u, &offset_ms)) {
        ring->start_offset_ms = offset_ms;
        if (ring->resume_ms > 0u) {
          ring->skip_ms =
              offset_ms < ring->resume_ms ? offset_ms : ring->resume_ms;
        }
      }
    } else if (starts_with(line, line_len, "#EXT-X-PLAYLIST-TYPE:")) {
      if (starts_with(line + 21, line_len - 21u, "VOD")) {
        ring->is_vod = true;
        vod_mode = true;
      }
    } else if (starts_with(line, line_len, "#EXT-X-MAP:")) {
      char rel_map[MPX_HLS_URI_MAX];
      MpxStatus ust = extract_quoted_uri(line + 11, line_len - 11u, rel_map,
                                         sizeof(rel_map));
      if (ust == MPX_ERR_BUFFER_TOO_SMALL || ust == MPX_ERR_PARSE) {
        return ust;
      }
      if (ust == MPX_OK) {
        MpxStatus st = mpx_hls_resolve_uri(
            base_url, rel_map, ring->init_map_uri, sizeof(ring->init_map_uri));
        if (st != MPX_OK) {
          return st;
        }
      }
    } else if (starts_with(line, line_len, "#EXT-X-DISCONTINUITY")) {
      pending_discontinuity = true;
    } else if (starts_with(line, line_len, "#EXT-X-ENDLIST")) {
      ring->endlist = true;
      vod_mode = true;
    } else if (starts_with(line, line_len, "#EXTINF:")) {
      uint32_t dur_ms = 0u;
      if (!parse_seconds_to_ms(line + 8, line_len - 8u, &dur_ms)) {
        return MPX_ERR_PARSE;
      }
      pending_extinf = true;
      pending_dur_ms = dur_ms;
    } else if (line[0] == '#') {
      continue;
    } else if (pending_extinf) {
      pending_extinf = false;
      uint64_t seq = cur_seq++;
      if (!any_listed) {
        ring->listed_from = seq;
        any_listed = true;
      }
      ring->listed_to = seq + 1u;
      ring->listed_ms += pending_dur_ms;
      ring->newer_ms += seq >= listed_before ? pending_dur_ms : 0u;
      const bool hold = vod_mode || ring->from_oldest;
      bool before_window = vod_mode && seq < ring->window_start_seq;
      bool is_new = !before_window &&
                    (!ring->has_seen_seq || seq > ring->highest_seen_seq);
      if (is_new && hold && ring->count == 0u &&
          ring->skip_ms >= pending_dur_ms && pending_dur_ms > 0u) {
        ring->skip_ms -= pending_dur_ms;
        ring->skipped_ms += pending_dur_ms;
        ring->highest_seen_seq = seq;
        ring->has_seen_seq = true;
        pending_discontinuity = false;
        continue;
      }
      if (is_new) {
        if (hold && ring->count >= MPX_HLS_MAX_SEGMENTS) {
          /* Preserve the requested playback window; do not overwrite start */
          pending_discontinuity = false;
          continue;
        }
        MpxHlsSegment seg;
        memset(&seg, 0, sizeof(seg));
        seg.media_sequence = seq;
        seg.duration_ms = pending_dur_ms;
        seg.discontinuity = pending_discontinuity;
        seg.fetched = false;

        char rel[MPX_HLS_URI_MAX];
        if (line_len + 1u > sizeof(rel)) {
          return MPX_ERR_BUFFER_TOO_SMALL;
        }
        copy_n_cstr(rel, sizeof(rel), line, line_len);
        MpxStatus st =
            mpx_hls_resolve_uri(base_url, rel, seg.uri, sizeof(seg.uri));
        if (st != MPX_OK) {
          return st;
        }
        ring_push_segment(ring, &seg);
        ring->highest_seen_seq = seq;
        ring->has_seen_seq = true;
        added++;
      }
      pending_discontinuity = false;
    }
  }

  if (!saw_header) {
    return MPX_ERR_PARSE;
  }
  if (out_added != NULL) {
    *out_added = added;
  }
  return MPX_OK;
}

/* The number a file is named by, or UINT64_MAX. */
static uint64_t name_number(const char *uri, size_t len) {
  size_t from = len, end;
  while (from > 0u && uri[from - 1u] != '/') {
    from--;
  }
  for (end = from; end < len && uri[end] >= '0' && uri[end] <= '9'; ++end) {
  }
  uint64_t number;
  return end < len && uri[end] == '.' &&
                 parse_u64_slice(uri + from, end - from, &number)
             ? number
             : UINT64_MAX;
}

MpxStatus mpx_hls_parse_part(MpxHlsSegmentRing *ring, const char *text,
                             size_t len, const char *base_url,
                             MpxHlsPart *out) {
  if (ring == NULL || text == NULL || out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  *out = (MpxHlsPart){0};
  const char *p = text, *line = NULL;
  size_t line_len = 0u, entry_at = 0u, entries = 0u;
  uint32_t dur_ms = 0u;
  bool in_entry = false, discontinuity = false;
  while (ring->count < MPX_HLS_MAX_SEGMENTS && !ring->endlist) {
    const size_t at = (size_t)(p - text);
    /* The end of the part cuts a line anywhere. */
    if (memchr(p, '\n', len - at) == NULL ||
        !next_line(&p, text + len, &line, &line_len)) {
      break;
    }
    if (starts_with(line, line_len, "#EXTINF:")) {
      if (!parse_seconds_to_ms(line + 8, line_len - 8u, &dur_ms) ||
          dur_ms == 0u) {
        return MPX_ERR_PARSE;
      }
      in_entry = true;
      entry_at = at;
      continue;
    }
    if (starts_with(line, line_len, "#EXT-X-START:TIME-OFFSET=")) {
      (void)parse_seconds_to_ms(line + 25, line_len - 25u,
                                &ring->start_offset_ms);
    } else if (starts_with(line, line_len, "#EXT-X-DISCONTINUITY") &&
               line_len == 20u) {
      discontinuity = true;
    } else if (starts_with(line, line_len, "#EXT-X-ENDLIST")) {
      ring->endlist = true;
    }
    if (line_len == 0u || line[0] == '#' || !in_entry) {
      if (!in_entry) {
        out->used = (size_t)(p - text);
      }
      continue;
    }
    char rel[MPX_HLS_URI_MAX];
    if (line_len + 1u > sizeof(rel)) {
      return MPX_ERR_BUFFER_TOO_SMALL;
    }
    copy_n_cstr(rel, sizeof(rel), line, line_len);
    MpxHlsSegment seg;
    memset(&seg, 0, sizeof(seg));
    seg.media_sequence = ring->listed_to++;
    seg.duration_ms = dur_ms;
    seg.discontinuity = discontinuity;
    MpxStatus st = mpx_hls_resolve_uri(base_url, rel, seg.uri, sizeof(seg.uri));
    if (st != MPX_OK) {
      return st;
    }
    ring_push_segment(ring, &seg);
    in_entry = discontinuity = false;
    out->used = (size_t)(p - text);
    const size_t entry_len = out->used - entry_at;
    if (entries++ == 0u) {
      out->entry_at = entry_at;
      out->entry_len = entry_len;
      out->entry_ms = dur_ms;
      out->number = name_number(rel, strlen(rel));
    } else if (entries == 2u) {
      out->even = entry_len == out->entry_len && dur_ms == out->entry_ms &&
                  out->number != UINT64_MAX &&
                  name_number(rel, strlen(rel)) == out->number + 1u;
    }
  }
  return MPX_OK;
}

const MpxHlsSegment *mpx_hls_ring_peek(const MpxHlsSegmentRing *ring,
                                       size_t offset) {
  if (ring == NULL || offset >= ring->count) {
    return NULL;
  }
  size_t idx = (ring->head + offset) % MPX_HLS_MAX_SEGMENTS;
  return &ring->items[idx];
}

MpxStatus mpx_hls_ring_pop(MpxHlsSegmentRing *ring, MpxHlsSegment *out_seg) {
  if (ring == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  if (ring->count == 0u) {
    return MPX_ERR_NOT_FOUND;
  }
  if (out_seg != NULL) {
    *out_seg = ring->items[ring->head];
  }
  ring->head = (ring->head + 1u) % MPX_HLS_MAX_SEGMENTS;
  ring->count -= 1u;
  return MPX_OK;
}

uint32_t mpx_hls_ring_buffer_health_ms(const MpxHlsSegmentRing *ring) {
  if (ring == NULL) {
    return 0u;
  }
  uint64_t sum = 0u;
  for (size_t i = 0; i < ring->count; ++i) {
    size_t idx = (ring->head + i) % MPX_HLS_MAX_SEGMENTS;
    sum += ring->items[idx].duration_ms;
  }
  return sum > UINT32_MAX ? UINT32_MAX : (uint32_t)sum;
}
