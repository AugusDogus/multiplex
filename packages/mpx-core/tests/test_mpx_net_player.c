#define _POSIX_C_SOURCE 200809L
#include "mpx_console_io.h"
#include "mpx_player.h"
#include "mpx_plex.h"
#include "mpx_sock_hal.h"
#include "mpx_ws.h"
#include <arpa/inet.h>
#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define OK(expr) assert((expr) == MPX_OK)
static uint8_t clip[65536];
static size_t clip_len;

static void test_ws(void) {
  char key[25], accept[29], request[512];
  size_t len, used;
  OK(mpx_ws_client_key((const uint8_t *)"the sample nonce", key));
  assert(!strcmp(key, "dGhlIHNhbXBsZSBub25jZQ=="));
  OK(mpx_ws_compute_accept(key, accept, sizeof(accept)));
  assert(!strcmp(accept, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="));
  assert(mpx_ws_compute_accept(key, accept, 28) == MPX_ERR_BUFFER_TOO_SMALL);
  OK(mpx_ws_build_handshake("localhost", 80, "/ws", key, request,
                            sizeof(request), &len));
  assert(len == strlen(request) &&
         strstr(request, "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"));
  assert(mpx_ws_build_handshake("bad\r\n", 80, "/", key, request,
                                sizeof(request), &len) == MPX_ERR_INVALID_ARG);
  uint8_t response[] =
      "HTTP/1.1 101 Switching Protocols\r\nuPgRaDe: WebSocket\r\nConnection: "
      "keep-alive, UPGRADE\r\nSec-WebSocket-Accept: "
      "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\nX";
  assert(mpx_ws_verify_handshake(response, sizeof(response) - 3, key, &used) ==
         MPX_ERR_INCOMPLETE);
  OK(mpx_ws_verify_handshake(response, sizeof(response) - 1, key, &used));
  assert(used == sizeof(response) - 2);
  response[used - 6] = 'x';
  assert(mpx_ws_verify_handshake(response, sizeof(response) - 1, key, &used) ==
         MPX_ERR_PROTOCOL);
  static uint8_t data[65536], encoded[65550], decoded[65536];
  for (size_t i = 0; i < sizeof(data); i++)
    data[i] = (uint8_t)i;
  const uint8_t hello[] = {0x81, 0x85, 0x37, 0xfa, 0x21, 0x3d,
                           0x7f, 0x9f, 0x4d, 0x51, 0x58};
  OK(mpx_ws_encode_frame(1, true, 0x37fa213d, (const uint8_t *)"Hello", 5,
                         encoded, sizeof(encoded), &len));
  assert(len == sizeof(hello) && !memcmp(encoded, hello, len));
  size_t sizes[] = {0, 1, 125, 126, 65535, 65536};
  MpxWsFrame f;
  for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
    size_t n = sizes[i];
    for (int m = 0; m < 2; m++) {
      OK(mpx_ws_encode_frame(2, m, 0xaabbccdd, data, n, encoded,
                             sizeof(encoded), &len));
      assert(mpx_ws_decode_frame(encoded, len - 1, &f, decoded, n, &used) ==
             MPX_ERR_INCOMPLETE);
      if (n)
        assert(mpx_ws_decode_frame(encoded, len, &f, decoded, n - 1, &used) ==
               MPX_ERR_BUFFER_TOO_SMALL);
      OK(mpx_ws_decode_frame(encoded, len, &f, decoded, n, &used));
      assert(used == len && f.fin && f.masked == m && f.opcode == 2 &&
             f.payload_len == n && !memcmp(data, decoded, n));
    }
  }
  const uint8_t overlong[] = {0x81, 126, 0, 1, 0};
  assert(mpx_ws_decode_frame(overlong, sizeof(overlong), &f, decoded,
                             sizeof(decoded), &used) == MPX_ERR_PROTOCOL);
  assert(mpx_ws_encode_frame(9, false, 0, data, 126, encoded, sizeof(encoded),
                             &len) == MPX_ERR_PROTOCOL);
}

typedef struct Counts {
  size_t video, audio;
} Counts;
static void payload(void *ctx, uint16_t pid, bool video, uint64_t pts,
                    const uint8_t *data, size_t n) {
  Counts *counts = ctx;
  assert(data && n && n <= 184 && pts >= 1400 && pid == (video ? 256 : 257));
  if (video)
    counts->video += n;
  else
    counts->audio += n;
}

static void test_ts(const char *path) {
  FILE *f = fopen(path, "rb");
  assert(f);
  clip_len = fread(clip, 1, sizeof(clip), f);
  assert(clip_len && feof(f) && !ferror(f) && !fclose(f));
  for (size_t chunk = 1; chunk < 500; chunk += 41) {
    Counts counts = {0};
    MpxTsDemuxer ts;
    OK(mpx_ts_demuxer_init(&ts, payload, &counts));
    const uint8_t junk[] = {0, 0x47, 0, 0, 0};
    OK(mpx_ts_demuxer_feed(&ts, junk, sizeof(junk)));
    for (size_t off = 0; off < clip_len; off += chunk) {
      size_t n = clip_len - off;
      OK(mpx_ts_demuxer_feed(&ts, clip + off, n < chunk ? n : chunk));
    }
    assert(ts.packets_parsed == clip_len / 188 && ts.sync_losses > 0 &&
           ts.pmt_pid == 4096);
    assert(ts.audio_pid == 257 && ts.video_pid == 256 &&
           ts.video_stream_type == 0x1b && ts.audio_stream_type == 0x0f);
    assert(ts.has_first_pts && ts.first_pts_ms >= 1400 &&
           ts.last_audio_pts_ms >= 1400 && ts.last_video_pts_ms >= 1400);
    assert(ts.audio_pes_count && ts.video_pes_count && ts.video_bytes &&
           ts.audio_bytes);
    assert(ts.video_bytes == counts.video && ts.audio_bytes == counts.audio);
  }
}

static void test_storage(const char *dir) {
  MpxKeyValueStorage kv;
  MpxStorageHal storage;
  if (dir)
    OK(mpx_kv_storage_init_posix(&kv, dir, &storage));
  else
    OK(mpx_kv_storage_init_ram(&kv, &storage));
  uint8_t data[] = {0, 42, 255}, out[3];
  size_t n;
  const char *bad[] = {"../unsafe", "",     "..",  "a.b",
                       "a/b",       "b\\c", "a:b", "a b"};
  for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
    assert(storage.write_blob(&kv, bad[i], data, 3) == MPX_ERR_INVALID_ARG);
    assert(storage.read_blob(&kv, bad[i], out, 3, &n) == MPX_ERR_INVALID_ARG);
    assert(storage.delete_blob(&kv, bad[i]) == MPX_ERR_INVALID_ARG);
  }
  OK(storage.write_blob(&kv, "blob_1-X", data, 3));
  if (dir)
    OK(mpx_kv_storage_init_posix(&kv, dir, &storage));
  assert(storage.read_blob(&kv, "blob_1-X", out, 2, &n) ==
         MPX_ERR_BUFFER_TOO_SMALL);
  OK(storage.read_blob(&kv, "blob_1-X", out, 3, &n));
  assert(n == 3 && !memcmp(data, out, n));
  OK(storage.delete_blob(&kv, "blob_1-X"));
  assert(storage.read_blob(&kv, "blob_1-X", out, 3, &n) == MPX_ERR_NOT_FOUND);
}

