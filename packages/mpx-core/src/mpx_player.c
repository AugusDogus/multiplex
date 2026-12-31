#include "mpx_player.h"
#include <stdio.h>
#include <string.h>

/* Resolved variant and segment URIs often omit Plex authentication. Never
 * forward the token to another origin, including a different port or scheme. */
static MpxStatus plex_headers(const char *source, const char *url,
                              char *headers, size_t cap) {
  headers[0] = 0;
  const char *scheme = strstr(source, "://");
  const char *path = scheme ? strchr(scheme + 3, '/') : NULL;
  if (!path || strncmp(source, url, (size_t)(path + 1 - source)))
    return MPX_OK;
  const char *token = strstr(path, "?X-Plex-Token=");
  if (!token)
    token = strstr(path, "&X-Plex-Token=");
  if (!token || strstr(url, "X-Plex-Token="))
    return MPX_OK;
  token += strlen("&X-Plex-Token=");
  size_t n = strcspn(token, "&");
  if (!n || n != strspn(token, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstu"
                               "vwxyz0123456789._~-"))
    return MPX_ERR_PROTOCOL;
  int len = snprintf(headers, cap, "X-Plex-Token: %.*s\r\n", (int)n, token);
  if (len < 0 || (size_t)len >= cap)
    return MPX_ERR_BUFFER_TOO_SMALL;
  return MPX_OK;
}

/* What consoles can play. Left to choose, a server sends the file's own AC-3,
 * or MP3 when it converts; every console decoder takes stereo AAC only. */
#define MPX_PLEX_MUSIC_PROFILE_HEADER                                          \
  "X-Plex-Client-Profile-Extra: add-transcode-target(type=musicProfile"        \
  "&context=streaming&protocol=hls&container=mpegts&audioCodec=aac"            \
  "&replace=true)+add-limitation(scope=audioCodec&scopeName=aac"               \
  "&type=upperBound&name=audio.channels&value=2)\r\n"
#define MPX_PLEX_PROFILE_HEADER                                                \
  "X-Plex-Client-Profile-Extra: add-transcode-target(type=videoProfile"        \
  "&context=streaming&protocol=hls&container=mpegts&videoCodec=h264"           \
  "&audioCodec=aac&replace=true)+add-limitation(scope=videoAudioCodec"         \
  "&scopeName=aac&type=upperBound&name=audio.channels&value=2)\r\n"

/* A real PMS judges the client by header as well as query, and refuses
 * platforms it does not know with 400. "Web" is always accepted. */
static MpxStatus transcode_headers(const char *source, const char *url,
                                   char *headers, size_t cap) {
  MpxStatus st = plex_headers(source, url, headers, cap);
  if (st != MPX_OK)
    return st;
  const char *session = strstr(url, "session=");
  int len = 0;
  if (session) {
    session += strlen("session=");
    len = (int)strcspn(session, "&");
  }
  size_t used = strlen(headers);
  int n = snprintf(headers + used, cap - used,
                   "Accept: application/json\r\n" MPX_PLEX_PLAYER_HEADERS
                   "%s%s%.*s%s",
                   strstr(url, "/music/:/") ? MPX_PLEX_MUSIC_PROFILE_HEADER
                                            : MPX_PLEX_PROFILE_HEADER,
                   len ? "X-Plex-Client-Identifier: " : "", len,
                   len ? session : "", len ? "\r\n" : "");
  return n < 0 || (size_t)n >= cap - used ? MPX_ERR_BUFFER_TOO_SMALL : MPX_OK;
}

/* Every request for the title goes through here or http_stream. */
static MpxStatus request(MpxMediaPlayer *p, const char *url, const char *headers,
                         MpxHttpResponse *response) {
  MpxStatus st = p->net.http_request(p->net.ctx, "GET", url, headers, NULL, 0,
                                     p->net_buf, p->net_buf_cap, response);
  p->silent = st == MPX_ERR_TIMEOUT;
  p->last_status = response->status_code;
  return st;
}

typedef enum BodyKind { PLAYLIST, DIRECT, TRANSPORT_STREAM } BodyKind;
enum {
  REOPEN_MS = 30000,
  /* The tracks of a segment start and end within this of each other. */
  SKEW_MS = 500
};
typedef struct MediaSink {
  MpxMediaPlayer *player;
  BodyKind kind;
  size_t received;
} MediaSink;

static MpxStatus consume(void *ctx, const uint8_t *data, size_t n) {
  MediaSink *sink = ctx;
  MpxMediaPlayer *p = sink->player;
  if (!n)
    return MPX_OK;
  if (!sink->received && sink->kind == DIRECT && data[0] == 0x47)
    sink->kind = TRANSPORT_STREAM;
  if (n > SIZE_MAX - sink->received)
    return MPX_ERR_CAPACITY;
  if (sink->kind != TRANSPORT_STREAM) {
    if (n > p->net_buf_cap - sink->received)
      return MPX_ERR_BUFFER_TOO_SMALL;
    if (data != p->net_buf + sink->received)
      memcpy(p->net_buf + sink->received, data, n);
  }
  sink->received += n;
  return sink->kind == TRANSPORT_STREAM ? mpx_ts_demuxer_feed(&p->ts, data, n)
                                        : MPX_OK;
}

