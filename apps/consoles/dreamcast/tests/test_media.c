/* Decodes the emulator's HLS fixtures through the real player with host FFmpeg.
 * Run scripts/test-host.sh. */
#include "mpx_console_io.h"
#include "mpx_media_decoder.h"

#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static MpxDcMedia media;
static MpxMediaPlayer player;
static MpxPlayerBuffer buffer;
static MpxMediaHal hal;
static uint64_t clock_us, picture_us;
static uint32_t paid;

static MpxPcmRingAudio ring;
static uint64_t chip_us;

/* The sound chip takes 1024 frames at a time, whatever the console does. */
static void spend(uint64_t us) {
  static int16_t heard[2048];
  for (clock_us += us; ring.open && chip_us <= clock_us; chip_us += 21333)
    (void)mpx_pcm_ring_play(&ring, heard, 1024);
}

/* Every picture that was decoded took picture_us. */
static uint64_t now_us(void) {
  if (picture_us > 0u)
    spend((media.stats.video_decoded - paid) * picture_us);
  paid = media.stats.video_decoded;
  return clock_us;
}

static const char *film_path; /* 24 pictures a second, as films have */

/* Segments 0-3 share one timeline; 4 restarts it like a discontinuity. */
static MpxStatus fetch(void *ctx, const char *method, const char *url,
                       const char *headers, const uint8_t *body, size_t len,
                       uint8_t *out, size_t cap, MpxHttpResponse *response) {
  (void)ctx, (void)method, (void)headers, (void)body, (void)len;
  response->status_code = 200;
  if (strstr(url, "long.m3u8") != NULL) {
    int at = snprintf((char *)out, cap, "#EXTM3U\n");
    for (int i = 0; i < 60; ++i)
      at += snprintf((char *)out + at, cap - (size_t)at,
                     "%s#EXTINF:2.000,\nclip%d.ts\n",
                     i > 0 && i % 4 == 0 ? "#EXT-X-DISCONTINUITY\n" : "", i % 4);
    at += snprintf((char *)out + at, cap - (size_t)at, "#EXT-X-ENDLIST\n");
    response->body_len = (size_t)at;
    return MPX_OK;
  }
  if (strstr(url, "film.m3u8") != NULL) {
    int at = snprintf((char *)out, cap, "#EXTM3U\n");
    for (int i = 0; i < 12; ++i)
      at += snprintf((char *)out + at, cap - (size_t)at,
                     "%s#EXTINF:2.000,\nfilm.ts\n",
                     i > 0 ? "#EXT-X-DISCONTINUITY\n" : "");
    at += snprintf((char *)out + at, cap - (size_t)at, "#EXT-X-ENDLIST\n");
    response->body_len = (size_t)at;
    return MPX_OK;
  }
  if (strstr(url, ".m3u8") != NULL) {
    const char *playlist = "#EXTM3U\n"
                           "#EXTINF:2.000,\nclip0.ts\n#EXTINF:2.000,\nclip1.ts\n"
                           "#EXTINF:2.000,\nclip2.ts\n#EXTINF:2.000,\nclip3.ts\n"
                           "#EXT-X-DISCONTINUITY\n#EXTINF:2.000,\nclip0.ts\n"
                           "#EXT-X-ENDLIST\n";
    response->body_len = strlen(playlist);
    assert(response->body_len <= cap);
    memcpy(out, playlist, response->body_len);
    return MPX_OK;
  }
  char name[] = "clip0.mpegts";
  const bool film = strstr(url, "film.ts") != NULL;
  if (!film)
    name[4] = strstr(url, "clip")[4];
  FILE *file = fopen(film ? film_path : name, "rb");
  assert(file != NULL);
  response->body_len = fread(out, 1, cap, file);
  assert(feof(file) && !ferror(file));
  fclose(file);
  return MPX_OK;
}