static void test_pcm(void) {
  MpxPcmRingAudio ring;
  MpxAudioHal audio;
  OK(mpx_pcm_ring_init(&ring, &audio));
  OK(audio.open_pcm(&ring, 44100, 1));
  OK(audio.set_volume_milli(&ring, 500));
  int16_t samples[MPX_PCM_RING_FRAMES + 1] = {100, -42},
                                        out[MPX_PCM_RING_FRAMES];
  OK(audio.submit_pcm16(&ring, samples, MPX_PCM_RING_FRAMES + 1));
  assert(ring.frames_dropped == 1 &&
         ring.frames_submitted == MPX_PCM_RING_FRAMES);
  assert(mpx_pcm_ring_pop(&ring, out, 2) == 2 && out[0] == 50 && out[1] == -21);
  OK(audio.submit_pcm16(&ring, samples, 2));
  assert(mpx_pcm_ring_pop(&ring, out, MPX_PCM_RING_FRAMES) ==
         MPX_PCM_RING_FRAMES);
  assert(out[MPX_PCM_RING_FRAMES - 1] == -21);
  OK(audio.close(&ring));
  assert(!ring.open && mpx_pcm_ring_pop(&ring, out, 1) == 0);
}

static void test_urls(MpxNetHal *net) {
  MpxUrlParts u;
  uint8_t ip[4];
  OK(mpx_parse_ipv4("192.168.0.255", ip));
  assert(ip[0] == 192 && ip[1] == 168 && ip[2] == 0 && ip[3] == 255);
  const char *bad[] = {"",          ".0.0.0",   "127.01.2.3", "127.0.0",
                       "256.0.0.0", "1.2.3.4.", "1.2.3.4x"};
  for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
    assert(mpx_parse_ipv4(bad[i], ip) == MPX_ERR_PARSE);
  OK(mpx_url_parse("wss://plex.direct?token=1", &u));
  assert(u.port == 443 && u.tls && u.websocket && !strcmp(u.path, "/?token=1"));
  OK(mpx_url_parse("http://127.0.0.1:32400/foo?bar", &u));
  assert(u.port == 32400 && !u.tls && !u.websocket &&
         !strcmp(u.host, "127.0.0.1") && !strcmp(u.path, "/foo?bar"));
  assert(mpx_url_parse("http://a:65536/", &u) == MPX_ERR_PARSE);
  assert(mpx_url_parse("http://a/x\r\ny", &u) == MPX_ERR_PARSE);
#ifndef MPX_ENABLE_TLS
  MpxHttpResponse response;
  uint32_t handle;
  assert(net->http_request(net->ctx, "GET", "https://localhost/", NULL, NULL, 0,
                           NULL, 0, &response) == MPX_ERR_UNSUPPORTED);
  assert(net->ws_connect(net->ctx, "wss://localhost/", &handle) ==
         MPX_ERR_UNSUPPORTED);
#endif
}