static MpxStatus fetch(MpxMediaPlayer *p, const char *url, BodyKind kind) {
  bool is_plex_start = strstr(url, "/start.m3u8") != NULL;
  if (is_plex_start) {
    MpxStatus st = mpx_hls_validate_plex_url(url);
    if (st != MPX_OK)
      return st;
  }
  MpxHttpResponse response = {0};
  char headers[1024];
  MpxStatus st = is_plex_start
                     ? transcode_headers(p->url, url, headers, sizeof(headers))
                     : plex_headers(p->url, url, headers, sizeof(headers));
  if (st != MPX_OK)
    return st;
  MediaSink sink = {p, kind, 0};
  uint64_t prev_v_pes = p->ts.video_pes_count,
           prev_a_pes = p->ts.audio_pes_count;
  uint64_t prev_v_bytes = p->ts.video_bytes, prev_a_bytes = p->ts.audio_bytes;
  if (kind != PLAYLIST && p->net.http_stream) {
    st = p->net.http_stream(p->net.ctx, "GET", url, headers, NULL, 0, consume,
                            &sink, &response);
    p->silent = st == MPX_ERR_TIMEOUT;
    p->last_status = response.status_code;
  } else {
    st = request(p, url, headers, &response);
    if (st == MPX_OK &&
        (response.status_code == 200 || response.status_code == 206)) {
      if (response.body_len > p->net_buf_cap)
        return MPX_ERR_BUFFER_TOO_SMALL;
      st = consume(&sink, p->net_buf, response.body_len);
    }
  }
  if (response.status_code == 401)
    return MPX_ERR_UNAUTHORIZED;
  if (st != MPX_OK)
    return st;
  if (response.status_code == 404 || response.status_code == 410)
    return MPX_ERR_NOT_FOUND;
  if (response.status_code != 200 && response.status_code != 206)
    return MPX_ERR_PROTOCOL;
  if (sink.received != response.body_len)
    return MPX_ERR_INCOMPLETE;
  if (sink.kind == TRANSPORT_STREAM) {
    if (p->ts.used)
      return MPX_ERR_INCOMPLETE;
    /* A segment may continue a PES without starting another one. */
    if (p->ts.video_pes_count <= prev_v_pes &&
        p->ts.audio_pes_count <= prev_a_pes &&
        p->ts.video_bytes <= prev_v_bytes && p->ts.audio_bytes <= prev_a_bytes)
      return MPX_ERR_PARSE;
    p->segments_fetched++;
  } else if (!sink.received)
    return MPX_ERR_INCOMPLETE;
  p->media_len = sink.received;
  p->bytes_downloaded += sink.received;
  return MPX_OK;
}

/* A real PMS answers start.m3u8 with 400 until the same session has asked for
 * a decision with the same query, so ask right before every start, including
 * a restart whose offset changed. Only a 401 or a dead link is final here:
 * servers without the route answer 404 and start anyway. */
static MpxStatus ask_decision(MpxMediaPlayer *p, const char *url) {
  static const char start[] = "/transcode/universal/start.m3u8?";
  const char *at = strstr(url, start);
  if (!at)
    return MPX_OK;
  MpxStatus st = mpx_hls_validate_plex_url(url);
  if (st != MPX_OK)
    return st;
  char decision[MPX_HLS_URI_MAX + 32], headers[1024];
  int n = snprintf(decision, sizeof(decision),
                   "%.*s/transcode/universal/decision?hasMDE=1&%s",
                   (int)(at - url), url, at + sizeof(start) - 1);
  if (n < 0 || (size_t)n >= sizeof(decision))
    return MPX_ERR_BUFFER_TOO_SMALL;
  st = transcode_headers(p->url, url, headers, sizeof(headers));
  if (st != MPX_OK)
    return st;
  MpxHttpResponse response = {0};
  st = request(p, decision, headers, &response);
  if (response.status_code == 401)
    return MPX_ERR_UNAUTHORIZED;
  return st == MPX_ERR_BUFFER_TOO_SMALL ? MPX_OK : st;
}

/* Reads the list on from a byte. */
static MpxStatus list_part(MpxMediaPlayer *p, uint64_t from, MpxHlsPart *part) {
  /* More than the ring takes, and little enough to ask for every minute. */
  enum { PART_BYTES = 4096 };
  char headers[384];
  MpxStatus st = plex_headers(p->url, p->playlist_url, headers, sizeof(headers));
  if (st != MPX_OK)
    return st;
  const size_t used = strlen(headers);
  snprintf(headers + used, sizeof(headers) - used,
           "Range: bytes=%llu-%llu\r\n", (unsigned long long)from,
           (unsigned long long)from + PART_BYTES - 1u);
  MpxHttpResponse response = {0};
  st = request(p, p->playlist_url, headers, &response);
  if (response.status_code == 401)
    return MPX_ERR_UNAUTHORIZED;
  if (st != MPX_OK)
    return st;
  if (response.status_code == 404 || response.status_code == 410)
    return MPX_ERR_NOT_FOUND;
  *part = (MpxHlsPart){0};
  if (response.status_code == 416) {
    p->hls.endlist = true;
    return MPX_OK;
  }
  const char *text = (const char *)p->net_buf;
  size_t len = response.body_len;
  if (response.status_code == 200) {
    /* It sent all of it regardless. */
    const size_t skip = from < len ? (size_t)from : len;
    text += skip;
    len -= skip;
  } else if (response.status_code != 206) {
    return MPX_ERR_PROTOCOL;
  }
  st = mpx_hls_parse_part(&p->hls, text, len, p->playlist_url, part);
  if (st != MPX_OK)
    return st;
  p->bytes_downloaded += len;
  p->list.next = from + part->used;
  return part->used || p->hls.endlist ? MPX_OK : MPX_ERR_PROTOCOL;
}

static void list_restart(MpxMediaPlayer *p) {
  const uint32_t offset_ms = p->hls.start_offset_ms;
  mpx_hls_ring_init(&p->hls);
  p->hls.start_offset_ms = offset_ms;
  p->segment_end_ms = p->origin_ms;
  p->list.next = p->list.first;
}

/* Goes on from the entry that covers at, counted from the list's own zero, or
 * one a little before it. */
