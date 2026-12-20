/* Run ./test-gx-codec.sh with host libavcodec, libavutil and FAAD2. */
#include "gx_media_codec.h"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static MpxGxContext gx;
static MpxGxMediaCodec codec;
static MpxPlayerBuffer buffer;

static MpxStatus fetch(void *ctx, const char *method, const char *url,
                       const char *headers, const uint8_t *body, size_t len,
                       uint8_t *out, size_t cap, MpxHttpResponse *response) {
  (void)ctx;
  (void)method;
  (void)headers;
  (void)body;
  (void)len;
  response->status_code = 200;
  if (strstr(url, ".m3u8")) {
    const char playlist[] = "#EXTM3U\n#EXTINF:2.000,\nclip0.ts\n"
                            "#EXTINF:2.000,\nclip1.ts\n#EXT-X-ENDLIST\n";
    assert(sizeof(playlist) <= cap);
    memcpy(out, playlist, sizeof(playlist));
    response->body_len = sizeof(playlist) - 1;
  } else {
    FILE *file =
        fopen(strstr(url, "clip0.ts") ? "clip0.mpegts" : "clip1.mpegts", "rb");
    assert(file);
    response->body_len = fread(out, 1, cap, file);
    assert(feof(file) && !ferror(file));
    fclose(file);
  }
  return MPX_OK;
}

static uint64_t present(uint64_t pos) {
  MpxGxYuv420Frame f;
  assert(gx.media_ctx.position_ms == pos);
  assert(gx.decode_hook.pull_frame(gx.decode_hook.ctx, pos, &f) == MPX_OK);
  assert(f.y_plane && f.u_plane && f.v_plane && f.width == 160 &&
         f.height == 90);
  assert(f.pts_ms <= pos && pos - f.pts_ms < 170);
  assert(codec.non_uniform_y_samples > 0);
  return f.pts_ms;
}

int main(void) {
  MpxNetHal net = {.http_request = fetch};
  MpxMediaPlayer *p = &gx.media_ctx;
  assert(mpx_player_init(p, net, NULL, buffer.net_buf, sizeof(buffer.net_buf),
                         &gx.media) == MPX_OK);
  assert(mpx_gx_media_attach(&codec, &gx) == MPX_OK);
  assert(gx.media.open_stream(p, MPX_MEDIA_MOVIE, "https://test/clip.m3u8",
                              0) == MPX_OK);
  assert(gx.media.play(p) == MPX_OK);
  uint64_t previous = 0;
  unsigned distinct = 0;
  for (unsigned i = 0; i < 100; ++i) {
    if (i)
      assert(mpx_player_step(p, 20) == MPX_OK);
    uint64_t pts = present(i * 20);
    assert(pts >= previous);
    distinct += !i || pts != previous;
    previous = pts;
  }
  assert(distinct >= 15 && p->segments_fetched == 1);
  assert(mpx_player_step(p, 20) == MPX_OK);
  assert(present(2000) == 2000);
  assert(mpx_player_step(p, 1800) == MPX_OK);
  uint64_t second = present(3800);
  assert(second > 3500 && p->segments_fetched == 2);
  assert(gx.media.seek_ms(p, 0) == MPX_OK);
  assert(present(0) == 0);
  assert(mpx_player_step(p, 100) == MPX_OK);
  uint64_t replay = present(100);
  assert(replay > 0 && replay < previous);
  /* Force a second complete segment into the pool before another pull. */
  assert(mpx_player_step(p, 1900) == MPX_OK);
  assert(codec.count == MPX_GX_VIDEO_SLOTS);
  assert(present(2000) >= 1833);
  assert(mpx_player_step(p, 1800) == MPX_OK);
  assert(present(3800) > 3500);

  /* A nonzero playback origin must not expose even the first frame early. */
  assert(gx.media.close(p) == MPX_OK);
  mpx_gx_media_reset(&codec);
  assert(gx.media.open_stream(p, MPX_MEDIA_MOVIE, "https://test/clip.m3u8",
                              5000) == MPX_OK);
  MpxGxYuv420Frame future;
  assert(gx.decode_hook.pull_frame(gx.decode_hook.ctx, 4999, &future) ==
         MPX_ERR_INCOMPLETE);
  assert(present(5000) == 5000);
  printf("pulls=100 distinct=%u last=%" PRIu64 " second=%" PRIu64
         " rewind=0 replay=%" PRIu64 "\n",
         distinct, previous, second, replay);
  assert(gx.media.close(p) == MPX_OK);
  mpx_gx_media_reset(&codec);
}