static size_t audible;
static uint64_t submitted;
static MpxStatus pcm_open(void *ctx, uint32_t rate, uint8_t channels) {
  (void)ctx;
  assert(rate == 48000 && channels == 2);
  return MPX_OK;
}
static MpxStatus pcm_submit(void *ctx, const int16_t *s, size_t frames) {
  (void)ctx;
  submitted += frames;
  for (size_t i = 0; i < frames * 2; ++i)
    audible += s[i] != 0;
  return MPX_OK;
}
static MpxStatus pcm_close(void *ctx) {
  (void)ctx;
  return MPX_OK;
}

/* Every picture of the first playback, to know them by. FFmpeg makes up what a
 * damaged one lacks without an error, so only the pixels tell. */
static struct {
  int64_t time_ms;
  uint32_t pixels;
} whole[256];
static size_t whole_count;

static uint32_t pixels_of(const MpxDcVideoFrame *f) {
  uint32_t hash = 2166136261u;
  for (int plane = 0; plane < 3; ++plane)
    for (int y = 0; y < (plane == 0 ? f->height : f->height / 2); ++y)
      for (int x = 0; x < (plane == 0 ? f->width : f->width / 2); ++x)
        hash = (hash ^ f->planes[plane][y * f->strides[plane] + x]) * 16777619u;
  return hash;
}

static void remember(const MpxDcVideoFrame *f) {
  if (whole_count > 0 && whole[whole_count - 1].time_ms == f->time_ms)
    return;
  assert(whole_count < sizeof(whole) / sizeof(whole[0]));
  whole[whole_count].time_ms = f->time_ms;
  whole[whole_count++].pixels = pixels_of(f);
}

static bool is_whole(const MpxDcVideoFrame *f) {
  for (size_t i = 0; i < whole_count; ++i)
    if (whole[i].time_ms == f->time_ms)
      return whole[i].pixels == pixels_of(f);
  return false;
}

static bool learning, comparing;

static int64_t due(uint64_t pos) {
  MpxDcVideoFrame f;
  assert(mpx_dc_media_pull(&media, pos, &f) == MPX_OK);
  assert(f.width == 160 && f.height == 90 && f.aspect_w == 16 &&
         f.aspect_h == 9 && f.strides[0] >= 160 && f.strides[1] >= 80);
  bool flat = true;
  for (int i = 1; i < 160; ++i)
    flat = flat && f.planes[0][i] == f.planes[0][0];
  assert(!flat);
  assert(f.time_ms <= (int64_t)pos + 100);
  if (learning)
    remember(&f);
  if (comparing && !is_whole(&f)) {
    fprintf(stderr, "the picture of %" PRId64 " ms is not whole\n", f.time_ms);
    abort();
  }
  return f.time_ms;
}

static void open_at(uint64_t start) {
  mpx_dc_media_reset(&media);
  assert(hal.open_stream(&player, MPX_MEDIA_MOVIE, "https://test/a.m3u8",
                         start) == MPX_OK);
  assert(hal.play(&player) == MPX_OK);
}

/* A server that takes its time over a segment, in pieces that cut pictures
 * anywhere. As in console_app.h, playback goes on between them, short of the
 * end of what is there. */
static struct {
  int64_t last, worst;
  unsigned pictures;
  size_t piece; /* Bytes that arrive every 16 ms. */
  size_t stall; /* The connection says nothing for 3 s after so many. */
} seen;

static void play_on(void) {
  if (player.state != MPX_PLAYER_PLAYING)
    return;
  if (player.position_ms + 17u < player.segment_end_ms)
    assert(mpx_player_step(&player, 16) == MPX_OK);
  clock_us += 16000;
  int64_t t = due(player.position_ms);
  assert(t >= seen.last);
  seen.pictures += t != seen.last;
  seen.last = t;
  if ((int64_t)player.position_ms - t > seen.worst)
    seen.worst = (int64_t)player.position_ms - t;
}