static MpxStatus list_go(MpxMediaPlayer *p, uint64_t at) {
  /* Names get longer at 100000, a little over a day in, so the first guess can be
   * off. Each correction is by a tenth of the last. */
  enum { GUESSES = 6, NEAR = 32 };
  list_restart(p);
  const uint64_t len = p->list.entry_len;
  if (!len || !at)
    return MPX_OK; /* next_segment reads on from there. */
  const uint64_t want = at / p->list.entry_ms;
  uint64_t from = p->list.first + want * len;
  for (int i = 0; i < GUESSES && from > p->list.first; ++i) {
    MpxHlsPart part;
    list_restart(p);
    MpxStatus st = list_part(p, from, &part);
    if (st != MPX_OK)
      return st;
    uint64_t back;
    if (!part.entry_len) {
      back = NEAR; /* Past the end. */
    } else if (part.number < p->list.number || part.number == UINT64_MAX) {
      break;
    } else {
      const uint64_t found = part.number - p->list.number;
      if (found <= want && want - found <= NEAR) {
        p->segment_end_ms += found * p->list.entry_ms;
        return MPX_OK;
      }
      if (found < want) {
        from += (want - found - 1) * len;
        continue;
      }
      back = found - want + 1;
    }
    from = from > p->list.first + back * len ? from - back * len : p->list.first;
  }
  list_restart(p);
  return MPX_OK;
}

static MpxStatus list_start(MpxMediaPlayer *p) {
  MpxHlsPart part;
  p->hls.start_offset_ms = 0;
  MpxStatus st = list_part(p, 0, &part);
  if (st != MPX_OK)
    return st;
  p->list.on = true;
  p->full_window = false;
  p->list.first = part.entry_at;
  p->list.entry_len = part.even ? part.entry_len : 0;
  p->list.entry_ms = part.entry_ms;
  p->list.number = part.number;
  /* As with a film: listed from its beginning, or from the offset on. */
  const uint64_t inside = p->hls.resume_ms < p->hls.start_offset_ms
                              ? p->hls.resume_ms
                              : p->hls.start_offset_ms;
  p->origin_ms = p->segment_end_ms = p->hls.resume_ms - inside;
  p->hls.resume_ms = 0;
  return inside ? list_go(p, inside) : MPX_OK;
}

static MpxStatus playlist(MpxMediaPlayer *p, bool first) {
  MpxHlsPart part;
  if (first)
    p->list.on = false;
  else if (p->list.on)
    return list_part(p, p->list.next, &part);
  MpxStatus st = first ? ask_decision(p, p->playlist_url) : MPX_OK;
  if (st != MPX_OK)
    return st;
  st = fetch(p, p->playlist_url, PLAYLIST);
  if (st != MPX_OK)
    return st;
  if (first) {
    MpxHlsMaster master;
    st = mpx_hls_parse_master((const char *)p->net_buf, p->media_len,
                              p->playlist_url, &master);
    if (st != MPX_OK)
      return st;
    const MpxHlsVariant *choice = mpx_hls_select_variant(&master, 0, 0);
    if (choice) {
      memcpy(p->playlist_url, choice->uri, sizeof(p->playlist_url));
      if (p->kind == MPX_MEDIA_MUSIC)
        return list_start(p);
      st = fetch(p, p->playlist_url, PLAYLIST);
      if (st != MPX_OK)
        return st;
    }
  }
  p->hls.skipped_ms = 0;
  if (p->kind == MPX_MEDIA_LIVE_TV && !first)
    p->hls.from_oldest = true;
  const uint64_t listed_to = p->hls.listed_to;
  st = mpx_hls_parse_media(&p->hls, (const char *)p->net_buf, p->media_len,
                           p->playlist_url, NULL);
  if (st != MPX_OK)
    return st;
  if (first) {
    /* A real PMS lists a resumed title from its beginning and says where to
     * start; others list it from the offset on. Either way the difference is
     * where the playlist's zero is. */
    uint64_t inside = p->hls.resume_ms < p->hls.start_offset_ms
                          ? p->hls.resume_ms
                          : p->hls.start_offset_ms;
    p->origin_ms = p->segment_end_ms = p->hls.resume_ms - inside;
    p->hls.resume_ms = 0;
  }
  if (p->kind == MPX_MEDIA_LIVE_TV) {
    /* Whatever came and went unseen lasted about a target duration each. */
    const uint64_t missed = !first && p->hls.listed_from > listed_to
                                ? p->hls.listed_from - listed_to
                                : 0;
    p->live_newest_ms +=
        p->hls.newer_ms + missed * p->hls.target_duration_ms;
    p->live_oldest_ms = p->live_newest_ms > p->hls.listed_ms
                            ? p->live_newest_ms - p->hls.listed_ms
                            : 0;
  }
  p->segment_end_ms += p->hls.skipped_ms;
  /* What the server dropped meanwhile cannot be played any more. */
  if (p->kind == MPX_MEDIA_LIVE_TV && !first &&
      p->segment_end_ms < p->live_oldest_ms)
    p->segment_end_ms = p->live_oldest_ms;
  p->hls.skip_ms = 0;
  p->full_window = p->hls.count == MPX_HLS_MAX_SEGMENTS;
  return MPX_OK;
}

/* The first time stamp of a segment, before any of it reaches a decoder. Until
 * it is all there, segment_end_ms is where it starts. */
static void segment_begins(void *ctx, uint64_t pts_ms) {
  /* Pictures that can start a segment are never further apart. */
  enum { FURTHEST_MS = 60000 };
  MpxMediaPlayer *p = ctx;
  const uint64_t from = MPX_PLAYER_STAMPS_FROM_MS;
  const uint64_t at = pts_ms > from ? pts_ms - from : 0;
  if (p->weighs_stamps) {
    const uint64_t off =
        at > p->segment_end_ms ? at - p->segment_end_ms : p->segment_end_ms - at;
    p->weighs_stamps = false;
    p->by_stamps = pts_ms + SKEW_MS >= from && off <= FURTHEST_MS;
  }
  if (p->by_stamps)
    p->segment_end_ms = at;
}

