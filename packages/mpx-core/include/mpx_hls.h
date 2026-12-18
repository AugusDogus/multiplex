#ifndef MPX_HLS_H
#define MPX_HLS_H

#include "mpx_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Zero-Malloc HLS M3U8 Parser & Bounded Segment Ring (waitForSegments=1)
 * ============================================================================ */

enum {
  MPX_HLS_MAX_SEGMENTS = 64,
  MPX_HLS_MAX_VARIANTS = 8,
  MPX_HLS_URI_MAX = 512,
  MPX_HLS_CODECS_MAX = 64
};

typedef struct MpxHlsVariant {
  uint32_t bandwidth;
  uint16_t width;
  uint16_t height;
  char codecs[MPX_HLS_CODECS_MAX];
  char uri[MPX_HLS_URI_MAX];
} MpxHlsVariant;

typedef struct MpxHlsMaster {
  MpxHlsVariant variants[MPX_HLS_MAX_VARIANTS];
  size_t variant_count;
} MpxHlsMaster;

typedef struct MpxHlsSegment {
  uint64_t media_sequence;
  uint32_t duration_ms;
  bool discontinuity;
  bool fetched;
  char uri[MPX_HLS_URI_MAX];
} MpxHlsSegment;

typedef struct MpxHlsSegmentRing {
  MpxHlsSegment items[MPX_HLS_MAX_SEGMENTS];
  size_t head;
  size_t count;
  uint64_t window_start_seq;
  uint64_t highest_seen_seq;
  bool has_seen_seq;
  uint32_t target_duration_ms;
  bool endlist;
  bool is_vod;
  char init_map_uri[MPX_HLS_URI_MAX];
} MpxHlsSegmentRing;

/* Enforces Plex universal transcoder query parameter `waitForSegments=1`. */
MpxStatus mpx_hls_validate_plex_url(const char *url);

/* Builds a Plex HLS start.m3u8 URL guaranteed to include `waitForSegments=1`. */
MpxStatus mpx_hls_build_plex_start_url(const char *server_base_url,
                                       const char *rating_key,
                                       const char *session_id,
                                       const char *plex_token,
                                       uint32_t max_bitrate_kbps,
                                       uint16_t max_w, uint16_t max_h,
                                       char *out_url, size_t out_cap);

/* Resolves an absolute, root-relative, or relative HLS URI without malloc. */
MpxStatus mpx_hls_resolve_uri(const char *base_url, const char *rel_uri,
                              char *out_url, size_t out_cap);

/* Parses an HLS Master M3U8 playlist into bounded variant slots. */
MpxStatus mpx_hls_parse_master(const char *m3u8, size_t len,
                               const char *base_url, MpxHlsMaster *out_master);

/* Picks the highest-quality variant within console bandwidth & height limits. */
const MpxHlsVariant *mpx_hls_select_variant(const MpxHlsMaster *master,
                                            uint32_t max_bandwidth,
                                            uint16_t max_height);

/* Initializes a bounded circular HLS segment ring. */
MpxStatus mpx_hls_ring_init(MpxHlsSegmentRing *ring);

/*
 * Sets the starting media sequence for VOD windowed parsing (clears queued
 * segments so re-parsing populates starting at start_seq without evicting it).
 */
MpxStatus mpx_hls_ring_set_window(MpxHlsSegmentRing *ring, uint64_t start_seq);

/*
 * Parses an HLS Media M3U8 playlist and enqueues unseen segments in order.
 * Enforces `waitForSegments=1` on Plex universal `start.m3u8` URLs (not on
 * resolved variant media playlists such as `index.m3u8`).
 * For VOD playlists, preserves the requested `window_start_seq` window without
 * overwriting earlier segments; oldest-entry eviction is strictly for rolling
 * live playlists.
 */
MpxStatus mpx_hls_parse_media(MpxHlsSegmentRing *ring, const char *m3u8,
                              size_t len, const char *base_url,
                              size_t *out_added);

const MpxHlsSegment *mpx_hls_ring_peek(const MpxHlsSegmentRing *ring,
                                       size_t offset);

MpxStatus mpx_hls_ring_pop(MpxHlsSegmentRing *ring, MpxHlsSegment *out_seg);

uint32_t mpx_hls_ring_buffer_health_ms(const MpxHlsSegmentRing *ring);

#ifdef __cplusplus
}
#endif

#endif /* MPX_HLS_H */
