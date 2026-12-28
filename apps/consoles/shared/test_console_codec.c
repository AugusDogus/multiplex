/* Plays the emulator's HLS fixtures through the real player into a
 * framebuffer, as a console does. Run test-console-codec.sh. */
#include "mpx_console_audio.h"
#include "mpx_console_codec.h"
#include "mpx_video_bt601.h"

#include <assert.h>
#include <libavcodec/avcodec.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { FB_W = 320, FB_H = 240 };

static MpxConsoleCodec codec;
static MpxMediaPlayer player;
static MpxPlayerBuffer buffer;
static MpxFbRenderer renderer;
static MpxMediaHal media;
static uint32_t pixels[FB_W * FB_H];
static uint64_t audible;
static bool song; /* A track instead: its segments have no picture. */

static MpxStatus fetch(void *ctx, const char *method, const char *url,
                       const char *headers, const uint8_t *body, size_t len,
                       uint8_t *out, size_t cap, MpxHttpResponse *response) {
  (void)ctx, (void)method, (void)headers, (void)body, (void)len;
  response->status_code = 200;
  if (strstr(url, ".m3u8") != NULL) {
    static const char seconds[] = "#EXTM3U\n"
                                  "#EXTINF:1.000,\nclip0.ts\n"
                                  "#EXTINF:1.000,\nclip1.ts\n"
                                  "#EXTINF:1.000,\nclip2.ts\n"
                                  "#EXTINF:1.000,\nclip3.ts\n"
                                  "#EXT-X-ENDLIST\n";
    static const char playlist[] = "#EXTM3U\n"
                                   "#EXTINF:2.000,\nclip0.ts\n"
                                   "#EXTINF:2.000,\nclip1.ts\n"
                                   "#EXTINF:2.000,\nclip2.ts\n"
                                   "#EXT-X-ENDLIST\n";
    response->body_len = song ? sizeof(seconds) - 1u : sizeof(playlist) - 1u;
    memcpy(out, song ? seconds : playlist, response->body_len);
    return MPX_OK;
  }
  char name[] = "clip0.mpegts";
  if (song)
    memcpy(name, "song", 4u);
  name[4] = strstr(url, "clip")[4];
  FILE *file = fopen(name, "rb");
  assert(file != NULL);
  response->body_len = fread(out, 1, cap, file);
  assert(feof(file) && !ferror(file));
  fclose(file);
  return MPX_OK;
}

static MpxStatus pcm_open(void *ctx, uint32_t rate, uint8_t channels) {
  (void)ctx, (void)rate, (void)channels;
  return MPX_OK;
}
static MpxStatus pcm_submit(void *ctx, const int16_t *s, size_t frames) {
  (void)ctx;
  for (size_t i = 0; i < frames * 2u; ++i)
    audible += s[i] != 0;
  return MPX_OK;
}
static MpxStatus pcm_close(void *ctx) {
  (void)ctx;
  return MPX_OK;
}

static uint64_t draw(void) {
  static MpxDrawList list;
  mpx_drawlist_reset(&list, MPX_TIER_4);
  assert(mpx_draw_video_plane_full_bleed(&list, 1u, 16u, 9u, 0x000000ffu, 0u) ==
         MPX_OK);
  MpxFbTarget target = {pixels, FB_W, FB_H, FB_W, MPX_FB_PIX_ARGB8888, false};
  mpx_fb_renderer_set_video_position_ms(&renderer, player.position_ms);
  assert(mpx_fb_render_drawlist(&renderer, &target, &list) == MPX_OK);
  uint64_t hash = UINT64_C(14695981039346656037);
  for (size_t i = 0; i < FB_W * FB_H; ++i)
    hash = (hash ^ pixels[i]) * UINT64_C(1099511628211);
  return hash;
}

static void open_title(void) {
  mpx_console_codec_reset(&codec);
  assert(media.open_stream(&player, MPX_MEDIA_MOVIE, "https://test/a.m3u8",
                           0u) == MPX_OK);
  assert(media.play(&player) == MPX_OK);
}

/* A picture that comes late leaves the sound dry, then hands over all of it at
 * once. Playing on from there must leave room for the next late one. */
static void test_late_pictures(void) {
  static MpxPcmRingAudio ring;
  static int16_t late[7000 * 2], grain[256 * 2];
  MpxAudioHal audio;
  bool started = false;
  assert(mpx_pcm_ring_init(&ring, &audio) == MPX_OK);
  assert(audio.open_pcm(audio.ctx, 48000u, 2u) == MPX_OK);
  assert(audio.submit_pcm16(audio.ctx, late, 7000u) == MPX_OK);
  mpx_audio_next_grain(&ring, grain, 256u, &started);
  assert(started);
  /* 80 ms at once, then the same time played: nothing is lost. */
  for (int i = 0; i < 20; ++i) {
    assert(audio.submit_pcm16(audio.ctx, late, 3840u) == MPX_OK);
    for (int played = 0; played < 3840; played += 256)
      mpx_audio_next_grain(&ring, grain, 256u, &started);
    assert(started);
  }
  assert(ring.frames_dropped == 0u);
}

static int to_rgb(MpxYuvGains k, int y, int u, int v, int c) {
  const int add = c == 0   ? k.rv * (v - 128)
                  : c == 1 ? -k.gu * (u - 128) - k.gv * (v - 128)
                           : k.bu * (u - 128);
  return ((y - 16) * k.y + add + 128) >> 8;
}