/* Where the segment that began at segment_end_ms ends. */
static uint64_t segment_ends(const MpxMediaPlayer *p, uint32_t listed_ms) {
  const uint64_t from = MPX_PLAYER_STAMPS_FROM_MS + p->segment_end_ms;
  const uint64_t video = p->ts.last_video_pts_ms, audio = p->ts.last_audio_pts_ms;
  const uint64_t least = video < audio ? video : audio;
  const uint64_t most = video < audio ? audio : video;
  if (!p->by_stamps || !p->ts.has_first_pts || most <= from)
    return p->segment_end_ms + listed_ms;
  /* The shorter track, or it would run dry before the next segment is due. */
  return (least > from && most - least <= SKEW_MS ? least : most) -
         MPX_PLAYER_STAMPS_FROM_MS;
}

static MpxStatus fetch_media(MpxMediaPlayer *p, const char *url, BodyKind kind,
                             bool discontinuity) {
  /* Streaming delivers PES slices before the HTTP transfer is complete.
   * Keep only the demuxer checkpoint, never a second copy of the segment. */
  MpxTsDemuxer before = p->ts;
  const uint64_t end_ms = p->segment_end_ms;
  const bool by_stamps = p->by_stamps, weighs_stamps = p->weighs_stamps;
  p->ts.has_first_pts = false;
  if (discontinuity) {
    p->ts.used = 0;
    p->ts.video.active = p->ts.audio.active = false;
  }
  MpxStatus st = fetch(p, url, kind);
  if (st != MPX_OK) {
    bool delivered = p->ts.video_bytes != before.video_bytes ||
                     p->ts.audio_bytes != before.audio_bytes;
    p->ts = before;
    p->segment_end_ms = end_ms;
    p->by_stamps = by_stamps;
    p->weighs_stamps = weighs_stamps;
    if (delivered && p->on_cut)
      p->on_cut(p->on_seek_ctx);
    else if (delivered && p->on_seek)
      p->on_seek(p->on_seek_ctx, p->segment_end_ms);
  }
  return st;
}

static MpxStatus next_segment(MpxMediaPlayer *p, uint64_t target) {
  /* Skip complete segments when seeking. Fetch only the one covering target. */
  for (;;) {
    if (!p->hls.count && (p->full_window || !p->hls.endlist)) {
      /* Pass over what lies before the target in one read. */
      p->hls.skip_ms =
          target > p->segment_end_ms ? target - p->segment_end_ms : 0;
      MpxStatus st = playlist(p, false);
      if (st != MPX_OK)
        return st;
    }
    const MpxHlsSegment *seg = mpx_hls_ring_peek(&p->hls, 0);
    if (!seg) {
      if (p->hls.endlist && p->segments_fetched) {
        p->state = MPX_PLAYER_ENDED;
        return MPX_OK;
      }
      return MPX_ERR_INCOMPLETE;
    }
    if (!seg->duration_ms || UINT64_MAX - p->segment_end_ms < seg->duration_ms)
      return MPX_ERR_PROTOCOL;
    if (target >= p->segment_end_ms + seg->duration_ms) {
      p->segment_end_ms += seg->duration_ms;
      mpx_hls_ring_pop(&p->hls, NULL);
      continue;
    }
    MpxStatus st =
        fetch_media(p, seg->uri, TRANSPORT_STREAM, seg->discontinuity);
    if (st != MPX_OK)
      return st;
    p->segment_start_ms = p->segment_end_ms;
    p->segment_end_ms = segment_ends(p, seg->duration_ms);
    return mpx_hls_ring_pop(&p->hls, NULL);
  }
}

/* What was queued to play belongs to another place. */
static void jumped(MpxMediaPlayer *p, uint64_t target) {
  mpx_stretch_reset(&p->stretch);
  if (p->on_seek)
    p->on_seek(p->on_seek_ctx, target);
}

static bool starts_after(const MpxMediaPlayer *p, uint64_t target) {
  return p->by_stamps && p->segment_start_ms > target + SKEW_MS;
}

/* Gets the segment with target in it. The list only says about which one that
 * is: it can take a later one, or the one that comes may start after target. */
static MpxStatus find_segment(MpxMediaPlayer *p, uint64_t target) {
  MpxStatus st = next_segment(p, target);
  while (st == MPX_OK && p->by_stamps && p->state != MPX_PLAYER_ENDED &&
         p->segment_end_ms <= target) {
    if (!p->hls.count && p->hls.endlist && !p->full_window)
      break; /* The last one. */
    jumped(p, target);
    st = next_segment(p, target);
  }
  return st;
}

/* Whether what is left should be more by now. */
static bool wants_more(const MpxMediaPlayer *p, uint64_t left) {
  if (left < p->ahead_ms)
    return true;
  if (left >= (uint64_t)p->ahead_ms * (uint64_t)p->speed_milli / 1000u ||
      !p->has_room)
    return false;
  const MpxHlsSegment *next = mpx_hls_ring_peek(&p->hls, 0);
  return p->has_room(p->on_seek_ctx,
                     next ? next->duration_ms : p->hls.target_duration_ms);
}

MpxStatus mpx_player_fetch_ahead(MpxMediaPlayer *p) {
  if (!p)
    return MPX_ERR_INVALID_ARG;
  const uint64_t left = p->segment_end_ms > p->position_ms
                            ? p->segment_end_ms - p->position_ms
                            : 0;
  /* The end of the title is for mpx_player_step to notice, when it is due. */
  const bool last = !p->hls.count && p->hls.endlist && !p->full_window;
  if (p->state != MPX_PLAYER_PLAYING || !p->playlist_url[0] || p->restarting ||
      last || !wants_more(p, left))
    return MPX_OK;
  MpxStatus st = next_segment(p, p->segment_end_ms);
  if (p->state == MPX_PLAYER_ENDED) /* A newer playlist had nothing more. */
    p->state = MPX_PLAYER_PLAYING;
  return st;
}

