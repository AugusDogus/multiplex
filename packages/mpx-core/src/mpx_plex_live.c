#include "mpx_plex_internal.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* Live TV through the server's DVR: channels, guide and tuning. */

static void read_text(MpxStrSlice obj, const char *key, char *out, size_t cap) {
  if (mpx_json_find_str(obj, key, out, cap) != MPX_OK)
    out[0] = 0;
  mpx_copy_text(out, cap, out);
}

/* "tv.plex.providers.epg.xmltv:73" goes into a path as it is, colon too. */
static bool guide_id(const char *s) {
  return *s && s[strspn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
                           "0123456789._:-")] == 0;
}

MpxStatus mpx_plex_load_channels(MpxPlexClient *c, MpxGuide *guide) {
  if (!c || !guide)
    return MPX_ERR_INVALID_ARG;
  guide->channel_count = 0;
  CatalogCollection arr;
  MpxStrSlice obj;
  /* Accounts without Live TV get 403 here, and servers without a DVR 404.
   * Neither is a failure: there are just no channels. */
  MpxStatus st = mpx_px_collection(c, "/livetv/dvrs", "Dvr", &arr, NULL);
  if (st == MPX_ERR_NOT_FOUND ||
      (st == MPX_ERR_PROTOCOL && c->last_status == 403))
    return MPX_OK;
  if (st != MPX_OK)
    return st;
  st = mpx_px_catalog_next(&arr, "Dvr", &obj);
  if (st != MPX_OK || arr.xml)
    return MPX_OK;
  st = mpx_px_catalog_id(false, obj, "key", guide->dvr, sizeof(guide->dvr));
  read_text(obj, "epgIdentifier", guide->epg, sizeof(guide->epg));
  read_text(obj, "lineup", guide->lineup, sizeof(guide->lineup));
  char lineup[3 * sizeof(guide->lineup)], path[640];
  /* An antenna can be set up without a guide. Its channels still tune. */
  if (!guide_id(guide->epg))
    guide->epg[0] = 0;
  if (st != MPX_OK || mpx_px_percent_encode(guide->lineup, lineup, sizeof(lineup)) !=
                         MPX_OK)
    return MPX_ERR_PARSE;
  snprintf(path, sizeof(path),
           "/livetv/epg/channels?lineup=%s&X-Plex-Container-Start=0"
           "&X-Plex-Container-Size=%d",
           lineup, MPX_APP_CHANNELS);
  st = mpx_px_collection(c, path, "Channel", &arr, NULL);
  if (st != MPX_OK)
    return st;
  while (guide->channel_count < MPX_APP_CHANNELS &&
         mpx_px_catalog_next(&arr, "Channel", &obj) == MPX_OK && !arr.xml) {
    MpxChannel channel = {0};
    /* key is the guide's own ID, and the only one that tunes. */
    if (mpx_px_catalog_id(false, obj, "key", channel.key,
                          sizeof(channel.key)) != MPX_OK &&
        mpx_px_catalog_id(false, obj, "gridKey", channel.key,
                          sizeof(channel.key)) != MPX_OK)
      continue;
    read_text(obj, "title", channel.title, sizeof(channel.title));
    if (!channel.title[0])
      read_text(obj, "callSign", channel.title, sizeof(channel.title));
    if (mpx_px_catalog_id(false, obj, "channelVcn", channel.number,
                          sizeof(channel.number)) != MPX_OK)
      (void)mpx_px_catalog_id(false, obj, "vcn", channel.number,
                              sizeof(channel.number));
    /* Never request a partial path: too long is no logo. */
    char thumb[sizeof(channel.thumb) + 1];
    read_text(obj, "thumb", thumb, sizeof(thumb));
    if (strlen(thumb) < sizeof(channel.thumb))
      memcpy(channel.thumb, thumb, strlen(thumb) + 1);
    if (channel.title[0])
      guide->channels[guide->channel_count++] = channel;
  }
  return MPX_OK;
}