static MpxStatus trickle(void *ctx, const char *method, const char *url,
                         const char *headers, const uint8_t *body, size_t len,
                         MpxHttpBodySink sink, void *sink_ctx,
                         MpxHttpResponse *response) {
  static uint8_t file[65536];
  assert(fetch(ctx, method, url, headers, body, len, file, sizeof(file),
               response) == MPX_OK);
  for (size_t at = 0; at < response->body_len; at += seen.piece) {
    size_t n = response->body_len - at;
    MpxStatus st = sink(sink_ctx, file + at, n < seen.piece ? n : seen.piece);
    if (st != MPX_OK)
      return st;
    play_on();
    if (at < seen.stall && at + seen.piece >= seen.stall)
      for (int i = 0; i < 3000 / 16; ++i)
        play_on();
  }
  return MPX_OK;
}

static void ahead_of_a_slow_server(void) {
  player.net.http_stream = trickle;
  comparing = true;
  seen.piece = 197; /* About 1.4 s for a segment of 2 s. */
  open_at(0);
  seen.last = -1;
  seen.worst = 0;
  seen.pictures = 0;
  const uint32_t underruns = media.stats.pcm_underruns;
  while (player.position_ms < 9000) {
    const uint64_t before = player.position_ms;
    play_on();
    assert(mpx_player_fetch_ahead(&player) == MPX_OK);
    assert(player.position_ms > before); /* It never stands still. */
  }
  printf("slow server: pictures=%u worst_lag=%" PRId64 "ms underruns=%u "
         "errors=%u/%u\n",
         seen.pictures, seen.worst, media.stats.pcm_underruns - underruns,
         media.stats.video_errors, media.stats.audio_errors);
  assert(seen.pictures >= 105 && seen.worst < 200);
  assert(media.stats.video_errors == 0 && media.stats.audio_errors == 0);
  assert(media.stats.pcm_underruns == underruns);
  /* All five segments are here. The end is still played to, not jumped to. */
  assert(player.state == MPX_PLAYER_PLAYING && player.segments_fetched == 5);
  while (player.state == MPX_PLAYER_PLAYING)
    assert(mpx_player_step(&player, 16) == MPX_OK);
  assert(player.position_ms == 10000);

  /* A connection that stalls in the middle of a picture. Playback runs out and
   * looks for the next one. It must not take half of it: the first picture of a
   * segment is the one all others build on. */
  seen.stall = 1300; /* It lies at bytes 564 to 2255. */
  open_at(0);
  seen.last = -1;
  while (player.position_ms < 7000) {
    play_on();
    assert(mpx_player_fetch_ahead(&player) == MPX_OK);
  }
  seen.stall = 0;
  comparing = false;
  printf("stalled: errors=%u/%u\n", media.stats.video_errors,
         media.stats.audio_errors);
  assert(media.stats.video_errors == 0 && media.stats.audio_errors == 0);
  player.net.http_stream = NULL;
}

/* Two minutes from a server that has most pieces of 2 s ready in 0.3 s, and
 * needs longer for every fourth. Counts how often and how long playback stands
 * still for them, on a console that plays at `speed`. */
static struct {
  uint32_t slow_ms, still_ms, waits;
  unsigned asked;
  bool still, breaks; /* Breaks off half way through a slow one, once. */
  size_t fullest;
} pace;

static void pass_16ms(void) {
  const uint32_t ahead = 16u * (uint32_t)player.speed_milli / 1000u + 1u;
  const bool still = player.position_ms + ahead >= player.segment_end_ms;
  if (!still)
    assert(mpx_player_step(&player, 16) == MPX_OK);
  clock_us += 16000;
  if (player.position_ms > 10000) { /* It has to gather some first. */
    pace.still_ms += still ? 16u : 0u;
    pace.waits += still && !pace.still;
  }
  pace.still = still;
  if (media.video_fifo.used > pace.fullest)
    pace.fullest = media.video_fifo.used;
  MpxDcVideoFrame f;
  assert(mpx_dc_media_pull(&media, player.position_ms, &f) == MPX_OK);
}