/* Moves a live stream to target, or as near as the server's playlist goes. */
static MpxStatus live_enter(MpxMediaPlayer *p, uint64_t *target) {
  const uint64_t newest = p->live_newest_ms, slack = MPX_PLAYER_LIVE_SLACK_MS;
  const uint64_t last = newest > p->live_oldest_ms + slack ? newest - slack
                                                           : p->live_oldest_ms;
  if (*target > last)
    *target = last;
  if (*target < p->live_oldest_ms)
    *target = p->live_oldest_ms;
  /* The playlist is still in the buffer: read it again from there. */
  const uint64_t listed_to = p->hls.listed_to;
  mpx_hls_ring_init(&p->hls);
  p->hls.listed_to = listed_to;
  p->hls.from_oldest = true;
  p->hls.skip_ms = *target - p->live_oldest_ms;
  MpxStatus st = mpx_hls_parse_media(&p->hls, (const char *)p->net_buf,
                                     p->media_len, p->playlist_url, NULL);
  if (st != MPX_OK)
    return st;
  p->segment_end_ms = p->live_oldest_ms + p->hls.skipped_ms;
  p->hls.skip_ms = 0;
  return next_segment(p, *target);
}

static MpxStatus live_seek(MpxMediaPlayer *p, uint64_t *target) {
  MpxStatus st = playlist(p, false);
  return st == MPX_OK ? live_enter(p, target) : st;
}

static uint32_t le32(const uint8_t *b) {
  return b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) |
         ((uint32_t)b[3] << 24);
}

static MpxStatus direct_media(MpxMediaPlayer *p) {
  size_t n = strcspn(p->url, "?");
  bool ts = (n >= 3 && !memcmp(p->url + n - 3, ".ts", 3)) ||
            (n >= 7 && !memcmp(p->url + n - 7, ".mpegts", 7));
  MpxStatus st = fetch_media(p, p->url, ts ? TRANSPORT_STREAM : DIRECT, false);
  if (st != MPX_OK || p->segments_fetched)
    return st;
  const uint8_t *b = p->net_buf;
  /* Canonical PCM16 WAV can be played directly, including on big-endian hosts.
   */
  if (p->media_len >= 44 && !memcmp(b, "RIFF", 4) &&
      !memcmp(b + 8, "WAVEfmt ", 8)) {
    if (le32(b + 16) != 16 || le32(b + 20) != 0x20001 ||
        le32(b + 24) != 48000 || le32(b + 32) != 0x100004 ||
        memcmp(b + 36, "data", 4))
      return MPX_ERR_UNSUPPORTED;
    uint32_t size = le32(b + 40);
    if (!size || size % 4 || size > p->media_len - 44)
      return MPX_ERR_PARSE;
    p->wav_frames = size / 4;
  }
  return MPX_OK;
}

static void remember_stop_url(MpxMediaPlayer *p) {
  const char *scheme = strstr(p->url, "://");
  const char *path = scheme ? strchr(scheme + 3, '/') : NULL;
  const char start[] = "/video/:/transcode/universal/start.m3u8?";
  /* Music has a transcoder of its own, with a name as long. */
  if (!path || (strncmp(path, "/video/", 7) && strncmp(path, "/music/", 7)) ||
      strncmp(path + 6, start + 6, sizeof(start) - 7) ||
      mpx_hls_validate_plex_url(p->url) != MPX_OK)
    return;
  const char *q = path + sizeof(start) - 1;
  while (*q) {
    size_t len = strcspn(q, "&");
    if (len > 8 && !strncmp(q, "session=", 8)) {
      /* Shorter than the validated start URL, even with only session=. */
      snprintf(p->stop_url, sizeof(p->stop_url),
               "%.*s/:/transcode/universal/stop?%.*s",
               (int)(path + 6 - p->url), p->url, (int)len, q);
      return;
    }
    q += len;
    if (*q)
      q++;
  }
}

/* Only Plex's transcoder for films is known to stamp them like that. */
static bool follows_stamps(const MpxMediaPlayer *p) {
  return p->stop_url[0] && p->kind != MPX_MEDIA_LIVE_TV &&
         p->kind != MPX_MEDIA_MUSIC;
}

static MpxStatus send_stop(MpxMediaPlayer *p, const char *url,
                           const char *headers) {
  MpxHttpResponse response = {0};
  MpxStatus st = p->net.http_request(p->net.ctx, "GET", url, headers, NULL, 0,
                                     NULL, 0, &response);
  if (st != MPX_OK)
    return MPX_ERR_IO;
  if (response.status_code == 404 || response.status_code == 410)
    return MPX_OK;
  if (response.status_code == 401)
    return MPX_ERR_UNAUTHORIZED;
  if (response.status_code < 200 || response.status_code >= 300)
    return MPX_ERR_PROTOCOL;
  return MPX_OK;
}

static bool same_server(const char *a, const char *b) {
  if (!b)
    return false;
  const char *scheme = strstr(a, "://");
  const char *path = scheme ? strchr(scheme + 3, '/') : NULL;
  return path && !strncmp(a, b, (size_t)(path + 1 - a));
}

/* Compact failures in place, then try the closing session once even if the
 * queue was full. A server that does not answer is asked only once. Never send
 * an older stop for a reused active session. */
static MpxStatus retry_stops(MpxMediaPlayer *p, MpxPendingStop *closing,
                             const char *next_source) {
  MpxStatus result = MPX_OK;
  size_t kept = 0;
  size_t count = MPX_PLAYER_MAX_PENDING_STOPS;
  const char *silent = !p->silent ? NULL : closing ? closing->url : next_source;
  if (closing)
    count++;
  for (size_t i = 0; i < count; i++) {
    MpxPendingStop *stop =
        i < MPX_PLAYER_MAX_PENDING_STOPS ? &p->pending_stops[i] : closing;
    if (!stop->url[0])
      continue;
    bool active = !strcmp(stop->url, p->stop_url);
    if (active && closing && stop != closing)
      continue;
    if (next_source) {
      /* A new PIN can refresh credentials only on the same origin. */
      char headers[sizeof(stop->headers)] = {0};
      if (plex_headers(next_source, stop->url, headers, sizeof(headers)) ==
              MPX_OK &&
          headers[0])
        memcpy(stop->headers, headers, sizeof(headers));
    }
    MpxStatus st = active && !closing ? MPX_ERR_INCOMPLETE
                   : same_server(stop->url, silent)
                       ? MPX_ERR_IO
                       : send_stop(p, stop->url, stop->headers);
    if (st == MPX_OK)
      continue;
    if (kept == MPX_PLAYER_MAX_PENDING_STOPS)
      return MPX_ERR_CAPACITY;
    p->pending_stops[kept++] = *stop;
    if (st == MPX_ERR_IO)
      silent = p->pending_stops[kept - 1].url;
    result = st;
  }
  for (size_t i = kept; i < MPX_PLAYER_MAX_PENDING_STOPS; i++)
    memset(&p->pending_stops[i], 0, sizeof(p->pending_stops[i]));
  return result;
}

