#include "mpx_plex_internal.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* Get Info: every version of a title, its files and their streams. */

typedef struct Info {
  MpxInfoRow *rows;
  size_t cap, count;
  bool folds; /* What is added now is behind a line that opens. */
} Info;

/* Text, or a number as the server wrote it. */
static const char *field(MpxStrSlice obj, const char *key, char *out,
                        size_t cap) {
  MpxStrSlice value;
  out[0] = '\0';
  if (mpx_json_find_value(obj, key, &value) != MPX_OK || value.len == 0)
    return out;
  if (value.ptr[0] == '"') {
    if (mpx_json_find_str(obj, key, out, cap) != MPX_OK)
      out[0] = '\0';
  } else if (strchr("-0123456789", value.ptr[0]) != NULL && value.len < cap) {
    memcpy(out, value.ptr, value.len);
    out[value.len] = '\0';
  }
  return out;
}

static uint64_t amount(MpxStrSlice obj, const char *key) {
  uint64_t n = 0;
  return mpx_json_find_u64_or_string(obj, key, &n) == MPX_OK ? n : 0;
}

static void row(Info *info, const char *label, const char *value) {
  if (!value[0] || info->count == info->cap)
    return;
  MpxInfoRow *r = &info->rows[info->count++];
  *r = (MpxInfoRow){.folded = info->folds};
  mpx_copy_text(r->label, sizeof(r->label), label);
  mpx_copy_text(r->value, sizeof(r->value), value);
}

static void codec(Info *info, const char *label, MpxStrSlice obj,
                  const char *key) {
  char name[24];
  field(obj, key, name, sizeof(name));
  for (char *p = name; *p != '\0'; ++p)
    if (*p >= 'a' && *p <= 'z')
      *p = (char)(*p - 'a' + 'A');
  row(info, label, strcmp(name, "H264") ? name : "H.264");
}

static void kbps(MpxStrSlice obj, char out[96]) {
  const uint64_t rate = amount(obj, "bitrate");
  out[0] = '\0';
  if (rate >= 1000)
    snprintf(out, 96, "%" PRIu64 ".%u Mbps", (rate + 50) / 1000,
             (unsigned)((rate + 50) % 1000 / 100));
  else if (rate)
    snprintf(out, 96, "%" PRIu64 " kbps", rate);
}

static void bitrate(Info *info, MpxStrSlice obj) {
  char value[96];
  kbps(obj, value);
  row(info, "Bitrate", value);
}

static void pixels(MpxStrSlice obj, char out[48]) {
  const uint64_t w = amount(obj, "width"), h = amount(obj, "height");
  out[0] = '\0';
  if (w && h)
    snprintf(out, 48, "%" PRIu64 "\xC3\x97%" PRIu64, w, h);
}

static void file_size(Info *info, uint64_t bytes) {
  static const char *const units[] = {"B", "KB", "MB", "GB", "TB"};
  char value[32] = "";
  uint64_t tenths = bytes * 10;
  size_t unit = 0;
  while (tenths >= 10240 && unit < 4) {
    tenths = (tenths + 512) / 1024;
    ++unit;
  }
  if (!unit || tenths >= 1000)
    snprintf(value, sizeof(value), "%" PRIu64 " %s", (tenths + 5) / 10,
             units[unit]);
  else
    snprintf(value, sizeof(value), "%" PRIu64 ".%u %s", tenths / 10,
             (unsigned)(tenths % 10), units[unit]);
  row(info, "Size", bytes ? value : "");
}