static MpxStatus paced(void *ctx, const char *method, const char *url,
                       const char *headers, const uint8_t *body, size_t len,
                       MpxHttpBodySink sink, void *sink_ctx,
                       MpxHttpResponse *response) {
  static uint8_t file[65536];
  assert(fetch(ctx, method, url, headers, body, len, file, sizeof(file),
               response) == MPX_OK);
  const bool slow = ++pace.asked % 4u == 0u;
  if (player.state == MPX_PLAYER_PLAYING)
    for (uint32_t ms = 0; ms < (slow ? pace.slow_ms : 300u); ms += 16u)
      pass_16ms();
  if (slow && pace.breaks) {
    pace.breaks = false;
    assert(sink(sink_ctx, file, response->body_len / 376u * 188u) == MPX_OK);
    return MPX_ERR_TIMEOUT;
  }
  return sink(sink_ctx, file, response->body_len);
}

static void play_paced(int32_t speed, uint32_t slow_ms, bool breaks,
                       size_t queue) {
  mpx_dc_media_reset(&media);
  memset(&pace, 0, sizeof(pace));
  pace.slow_ms = slow_ms;
  pace.breaks = breaks;
  player.net.http_stream = paced;
  assert(hal.open_stream(&player, MPX_MEDIA_MOVIE, "https://test/long.m3u8",
                         0) == MPX_OK);
  assert(hal.play(&player) == MPX_OK);
  mpx_player_set_speed(&player, speed);
  if (queue > 0)
    media.video_fifo.capacity = queue;
  const uint32_t dry = media.stats.pcm_underruns;
  const uint32_t errors = media.stats.video_errors + media.stats.audio_errors;
  while (player.position_ms < 110000) {
    pass_16ms();
    const MpxStatus st = mpx_player_fetch_ahead(&player);
    assert(st == MPX_OK || st == MPX_ERR_TIMEOUT);
  }
  printf("%.1fx, every fourth piece takes %.1f s%s: stood still %u times for "
         "%u ms, %u without sound, %zu KB at most\n",
         speed / 1000.0, slow_ms / 1000.0, breaks ? ", one breaks off" : "",
         pace.waits, pace.still_ms, media.stats.pcm_underruns - dry,
         pace.fullest / 1024u);
  assert(media.video_fifo.dropped_units == 0 &&
         media.audio_fifo.dropped_units == 0);
  assert(media.stats.video_errors + media.stats.audio_errors == errors);
  pace.asked = media.stats.pcm_underruns - dry;
  mpx_player_set_speed(&player, 1000);
  player.net.http_stream = NULL;
}

static void in_reserve(void) {
  for (int32_t speed = 1000; speed <= 2000; speed += 500)
    for (uint32_t slow_ms = 1000; slow_ms <= 2800; slow_ms += 900) {
      play_paced(speed, slow_ms, false, 0);
      assert(pace.still_ms == 0);
    }
  /* What came before a piece that breaks off is still played. */
  play_paced(1000, 2000, true, 0);
  assert(pace.still_ms == 0 && pace.asked == 0);
  /* A queue that has no room for more in reserve than at normal speed. */
  play_paced(2000, 300, false, 14 * 1024);
  assert(pace.still_ms == 0);
}

/* Silent AAC frames are so small that one unit holds more of them than fit in
 * the PCM ring. What follows them is still heard. */
static void silence_then_tone(void) {
  enum { FRAMES = 17, FRAME_MS = 1024 / 48 };
  static const uint8_t frame[] = {0xff, 0xf1, 0x4c, 0x80, 0x01, 0xbf, 0xfc,
                                  0x21, 0x10, 0x04, 0x60, 0x8c, 0x1c};
  static uint8_t tone[MPX_DC_AUDIO_FIFO_BYTES];
  uint8_t silence[FRAMES * sizeof(frame)];
  for (size_t i = 0; i < FRAMES; ++i)
    memcpy(silence + i * sizeof(frame), frame, sizeof(frame));

  open_at(0);
  const MpxDcFifo queued = media.audio_fifo;
  memcpy(tone, media.audio_bytes, queued.used);
  const uint64_t start = player.segment_end_ms;
  player.on_seek(&media, start);
  player.ts.audio_pes_count++;
  player.ts.on_pes(&media, 0x101, false, 0, silence, sizeof(silence));
  for (size_t i = 0, at = 0; i < queued.unit_count; ++i) {
    const MpxDcUnit *unit = &queued.units[i];
    player.ts.audio_pes_count++;
    player.ts.on_pes(&media, 0x101, false,
                     FRAMES * FRAME_MS + (uint64_t)unit->time_ms, tone + at,
                     unit->bytes);
    at += unit->bytes;
  }
  player.segment_end_ms += 2000; /* All of it is here. */
  size_t heard = 0, frames = 0;
  for (uint64_t pos = 0; pos < 1000; pos += 5) {
    int16_t pcm[480];
    assert(player.read_pcm(&media, start + pos, pcm, 240) == MPX_OK);
    for (size_t i = 0; i < 480 && pos >= 500; i += 2, ++frames)
      heard += pcm[i] != 0;
  }
  printf("after silence: heard %zu of %zu\n", heard, frames);
  assert(heard > frames / 2);
}

