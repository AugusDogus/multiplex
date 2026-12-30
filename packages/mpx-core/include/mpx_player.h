#ifndef MPX_PLAYER_H
#define MPX_PLAYER_H
#include "mpx_hal.h"
#include "mpx_hls.h"
#include "mpx_stretch.h"
#include "mpx_ts.h"

#ifdef __cplusplus
extern "C" {
#endif

/* How every request to Plex describes this client. */
#define MPX_PLEX_PLAYER_HEADERS                                                \
  "X-Plex-Product: Multiplex\r\nX-Plex-Version: " MPX_VERSION "\r\n"      \
  "X-Plex-Platform: Web\r\nX-Plex-Device: Console\r\n"                        \
  "X-Plex-Device-Name: Multiplex Console\r\n"

typedef enum MpxPlayerState {
  MPX_PLAYER_IDLE,
  MPX_PLAYER_OPEN,
  MPX_PLAYER_PLAYING,
  MPX_PLAYER_PAUSED,
  MPX_PLAYER_ENDED
} MpxPlayerState;
typedef struct MpxPlayerBuffer {
  uint8_t net_buf[262144];
} MpxPlayerBuffer;
/* Platform codecs receive compressed slices via ts.on_pes / ts.ctx. The
 * optional PCM reader renders 48 kHz stereo into caller-provided storage.
 * MPX_OK means the reader filled every requested stereo frame. */
typedef MpxStatus (*MpxPcmReader)(void *ctx, uint64_t position_ms,
                                  int16_t *stereo, size_t frames);
enum {
  MPX_PLAYER_MAX_PENDING_STOPS = 4,
  /* Nearer than this to its newest part, a live stream would run dry. */
  MPX_PLAYER_LIVE_SLACK_MS = 1000,
  /* Where Plex starts the time stamps of every film. */
  MPX_PLAYER_STAMPS_FROM_MS = 10000
};
typedef struct MpxPendingStop {
  char url[MPX_HLS_URI_MAX], headers[288];
} MpxPendingStop;

typedef struct MpxMediaPlayer {
  MpxNetHal net;
  MpxAudioHal audio;
  MpxHlsSegmentRing hls;
  MpxTsDemuxer ts;
  /* Flush decoder queues before new PES data arrives on an HLS seek. */
  void (*on_seek)(void *ctx, uint64_t target_ms);
  /* A piece broke off while it came: forget that part of it, and nothing else.
   * Without this hook on_seek is called. */
  void (*on_cut)(void *ctx);
  /* Whether the queue still has room for so much more of the title. */
  bool (*has_room)(void *ctx, uint32_t ms);
  void *on_seek_ctx;
  MpxPcmReader read_pcm;
  MpxPlayerState state;
  MpxMediaKind kind;
  char url[MPX_HLS_URI_MAX], playlist_url[MPX_HLS_URI_MAX];
  char stop_url[MPX_HLS_URI_MAX];
  union {
    MpxPendingStop pending_stops[MPX_PLAYER_MAX_PENDING_STOPS];
    /* Consoles use the four-slot queue. Keep this first-slot alias for
     * tests and ABI compatibility. */
    char pending_stop_url[MPX_HLS_URI_MAX];
  };
  /* A PES is not a decoded frame. Only the platform video decoder may
   * increment video_frames_decoded after producing an image. */
  uint64_t audio_frames_decoded, video_frames_decoded;
  bool has_audio_decoder;
  uint64_t position_ms, segments_fetched, bytes_downloaded;
  /* origin_ms is where the playlist's zero lies in the title, and
   * transcode_from_ms where the server began making segments. */
  uint64_t segment_start_ms, segment_end_ms, origin_ms, transcode_from_ms;
  /* A server that keeps the video as it is can only cut it at some pictures, and
   * still lists even segments. With by_stamps set, segment_start_ms and
   * segment_end_ms come from the time stamps in the data, which are the title's
   * own and MPX_PLAYER_STAMPS_FROM_MS. weighs_stamps: the next segment decides. */
  bool by_stamps, weighs_stamps;
  /* Live: what the server listed last, on the same clock. */
  uint64_t live_oldest_ms, live_newest_ms;
  /* How fast the title plays: the speed a viewer chose, at which its sound is
   * stretched to keep its pitch, times a room's nudge of a few hundredths, which
   * hands over as much more or less sound for the console to even out. */
  int32_t speed_milli, rate_milli;
  uint32_t fraction;
  MpxStretch stretch;
  /* Set by a decoder that queues compressed data: how long before the end of
   * what is there mpx_player_fetch_ahead gets more. 0 for the others. Faster than
   * normal it is as long in real time, as far as has_room allows. */
  uint32_t ahead_ms;
  /* Set by a console whose sound follows a rate that is nudged a little, as with
   * mpx_pcm_ring_play. Live TV may then go slower to keep some in reserve. */
  bool stretches_sound;
  /* May be NULL. Called before the sound is closed when the stream ended by
   * itself, to wait until the last of it was heard. */
  void (*hear_out)(void *ctx);
  void *hear_out_ctx;
  /* The decoder calls this after each picture, which may take longer than there
   * is sound waiting. It lets playback go on for the time that passed. */
  void (*play_on)(void *ctx);
  void *play_on_ctx;
  uint32_t since_reopen_ms; /* Played since a dropped transcode was reopened. */
  bool restarting; /* The last new start did not get as far as a picture. */
  /* The last request for the title ran out of time. The server is not asked to
   * stop then, which would take as long again: that waits in pending_stops. */
  bool silent;
  uint16_t last_status; /* Of the last answer for the title, or 0 without one. */
  /* Music: a server lists a track a second at a time, however long it is, so the
   * list is read in parts. Entries of one length, named by numbers in order, say
   * about where any second is, and which one was found there. */
  struct {
    bool on;
    uint64_t next, first; /* Bytes: the next entry to read, and the first. */
    size_t entry_len;     /* 0 when they are not like that. */
    uint64_t number;      /* Of the first. */
    uint32_t entry_ms;
  } list;
  bool has_net_buf, full_window;
  uint8_t *net_buf;
  size_t net_buf_cap, media_len, wav_frames;
} MpxMediaPlayer;

MpxStatus mpx_player_init(MpxMediaPlayer *player, MpxNetHal net,
                          const MpxAudioHal *audio_opt, uint8_t *work_buf,
                          size_t work_cap, MpxMediaHal *out_media);
MpxStatus mpx_player_step(MpxMediaPlayer *player, uint32_t delta_ms);
/* While it does, a console must not dim the screen or go to sleep. Music only
 * keeps it from going to sleep. */
static inline bool mpx_player_shows_film(const MpxMediaPlayer *player) {
  return player->state == MPX_PLAYER_PLAYING && player->kind != MPX_MEDIA_MUSIC;
}
/* From 500 to 2000. Stays for the titles opened after. */
void mpx_player_set_speed(MpxMediaPlayer *player, int32_t speed_milli);
/* Milliseconds of the title in a second. */
uint32_t mpx_player_pace(const MpxMediaPlayer *player);
/* The position whose sound is heard now, on a console that has lead_ms of it
 * waiting: more of the title than that when it plays faster. The picture belongs
 * there. */
uint64_t mpx_player_heard_ms(const MpxMediaPlayer *player, uint32_t lead_ms);
/* Gets the next segment while this one plays on, so that playback does not wait
 * for the network at every segment. Does nothing when there is enough, or
 * nothing left. A failure leaves playback as it was: mpx_player_step asks again
 * when the segment is due. */
MpxStatus mpx_player_fetch_ahead(MpxMediaPlayer *player);
/* Retries all queued stops except a reused active session, until a server does
 * not answer: its others wait then. MPX_OK means the queue is empty. A full queue retains the oldest failed stops. */
MpxStatus mpx_player_retry_stop(MpxMediaPlayer *player);

#ifdef __cplusplus
}
#endif
#endif
