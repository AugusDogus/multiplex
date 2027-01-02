#define _POSIX_C_SOURCE 200809L
#include "../src/mpx_sock_internal.h"
#include "mpx_console_io.h"
#include "mpx_player.h"
#include "mpx_http.h"
#include "mpx_loader.h"
#include "mpx_plex.h"
#include "mpx_sock_hal.h"
#include "mpx_ws.h"
#ifdef MPX_ENABLE_TLS
#include "mpx_tls_mbedtls.h"
#include <openssl/ssl.h>
#endif
#include <arpa/inet.h>
#include <assert.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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
      if (m)
        assert(mpx_ws_decode_frame(encoded, len, &f, decoded, n, &used) ==
               MPX_ERR_PROTOCOL);
      MpxStatus (*decode)(const uint8_t *, size_t, MpxWsFrame *, uint8_t *,
                          size_t, size_t *) =
          m ? mpx_ws_decode_client_frame : mpx_ws_decode_frame;
      assert(decode(encoded, len - 1, &f, decoded, n, &used) ==
             MPX_ERR_INCOMPLETE);
      if (n)
        assert(decode(encoded, len, &f, decoded, n - 1, &used) ==
               MPX_ERR_BUFFER_TOO_SMALL);
      OK(decode(encoded, len, &f, decoded, n, &used));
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
  size_t video, audio, seeks;
  uint64_t target;
} Counts;
static void reset_decoder(void *ctx, uint64_t target) {
  Counts *counts = ctx;
  counts->video = counts->audio = 0;
  counts->seeks++;
  counts->target = target;
}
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
  if (dir) {
    /* An empty folder stands in for a file that a rename does not replace, which
     * none is on a PS3 or a Switch. */
    char path[300];
    snprintf(path, sizeof(path), "%s/blob_1-X", dir);
    assert(mkdir(path, 0700) == 0);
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
  if (dir) {
    /* The power went while a new value took the place of this one. */
    char path[300], old[300];
    snprintf(path, sizeof(path), "%s/blob", dir);
    snprintf(old, sizeof(old), "%s/blob.old", dir);
    OK(storage.write_blob(&kv, "blob", data, 3));
    assert(rename(path, old) == 0);
    OK(storage.read_blob(&kv, "blob", out, 3, &n));
    assert(n == 3 && !memcmp(data, out, n));
    OK(storage.write_blob(&kv, "blob", data, 1));
    OK(storage.read_blob(&kv, "blob", out, 3, &n));
    assert(n == 1);
    /* Forgetting it forgets both. */
    OK(storage.delete_blob(&kv, "blob"));
    assert(storage.read_blob(&kv, "blob", out, 3, &n) == MPX_ERR_NOT_FOUND);
    assert(storage.delete_blob(&kv, "blob") == MPX_ERR_NOT_FOUND);
  }
}

/* Hardware that is a little fast or slow, for a long film, at the rate the
 * player is nudged to (1000 is as filmed). Sound comes with the
 * frames of the interface. Every tenth one is late, and every two seconds, as
 * a piece of video arrives, nothing comes for 64 ms. */
static void play_long(unsigned hardware_hz, unsigned chunk, unsigned rate,
                      unsigned minutes) {
  static MpxPcmRingAudio ring;
  static int16_t out[2048 * 2], in[MPX_PCM_RING_FRAMES * 2];
  MpxAudioHal hal;
  OK(mpx_pcm_ring_init(&ring, &hal));
  OK(hal.open_pcm(hal.ctx, 48000, 2));
  for (size_t i = 0; i < MPX_PCM_RING_FRAMES * 2; ++i)
    in[i] = 1000;
  uint64_t submitted = 0, played = 0, silent = 0;
  int biggest_step = 0;
  int16_t last = 1000;
  for (uint64_t us = 0; us < UINT64_C(60000000) * minutes; us += 1000) {
    const uint64_t due = us * 48 * rate / 1000000;
    if (us % 16000 == 0 && us / 16000 % 10 != 0 && us % 2000000 >= 64000) {
      OK(hal.submit_pcm16(hal.ctx, in, (size_t)(due - submitted)));
      submitted = due;
    }
    if (played + chunk <= us * hardware_hz / 1000000) {
      const size_t sound = mpx_pcm_ring_play(&ring, out, chunk);
      played += chunk;
      silent += us > 1000000 ? chunk - sound : 0;
      for (size_t i = 0; i < sound; ++i) {
        const int step = out[i * 2] > last ? out[i * 2] - last : last - out[i * 2];
        biggest_step = step > biggest_step ? step : biggest_step;
        last = out[i * 2];
      }
    }
  }
  printf("  %u Hz in buffers of %u at %u for %u min: %llu silent, dry %u times, "
         "%llu dropped\n",
         hardware_hz, chunk, rate, minutes, (unsigned long long)silent, ring.times_dry,
         (unsigned long long)ring.frames_dropped);
  fflush(stdout);
  assert(silent == 0 && ring.times_dry == 0 && ring.frames_dropped == 0);
  assert(biggest_step == 0);
}

/* The last sound of a song comes out whole and at its own pitch, and drain says
 * so once the hardware has played it: it holds one chunk while it asks for the
 * next. */
static void test_song_end(unsigned chunk) {
  static MpxPcmRingAudio ring;
  static int16_t in[960 * 2], out[2048 * 2];
  MpxAudioHal hal;
  OK(mpx_pcm_ring_init(&ring, &hal));
  OK(hal.open_pcm(hal.ctx, 48000, 2));
  for (size_t i = 0; i < 960 * 2; ++i)
    in[i] = 1000;
  uint64_t asked = 0;
  for (unsigned ms = 0; ms < 3000; ms += 20) {
    OK(hal.submit_pcm16(hal.ctx, in, 960));
    for (; asked + chunk <= (uint64_t)ms * 48; asked += chunk)
      (void)mpx_pcm_ring_play(&ring, out, chunk);
  }
  const unsigned left =
      atomic_load(&ring.write_pos) - atomic_load(&ring.read_pos);
  assert(left > 4000);
  uint64_t tail = 0;
  unsigned chunks = 0, after = 0;
  while (hal.drain(hal.ctx)) {
    const size_t n = mpx_pcm_ring_play(&ring, out, chunk);
    tail += n;
    chunks++;
    after = n ? 0 : after + 1;
    assert(chunks < 100);
  }
  printf("  a song's end in buffers of %u: %u frames left, %llu heard, then %u "
         "silent buffers\n",
         chunk, left, (unsigned long long)tail, after);
  fflush(stdout);
  assert(tail + 8 >= left && tail <= left + 8 && after == 2);
  assert(chunks == (left + chunk - 1) / chunk + 2);
  const uint32_t dry = ring.times_dry;
  OK(hal.close(hal.ctx));
  assert(ring.frames_cut <= 1 && dry == 0);
  /* A skip by hand cuts, and says how much. */
  OK(hal.open_pcm(hal.ctx, 48000, 2));
  OK(hal.submit_pcm16(hal.ctx, in, 960));
  const uint64_t cut = ring.frames_cut;
  OK(hal.close(hal.ctx));
  assert(ring.frames_cut == cut + 960);
}

static void test_pcm_play(void) {
  test_song_end(1024);
  test_song_end(2048);

  play_long(48043, 1024, 1000, 20); /* GameCube and Wii. */
  play_long(47950, 1024, 1000, 20);
  play_long(48000, 2048, 1000, 20); /* Dreamcast. */
  play_long(48100, 2048, 1000, 20);
  play_long(48043, 1024, 990, 5); /* A channel with little in reserve. */
  play_long(48043, 2048, 990, 5);
  play_long(48043, 1024, 980, 1); /* A room that is ahead, or behind. */
  play_long(47950, 1024, 1020, 1);
  play_long(48000, 1024, 1030, 3); /* As far as a room nudges. */
  play_long(48000, 2048, 970, 3);

  /* A queue that ran out is silent until some sound has gathered. */
  static MpxPcmRingAudio ring;
  MpxAudioHal hal;
  int16_t in[5200 * 2], out[1024 * 2];
  for (size_t i = 0; i < 5200 * 2; ++i)
    in[i] = 7;
  OK(mpx_pcm_ring_init(&ring, &hal));
  OK(hal.open_pcm(hal.ctx, 48000, 2));
  out[0] = 5;
  assert(mpx_pcm_ring_play(&ring, out, 1024) == 0 && out[0] == 0);
  OK(hal.submit_pcm16(hal.ctx, in, 1000));
  assert(mpx_pcm_ring_play(&ring, out, 1024) == 0);
  OK(hal.submit_pcm16(hal.ctx, in, 5200));
  assert(mpx_pcm_ring_play(&ring, out, 1024) == 1024 && out[0] == 7 &&
         out[2047] == 7);
  /* The start of a song is all played, even if it came at once. */
  const unsigned at = atomic_load(&ring.read_pos);
  assert(at >= 1000 && at <= 1050);
  for (int i = 0; i < 8; ++i)
    (void)mpx_pcm_ring_play(&ring, out, 1024);
  assert(ring.times_dry == 1);
  /* After a gap, what is late is skipped. */
  for (int i = 0; i < 3; ++i)
    OK(hal.submit_pcm16(hal.ctx, in, 5200));
  assert(mpx_pcm_ring_play(&ring, out, 1024) == 1024);
  const unsigned left = atomic_load(&ring.write_pos) - atomic_load(&ring.read_pos);
  assert(left > 5000 && left < 5200);
  OK(hal.close(hal.ctx));
  assert(mpx_pcm_ring_play(&ring, out, 1024) == 0 && out[0] == 0);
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
  MpxHttpResponse response;
  uint32_t handle;
  assert(net->http_request(net->ctx, "GET", "https://localhost/", NULL, NULL, 0,
                           NULL, 0, &response) == MPX_ERR_UNSUPPORTED);
  assert(net->ws_connect(net->ctx, "wss://localhost/", &handle) ==
         MPX_ERR_UNSUPPORTED);
}

#ifdef MPX_ENABLE_TLS
/* Used only in the forked, single-connection test server. */
static SSL *peer;
#endif

static ssize_t read_peer(int fd, void *buf, size_t cap) {
#ifdef MPX_ENABLE_TLS
  if (peer)
    return SSL_read(peer, buf, (int)cap);
#endif
  return recv(fd, buf, cap, 0);
}