static void write_all(int fd, const void *data, size_t n) {
  const uint8_t *p = data;
  while (n) {
    ssize_t sent = send(fd, p, n, 0);
    assert(sent > 0);
    p += sent;
    n -= (size_t)sent;
  }
}
static void send_text(int fd, const char *s) { write_all(fd, s, strlen(s)); }
static void response(int fd, const void *data, size_t len) {
  char header[128];
  snprintf(header, sizeof(header),
           "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\n\r\n", len);
  send_text(fd, header);
  write_all(fd, data, len);
}
static void respond(int fd, const char *s) { response(fd, s, strlen(s)); }

static MpxWsFrame read_frame(int fd, uint8_t *payload, size_t cap) {
  MpxWsFrame f;
  uint8_t frame[1024];
  size_t used;
  for (size_t i = 0; i < sizeof(frame); i++) {
    assert(recv(fd, frame + i, 1, 0) == 1);
    MpxStatus st =
        mpx_ws_decode_frame(frame, i + 1, &f, payload, cap - 1, &used);
    if (st == MPX_ERR_INCOMPLETE)
      continue;
    OK(st);
    assert(f.masked && f.fin);
    payload[f.payload_len] = 0;
    return f;
  }
  abort();
}

static void websocket(int fd, const char *request) {
  const char *key = strstr(request, "Sec-WebSocket-Key: ");
  assert(key && strstr(request, "Upgrade: websocket\r\n"));
  char nonce[25] = {0}, accept[29], header[512];
  memcpy(nonce, key + strlen("Sec-WebSocket-Key: "), 24);
  OK(mpx_ws_compute_accept(nonce, accept, sizeof(accept)));
  int n = snprintf(
      header, sizeof(header),
      "HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nUpgrade: "
      "websocket\r\nSec-WebSocket-Accept: %s\r\n\r\n",
      accept);
  /* Include a complete Ping in the same TCP write as the upgrade. */
  memcpy(header + n, "\x89\x02hi", 4);
  write_all(fd, header, (size_t)n + 4);
  uint8_t data[512];
  MpxWsFrame hello = read_frame(fd, data, sizeof(data));
  assert(hello.opcode == 1 && strstr((char *)data, "\"Hello\"") &&
         strstr((char *)data, "\"room-1\""));
  MpxWsFrame pong = read_frame(fd, data, sizeof(data));
  assert(pong.opcode == 10 && pong.payload_len == 2 && !memcmp(data, "hi", 2));
  send_text(fd, "\x81\x0c{\"Hello\":{}}");
  MpxWsFrame state = read_frame(fd, data, sizeof(data));
  assert(state.opcode == 1 && strstr((char *)data, "\"commandId\":7") &&
         strstr((char *)data, "\"position\":12.345"));
  /* Two fragments exercise the client's continuation assembly. */
  uint8_t out[600];
  size_t used;
  OK(mpx_ws_encode_frame(1, false, 0, data, 10, out, sizeof(out), &used));
  out[0] = 1;
  write_all(fd, out, used);
  OK(mpx_ws_encode_frame(0, false, 0, data + 10, state.payload_len - 10, out,
                         sizeof(out), &used));
  write_all(fd, out, used);
  assert(read_frame(fd, data, sizeof(data)).opcode == 8);
}