/* A film whose segments say themselves when they are: the picture comes first,
 * sound that is a little earlier after it, and neither may move the other. */
static void at_the_films_own_time(void) {
  static const uint8_t bytes[8];
  open_at(0);
  player.on_seek(&media, 40000);
  player.by_stamps = true;
  player.segment_end_ms = 34375;
  player.ts.video_pes_count++;
  player.ts.on_pes(&media, 0x100, true, 44375, bytes, sizeof(bytes));
  player.ts.audio_pes_count++;
  player.ts.on_pes(&media, 0x101, false, 44304, bytes, sizeof(bytes));
  assert(media.video_fifo.units[0].time_ms == 34375 &&
         media.audio_fifo.units[0].time_ms == 34304);
}

/* What the main loop does between two pictures of one turn. */
static uint64_t played_us;
static void play_meanwhile(void *ctx) {
  (void)ctx;
  uint64_t ms = (clock_us - played_us) / 1000u;
  const uint64_t left = player.segment_end_ms > player.position_ms
                            ? player.segment_end_ms - player.position_ms - 1u
                            : 0u;
  if (ms > left)
    ms = left;
  played_us += ms * 1000u;
  assert(mpx_player_step(&player, (uint32_t)ms) == MPX_OK);
}

/* A console too slow for every picture of a film. It may leave some out, but it
 * stays with the sound, and the sound goes on. */
static void on_a_slow_console(uint32_t decode_ms, uint32_t draw_ms,
                              double least) {
  const MpxAudioHal plain = player.audio;
  assert(mpx_pcm_ring_init(&ring, &player.audio) == MPX_OK);
  player.play_on = play_meanwhile;
  mpx_dc_media_reset(&media);
  assert(hal.open_stream(&player, MPX_MEDIA_MOVIE, "https://test/film.m3u8",
                         0u) == MPX_OK &&
         hal.play(&player) == MPX_OK);
  picture_us = decode_ms * 1000u;
  paid = media.stats.video_decoded;
  played_us = chip_us = clock_us;
  const uint64_t begin = clock_us;
  uint32_t turns = 0u;
  int64_t worst = 0;
  while (player.position_ms < 23000u) {
    const uint64_t ms = (clock_us - played_us) / 1000u;
    played_us += ms * 1000u;
    assert(mpx_player_step(&player, (uint32_t)ms) == MPX_OK);
    assert(mpx_player_fetch_ahead(&player) == MPX_OK);
    MpxDcVideoFrame f;
    const uint32_t shown = media.stats.video_shown;
    const uint64_t pos =
        mpx_player_heard_ms(&player, mpx_pcm_ring_delay_ms(&ring) + 21u);
    if (mpx_dc_media_pull(&media, pos, &f) == MPX_OK &&
        media.stats.video_shown != shown && pos > 1000u &&
        media.stats.late_ms > worst)
      worst = media.stats.late_ms;
    spend(draw_ms * 1000u);
    turns++;
  }
  const double s = (double)(clock_us - begin) / 1e6;
  printf("%u ms a picture, %u to draw: %.1f turns and %.1f pictures a second, "
         "at worst %" PRId64 " ms late, %u gaps\n",
         decode_ms, draw_ms, turns / s, media.stats.video_shown / s, worst,
         ring.times_dry);
  assert(ring.times_dry == 0u);
  assert(worst <= 100);
  assert(media.stats.video_shown / s >= least);
  assert(hal.close(&player) == MPX_OK);
  picture_us = 0u;
  player.play_on = NULL;
  player.audio = plain;
}