MpxStatus mpx_player_retry_stop(MpxMediaPlayer *p) {
  if (!p || !p->net.http_request)
    return MPX_ERR_INVALID_ARG;
  return retry_stops(p, NULL, NULL);
}

static MpxStatus stop_transcode(MpxMediaPlayer *p, const char *next_source) {
  if (!p->stop_url[0])
    return retry_stops(p, NULL, next_source);
  MpxPendingStop closing = {0};
  memcpy(closing.url, p->stop_url, sizeof(closing.url));
  MpxStatus st = plex_headers(p->url, closing.url, closing.headers,
                              sizeof(closing.headers));
  if (st != MPX_OK)
    return st;
  return retry_stops(p, &closing, next_source);
}

static MpxStatus close_stream(MpxMediaPlayer *p, const char *next_source) {
  MpxStatus st = stop_transcode(p, next_source);
  p->stop_url[0] = 0;
  MpxStatus audio_st = MPX_OK;
  if (p->state == MPX_PLAYER_ENDED && p->hear_out)
    p->hear_out(p->hear_out_ctx);
  if (p->state != MPX_PLAYER_IDLE && p->audio.close)
    audio_st = p->audio.close(p->audio.ctx);
  p->state = MPX_PLAYER_IDLE;
  p->has_audio_decoder = false;
  p->url[0] = p->playlist_url[0] = 0;
  p->position_ms = p->media_len = p->wav_frames = 0;
  return next_source || audio_st != MPX_OK ? audio_st : st;
}

static MpxStatus player_close(void *v) {
  return v ? close_stream(v, NULL) : MPX_ERR_INVALID_ARG;
}

static MpxStatus player_open(void *v, MpxMediaKind kind, const char *url,
                             uint64_t start) {
  MpxMediaPlayer *p = v;
  if (!p || !url || !*url || !p->net.http_request || !p->has_net_buf)
    return MPX_ERR_INVALID_ARG;
  if (strlen(url) >= sizeof(p->url))
    return MPX_ERR_BUFFER_TOO_SMALL;
  char source[MPX_HLS_URI_MAX];
  memcpy(source, url, strlen(url) + 1);
  MpxStatus st = close_stream(p, source);
  if (st != MPX_OK)
    return st;
  memcpy(p->url, source, strlen(source) + 1);
  p->kind = kind;
  p->rate_milli = 1000;
  p->fraction = 0;
  mpx_stretch_reset(&p->stretch);
  p->segments_fetched = p->bytes_downloaded = 0;
  p->audio_frames_decoded = p->video_frames_decoded = 0;
  p->origin_ms = p->position_ms = p->segment_end_ms = start;
  p->transcode_from_ms = start;
  p->since_reopen_ms = REOPEN_MS;
  p->restarting = false;
  mpx_ts_demuxer_init(&p->ts, p->ts.on_pes, p->ts.ctx);
  p->ts.on_first_pts = segment_begins;
  p->ts.first_pts_ctx = p;
  p->by_stamps = p->weighs_stamps = false;
  mpx_hls_ring_init(&p->hls);
  p->hls.resume_ms = start;
  p->live_oldest_ms = p->live_newest_ms = 0;
  if (strstr(source, ".m3u8")) {
    remember_stop_url(p);
    memcpy(p->playlist_url, source, strlen(source) + 1);
    st = playlist(p, true);
    if (st == MPX_OK && kind == MPX_MEDIA_LIVE_TV) {
      /* Three segments from the newest, as HLS asks: a server that already
       * had the channel open lists it from much earlier. */
      const uint64_t lead = 3u * (uint64_t)p->hls.target_duration_ms;
      uint64_t from = p->live_newest_ms > lead ? p->live_newest_ms - lead : 0;
      if (p->hls.count || p->live_newest_ms)
        st = live_enter(p, &from);
      else
        st = MPX_ERR_INCOMPLETE;
      p->position_ms = from;
    } else if (st == MPX_OK) {
      p->weighs_stamps = follows_stamps(p);
      st = find_segment(p, start > p->segment_end_ms ? start
                                                     : p->segment_end_ms);
      if (st == MPX_OK && starts_after(p, start))
        p->position_ms = p->segment_start_ms;
    }
  } else
    st = direct_media(p);
  if (st == MPX_OK && p->audio.open_pcm)
    st = p->audio.open_pcm(p->audio.ctx, 48000, 2);
  if (st != MPX_OK) {
    player_close(p);
    return st;
  }
  p->has_audio_decoder = p->read_pcm || p->wav_frames;
  p->state = MPX_PLAYER_OPEN;
  return MPX_OK;
}

static MpxStatus play(void *v) {
  MpxMediaPlayer *p = v;
  if (!p || p->state == MPX_PLAYER_IDLE || p->state == MPX_PLAYER_ENDED)
    return MPX_ERR_INVALID_ARG;
  p->state = MPX_PLAYER_PLAYING;
  return MPX_OK;
}
static MpxStatus pause_player(void *v) {
  MpxMediaPlayer *p = v;
  if (!p || p->state == MPX_PLAYER_IDLE || p->state == MPX_PLAYER_ENDED)
    return MPX_ERR_INVALID_ARG;
  p->state = MPX_PLAYER_PAUSED;
  return MPX_OK;
}

