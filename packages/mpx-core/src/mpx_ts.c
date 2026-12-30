#include "mpx_ts.h"
#include <string.h>

MpxStatus mpx_ts_demuxer_init(MpxTsDemuxer *ts, MpxPesCallback cb, void *ctx) {
  if (!ts)
    return MPX_ERR_INVALID_ARG;
  memset(ts, 0, sizeof(*ts));
  ts->pmt_pid = ts->audio_pid = ts->video_pid = MPX_TS_PID_NONE;
  ts->on_pes = cb;
  ts->ctx = ctx;
  return MPX_OK;
}

static unsigned be16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }

static void parse_table(MpxTsDemuxer *ts, const MpxTsSection *s) {
  const uint8_t *p = s->data;
  /* Exclude the CRC from the descriptor and program loops. */
  size_t end = s->used - 4;
  if (end < 8 || !(p[5] & 1))
    return;
  if (s == &ts->pat && p[0] == 0) {
    for (size_t i = 8; i + 4 <= end; i += 4) {
      if (be16(p + i) != 0) {
        uint16_t pid = be16(p + i + 2) & 8191;
        if (pid != ts->pmt_pid) {
          ts->pmt_pid = pid;
          ts->pmt.used = 0;
          ts->video_pid = ts->audio_pid = MPX_TS_PID_NONE;
          ts->video_stream_type = ts->audio_stream_type = 0;
        }
        break;
      }
    }
  } else if (s == &ts->pmt && p[0] == 2 && end >= 12) {
    size_t i = 12 + (be16(p + 10) & 4095);
    uint16_t video = MPX_TS_PID_NONE, audio = MPX_TS_PID_NONE;
    uint8_t vt = 0, at = 0;
    while (i + 5 <= end) {
      uint8_t type = p[i];
      uint16_t pid = be16(p + i + 1) & 8191;
      i += 5 + (be16(p + i + 3) & 4095);
      if (i > end)
        return;
      if (!vt && (type == 0x1b || type == 2)) {
        video = pid;
        vt = type;
      }
      if (!at && (type == 0x0f || type == 3 || type == 4 || type == 0x81)) {
        audio = pid;
        at = type;
      }
    }
    if (i != end)
      return;
    if (video != ts->video_pid)
      ts->video.active = false;
    if (audio != ts->audio_pid)
      ts->audio.active = false;
    ts->video_pid = video;
    ts->video_stream_type = vt;
    ts->audio_pid = audio;
    ts->audio_stream_type = at;
  }
}

static void append_section(MpxTsDemuxer *ts, MpxTsSection *s, const uint8_t *p,
                           size_t n) {
  for (size_t i = 0; i < n; i++) {
    s->data[s->used++] = p[i];
    if (s->used < 3)
      continue;
    size_t length = 3 + (be16(s->data + 1) & 4095);
    if (length < 12 || length > sizeof(s->data) || s->used == length) {
      if (length >= 12 && s->used == length)
        parse_table(ts, s);
      s->used = 0;
      return;
    }
  }
}

static void section(MpxTsDemuxer *ts, MpxTsSection *s, bool start,
                    const uint8_t *p, size_t n) {
  if (start) {
    size_t skip = 1u + p[0];
    if (skip > n) {
      s->used = 0;
      return;
    }
    if (s->used)
      append_section(ts, s, p + 1, skip - 1);
    s->used = 0;
    p += skip;
    n -= skip;
  } else if (!s->used)
    return;
  append_section(ts, s, p, n);
}