int main(int argc, char **argv) {
  assert(argc == 2);
  film_path = argv[1];
  setvbuf(stdout, NULL, _IONBF, 0);
  MpxNetHal net = {.http_request = fetch};
  MpxAudioHal audio = {.open_pcm = pcm_open,
                       .submit_pcm16 = pcm_submit,
                       .close = pcm_close};
  assert(mpx_player_init(&player, net, &audio, buffer.net_buf,
                         sizeof(buffer.net_buf), &hal) == MPX_OK);
  assert(mpx_dc_media_attach(&media, &player, now_us) == MPX_OK);

  /* Ten seconds at 60 Hz: every 12 fps picture is shown on time, across
   * segment joins and the discontinuity. */
  open_at(0);
  int64_t last = -1, worst = 0;
  unsigned pictures = 0;
  learning = true;
  for (uint64_t pos = 0; pos < 9984; pos += 16) {
    int64_t t = due(pos);
    assert(t >= last);
    pictures += t != last;
    last = t;
    if ((int64_t)pos - t > worst)
      worst = (int64_t)pos - t;
    assert(mpx_player_step(&player, 16) == MPX_OK);
    clock_us += 16000;
  }
  learning = false;
  printf("pictures=%u worst_lag=%" PRId64 "ms underruns=%u errors=%u/%u "
         "pcm=%" PRIu64 " audible=%zu\n",
         pictures, worst, media.stats.pcm_underruns, media.stats.video_errors,
         media.stats.audio_errors, media.stats.pcm_frames, audible);
  assert(pictures >= 116 && worst < 200);
  assert(media.stats.video_errors == 0 && media.stats.audio_errors == 0);
  assert(media.stats.pcm_underruns <= 2); /* at the last join only */
  assert(audible > submitted); /* more than half of all stereo samples */
  assert(media.video_fifo.dropped_units == 0 &&
         media.audio_fifo.dropped_units == 0);

  /* Twice as fast every picture is still shown, as long as there is time to draw
   * them all. Where most would go by unseen, some are not decoded either. */
  for (uint32_t frame_ms = 16; frame_ms <= 96; frame_ms += 80) {
    open_at(0);
    mpx_player_set_speed(&player, 2000);
    const uint32_t decoded = media.stats.video_decoded;
    const uint32_t shown = media.stats.video_shown;
    while (player.position_ms < 9900) {
      const uint64_t pos = player.position_ms;
      assert((int64_t)pos - due(pos) < 200);
      assert(mpx_player_step(&player, frame_ms) == MPX_OK);
    }
    printf("2x, a frame every %u ms: decoded=%u shown=%u left out=%u\n",
           frame_ms, media.stats.video_decoded - decoded,
           media.stats.video_shown - shown, media.thin);
    assert(frame_ms > 16 ? media.thin == 2u
                         : media.thin == 0u &&
                               media.stats.video_shown - shown >= 116);
    mpx_player_set_speed(&player, 1000);
    assert(hal.seek_ms(&player, 0) == MPX_OK && due(0) < 100);
    assert(media.thin == 0u);
  }

  /* Seeking back and into the middle of a segment lands on the target. */
  assert(hal.seek_ms(&player, 3000) == MPX_OK);
  assert(3000 - due(3000) < 100);
  assert(hal.seek_ms(&player, 0) == MPX_OK);
  assert(due(0) < 100);
  audible = 0;
  assert(mpx_player_step(&player, 80) == MPX_OK && audible > 0);

  /* A resume offset shifts the timeline: nothing is due before it. */
  open_at(5000);
  MpxDcVideoFrame f;
  assert(mpx_dc_media_pull(&media, 4000, &f) == MPX_ERR_NOT_FOUND);
  assert(due(5030) >= 4950);

  /* Damage costs pictures, never playback. */
  open_at(0);
  for (size_t i = 0; i < media.video_fifo.used; i += 97)
    media.video_bytes[i] ^= 0x55;
  for (size_t i = 300; i < media.audio_fifo.used; i += 97)
    media.audio_bytes[i] ^= 0x55;
  for (uint64_t pos = 0; pos < 6000; pos += 50) {
    (void)mpx_dc_media_pull(&media, pos, &f);
    assert(mpx_player_step(&player, 50) == MPX_OK);
  }
  assert(due(6000) > 5800);

  /* Overflow drops whole units and keeps the counters exact. */
  open_at(0);
  size_t used = media.video_fifo.used;
  static uint8_t junk[MPX_TS_PACKET_SIZE];
  for (unsigned pes = 0; pes < 40; ++pes) {
    player.ts.video_pes_count++;
    for (unsigned i = 0; i < 200; ++i)
      player.ts.on_pes(&media, 0x100, true, 0, junk, 184);
  }
  size_t total = 0;
  for (size_t i = 0; i < media.video_fifo.unit_count; ++i)
    total += media.video_fifo
                 .units[(media.video_fifo.unit_head + i) % MPX_DC_FIFO_UNITS]
                 .bytes;
  assert(media.video_fifo.dropped_units > 0 && total == media.video_fifo.used &&
         total > used && total <= MPX_DC_VIDEO_FIFO_BYTES);

  on_a_slow_console(20u, 46u, 11.5); /* 15 turns a second */
  on_a_slow_console(34u, 14u, 16.0); /* a Dreamcast in a hard scene */
  on_a_slow_console(12u, 14u, 22.5);
  in_reserve();
  silence_then_tone();
  at_the_films_own_time();
  ahead_of_a_slow_server();

  char url[256];
  assert(mpx_dc_media_cap_url("https://s/start.m3u8?maxVideoBitrate=1&protocol="
                              "hls&maxVideoBitrate=4000&videoQuality=100&"
                              "videoResolution=1280x720&session=a",
                              url, sizeof(url)) == MPX_OK);
  assert(strcmp(url, "https://s/start.m3u8?maxVideoBitrate=1&protocol=hls&"
                     "maxVideoBitrate=300&videoQuality=100&"
                     "videoResolution=256x160&session=a") == 0);
  /* It only lowers. */
  assert(mpx_dc_media_cap_url("https://s/a?x=1&maxVideoBitrate=200&"
                              "videoResolution=192x900",
                              url, sizeof(url)) == MPX_OK &&
         strcmp(url, "https://s/a?x=1&maxVideoBitrate=200&"
                     "videoResolution=192x160") == 0);
  /* What the menu offers is what the server is asked for, as it is. */
  MpxQuality offered[MPX_APP_QUALITIES];
  const size_t choices = mpx_dc_media_qualities(offered);
  assert(choices > 1u && offered[0].w == MPX_DC_VIDEO_MAX_W &&
         offered[0].h == MPX_DC_VIDEO_MAX_H &&
         offered[0].kbps == MPX_DC_VIDEO_KBPS);
  for (size_t i = 0u; i < choices; ++i) {
    char asked[512], sent[512];
    assert(i == 0u || offered[i].kbps < offered[i - 1u].kbps);
    assert(mpx_hls_build_plex_url(
               "https://s", "/library/metadata/1", "a", "token",
               offered[i].kbps, offered[i].w, offered[i].h, false, asked,
               sizeof(asked)) == MPX_OK);
    assert(mpx_dc_media_cap_url(asked, sent, sizeof(sent)) == MPX_OK &&
           strcmp(asked, sent) == 0);
  }
  assert(mpx_dc_media_cap_url("https://s/live.ts", url, sizeof(url)) == MPX_OK &&
         strcmp(url, "https://s/live.ts") == 0);
  assert(mpx_dc_media_cap_url("https://s/live.ts", url, 8) ==
         MPX_ERR_BUFFER_TOO_SMALL);

  assert(hal.close(&player) == MPX_OK);
  mpx_dc_media_reset(&media);
  puts("dreamcast media: PASS");
}