/* Guide times can arrive as strings. */
static uint32_t seconds(MpxStrSlice obj, const char *key) {
  uint64_t n = 0;
  return mpx_json_find_u64_or_string(obj, key, &n) == MPX_OK && n <= UINT32_MAX
             ? (uint32_t)n
             : 0;
}

static void read_program(MpxStrSlice obj, MpxProgram *out) {
  char show[sizeof(out->title)], title[sizeof(out->episode)];
  *out = (MpxProgram){0};
  read_text(obj, "grandparentTitle", show, sizeof(show));
  read_text(obj, "title", title, sizeof(title));
  if (show[0]) {
    memcpy(out->title, show, sizeof(show));
    uint32_t season = seconds(obj, "parentIndex"), index = seconds(obj, "index");
    if (season && index)
      (void)mpx_format_episode_code(season, index, out->episode,
                                    sizeof(out->episode));
    mpx_join_text(out->episode, sizeof(out->episode), title);
  } else {
    mpx_copy_text(out->title, sizeof(out->title), title);
  }
  read_text(obj, "summary", out->summary, sizeof(out->summary));
  static const char *const pictures[] = {"art", "grandparentArt", "thumb",
                                         "grandparentThumb"};
  for (size_t i = 0; i < 4 && !out->art[0]; ++i) {
    char path[sizeof(out->art) + 1];
    read_text(obj, pictures[i], path, sizeof(path));
    if (strlen(path) < sizeof(out->art))
      memcpy(out->art, path, strlen(path) + 1);
  }
}

static MpxStatus grid(MpxPlexClient *c, const MpxGuide *guide,
                      const char *key, uint32_t from_s, uint32_t to_s,
                      int size, CatalogCollection *arr) {
  char path[640], channel[3 * MPX_APP_KEY_MAX * 2 + 24] = "";
  if (!guide->epg[0])
    return MPX_ERR_NOT_FOUND;
  if (key) {
    char encoded[3 * MPX_APP_KEY_MAX * 2];
    MpxStatus st = mpx_px_percent_encode(key, encoded, sizeof(encoded));
    if (st != MPX_OK)
      return st;
    snprintf(channel, sizeof(channel), "&channelGridKey=%s", encoded);
  }
  /* Everything on between the two: begins before the end, ends after the
   * start. Asking for one type alone would miss the other. */
  int n = snprintf(path, sizeof(path),
                   "/%s/grid?type=1,4%s&beginsAt%%3C=%" PRIu32
                   "&endsAt%%3E=%" PRIu32 "&X-Plex-Container-Start=0"
                   "&X-Plex-Container-Size=%d&excludeElements=Genre,Country,"
                   "Director,Writer,Role,Producer,Guid,Rating,Image,"
                   "UltraBlurColors",
                   guide->epg, channel, to_s, from_s, size);
  if (n < 0 || (size_t)n >= sizeof(path))
    return MPX_ERR_BUFFER_TOO_SMALL;
  return mpx_px_collection(c, path, "Metadata", arr, NULL);
}