static void pes(MpxTsDemuxer *ts, bool video, bool start, const uint8_t *p,
                size_t n) {
  MpxTsPes *stream = video ? &ts->video : &ts->audio;
  uint64_t *pts = video ? &ts->last_video_pts_ms : &ts->last_audio_pts_ms;
  if (start) {
    stream->used = stream->remaining = 0;
    stream->active = true;
  }
  if (!stream->active)
    return;
  const uint8_t *h = stream->header;
  /* A large adaptation field can split even the fixed header across packets. */
  while (!stream->remaining && n) {
    stream->header[stream->used++] = *p++;
    n--;
    if (stream->used < 9 || stream->used < 9u + h[8])
      continue;
    unsigned length = be16(h + 4);
    size_t overhead = 3u + h[8];
    if (be16(h) || h[2] != 1 || (h[6] & 0xc0) != 0x80 ||
        (length && length < overhead)) {
      stream->active = false;
      return;
    }
    if ((h[7] & 128) && h[8] >= 5 && (h[9] & h[11] & h[13] & 1)) {
      uint64_t ticks = ((uint64_t)(h[9] & 14) << 29) |
                       ((uint64_t)(be16(h + 10) >> 1) << 15) |
                       (be16(h + 12) >> 1);
      *pts = ticks / 90;
      if (!ts->has_first_pts) {
        ts->first_pts_ms = *pts;
        ts->has_first_pts = true;
        if (ts->on_first_pts)
          ts->on_first_pts(ts->first_pts_ctx, *pts);
      }
    }
    if (video)
      ts->video_pes_count++;
    else
      ts->audio_pes_count++;
    stream->remaining = length ? length - overhead : SIZE_MAX;
    if (!stream->remaining) {
      stream->active = false;
      return;
    }
  }
  if (n > stream->remaining)
    n = stream->remaining;
  if (!n)
    return;
  if (stream->remaining != SIZE_MAX)
    stream->remaining -= n;
  if (!stream->remaining)
    stream->active = false;
  if (video)
    ts->video_bytes += n;
  else
    ts->audio_bytes += n;
  if (ts->on_pes)
    ts->on_pes(ts->ctx, video ? ts->video_pid : ts->audio_pid, video, *pts, p,
               n);
}

static void packet(MpxTsDemuxer *ts) {
  const uint8_t *p = ts->packet;
  uint16_t pid = be16(p + 1) & 8191;
  bool start = (p[1] & 64) != 0;
  ts->packets_parsed++;
  if ((p[1] & 128) || (p[3] & 0xc0) || !(p[3] & 16) || pid == MPX_TS_PID_NONE)
    return;
  size_t off = (p[3] & 32) ? 5u + p[4] : 4u;
  if (off >= MPX_TS_PACKET_SIZE)
    return;
  size_t n = MPX_TS_PACKET_SIZE - off;
  if (!pid || pid == ts->pmt_pid)
    section(ts, pid ? &ts->pmt : &ts->pat, start, p + off, n);
  else if (pid == ts->video_pid || pid == ts->audio_pid)
    pes(ts, pid == ts->video_pid, start, p + off, n);
}

MpxStatus mpx_ts_demuxer_feed(MpxTsDemuxer *ts, const uint8_t *data,
                              size_t len) {
  if (!ts || (!data && len))
    return MPX_ERR_INVALID_ARG;
  while (len) {
    if (!ts->used && *data != 0x47) {
      ts->sync_losses++;
      data++;
      len--;
      continue;
    }
    size_t n = MPX_TS_PACKET_SIZE - ts->used;
    if (n > len)
      n = len;
    memcpy(ts->packet + ts->used, data, n);
    data += n;
    len -= n;
    ts->used += n;
    if (ts->used == MPX_TS_PACKET_SIZE) {
      if (!(ts->packet[3] & 0x30)) {
        /* A false sync byte in leading junk can precede a valid packet. */
        uint8_t *next = memchr(ts->packet + 1, 0x47, MPX_TS_PACKET_SIZE - 1);
        ts->used = next ? (size_t)(ts->packet + MPX_TS_PACKET_SIZE - next) : 0;
        if (next)
          memmove(ts->packet, next, ts->used);
        ts->sync_losses++;
      } else {
        packet(ts);
        ts->used = 0;
      }
    }
  }
  return MPX_OK;
}