/* The picture. A file has one, which is all there. */
static void read_video(Info *info, MpxStrSlice s) {
  char value[96], title[MPX_INFO_VALUE_MAX];
  if (!field(s, "extendedDisplayTitle", value, sizeof(value))[0])
    field(s, "displayTitle", value, sizeof(value));
  snprintf(title, sizeof(title), "Video%s%s", value[0] ? ": " : "", value);
  row(info, "", title);
  codec(info, "Codec", s, "codec");
  char size[48];
  pixels(s, size);
  row(info, "Resolution", size);
  if (field(s, "bitDepth", value, 16)[0])
    strcat(value, "-bit");
  row(info, "Bit depth", value);
  if (field(s, "frameRate", value, 32)[0]) {
    /* 23.976000213623047 */
    char *dot = strchr(value, '.');
    if (dot != NULL && strlen(dot) > 4)
      dot[4] = '\0';
    while (dot != NULL && (value[strlen(value) - 1] == '0'))
      value[strlen(value) - 1] = '\0';
    if (value[strlen(value) - 1] == '.')
      value[strlen(value) - 1] = '\0';
    strcat(value, " fps");
  }
  row(info, "Frame rate", value);
  row(info, "Profile", field(s, "profile", value, sizeof(value)));
  bitrate(info, s);
}

/* "AC3 \xC2\xB7 5.1 \xC2\xB7 Forced": all that is known of a track, in a line. */
static void read_track(Info *info, MpxStrSlice s, unsigned type) {
  static const char *const flags[][2] = {{"selected", "Selected"},
                                         {"default", "Default"},
                                         {"forced", "Forced"},
                                         {"hearingImpaired", "SDH"}};
  char title[MPX_INFO_VALUE_MAX], value[96], facts[MPX_INFO_VALUE_MAX] = "";
  if (!field(s, "extendedDisplayTitle", title, sizeof(title))[0] &&
      !field(s, "displayTitle", title, sizeof(title))[0])
    mpx_copy_text(title, sizeof(title), type == 2 ? "Audio" : "Subtitles");
  row(info, "", title);
  const size_t at = info->count;
  codec(info, "", s, "codec");
  if (info->count > at) /* It only put the name into words. */
    mpx_copy_text(facts, sizeof(facts), info->rows[--info->count].value);
  if (type == 2) {
    if (!field(s, "audioChannelLayout", value, sizeof(value))[0])
      field(s, "channels", value, sizeof(value));
    mpx_join_text(facts, sizeof(facts), value);
    kbps(s, value);
    mpx_join_text(facts, sizeof(facts), value);
  }
  for (size_t i = type == 2 ? 0u : 1u; i < sizeof(flags) / sizeof(flags[0]); ++i) {
    bool on = false;
    if (mpx_json_find_bool(s, flags[i][0], &on) == MPX_OK && on)
      mpx_join_text(facts, sizeof(facts), flags[i][1]);
  }
  row(info, " ", facts);
}

/* The tracks of one kind: a line that says which languages they are in, and behind
 * it each of them. */
static void read_tracks(Info *info, MpxStrSlice streams, unsigned type) {
  enum { NAMED = 2, LANGUAGES = 64 };
  uint32_t seen[LANGUAGES];
  char names[MPX_INFO_VALUE_MAX] = "", language[48];
  unsigned tracks = 0, languages = 0;
  MpxStrSlice rows = streams, s;
  for (bool first = true; mpx_json_array_next(&rows, &first, &s) == MPX_OK;) {
    if (amount(s, "streamType") != type)
      continue;
    ++tracks;
    if (!field(s, "language", language, sizeof(language))[0])
      continue;
    uint32_t hash = UINT32_C(2166136261);
    for (const char *p = language; *p != '\0'; ++p)
      hash = (hash ^ (uint8_t)*p) * UINT32_C(16777619);
    unsigned i = 0;
    while (i < languages && seen[i] != hash)
      ++i;
    if (i < languages || languages == LANGUAGES)
      continue;
    seen[languages++] = hash;
    if (languages <= NAMED) {
      const size_t n = strlen(names);
      snprintf(names + n, sizeof(names) - n, "%s%s", n ? ", " : "", language);
    }
  }
  if (!tracks)
    return;
  if (languages > NAMED)
    snprintf(names, sizeof(names), "%u languages", languages);
  else if (!languages)
    snprintf(names, sizeof(names), "%u track%s", tracks, tracks == 1 ? "" : "s");
  const size_t line = info->count;
  row(info, type == 2 ? "Audio" : "Subtitles", names);
  if (info->count == line)
    return;
  info->folds = true;
  rows = streams;
  for (bool first = true; mpx_json_array_next(&rows, &first, &s) == MPX_OK;)
    if (amount(s, "streamType") == type && info->cap - info->count >= 2)
      read_track(info, s, type);
  info->folds = false;
  info->rows[line].tracks = (uint8_t)(info->count - line - 1);
}