MpxStatus mpx_plex_load_programs(MpxPlexClient *c, const MpxGuide *guide,
                                 uint16_t channel, MpxGuideRow *row) {
  if (!c || !guide || !row || channel >= guide->channel_count)
    return MPX_ERR_INVALID_ARG;
  *row = (MpxGuideRow){.channel = (uint16_t)(channel + 1u),
                       .window_s = guide->window_s};
  const uint32_t end = guide->window_s + MPX_APP_GUIDE_SPAN_S;
  CatalogCollection arr;
  MpxStatus st = grid(c, guide, guide->channels[channel].key, guide->window_s,
                      end, 2 * MPX_APP_GUIDE_PROGRAMS, &arr);
  if (st != MPX_OK)
    return st == MPX_ERR_NOT_FOUND ? MPX_OK : st;
  MpxStrSlice obj, medias, media;
  while (mpx_px_catalog_next(&arr, NULL, &obj) == MPX_OK && !arr.xml) {
    bool first = true;
    if (mpx_json_find_value(obj, "Media", &medias) != MPX_OK)
      continue;
    MpxProgram program;
    read_program(obj, &program);
    /* One title can air more than once. */
    while (mpx_json_array_next(&medias, &first, &media) == MPX_OK &&
           row->count < MPX_APP_GUIDE_PROGRAMS) {
      program.begins_s = seconds(media, "beginsAt");
      program.ends_s = seconds(media, "endsAt");
      if (!program.title[0] || program.ends_s <= program.begins_s ||
          program.ends_s <= guide->window_s || program.begins_s >= end)
        continue;
      uint8_t at = row->count;
      while (at > 0 && row->programs[at - 1].begins_s > program.begins_s)
        --at;
      if (at > 0 && row->programs[at - 1].begins_s == program.begins_s)
        continue;
      memmove(&row->programs[at + 1], &row->programs[at],
              (size_t)(row->count - at) * sizeof(program));
      row->programs[at] = program;
      ++row->count;
    }
  }
  return MPX_OK;
}

MpxStatus mpx_plex_load_on_now(MpxPlexClient *c, const MpxGuide *guide,
                               uint32_t now_s, MpxShelf *shelf) {
  if (!c || !guide || !shelf || !now_s)
    return MPX_ERR_INVALID_ARG;
  mpx_list_init(&shelf->list, shelf->items, MPX_APP_SHELF_ITEMS,
                MPX_APP_SHELF_PAGE, MPX_SHAPE_STILL, "On Now");
  shelf->list.load = MPX_LOAD_READY;
  CatalogCollection arr;
  MpxStatus st = grid(c, guide, NULL, now_s, now_s, 12, &arr);
  if (st != MPX_OK)
    /* A server that ignores the limit answers more than fits. The guide still
     * has every channel, so Home goes without this shelf. */
    return st == MPX_ERR_NOT_FOUND || st == MPX_ERR_BUFFER_TOO_SMALL ? MPX_OK
                                                                     : st;
  MpxStrSlice obj, medias, media;
  while (shelf->list.total < 12 &&
         mpx_px_catalog_next(&arr, NULL, &obj) == MPX_OK && !arr.xml) {
    bool first = true;
    if (mpx_json_find_value(obj, "Media", &medias) != MPX_OK ||
        mpx_json_array_next(&medias, &first, &media) != MPX_OK)
      continue;
    MpxProgram program;
    read_program(obj, &program);
    MpxCatalogItem item = {.type = MPX_ITEM_CHANNEL, .kind = MPX_MEDIA_LIVE_TV};
    read_text(media, "channelTitle", item.show_title, sizeof(item.show_title));
    if (!item.show_title[0])
      read_text(media, "channelCallSign", item.show_title, sizeof(item.show_title));
    uint32_t begins = seconds(media, "beginsAt"), ends = seconds(media, "endsAt");
    if (!program.title[0] || ends <= now_s || begins > now_s)
      continue;
    mpx_copy_text(item.title, sizeof(item.title), program.title);
    mpx_copy_text(item.summary, sizeof(item.summary), program.summary);
    memcpy(item.art, program.art, sizeof(program.art));
    char left[32];
    (void)mpx_format_remaining_time((uint64_t)(ends - now_s) * 1000u, 0, left,
                                    sizeof(left));
    mpx_join_text(item.subtitle, sizeof(item.subtitle), item.show_title);
    mpx_join_text(item.subtitle, sizeof(item.subtitle), left);
    mpx_join_text(item.metadata, sizeof(item.metadata), program.episode);
    mpx_join_text(item.metadata, sizeof(item.metadata), item.subtitle);
    item.progress_pct =
        (uint8_t)((uint64_t)(now_s - begins) * 100u / (ends - begins));
    mpx_list_put(&shelf->list, shelf->items, shelf->list.total++, &item);
  }
  return MPX_OK;
}