static void drop_partial_packets(MpxMediaPlayer *p) {
  p->ts.used = p->ts.pat.used = p->ts.pmt.used = 0;
  p->ts.video.active = p->ts.audio.active = false;
  p->ts.has_first_pts = false;
}

/* Starts the transcode over from target. */
static MpxStatus restart(MpxMediaPlayer *p, uint64_t target) {
  char *offset = strstr(p->url, "&offset=");
  if (offset) {
    char *next = strchr(offset + 1, '&');
    if (next)
      memmove(offset, next, strlen(next) + 1);
    else
      *offset = 0;
  }
  if (target) {
    size_t len = strlen(p->url);
    int n = snprintf(p->url + len, sizeof(p->url) - len, "&offset=%llu.%03u",
                     (unsigned long long)(target / 1000),
                     (unsigned)(target % 1000));
    if (n < 0 || (size_t)n >= sizeof(p->url) - len)
      return MPX_ERR_BUFFER_TOO_SMALL;
  }
  memcpy(p->playlist_url, p->url, sizeof(p->playlist_url));
  mpx_hls_ring_init(&p->hls);
  p->hls.resume_ms = p->transcode_from_ms = target;
  MpxStatus st = playlist(p, true);
  p->by_stamps = false;
  p->weighs_stamps = follows_stamps(p);
  if (st == MPX_OK)
    st = find_segment(p,
                      target > p->segment_end_ms ? target : p->segment_end_ms);
  p->restarting = st != MPX_OK;
  return st;
}

/* PMS drops a transcode that was left paused, and its next segment is gone.
 * Start it again there, but a title that loses it again within REOPEN_MS of
 * playing has another problem. Old live segments are meant to disappear. */
static MpxStatus reopen_dropped(MpxMediaPlayer *p) {
  if (!p->stop_url[0] || p->kind == MPX_MEDIA_LIVE_TV ||
      p->since_reopen_ms < REOPEN_MS)
    return MPX_ERR_NOT_FOUND;
  p->since_reopen_ms = 0;
  jumped(p, p->position_ms);
  drop_partial_packets(p);
  return restart(p, p->position_ms);
}

/* Plays on within what this transcode has made or is about to. */
static MpxStatus seek_within(MpxMediaPlayer *p, uint64_t target) {
  if (p->list.on && target < p->segment_end_ms) {
    MpxStatus st =
        list_go(p, target > p->origin_ms ? target - p->origin_ms : 0);
    if (st != MPX_OK)
      return st;
  } else if (target < p->segment_end_ms) {
    mpx_hls_ring_init(&p->hls);
    p->segment_end_ms = p->origin_ms;
    p->hls.skip_ms = target > p->origin_ms ? target - p->origin_ms : 0;
    MpxStatus st = playlist(p, false);
    if (st != MPX_OK)
      return st;
  }
  return find_segment(p, target);
}

static MpxStatus seek(void *v, uint64_t target) {
  /* A server that has to jump further than this inside one transcode takes
   * longer than starting a new one there, and then refuses to go back. */
  enum { AHEAD_MS = 30000 };
  MpxMediaPlayer *p = v;
  if (!p || p->state == MPX_PLAYER_IDLE)
    return MPX_ERR_INVALID_ARG;
  if (p->state == MPX_PLAYER_ENDED)
    p->state = MPX_PLAYER_PAUSED;
  if (p->playlist_url[0]) {
    jumped(p, target);
    /* Drop partial packets and PES data, retaining cumulative statistics. */
    drop_partial_packets(p);
    p->restarting = false;
    const bool live = p->kind == MPX_MEDIA_LIVE_TV;
    const bool transcode = p->stop_url[0] != 0 && !live;
    const bool reachable = target >= p->origin_ms &&
                           target >= p->transcode_from_ms &&
                           target <= p->segment_end_ms + AHEAD_MS;
    MpxStatus st = live                       ? live_seek(p, &target)
                   : reachable || !transcode ? seek_within(p, target)
                                             : restart(p, target);
    /* Segments it made earlier may be gone by now, and the target may lie before
     * the one that the list says it is in. A new start includes it. A server that
     * did not answer would not answer that either. */
    if (reachable && transcode && !p->silent &&
        (st == MPX_OK ? starts_after(p, target)
                      : st != MPX_ERR_UNAUTHORIZED && st != MPX_ERR_CANCELLED)) {
      if (st == MPX_OK)
        jumped(p, target);
      drop_partial_packets(p);
      st = restart(p, target);
    }
    if (st != MPX_OK) {
      player_close(p);
      return st;
    }
    if (p->state == MPX_PLAYER_ENDED)
      target = p->segment_end_ms;
    else if (starts_after(p, target))
      target = p->segment_start_ms;
  }
  p->position_ms = target;
  p->fraction = 0;
  return MPX_OK;
}

static MpxStatus set_rate(void *v, int32_t rate) {
  MpxMediaPlayer *p = v;
  if (!p)
    return MPX_ERR_INVALID_ARG;
  p->rate_milli = rate < 500 ? 500 : rate > 2000 ? 2000 : rate;
  return MPX_OK;
}
void mpx_player_set_speed(MpxMediaPlayer *p, int32_t speed) {
  p->speed_milli = speed < 500 ? 500 : speed > 2000 ? 2000 : speed;
}

/* No clock runs exactly like the broadcaster's. One that is faster would use up
 * what is in reserve, and from then on every small delay would be heard. */
static int32_t step_rate(const MpxMediaPlayer *p) {
  enum { SHORT_MS = 1000, SLOWER_MILLI = 10 };
  const bool runs_short = p->stretches_sound && p->kind == MPX_MEDIA_LIVE_TV &&
                          p->position_ms + p->ahead_ms >
                              p->segment_end_ms + SHORT_MS;
  return p->rate_milli - (runs_short ? SLOWER_MILLI : 0);
}