static bool handle_request(int fd) {
  char req[4096] = {0};
  size_t used = 0;
  while (!strstr(req, "\r\n\r\n")) {
    ssize_t got = recv(fd, req + used, sizeof(req) - 1 - used, 0);
    assert(got > 0);
    used += (size_t)got;
  }
  assert(strstr(req, " HTTP/1.1\r\nHost: 127.0.0.1:"));
  if (strstr(req, "GET /identity ")) {
    const char body[] = "{\"MediaContainer\":{\"machineIdentifier\":\"server-"
                        "1\",\"version\":\"1.40.0\"}}";
    char chunks[256];
    snprintf(chunks, sizeof(chunks),
             "HTTP/1.1 200 OK\r\nTransfer-Encoding: "
             "chunked\r\n\r\n%zx\r\n%s\r\n0\r\n\r\n",
             strlen(body), body);
    send_text(fd, chunks);
  } else if (strstr(req, "POST /api/v2/pins ")) {
    assert(strstr(req, "X-Plex-Client-Identifier: test-client\r\n"));
    send_text(fd, "HTTP/1.1 201 Created\r\nConnection: "
                  "close\r\n\r\n{\"id\":1,\"code\":\"A12B\"}");
  } else if (strstr(req, "GET /api/v2/pins/1 ")) {
    static bool pending = true;
    respond(fd, pending ? "{\"authToken\":null}"
                        : "{\"authToken\":\"test-token\"}");
    pending = false;
  } else if (strstr(req, "GET /library/sections ")) {
    assert(strstr(req, "X-Plex-Token: test-token\r\n"));
    respond(fd, "{\"MediaContainer\":{\"Directory\":[{\"type\":\"movie\","
                "\"key\":\"1\"}]}}");
  } else if (strstr(req, "GET /library/sections/1/all ")) {
    respond(fd,
            "{\"MediaContainer\":{\"Metadata\":[{\"ratingKey\":\"101\","
            "\"title\":\"Movie\",\"duration\":120000,\"viewOffset\":30000}]}}");
  } else if (strstr(req, "GET /livetv/epg ")) {
    respond(fd, "{\"MediaContainer\":{\"Metadata\":[{\"ratingKey\":\"301\","
                "\"title\":\"On Air\"}]}}");
  } else if (strstr(req, "GET "
                         "/:/"
                         "timeline?ratingKey=101&state=playing&time=1500&"
                         "duration=120000 ")) {
    send_text(fd, "HTTP/1.1 204 No Content\r\n\r\n");
  } else if (strstr(req, "GET /video/:/transcode/universal/start.m3u8?")) {
    assert(strstr(req, "waitForSegments=1&") &&
           (strstr(req, "X-Plex-Token=test-token&offset=1.000 ") ||
            strstr(req, "X-Plex-Token=test-token ")) &&
           strstr(req, "metadata%2F101&"));
    respond(fd,
            "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1000\n/"
            "bad.m3u8\n#EXT-X-STREAM-INF:BANDWIDTH=2000\n/video/index.m3u8\n");
  } else if (strstr(req, "GET /video/index.m3u8 ")) {
    assert(strstr(req, "X-Plex-Token: test-token\r\n"));
    respond(fd, "#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXTINF:2.0,\n/video/"
                "segments/0.ts\n#EXTINF:2,\nsegments/1.ts\n#EXT-X-ENDLIST\n");
  } else if (strstr(req, "GET /video/segments/0.ts ") ||
             strstr(req, "GET /video/segments/1.ts ")) {
    response(fd, clip, clip_len);
  } else if (strstr(req, "GET /audio.wav ")) {
    const uint8_t wav[] = {'R', 'I', 'F', 'F', 40,  0,   0,   0,   'W', 'A',
                           'V', 'E', 'f', 'm', 't', ' ', 16,  0,   0,   0,
                           1,   0,   2,   0,   128, 187, 0,   0,   0,   238,
                           2,   0,   4,   0,   16,  0,   'd', 'a', 't', 'a',
                           4,   0,   0,   0,   0,   64,  0,   192};
    response(fd, wav, sizeof(wav));
  } else if (strstr(req, "GET /ws?X-Plex-Token=test-token ")) {
    websocket(fd, req);
  } else if (strstr(req, "GET /truncated ")) {
    send_text(fd, "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nx");
  } else if (strstr(req, "GET /timeout ")) {
    const struct timespec wait = {0, 200000000};
    nanosleep(&wait, NULL);
    return true;
  } else
    assert(!"unexpected request");
  return false;
}