/* MediaSubscription[].MediaGrabOperation[].Metadata.key, where Metadata may be
 * one object or an array of them. */
static bool live_session(MpxStrSlice container, char *out, size_t cap,
                         char *item, size_t item_cap) {
  MpxStrSlice subs, sub, grabs, grab, program;
  bool first = true;
  if (mpx_json_find_value(container, "MediaSubscription", &subs) != MPX_OK)
    return false;
  while (mpx_json_array_next(&subs, &first, &sub) == MPX_OK) {
    bool first_grab = true;
    if (mpx_json_find_value(sub, "MediaGrabOperation", &grabs) != MPX_OK)
      continue;
    while (mpx_json_array_next(&grabs, &first_grab, &grab) == MPX_OK) {
      bool first_program = true;
      MpxStrSlice row;
      if (mpx_json_find_value(grab, "Metadata", &program) != MPX_OK ||
          !program.len)
        continue;
      row = program;
      if (program.ptr[0] == '[' &&
          mpx_json_array_next(&program, &first_program, &row) != MPX_OK)
        continue;
      char key[128];
      read_text(row, "key", key, sizeof(key));
      if (!strncmp(key, "/livetv/sessions/", 17) && strlen(key) < cap) {
        memcpy(out, key, strlen(key) + 1);
        if (mpx_px_catalog_id(false, row, "ratingKey", item, item_cap) != MPX_OK)
          item[0] = 0;
        return true;
      }
    }
  }
  return false;
}

MpxStatus mpx_plex_tune(MpxPlexClient *c, const MpxGuide *guide,
                        uint16_t channel, char *stream, size_t stream_cap,
                        char *reason, size_t reason_cap) {
  enum { TUNE_TIMEOUT_MS = 30000 };
  if (!c || !guide || channel >= guide->channel_count || !stream || !reason ||
      !reason_cap)
    return MPX_ERR_INVALID_ARG;
  reason[0] = 0;
  char key[3 * sizeof(guide->channels[0].key)], path[320];
  MpxStatus st = mpx_px_percent_encode(guide->channels[channel].key, key,
                                       sizeof(key));
  if (st != MPX_OK)
    return st;
  snprintf(path, sizeof(path), "/livetv/dvrs/%s/channels/%s/tune", guide->dvr,
           key);
  /* The server answers once the tuner delivers a picture. */
  if (c->net.set_timeout)
    c->net.set_timeout(c->net.ctx, TUNE_TIMEOUT_MS);
  MpxStrSlice body, container;
  st = mpx_px_request(c, PMS, "POST", path, &body);
  if (c->net.set_timeout)
    c->net.set_timeout(c->net.ctx, 0);
  if (st != MPX_OK)
    return st;
  if (mpx_json_find_value(body, "MediaContainer", &container) != MPX_OK)
    return MPX_ERR_PARSE;
  if (live_session(container, stream, stream_cap, c->live_item,
                   sizeof(c->live_item)))
    return MPX_OK;
  /* A refusal is still HTTP 200, with the reason in message. */
  read_text(container, "message", reason, reason_cap);
  return MPX_ERR_NOT_FOUND;
}

MpxStatus mpx_plex_end_live(MpxPlexClient *c, const char *stream) {
  char key[3 * 128], path[512];
  if (!c || !stream || strncmp(stream, "/livetv/sessions/", 17))
    return MPX_ERR_INVALID_ARG;
  MpxStatus st = mpx_px_percent_encode(stream, key, sizeof(key));
  if (st != MPX_OK)
    return st;
  /* The server takes no report without a duration. */
  int n = snprintf(path, sizeof(path),
                   "/:/timeline?ratingKey=%s&key=%s&state=stopped&time=0"
                   "&duration=1",
                   c->live_item[0] ? c->live_item : "0", key);
  if (n < 0 || (size_t)n >= sizeof(path))
    return MPX_ERR_BUFFER_TOO_SMALL;
  return mpx_px_request(c, PMS, "GET", path, NULL);
}