uint32_t mpx_player_pace(const MpxMediaPlayer *p) {
  return (uint32_t)(p->speed_milli * step_rate(p)) / 1000u;
}

static MpxStatus position(void *v, uint64_t *out) {
  MpxMediaPlayer *p = v;
  if (!p || !out)
    return MPX_ERR_INVALID_ARG;
  *out = p->position_ms;
  return MPX_OK;
}

MpxStatus mpx_player_init(MpxMediaPlayer *p, MpxNetHal net,
                          const MpxAudioHal *audio, uint8_t *buf, size_t cap,
                          MpxMediaHal *out) {
  if (!p || !out || !buf || !cap || !net.http_request)
    return MPX_ERR_INVALID_ARG;
  if (audio && (!audio->open_pcm || !audio->submit_pcm16 || !audio->close))
    return MPX_ERR_INVALID_ARG;
  memset(p, 0, sizeof(*p));
  p->net = net;
  if (audio)
    p->audio = *audio;
  p->speed_milli = p->rate_milli = 1000;
  p->net_buf = buf;
  p->net_buf_cap = cap;
  p->has_net_buf = true;
  *out = (MpxMediaHal){p,    player_open, play,     pause_player,
                       seek, set_rate,    position, player_close};
  return MPX_OK;
}

static MpxStatus render_audio(MpxMediaPlayer *p, uint64_t start, uint64_t end) {
  p->has_audio_decoder = p->read_pcm || p->wav_frames;
  if (!p->has_audio_decoder || !p->audio.submit_pcm16)
    return MPX_OK;
  uint64_t pos = p->position_ms > start ? p->position_ms : start;
  while (pos < end) {
    size_t ms = end - pos > 5 ? 5 : (size_t)(end - pos);
    size_t frames = ms * 48;
    int16_t pcm[480] = {0};
    if (p->read_pcm) {
      MpxStatus st = p->read_pcm(p->ts.ctx, pos, pcm, frames);
      if (st != MPX_OK)
        return st;
    } else if (p->wav_frames) {
      if (pos > (p->wav_frames - 1) / 48)
        break;
      size_t first = (size_t)pos * 48;
      if (frames > p->wav_frames - first)
        frames = p->wav_frames - first;
      const uint8_t *b = p->net_buf + 44 + first * 4;
      for (size_t i = 0; i < frames * 2; i++)
        pcm[i] = (int16_t)(b[i * 2] | (unsigned)b[i * 2 + 1] << 8);
    }
    p->audio_frames_decoded += frames;
    const int16_t *out = NULL;
    const size_t heard =
        mpx_stretch_push(&p->stretch, p->speed_milli, pcm, frames, &out);
    MpxStatus st = heard ? p->audio.submit_pcm16(p->audio.ctx, out, heard)
                         : MPX_OK;
    if (st != MPX_OK)
      return st;
    pos += ms;
  }
  return MPX_OK;
}

uint64_t mpx_player_heard_ms(const MpxMediaPlayer *p, uint32_t lead_ms) {
  uint64_t lag = lead_ms;
  if (p->speed_milli != 1000)
    lag = (lead_ms + (uint64_t)MPX_STRETCH_OUT_LAG_MS) *
              (uint64_t)p->speed_milli / 1000u +
          MPX_STRETCH_IN_LAG_MS;
  return p->position_ms > lag ? p->position_ms - lag : 0u;
}

MpxStatus mpx_player_step(MpxMediaPlayer *p, uint32_t delta) {
  if (!p)
    return MPX_ERR_INVALID_ARG;
  if (p->state != MPX_PLAYER_PLAYING)
    return MPX_OK;
  if (p->since_reopen_ms < REOPEN_MS)
    p->since_reopen_ms += delta;
  if (p->restarting) {
    MpxStatus st = restart(p, p->position_ms);
    if (st != MPX_OK)
      return st;
  }
  uint64_t scaled = (uint64_t)delta * mpx_player_pace(p) + p->fraction;
  if (UINT64_MAX - p->position_ms < scaled / 1000)
    return MPX_ERR_CAPACITY;
  uint64_t target = p->position_ms + scaled / 1000;
  if (p->wav_frames && target >= (p->wav_frames + 47) / 48) {
    target = (p->wav_frames + 47) / 48;
    if (target < p->position_ms)
      target = p->position_ms;
    p->state = MPX_PLAYER_ENDED;
  }
  /* Keep the newest 85 ms (4080 stereo frames), as they are heard, across the
   * entire step, including steps that cross multiple HLS segment boundaries. */
  const uint64_t newest = 85u * (uint64_t)p->speed_milli / 1000u;
  const uint64_t audio_start = target > newest ? target - newest : 0;
  while (p->playlist_url[0] && target >= p->segment_end_ms) {
    MpxStatus st = render_audio(p, audio_start, p->segment_end_ms);
    if (st != MPX_OK)
      return st;
    p->position_ms = p->segment_end_ms;
    st = next_segment(p, p->segment_end_ms);
    if (st == MPX_ERR_NOT_FOUND && p->kind == MPX_MEDIA_LIVE_TV) {
      /* Paused for longer than the server keeps: go on from its oldest. */
      jumped(p, p->position_ms);
      drop_partial_packets(p);
      uint64_t from = p->position_ms;
      st = live_seek(p, &from);
      if (st == MPX_OK) {
        p->position_ms = from;
        p->fraction = 0;
        return MPX_OK;
      }
    } else if (st == MPX_ERR_NOT_FOUND) {
      st = reopen_dropped(p);
    }
    if (st != MPX_OK || p->state == MPX_PLAYER_ENDED)
      return st;
    if (p->kind == MPX_MEDIA_LIVE_TV ? target < p->segment_start_ms
                                     : starts_after(p, target))
      target = p->position_ms = p->segment_start_ms;
  }
  MpxStatus st = render_audio(p, audio_start, target);
  if (st != MPX_OK)
    return st;
  p->position_ms = target;
  p->fraction = (uint32_t)(scaled % 1000);
  return MPX_OK;
}