/* A chip that only knows BT.601 shows a restated BT.709 picture as it is. */
static void test_restated_colors(void) {
  const MpxYuvGains sd = mpx_yuv_gains(false, false);
  const MpxYuvGains hd = mpx_yuv_gains(true, false);
  for (int u = 16; u <= 240; ++u)
    for (int v = 16; v <= 240; ++v) {
      const MpxBt601Block b = mpx_bt601_from_bt709((uint8_t)u, (uint8_t)v);
      for (int y = 16; y <= 235; y += 3)
        for (int c = 0; c < 3; ++c) {
          const int want = to_rgb(hd, y, u, v, c);
          const int got = to_rgb(sd, y + b.y_add, b.u, b.v, c);
          /* What the screen cannot show does not matter. */
          assert(want < 0 || want > 255 || abs(want - got) <= 4);
        }
    }
}

int main(void) {
  test_restated_colors();
  test_late_pictures();
  MpxNetHal net = {.http_request = fetch};
  MpxAudioHal audio = {.open_pcm = pcm_open,
                       .submit_pcm16 = pcm_submit,
                       .close = pcm_close};
  mpx_fb_renderer_init(&renderer, NULL, 0u);
  assert(mpx_player_init(&player, net, &audio, buffer.net_buf,
                         sizeof(buffer.net_buf), &media) == MPX_OK);
  assert(mpx_console_codec_init(&codec) == MPX_OK);
  assert(mpx_console_codec_attach(&codec, &player, &renderer) == MPX_OK);

  /* The picture moves all the way through each 2 s segment, not once in it. */
  open_title();
  unsigned pictures = 0;
  uint64_t last = 0;
  while (player.position_ms < 5900u) {
    uint64_t now = draw();
    pictures += now != last;
    last = now;
    assert(mpx_player_step(&player, 16u) == MPX_OK);
  }
  mpx_console_codec_log(&codec);
  printf("pictures=%u audible=%" PRIu64 "\n", pictures, audible);
  assert(pictures >= 65u); /* 12 a second */
  assert(audible > 5900u * 48u);
  assert(mpx_console_codec_status(&codec) == MPX_OK);

  /* A small picture that says it has HD colors gets them. The clips say
   * nothing, so this one says it for them. */
  MpxFbVideoFrame frame;
  assert(renderer.video_hook.pull_frame(renderer.video_hook.ctx,
                                        player.position_ms, &frame) == MPX_OK);
  assert(!frame.bt709);
  assert(media.close(&player) == MPX_OK);
  open_title();
  assert(draw() != 0u);
  codec.media.frames[0]->colorspace = AVCOL_SPC_BT709;
  assert(renderer.video_hook.pull_frame(renderer.video_hook.ctx,
                                        player.position_ms, &frame) == MPX_OK);
  assert(frame.height < 576u && frame.bt709);
  assert(media.close(&player) == MPX_OK);

  /* A new title starts from its own first picture. */
  open_title();
  (void)draw();
  assert(codec.media.stats.video_shown == 1u);

  /* A song after it is heard from end to end, with no video decoder open. */
  assert(media.close(&player) == MPX_OK);
  song = true;
  audible = 0u;
  mpx_console_codec_reset(&codec);
  assert(media.open_stream(&player, MPX_MEDIA_MUSIC, "https://test/a.m3u8",
                           0u) == MPX_OK);
  assert(media.play(&player) == MPX_OK);
  while (player.state == MPX_PLAYER_PLAYING)
    assert(mpx_player_step(&player, 16u) == MPX_OK);
  mpx_console_codec_log(&codec);
  printf("song: position=%" PRIu64 " audible=%" PRIu64 "\n", player.position_ms,
         audible);
  assert(player.position_ms == 4000u && audible > 3850u * 48u * 2u);
  assert(codec.media.video == NULL && player.ts.video_pes_count == 0u);

  /* At other speeds the sound lasts as long as the song takes at each. */
  static const int32_t rates[] = {500, 1500, 2000};
  for (size_t i = 0u; i < 3u; ++i) {
    assert(media.close(&player) == MPX_OK);
    mpx_console_codec_reset(&codec);
    assert(media.open_stream(&player, MPX_MEDIA_MUSIC, "https://test/a.m3u8",
                             0u) == MPX_OK);
    mpx_player_set_speed(&player, rates[i]);
    assert(media.play(&player) == MPX_OK);
    unsigned ms = 0u;
    audible = 0u;
    for (; player.state == MPX_PLAYER_PLAYING; ms += 16u)
      assert(mpx_player_step(&player, 16u) == MPX_OK);
    const uint64_t heard = audible / 96u;
    printf("song at %.1fx: %u ms, %" PRIu64 " of them heard\n",
           rates[i] / 1000.0, ms, heard);
    assert(ms * (unsigned)rates[i] / 1000u < 4100u && heard + 160u > ms &&
           heard < ms + 40u);
    assert(codec.media.stats.pcm_underruns == 0u);
  }
  mpx_player_set_speed(&player, 1000);
  assert(codec.media.stats.video_decoded == 0u &&
         codec.media.stats.pcm_underruns == 0u &&
         codec.media.stats.audio_errors == 0u);

  assert(media.close(&player) == MPX_OK);
  mpx_console_codec_free(&codec);
  assert(player.read_pcm == NULL && renderer.video_hook.pull_frame == NULL);
  puts("console codec: PASS");
  return 0;
}