static pid_t server(char *base, size_t cap) {
  int listener = socket(AF_INET, SOCK_STREAM, 0);
  assert(listener >= 0);
  struct sockaddr_in addr = {.sin_family = AF_INET,
                             .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
  assert(bind(listener, (struct sockaddr *)&addr, sizeof(addr)) == 0);
  socklen_t n = sizeof(addr);
  assert(getsockname(listener, (struct sockaddr *)&addr, &n) == 0 &&
         listen(listener, 8) == 0);
  snprintf(base, cap, "http://127.0.0.1:%u", (unsigned)ntohs(addr.sin_port));
  pid_t child = fork();
  assert(child >= 0);
  if (!child) {
    alarm(15);
    for (;;) {
      int fd = accept(listener, NULL, NULL);
      assert(fd >= 0);
      bool done = handle_request(fd);
      close(fd);
      if (done)
        _exit(0);
    }
  }
  close(listener);
  return child;
}

static MpxStatus read_pcm(void *ctx, uint64_t pos, int16_t *stereo,
                          size_t frames) {
  const Counts *counts = ctx;
  assert(counts->audio && pos == 0 && frames == 48);
  stereo[0] = 123;
  stereo[1] = -123;
  return MPX_OK;
}

static void test_playback(MpxPlexClient *c, const char *base) {
  static MpxMediaPlayer player;
  static MpxPlayerBuffer work;
  MpxMediaHal media;
  MpxPcmRingAudio ring;
  MpxAudioHal audio;
  OK(mpx_pcm_ring_init(&ring, &audio));
  OK(mpx_player_init(&player, c->net, &audio, work.net_buf,
                     sizeof(work.net_buf), &media));
  char url[256];
  snprintf(url, sizeof(url), "%s/video/:/transcode/universal/start.m3u8?foo=1",
           base);
  assert(media.open_stream(&player, MPX_MEDIA_MOVIE, url, 0) ==
         MPX_ERR_PROTOCOL);
  assert(player.state == MPX_PLAYER_IDLE && !ring.open);
  Counts counts = {0};
  player.ts.on_pes = payload;
  player.ts.ctx = &counts;
  OK(mpx_plex_start_playback(c, &media, "101", MPX_MEDIA_MOVIE, 1000));
  assert(strstr(player.url, "&offset=1.000"));
  assert(player.state == MPX_PLAYER_PLAYING && player.segments_fetched == 1 &&
         player.bytes_downloaded > clip_len);
  assert(player.ts.packets_parsed == clip_len / 188 &&
         player.ts.has_first_pts && counts.audio && counts.video);
  assert(ring.open && ring.sample_rate_hz == 48000 && ring.channels == 2);
  OK(mpx_player_step(&player, 10));
  assert(player.position_ms == 1010 && ring.frames_submitted == 480);
  int16_t pcm[960];
  assert(mpx_pcm_ring_pop(&ring, pcm, 480) == 480 && pcm[0] == 0);
  OK(media.pause(&player));
  OK(mpx_player_step(&player, 2000));
  assert(player.position_ms == 1010 && player.state == MPX_PLAYER_PAUSED);
  OK(media.seek_ms(&player, 1499));
  OK(media.set_rate_milli(&player, 5));
  assert(player.rate_milli == 500);
  OK(media.play(&player));
  OK(mpx_player_step(&player, 1));
  OK(mpx_player_step(&player, 1));
  uint64_t pos;
  OK(media.get_position_ms(&player, &pos));
  assert(pos == 1500);
  OK(mpx_plex_report_timeline(c, "101", "playing", pos, 120000));
  OK(media.set_rate_milli(&player, 2500));
  assert(player.rate_milli == 2000);
  OK(mpx_player_step(&player, 750));
  assert(player.position_ms == 3000 && player.segments_fetched == 2 &&
         player.ts.packets_parsed == 2 * clip_len / 188);
  OK(mpx_player_step(&player, 1100));
  assert(player.position_ms == 5000 && player.state == MPX_PLAYER_ENDED);
  OK(media.seek_ms(&player, 1300));
  assert(player.state == MPX_PLAYER_PAUSED && player.position_ms == 1300 &&
         player.segments_fetched == 3);
  OK(media.seek_ms(&player, 0));
  assert(player.position_ms == 0 && player.origin_ms == 0 &&
         !strstr(player.url, "&offset="));
  OK(media.close(&player));
  assert(!ring.open && player.state == MPX_PLAYER_IDLE);
  snprintf(url, sizeof(url), "%s/video/segments/0.ts", base);
  OK(media.open_stream(&player, MPX_MEDIA_MOVIE, url, 0));
  assert(player.ts.packets_parsed == clip_len / 188 &&
         player.bytes_downloaded == clip_len);
  player.read_pcm = read_pcm;
  OK(media.play(&player));
  OK(mpx_player_step(&player, 1));
  assert(mpx_pcm_ring_pop(&ring, pcm, 480) == 48 && pcm[0] == 123 &&
         pcm[1] == -123);
  player.read_pcm = NULL;
  snprintf(url, sizeof(url), "%s/audio.wav", base);
  OK(media.open_stream(&player, MPX_MEDIA_MUSIC, url, 0));
  OK(media.play(&player));
  OK(mpx_player_step(&player, 1));
  assert(mpx_pcm_ring_pop(&ring, pcm, 480) == 1 && pcm[0] == 16384 &&
         pcm[1] == -16384);
  OK(media.close(&player));
}

static void test_sync(MpxPlexClient *c) {
  OK(mpx_plex_ws_connect(c, "room-1"));
  MpxSyncEvent event;
  const struct timespec tick = {0, 1000000};
  /* Poll while the peer waits for our Pong, then consume its Hello. */
  for (int i = 0; i < 2000; i++) {
    c->io_buf[0] = 0;
    assert(mpx_plex_ws_poll(c, 1000, &event) == MPX_ERR_INCOMPLETE);
    if (c->io_buf[0] == '{')
      break;
    nanosleep(&tick, NULL);
  }
  assert(c->io_buf[0] == '{');
  OK(mpx_plex_ws_send_state(c, 7, 12345, true));
  MpxStatus st = MPX_ERR_INCOMPLETE;
  for (int i = 0; i < 2000 && st == MPX_ERR_INCOMPLETE; i++) {
    st = mpx_plex_ws_poll(c, 1100, &event);
    if (st == MPX_ERR_INCOMPLETE)
      nanosleep(&tick, NULL);
  }
  OK(st);
  assert(event.command_id == 7 && event.position_ms == 12345 && event.paused &&
         event.now_ms == 1100);
  OK(mpx_plex_ws_close(c));
  assert(!c->ws_connected);
}

static void test_loopback(void) {
  char base[64], url[128];
  pid_t child = server(base, sizeof(base));
  MpxSockNetContext ctx;
  MpxNetHal net;
  OK(mpx_sock_net_init(&ctx, 0, &net));
  assert(ctx.timeout_ms == 5000);
  test_urls(&net);
  MpxKeyValueStorage kv;
  MpxStorageHal storage;
  OK(mpx_kv_storage_init_ram(&kv, &storage));
  MpxPlexClient client;
  uint8_t buf[4096];
  OK(mpx_plex_init(&client, net, storage, base, "test-client", buf,
                   sizeof(buf)));
  OK(mpx_plex_check_identity(&client));
  assert(!strcmp(client.machine_id, "server-1") &&
         !strcmp(client.server_version, "1.40.0"));
  assert(mpx_plex_load_token(&client) == MPX_ERR_NOT_FOUND);
  OK(mpx_plex_pin_request(&client));
  assert(client.pin_id == 1 && !strcmp(client.pin_code, "A12B"));
  assert(mpx_plex_pin_poll(&client) == MPX_ERR_INCOMPLETE);
  OK(mpx_plex_pin_poll(&client));
  OK(mpx_plex_save_token(&client));
  memset(client.token, 0, sizeof(client.token));
  OK(mpx_plex_load_token(&client));
  assert(!strcmp(client.token, "test-token"));
  static MpxApp app;
  OK(mpx_app_init(&app, NULL, 0));
  assert(!app.shelves[0].items[0].rating_key[0]);
  OK(mpx_plex_fetch_catalog(&client, &app));
  const MpxCatalogItem *item = mpx_app_focused_item(&app);
  assert(app.authenticated && app.screen == MPX_SCREEN_HOME && item);
  assert(!strcmp(item->rating_key, "101") && !strcmp(item->title, "Movie") &&
         item->progress_pct == 25 && item->duration_ms == 120000);
  assert(app.shelves[MPX_MEDIA_LIVE_TV].item_count == 1 &&
         !strcmp(app.shelves[MPX_MEDIA_LIVE_TV].items[0].title, "On Air"));
  test_playback(&client, base);
  test_sync(&client);
  MpxHttpResponse resp;
  snprintf(url, sizeof(url), "%s/truncated", base);
  assert(net.http_request(&ctx, "GET", url, NULL, NULL, 0, buf, sizeof(buf),
                          &resp) == MPX_ERR_INCOMPLETE);
  snprintf(url, sizeof(url), "%s/timeout", base);
  ctx.timeout_ms = 50;
  assert(net.http_request(&ctx, "GET", url, NULL, NULL, 0, buf, sizeof(buf),
                          &resp) == MPX_ERR_TIMEOUT);
  mpx_sock_net_shutdown(&ctx);
  int status;
  assert(waitpid(child, &status, 0) == child && WIFEXITED(status) &&
         WEXITSTATUS(status) == 0);
}

int main(int argc, char **argv) {
  assert(argc == 2);
  alarm(30);
  test_ws();
  test_ts(argv[1]);
  test_pcm();
  test_storage(NULL);
  char dir[] = "mpx-kv-XXXXXX";
  assert(mkdtemp(dir));
  test_storage(dir);
  assert(!rmdir(dir));
  test_loopback();
  puts("PASS: RFC 6455, MPEG-TS, PCM, RAM/file storage, loopback Plex, HLS and "
       "SyncPlay");
  return 0;
}
