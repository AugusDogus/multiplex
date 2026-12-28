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
  /* EXT-X-START, or 0. */
  uint32_t start_offset_ms;
  /* Set before parsing a VOD playlist: whole segments up to here are passed
   * over without taking a slot, and counted in skipped_ms. */
  uint64_t skip_ms, skipped_ms;
  /* With resume_ms set, EXT-X-START says how much of it lies inside this
   * playlist, and skip_ms follows from it. */
  uint64_t resume_ms;
  /* What the last playlist listed: its first and one past its last sequence
   * number, how long that is, and how much of it is new since the one before. */
  uint64_t listed_from, listed_to, listed_ms, newer_ms;
  /* Set for a live playlist that is entered part way: skip_ms applies, and
   * the oldest segments stay when the ring is full. */
  bool from_oldest;
  char init_map_uri[MPX_HLS_URI_MAX];
} MpxHlsSegmentRing;

/* Enforces Plex universal transcoder query parameter `waitForSegments=1`. */
MpxStatus mpx_hls_validate_plex_url(const char *url);

/* Builds a Plex HLS start.m3u8 URL guaranteed to include `waitForSegments=1`. */
/* The universal transcoder's playlist for anything PMS serves at path: a
 * library item, or a tuned /livetv/sessions/<uuid>. */
MpxStatus mpx_hls_build_plex_url(const char *server_base_url, const char *path,
                                 const char *session_id, const char *plex_token,
                                 uint32_t max_bitrate_kbps, uint16_t max_w,
                                 uint16_t max_h, bool burn_subtitles,
                                 char *out_url, size_t out_cap);
/* The sound of a track, with no picture in the stream. */
MpxStatus mpx_hls_build_music_url(const char *server_base_url, const char *path,
                                  const char *session_id,
                                  const char *plex_token, uint32_t kbps,
                                  char *out_url, size_t out_cap);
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

/* What a part of a playlist held, in bytes from its beginning. */
typedef struct MpxHlsPart {
  size_t used;      /* Up to the first entry that was not taken. */
  size_t entry_at;  /* Where its first entry is, */
  uint32_t entry_ms; /* how long that lasts, */
  size_t entry_len; /* and its bytes. 0 without one. */
  uint64_t number;  /* Its name, such as 00412.ts, if that is one. */
  bool even;        /* The entry after it is as long and has the next number. */
} MpxHlsPart;

/* Takes whole entries from a part of a VOD playlist, until the ring is full. */
MpxStatus mpx_hls_parse_part(MpxHlsSegmentRing *ring, const char *text,
                             size_t len, const char *base_url,
                             MpxHlsPart *out);

const MpxHlsSegment *mpx_hls_ring_peek(const MpxHlsSegmentRing *ring,
                                       size_t offset);

MpxStatus mpx_hls_ring_pop(MpxHlsSegmentRing *ring, MpxHlsSegment *out_seg);

uint32_t mpx_hls_ring_buffer_health_ms(const MpxHlsSegmentRing *ring);

#ifdef __cplusplus
}
#endif

#endif /* MPX_HLS_H */