static void read_version(Info *info, MpxStrSlice media, const char *label) {
  char value[MPX_INFO_VALUE_MAX], size[48];
  row(info, "", label);
  codec(info, "Container", media, "container");
  field(media, "videoResolution", value, 24);
  pixels(media, size);
  if (value[0] && size[0])
    snprintf(value + strlen(value), 56, " (%s)", size);
  row(info, "Resolution", value[0] ? value : size);
  codec(info, "Video codec", media, "videoCodec");
  row(info, "Frame rate", field(media, "videoFrameRate", value, sizeof(value)));
  bitrate(info, media);
  codec(info, "Audio codec", media, "audioCodec");
  row(info, "Audio channels", field(media, "audioChannels", value, sizeof(value)));
  MpxStrSlice parts, part, streams, stream;
  bool first = true;
  if (mpx_json_find_value(media, "Part", &parts) != MPX_OK)
    return;
  while (mpx_json_array_next(&parts, &first, &part) == MPX_OK) {
    row(info, "File", field(part, "file", value, sizeof(value)));
    file_size(info, amount(part, "size"));
    const uint64_t ms = amount(part, "duration");
    value[0] = '\0';
    if (ms && ms <= UINT32_MAX)
      (void)mpx_format_duration((uint32_t)ms, value, sizeof(value));
    row(info, "Duration", value);
    bool each = true;
    if (mpx_json_find_value(part, "Stream", &streams) != MPX_OK)
      continue;
    MpxStrSlice all = streams;
    while (mpx_json_array_next(&all, &each, &stream) == MPX_OK)
      if (amount(stream, "streamType") == 1)
        read_video(info, stream);
    read_tracks(info, streams, 2);
    read_tracks(info, streams, 3);
  }
}

MpxStatus mpx_plex_load_info(MpxPlexClient *c, const char *key,
                             MpxInfoRow *rows, size_t cap, size_t *count) {
  if (!c || !mpx_px_path_id(key) || !rows || !count)
    return MPX_ERR_INVALID_ARG;
  *count = 0;
  char path[256];
  int n = snprintf(path, sizeof(path),
                   "/library/metadata/%s?excludeElements=Genre,Country,Director,"
                   "Writer,Role,Producer,Similar,Collection,Label,Guid,Field,"
                   "Rating,Location,Image,UltraBlurColors,Chapter",
                   key);
  if (n < 0 || (size_t)n >= sizeof(path))
    return MPX_ERR_INVALID_ARG;
  CatalogCollection arr;
  MpxStrSlice item, medias, media;
  MpxStatus st = mpx_px_collection(c, path, "Metadata", &arr, NULL);
  if (st == MPX_OK)
    st = mpx_px_catalog_title(&arr, key, &item);
  if (st != MPX_OK || arr.xml)
    return st != MPX_OK ? st : MPX_ERR_UNSUPPORTED;
  if (mpx_json_find_value(item, "Media", &medias) != MPX_OK)
    return MPX_OK;
  Info info = {.rows = rows, .cap = cap};
  unsigned versions = 0;
  MpxStrSlice counted = medias;
  for (bool first = true;
       mpx_json_array_next(&counted, &first, &media) == MPX_OK;)
    versions += media.ptr[0] == '{';
  unsigned at = 0;
  for (bool first = true;
       mpx_json_array_next(&medias, &first, &media) == MPX_OK;) {
    if (media.ptr[0] != '{')
      continue;
    char label[24] = "Media";
    if (versions > 1)
      snprintf(label, sizeof(label), "Version %u", ++at);
    read_version(&info, media, label);
  }
  *count = info.count;
  return MPX_OK;
}
