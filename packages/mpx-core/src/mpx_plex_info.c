#include "mpx_plex_internal.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* Get Info: every version of a title, its files and their streams. */

typedef struct Info {
  MpxInfoRow *rows;
  size_t cap, count;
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

static void bitrate(Info *info, MpxStrSlice obj) {
  const uint64_t kbps = amount(obj, "bitrate");
  char value[32] = "";
  if (kbps >= 1000)
    snprintf(value, sizeof(value), "%" PRIu64 ".%u Mbps", (kbps + 50) / 1000,
             (unsigned)((kbps + 50) % 1000 / 100));
  else if (kbps)
    snprintf(value, sizeof(value), "%" PRIu64 " kbps", kbps);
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

static void yes(Info *info, const char *label, MpxStrSlice obj,
                const char *key) {
  bool on = false;
  if (mpx_json_find_bool(obj, key, &on) == MPX_OK && on)
    row(info, label, "Yes");
}

static void read_stream(Info *info, MpxStrSlice s) {
  static const char *const kinds[] = {"Video", "Audio", "Subtitle"};
  const uint64_t type = amount(s, "streamType");
  if (type < 1 || type > 3)
    return;
  char value[96], title[MPX_INFO_VALUE_MAX];
  if (!field(s, "extendedDisplayTitle", value, sizeof(value))[0])
    field(s, "displayTitle", value, sizeof(value));
  snprintf(title, sizeof(title), "%s%s%s", kinds[type - 1], value[0] ? ": " : "",
           value);
  row(info, "", title);
  codec(info, "Codec", s, "codec");
  if (type == 1) {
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
    return;
  }
  if (type == 2) {
    if (!field(s, "audioChannelLayout", value, sizeof(value))[0])
      field(s, "channels", value, sizeof(value));
    row(info, "Channels", value);
  }
  row(info, "Language", field(s, "language", value, sizeof(value)));
  if (type == 2) {
    bitrate(info, s);
    yes(info, "Selected", s, "selected");
  } else {
    row(info, "Format", field(s, "format", value, sizeof(value)));
    yes(info, "Forced", s, "forced");
    yes(info, "SDH", s, "hearingImpaired");
  }
  yes(info, "Default", s, "default");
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
    if (mpx_json_find_value(part, "Stream", &streams) == MPX_OK)
      while (mpx_json_array_next(&streams, &each, &stream) == MPX_OK)
        read_stream(info, stream);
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