static void write_all(int fd, const void *data, size_t n) {
  const uint8_t *p = data;
  while (n) {
    ssize_t sent;
#ifdef MPX_ENABLE_TLS
    if (peer)
      sent = SSL_write(peer, p, (int)n);
    else
#endif
      sent = send(fd, p, n, 0);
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
    assert(read_peer(fd, frame + i, 1) == 1);
    MpxStatus st =
        mpx_ws_decode_client_frame(frame, i + 1, &f, payload, cap - 1, &used);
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
  if (strstr(request, "GET /masked ")) {
    memcpy(header + n, "\x81\x81\x01\x02\x03\x04y", 7);
    write_all(fd, header, (size_t)n + 7);
    return;
  }
  if (strstr(request, "GET /ws ")) {
    write_all(fd, header, (size_t)n);
    uint8_t payload[32];
    assert(read_frame(fd, payload, sizeof(payload)).opcode == MPX_WS_TEXT);
    assert(!strcmp((char *)payload, "hello"));
    send_text(fd, "\x81\x02ok");
    assert(read_frame(fd, payload, sizeof(payload)).opcode == MPX_WS_CLOSE);
    return;
  }
  if (strstr(request, "GET /ws?X-Plex-Token=silent ")) {
    static bool reconnect;
    write_all(fd, header, (size_t)n);
    uint8_t data[512], frame[512];
    assert(read_frame(fd, data, sizeof(data)).opcode == MPX_WS_TEXT);
    assert(strstr((char *)data, "\"Hello\""));
    assert(read_frame(fd, data, sizeof(data)).opcode == MPX_WS_TEXT);
    assert(!strcmp((char *)data, "{\"List\":{}}"));
    send_text(fd, "\x81\x0c{\"Hello\":{}}");
    if (!reconnect) {
      reconnect = true;
      assert(read_frame(fd, data, sizeof(data)).opcode == MPX_WS_TEXT);
      assert(strstr((char *)data, "\"commandId\":9"));
      /* Read silently until the watchdog closes the connection. */
      assert(read_frame(fd, data, sizeof(data)).opcode == MPX_WS_TEXT);
      assert(!strcmp((char *)data, "{\"Ping\":1100}"));
    } else {
      const char replay[] = "{\"State\":{\"commandId\":7,\"playstate\":{"
                            "\"paused\":false,\"position\":12.5}}}";
      size_t len;
      OK(mpx_ws_encode_frame(MPX_WS_TEXT, false, 0, (const uint8_t *)replay,
                             sizeof(replay) - 1, frame, sizeof(frame), &len));
      write_all(fd, frame, len);
    }
    assert(read_frame(fd, data, sizeof(data)).opcode == MPX_WS_CLOSE);
    return;
  }
  /* Include a complete Ping in the same TCP write as the upgrade. */
  memcpy(header + n, "\x89\x02hi", 4);
  write_all(fd, header, (size_t)n + 4);
  uint8_t data[512];
  MpxWsFrame hello = read_frame(fd, data, sizeof(data));
  assert(hello.opcode == 1 && strstr((char *)data, "\"Hello\"") &&
         strstr((char *)data, "\"room-1\""));
  MpxWsFrame list_req = read_frame(fd, data, sizeof(data));
  assert(list_req.opcode == 1 && !strcmp((char *)data, "{\"List\":{}}"));
  MpxWsFrame pong = read_frame(fd, data, sizeof(data));
  assert(pong.opcode == 10 && pong.payload_len == 2 && !memcmp(data, "hi", 2));
  send_text(fd, "\x81\x0c{\"Hello\":{}}");
  MpxWsFrame state = read_frame(fd, data, sizeof(data));
  assert(state.opcode == 1 && strstr((char *)data, "\"commandId\":7") &&
         strstr((char *)data, "\"ignoringOnTheFly\":{\"client\":7}") &&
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

static size_t repeats(void) { return 1048576 / clip_len + 1; }

static void large_segment(int fd) {
  send_text(fd, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n");
  char length[32];
  snprintf(length, sizeof(length), "%zx\r\n", clip_len);
  for (size_t i = 0; i < repeats(); i++) {
    send_text(fd, length);
    write_all(fd, clip, clip_len);
    send_text(fd, "\r\n");
  }
  send_text(fd, "0\r\n\r\n");
}

static void library_page(int fd, const char *req) {
  unsigned start, count;
  assert(sscanf(req,
                "GET /library/sections/1/all?type=1&X-Plex-Container-Start=%u"
                "&X-Plex-Container-Size=%u&",
                &start, &count) == 2);
  assert(count == MPX_APP_SHELF_PAGE && start <= 1000);
  /* Rows come without what no tile shows. */
  assert(strstr(req, "&excludeElements=Media,Genre,"));
  char body[2048] = "{\"MediaContainer\":{\"totalSize\":1000,\"Metadata\":[";
  for (unsigned i = start; i < start + count && i < 1000; ++i) {
    size_t len = strlen(body);
    int n = snprintf(body + len, sizeof(body) - len,
                     "%s{\"ratingKey\":\"%u\",\"title\":\"Movie\","
                     "\"duration\":120000,\"viewOffset\":30000}",
                     i == start ? "" : ",", 101 + i);
    assert(n > 0 && (size_t)n + 4 <= sizeof(body) - len);
  }
  strcat(body, "]}}");
  respond(fd, body);
}

static bool handle_request(int fd) {
  static unsigned stops;
  static char decided[2048];
  char req[4096] = {0};
  size_t used = 0;
  while (!strstr(req, "\r\n\r\n")) {
    ssize_t got = read_peer(fd, req + used, sizeof(req) - 1 - used);
    assert(got > 0);
    used += (size_t)got;
  }
  const char *host = strstr(req, " HTTP/1.1\r\nHost: ");
  assert(host);
  if (strstr(req, "GET /identity ")) {
    assert(!strstr(req, "X-Plex-Token"));
    if (strstr(host, "Host: other.test:")) {
      respond(fd,
              "<MediaContainer machineIdentifier=\"server-2\" version=\"2\"/>");
      return false;
    }
    const char body[] = "{\"MediaContainer\":{\"machineIdentifier\":\"server-"
                        "1\",\"version\":\"1.40.0\"}}";
    char chunks[256];
    snprintf(chunks, sizeof(chunks),
             "HTTP/1.1 200 OK\r\nTransfer-Encoding: "
             "chunked\r\n\r\n%zx\r\n%s\r\n0\r\n\r\n",
             strlen(body), body);
    send_text(fd, chunks);
  } else if (strstr(req,
                    "GET /api/v2/resources?includeHttps=1&includeRelay=1 ")) {
    assert(strstr(req, "X-Plex-Token: test-token\r\n"));
    const char *authority = strstr(host, "Host: auth.test:");
    assert(authority);
    unsigned port;
    assert(sscanf(authority, "Host: auth.test:%u", &port) == 1);
    char resources[512];
    snprintf(resources, sizeof(resources),
             "[{\"provides\":\"server,controller\",\"clientIdentifier\":"
             "\"server-1\",\"accessToken\":\"pms-token\",\"connections\":["
             "{\"uri\":\"http://other.test:%u\"},"
             "{\"uri\":\"http://127.0.0.1:%u\"}]}]",
             port, port);
    respond(fd, resources);
  } else if (strstr(req, "POST /api/v2/pins ")) {
    assert(strstr(host, "Host: auth.test:") && !strstr(req, "X-Plex-Token"));
    assert(strstr(req, "X-Plex-Client-Identifier: test-client\r\n"));
    send_text(fd, "HTTP/1.1 201 Created\r\nConnection: "
                  "close\r\n\r\n{\"id\":1,\"code\":\"A12B\"}");
  } else if (strstr(req, "GET /api/v2/pins/1 ")) {
    assert(strstr(host, "Host: auth.test:") && !strstr(req, "X-Plex-Token"));
    static bool pending = true;
    respond(fd, pending ? "{\"authToken\":null}"
                        : "{\"authToken\":\"test-token\"}");
    pending = false;
  } else if (strstr(req, "GET /api/v2/user?")) {
    assert(strstr(host, "Host: auth.test:"));
    send_text(fd, "HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n");
  } else if (strstr(req, "GET /library/sections ")) {
    assert(strstr(host, "Host: 127.0.0.1:"));
    if (strstr(req, "X-Plex-Token: stale\r\n")) {
      send_text(fd, "HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n");
      return false;
    }
    assert(strstr(req, "X-Plex-Token: pms-token\r\n") ||
           strstr(req, "X-Plex-Token: expired-page\r\n"));
    respond(fd, "{\"MediaContainer\":{\"Directory\":[{\"type\":\"movie\","
                "\"key\":\"1\"}]}}");
  } else if (strstr(req, "GET /library/sections/1/all")) {
    if (strstr(req, "X-Plex-Token: expired-page\r\n"))
      send_text(fd, "HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n");
    else
      library_page(fd, req);
  } else if (strstr(req, "GET /livetv/dvrs ")) {
    send_text(fd, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n");
  } else if (strstr(req, "GET "
                         "/:/"
                         "timeline?ratingKey=101&state=playing&time=1500&"
                         "duration=120000 ")) {
    send_text(fd, "HTTP/1.1 204 No Content\r\n\r\n");
  } else if (strstr(req, "GET /video/:/transcode/universal/decision?")) {
    const char *query = strstr(req, "decision?hasMDE=1&");
    assert(query && strstr(req, "X-Plex-Platform: Web\r\n"));
    query += strlen("decision?hasMDE=1&");
    snprintf(decided, sizeof(decided), "%.*s", (int)strcspn(query, " "), query);
    respond(fd, "{\"MediaContainer\":{\"generalDecisionCode\":1001}}");
  } else if (strstr(req, "GET /video/:/transcode/universal/start.m3u8?")) {
    /* As a real PMS: 400 until this very query has been decided. */
    const char *query = strstr(req, "start.m3u8?") + strlen("start.m3u8?");
    assert(strstr(req, "X-Plex-Platform: Web\r\n") &&
           strstr(req, "&audioCodec=aac&replace=true)") &&
           strstr(req, "&directStreamAudio=0&"));
    if (strlen(decided) != strcspn(query, " ") ||
        strncmp(decided, query, strlen(decided))) {
      send_text(fd, "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n");
      return false;
    }
    if (strstr(req, "X-Plex-Token=expired-playlist ")) {
      send_text(fd, "HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n");
      return false;
    }
    if (strstr(req, "X-Plex-Token=expired-segment ")) {
      respond(fd, "#EXTM3U\n#EXTINF:2,\n/expired.ts\n#EXT-X-ENDLIST\n");
      return false;
    }
    assert(strstr(req, "waitForSegments=1&") &&
           (strstr(req, "X-Plex-Token=pms-token&offset=1.000 ") ||
            strstr(req, "X-Plex-Token=pms-token ")) &&
           strstr(req, "metadata%2F101&"));
    respond(fd,
            "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1000\n/"
            "bad.m3u8\n#EXT-X-STREAM-INF:BANDWIDTH=2000\n/video/index.m3u8\n");
  } else if (strstr(req,
                    "GET "
                    "/video/:/transcode/universal/stop?session=test-client ")) {
    if (strstr(req, "X-Plex-Token: pms-token\r\n")) {
      if (++stops == 1) {
        send_text(fd, "HTTP/1.1 503 Unavailable\r\nContent-Length: 0\r\n\r\n");
        return false;
      }
    } else if (strstr(req, "X-Plex-Token: expired-playlist\r\n")) {
      send_text(fd, "HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n");
      return false;
    } else
      assert(strstr(req, "X-Plex-Token: expired-segment\r\n"));
    send_text(fd, "HTTP/1.1 204 No Content\r\n\r\n");
  } else if (strstr(req, "GET /expired.ts ")) {
    assert(strstr(req, "X-Plex-Token: expired-segment\r\n"));
    send_text(fd, "HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n");
  } else if (strstr(req, "GET /later-null.m3u8 ")) {
    respond(fd, "#EXTM3U\n#EXTINF:2,\n/video/segments/0.ts\n"
                "#EXTINF:2,\n/null.ts\n#EXT-X-ENDLIST\n");
  } else if (strstr(req, "GET /retry.m3u8 ")) {
    respond(fd, "#EXTM3U\n#EXTINF:2,\n/video/segments/0.ts\n"
                "#EXTINF:2,\n/retry.ts\n#EXT-X-ENDLIST\n");
  } else if (strstr(req, "GET /retry.ts ")) {
    static unsigned attempt;
    ++attempt;
    if (attempt <= 2) {
      char header[128];
      snprintf(header, sizeof(header),
               "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\n\r\n", clip_len);
      send_text(fd, header);
      write_all(fd, clip, clip_len - 1);
      if (attempt == 2) {
        /* Stall until the client times out and closes its descriptor. */
        char byte;
        assert(read_peer(fd, &byte, 1) == 0);
      }
    } else if (attempt == 3) {
      /* HTTP is complete, but the last transport packet is short. */
      response(fd, clip, clip_len - 1);
    } else {
      response(fd, clip, clip_len);
    }
  } else if (strstr(req, "GET /continuation.m3u8 ")) {
    respond(fd, "#EXTM3U\n#EXTINF:2,\n/video/segments/0.ts\n"
                "#EXTINF:2,\n/continuation.ts\n#EXT-X-ENDLIST\n");
  } else if (strstr(req, "GET /continuation.ts ")) {
    uint8_t packet[188] = {0x47, 0x01, 0x00, 0x10};
    response(fd, packet, sizeof(packet));
  } else if (strstr(req, "GET /large.m3u8 ")) {
    respond(fd, "#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXTINF:2,\n/"
                "large.ts\n#EXT-X-ENDLIST\n");
  } else if (strstr(req, "GET /large.ts ")) {
    large_segment(fd);
  } else if (strstr(req, "GET /null.m3u8 ")) {
    respond(fd, "#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXTINF:2,\n/"
                "null.ts\n#EXT-X-ENDLIST\n");
  } else if (strstr(req, "GET /null.ts ")) {
    uint8_t packet[188] = {0x47, 0x1f, 0xff, 0x10};
    response(fd, packet, sizeof(packet));
  } else if (strstr(req, "GET /empty.ts ")) {
    respond(fd, "");
  } else if (strstr(req, "GET /video/index.m3u8 ")) {
    assert(strstr(req, "X-Plex-Token: pms-token\r\n"));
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
    assert(strstr(host, "Host: sync.test:"));
    websocket(fd, req);
  } else if (strstr(req, "GET /masked ") || strstr(req, "GET /ws ") ||
             strstr(req, "GET /ws?X-Plex-Token=silent ")) {
    websocket(fd, req);
  } else if (strstr(req, "GET /truncated ")) {
    send_text(fd, "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nx");
  } else if (strstr(req, "GET /timeout ")) {
    assert(stops == 2);
    const struct timespec wait = {0, 200000000};
    nanosleep(&wait, NULL);
    return true;
  } else
    assert(!"unexpected request");
  return false;
}

static int listen_local(unsigned *port) {
  int listener = socket(AF_INET, SOCK_STREAM, 0);
  assert(listener >= 0);
  struct sockaddr_in addr = {.sin_family = AF_INET,
                             .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
  assert(bind(listener, (struct sockaddr *)&addr, sizeof(addr)) == 0);
  socklen_t n = sizeof(addr);
  assert(getsockname(listener, (struct sockaddr *)&addr, &n) == 0 &&
         listen(listener, 8) == 0);
  *port = ntohs(addr.sin_port);
  return listener;
}

static pid_t server(unsigned *port) {
  int listener = listen_local(port);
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

static void expect_ask(int fd, const char *line, const char *connection) {
  char ask[1024];
  size_t n = 0;
  while (n < 4 || memcmp(ask + n - 4, "\r\n\r\n", 4)) {
    assert(n + 1 < sizeof(ask) && recv(fd, ask + n, 1, 0) == 1);
    n++;
  }
  ask[n] = 0;
  assert(!strncmp(ask, line, strlen(line)) && strstr(ask, connection));
}

/* Which requests share a connection. */
static void kept_server(int listener) {
  static const char ok[] = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok";
  char byte;
  alarm(15);
  int fd = accept(listener, NULL, NULL);
  assert(fd >= 0);
  expect_ask(fd, "GET /1 ", "Connection: keep-alive\r\n");
  send_text(fd, ok);
  expect_ask(fd, "GET /2 ", "Connection: keep-alive\r\n");
  send_text(fd, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                "2\r\nok\r\n0\r\n\r\n");
  expect_ask(fd, "GET /3 ", "");
  send_text(fd, ok);
  close(fd);

  /* Closed while it was kept: the next one is asked again on another. */
  fd = accept(listener, NULL, NULL);
  expect_ask(fd, "GET /4 ", "");
  send_text(fd, "HTTP/1.1 200 OK\r\nConnection: close\r\n"
                "Content-Length: 2\r\n\r\nok");
  assert(recv(fd, &byte, 1, 0) == 0);
  close(fd);

  fd = accept(listener, NULL, NULL);
  expect_ask(fd, "GET /5 ", "");
  send_text(fd, ok);
  /* A change to the server has a connection of its own. */
  assert(recv(fd, &byte, 1, 0) == 0);
  close(fd);
  fd = accept(listener, NULL, NULL);
  expect_ask(fd, "PUT /6 ", "Connection: close\r\n");
  send_text(fd, ok);
  close(fd);

  /* More than the answer: nobody knows where the next one would begin. */
  fd = accept(listener, NULL, NULL);
  expect_ask(fd, "GET /7 ", "");
  send_text(fd, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok?");
  assert(recv(fd, &byte, 1, 0) == 0);
  close(fd);

  /* One that is refused has been answered, and is not asked twice. */
  fd = accept(listener, NULL, NULL);
  expect_ask(fd, "GET /8 ", "");
  send_text(fd, ok);
  expect_ask(fd, "GET /9 ", "");
  send_text(fd, "HTTP/1.1 200 OK\r\nContent-Length: 9\r\n\r\nok");
  close(fd);
}

static void test_kept_connection(void) {
  unsigned port;
  int listener = listen_local(&port), status;
  pid_t child = fork();
  assert(child >= 0);
  if (!child) {
    kept_server(listener);
    _exit(0);
  }
  close(listener);
  static MpxSockNetContext ctx;
  MpxNetHal net;
  OK(mpx_sock_net_init(&ctx, 2000, &net));
  for (unsigned i = 1; i <= 9; ++i) {
    char url[64];
    uint8_t buf[16];
    MpxHttpResponse resp;
    snprintf(url, sizeof(url), "http://127.0.0.1:%u/%u", port, i);
    const MpxStatus st =
        net.http_request(net.ctx, i == 6 ? "PUT" : "GET", url, NULL, NULL, 0, buf,
                         sizeof(buf), &resp);
    assert(st == (i == 9 ? MPX_ERR_INCOMPLETE : MPX_OK));
    assert(i == 9 || (resp.body_len == 2 && !memcmp(buf, "ok", 2)));
  }
  assert(!ctx.kept.open);
  mpx_sock_net_shutdown(&ctx);
  assert(waitpid(child, &status, 0) == child && WIFEXITED(status) &&
         WEXITSTATUS(status) == 0);
}

/* A connection can die without a word. A piece of a film is asked for again on
 * another after a while, and one that breaks off is given up as soon. */
static void test_silent_connection(void) {
  unsigned port;
  int listener = listen_local(&port), status;
  pid_t child = fork();
  assert(child >= 0);
  if (!child) {
    alarm(15);
    static const char ok[] = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok";
    int fd = accept(listener, NULL, NULL);
    expect_ask(fd, "GET /1 ", "");
    send_text(fd, ok);
    expect_ask(fd, "GET /2 ", ""); /* Never answered. */
    int next = accept(listener, NULL, NULL);
    expect_ask(next, "GET /2 ", "");
    send_text(next, ok);
    /* One that is only slow gets its time, on one connection more at most. */
    expect_ask(next, "GET /3 ", "");
    int last = accept(listener, NULL, NULL);
    expect_ask(last, "GET /3 ", "");
    nanosleep(&(struct timespec){0, 350000000L}, NULL);
    send_text(last, ok);
    expect_ask(last, "GET /4 ", "");
    send_text(last, "HTTP/1.1 200 OK\r\nContent-Length: 9\r\n\r\nok");
    /* Without the limit there is one long wait. */
    int own = accept(listener, NULL, NULL);
    expect_ask(own, "GET /5 ", "");
    nanosleep(&(struct timespec){0, 500000000L}, NULL);
    send_text(own, ok);
    _exit(0);
  }
  close(listener);
  static MpxSockNetContext ctx;
  MpxNetHal net;
  OK(mpx_sock_net_init(&ctx, 5000, &net));
  mpx_sock_set_quiet(200);
  static const struct {
    MpxStatus st;
    uint64_t least_ms, most_ms;
  } want[] = {{MPX_OK, 0, 150},
              {MPX_OK, 200, 500},
              {MPX_OK, 550, 900},
              {MPX_ERR_TIMEOUT, 200, 500},
              {MPX_OK, 500, 900}};
  for (unsigned i = 1; i <= 5; ++i) {
    char url[64];
    uint8_t buf[16];
    MpxHttpResponse resp;
    snprintf(url, sizeof(url), "http://127.0.0.1:%u/%u", port, i);
    if (i == 5)
      mpx_sock_set_quiet(0);
    const uint64_t began = mpx_sock_now_ms();
    const MpxStatus st = net.http_request(net.ctx, "GET", url, NULL, NULL, 0, buf,
                                          sizeof(buf), &resp);
    const uint64_t took = mpx_sock_now_ms() - began;
    printf("  silent connection, request %u: status %d after %llu ms\n", i,
           (int)st, (unsigned long long)took);
    fflush(stdout);
    assert(st == want[i - 1].st && took >= want[i - 1].least_ms &&
           took <= want[i - 1].most_ms);
  }
  mpx_sock_net_shutdown(&ctx);
  assert(waitpid(child, &status, 0) == child && WIFEXITED(status) &&
         WEXITSTATUS(status) == 0);
}

/* Some servers say that they have waited long enough before they hang up. That
 * is not the answer to the next request. */
static void test_idle_goodbye(void) {
  unsigned port;
  int listener = listen_local(&port), status;
  pid_t child = fork();
  assert(child >= 0);
  if (!child) {
    alarm(15);
    static const char ok[] = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok";
    int fd = accept(listener, NULL, NULL);
    expect_ask(fd, "GET /1 ", "");
    send_text(fd, ok);
    send_text(fd, "HTTP/1.1 408 Request Timeout\r\nContent-Length: 0\r\n"
                  "Connection: close\r\n\r\n");
    int next = accept(listener, NULL, NULL);
    expect_ask(next, "GET /2 ", "");
    send_text(next, ok);
    close(next);
    close(fd);
    _exit(0);
  }
  close(listener);
  static MpxSockNetContext ctx;
  MpxNetHal net;
  OK(mpx_sock_net_init(&ctx, 2000, &net));
  for (unsigned i = 1; i <= 2; ++i) {
    char url[64];
    uint8_t buf[16];
    MpxHttpResponse resp;
    snprintf(url, sizeof(url), "http://127.0.0.1:%u/%u", port, i);
    OK(net.http_request(net.ctx, "GET", url, NULL, NULL, 0, buf, sizeof(buf),
                        &resp));
    assert(resp.status_code == 200);
    const struct timespec idle = {0, 50000000};
    nanosleep(&idle, NULL);
  }
  mpx_sock_net_shutdown(&ctx);
  assert(waitpid(child, &status, 0) == child && WIFEXITED(status) &&
         WEXITSTATUS(status) == 0);
}

/* TLS in name only, with a session that is gone once the backend is. */
typedef struct PlainTls {
  MpxTlsOps ops;
  struct {
    intptr_t fd;
    bool open;
  } session;
} PlainTls;

static MpxStatus plain_connect(void *ctx, intptr_t fd, const char *host,
                               uint32_t ms, void **session) {
  PlainTls *tls = ctx;
  (void)host;
  (void)ms;
  assert(!tls->session.open);
  tls->session.fd = fd;
  tls->session.open = true;
  *session = &tls->session;
  return MPX_OK;
}

static MpxStatus plain_send(void *ctx, void *session, const uint8_t *buf,
                            size_t len, uint32_t ms, size_t *sent) {
  PlainTls *tls = ctx;
  assert(session == &tls->session && tls->session.open);
  return mpx_sock_write(tls->session.fd, buf, len, mpx_sock_now_ms() + ms, sent);
}

static MpxStatus plain_recv(void *ctx, void *session, uint8_t *buf, size_t cap,
                            uint32_t ms, size_t *got) {
  PlainTls *tls = ctx;
  assert(session == &tls->session && tls->session.open);
  return mpx_sock_read(tls->session.fd, buf, cap,
                       ms ? mpx_sock_now_ms() + ms : 0, got);
}

static void plain_close(void *ctx, void *session) {
  PlainTls *tls = ctx;
  assert(session == &tls->session && tls->session.open);
  tls->session.open = false;
}

static PlainTls *plain_tls(void) {
  PlainTls *tls = calloc(1, sizeof(*tls));
  assert(tls);
  tls->ops = (MpxTlsOps){tls,        plain_connect, plain_send,
                          plain_recv, plain_close,   NULL};
  return tls;
}

/* The app starts over with a new TLS backend when the last server is gone. The
 * connection it kept must not outlive the old one. */
static void test_detached_tls(void) {
  unsigned port;
  int listener = listen_local(&port), status;
  pid_t child = fork();
  assert(child >= 0);
  if (!child) {
    alarm(15);
    char byte;
    for (unsigned i = 0; i < 2; ++i) {
      int fd = accept(listener, NULL, NULL);
      expect_ask(fd, "GET /1 ", "");
      send_text(fd, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
      assert(recv(fd, &byte, 1, 0) == 0); /* Closed, not left behind. */
      close(fd);
    }
    _exit(0);
  }
  close(listener);
  static MpxSockNetContext ctx;
  MpxNetHal net;
  char url[64];
  uint8_t buf[16];
  MpxHttpResponse resp;
  snprintf(url, sizeof(url), "https://127.0.0.1:%u/1", port);
  OK(mpx_sock_net_init(&ctx, 2000, &net));
  for (unsigned i = 0; i < 2; ++i) {
    PlainTls *tls = plain_tls();
    ctx.tls_ops = &tls->ops;
    OK(net.http_request(net.ctx, "GET", url, NULL, NULL, 0, buf, sizeof(buf),
                        &resp));
    assert(ctx.kept.open);
    mpx_sock_net_detach_tls(&ctx);
    assert(!ctx.tls_ops);
    free(tls); /* AddressSanitizer sees who still uses it. */
  }
  mpx_sock_net_shutdown(&ctx);
  assert(waitpid(child, &status, 0) == child && WIFEXITED(status) &&
         WEXITSTATUS(status) == 0);
}

/* Plex counts a view for each GET of /:/scrobble, and by where a title stopped. A
 * server that did that and then closed without a word is not told again. */
static void scrobble_server(int listener) {
  static const char ok[] = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok";
  char byte;
  alarm(15);
  static const char *const once[] = {"GET /:/scrobble?", "GET /:/unscrobble?",
                                     "GET /:/timeline?ratingKey=42&state=stopped"};
  for (unsigned i = 0; i < 3; ++i) {
    int fd = accept(listener, NULL, NULL);
    assert(fd >= 0);
    expect_ask(fd, "GET /1 ", "Connection: keep-alive\r\n");
    send_text(fd, ok);
    assert(recv(fd, &byte, 1, 0) == 0); /* Not over this one. */
    close(fd);
    fd = accept(listener, NULL, NULL);
    expect_ask(fd, once[i], "Connection: close\r\n");
    close(fd);
  }
  struct pollfd more = {listener, POLLIN, 0};
  assert(poll(&more, 1, 300) == 0);
}

static void test_one_scrobble(void) {
  unsigned port;
  int listener = listen_local(&port), status;
  pid_t child = fork();
  assert(child >= 0);
  if (!child) {
    scrobble_server(listener);
    _exit(0);
  }
  close(listener);
  static MpxSockNetContext ctx;
  MpxNetHal net;
  MpxPlexClient client;
  uint8_t io[1024], buf[16];
  char url[64];
  MpxHttpResponse resp;
  OK(mpx_sock_net_init(&ctx, 2000, &net));
  snprintf(url, sizeof(url), "http://127.0.0.1:%u", port);
  OK(mpx_plex_init(&client, net, (MpxStorageHal){0}, url, "once", io,
                   sizeof(io)));
  strcpy(client.token, "test-token");
  snprintf(url, sizeof(url), "http://127.0.0.1:%u/1", port);
  for (unsigned i = 0; i < 3; ++i) {
    OK(net.http_request(net.ctx, "GET", url, NULL, NULL, 0, buf, sizeof(buf),
                        &resp));
    assert(ctx.kept.open);
    assert((i == 0   ? mpx_plex_scrobble(&client, "42")
            : i == 1 ? mpx_plex_unscrobble(&client, "42")
                     : mpx_plex_report_timeline(&client, "42", "stopped", 1, 2)) !=
           MPX_OK);
  }
  mpx_sock_net_shutdown(&ctx);
  assert(waitpid(child, &status, 0) == child && WIFEXITED(status) &&
         WEXITSTATUS(status) == 0);
}

static MpxStatus read_pcm(void *ctx, uint64_t pos, int16_t *stereo,
                          size_t frames) {
  const Counts *counts = ctx;
  assert(counts->audio && pos == 0 && frames == 48);
  stereo[0] = 123;
  stereo[1] = -123;
  return MPX_OK;
}

static MpxStatus timeout_request(void *ctx, const char *method, const char *url,
                                 const char *headers, const uint8_t *body,
                                 size_t len, uint8_t *buf, size_t cap,
                                 MpxHttpResponse *resp) {
  (void)ctx;
  (void)method;
  (void)url;
  (void)headers;
  (void)body;
  (void)len;
  (void)buf;
  (void)cap;
  (void)resp;
  return MPX_ERR_TIMEOUT;
}

typedef struct StopFixture {
  unsigned attempts, active_stops;
  uint16_t status;
} StopFixture;

static MpxStatus stop_or_wav(void *ctx, const char *method, const char *url,
                             const char *headers, const uint8_t *body,
                             size_t len, uint8_t *buf, size_t cap,
                             MpxHttpResponse *resp) {
  StopFixture *fixture = ctx;
  assert(!strcmp(method, "GET") && !body && !len);
  if (!strcmp(url, "https://new/stop?session=current")) {
    fixture->active_stops++;
    assert(!headers[0]);
    resp->status_code = 204;
    return MPX_OK;
  }
  if (strstr(url, "/stop?")) {
    fixture->attempts++;
    assert(!strcmp(headers, "X-Plex-Token: old\r\n"));
    resp->status_code = fixture->status;
    return fixture->status ? MPX_OK : MPX_ERR_IO;
  }
  assert(!strcmp(url, "https://new/audio.wav") && !headers[0]);
  /* Half a second of stereo PCM16 at 48 kHz. */
  const uint8_t header[] = {
      'R', 'I', 'F', 'F', 36, 119, 1,   0,   'W', 'A', 'V', 'E', 'f', 'm', 't',
      ' ', 16,  0,   0,   0,  1,   0,   2,   0,   128, 187, 0,   0,   0,   238,
      2,   0,   4,   0,   16, 0,   'd', 'a', 't', 'a', 0,   119, 1,   0};
  assert(cap >= sizeof(header) + 96000);
  memcpy(buf, header, sizeof(header));
  memset(buf + sizeof(header), 0, 96000);
  *resp = (MpxHttpResponse){.status_code = 200, .body_len = sizeof(header) + 96000};
  return MPX_OK;
}

static MpxStatus fail_audio_close(void *ctx) {
  (void)ctx;
  return MPX_ERR_IO;
}

static void test_pending_stop_and_catchup(void) {
  StopFixture fixture = {0};
  MpxNetHal net = {.ctx = &fixture, .http_request = stop_or_wav};
  static MpxMediaPlayer player;
  static MpxPlayerBuffer work;
  MpxMediaHal media;
  MpxPcmRingAudio ring;
  MpxAudioHal audio;
  OK(mpx_pcm_ring_init(&ring, &audio));
  OK(mpx_player_init(&player, net, &audio, work.net_buf, sizeof(work.net_buf),
                     &media));
  const char *stop = "https://old/stop?session=expired";
  const char *wav = "https://new/audio.wav";
  strcpy(player.pending_stops[0].url, stop);
  strcpy(player.pending_stops[0].headers, "X-Plex-Token: old\r\n");
  for (unsigned i = 1; i <= 3; ++i) {
    OK(media.open_stream(&player, MPX_MEDIA_MUSIC, wav, 0));
    assert(player.state == MPX_PLAYER_OPEN && fixture.attempts == i &&
           !strcmp(player.pending_stop_url, stop) && ring.open);
  }
  OK(media.play(&player));
  for (unsigned i = 1; i <= 2; ++i) {
    OK(mpx_player_step(&player, 250));
    assert(player.position_ms == 250 * i && ring.frames_submitted > 0 &&
           ring.frames_submitted <= 4096 * i && !ring.frames_dropped &&
           player.audio_frames_decoded == ring.frames_submitted);
  }
  strcpy(player.stop_url, "https://new/stop?session=current");
  OK(media.open_stream(&player, MPX_MEDIA_MUSIC, wav, 0));
  assert(fixture.active_stops == 1 && !strcmp(player.pending_stop_url, stop));
  strcpy(player.stop_url, stop);
  assert(mpx_player_retry_stop(&player) == MPX_ERR_INCOMPLETE);
  assert(fixture.attempts == 4);
  player.stop_url[0] = 0;
  player.audio.close = fail_audio_close;
  assert(media.open_stream(&player, MPX_MEDIA_MUSIC, wav, 0) == MPX_ERR_IO);
  assert(player.state == MPX_PLAYER_IDLE);
  OK(audio.close(&ring));
  fixture.status = 503;
  assert(mpx_player_retry_stop(&player) == MPX_ERR_PROTOCOL);
  fixture.status = 401;
  assert(mpx_player_retry_stop(&player) == MPX_ERR_UNAUTHORIZED);
  assert(!strcmp(player.pending_stop_url, stop));
  for (unsigned i = 0; i < 2; ++i) {
    fixture.status = i ? 410 : 404;
    strcpy(player.pending_stops[0].url, stop);
    strcpy(player.pending_stops[0].headers, "X-Plex-Token: old\r\n");
    OK(mpx_player_retry_stop(&player));
    assert(!player.pending_stop_url[0] && !player.pending_stops[0].headers[0]);
  }
}

typedef struct StopOrigins {
  unsigned attempts[2];
  uint16_t status[2];
  const char *headers[2];
} StopOrigins;

static MpxStatus transcode_request(void *ctx, const char *method,
                                   const char *url, const char *headers,
                                   const uint8_t *body, size_t len,
                                   uint8_t *buf, size_t cap,
                                   MpxHttpResponse *resp) {
  StopOrigins *origins = ctx;
  assert(!strcmp(method, "GET") && !body && !len);
  unsigned i = !strncmp(url, "https://b/", 10);
  assert(i || !strncmp(url, "https://a/", 10));
  if (strstr(url, "/stop?session=shared")) {
    assert(!strcmp(headers, origins->headers[i]));
    origins->attempts[i]++;
    resp->status_code = origins->status[i];
    return MPX_OK;
  }
  if (strstr(url, "/decision?")) {
    resp->status_code = 200;
    return MPX_OK;
  }
  const char playlist[] = "#EXTM3U\n#EXTINF:2,\n/clip.ts\n#EXT-X-ENDLIST\n";
  if (strstr(url, "/start.m3u8?")) {
    assert(cap >= strlen(playlist));
    memcpy(buf, playlist, strlen(playlist));
    *resp = (MpxHttpResponse){.status_code = 200, .body_len = strlen(playlist)};
  } else {
    assert(strstr(url, "/clip.ts") && cap >= clip_len);
    memcpy(buf, clip, clip_len);
    *resp = (MpxHttpResponse){.status_code = 200, .body_len = clip_len};
  }
  return MPX_OK;
}

typedef struct MusicServer {
  unsigned decisions, starts, stops;
} MusicServer;

static MpxStatus music_request(void *ctx, const char *method, const char *url,
                               const char *headers, const uint8_t *body,
                               size_t len, uint8_t *buf, size_t cap,
                               MpxHttpResponse *resp) {
  MusicServer *server = ctx;
  assert(!strcmp(method, "GET") && !body && !len);
  resp->status_code = 200;
  if (strstr(url, "/transcode/")) {
    assert(!strncmp(url, "https://pms/music/:/transcode/universal/", 40));
    if (strstr(url, "/stop?")) {
      assert(!strcmp(strchr(url, '?'), "?session=console"));
      server->stops++;
      return MPX_OK;
    }
    /* AAC in a transport stream, which is what every decoder here takes. */
    assert(strstr(headers, "type=musicProfile") &&
           strstr(headers, "container=mpegts&audioCodec=aac") &&
           !strstr(headers, "videoProfile"));
    assert(strstr(url, "path=%2Flibrary%2Fmetadata%2F403&") &&
           strstr(url, "directStreamAudio=0") && !strstr(url, "video"));
    if (strstr(url, "/decision?")) {
      server->decisions++;
      return MPX_OK;
    }
    server->starts++;
    const char playlist[] = "#EXTM3U\n#EXTINF:2,\n/clip.ts\n#EXT-X-ENDLIST\n";
    memcpy(buf, playlist, strlen(playlist));
    resp->body_len = strlen(playlist);
    return MPX_OK;
  }
  assert(cap >= clip_len);
  memcpy(buf, clip, clip_len);
  resp->body_len = clip_len;
  return MPX_OK;
}

static void test_music_transcode(void) {
  MusicServer server = {0};
  MpxNetHal net = {.ctx = &server, .http_request = music_request};
  static MpxMediaPlayer player;
  static MpxPlayerBuffer work;
  MpxMediaHal media;
  char url[MPX_HLS_URI_MAX];
  OK(mpx_player_init(&player, net, NULL, work.net_buf, sizeof(work.net_buf),
                     &media));
  OK(mpx_hls_build_music_url("https://pms/", "/library/metadata/403", "console",
                             "token", 256u, url, sizeof(url)));
  OK(media.open_stream(&player, MPX_MEDIA_MUSIC, url, 0));
  assert(server.decisions == 1 && server.starts == 1);
  OK(media.close(&player));
  assert(server.stops == 1);
}

typedef struct BookServer {
  unsigned seconds, lists, parts, last, offset;
  bool ranges, numbered;
} BookServer;

/* A track listed by the second, as a real server does it, for a day and more. */
static size_t book_list(const BookServer *b, char *out, size_t cap,
                        uint64_t from) {
  char line[80];
  uint64_t at = 0;
  size_t n = 0;
  for (unsigned i = 0; i <= b->seconds + 1 && n < cap; ++i) {
    int len;
    if (!i)
      len = b->offset ? snprintf(line, sizeof(line),
                                 "#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:0\n"
                                 "#EXT-X-START:TIME-OFFSET=%u.000000\n",
                                 b->offset)
                      : snprintf(line, sizeof(line),
                                 "#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:0\n");
    else if (i > b->seconds)
      len = snprintf(line, sizeof(line), "#EXT-X-ENDLIST\n");
    else
      len = snprintf(line, sizeof(line), "#EXTINF:1.000000,\n%s%05u.ts\n",
                     b->numbered ? "" : "part-", i - 1);
    for (int k = 0; k < len && n < cap; ++k, ++at)
      if (at >= from)
        out[n++] = line[k];
  }
  return n;
}

static MpxStatus book_request(void *ctx, const char *method, const char *url,
                              const char *headers, const uint8_t *body,
                              size_t len, uint8_t *buf, size_t cap,
                              MpxHttpResponse *resp) {
  BookServer *b = ctx;
  (void)method, (void)body, (void)len;
  resp->status_code = 200;
  const char *offset = strstr(url, "&offset=");
  if (strstr(url, "/start.m3u8?")) {
    b->offset = offset ? (unsigned)strtoul(offset + 8, NULL, 10) : 0;
    const char master[] =
        "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=256000\nbase/index.m3u8\n";
    memcpy(buf, master, strlen(master));
    resp->body_len = strlen(master);
  } else if (strstr(url, "/index.m3u8")) {
    const char *range = strstr(headers, "Range: bytes=");
    assert(range);
    const uint64_t from = strtoull(range + 13, NULL, 10);
    b->lists++;
    if (b->ranges) {
      resp->body_len = book_list(b, (char *)buf, 4096, from);
      resp->status_code = resp->body_len ? 206 : 416;
    } else {
      resp->body_len = book_list(b, (char *)buf, cap, 0);
    }
  } else if (strstr(url, ".ts")) {
    const char *name = strrchr(url, '/') + 1;
    b->last = (unsigned)strtoul(b->numbered ? name : name + 5, NULL, 10);
    b->parts++;
    memcpy(buf, clip, clip_len);
    resp->body_len = clip_len;
  }
  return MPX_OK;
}

static void test_book(void) {
  static MpxMediaPlayer player;
  static MpxPlayerBuffer work;
  char url[MPX_HLS_URI_MAX];
  OK(mpx_hls_build_music_url("https://pms", "/library/metadata/410", "console",
                             "token", 256u, url, sizeof(url)));
  /* 31 hours by the byte; and lists that cannot be read like that, which are
   * read in order. */
  for (unsigned kind = 0; kind < 3; ++kind) {
    BookServer b = {.seconds = kind ? 3000 : 111600,
                    .ranges = kind != 1,
                    .numbered = kind != 2};
    MpxNetHal net = {.ctx = &b, .http_request = book_request};
    MpxMediaHal media;
    OK(mpx_player_init(&player, net, NULL, work.net_buf, sizeof(work.net_buf),
                       &media));
    OK(media.open_stream(&player, MPX_MEDIA_MUSIC, url, 0));
    OK(media.play(&player));
    for (unsigned i = 0; i < 200; ++i)
      OK(mpx_player_step(&player, 1000));
    assert(player.position_ms == 200000 && b.last == 200 && b.parts == 201);
    assert(b.lists == 4); /* One for each 64 parts, however long it is. */
    const unsigned places[] = {225, 5, 100, 0, 220};
    for (unsigned i = 0; i < 5; ++i) {
      OK(media.seek_ms(&player, places[i] * 1000u + 400u));
      assert(b.last == places[i] && player.position_ms == places[i] * 1000u + 400u);
      OK(mpx_player_step(&player, 1000));
      assert(b.last == places[i] + 1);
    }
    /* Further on it is started there, and lists all of it all the same. */
    const unsigned far[] = {2000, 99990, 100010, 111598, 1500};
    for (unsigned i = 0; i < 5; ++i) {
      if (far[i] >= b.seconds)
        continue;
      b.lists = 0;
      OK(media.seek_ms(&player, far[i] * 1000u));
      assert(b.last == far[i] && player.position_ms == far[i] * 1000u);
      assert(kind || b.lists <= 6);
      OK(mpx_player_step(&player, 1000));
      assert(b.last == far[i] + 1);
    }
    OK(media.seek_ms(&player, (b.seconds - 2) * 1000u));
    for (unsigned i = 0; i < 3 && player.state == MPX_PLAYER_PLAYING; ++i)
      OK(mpx_player_step(&player, 1000));
    assert(player.state == MPX_PLAYER_ENDED && b.last == b.seconds - 1);
    OK(media.close(&player));
  }
}

static void test_two_pending_stops(void) {
  StopOrigins origins = {
      .status = {503, 503},
      .headers = {"X-Plex-Token: one\r\n", "X-Plex-Token: two\r\n"}};
  MpxNetHal net = {.ctx = &origins, .http_request = transcode_request};
  static MpxMediaPlayer player;
  static MpxPlayerBuffer work;
  MpxMediaHal media;
  OK(mpx_player_init(&player, net, NULL, work.net_buf, sizeof(work.net_buf),
                     &media));
  const char *a = "https://a/video/:/transcode/universal/start.m3u8?"
                  "waitForSegments=1&session=shared&X-Plex-Token=one";
  const char *b = "https://b/video/:/transcode/universal/start.m3u8?"
                  "waitForSegments=1&session=shared&X-Plex-Token=two";
  OK(media.open_stream(&player, MPX_MEDIA_MOVIE, a, 0));
  assert(media.close(&player) == MPX_ERR_PROTOCOL);
  OK(media.open_stream(&player, MPX_MEDIA_MOVIE, b, 0));
  assert(media.close(&player) == MPX_ERR_PROTOCOL);
  assert(origins.attempts[0] && origins.attempts[1]);
  origins.attempts[0] = origins.attempts[1] = 0;
  origins.status[0] = origins.status[1] = 200;
  OK(mpx_player_retry_stop(&player));
  OK(mpx_player_retry_stop(&player));
  assert(origins.attempts[0] == 1 && origins.attempts[1] == 1);

  origins.status[0] = origins.status[1] = 503;
  OK(media.open_stream(&player, MPX_MEDIA_MOVIE, a, 0));
  assert(media.close(&player) == MPX_ERR_PROTOCOL);
  OK(media.open_stream(&player, MPX_MEDIA_MOVIE, b, 0));
  assert(media.close(&player) == MPX_ERR_PROTOCOL);
  origins.headers[1] = "X-Plex-Token: fresh\r\n";
  origins.attempts[0] = origins.attempts[1] = 0;
  OK(media.open_stream(&player, MPX_MEDIA_MOVIE,
                       "https://b/video/:/transcode/universal/start.m3u8?"
                       "waitForSegments=1&session=shared&X-Plex-Token=fresh",
                       0));
  assert(origins.attempts[0] == 1 && origins.attempts[1] == 1);
  origins.status[0] = 410;
  assert(mpx_player_retry_stop(&player) == MPX_ERR_INCOMPLETE);
  assert(origins.attempts[0] == 2 && origins.attempts[1] == 1);
  origins.status[1] = 200;
  OK(media.close(&player));
  OK(mpx_player_retry_stop(&player));
  assert(origins.attempts[0] == 2 && origins.attempts[1] == 2);
}

/* What a real PMS sends for a resumed title: every segment from zero, where to
 * start, and stubs for what it has not transcoded. */
typedef struct RealServer {
  unsigned starts, stubs, playlists;
  uint64_t from_ms;
  bool dropped; /* The transcode is gone until the next start. */
  bool slow;    /* The next segment asked for takes too long. */
} RealServer;

static MpxStatus real_request(void *ctx, const char *method, const char *url,
                              const char *headers, const uint8_t *body,
                              size_t len, uint8_t *buf, size_t cap,
                              MpxHttpResponse *resp) {
  (void)method;
  (void)headers;
  (void)body;
  (void)len;
  enum { SEGMENTS = 900, SECONDS = 2 };
  RealServer *real = ctx;
  size_t n = 0;
  *resp = (MpxHttpResponse){.status_code = 200};
  if (strstr(url, "/start.m3u8?"))
    real->dropped = false;
  if (real->slow && !real->dropped && strstr(url, ".ts")) {
    real->slow = false;
    return MPX_ERR_TIMEOUT;
  }
  if (real->dropped &&
      (strstr(url, "/index.m3u8") || strstr(url, ".ts"))) {
    resp->status_code = 404;
    return MPX_OK;
  }
  if (strstr(url, "/start.m3u8?")) {
    const char *offset = strstr(url, "&offset=");
    ++real->starts;
    real->from_ms = offset ? (uint64_t)(atof(offset + 8) * 1000.0) : 0;
    n = (size_t)snprintf((char *)buf, cap,
                         "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1\n/index.m3u8\n");
  } else if (strstr(url, "/index.m3u8")) {
    ++real->playlists;
    n = (size_t)snprintf((char *)buf, cap,
                         "#EXTM3U\n#EXT-X-TARGETDURATION:2\n");
    if (real->from_ms)
      n += (size_t)snprintf((char *)buf + n, cap - n,
                            "#EXT-X-START:TIME-OFFSET=%.6f\n",
                            (double)real->from_ms / 1000.0);
    n += (size_t)snprintf((char *)buf + n, cap - n,
                          "#EXT-X-MEDIA-SEQUENCE:0\n");
    for (unsigned i = 0; i < SEGMENTS; ++i)
      n += (size_t)snprintf((char *)buf + n, cap - n,
                            "#EXTINF:%d, nodesc\n/%05u.ts\n", SECONDS, i);
    n += (size_t)snprintf((char *)buf + n, cap - n, "#EXT-X-ENDLIST\n");
    assert(n < cap);
  } else if (strstr(url, ".ts")) {
    unsigned i;
    assert(sscanf(strstr(url, ".ts") - 5, "%5u", &i) == 1);
    if ((uint64_t)(i + 1) * SECONDS * 1000 <= real->from_ms) {
      ++real->stubs;
      static const uint8_t stub[188] = {0x47, 0x1f, 0xff, 0x10};
      memcpy(buf, stub, n = sizeof(stub));
    } else {
      assert(clip_len <= cap);
      memcpy(buf, clip, n = clip_len);
    }
  }
  resp->body_len = n;
  return MPX_OK;
}

static void test_real_resume(void) {
  RealServer real = {0};
  MpxNetHal net = {.ctx = &real, .http_request = real_request};
  static MpxMediaPlayer player;
  static MpxPlayerBuffer work;
  MpxMediaHal media;
  OK(mpx_player_init(&player, net, NULL, work.net_buf, sizeof(work.net_buf),
                     &media));
  OK(media.open_stream(&player, MPX_MEDIA_MOVIE,
                       "https://pms/video/:/transcode/universal/start.m3u8?"
                       "waitForSegments=1&session=s&X-Plex-Token=t"
                       "&offset=600.500",
                       600500));
  /* The segment holding 600.5 s, found in one read of the playlist. */
  assert(player.origin_ms == 0 && player.segment_start_ms == 600000 &&
         player.segment_end_ms == 602000 && player.position_ms == 600500 &&
         player.segments_fetched == 1 && !real.stubs && real.playlists == 1);
  OK(media.play(&player));
  OK(mpx_player_step(&player, 2000));
  assert(player.position_ms == 602500 && player.segment_end_ms == 604000);
  /* A little ahead, or back inside what was transcoded, needs no new start. */
  OK(media.seek_ms(&player, 612000));
  OK(media.seek_ms(&player, 601000));
  assert(real.starts == 1 && player.segment_start_ms == 600000 && !real.stubs);
  /* Before it, the server has only stubs: begin again there. */
  OK(media.seek_ms(&player, 90000));
  assert(real.starts == 2 && real.from_ms == 90000 && !real.stubs &&
         player.position_ms == 90000 && player.segment_start_ms == 90000);
  /* Far ahead it would have to jump. */
  OK(media.seek_ms(&player, 1500000));
  assert(real.starts == 3 && real.from_ms == 1500000 &&
         player.segment_start_ms == 1500000);
  OK(media.seek_ms(&player, 0));
  assert(real.starts == 4 && !real.from_ms && !strstr(player.url, "&offset=") &&
         player.position_ms == 0);
  OK(media.close(&player));
}

/* PMS drops a transcode that was paused long enough. */
/* A channel: two-second segments, of which the server lists [from, to). */
typedef struct LiveServer {
  unsigned from, to, playlists, last;
} LiveServer;

static MpxStatus live_request(void *ctx, const char *method, const char *url,
                              const char *headers, const uint8_t *body,
                              size_t len, uint8_t *buf, size_t cap,
                              MpxHttpResponse *resp) {
  (void)method, (void)headers, (void)body, (void)len;
  LiveServer *live = ctx;
  *resp = (MpxHttpResponse){.status_code = 200};
  if (strstr(url, "/start.m3u8?")) {
    int n = snprintf((char *)buf, cap,
                     "#EXTM3U\n#EXT-X-TARGETDURATION:2\n"
                     "#EXT-X-MEDIA-SEQUENCE:%u\n",
                     live->from);
    for (unsigned i = live->from; i < live->to; ++i)
      n += snprintf((char *)buf + n, cap - (size_t)n, "#EXTINF:2,\n/%u.ts\n", i);
    resp->body_len = (size_t)n;
    ++live->playlists;
    return MPX_OK;
  }
  const char *name = strstr(url, ".ts");
  if (!name)
    return MPX_OK;
  while (name[-1] != '/')
    --name;
  live->last = (unsigned)strtoul(name, NULL, 10);
  if (live->last < live->from || live->last >= live->to) {
    resp->status_code = 404;
    return MPX_OK;
  }
  assert(clip_len <= cap);
  memcpy(buf, clip, clip_len);
  resp->body_len = clip_len;
  return MPX_OK;
}

/* A console whose clock runs 0.6% faster than the broadcast, for 90 minutes. A
 * piece of two seconds can be had once it has been broadcast. */
static void test_live_reserve(void) {
  static MpxMediaPlayer p;
  static uint8_t work[1024];
  MpxNetHal net = {.http_request = timeout_request};
  MpxMediaHal hal;
  OK(mpx_player_init(&p, net, NULL, work, sizeof(work), &hal));
  p.state = MPX_PLAYER_PLAYING;
  strcpy(p.playlist_url, "http://server/live.m3u8");
  p.ahead_ms = 4000;
  p.kind = MPX_MEDIA_LIVE_TV;
  p.segment_end_ms = 2500;
  OK(mpx_player_step(&p, 100));
  assert(p.position_ms == 100); /* Not where sound cannot follow. */
  p.stretches_sound = true;
  for (int live = 0; live <= 1; ++live) {
    p.kind = live ? MPX_MEDIA_LIVE_TV : MPX_MEDIA_MOVIE;
    p.position_ms = p.fraction = 0;
    p.segment_end_ms = 3500;
    OK(mpx_player_step(&p, 100));
    assert(p.position_ms == 100); /* As filmed while there is enough. */
    p.position_ms = 1000;
    OK(mpx_player_step(&p, 100));
    assert(p.position_ms == (live ? 1099 : 1100));
  }
  p.position_ms = p.fraction = 0;
  p.segment_end_ms = 6000;
  uint64_t least = UINT64_MAX;
  for (uint64_t ms = 0; ms < 90 * 60000; ms += 16) {
    const uint64_t broadcast = 7000 + ms * 1000 / 1006;
    if (p.segment_end_ms - p.position_ms < p.ahead_ms &&
        p.segment_end_ms + 2000 <= broadcast)
      p.segment_end_ms += 2000;
    OK(mpx_player_step(&p, 16));
    const uint64_t left = p.segment_end_ms - p.position_ms;
    least = left < least ? left : least;
  }
  printf("  live TV on a fast clock for 90 minutes: at least %llu ms in reserve\n",
         (unsigned long long)least);
  fflush(stdout);
  assert(least >= 1000);
}

static void test_live_window(void) {
  LiveServer live = {.from = 100, .to = 200};
  MpxNetHal net = {.ctx = &live, .http_request = live_request};
  static MpxMediaPlayer player;
  static MpxPlayerBuffer work;
  MpxMediaHal media;
  OK(mpx_player_init(&player, net, NULL, work.net_buf, sizeof(work.net_buf),
                     &media));
  OK(media.open_stream(&player, MPX_MEDIA_LIVE_TV,
                       "https://pms/video/:/transcode/universal/start.m3u8?"
                       "waitForSegments=1&session=l&X-Plex-Token=t",
                       0));
  /* 200 seconds are listed. It begins three segments from the newest. */
  assert(player.live_oldest_ms == 0 && player.live_newest_ms == 200000 &&
         player.position_ms == 194000 && live.last == 197);
  OK(media.play(&player));
  OK(mpx_player_step(&player, 1000));

  /* Back, further than the ring of segments is long, and on from there. */
  OK(media.seek_ms(&player, 10000));
  assert(player.position_ms == 10000 && live.last == 105);
  for (int i = 0; i < 80; ++i)
    OK(mpx_player_step(&player, 2000));
  assert(player.position_ms == 170000 && live.last == 185);
  OK(media.seek_ms(&player, 500000));
  assert(player.position_ms == 199000 && live.last == 199);

  /* The list moves on by 20 segments, and the clock with it. */
  live = (LiveServer){.from = 120, .to = 220};
  OK(media.seek_ms(&player, 0));
  assert(player.live_oldest_ms == 40000 && player.live_newest_ms == 240000 &&
         player.position_ms == 40000 && live.last == 120);

  /* Paused until everything it knew of is gone. */
  OK(media.pause(&player));
  live = (LiveServer){.from = 300, .to = 400};
  OK(media.play(&player));
  OK(mpx_player_step(&player, 2500));
  assert(player.state == MPX_PLAYER_PLAYING && live.last == 300 &&
         player.live_oldest_ms == 400000 && player.live_newest_ms == 600000 &&
         player.position_ms == 400000);
  OK(mpx_player_step(&player, 2500));
  assert(live.last == 301 && player.position_ms == 402500);

  /* The same, when what was listed had just run out. */
  OK(media.seek_ms(&player, 599000));
  live = (LiveServer){.from = 500, .to = 510};
  OK(mpx_player_step(&player, 1500));
  assert(live.last == 500 && player.position_ms == player.live_oldest_ms &&
         player.position_ms == 800000);
  OK(media.close(&player));
}

static void test_dropped_transcode(void) {
  RealServer real = {0};
  MpxNetHal net = {.ctx = &real, .http_request = real_request};
  static MpxMediaPlayer player;
  static MpxPlayerBuffer work;
  MpxMediaHal media;
  Counts counts = {0};
  OK(mpx_player_init(&player, net, NULL, work.net_buf, sizeof(work.net_buf),
                     &media));
  player.on_seek = reset_decoder;
  player.on_seek_ctx = &counts;
  OK(media.open_stream(&player, MPX_MEDIA_MOVIE,
                       "https://pms/video/:/transcode/universal/start.m3u8?"
                       "waitForSegments=1&session=s&X-Plex-Token=t",
                       0));
  OK(media.play(&player));
  OK(mpx_player_step(&player, 1000));
  OK(media.pause(&player));
  real.dropped = true;
  OK(media.play(&player));
  OK(mpx_player_step(&player, 1500));
  assert(real.starts == 2 && real.from_ms == 2000 && !real.stubs &&
         player.position_ms == 2500 && player.segment_start_ms == 2000 &&
         player.state == MPX_PLAYER_PLAYING);
  assert(counts.seeks == 1 && counts.target == 2000);

  /* One that is dropped again right away has another problem. */
  real.dropped = true;
  assert(mpx_player_step(&player, 2000) == MPX_ERR_NOT_FOUND);
  assert(real.starts == 2);
  real.dropped = false;
  for (int i = 0; i < 20; ++i)
    OK(mpx_player_step(&player, 2000));
  real.dropped = true;
  OK(mpx_player_step(&player, 2000));
  assert(real.starts == 3);

  /* A new start may take longer than one request. Asking again goes on. */
  for (int i = 0; i < 20; ++i)
    OK(mpx_player_step(&player, 2000));
  const uint64_t at = player.segment_end_ms;
  real.dropped = real.slow = true;
  assert(mpx_player_step(&player, 2000) == MPX_ERR_TIMEOUT);
  assert(real.starts == 4 && player.position_ms == at);
  OK(mpx_player_step(&player, 100));
  assert(real.starts == 5 && real.from_ms == at && !real.stubs &&
         player.position_ms == at + 100 && player.segment_start_ms == at);
  OK(media.close(&player));

  /* Live segments that have scrolled away are gone for good. */
  real = (RealServer){0};
  OK(media.open_stream(&player, MPX_MEDIA_LIVE_TV,
                       "https://pms/video/:/transcode/universal/start.m3u8?"
                       "waitForSegments=1&session=l&X-Plex-Token=t",
                       0));
  OK(media.play(&player));
  real.dropped = true;
  assert(mpx_player_step(&player, 2500) == MPX_ERR_NOT_FOUND);
  assert(real.starts == 1);
  OK(media.close(&player));
}

/* A film whose video the server copies. It can only cut where the film allows,
 * but lists even pieces of ten seconds, as a real PMS does. */
typedef struct CopyServer {
  unsigned starts, first; /* The piece it began with, */
  uint64_t from_ms;       /* and where that really starts. */
  uint64_t zero_ms;       /* What the stamps count from. */
  bool cut;               /* The next piece breaks off. */
} CopyServer;
enum { COPY_MS = 10000, COPY_PIECES = 40 };

/* Where a picture may start a piece: uneven, 2.3 to 9.1 s from the next. */
static uint64_t copy_key(uint64_t at, bool after) {
  static const unsigned steps[] = {5650, 2300, 9100, 6200, 3350, 7400};
  uint64_t key = 0, next = 0;
  for (size_t i = 0; next <= at; ++i) {
    key = next;
    next += steps[i % 6];
  }
  return after && key < at ? next : key;
}
/* Each piece after the first ends at the first such picture from its time on. */
static uint64_t copy_starts(const CopyServer *s, unsigned piece) {
  return piece <= s->first ? s->from_ms
                           : copy_key((uint64_t)piece * COPY_MS, true);
}
static size_t ts_table(uint8_t *out, uint16_t pid, const uint8_t *section,
                       size_t len) {
  memset(out, 0xff, 188);
  out[0] = 0x47;
  out[1] = (uint8_t)(0x40 | pid >> 8);
  out[2] = (uint8_t)pid;
  out[3] = 0x10;
  out[4] = 0;
  memcpy(out + 5, section, len);
  return 188;
}
static size_t ts_pes(uint8_t *out, uint16_t pid, uint64_t ms) {
  const uint64_t t = ms * 90;
  const uint8_t head[] = {0x47, (uint8_t)(0x40 | pid >> 8), (uint8_t)pid, 0x10,
                          0, 0, 1, pid == 256 ? 0xe0 : 0xc0, 0, 178, 0x80, 0x80,
                          5, (uint8_t)(0x21 | (t >> 29 & 14)),
                          (uint8_t)(t >> 22), (uint8_t)(1 | (t >> 14 & 254)),
                          (uint8_t)(t >> 7), (uint8_t)(1 | t << 1)};
  memset(out, 0xff, 188);
  memcpy(out, head, sizeof(head));
  return 188;
}
/* A picture and some sound every 50 ms. The sound is a little ahead. */
static size_t copy_piece(const CopyServer *s, unsigned piece, uint8_t *out,
                         size_t cap) {
  static const uint8_t pat[] = {0, 0xb0, 13, 0, 1, 0xc1, 0, 0, 0, 1,
                                0xf0, 0, 0, 0, 0, 0};
  static const uint8_t pmt[] = {2,    0xb0, 23,   0,    1,    0xc1, 0,    0, 0xe1,
                                0,    0xf0, 0,    0x1b, 0xe1, 0,    0xf0, 0, 0x0f,
                                0xe1, 1,    0xf0, 0,    0,    0,    0,    0};
  size_t n = ts_table(out, 0, pat, sizeof(pat));
  n += ts_table(out + n, 4096, pmt, sizeof(pmt));
  const uint64_t end = copy_starts(s, piece + 1);
  for (uint64_t at = copy_starts(s, piece); at < end; at += 50) {
    assert(n + 376 <= cap);
    n += ts_pes(out + n, 256, at + s->zero_ms);
    n += ts_pes(out + n, 257, at + s->zero_ms - (at ? 30 : 0));
  }
  return n;
}
static MpxStatus copy_request(void *ctx, const char *method, const char *url,
                              const char *headers, const uint8_t *body,
                              size_t len, uint8_t *buf, size_t cap,
                              MpxHttpResponse *resp) {
  (void)method, (void)headers, (void)body, (void)len;
  CopyServer *s = ctx;
  size_t n = 0;
  *resp = (MpxHttpResponse){.status_code = 200};
  if (strstr(url, "/start.m3u8?")) {
    const char *offset = strstr(url, "&offset=");
    const uint64_t at = offset ? (uint64_t)(atof(offset + 8) * 1000.0 + .5) : 0;
    ++s->starts;
    s->first = (unsigned)(at / COPY_MS);
    s->from_ms = copy_key((uint64_t)s->first * COPY_MS, false);
    n = (size_t)snprintf((char *)buf, cap,
                         "#EXTM3U\n#EXT-X-START:TIME-OFFSET=%.3f\n",
                         (double)at / 1000.0);
    for (unsigned i = 0; i < COPY_PIECES; ++i)
      n += (size_t)snprintf((char *)buf + n, cap - n,
                            "#EXTINF:10.000,\n/%05u.ts\n", i);
    n += (size_t)snprintf((char *)buf + n, cap - n, "#EXT-X-ENDLIST\n");
  } else if (strstr(url, ".ts")) {
    unsigned i;
    assert(sscanf(strstr(url, ".ts") - 5, "%5u", &i) == 1 && i >= s->first);
    n = copy_piece(s, i, buf, cap);
  }
  assert(n <= cap); /* A stop has no answer. */
  resp->body_len = n;
  return MPX_OK;
}
static MpxStatus copy_stream(void *ctx, const char *method, const char *url,
                             const char *headers, const uint8_t *body,
                             size_t len, MpxHttpBodySink on_chunk,
                             void *chunk_ctx,
                             MpxHttpResponse *resp) {
  static uint8_t piece[262144];
  CopyServer *s = ctx;
  MpxStatus st = copy_request(ctx, method, url, headers, body, len, piece,
                              sizeof(piece), resp);
  if (st == MPX_OK && s->cut) {
    s->cut = false;
    st = on_chunk(chunk_ctx, piece, 188u * 20u);
    return st == MPX_OK ? MPX_ERR_TIMEOUT : st;
  }
  return st == MPX_OK ? on_chunk(chunk_ctx, piece, resp->body_len) : st;
}
/* What arrived for the title since the last jump, by the stamps. */
typedef struct Arrived {
  uint64_t zero_ms, from, to;
  bool any;
} Arrived;
static void arrived(void *ctx, uint16_t pid, bool video, uint64_t pts,
                    const uint8_t *data, size_t n) {
  (void)pid, (void)data, (void)n;
  Arrived *a = ctx;
  if (!video)
    return;
  if (!a->any)
    a->from = pts - a->zero_ms;
  a->to = pts - a->zero_ms;
  a->any = true;
}
static void forget(void *ctx, uint64_t target) {
  (void)target;
  ((Arrived *)ctx)->any = false;
}
/* Where the player is has arrived, and the piece it names is the one there. The
 * next one is fetched up to 100 ms early, so that the sound does not run dry. */
static void copy_is_right(const MpxMediaPlayer *p, const Arrived *a,
                          uint64_t at) {
  if (p->position_ms != at || a->from > at || a->to + 50 < at ||
      p->segment_start_ms > at + 100 || p->segment_end_ms <= at ||
      p->segment_end_ms > a->to + 50 || p->segment_end_ms + 100 < a->to)
    printf("  at %llu, wanted %llu: piece %llu to %llu, arrived %llu to %llu\n",
           (unsigned long long)p->position_ms, (unsigned long long)at,
           (unsigned long long)p->segment_start_ms,
           (unsigned long long)p->segment_end_ms, (unsigned long long)a->from,
           (unsigned long long)a->to);
  fflush(stdout);
  assert(p->position_ms == at && a->from <= at && a->to + 50 >= at);
  assert(p->segment_start_ms <= at + 100 && p->segment_end_ms > at);
  assert(p->segment_end_ms <= a->to + 50 && p->segment_end_ms + 100 >= a->to);
}

static void test_copied_video(void) {
  static MpxMediaPlayer player;
  static MpxPlayerBuffer work;
  CopyServer server = {.zero_ms = 10000};
  Arrived seen = {.zero_ms = 10000};
  MpxNetHal net = {
      .ctx = &server, .http_request = copy_request, .http_stream = copy_stream};
  MpxMediaHal media;
  OK(mpx_player_init(&player, net, NULL, work.net_buf, sizeof(work.net_buf),
                     &media));
  player.ts.on_pes = arrived;
  player.ts.ctx = player.on_seek_ctx = &seen;
  player.on_seek = forget;
  const char *url = "https://pms/video/:/transcode/universal/start.m3u8?"
                    "waitForSegments=1&session=s&X-Plex-Token=t";
  char there[256];
  for (uint64_t at = 0; at < 200000; at += 3700) {
    snprintf(there, sizeof(there), "%s&offset=%.3f", url, (double)at / 1000.0);
    seen.any = false;
    OK(media.open_stream(&player, MPX_MEDIA_MOVIE, at ? there : url, at));
    copy_is_right(&player, &seen, at);
  }

  /* It plays through pieces of any length without losing count. */
  snprintf(there, sizeof(there), "%s&offset=67.000", url);
  seen.any = false;
  OK(media.open_stream(&player, MPX_MEDIA_MOVIE, there, 67000));
  OK(media.play(&player));
  for (uint64_t at = 67500; at < 130000; at += 500) {
    OK(mpx_player_step(&player, 500));
    copy_is_right(&player, &seen, at);
  }

  /* Jumps within the list and out of it, back and forth. */
  const unsigned to[] = {131000, 141000, 139500, 150200, 128000, 99000,
                         103000, 133000, 380000, 20000,  31000,  0};
  for (size_t i = 0; i < sizeof(to) / sizeof(*to); ++i) {
    OK(media.seek_ms(&player, to[i]));
    copy_is_right(&player, &seen, to[i]);
    OK(mpx_player_step(&player, 100));
    copy_is_right(&player, &seen, to[i] + 100u);
  }

  /* A piece that breaks off leaves the clock as it was. */
  const uint64_t end = player.segment_end_ms;
  server.cut = true;
  assert(mpx_player_step(&player, (uint32_t)(end - player.position_ms) + 50) ==
         MPX_ERR_TIMEOUT);
  assert(player.position_ms == end && player.segment_end_ms == end);
  OK(mpx_player_step(&player, 100));
  copy_is_right(&player, &seen, end + 100);
  OK(media.close(&player));

  /* Another kind of server counts from elsewhere: there the list is right. */
  server = (CopyServer){.zero_ms = 1400};
  OK(media.open_stream(&player, MPX_MEDIA_MOVIE, url, 0));
  assert(player.segment_start_ms == 0 && player.segment_end_ms == COPY_MS);
  OK(media.seek_ms(&player, 15000));
  assert(player.segment_start_ms == COPY_MS &&
         player.segment_end_ms == 2 * COPY_MS);
  OK(media.close(&player));
}

static void test_segment_retry(MpxNetHal net, MpxSockNetContext *ctx,
                               const char *base) {
  static MpxMediaPlayer player;
  uint8_t buf[1024];
  MpxMediaHal media;
  Counts counts = {0};
  OK(mpx_player_init(&player, net, NULL, buf, sizeof(buf), &media));
  player.ts.on_pes = payload;
  player.ts.ctx = &counts;
  player.on_seek = reset_decoder;
  player.on_seek_ctx = &counts;
  char url[128];
  snprintf(url, sizeof(url), "%s/retry.m3u8", base);
  OK(media.open_stream(&player, MPX_MEDIA_MOVIE, url, 0));
  OK(media.play(&player));
  MpxTsDemuxer before = player.ts;
  uint64_t bytes = player.bytes_downloaded;
  uint32_t timeout = ctx->timeout_ms;
  const MpxStatus errors[] = {MPX_ERR_INCOMPLETE, MPX_ERR_TIMEOUT,
                              MPX_ERR_INCOMPLETE};
  for (size_t i = 0; i < 3; ++i) {
    ctx->timeout_ms = i == 1 ? 100 : timeout;
    assert(mpx_player_step(&player, i == 0 ? 2000 : 0) == errors[i]);
    assert(player.state == MPX_PLAYER_PLAYING && player.position_ms == 2000 &&
           player.segment_end_ms == 2000 && player.hls.count == 1 &&
           player.segments_fetched == 1 && player.bytes_downloaded == bytes);
    assert(!player.ts.used &&
           player.ts.packets_parsed == before.packets_parsed &&
           player.ts.video_bytes == before.video_bytes &&
           player.ts.audio_bytes == before.audio_bytes);
    assert(counts.seeks == i + 1 && counts.target == 2000 && !counts.video &&
           !counts.audio);
  }
  OK(mpx_player_step(&player, 25));
  assert(player.position_ms == 2025 && player.segment_end_ms == 4000 &&
         !player.hls.count && player.segments_fetched == 2 &&
         player.bytes_downloaded == bytes + clip_len &&
         player.ts.packets_parsed == 2 * before.packets_parsed &&
         counts.video == before.video_bytes &&
         counts.audio == before.audio_bytes);
  OK(media.seek_ms(&player, 0));
  assert(!player.position_ms && player.segment_end_ms == 2000);
  OK(media.close(&player));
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
  player.on_seek = reset_decoder;
  player.on_seek_ctx = &counts;
  OK(mpx_plex_start_playback(c, &media, "101", MPX_MEDIA_MOVIE, 1000));
  assert(strstr(player.url, "&offset=1.000"));
  assert(player.state == MPX_PLAYER_PLAYING && player.segments_fetched == 1 &&
         player.bytes_downloaded > clip_len);
  assert(player.ts.packets_parsed == clip_len / 188 &&
         player.ts.has_first_pts && counts.audio && counts.video);
  assert(ring.open && ring.sample_rate_hz == 48000 && ring.channels == 2);
  OK(mpx_player_step(&player, 10));
  assert(player.position_ms == 1010 && ring.frames_submitted == 0);
  assert(!player.has_audio_decoder && !player.audio_frames_decoded &&
         !player.video_frames_decoded);
  int16_t pcm[960];
  assert(mpx_pcm_ring_pop(&ring, pcm, 480) == 0);
  OK(media.pause(&player));
  OK(mpx_player_step(&player, 2000));
  assert(player.position_ms == 1010 && player.state == MPX_PLAYER_PAUSED);
  OK(media.seek_ms(&player, 1499));
  assert(counts.seeks == 1 && counts.target == 1499 && counts.video &&
         counts.audio && player.segments_fetched == 2);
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
  assert(player.position_ms == 3000 && player.segments_fetched == 3 &&
         player.ts.packets_parsed == 3 * clip_len / 188);
  OK(mpx_player_step(&player, 1100));
  assert(player.position_ms == 5000 && player.state == MPX_PLAYER_ENDED);
  OK(media.seek_ms(&player, 1300));
  assert(player.state == MPX_PLAYER_PAUSED && player.position_ms == 1300 &&
         player.segments_fetched == 4);
  OK(media.seek_ms(&player, 0));
  assert(player.position_ms == 0 && player.origin_ms == 0 &&
         !strstr(player.url, "&offset="));
  assert(media.close(&player) == MPX_ERR_PROTOCOL);
  assert(!ring.open && player.state == MPX_PLAYER_IDLE);
  assert(strstr(player.pending_stop_url, "/stop?session=test-client"));
  player.net.http_request = timeout_request;
  assert(media.close(&player) == MPX_ERR_IO && player.pending_stop_url[0]);
  player.net = c->net;
  OK(mpx_player_retry_stop(&player));
  assert(!player.pending_stop_url[0]);
  OK(mpx_player_retry_stop(&player));
  snprintf(url, sizeof(url), "%s/later-null.m3u8", base);
  OK(media.open_stream(&player, MPX_MEDIA_MOVIE, url, 0));
  OK(media.play(&player));
  OK(mpx_player_step(&player, 1000));
  assert(player.position_ms == 1000);
  size_t seeks = counts.seeks;
  OK(media.seek_ms(&player, 0));
  assert(counts.seeks == seeks + 1 && counts.target == 0 && counts.video &&
         counts.audio && player.segments_fetched == 2 && !player.position_ms);
  assert(mpx_player_step(&player, 2000) == MPX_ERR_PARSE);
  OK(media.close(&player));
  snprintf(url, sizeof(url), "%s/continuation.m3u8", base);
  OK(media.open_stream(&player, MPX_MEDIA_MOVIE, url, 0));
  OK(media.play(&player));
  uint64_t pes = player.ts.video_pes_count, bytes = player.ts.video_bytes;
  OK(mpx_player_step(&player, 2000));
  assert(player.ts.video_pes_count == pes &&
         player.ts.video_bytes == bytes + 184);
  OK(media.close(&player));
  snprintf(url, sizeof(url), "%s/video/segments/0.ts", base);
  OK(media.open_stream(&player, MPX_MEDIA_MOVIE, url, 0));
  assert(player.ts.packets_parsed == clip_len / 188 &&
         player.bytes_downloaded == clip_len);
  player.read_pcm = read_pcm;
  OK(media.play(&player));
  OK(mpx_player_step(&player, 1));
  assert(mpx_pcm_ring_pop(&ring, pcm, 480) == 48 && pcm[0] == 123 &&
         pcm[1] == -123);
  assert(player.has_audio_decoder && player.audio_frames_decoded == 48);
  player.read_pcm = NULL;
  snprintf(url, sizeof(url), "%s/audio.wav", base);
  OK(media.open_stream(&player, MPX_MEDIA_MUSIC, url, 0));
  OK(media.play(&player));
  OK(mpx_player_step(&player, 1));
  assert(mpx_pcm_ring_pop(&ring, pcm, 480) == 1 && pcm[0] == 16384 &&
         pcm[1] == -16384);
  assert(player.has_audio_decoder && player.audio_frames_decoded == 1);
  OK(media.close(&player));

  const char *large[] = {"large.m3u8", "large.ts"};
  for (size_t i = 0; i < 2; ++i) {
    snprintf(url, sizeof(url), "%s/%s", base, large[i]);
    OK(media.open_stream(&player, MPX_MEDIA_MOVIE, url, 0));
    assert(player.segments_fetched == 1 && player.media_len > 1048576 &&
           player.media_len == repeats() * clip_len &&
           player.ts.packets_parsed == repeats() * clip_len / 188 &&
           player.ts.audio_pes_count && player.ts.video_pes_count);
    OK(media.close(&player));
  }
  snprintf(url, sizeof(url), "%s/null.m3u8", base);
  for (int kind = MPX_MEDIA_MOVIE; kind <= MPX_MEDIA_LIVE_TV; ++kind) {
    assert(media.open_stream(&player, (MpxMediaKind)kind, url, 0) ==
           MPX_ERR_PARSE);
    assert(player.state == MPX_PLAYER_IDLE && !ring.open);
  }
  snprintf(url, sizeof(url), "%s/empty.ts", base);
  assert(media.open_stream(&player, MPX_MEDIA_MOVIE, url, 0) == MPX_ERR_PARSE);
  player.net.http_stream = NULL;
  snprintf(url, sizeof(url), "%s/video/segments/0.ts", base);
  OK(media.open_stream(&player, MPX_MEDIA_MOVIE, url, 0));
  assert(player.ts.packets_parsed == clip_len / 188);
  OK(media.close(&player));
  player.net = c->net;
  const char *expired[] = {"expired-playlist", "expired-segment"};
  for (size_t i = 0; i < 2; ++i) {
    strcpy(c->token, expired[i]);
    OK(mpx_plex_save_token(c));
    assert(mpx_plex_start_playback(c, &media, "101", MPX_MEDIA_MOVIE, 0) ==
           MPX_ERR_UNAUTHORIZED);
    assert(!c->token[0] && !c->account_token[0] && !ring.open);
    assert((player.pending_stop_url[0] != 0) == (i == 0));
    assert(mpx_plex_load_token(c) == MPX_ERR_NOT_FOUND);
  }
}

typedef struct LiveSync {
  const char *frame;
  char sent[512], url[560];
} LiveSync;

static MpxStatus live_poll(void *ctx, uint32_t handle, uint8_t *buf, size_t cap,
                           size_t *len) {
  LiveSync *live = ctx;
  if (!live->frame)
    return MPX_ERR_INCOMPLETE;
  assert(handle == 1 && strlen(live->frame) <= cap);
  *len = strlen(live->frame);
  memcpy(buf, live->frame, *len);
  live->sent[0] = 0;
  return MPX_OK;
}

static MpxStatus live_send(void *ctx, uint32_t handle, const uint8_t *buf,
                           size_t len) {
  LiveSync *live = ctx;
  assert(handle == 1 && len < sizeof(live->sent));
  memcpy(live->sent, buf, len);
  live->sent[len] = 0;
  return MPX_OK;
}

static MpxStatus live_connect(void *ctx, const char *url, uint32_t *handle) {
  LiveSync *live = ctx;
  assert(strlen(url) < sizeof(live->url));
  strcpy(live->url, url);
  *handle = 1;
  return MPX_OK;
}

static MpxStatus live_close(void *ctx, uint32_t handle) {
  assert(ctx && handle == 1);
  return MPX_OK;
}

static void test_liveness(void) {
  LiveSync live = {0};
  uint8_t buf[128];
  MpxPlexClient c = {.ws_connected = true,
                     .ws_handle = 1,
                     .net = {.ctx = &live,
                             .ws_poll = live_poll,
                             .ws_send = live_send,
                             .ws_close = live_close},
                     .io_buf = buf,
                     .io_cap = sizeof(buf)};
  MpxSyncEvent event;
  mpx_plex_ws_set_liveness(&c, 100, 50);
  assert(mpx_plex_ws_poll(&c, 0, &event) == MPX_ERR_INCOMPLETE);
  assert(mpx_plex_ws_poll(&c, 100, &event) == MPX_ERR_INCOMPLETE);
  assert(!strcmp(live.sent, "{\"Ping\":100}"));
  /* A message already queued at the deadline wins over the timeout. */
  live.frame = "{\"Pong\":100}";
  assert(mpx_plex_ws_poll(&c, 150, &event) == MPX_ERR_INCOMPLETE);
  assert(c.ws_last_rx_ms == 150 && !c.ws_ping_sent_ms);
  live.frame = NULL;
  assert(mpx_plex_ws_poll(&c, 250, &event) == MPX_ERR_INCOMPLETE);
  assert(!strcmp(live.sent, "{\"Ping\":250}"));
  live.frame = "{\"Hello\":{}}";
  assert(mpx_plex_ws_poll(&c, 295, &event) == MPX_ERR_INCOMPLETE);
  assert(c.ws_last_rx_ms == 295 && !c.ws_ping_sent_ms);
  mpx_plex_ws_set_liveness(&c, 0, 50);
  live.frame = NULL;
  assert(mpx_plex_ws_poll(&c, 30000, &event) == MPX_ERR_INCOMPLETE);
  assert(!live.sent[0] && c.ws_connected);
  OK(mpx_plex_ws_close(&c));
}

static void test_sync_endpoints(void) {
  LiveSync live = {0};
  MpxPlexClient c = {.net = {.ctx = &live,
                             .ws_connect = live_connect,
                             .ws_close = live_close,
                             .ws_send = live_send,
                             .ws_poll = live_poll},
                     .client_id = "local"};
  const char *auth = "https://plex.tv";
  const char *pms = "https://pms";
  char url[256];
  OK(mpx_plex_set_endpoints(&c, auth, pms, "https://syncplay.plex.tv"));
  strcpy(c.token, "token");
  strcpy(c.account_token, "account");
  OK(mpx_plex_resolve_syncplay_url(&c, "", url, sizeof(url)));
  assert(!strcmp(url, c.syncplay_base_url));
  const char *invalid[] = {"https://evil.example:8443",
                           "https://evilplex.tv",
                           "ws://sp2.plex.tv",
                           "http://syncplay.plex.tv",
                           "https://sp2.plex.tv.example",
                           "https://bad_host.plex.tv",
                           "https://user@sp2.plex.tv",
                           "https://x.plex.tv:65536",
                           "https://x.plex.tv/path"};
  for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); i++)
    assert(mpx_plex_resolve_syncplay_url(&c, invalid[i], url, sizeof(url)) ==
           MPX_ERR_PROTOCOL);
  const char *valid[] = {"https://syncplay.plex.tv", "https://sp2.plex.tv:8443",
                         "wss://SP2.syncplay.plex.services"};
  for (size_t i = 0; i < sizeof(valid) / sizeof(*valid); i++) {
    OK(mpx_plex_resolve_syncplay_url(&c, valid[i], url, sizeof(url)));
    assert(!strcmp(url, valid[i]));
    OK(mpx_plex_set_endpoints(&c, auth, pms, url));
    c.ws_last_command = 42;
    OK(mpx_plex_ws_connect(&c, "123456789012345678901234"));
    assert(!c.ws_last_command && !strncmp(live.url, "wss://", 6) &&
           !strstr(live.url, "X-Plex-Token") && !strstr(live.url, "account"));
    OK(mpx_plex_ws_close(&c));
  }
  OK(mpx_plex_set_endpoints(&c, "https://auth.plex.tv", pms,
                            "https://evil.example"));
  strcpy(c.token, "token");
  assert(mpx_plex_ws_connect(&c, "room") == MPX_ERR_PROTOCOL);
  assert(mpx_plex_resolve_syncplay_url(&c, "https://evil.example", url,
                                       sizeof(url)) == MPX_ERR_PROTOCOL);
  const char *local = "http://127.0.0.1:32401";
  OK(mpx_plex_set_endpoints(&c, local, pms, local));
  strcpy(c.token, "token");
  strcpy(c.account_token, "account");
  assert(mpx_plex_resolve_syncplay_url(&c, "http://localhost:32401", url,
                                       sizeof(url)) == MPX_ERR_PROTOCOL);
  assert(mpx_plex_resolve_syncplay_url(&c, "http://127.0.0.1:32402", url,
                                       sizeof(url)) == MPX_ERR_PROTOCOL);
  OK(mpx_plex_resolve_syncplay_url(&c, "https://127.0.0.1:32401", url,
                                   sizeof(url)));
  assert(!strcmp(url, local));
  OK(mpx_plex_ws_connect(&c, "room"));
  assert(!strcmp(live.url, "ws://127.0.0.1:32401/ws?X-Plex-Token=account"));
  OK(mpx_plex_ws_close(&c));
  OK(mpx_plex_set_endpoints(&c, local, pms, "ws://sync.test:1234"));
  OK(mpx_plex_resolve_syncplay_url(&c, "https://SYNC.test:1234", url,
                                   sizeof(url)));
  assert(!strcmp(url, "ws://sync.test:1234"));
  OK(mpx_plex_resolve_syncplay_url(&c, "https://127.0.0.1:32401", url,
                                   sizeof(url)));
  assert(!strcmp(url, local));
  const char *plex_hosts[] = {"https://plex.tv", "https://SP2.PLEX.TV.",
                              "https://sp2.syncplay.plex.services"};
  for (size_t i = 0; i < sizeof(plex_hosts) / sizeof(*plex_hosts); i++) {
    OK(mpx_plex_set_endpoints(&c, local, pms, plex_hosts[i]));
    OK(mpx_plex_ws_connect(&c, "room"));
    assert(!strstr(live.url, "X-Plex-Token"));
    OK(mpx_plex_ws_close(&c));
  }
}

static void test_own_network(void) {
  static const struct {
    const char *server;
    bool local;
  } cases[] = {{"https://192.168.1.5:32400", true},
               {"https://192-168-1-5.0123456789abcdef.plex.direct:32400", true},
               {"https://10.0.2.2:32401", true},
               {"https://172.16.0.9", true},
               {"https://localhost:32401", true},
               {"https://172.32.0.9", false},
               {"https://203-0-113-7.0123456789abcdef.plex.direct:32400", false},
               {"https://10x0x0x1.example", false},
               {"https://10.example", false},
               {"https://plex.example", false}};
  for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
    MpxPlexClient c = {0};
    OK(mpx_plex_set_endpoints(&c, "https://plex.tv", cases[i].server,
                              "https://syncplay.plex.tv"));
    assert(c.server_local == cases[i].local);
  }
}

static void test_live_claim(void) {
  LiveSync live = {0};
  uint8_t buf[512];
  MpxPlexClient c = {
      .ws_connected = true,
      .ws_handle = 1,
      .client_id = "other",
      .net = {.ctx = &live, .ws_poll = live_poll, .ws_send = live_send},
      .io_buf = buf,
      .io_cap = sizeof(buf)};
  MpxSyncState sync;
  OK(mpx_sync_init(&sync, "local", 0, true, 0, 0, mpx_drift_config_default()));
  MpxSyncEvent event = {.kind = MPX_SYNC_EVT_LOCAL_SEEK};
  for (unsigned i = 1; i <= 2; ++i) {
    event.now_ms = i * 100;
    event.position_ms = i * 10000;
    assert(mpx_sync_apply(&sync, &event).accepted);
    OK(mpx_plex_ws_send_state(&c, sync.command_id, sync.position_ms,
                              sync.paused));
  }
  assert(sync.command_id == 2 && sync.authority == MPX_AUTH_CLAIMED &&
         c.ws_last_command == 2);
  assert(strstr(live.sent, "\"doSeek\":true") &&
         strstr(live.sent, "\"ping\":{\"clientLatencyCalculation\":0.000}"));
  OK(mpx_plex_ws_send_state_ex(&c, 2, 20123, true, false, 4567));
  assert(strstr(live.sent, "\"commandId\":2") &&
         strstr(live.sent, "\"ignoringOnTheFly\":{\"client\":2}") &&
         strstr(live.sent,
                "\"paused\":true,\"position\":20.123,\"doSeek\":false") &&
         strstr(live.sent, "\"ping\":{\"clientLatencyCalculation\":4.567}"));
  live.frame = "{\"State\":{\"playstate\":{\"paused\":false,\"position\":0}}}";
  assert(mpx_plex_ws_poll_sync(&c, &sync, 300, &event) == MPX_ERR_INCOMPLETE);
  assert(strstr(live.sent, "\"server\":0"));
  live.frame = "{\"State\":{\"playstate\":{\"paused\":false,\"position\":1},"
               "\"ignoringOnTheFly\":{\"client\":1,\"server\":0}}}";
  assert(mpx_plex_ws_poll_sync(&c, &sync, 400, &event) == MPX_ERR_INCOMPLETE);
  assert(strstr(live.sent, "\"server\":0"));
  live.frame = "{\"State\":{\"playstate\":{\"paused\":true,\"position\":20},"
               "\"ignoringOnTheFly\":{\"client\":2,\"server\":0}}}";
  OK(mpx_plex_ws_poll_sync(&c, &sync, 500, &event));
  assert(event.command_id == 2 && !strcmp(event.from_device_id, "local") &&
         strstr(live.sent, "\"paused\":true"));
  /* The arbiter confirms a self echo without applying the seek twice. */
  assert(mpx_sync_apply(&sync, &event).status == MPX_ERR_SELF_ECHO);
  assert(sync.authority == MPX_AUTH_CONFIRMED && sync.command_id == 2);
  live.frame =
      "{\"State\":{\"playstate\":{\"paused\":false,\"position\":30,"
      "\"setBy\":\"sam\"},\"ignoringOnTheFly\":{\"client\":2,\"server\":1}}}";
  OK(mpx_plex_ws_poll_sync(&c, &sync, 1000, &event));
  assert(event.command_id == 3 && c.ws_last_command == 3 &&
         !strcmp(event.from_device_id, "sam") &&
         strstr(live.sent, "\"playstate\":{\"paused\":false,\"position\":30") &&
         strstr(live.sent, "\"doSeek\":false") &&
         strstr(live.sent, "\"ignoringOnTheFly\":{\"client\":0,\"server\":1}"));
  assert(mpx_sync_apply(&sync, &event).accepted);
  assert(sync.command_id == 3 && !sync.paused && sync.position_ms == 30000);
  live.frame = "{\"State\":{\"playstate\":{\"paused\":false,\"position\":31},"
               "\"ignoringOnTheFly\":{\"client\":0,\"server\":0}}}";
  OK(mpx_plex_ws_poll_sync(&c, &sync, 2000, &event));
  assert(event.command_id == 3 && strstr(live.sent, "\"server\":0"));
  assert(mpx_sync_apply(&sync, &event).accepted && sync.position_ms == 31000);
  live.frame = "{\"Ping\":{\"latencyCalculation\":1.5}}";
  assert(mpx_plex_ws_poll_sync(&c, &sync, 2100, &event) == MPX_ERR_INCOMPLETE);
  assert(!strcmp(live.sent, "{\"Pong\":{\"latencyCalculation\":1.5}}"));
  live.frame =
      "{\"State\":{\"commandId\":8,\"playstate\":{\"paused\":true,"
      "\"position\":1,\"setBy\":\"sam\"},\"ignoringOnTheFly\":{\"server\":1}}}";
  OK(mpx_plex_ws_poll_sync(&c, &sync, 2200, &event));
  assert(event.command_id == 8 && !strcmp(event.from_device_id, "sam") &&
         c.ws_last_command == 8 && strstr(live.sent, "\"server\":1"));
  live.frame = "{\"State\":{\"commandId\":1,\"playstate\":{\"paused\":true,"
               "\"position\":1,\"setBy\":\"sam\"}}}";
  OK(mpx_plex_ws_poll_sync(&c, &sync, 2300, &event));
  assert(event.command_id == 1 && !live.sent[0] && c.ws_last_command == 8);
  /* A numbered tick is still answered when the server stamps it. */
  live.frame = "{\"State\":{\"commandId\":8,\"playstate\":{\"paused\":true,"
               "\"position\":1},\"ping\":{\"latencyCalculation\":4.5}}}";
  OK(mpx_plex_ws_poll_sync(&c, &sync, 2350, &event));
  assert(event.command_id == 8 &&
         strstr(live.sent, "\"latencyCalculation\":4.5") &&
         strstr(live.sent, "\"clientLatencyCalculation\":2.350"));
  live.frame = "{\"State\":{\"playstate\":{\"paused\":false,\"position\":32},"
               "\"ignoringOnTheFly\":{\"server\":8}}}";
  OK(mpx_plex_ws_poll_sync(&c, &sync, 2400, &event));
  assert(event.command_id == sync.command_id + 1 &&
         strstr(live.sent, "\"server\":8"));
  /* Our own change comes back under the name Plex gives a device. */
  event = (MpxSyncEvent){.kind = MPX_SYNC_EVT_LOCAL_SEEK, .position_ms = 40000};
  assert(mpx_sync_apply(&sync, &event).accepted && sync.command_id == 4);
  live.frame =
      "{\"State\":{\"playstate\":{\"paused\":false,\"position\":40,"
      "\"setBy\":\"{\\\"userID\\\":\\\"7\\\",\\\"deviceIdentifier\\\":"
      "\\\"local\\\",\\\"deviceName\\\":\\\"Multiplex\\\"}\"},"
      "\"ignoringOnTheFly\":{\"client\":4,\"server\":9}}}";
  OK(mpx_plex_ws_poll_sync(&c, &sync, 2500, &event));
  assert(event.command_id == 4 && !strcmp(event.from_device_id, "local") &&
         strstr(live.sent, "\"server\":9"));
  assert(mpx_sync_apply(&sync, &event).status == MPX_ERR_SELF_ECHO);
}

static void test_live_sync(void) {
  LiveSync live = {0};
  uint8_t buf[512];
  MpxPlexClient c = {
      .ws_connected = true,
      .ws_handle = 1,
      .net = {.ctx = &live, .ws_poll = live_poll, .ws_send = live_send},
      .io_buf = buf,
      .io_cap = sizeof(buf)};
  MpxSyncEvent event;
  live.frame = "{\"State\":{\"playstate\":{\"paused\":false,\"position\":30.0,"
               "\"setBy\":\"sam\"},\"ignoringOnTheFly\":{\"server\":1}}}";
  OK(mpx_plex_ws_poll(&c, 1000, &event));
  assert(event.command_id == 1 && event.position_ms == 30000 && !event.paused &&
         !strcmp(event.from_device_id, "sam"));
  assert(
      strstr(live.sent, "\"ignoringOnTheFly\":{\"client\":0,\"server\":1}") &&
      strstr(live.sent, "\"doSeek\":false"));
  live.frame = "{\"State\":{\"playstate\":{\"paused\":false,\"position\":75.0,"
               "\"setBy\":\"sam\"},\"ping\":{\"latencyCalculation\":1}}}";
  OK(mpx_plex_ws_poll(&c, 1000, &event));
  assert(event.position_ms == 75000 && !event.paused && event.command_id == 1);
  assert(
      strstr(live.sent, "\"ignoringOnTheFly\":{\"client\":0,\"server\":0}") &&
      strstr(live.sent, "\"latencyCalculation\":1,") &&
      strstr(live.sent, "\"clientLatencyCalculation\":1.0") &&
      !strstr(live.sent, "commandId"));
  live.frame = "{\"Ping\":42}";
  assert(mpx_plex_ws_poll(&c, 1000, &event) == MPX_ERR_INCOMPLETE);
  assert(!strcmp(live.sent, "{\"Pong\":42}") && event.position_ms == 75000);
  /* Servers print a double just off zero, or a long one, with an exponent. */
  static const struct {
    const char *position;
    uint64_t ms;
  } doubles[] = {{"9.5367431640625e-07", 0},  {"-0.0", 0},
                 {"-1.5e-3", 0},              {"1.25e2", 125000},
                 {"7.5E+01", 75000},          {"12.3456e0", 12345},
                 {"1.5e-1", 150}};
  for (size_t i = 0; i < sizeof(doubles) / sizeof(doubles[0]); ++i) {
    char frame[160];
    snprintf(frame, sizeof(frame),
             "{\"State\":{\"playstate\":{\"paused\":false,\"position\":%s,"
             "\"setBy\":\"sam\"}}}",
             doubles[i].position);
    live.frame = frame;
    OK(mpx_plex_ws_poll(&c, 1000, &event));
    assert(event.position_ms == doubles[i].ms);
  }
  live.frame = "{\"State\":{\"playstate\":{\"paused\":false,\"position\":1e99}}}";
  assert(mpx_plex_ws_poll(&c, 1000, &event) == MPX_ERR_PARSE);
  live.frame = "{\"State\":{\"playstate\":{\"position\":30,\"paused\":true},"
               "\"ignoringOnTheFly\":{\"client\":2}}}";
  assert(mpx_plex_ws_poll(&c, 1500, &event) == MPX_ERR_INCOMPLETE);
  assert(strstr(live.sent, "\"server\":0"));
  strcpy(c.client_id, "device");
  OK(mpx_plex_ws_send_state(&c, 2, 30000, true));
  OK(mpx_plex_ws_poll(&c, 1500, &event));
  assert(event.command_id == 2 && !strcmp(event.from_device_id, "device") &&
         strstr(live.sent, "\"server\":0"));
  live.frame = "{\"State\":{\"playstate\":{\"position\":30,\"paused\":true},"
               "\"ignoringOnTheFly\":{\"server\":3},"
               "\"ping\":{\"latencyCalculation\":1.2345}}}";
  OK(mpx_plex_ws_poll(&c, 1750, &event));
  assert(event.command_id == 3 && strstr(live.sent, "\"server\":3") &&
         strstr(live.sent, "\"latencyCalculation\":1.2345,") &&
         strstr(live.sent, "\"clientLatencyCalculation\":1.750"));
  live.frame = "{\"State\":{\"playstate\":{\"position\":0,\"paused\":true}}}";
  OK(mpx_plex_ws_poll(&c, 2000, &event));
  assert(event.paused && !event.position_ms && event.command_id == 3 &&
         strstr(live.sent, "\"server\":0"));
  live.frame = "{\"State\":{\"playstate\":{\"position\":0,\"paused\":true},"
               "\"commandId\":\"bad\"}}";
  assert(mpx_plex_ws_poll(&c, 2000, &event) == MPX_ERR_PARSE && !live.sent[0]);
  live.frame = "{\"State\":{\"playstate\":{\"position\":0,\"paused\":true},"
               "\"ignoringOnTheFly\":{\"server\":-1}}}";
  assert(mpx_plex_ws_poll(&c, 2000, &event) == MPX_ERR_PARSE && !live.sent[0]);
}

/* spec/conformance/README.md, "Answering server ticks" and "Network delay". */
static void test_live_ticks(void) {
  LiveSync live = {0};
  uint8_t buf[512];
  MpxPlexClient c = {
      .ws_connected = true,
      .ws_handle = 1,
      .net = {.ctx = &live, .ws_poll = live_poll, .ws_send = live_send},
      .io_buf = buf,
      .io_cap = sizeof(buf)};
  MpxSyncEvent event;
  const char *tick =
      "{\"State\":{\"playstate\":{\"paused\":false,\"position\":100},"
      "\"ping\":{\"latencyCalculation\":9,\"clientLatencyCalculation\":5.0,"
      "\"serverRtt\":0.02}}}";
  live.frame = tick;
  c.ws_stamp_pending = true;
  mpx_plex_ws_set_local_position(&c, true, 100200);
  OK(mpx_plex_ws_poll(&c, 5100, &event));
  /* 100 ms round trip: half of it, plus the 80 ms the server does not see. */
  assert(c.ws_round_trip_ms == 100 && c.ws_forward_ms == 130 &&
         event.position_ms == 100130);
  assert(strstr(live.sent, "\"position\":100.200,") &&
         strstr(live.sent, "\"clientRtt\":0.100"));
  /* The average moves by 15% of the new sample. */
  live.frame = tick;
  OK(mpx_plex_ws_poll(&c, 5200, &event));
  assert(c.ws_round_trip_ms == 200 && c.ws_forward_ms == 238);
  /* A player further than 400 ms off must not drag the room to it. */
  live.frame = tick;
  mpx_plex_ws_set_local_position(&c, true, 90000);
  OK(mpx_plex_ws_poll(&c, 5100, &event));
  assert(strstr(live.sent, "\"position\":100.") &&
         !strstr(live.sent, "\"position\":90.000"));
  /* Nothing measured, paused, or a peer's change: echo the room. */
  live.frame = "{\"State\":{\"playstate\":{\"paused\":true,\"position\":100}}}";
  mpx_plex_ws_set_local_position(&c, true, 100100);
  OK(mpx_plex_ws_poll(&c, 5200, &event));
  assert(event.position_ms == 100000 &&
         strstr(live.sent, "\"position\":100.000,"));
  /* A repeated stamp is old, not slow: this frame answered without one. */
  c.ws_stamp_pending = false;
  live.frame = tick;
  uint32_t before = c.ws_forward_ms;
  OK(mpx_plex_ws_poll(&c, 60000, &event));
  assert(c.ws_forward_ms == before);
  uint64_t forward = c.ws_forward_ms;
  live.frame = "{\"State\":{\"playstate\":{\"paused\":false,\"position\":100},"
               "\"ignoringOnTheFly\":{\"server\":4}}}";
  OK(mpx_plex_ws_poll(&c, 5300, &event));
  assert(event.position_ms == 100000 + forward &&
         !strstr(live.sent, "\"position\":100.100,"));
  /* A stamp from another clock is not a network. */
  live.frame =
      "{\"State\":{\"playstate\":{\"paused\":false,\"position\":1},"
      "\"ping\":{\"clientLatencyCalculation\":999,\"serverRtt\":0}}}";
  OK(mpx_plex_ws_poll(&c, 5400, &event));
  assert(c.ws_forward_ms == forward);
}

static MpxStatus room_request(void *ctx, const char *method, const char *url,
                              const char *headers, const uint8_t *body,
                              size_t len, uint8_t *buf, size_t cap,
                              MpxHttpResponse *resp) {
  const char *json = ctx;
  assert(!strcmp(url, "https://together.plex.tv/rooms"));
  assert(strstr(headers, "X-Plex-Token: account\r\n") &&
         !strstr(headers, "pms-token"));
  bool create = !strcmp(method, "POST");
  assert(create == (strstr(json, "\"rooms\"") == NULL));
  assert(create || (!strcmp(method, "GET") && !body && !len));
  if (create && strstr(json, "\"sourceUri\"")) {
    const char expected[] =
        "{\"title\":\"A \\\"movie\\\" \\\\ test\\u000a\","
        "\"sourceUri\":\"server://id/com.plexapp.plugins.library/library/"
        "metadata/102\"}";
    assert(strstr(headers, "Content-Type: application/json\r\n"));
    assert(body && len == strlen(expected) && !memcmp(body, expected, len));
  } else
    assert(!body && !len);
  assert(strlen(json) <= cap);
  memcpy(buf, json, strlen(json));
  *resp = (MpxHttpResponse){.status_code = create ? 201 : 200, .body_len = strlen(json)};
  return MPX_OK;
}

static void test_rooms(void) {
  char list[] = "{\"rooms\":[{\"code\":\"MPX-1\",\"syncplayUrl\":"
                "\"wss://syncplay.plex.tv/ws\"},{\"id\":\"room-2\"}]}";
  MpxNetHal net = {.ctx = list, .http_request = room_request};
  uint8_t buf[512];
  MpxPlexClient c;
  const char *base = "https://together.plex.tv/";
  OK(mpx_plex_init(&c, net, (MpxStorageHal){0}, "https://pms", "test", buf,
                   sizeof(buf)));
  OK(mpx_plex_set_endpoints(&c, "https://plex.tv", "https://pms",
                            "https://syncplay.plex.tv"));
  strcpy(c.token, "pms-token");
  strcpy(c.account_token, "account");
  MpxPlexRoom rooms[3], room;
  size_t count = 0;
  OK(mpx_plex_list_rooms(&c, base, rooms, 2, &count));
  assert(count == 2 && !strcmp(rooms[0].code, "MPX-1") &&
         !strcmp(rooms[0].syncplay_url, "wss://syncplay.plex.tv/ws") &&
         !strcmp(rooms[1].code, "room-2") && !rooms[1].syncplay_url[0]);
  OK(mpx_plex_discover_room(&c, base, &room));
  assert(!strcmp(room.code, "MPX-1"));
  OK(mpx_plex_set_endpoints(&c, c.auth_base_url, c.server_base_url,
                            room.syncplay_url));
  assert(!strcmp(c.syncplay_base_url, "wss://syncplay.plex.tv"));
  c.net.ctx = "{\"rooms\":[{\"code\":\"nullable\",\"title\":null,"
              "\"syncplayHost\":\"sp2.plex.tv\",\"syncplayPort\":null}]}";
  OK(mpx_plex_discover_room(&c, base, &room));
  assert(!strcmp(room.code, "nullable") && !room.title[0] &&
         !strcmp(room.syncplay_url, "https://sp2.plex.tv"));
  c.net.ctx = "{\"rooms\":[]}";
  assert(mpx_plex_discover_room(&c, base, &room) == MPX_ERR_NOT_FOUND);
  c.net.ctx =
      "{\"code\":\"MPX-3\",\"syncplayUrl\":\"https://syncplay.plex.tv\"}";
  OK(mpx_plex_create_room(&c, base, &room));
  assert(!strcmp(room.code, "MPX-3") &&
         !strcmp(room.syncplay_url, "https://syncplay.plex.tv"));
  assert(!strcmp(c.syncplay_base_url, "wss://syncplay.plex.tv"));
  c.net.ctx = "{\"code\":\"bad/code\"}";
  assert(mpx_plex_create_room(&c, base, &room) == MPX_ERR_PARSE);
  c.net.ctx =
      "{\"code\":\"room-3\",\"syncplayUrl\":\"wss://evil@syncplay.plex.tv\"}";
  assert(mpx_plex_create_room(&c, base, &room) == MPX_ERR_PARSE);

  char uri[256];
  assert(mpx_plex_build_source_uri("id", "102", uri, 8) ==
         MPX_ERR_BUFFER_TOO_SMALL);
  OK(mpx_plex_build_source_uri("id", "102", uri, sizeof(uri)));
  assert(!strcmp(
      uri, "server://id/com.plexapp.plugins.library/library/metadata/102"));
  const char *short_uri = "server://id/library/metadata/102";
  assert(mpx_plex_source_uri_matches(uri, short_uri));
  assert(mpx_plex_source_uri_matches(short_uri, uri));
  assert(
      !mpx_plex_source_uri_matches(uri, "server://id2/library/metadata/102"));
  assert(
      !mpx_plex_source_uri_matches(uri, "server://id/library/metadata/1020"));
  assert(!mpx_plex_source_uri_matches("", ""));
  c.net.ctx =
      "{\"rooms\":[null,{}, {\"id\":\"bad/code\"},"
      "{\"id\":\"wrong\",\"sourceUri\":\"server://id/library/metadata/101\"},"
      "{\"code\":\"bad-host\",\"syncplayHost\":\"sp2.plex.tv/path\"},"
      "{\"code\":\"bad-port\",\"syncplayHost\":\"sp2.plex.tv\","
      "\"syncplayPort\":65536},"
      "{\"id\":\"123456789012345678901234\",\"title\":\"Movie 102\","
      "\"sourceUri\":\"server://id/library/metadata/102\","
      "\"syncplayHost\":\"sp2.plex.tv\",\"syncplayPort\":8443}]}";
  OK(mpx_plex_list_rooms(&c, base, rooms, 3, &count));
  assert(count == 3 && !strcmp(rooms[0].code, "wrong") &&
         !strcmp(rooms[1].code, "bad-port") &&
         !strcmp(rooms[1].syncplay_url, "https://sp2.plex.tv") &&
         !strcmp(rooms[2].code, "123456789012345678901234"));
  OK(mpx_plex_discover_room_for_media(&c, base, uri, &room));
  assert(!strcmp(room.code, rooms[2].code) &&
         !strcmp(room.title, "Movie 102") &&
         !strcmp(room.source_uri, short_uri) &&
         !strcmp(room.syncplay_url, "https://sp2.plex.tv:8443"));
  assert(mpx_plex_discover_room_for_media(&c, base,
                                          "server://id/library/metadata/103",
                                          &room) == MPX_ERR_NOT_FOUND);
  c.net.ctx =
      "{\"rooms\":[{\"id\":\"full\",\"sourceUri\":"
      "\"server://id/com.plexapp.plugins.library/library/metadata/102\","
      "\"syncplayHost\":\"sp2.plex.tv\",\"syncplayPort\":443}]}";
  OK(mpx_plex_discover_room_for_media(&c, base, short_uri, &room));
  assert(!strcmp(room.code, "full") &&
         !strcmp(room.syncplay_url, "https://sp2.plex.tv"));
  c.net.ctx = "{\"rooms\":[{\"id\":3},{\"code\":\"\"},{\"id\":\"bad\","
              "\"sourceUri\":5}]}";
  OK(mpx_plex_list_rooms(&c, base, rooms, 2, &count));
  assert(count == 1 && !strcmp(rooms[0].code, "bad") &&
         !rooms[0].source_uri[0]);
  /* Plex keeps listing a closed room to everyone who was invited. */
  c.account_id = 7;
  c.net.ctx = "{\"rooms\":["
              "{\"id\":\"closed\",\"createdBy\":9,\"users\":[{\"id\":7}]},"
              "{\"id\":\"mine\",\"createdBy\":7,\"users\":[{\"id\":7}]},"
              "{\"id\":\"open\",\"createdBy\":9,\"users\":[{\"id\":7},"
              "{\"id\":9,\"title\":\"Sam\"}]}]}";
  OK(mpx_plex_list_rooms(&c, base, rooms, 2, &count));
  assert(count == 2 && !strcmp(rooms[0].code, "mine") &&
         mpx_plex_room_host(&rooms[0]) == 7 && !strcmp(rooms[1].code, "open") &&
         mpx_plex_room_host(&rooms[1]) == 9);
  c.net.ctx = "{\"id\":\"created\",\"title\":\"A \\\"movie\\\" \\\\ test\\n\","
              "\"sourceUri\":\"server://id/library/metadata/102\","
              "\"syncplayHost\":\"sp2.plex.tv\"}";
  OK(mpx_plex_create_room_for_media(&c, base, "A \"movie\" \\ test\n", uri,
                                    &room));
  assert(!strcmp(room.code, "created") &&
         !strcmp(room.title, "A \"movie\" \\ test\n") &&
         !strcmp(room.syncplay_url, "https://sp2.plex.tv") &&
         mpx_plex_source_uri_matches(uri, room.source_uri));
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

static void test_blackhole(MpxNetHal net, MpxSockNetContext *ctx,
                           const char *base) {
  uint8_t buf[512];
  MpxPlexClient c;
  OK(mpx_plex_init(&c, net, (MpxStorageHal){0}, base, "local", buf,
                   sizeof(buf)));
  assert(c.ws_idle_ping_ms == 15000 && c.ws_pong_timeout_ms == 5000);
  mpx_plex_ws_set_liveness(&c, 100, 50);
  strcpy(c.token, "silent");
  MpxSyncState sync;
  OK(mpx_sync_init(&sync, "local", 7, false, 12000, 900,
                   mpx_drift_config_default()));
  OK(mpx_plex_ws_connect(&c, "room-1"));
  MpxSyncEvent event;
  const struct timespec tick = {0, 1000000};
  buf[0] = 0;
  for (int i = 0; i < 2000 && !buf[0]; ++i) {
    assert(mpx_plex_ws_poll_sync(&c, &sync, 1000, &event) ==
           MPX_ERR_INCOMPLETE);
    if (!buf[0])
      nanosleep(&tick, NULL);
  }
  assert(buf[0] == '{' && c.ws_last_rx_ms == 1000);
  event = (MpxSyncEvent){
      .kind = MPX_SYNC_EVT_LOCAL_PAUSE, .now_ms = 1010, .position_ms = 12110};
  assert(mpx_sync_apply(&sync, &event).accepted);
  event.kind = MPX_SYNC_EVT_LOCAL_SEEK;
  event.position_ms = 90000;
  assert(mpx_sync_apply(&sync, &event).accepted);
  OK(mpx_plex_ws_send_state(&c, sync.command_id, sync.position_ms,
                            sync.paused));
  assert(mpx_plex_ws_poll_sync(&c, &sync, 1099, &event) == MPX_ERR_INCOMPLETE);
  assert(!c.ws_ping_sent_ms);
  assert(mpx_plex_ws_poll_sync(&c, &sync, 1100, &event) == MPX_ERR_INCOMPLETE);
  assert(c.ws_ping_sent_ms == 1100);
  assert(mpx_plex_ws_poll_sync(&c, &sync, 1149, &event) == MPX_ERR_INCOMPLETE);
  assert(c.ws_ping_sent_ms == 1100 && sync.authority == MPX_AUTH_CLAIMED);
  assert(mpx_plex_ws_poll_sync(&c, &sync, 1150, &event) == MPX_ERR_TIMEOUT);
  assert(!ctx->connected && !c.ws_connected && !c.ws_ping_sent_ms);
  assert(sync.authority == MPX_AUTH_CONFIRMED && sync.command_id == 7 &&
         sync.position_ms == 12000 && !sync.paused &&
         sync.last_update_ms == 900);
  OK(mpx_plex_ws_connect(&c, "room-1"));
  MpxStatus st = MPX_ERR_INCOMPLETE;
  for (int i = 0; i < 2000 && st == MPX_ERR_INCOMPLETE; ++i) {
    st = mpx_plex_ws_poll_sync(&c, &sync, 30000, &event);
    if (st == MPX_ERR_INCOMPLETE)
      nanosleep(&tick, NULL);
  }
  OK(st);
  assert(mpx_sync_apply(&sync, &event).accepted);
  assert(sync.command_id == 7 && sync.position_ms == 12500 && !sync.paused);
  OK(mpx_plex_ws_close(&c));
}

static MpxStatus loopback_host(const char *host, uint8_t out[4]) {
  assert(!strcmp(host, "auth.test") || !strcmp(host, "sync.test") ||
         !strcmp(host, "other.test") || !strcmp(host, "wrong.test"));
  return mpx_parse_ipv4("127.0.0.1", out);
}

static MpxStatus poll_frame(MpxNetHal *net, uint32_t handle, uint8_t *buf,
                            size_t cap, size_t *len) {
  MpxStatus st = MPX_ERR_INCOMPLETE;
  const struct timespec tick = {0, 1000000};
  for (int i = 0; i < 2000 && st == MPX_ERR_INCOMPLETE; ++i) {
    st = net->ws_poll(net->ctx, handle, buf, cap, len);
    if (st == MPX_ERR_INCOMPLETE)
      nanosleep(&tick, NULL);
  }
  return st;
}

static void test_pages(MpxPlexClient *c) {
  static const char path[] = "/library/sections/1/all?type=1";
  MpxCatalogItem page[6];
  size_t count;
  uint32_t total;
  assert(mpx_plex_fetch_rows(c, MPX_SOURCE_SERVER, path, MPX_ITEM_MOVIE, 0, 7,
                             page, 6, &count,
                             &total) == MPX_ERR_BUFFER_TOO_SMALL);
  assert(mpx_plex_fetch_rows(c, MPX_SOURCE_SERVER, "../", MPX_ITEM_MOVIE, 0, 6,
                             page, 6, &count, &total) == MPX_ERR_INVALID_ARG);
  const unsigned starts[] = {0, 6, 996, 1000};
  for (size_t i = 0; i < sizeof(starts) / sizeof(*starts); ++i) {
    unsigned start = starts[i];
    OK(mpx_plex_fetch_rows(c, MPX_SOURCE_SERVER, path, MPX_ITEM_MOVIE, start, 6,
                           page, 6, &count, &total));
    assert(total == 1000 && count == (start > 994 ? 1000 - start : 6));
    for (size_t j = 0; j < count; ++j) {
      char key[16];
      snprintf(key, sizeof(key), "%u", 101 + start + (unsigned)j);
      assert(!strcmp(page[j].rating_key, key) &&
             !strcmp(page[j].title, "Movie") &&
             page[j].kind == MPX_MEDIA_MOVIE && page[j].progress_pct == 25 &&
             page[j].duration_ms == 120000);
    }
  }
}

static void test_loopback(void) {
  char base[64], url[128];
  unsigned port;
  pid_t child = server(&port);
  char auth[64], other[64], sync[64];
  snprintf(base, sizeof(base), "http://127.0.0.1:%u", port);
  snprintf(auth, sizeof(auth), "http://auth.test:%u", port);
  snprintf(other, sizeof(other), "http://other.test:%u", port);
  snprintf(sync, sizeof(sync), "ws://sync.test:%u", port);
  MpxSockNetContext ctx;
  MpxNetHal net;
  OK(mpx_sock_net_init(&ctx, 0, &net));
  assert(ctx.timeout_ms == 5000);
  test_urls(&net);
  ctx.resolve_ipv4 = loopback_host;
  MpxKeyValueStorage kv;
  MpxStorageHal storage;
  OK(mpx_kv_storage_init_ram(&kv, &storage));
  MpxPlexClient client;
  uint8_t buf[4096];
  OK(mpx_plex_init(&client, net, storage, base, "test-client", buf,
                   sizeof(buf)));
  assert(!strcmp(client.auth_base_url, base) &&
         !strcmp(client.syncplay_base_url, base));
  OK(mpx_plex_set_endpoints(&client, "https://plex.tv",
                            "https://pms.test:32400",
                            "wss://together.plex.tv/"));
  assert(!strcmp(client.syncplay_base_url, "wss://together.plex.tv"));
  assert(mpx_plex_set_endpoints(&client, auth, "ws://invalid", sync) ==
         MPX_ERR_INVALID_ARG);
  assert(!strcmp(client.auth_base_url, "https://plex.tv"));
  OK(mpx_plex_set_endpoints(&client, auth, base, sync));
  strcpy(client.token, "must-never-leak");
  assert(mpx_plex_load_token(&client) == MPX_ERR_INVALID_ARG);
  assert(mpx_plex_save_token(&client) == MPX_ERR_INVALID_ARG);
  assert(mpx_plex_clear_token(&client) == MPX_ERR_INVALID_ARG);
  OK(mpx_plex_check_identity(&client));
  assert(!strcmp(client.machine_id, "server-1") &&
         !strcmp(client.server_version, "1.40.0"));
  assert(mpx_plex_load_token(&client) == MPX_ERR_NOT_FOUND);
  OK(mpx_plex_pin_request(&client));
  assert(client.pin_id == 1 && !strcmp(client.pin_code, "A12B"));
  assert(mpx_plex_pin_poll(&client) == MPX_ERR_INCOMPLETE);
  OK(mpx_plex_pin_poll(&client));
  OK(mpx_plex_discover_server(&client));
  assert(!strcmp(client.server_base_url, base) &&
         !strcmp(client.token, "pms-token"));
  OK(mpx_plex_save_token(&client));
  size_t stored;
  OK(storage.read_blob(storage.ctx, "tok_5fbd238b548723b4", buf, sizeof(buf),
                       &stored));
  assert(stored == strlen("pms-token") && !memcmp(buf, "pms-token", stored));
  MpxPlexClient second;
  OK(mpx_plex_init(&second, net, storage, other, "test-client", buf,
                   sizeof(buf)));
  OK(mpx_plex_check_identity(&second));
  assert(!strcmp(second.machine_id, "server-2"));
  assert(mpx_plex_load_token(&second) == MPX_ERR_NOT_FOUND && !second.token[0]);
  OK(mpx_plex_init(&client, net, storage, base, "test-client", buf,
                   sizeof(buf)));
  OK(mpx_plex_set_endpoints(&client, auth, base, sync));
  OK(mpx_plex_check_identity(&client));
  OK(mpx_plex_load_token(&client));
  assert(!strcmp(client.token, "pms-token") &&
         !strcmp(client.account_token, "test-token"));
  client.net.http_request = timeout_request;
  assert(mpx_plex_check_identity(&client) == MPX_ERR_TIMEOUT);
  assert(!strcmp(client.machine_id, "server-1") &&
         !strcmp(client.token, "pms-token") &&
         !strcmp(client.account_token, "test-token"));
  client.net = net;
  strcpy(second.machine_id, "server-1");
  OK(mpx_plex_load_token(&second));
  OK(mpx_plex_check_identity(&second));
  assert(!strcmp(second.machine_id, "server-2") && !second.token[0] &&
         !second.account_token[0]);
  test_pages(&client);
  static MpxApp app;
  OK(mpx_app_init(&app, NULL, 0));
  assert(!app.library_count && !app.home_count);
  OK(mpx_plex_load_libraries(&client, &app));
  assert(app.library_count == 1 && !strcmp(app.libraries[0].key, "1") &&
         app.libraries[0].type == MPX_ITEM_MOVIE &&
         !app.libraries[0].pinned && !strcmp(client.token, "pms-token"));
  /* A server without a DVR has no channels, which is not a failure. */
  OK(mpx_plex_load_channels(&client, &app.guide));
  assert(!app.guide.channel_count);
  test_sync(&client);
  test_blackhole(net, &ctx, base);
  OK(mpx_plex_clear_token(&client));
  assert(!client.token[0] && !client.account_token[0]);
  assert(storage.read_blob(storage.ctx, "acc_5fbd238b548723b4", buf,
                           sizeof(buf), &stored) == MPX_ERR_NOT_FOUND);
  strcpy(client.token, "pms-token");
  test_segment_retry(net, &ctx, base);
  test_playback(&client, base);
  const char *expired[] = {"stale", "expired-page"};
  for (size_t i = 0; i < 2; ++i) {
    strcpy(client.token, expired[i]);
    OK(mpx_plex_save_token(&client));
    MpxCatalogItem page[6];
    size_t count;
    uint32_t total;
    MpxStatus st = mpx_plex_load_libraries(&client, &app);
    assert(st == (i ? MPX_OK : MPX_ERR_UNAUTHORIZED));
    if (i)
      assert(mpx_plex_fetch_rows(&client, MPX_SOURCE_SERVER,
                                 "/library/sections/1/all?type=1",
                                 MPX_ITEM_MOVIE, 0, 6, page, 6, &count,
                                 &total) == MPX_ERR_UNAUTHORIZED);
    assert(!client.token[0] && !client.account_token[0]);
    assert(mpx_plex_load_token(&client) == MPX_ERR_NOT_FOUND);
  }
  snprintf(url, sizeof(url), "ws://127.0.0.1:%u/masked", port);
  uint32_t handle;
  size_t len;
  OK(net.ws_connect(&ctx, url, &handle));
  assert(poll_frame(&net, handle, buf, sizeof(buf), &len) == MPX_ERR_PROTOCOL);
  assert(!ctx.connected);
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

#ifdef MPX_ENABLE_TLS
static pid_t tls_server(unsigned *port, const char *cert, const char *key,
                        int version) {
  int listener = listen_local(port);
  pid_t child = fork();
  assert(child >= 0);
  if (!child) {
    alarm(15);
    signal(SIGPIPE, SIG_IGN);
    SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
    assert(ctx &&
           SSL_CTX_use_certificate_file(ctx, cert, SSL_FILETYPE_PEM) == 1 &&
           SSL_CTX_use_PrivateKey_file(ctx, key, SSL_FILETYPE_PEM) == 1 &&
           SSL_CTX_set_max_proto_version(ctx, version) == 1);
    /* Trusted and streamed HTTPS on one connection, HTTPS after it was closed,
     * WSS, then two negative pairs. */
    for (unsigned i = 0; i < 7; ++i) {
      int fd = accept(listener, NULL, NULL);
      assert(fd >= 0);
      peer = SSL_new(ctx);
      assert(peer && SSL_set_fd(peer, fd) == 1);
      int rc = SSL_accept(peer);
      if (i < 3) {
        assert(rc == 1);
        /* Only the first handshake with a host is a whole one. */
        assert(version != TLS1_2_VERSION || SSL_session_reused(peer) == i > 0);
        assert(!handle_request(fd));
        /* One more ticket, once the answer is out. It is not an answer. */
        if (i == 0 && version == TLS1_3_VERSION)
          assert(SSL_new_session_ticket(peer) == 1 &&
                 SSL_do_handshake(peer) == 1);
        assert(i > 0 || !handle_request(fd));
        (void)SSL_shutdown(peer);
      } else {
        assert(rc != 1);
      }
      SSL_free(peer);
      peer = NULL;
      close(fd);
    }
    SSL_CTX_free(ctx);
    close(listener);
    _exit(0);
  }
  close(listener);
  return child;
}

static MpxStatus count_chunk(void *ctx, const uint8_t *data, size_t n) {
  size_t *received = ctx;
  assert(n > 0 && n <= 4096 && n <= clip_len - *received);
  assert(!memcmp(data, clip + *received, n));
  *received += n;
  return MPX_OK;
}

static void reject_tls(MpxNetHal *net, const char *host, unsigned port) {
  char url[128];
  uint8_t buf[256];
  MpxHttpResponse resp;
  uint32_t handle;
  snprintf(url, sizeof(url), "https://%s:%u/identity", host, port);
  assert(net->http_request(net->ctx, "GET", url, NULL, NULL, 0, buf,
                           sizeof(buf), &resp) == MPX_ERR_PROTOCOL);
  snprintf(url, sizeof(url), "wss://%s:%u/ws", host, port);
  assert(net->ws_connect(net->ctx, url, &handle) == MPX_ERR_PROTOCOL);
}

/* A console that takes 20 ms over every piece. */
static MpxStatus count_slowly(void *ctx, const uint8_t *data, size_t n) {
  const struct timespec work = {0, 20000000};
  (void)nanosleep(&work, NULL);
  return count_chunk(ctx, data, n);
}

static MpxStatus count_idle(void *ctx) {
  ++*(unsigned *)ctx;
  return MPX_OK;
}

static MpxStatus call_off(void *ctx) {
  (void)ctx;
  return MPX_ERR_CANCELLED;
}

/* What happened to the connection, not that TLS stopped because of it. */
static void test_tls_transport(MpxNetHal *net) {
  unsigned port;
  char url[128];
  uint8_t buf[256];
  MpxHttpResponse resp;
  int listener = listen_local(&port);
  snprintf(url, sizeof(url), "https://127.0.0.1:%u/identity", port);
  mpx_sock_set_idle(call_off, NULL);
  MpxStatus st = net->http_request(net->ctx, "GET", url, NULL, NULL, 0, buf,
                                   sizeof(buf), &resp);
  mpx_sock_set_idle(NULL, NULL);
  assert(st == MPX_ERR_CANCELLED);
  close(listener);

  listener = listen_local(&port);
  pid_t child = fork();
  assert(child >= 0);
  if (!child) {
    alarm(15);
    int fd = accept(listener, NULL, NULL);
    const struct linger reset = {1, 0};
    char hello;
    if (fd < 0 || recv(fd, &hello, 1, MSG_PEEK) != 1 ||
        setsockopt(fd, SOL_SOCKET, SO_LINGER, &reset, sizeof(reset)))
      _exit(1);
    close(fd);
    _exit(0);
  }
  close(listener);
  snprintf(url, sizeof(url), "https://127.0.0.1:%u/identity", port);
  assert(net->http_request(net->ctx, "GET", url, NULL, NULL, 0, buf,
                           sizeof(buf), &resp) == MPX_ERR_IO);
  int status;
  assert(waitpid(child, &status, 0) == child && WIFEXITED(status) &&
         WEXITSTATUS(status) == 0);
}

static void test_tls(const char *ca_file, const char *cert, const char *key,
                     int version) {
  unsigned port;
  pid_t child = tls_server(&port, cert, key, version);
  MpxSockNetContext ctx;
  MpxNetHal net;
  OK(mpx_sock_net_init(&ctx, 5000, &net));
  ctx.resolve_ipv4 = loopback_host;
  static MpxMbedTlsContext tls;
  MpxTlsOps ops;
  uint8_t ca[4096];
  FILE *file = fopen(ca_file, "rb");
  assert(file);
  size_t n = fread(ca, 1, sizeof(ca), file);
  assert(n && feof(file) && !ferror(file) && !fclose(file));
  static uint8_t bundle[24576];
  size_t len = 0;
  while (len <= 16384) {
    memcpy(bundle + len, ca, n);
    len += n;
  }
  assert(mpx_tls_mbedtls_init(&tls, bundle, len, &ops) == MPX_ERR_INVALID_ARG);
  bundle[len] = 0;
  OK(mpx_tls_mbedtls_init(&tls, bundle, len + 1, &ops));
  mpx_tls_mbedtls_free(&tls);
  memset(bundle + n, '\n', 8192 - n);
  OK(mpx_tls_mbedtls_init(&tls, bundle, 8192, &ops));
  mpx_tls_mbedtls_free(&tls);
  OK(mpx_tls_mbedtls_init(&tls, ca, n, &ops));
  ctx.tls_ops = &ops;
  char url[128];
  uint8_t buf[256] = {0};
  MpxHttpResponse resp;
  snprintf(url, sizeof(url), "https://127.0.0.1:%u/identity", port);
  OK(net.http_request(&ctx, "GET", url, NULL, NULL, 0, buf, sizeof(buf),
                      &resp));
  assert(resp.status_code == 200 && strstr((char *)buf, "server-1"));
  const struct timespec ticket = {0, 50000000};
  nanosleep(&ticket, NULL);
  assert(ctx.kept.open);
  snprintf(url, sizeof(url), "https://127.0.0.1:%u/video/segments/0.ts", port);
  size_t received = 0;
  /* The interface gets its turns although the data never keeps it waiting. */
  unsigned turns = 0;
  mpx_sock_set_idle(count_idle, &turns);
  OK(net.http_stream(&ctx, "GET", url, NULL, NULL, 0, count_slowly, &received,
                     &resp));
  mpx_sock_set_idle(NULL, NULL);
  assert(turns >= 2); /* One for each TLS record it came in. */
  assert(received == clip_len && resp.body_len == clip_len);
  assert(ctx.kept.open && tls.handshakes <= 1); /* TLS 1.3 counts none. */
  snprintf(url, sizeof(url), "https://127.0.0.1:%u/identity", port);
  OK(net.http_request(&ctx, "GET", url, NULL, NULL, 0, buf, sizeof(buf),
                      &resp));
  uint32_t handle;
  snprintf(url, sizeof(url), "wss://127.0.0.1:%u/ws", port);
  OK(net.ws_connect(&ctx, url, &handle));
  OK(net.ws_send(&ctx, handle, (const uint8_t *)"hello", 5));
  OK(poll_frame(&net, handle, buf, sizeof(buf), &n));
  assert(n == 2 && !memcmp(buf, "ok", n));
  OK(net.ws_close(&ctx, handle));
  test_tls_transport(&net);
  reject_tls(&net, "wrong.test", port);
  mpx_tls_mbedtls_free(&tls);
  OK(mpx_tls_mbedtls_init(&tls, NULL, 0, &ops));
  reject_tls(&net, "127.0.0.1", port);
  mpx_sock_net_shutdown(&ctx);
  mpx_tls_mbedtls_free(&tls);
  int status;
  assert(waitpid(child, &status, 0) == child && WIFEXITED(status) &&
         WEXITSTATUS(status) == 0);
  puts("PASS: HTTPS, streamed HTTPS and WSS, untrusted CA and hostname "
       "mismatch rejected");
}
#endif

typedef struct LiveQuirksHttp {
  int dvr_403_hits;
  int legacy_epg_hits;
  int start_hits;
} LiveQuirksHttp;

static MpxStatus live_quirks_http(void *ctx, const char *method,
                                  const char *url, const char *headers,
                                  const uint8_t *body, size_t body_len,
                                  uint8_t *out, size_t cap,
                                  MpxHttpResponse *resp) {
  (void)method;
  (void)headers;
  (void)body;
  (void)body_len;
  LiveQuirksHttp *q = ctx;
  memset(resp, 0, sizeof(*resp));
  const char *payload = "{}";
  if (strstr(url, "/library/sections/1/all")) {
    payload = "{\"MediaContainer\":{\"size\":1,\"totalSize\":1,\"Metadata\":["
              "{\"ratingKey\":\"383633\",\"title\":\"12 Angry Men\","
              "\"year\":1957,\"duration\":5768768}]}}";
    resp->status_code = 200;
  } else if (strstr(url, "/library/sections/2/all")) {
    payload = "{\"MediaContainer\":{\"size\":1,\"totalSize\":1,\"Metadata\":["
              "{\"ratingKey\":\"9001\",\"title\":\"Pilot\","
              "\"grandparentTitle\":\"Silo\",\"parentIndex\":1,\"index\":1,"
              "\"duration\":2700000}]}}";
    resp->status_code = 200;
  } else if (strstr(url, "/library/sections")) {
    payload = "{\"MediaContainer\":{\"size\":2,\"Directory\":["
              "{\"key\":\"1\",\"type\":\"movie\",\"title\":\"Movies\"},"
              "{\"key\":\"2\",\"type\":\"show\",\"title\":\"Shows\"}]}}";
    resp->status_code = 200;
  } else if (strstr(url, "/livetv/dvrs")) {
    q->dvr_403_hits++;
    payload = "<html>403 Forbidden</html>";
    resp->status_code = 403;
  } else if (strstr(url, "/livetv/epg")) {
    q->legacy_epg_hits++;
    payload = "<html>404 Not Found</html>";
    resp->status_code = 404;
  } else {
    resp->status_code = 404;
  }
  size_t n = strlen(payload);
  assert(n <= cap);
  memcpy(out, payload, n);
  resp->body_len = n;
  return MPX_OK;
}

static MpxStatus fake_media_open_count(void *ctx, MpxMediaKind kind,
                                       const char *url, uint64_t start) {
  (void)kind;
  (void)start;
  LiveQuirksHttp *q = ctx;
  q->start_hits++;
  assert(strstr(url, "directPlay=0") != NULL);
  assert(strstr(url, "directStream=1") != NULL);
  assert(strstr(url, "videoQuality=100") != NULL);
  return MPX_OK;
}

static MpxStatus fake_media_play_ok(void *ctx) {
  (void)ctx;
  return MPX_OK;
}

static void test_live_pms_quirks(void) {
  LiveQuirksHttp state = {0};
  MpxNetHal net = {.ctx = &state, .http_request = live_quirks_http};
  MpxStorageHal storage = {0};
  uint8_t io[4096];
  MpxPlexClient c;
  OK(mpx_plex_init(&c, net, storage, "https://pms.example:32400",
                   "mpx-live-test", io, sizeof(io)));
  strcpy(c.token, "tok-live");
  MpxApp app;
  MpxAppConfig cfg = {"test", "mpx-live-test", MPX_TIER_2, 1024u * 1024u,
                      MPX_PAD_XBOX, false};
  OK(mpx_app_init(&app, &cfg, 0));
  OK(mpx_plex_load_libraries(&c, &app));
  OK(mpx_plex_load_channels(&c, &app.guide));
  assert(app.library_count == 2 && !app.guide.channel_count);
  assert(state.dvr_403_hits == 1 && state.legacy_epg_hits == 0);
  MpxCatalogItem row;
  size_t count;
  uint32_t total;
  OK(mpx_plex_fetch_rows(&c, MPX_SOURCE_SERVER, "/library/sections/1/all?type=1",
                         MPX_ITEM_MOVIE, 0, 1, &row, 1, &count, &total));
  assert(count == 1 && total == 1 && !strcmp(row.rating_key, "383633") &&
         !strcmp(row.subtitle, "1957"));
  OK(mpx_plex_fetch_rows(&c, MPX_SOURCE_SERVER, "/library/sections/2/all?type=4",
                         MPX_ITEM_EPISODE, 0, 1, &row, 1, &count, &total));
  assert(count == 1 && !strcmp(row.show_title, "Silo") &&
         !strcmp(row.subtitle, "S1 \xC2\xB7 E1"));
  MpxMediaHal media = {.ctx = &state,
                       .open_stream = fake_media_open_count,
                       .play = fake_media_play_ok};
  OK(mpx_plex_start_playback(&c, &media, "383633", MPX_MEDIA_MOVIE, 0));
  assert(state.start_hits == 1);
  strcpy(c.auth_base_url, "https://plex.tv");
  strcpy(c.server_base_url, "http://pms.test");
  assert(mpx_plex_start_playback(&c, &media, "383633", MPX_MEDIA_MOVIE, 0) ==
         MPX_ERR_INVALID_ARG);
  assert(state.start_hits == 1);
}

typedef struct {
  const char *method, *path, *response;
  unsigned calls;
  uint16_t status;
} PmsFixture;

static MpxStatus pms_request(void *ctx, const char *method, const char *url,
                             const char *headers, const uint8_t *body,
                             size_t len, uint8_t *buf, size_t cap,
                             MpxHttpResponse *resp) {
  PmsFixture *f = ctx;
  const char base[] = "https://pms.test";
  assert(!strcmp(method, f->method) && !strncmp(url, base, sizeof(base) - 1));
  /* A path ending in & leaves out paging and what rows are trimmed of. */
  size_t fixed = strlen(f->path);
  assert(f->path[fixed - 1] == '&'
             ? !strncmp(url + sizeof(base) - 1, f->path, fixed)
             : !strcmp(url + sizeof(base) - 1, f->path));
  assert(strstr(headers, "X-Plex-Token: test-server\r\n") && !body && !len);
  ++f->calls;
  size_t n = strlen(f->response);
  assert(n <= cap);
  memcpy(buf, f->response, n);
  *resp = (MpxHttpResponse){.status_code = f->status, .body_len = n};
  return MPX_OK;
}

static size_t rows_of(MpxPlexClient *c, PmsFixture *f, const char *path,
                      const char *response, MpxItemType assume,
                      MpxCatalogItem rows[6], uint32_t *total) {
  char wanted[128];
  size_t count = 99;
  snprintf(wanted, sizeof(wanted), "%s?X-Plex-Container-Start=0&", path);
  f->method = "GET";
  f->path = wanted;
  f->response = response;
  OK(mpx_plex_fetch_rows(c, MPX_SOURCE_SERVER, path, assume, 0, 6, rows, 6,
                         &count, total));
  return count;
}

static void test_pms_history(void) {
  static const char hub[] = "/hubs/continueWatching/items";
  PmsFixture f = {.status = 200};
  MpxNetHal net = {.ctx = &f, .http_request = pms_request};
  uint8_t io[4096];
  MpxPlexClient c;
  OK(mpx_plex_init(&c, net, (MpxStorageHal){0}, "https://pms.test", "client",
                   io, sizeof(io)));
  strcpy(c.token, "test-server");
  MpxCatalogItem rows[6];
  uint32_t total;
  assert(!rows_of(&c, &f, hub, "{\"MediaContainer\":{\"size\":0}}",
                  MPX_ITEM_UNKNOWN, rows, &total) &&
         !total);
  assert(rows_of(&c, &f, hub,
                 "{\"MediaContainer\":{\"totalSize\":2,\"Metadata\":["
                 "{\"ratingKey\":\"42\",\"type\":\"movie\",\"title\":\"Film\","
                 "\"duration\":120000,\"viewOffset\":5123,\"thumb\":\"/p\","
                 "\"art\":\"/a\",\"year\":2025},"
                 "{\"ratingKey\":\"43\",\"type\":\"episode\",\"title\":"
                 "\"Pilot\",\"viewCount\":1}]}}",
                 MPX_ITEM_UNKNOWN, rows, &total) == 2 &&
         total == 2);
  const MpxCatalogItem *movie = &rows[0];
  assert(movie->kind == MPX_MEDIA_MOVIE && movie->view_offset_ms == 5123 &&
         movie->progress_pct == 4 && !strcmp(movie->thumb, "/p") &&
         !strcmp(movie->art, "/a") && strstr(movie->subtitle, "2025") &&
         rows[1].kind == MPX_MEDIA_TV && rows[1].watched);

  static MpxApp app;
  OK(mpx_app_init(&app, NULL, 0));
  OK(mpx_app_set_screen(&app, MPX_SCREEN_HOME));
  mpx_app_play(&app, movie, UINT32_MAX);
  assert(app.screen == MPX_SCREEN_PLAYER && app.player_pos_ms == 5123);

  /* Only whole intro and credits markers count, inside the title. */
  f.path = "/library/metadata/42?includeMarkers=1&";
  f.response =
      "{\"MediaContainer\":{\"Metadata\":[{\"Marker\":["
      "{\"type\":\"ad\",\"startTimeOffset\":0,\"endTimeOffset\":100},"
      "{\"type\":\"intro\",\"startTimeOffset\":3,\"endTimeOffset\":2},"
      "{\"type\":\"credits\",\"startTimeOffset\":0,\"endTimeOffset\":"
      "4294967296},"
      "{\"type\":\"intro\",\"startTimeOffset\":5000,\"endTimeOffset\":45000},"
      "{\"type\":\"credits\",\"startTimeOffset\":100000,\"endTimeOffset\":"
      "120000}"
      "],\"Chapter\":[{\"tag\":\"Opening\",\"startTimeOffset\":0,"
      "\"thumb\":\"/library/media/9/chapterImages/1\"},"
      "{\"tag\":\"\",\"startTimeOffset\":60000},"
      "{\"tag\":\"Twice\",\"startTimeOffset\":60000}]}]}}";
  OK(mpx_plex_prepare_playback(&c, &app));
  assert(app.marker_count == 2 && app.markers[0].type == MPX_MARKER_INTRO &&
         app.markers[0].end_ms == 45000 &&
         app.markers[1].type == MPX_MARKER_CREDITS &&
         app.markers[1].start_ms == 100000);
  assert(app.chapter_count == 2 && !strcmp(app.chapters[0].title, "Opening") &&
         !strcmp(app.chapters[0].thumb, "/library/media/9/chapterImages/1") &&
         !strcmp(app.chapters[1].title, "Chapter 2") &&
         app.chapters[1].start_ms == 60000);

  f.response = "{\"MediaContainer\":{\"Metadata\":[{}]}}";
  OK(mpx_plex_prepare_playback(&c, &app));
  assert(!app.marker_count && !app.chapter_count);

  /* What each history choice sends, refused and then accepted. */
  static const struct {
    MpxHistoryAction action;
    const char *method, *path;
  } changes[] = {
      {MPX_HISTORY_REMOVE, "PUT",
       "/actions/removeFromContinueWatching?ratingKey=42"},
      {MPX_HISTORY_WATCHED, "GET",
       "/:/scrobble?identifier=com.plexapp.plugins.library&key=42"},
      {MPX_HISTORY_UNWATCHED, "GET",
       "/:/unscrobble?identifier=com.plexapp.plugins.library&key=42"}};
  static MpxLoader loader;
  for (size_t i = 0; i < sizeof(changes) / sizeof(*changes); ++i)
    for (unsigned accepted = 0; accepted < 2; ++accepted) {
      f.method = changes[i].method;
      f.path = changes[i].path;
      f.response = "";
      f.status = accepted ? 200 : 503;
      f.calls = 0;
      app.item = *movie;
      app.request = (MpxRequest){.kind = MPX_REQUEST_HISTORY,
                                 .shown = true,
                                 .history = changes[i].action,
                                 .key = "42"};
      app.message_ms = 0;
      MpxLoaderEvent event;
      OK(mpx_loader_step(&loader, &c, &app, &event));
      assert(f.calls == 1 && app.request.kind == MPX_REQUEST_NONE);
      assert((app.message_ms > app.now_ms) == !accepted);
      assert((app.item.view_offset_ms == 0) == accepted);
      assert(app.item.watched ==
             (accepted && changes[i].action == MPX_HISTORY_WATCHED));
    }
  f.status = 200;

  assert(rows_of(&c, &f, "/library/sections/1/collections",
                 "{\"MediaContainer\":{\"size\":4,\"Metadata\":["
                 "{\"title\":\"Missing key\"},{\"ratingKey\":\"903\"},"
                 "{\"ratingKey\":\"901\",\"title\":\"Sci-Fi\","
                 "\"childCount\":2},"
                 "{\"ratingKey\":\"904\",\"title\":\"Docs\","
                 "\"childCount\":\"12\"}]}}",
                 MPX_ITEM_COLLECTION, rows, &total) == 2);
  assert(!strcmp(rows[0].rating_key, "901") &&
         !strcmp(rows[0].title, "Sci-Fi") &&
         !strcmp(rows[0].subtitle, "2 items") &&
         !strcmp(rows[1].rating_key, "904") &&
         !strcmp(rows[1].subtitle, "12 items"));
  assert(rows_of(&c, &f, "/playlists",
                 "{\"MediaContainer\":{\"size\":4,\"Metadata\":["
                 "{\"ratingKey\":\"802\",\"title\":\"\"},"
                 "{\"ratingKey\":\"12345678901234567890123456789012\","
                 "\"title\":\"Oversized key\"},"
                 "{\"ratingKey\":\"801\",\"type\":\"playlist\",\"title\":"
                 "\"Friday Night\",\"leafCount\":\"3\"}]}}",
                 MPX_ITEM_PLAYLIST, rows, &total) == 1 &&
         !strcmp(rows[0].rating_key, "801") &&
         !strcmp(rows[0].subtitle, "3 items"));
  assert(mpx_plex_scrobble(&c, "1&key=2") == MPX_ERR_INVALID_ARG);
  puts("PASS: PMS history, markers, collections and playlists");
}

/* A Date header is the console's only clock. */
static void test_dates(void) {
  assert(mpx_http_parse_date("Wed, 23 Dec 2026 20:50:00 GMT") == 1798059000u);
  assert(mpx_http_parse_date("Tue, 29 Feb 2028 00:00:01 GMT") == 1835395201u);
  static const char *const bad[] = {"", "yesterday",
                                    "Wed, 32 Dec 2026 20:50:00 GMT",
                                    "Wed, 23 Foo 2026 20:50:00 GMT"};
  for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); ++i)
    assert(!mpx_http_parse_date(bad[i]));
}

int main(int argc, char **argv) {
#ifdef MPX_ENABLE_TLS
  assert(argc == 5);
#else
  assert(argc == 2);
#endif
  alarm(30);
  test_ws();
  test_ts(argv[1]);
  test_pcm();
  test_pcm_play();
  test_pending_stop_and_catchup();
  test_kept_connection();
  test_idle_goodbye();
  test_silent_connection();
  test_detached_tls();
  test_one_scrobble();
  test_music_transcode();
  test_book();
  test_two_pending_stops();
  test_real_resume();
  test_dropped_transcode();
  test_copied_video();
  test_live_reserve();
  test_live_window();
  test_live_sync();
  test_live_ticks();
  test_liveness();
  test_live_claim();
  test_sync_endpoints();
  test_own_network();
  test_rooms();
  test_live_pms_quirks();
  test_pms_history();
  test_dates();
  test_storage(NULL);
  char dir[] = "mpx-kv-XXXXXX";
  assert(mkdtemp(dir));
  test_storage(dir);
  assert(!rmdir(dir));
  test_loopback();
#ifdef MPX_ENABLE_TLS
  test_tls(argv[2], argv[3], argv[4], TLS1_3_VERSION);
  test_tls(argv[2], argv[3], argv[4], TLS1_2_VERSION);
#endif
  puts("PASS: RFC 6455, MPEG-TS, PCM, RAM/file storage, loopback Plex, HLS and "
       "SyncPlay");
  return 0;
}
