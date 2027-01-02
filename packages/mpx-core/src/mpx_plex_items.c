#include "mpx_plex_internal.h"
#include "mpx_settings.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* What the server has: libraries, hubs, pages of rows, one title in full,
 * search, and what is under a show. */

typedef MpxStatus (*ReadText)(MpxStrSlice, const char *, char *, size_t);
typedef MpxStatus (*ReadNumber)(MpxStrSlice, const char *, uint64_t *);

static void read_text(bool xml, MpxStrSlice obj, const char *key, char *out,
                 size_t cap) {
  ReadText read = xml ? mpx_xml_find_attr : mpx_json_find_str;
  if (read(obj, key, out, cap) != MPX_OK)
    out[0] = 0;
  /* The readers cut at the byte. Never leave half a character. */
  mpx_copy_text(out, cap, out);
}

/* The same for words people read: what does not fit ends in an ellipsis. */
static void read_words(bool xml, MpxStrSlice obj, const char *key, char *out,
                       size_t cap) {
  char whole[MPX_APP_SUMMARY_MAX + 4];
  read_text(xml, obj, key, whole, cap + 4 < sizeof(whole) ? cap + 4 : sizeof(whole));
  if (strlen(whole) < cap) {
    memcpy(out, whole, strlen(whole) + 1);
    return;
  }
  mpx_copy_text(out, cap - 3, whole);
  memcpy(out + strlen(out), "\xE2\x80\xA6", 4);
}

/* Missing and unusable numbers read as 0, which every field takes as unknown. */
static uint32_t number(bool xml, MpxStrSlice obj, const char *key) {
  ReadNumber read = xml ? mpx_xml_find_attr_u64 : mpx_json_find_u64_or_string;
  uint64_t n = 0;
  return read(obj, key, &n) == MPX_OK && n <= UINT32_MAX ? (uint32_t)n : 0;
}

/* Never request a partial path: too long is no artwork. */
static bool path_text(bool xml, MpxStrSlice obj, const char *key,
                      char out[MPX_APP_PATH_MAX]) {
  char path[MPX_APP_PATH_MAX + 1];
  read_text(xml, obj, key, path, sizeof(path));
  if (!path[0] || strlen(path) >= MPX_APP_PATH_MAX)
    return false;
  memcpy(out, path, strlen(path) + 1);
  return true;
}

static MpxItemType type_of(const char *name) {
  static const struct {
    const char *name;
    MpxItemType type;
  } types[] = {{"movie", MPX_ITEM_MOVIE},
               {"clip", MPX_ITEM_MOVIE}, /* A home video plays like one. */
               {"show", MPX_ITEM_SHOW},
               {"season", MPX_ITEM_SEASON},
               {"episode", MPX_ITEM_EPISODE},
               {"artist", MPX_ITEM_ARTIST},
               {"album", MPX_ITEM_ALBUM},
               {"track", MPX_ITEM_TRACK},
               {"collection", MPX_ITEM_COLLECTION},
               {"playlist", MPX_ITEM_PLAYLIST},
               {"photo", MPX_ITEM_PHOTO},
               {"photoalbum", MPX_ITEM_PHOTO_ALBUM},
               {"genre", MPX_ITEM_CATEGORY}};
  for (size_t i = 0; i < sizeof(types) / sizeof(*types); ++i)
    if (!strcmp(name, types[i].name))
      return types[i].type;
  return MPX_ITEM_UNKNOWN;
}

static bool is_music(MpxItemType type) {
  return type == MPX_ITEM_ARTIST || type == MPX_ITEM_ALBUM ||
         type == MPX_ITEM_TRACK;
}

static bool is_photo(MpxItemType type) {
  return type == MPX_ITEM_PHOTO || type == MPX_ITEM_PHOTO_ALBUM;
}

/* The picture itself. Its thumbnail may be a small copy. */
static void photo_file(MpxStrSlice obj, char out[MPX_APP_PATH_MAX]) {
  MpxStrSlice media, part;
  if (mpx_json_find_first(obj, "Media", &media) == MPX_OK &&
      mpx_json_find_first(media, "Part", &part) == MPX_OK)
    (void)path_text(false, part, "key", out);
}

/* Who it is by, what it is on and how much there is of it. */
static void music_facts(bool xml, MpxStrSlice obj, MpxCatalogItem *item) {
  char year[12] = "", count[24] = "", length[24] = "";
  const bool track = item->type == MPX_ITEM_TRACK;
  read_words(xml, obj, track ? "grandparentTitle" : "parentTitle",
             item->show_title, sizeof(item->show_title));
  if (track)
    read_words(xml, obj, "parentTitle", item->subtitle, sizeof(item->subtitle));
  else
    memcpy(item->subtitle, item->show_title, sizeof(item->subtitle));
  if (!item->thumb[0] && !path_text(xml, obj, "parentThumb", item->thumb))
    (void)path_text(xml, obj, "grandparentThumb", item->thumb);
  memcpy(item->poster, item->thumb, sizeof(item->poster));
  const uint32_t y = number(xml, obj, "year"), n = item->leaf_count;
  if (y && y <= 9999 && !track)
    snprintf(year, sizeof(year), "%" PRIu32, y);
  if (n && item->type == MPX_ITEM_ALBUM)
    snprintf(count, sizeof(count), "%" PRIu32 " track%s", n, n == 1 ? "" : "s");
  if (track && item->duration_ms)
    (void)mpx_format_clock(item->duration_ms, length, sizeof(length));
  mpx_join_text(item->metadata, sizeof(item->metadata), item->show_title);
  if (track)
    mpx_join_text(item->metadata, sizeof(item->metadata), item->subtitle);
  mpx_join_text(item->metadata, sizeof(item->metadata), year);
  mpx_join_text(item->metadata, sizeof(item->metadata), count);
  mpx_join_text(item->metadata, sizeof(item->metadata), length);
  item->episode = track ? number(xml, obj, "index") : 0;
  item->season = 0;
  item->watched = false; /* Plays are counted, and nobody marks them. */
  if (item->duration_ms < MPX_APP_LONG_TRACK_MS)
    item->view_offset_ms = item->progress_pct = 0;
}

MpxStatus mpx_px_read_item(bool xml, MpxStrSlice obj, MpxItemType assume,
                           MpxCatalogItem *out) {
  char type[16];
  read_text(xml, obj, "type", type, sizeof(type));
  MpxCatalogItem item = {.type = type[0] ? type_of(type) : assume};
  /* A server calls its categories directories, and the values of a filter genres. */
  if (assume == MPX_ITEM_CATEGORY && !strcmp(type, "directory"))
    item.type = MPX_ITEM_CATEGORY;
  if (is_photo(item.type)) {
    /* A server may call an album a photo too, but only an album has children.
     * There is nowhere to show either among anything else. */
    char key[64];
    read_text(xml, obj, "key", key, sizeof(key));
    const char *children = strstr(key, "/children");
    item.type = assume != MPX_ITEM_PHOTO ? MPX_ITEM_UNKNOWN
                : children != NULL       ? MPX_ITEM_PHOTO_ALBUM
                                         : item.type;
  }
  if (item.type == MPX_ITEM_UNKNOWN)
    return MPX_ERR_NOT_FOUND;
  MpxStatus st = mpx_px_catalog_id(xml, obj, "ratingKey", item.rating_key,
                                   sizeof(item.rating_key));
  if (st == MPX_ERR_NOT_FOUND && item.type == MPX_ITEM_CATEGORY) {
    /* Its key is the library's listing, filtered to one genre. */
    char listing[96];
    read_text(xml, obj, "key", listing, sizeof(listing));
    const char *genre = strstr(listing, "genre=");
    genre = genre != NULL ? genre + 6 : listing;
    const size_t digits = strspn(genre, "0123456789");
    if (digits > 0u && digits < sizeof(item.rating_key)) {
      memcpy(item.rating_key, genre, digits);
      st = MPX_OK;
    }
  }
  read_words(xml, obj, "title", item.title, sizeof(item.title));
  if (st != MPX_OK || !item.title[0])
    return MPX_ERR_NOT_FOUND;

  const bool episode = item.type == MPX_ITEM_EPISODE;
  item.kind = item.type == MPX_ITEM_SHOW || item.type == MPX_ITEM_SEASON ||
                      episode
                  ? MPX_MEDIA_TV
              : is_music(item.type) ? MPX_MEDIA_MUSIC
              : is_photo(item.type) ? MPX_MEDIA_PHOTO
                                    : MPX_MEDIA_MOVIE;
  char holds[16];
  read_text(xml, obj,
            item.type == MPX_ITEM_PLAYLIST ? "playlistType" : "subtype", holds,
            sizeof(holds));
  if ((item.type == MPX_ITEM_PLAYLIST && !strcmp(holds, "audio")) ||
      (item.type == MPX_ITEM_COLLECTION && is_music(type_of(holds))))
    item.kind = MPX_MEDIA_MUSIC;
  if (item.type == MPX_ITEM_COLLECTION)
    item.holds = type_of(holds);
  read_words(xml, obj, "summary", item.summary, sizeof(item.summary));
  (void)mpx_px_catalog_id(xml, obj, "parentRatingKey", item.parent_key,
                          sizeof(item.parent_key));
  (void)mpx_px_catalog_id(xml, obj,
                          episode || item.type == MPX_ITEM_TRACK
                              ? "grandparentRatingKey"
                              : "parentRatingKey",
                          item.show_key, sizeof(item.show_key));
  if (episode)
    read_words(xml, obj, "grandparentTitle", item.show_title,
         sizeof(item.show_title));
  else if (item.type == MPX_ITEM_SEASON)
    read_words(xml, obj, "parentTitle", item.show_title, sizeof(item.show_title));

  if (!path_text(xml, obj, "thumb", item.thumb))
    (void)path_text(xml, obj, "composite", item.thumb);
  if (!episode || (!path_text(xml, obj, "grandparentThumb", item.poster) &&
                   !path_text(xml, obj, "parentThumb", item.poster)))
    memcpy(item.poster, item.thumb, sizeof(item.poster));
  if (!item.poster[0])
    (void)path_text(xml, obj, "parentThumb", item.poster);
  if (!path_text(xml, obj, "art", item.art) &&
      !path_text(xml, obj, "grandparentArt", item.art) &&
      !path_text(xml, obj, "parentArt", item.art) && !strcmp(type, "clip"))
    memcpy(item.art, item.thumb, sizeof(item.art));
  MpxStrSlice images, image;
  bool first = true;
  if (!xml && mpx_json_find_value(obj, "Image", &images) == MPX_OK)
    while (mpx_json_array_next(&images, &first, &image) == MPX_OK) {
      char use[16];
      read_text(false, image, "type", use, sizeof(use));
      if (!strcmp(use, "clearLogo"))
        (void)path_text(false, image, "url", item.logo);
    }

  if (item.type == MPX_ITEM_MOVIE || item.type == MPX_ITEM_SHOW) {
    char guid[8];
    read_text(xml, obj, "guid", guid, sizeof(guid));
    item.on_plex = !strncmp(guid, "plex://", 7);
  }
  item.duration_ms = number(xml, obj, "duration");
  item.view_offset_ms = number(xml, obj, "viewOffset");
  if (item.duration_ms)
    item.progress_pct =
        item.view_offset_ms >= item.duration_ms
            ? 100
            : (uint8_t)((uint64_t)item.view_offset_ms * 100 / item.duration_ms);
  item.season = number(xml, obj, episode ? "parentIndex" : "index");
  item.episode = episode ? number(xml, obj, "index") : 0;
  item.leaf_count = number(xml, obj, "leafCount");
  item.watched =
      item.leaf_count ? number(xml, obj, "viewedLeafCount") >= item.leaf_count
                      : number(xml, obj, "viewCount") > 0;

  char year[12] = "", length[24] = "", left[32] = "", code[24] = "";
  uint32_t y = number(xml, obj, "year");
  if (y && y <= 9999)
    snprintf(year, sizeof(year), "%" PRIu32, y);
  read_text(xml, obj, "contentRating", item.rating, sizeof(item.rating));
  const bool plays = episode || item.type == MPX_ITEM_MOVIE;
  if (item.duration_ms && plays)
    (void)mpx_format_duration(item.duration_ms, length, sizeof(length));
  if (length[0] && item.view_offset_ms &&
      item.view_offset_ms < item.duration_ms)
    (void)mpx_format_remaining_time(item.duration_ms, item.view_offset_ms, left,
                                    sizeof(left));
  if (item.season && item.episode)
    (void)mpx_format_episode_code(item.season, item.episode, code,
                                  sizeof(code));
  char *under = item.subtitle, *facts = item.metadata;
  const size_t under_cap = sizeof(item.subtitle),
               facts_cap = sizeof(item.metadata);
  switch (item.type) {
  case MPX_ITEM_SEASON:
  case MPX_ITEM_COLLECTION:
  case MPX_ITEM_PLAYLIST: {
    uint32_t n = item.leaf_count ? item.leaf_count
                                 : number(xml, obj, "childCount");
    char count[32] = "";
    if (n && item.type == MPX_ITEM_SEASON)
      snprintf(count, sizeof(count), "%" PRIu32 " episode%s", n,
               n == 1 ? "" : "s");
    else if (n)
      (void)mpx_format_item_count(n, count, sizeof(count));
    mpx_join_text(under, under_cap, count);
    mpx_join_text(facts, facts_cap, count);
    break;
  }
  case MPX_ITEM_CATEGORY:
  case MPX_ITEM_PHOTO_ALBUM:
    break;
  case MPX_ITEM_PHOTO:
    if (!xml)
      photo_file(obj, item.poster);
    break;
  case MPX_ITEM_ARTIST:
  case MPX_ITEM_ALBUM:
  case MPX_ITEM_TRACK:
    music_facts(xml, obj, &item);
    break;
  default:
    mpx_join_text(under, under_cap, code[0] ? code : year);
    mpx_join_text(facts, facts_cap, code[0] ? code : year);
    if (item.type == MPX_ITEM_SHOW) {
      char count[32] = "";
      const uint32_t seasons = number(xml, obj, "childCount");
      if (seasons)
        snprintf(count, sizeof(count), "%" PRIu32 " season%s", seasons,
                 seasons == 1 ? "" : "s");
      mpx_join_text(facts, facts_cap, count);
      count[0] = 0;
      if (item.leaf_count)
        snprintf(count, sizeof(count), "%" PRIu32 " episode%s", item.leaf_count,
                 item.leaf_count == 1 ? "" : "s");
      mpx_join_text(facts, facts_cap, count);
    }
    /* Time left goes last, where a history change strips it off. */
    mpx_join_text(facts, facts_cap, left[0] ? left : length);
    break;
  }
  *out = item;
  return MPX_OK;
}

/* With in_place, a row nothing here can show keeps its place as an item of
 * unknown type, so that offsets go on matching the server's. */
static MpxStatus read_rows(CatalogCollection rows, MpxItemType assume,
                           bool in_place, MpxCatalogItem *out, size_t cap,
                           size_t *count) {
  *count = 0;
  while (*count < cap) {
    MpxStrSlice obj;
    MpxStatus st = mpx_px_catalog_next(&rows, NULL, &obj);
    if (st == MPX_ERR_NOT_FOUND)
      break;
    if (st != MPX_OK)
      return st;
    /* XML rows hold nested Media and Genre tags, which are not rows. */
    if (mpx_px_read_item(rows.xml, obj, rows.xml ? MPX_ITEM_UNKNOWN : assume,
                         &out[*count]) == MPX_OK) {
      ++*count;
    } else if (in_place && !rows.xml) {
      MpxCatalogItem item = {.type = MPX_ITEM_UNKNOWN, .kind = MPX_MEDIA_MOVIE};
      read_text(false, obj, "title", item.title, sizeof(item.title));
      if (!item.title[0])
        mpx_copy_text(item.title, sizeof(item.title), "Unavailable");
      mpx_copy_text(item.metadata, sizeof(item.metadata),
                    "Multiplex cannot open this item here.");
      out[(*count)++] = item;
    }
  }
  return MPX_OK;
}

/* What a container in JSON lists, under either name. */
static CatalogCollection rows_in(MpxStrSlice container) {
  CatalogCollection rows = {.first = true};
  if (mpx_json_find_value(container, "Metadata", &rows.cursor) != MPX_OK &&
      mpx_json_find_value(container, "Directory", &rows.cursor) != MPX_OK)
    rows.cursor = mpx_slice_from_cstr("[]");
  return rows;
}

static MpxStatus fetch_rows(MpxPlexClient *c, MpxListSource source,
                            const char *path, MpxItemType assume, bool in_place,
                            uint32_t start, uint32_t size, MpxCatalogItem *out,
                            size_t cap, size_t *out_count,
                            uint32_t *out_total) {
  if (!c || !path || path[0] != '/' || !size || !out || !out_count ||
      !out_total)
    return MPX_ERR_INVALID_ARG;
  if (size > cap)
    return MPX_ERR_BUFFER_TOO_SMALL;
  char full[640];
  int n = snprintf(full, sizeof(full),
                   "%s%cX-Plex-Container-Start=%" PRIu32
                   "&X-Plex-Container-Size=%" PRIu32 "&" MPX_PX_TRIM,
                   path, strchr(path, '?') ? '&' : '?', start, size,
                   mpx_px_no_logos(c));
  if (n < 0 || (size_t)n >= sizeof(full))
    return MPX_ERR_BUFFER_TOO_SMALL;
  CatalogCollection rows;
  uint32_t total = 0;
  MpxStatus st;
  if (source == MPX_SOURCE_DISCOVER) {
    MpxStrSlice body, mc;
    st = mpx_px_request_at(c, RESOURCES, mpx_plex_discover_url(c), "GET", full,
                           NULL, &body);
    if (st != MPX_OK)
      return st;
    uint64_t all;
    if (mpx_json_find_value(body, "MediaContainer", &mc) != MPX_OK ||
        (mpx_json_find_u64_or_string(mc, "totalSize", &all) != MPX_OK &&
         mpx_json_find_u64_or_string(mc, "size", &all) != MPX_OK) ||
        all > UINT32_MAX)
      return MPX_ERR_PARSE;
    total = (uint32_t)all;
    rows = (CatalogCollection){.first = true};
    if (mpx_json_find_value(mc, "Metadata", &rows.cursor) != MPX_OK)
      rows.cursor = mpx_slice_from_cstr("[]");
  } else {
    st = mpx_px_media_container(c, full, &rows, &total);
    if (st != MPX_OK)
      return st;
    if (!rows.xml) {
      MpxStrSlice mc = rows.cursor, hub;
      if (source == MPX_SOURCE_FIRST_HUB) {
        st = mpx_json_find_first(mc, "Hub", &hub);
        if (st != MPX_OK) {
          *out_count = 0;
          *out_total = 0;
          return st == MPX_ERR_NOT_FOUND ? MPX_OK : st;
        }
        mc = hub;
        uint64_t in_hub = 0;
        (void)mpx_json_find_u64_or_string(hub, "size", &in_hub);
        total = in_hub > UINT32_MAX ? 0 : (uint32_t)in_hub;
      }
      rows = rows_in(mc);
    }
  }
  st = read_rows(rows, assume, in_place, out, size, out_count);
  if (st != MPX_OK)
    return st;
  if (*out_count && start >= total)
    total = start + (uint32_t)*out_count;
  *out_total = total;
  return MPX_OK;
}

MpxStatus mpx_plex_look_through(MpxPlexClient *c, const char *path,
                                MpxItemType assume, MpxPlayList *list,
                                uint32_t *out_total) {
  if (!c || !path || !list || !out_total)
    return MPX_ERR_INVALID_ARG;
  MpxStatus st = MPX_ERR_BUFFER_TOO_SMALL;
  /* Little is asked of each title, so many fit. */
  for (unsigned size = 64; size > 0 && st == MPX_ERR_BUFFER_TOO_SMALL; size /= 4) {
    char full[640];
    CatalogCollection rows;
    MpxStrSlice obj;
    uint32_t total = 0;
    const uint32_t from = list->next;
    snprintf(full, sizeof(full),
             "%s?X-Plex-Container-Start=%" PRIu32
             "&X-Plex-Container-Size=%u&" MPX_PX_TRIM
             ",summary,thumb,art,parentThumb,grandparentThumb,grandparentArt",
             path, from, size, ",Image");
    st = mpx_px_collection(c, full, "Metadata", &rows, &total);
    if (st != MPX_OK)
      continue;
    while (list->next - from < size &&
           (st = mpx_px_catalog_next(&rows, NULL, &obj)) == MPX_OK) {
      MpxCatalogItem item;
      if (mpx_px_read_item(rows.xml, obj, rows.xml ? MPX_ITEM_UNKNOWN : assume,
                           &item) != MPX_OK) {
        if (rows.xml)
          continue; /* A tag within a title. */
        item = (MpxCatalogItem){.type = MPX_ITEM_UNKNOWN};
      }
      mpx_play_list_add(list, &item);
    }
    if (st != MPX_OK && st != MPX_ERR_NOT_FOUND)
      return st;
    /* It shrank meanwhile, or the server does not say how long it is. */
    *out_total = list->next == from || total < list->next ? list->next : total;
    return MPX_OK;
  }
  return st;
}

/* Where a category stands among those to show first. Every TV app has this order
 * (spec/design/tv.md). A server in another language matches none. */
static uint32_t rank_of(const char *title, uint32_t index) {
  static const char *const first[] = {
      "Action", "Comedy",  "Drama",  "Science Fiction", "Horror",      "Animation", "Adventure",
      "Fantasy", "Thriller", "Romance", "Crime",         "Documentary", "Family",    "Mystery"};
  enum { NAMED = sizeof(first) / sizeof(first[0]) };
  for (uint32_t i = 0; i < NAMED; ++i) {
    const char *a = title, *b = first[i];
    while (*a && mpx_ascii_lower(*a) == mpx_ascii_lower(*b))
      ++a, ++b;
    if (*a == *b)
      return i;
  }
  return NAMED + index;
}

MpxStatus mpx_plex_load_browse(MpxPlexClient *c, const char *path,
                               MpxCatalogItem out[MPX_APP_BROWSE_ITEMS],
                               size_t *out_count) {
  if (!c || !path || !out || !out_count)
    return MPX_ERR_INVALID_ARG;
  uint32_t ranks[MPX_APP_BROWSE_ITEMS], from = 0, total = 1;
  size_t count = 0;
  unsigned size = 64; /* Most libraries have fewer. */
  while (from < total) {
    char full[640];
    CatalogCollection rows;
    snprintf(full, sizeof(full),
             "%s?X-Plex-Container-Start=%" PRIu32 "&X-Plex-Container-Size=%u", path, from,
             size);
    MpxStatus st = mpx_px_media_container(c, full, &rows, &total);
    if (st == MPX_ERR_BUFFER_TOO_SMALL && size > 1) {
      size /= 4;
      total = from + 1;
      continue;
    }
    if (st != MPX_OK)
      return st;
    if (!rows.xml)
      rows = rows_in(rows.cursor);
    uint32_t n = 0;
    MpxStrSlice obj;
    while ((st = mpx_px_catalog_next(&rows, "Directory", &obj)) == MPX_OK) {
      MpxCatalogItem item;
      const uint32_t index = from + n++;
      if (mpx_px_read_item(rows.xml, obj, MPX_ITEM_CATEGORY, &item) != MPX_OK ||
          item.type != MPX_ITEM_CATEGORY)
        continue;
      const uint32_t rank = rank_of(item.title, index);
      size_t at = count;
      while (at > 0 && ranks[at - 1] > rank)
        --at;
      if (at == MPX_APP_BROWSE_ITEMS)
        continue;
      count += count < MPX_APP_BROWSE_ITEMS;
      for (size_t i = count - 1; i > at; --i) {
        out[i] = out[i - 1];
        ranks[i] = ranks[i - 1];
      }
      out[at] = item;
      ranks[at] = rank;
    }
    if (st != MPX_ERR_NOT_FOUND)
      return st;
    if (n == 0 || n > size)
      break; /* There are no more, or the server sent them all. */
    from += n;
  }
  *out_count = count;
  return MPX_OK;
}

MpxStatus mpx_plex_fetch_rows(MpxPlexClient *c, MpxListSource source,
                              const char *path, MpxItemType assume,
                              uint32_t start, uint32_t size,
                              MpxCatalogItem *out, size_t cap,
                              size_t *out_count, uint32_t *out_total) {
  return fetch_rows(c, source, path, assume, false, start, size, out, cap,
                    out_count, out_total);
}

MpxStatus mpx_plex_fetch_page(MpxPlexClient *c, MpxListSource source,
                              const char *path, MpxItemType assume,
                              uint32_t start, uint32_t size,
                              MpxCatalogItem *out, size_t cap,
                              size_t *out_count, uint32_t *out_total) {
  MpxStatus st = fetch_rows(c, source, path, assume, true, start, size, out,
                            cap, out_count, out_total);
  if (st != MPX_OK || start)
    return st;
  /* A listing that begins with nothing to show is as good as empty. */
  for (size_t i = 0; i < *out_count; ++i)
    if (out[i].type != MPX_ITEM_UNKNOWN)
      return MPX_OK;
  *out_count = 0;
  return MPX_OK;
}

/* "zh-TW", "zh-HK" and "zh-Hant" write traditional characters, other Chinese
 * simplified ones. */
static MpxCjkForm form_of(const char *language) {
  if (strncmp(language, "zh", 2))
    return MPX_CJK_FORM_JAPAN;
  return strstr(language, "TW") || strstr(language, "HK") ||
                 strstr(language, "Hant")
             ? MPX_CJK_FORM_TAIWAN
             : MPX_CJK_FORM_CHINA;
}

/* The alphabet of a language such as "uk" or "el-GR". */
static MpxKeys keys_of(const char *language) {
  static const struct {
    char code[3];
    MpxKeys keys;
  } known[] = {{"ru", MPX_KEYS_CYRILLIC}, {"uk", MPX_KEYS_CYRILLIC},
               {"be", MPX_KEYS_CYRILLIC}, {"bg", MPX_KEYS_CYRILLIC},
               {"mk", MPX_KEYS_CYRILLIC}, {"sr", MPX_KEYS_CYRILLIC},
               {"kk", MPX_KEYS_CYRILLIC}, {"ky", MPX_KEYS_CYRILLIC},
               {"mn", MPX_KEYS_CYRILLIC}, {"tt", MPX_KEYS_CYRILLIC},
               {"el", MPX_KEYS_GREEK},    {"ka", MPX_KEYS_GEORGIAN},
               {"hy", MPX_KEYS_ARMENIAN}, {"ko", MPX_KEYS_KOREAN}};
  for (size_t i = 0; i < sizeof(known) / sizeof(*known); ++i)
    if (!strncmp(language, known[i].code, 2) &&
        (language[2] == 0 || language[2] == '-'))
      return known[i].keys;
  return MPX_KEYS_LATIN;
}

MpxStatus mpx_plex_load_libraries(MpxPlexClient *c, MpxApp *app) {
  if (!c || !app)
    return MPX_ERR_INVALID_ARG;
  CatalogCollection arr;
  MpxStatus st =
      mpx_px_collection(c, "/library/sections", "Directory", &arr, NULL);
  if (st != MPX_OK)
    return st;
  MpxLibrary found[MPX_APP_LIBRARIES];
  size_t count = 0;
  while (count < MPX_APP_LIBRARIES) {
    MpxStrSlice obj;
    st = mpx_px_catalog_next(&arr, "Directory", &obj);
    if (st == MPX_ERR_NOT_FOUND)
      break;
    if (st != MPX_OK)
      return st;
    char type[16];
    read_text(arr.xml, obj, "type", type, sizeof(type));
    MpxLibrary lib = {.type = type_of(type)};
    if (lib.type != MPX_ITEM_MOVIE && lib.type != MPX_ITEM_SHOW &&
        lib.type != MPX_ITEM_ARTIST && lib.type != MPX_ITEM_PHOTO)
      continue;
    lib.kind = lib.type == MPX_ITEM_SHOW     ? MPX_MEDIA_TV
               : lib.type == MPX_ITEM_ARTIST ? MPX_MEDIA_MUSIC
               : lib.type == MPX_ITEM_PHOTO  ? MPX_MEDIA_PHOTO
                                             : MPX_MEDIA_MOVIE;
    if (mpx_px_catalog_id(arr.xml, obj, "key", lib.key, sizeof(lib.key)) !=
        MPX_OK)
      continue;
    read_text(arr.xml, obj, "title", lib.title, sizeof(lib.title));
    if (!lib.title[0])
      memcpy(lib.title, lib.key, sizeof(lib.key));
    /* Its own picture, and not the stock one of its type, or the server's mosaic of
     * what is in it. A listing names neither, but the mosaic is there. */
    char at[24];
    if ((!path_text(arr.xml, obj, "art", lib.art) ||
         !strncmp(lib.art, "/:/resources/", 13u)) &&
        !path_text(arr.xml, obj, "composite", lib.art) &&
        mpx_px_catalog_id(arr.xml, obj, "updatedAt", at, sizeof(at)) == MPX_OK)
      snprintf(lib.art, sizeof(lib.art), "/library/sections/%s/composite/%s", lib.key,
               at);
    char language[16];
    read_text(arr.xml, obj, "language", language, sizeof(language));
    lib.form = form_of(language);
    lib.keys = keys_of(language);
    found[count++] = lib;
  }
  /* The account decides which are pinned and in what order. Without its
   * settings every library is listed, in the server's order. */
  size_t pinned = 0;
  MpxPlexPinnedSource pins[MPX_PLEX_MAX_PINNED_SOURCES];
  size_t pin_count = 0;
  st = mpx_plex_fetch_pinned_sources(c, pins, MPX_PLEX_MAX_PINNED_SOURCES,
                                     &pin_count);
  for (size_t i = 0; st == MPX_OK && i < pin_count; ++i) {
    if (strcmp(pins[i].machine_id, c->machine_id) ||
        strcmp(pins[i].provider_id, "com.plexapp.plugins.library"))
      continue;
    for (size_t j = pinned; j < count; ++j) {
      if (strcmp(pins[i].directory_id, found[j].key))
        continue;
      MpxLibrary match = found[j];
      match.pinned = true;
      memmove(found + pinned + 1, found + pinned, (j - pinned) * sizeof(match));
      found[pinned++] = match;
      break;
    }
  }
  mpx_app_put_libraries(app, found, count);
  if (c->account_name[0])
    mpx_copy_text(app->profile_name, sizeof(app->profile_name),
                  c->account_name);
  mpx_copy_text(app->server_name, sizeof(app->server_name), c->server_name);
  app->server_local = c->server_local;
  app->server_hash = 2166136261u;
  for (const char *p = c->machine_id; *p; ++p)
    app->server_hash = (app->server_hash ^ (uint8_t)*p) * 16777619u;
  return MPX_OK;
}

/* As many as the server counts, or if that makes no sense, any that it sent. */
static bool holds_rows(bool xml, MpxStrSlice hub) {
  uint64_t size;
  MpxStrSlice row;
  return !xml && mpx_json_find_u64_or_string(hub, "size", &size) != MPX_OK
             ? mpx_json_find_first(hub, "Metadata", &row) == MPX_OK
             : number(xml, hub, "size") > 0;
}

MpxStatus mpx_plex_load_hubs(MpxPlexClient *c, const char *path, bool photos,
                             MpxPlexHub *hubs, size_t cap, size_t *out_count) {
  if (!c || !path || !hubs || !cap || !out_count)
    return MPX_ERR_INVALID_ARG;
  *out_count = 0;
  char full[512];
  int n = snprintf(full, sizeof(full), "%s?count=1&" MPX_PX_TRIM, path,
                   mpx_px_no_logos(c));
  if (n < 0 || (size_t)n >= sizeof(full))
    return MPX_ERR_BUFFER_TOO_SMALL;
  CatalogCollection arr;
  MpxStatus st = mpx_px_collection(c, full, "Hub", &arr, NULL);
  if (st != MPX_OK)
    return st == MPX_ERR_NOT_FOUND ? MPX_OK : st;
  while (*out_count < cap) {
    MpxStrSlice obj;
    st = mpx_px_catalog_next(&arr, "Hub", &obj);
    if (st == MPX_ERR_NOT_FOUND)
      return MPX_OK;
    if (st != MPX_OK)
      return st;
    char type[16], id[64];
    read_text(arr.xml, obj, "type", type, sizeof(type));
    read_text(arr.xml, obj, "hubIdentifier", id, sizeof(id));
    /* "mixed" hubs hold movies and shows. */
    if (!holds_rows(arr.xml, obj) ||
        (strcmp(type, "mixed") && type_of(type) == MPX_ITEM_UNKNOWN) ||
        (is_photo(type_of(type)) && !photos))
      continue;
    MpxPlexHub hub = {.resumes = strstr(id, "continue") != NULL ||
                                 strstr(id, "inprogress") != NULL ||
                                 strstr(id, "ondeck") != NULL,
                      .music = is_music(type_of(type)),
                      .photos = is_photo(type_of(type))};
    char key[sizeof(hub.key) + 1];
    read_text(arr.xml, obj, "key", key, sizeof(key));
    read_text(arr.xml, obj, "title", hub.title, sizeof(hub.title));
    if (key[0] != '/' || strlen(key) >= sizeof(hub.key) || !hub.title[0])
      continue;
    /* Every library has a tab for its playlists. Home does not repeat them. */
    if (!strcmp(path, "/hubs") && type_of(type) == MPX_ITEM_PLAYLIST)
      continue;
    memcpy(hub.key, key, strlen(key) + 1);
    hubs[(*out_count)++] = hub;
  }
  return MPX_OK;
}

MpxStatus mpx_plex_count_rows(MpxPlexClient *c, const char *path,
                              uint32_t *out_total) {
  if (!c || !path || !out_total)
    return MPX_ERR_INVALID_ARG;
  char full[320];
  int n = snprintf(full, sizeof(full),
                   "%s%cX-Plex-Container-Start=0&X-Plex-Container-Size=0", path,
                   strchr(path, '?') ? '&' : '?');
  if (n < 0 || (size_t)n >= sizeof(full))
    return MPX_ERR_BUFFER_TOO_SMALL;
  CatalogCollection arr;
  *out_total = 0;
  MpxStatus st = mpx_px_media_container(c, full, &arr, out_total);
  return st == MPX_ERR_NOT_FOUND ? MPX_OK : st;
}

MpxStatus mpx_plex_load_letters(MpxPlexClient *c, const char *section,
                                MpxItemType type, MpxLetter *letters,
                                size_t cap, size_t *out_count) {
  if (!c || !mpx_px_path_id(section) || !letters || !out_count)
    return MPX_ERR_INVALID_ARG;
  *out_count = 0;
  char path[128];
  snprintf(path, sizeof(path), "/library/sections/%.16s/firstCharacter?type=%d",
           section, (int)mpx_item_type_number(type));
  CatalogCollection arr;
  MpxStatus st = mpx_px_collection(c, path, "Directory", &arr, NULL);
  if (st != MPX_OK)
    return st;
  uint32_t offset = 0;
  while (*out_count < cap) {
    MpxStrSlice obj;
    st = mpx_px_catalog_next(&arr, "Directory", &obj);
    if (st == MPX_ERR_NOT_FOUND)
      break;
    if (st != MPX_OK)
      return st;
    MpxLetter letter = {.offset = offset};
    uint64_t size;
    /* Without how many there are, no letter after it is where it seems. */
    if (!arr.xml && (mpx_json_find_u64_or_string(obj, "size", &size) != MPX_OK ||
                     size > UINT32_MAX - offset))
      break;
    if (arr.xml)
      size = number(true, obj, "size");
    read_text(arr.xml, obj, "title", letter.label, sizeof(letter.label));
    offset += (uint32_t)size;
    if (letter.label[0] && size)
      letters[(*out_count)++] = letter;
  }
  return MPX_OK;
}

/* ---- One title in full ---------------------------------------------------- */

static void join_tags(MpxStrSlice item, const char *key, const char *prefix,
                      char *out, size_t cap) {
  MpxStrSlice arr, tag;
  bool first = true;
  int n = 0;
  if (mpx_json_find_value(item, key, &arr) != MPX_OK)
    return;
  while (n < 2 && mpx_json_array_next(&arr, &first, &tag) == MPX_OK) {
    char name[40];
    read_text(false, tag, "tag", name, sizeof(name));
    size_t len = strlen(out);
    if (!name[0] || len + strlen(name) + strlen(prefix) + 3 > cap)
      continue;
    snprintf(out + len, cap - len, "%s%s", n ? ", " : prefix, name);
    ++n;
  }
}

/* "8.4" to "84%" or "8.4", as the source prints it. */
/* "87%", as every app says what people think of a title. */
static bool read_score(MpxStrSlice item, const char *key, char *out, size_t cap) {
  MpxStrSlice value;
  if (mpx_json_find_value(item, key, &value) != MPX_OK || !value.len ||
      value.len > 7)
    return false;
  uint32_t score = 0, places = 0;
  bool point = false;
  for (size_t i = 0; i < value.len; ++i) {
    const char c = value.ptr[i];
    if (c == '.' && !point) {
      point = true;
      continue;
    }
    if (c < '0' || c > '9')
      return false;
    score = score * 10 + (uint32_t)(c - '0');
    places += point;
  }
  /* Of ten, in hundredths. */
  for (; places < 2; ++places)
    score *= 10;
  for (; places > 2; --places)
    score /= 10;
  if (!score || score > 1000)
    return false;
  snprintf(out, cap, "%" PRIu32 "%%", (score + 5) / 10);
  return true;
}

static bool says_commentary(MpxStrSlice stream, const char *key) {
  static const char word[] = "commentary";
  char text[160];
  read_text(false, stream, key, text, sizeof(text));
  for (const char *at = text; *at; ++at) {
    size_t n = 0;
    while (word[n] && (at[n] | 0x20) == word[n])
      ++n;
    if (!word[n])
      return true;
  }
  return false;
}

void mpx_px_read_streams(MpxStrSlice streams, MpxDetail *detail) {
  MpxStrSlice stream;
  bool first = true;
  while (detail->stream_count < MPX_APP_STREAMS &&
         mpx_json_array_next(&streams, &first, &stream) == MPX_OK) {
    uint32_t type = number(false, stream, "streamType");
    MpxStream s = {.type = type == 3 ? MPX_STREAM_SUBTITLE : MPX_STREAM_AUDIO,
                   .id = number(false, stream, "id")};
    if ((type != 2 && type != 3) || !s.id)
      continue;
    (void)mpx_json_find_bool(stream, "selected", &s.selected);
    (void)mpx_json_find_bool(stream, "default", &s.usual);
    (void)mpx_json_find_bool(stream, "forced", &s.forced);
    (void)mpx_json_find_bool(stream, "hearingImpaired", &s.hearing_impaired);
    char language[24];
    read_text(false, stream, "languageCode", language, sizeof(language));
    s.language = mpx_language_of(language);
    if (!s.language) {
      read_text(false, stream, "language", language, sizeof(language));
      s.language = mpx_language_named(language);
    }
    s.commentary = says_commentary(stream, "title") ||
                   says_commentary(stream, "extendedDisplayTitle") ||
                   says_commentary(stream, "displayTitle");
    read_text(false, stream, "extendedDisplayTitle", s.label, sizeof(s.label));
    if (!s.label[0] || strlen(s.label) + 1 >= sizeof(s.label))
      read_text(false, stream, "displayTitle", s.label, sizeof(s.label));
    if (!s.label[0])
      snprintf(s.label, sizeof(s.label), "Track %u",
               (unsigned)detail->stream_count + 1);
    detail->streams[detail->stream_count++] = s;
  }
}

static void read_media(MpxStrSlice item, MpxDetail *detail) {
  MpxStrSlice media, part, streams;
  if (mpx_json_find_first(item, "Media", &media) != MPX_OK)
    return;
  char size[16];
  read_text(false, media, "videoResolution", size, sizeof(size));
  if (!strcmp(size, "4k") || !strcmp(size, "sd"))
    snprintf(detail->picture, sizeof(detail->picture), "%s",
             size[0] == '4' ? "4K" : "SD");
  else if (size[0])
    snprintf(detail->picture, sizeof(detail->picture), "%.12sp", size);
  if (mpx_json_find_first(media, "Part", &part) != MPX_OK)
    return;
  detail->part_id = number(false, part, "id");
  if (!detail->part_id ||
      mpx_json_find_value(part, "Stream", &streams) != MPX_OK)
    return;
  mpx_px_read_streams(streams, detail);
}

static size_t read_chapters(MpxStrSlice item, MpxChapter *chapters,
                            size_t cap) {
  MpxStrSlice arr, obj;
  bool first = true;
  size_t count = 0;
  if (mpx_json_find_value(item, "Chapter", &arr) != MPX_OK)
    return 0;
  while (count < cap && mpx_json_array_next(&arr, &first, &obj) == MPX_OK) {
    MpxChapter chapter = {.start_ms = number(false, obj, "startTimeOffset")};
    char path[MPX_APP_PATH_MAX];
    if (chapter.start_ms <= (count ? chapters[count - 1].start_ms : 0) && count)
      continue;
    read_words(false, obj, "tag", chapter.title, sizeof(chapter.title));
    if (!chapter.title[0])
      snprintf(chapter.title, sizeof(chapter.title), "Chapter %u",
               (unsigned)count + 1);
    path[0] = '\0';
    if (path_text(false, obj, "thumb", path) &&
        strlen(path) < sizeof(chapter.thumb))
      memcpy(chapter.thumb, path, strlen(path) + 1);
    chapters[count++] = chapter;
  }
  return count;
}

static size_t read_markers(MpxStrSlice item, MpxMarker *markers, size_t cap) {
  MpxStrSlice arr, obj;
  bool first = true;
  size_t count = 0;
  if (!markers || mpx_json_find_value(item, "Marker", &arr) != MPX_OK)
    return 0;
  while (count < cap && mpx_json_array_next(&arr, &first, &obj) == MPX_OK) {
    char type[16];
    uint64_t start, end;
    if (mpx_json_find_str(obj, "type", type, sizeof(type)) != MPX_OK ||
        (strcmp(type, "intro") && strcmp(type, "credits")) ||
        mpx_json_find_u64(obj, "startTimeOffset", &start) != MPX_OK ||
        mpx_json_find_u64(obj, "endTimeOffset", &end) != MPX_OK ||
        start >= end || end > UINT32_MAX)
      continue;
    markers[count++] = (MpxMarker){!strcmp(type, "intro") ? MPX_MARKER_INTRO
                                                          : MPX_MARKER_CREDITS,
                                   (uint32_t)start, (uint32_t)end};
  }
  return count;
}

/* What lists the titles of a person in one library: "actor=5". */
static bool person_filter(const char *text, MpxCatalogItem *person) {
  const size_t len = strlen(text);
  if (len == 0u || len >= sizeof(person->rating_key) ||
      strspn(text, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                   "0123456789=&") != len)
    return false;
  memcpy(person->rating_key, text, len + 1u);
  return true;
}

static void read_cast(MpxStrSlice item, MpxShelf *cast) {
  MpxStrSlice arr, obj;
  char section[16] = "";
  (void)mpx_px_catalog_id(false, item, "librarySectionID", section,
                          sizeof(section));
  bool first = true;
  mpx_list_init(&cast->list, cast->items, MPX_APP_SHELF_ITEMS,
                MPX_APP_SHELF_PAGE, MPX_SHAPE_AVATAR, "Cast");
  cast->list.load = MPX_LOAD_READY;
  if (mpx_json_find_value(item, "Role", &arr) != MPX_OK)
    return;
  while (cast->list.total < MPX_APP_SHELF_ITEMS &&
         mpx_json_array_next(&arr, &first, &obj) == MPX_OK) {
    MpxCatalogItem person = {.type = MPX_ITEM_PERSON};
    read_text(false, obj, "tag", person.title, sizeof(person.title));
    read_text(false, obj, "role", person.subtitle, sizeof(person.subtitle));
    char filter[32] = "", id[16] = "";
    read_text(false, obj, "filter", filter, sizeof(filter));
    if (!filter[0] && mpx_px_catalog_id(false, obj, "id", id, sizeof(id)) == MPX_OK)
      snprintf(filter, sizeof(filter), "actor=%s", id);
    if (section[0] && person_filter(filter, &person))
      memcpy(person.parent_key, section, sizeof(section));
    (void)path_text(false, obj, "thumb", person.thumb);
    if (person.title[0])
      mpx_list_put(&cast->list, cast->items, cast->list.total++, &person);
  }
}

MpxStatus mpx_plex_load_detail(MpxPlexClient *c, const char *key,
                               MpxCatalogItem *item, MpxDetail *detail,
                               MpxShelf *cast, MpxApp *player) {
  if (!c || !mpx_px_path_id(key))
    return MPX_ERR_INVALID_ARG;
  if (player)
    player->marker_count = player->chapter_count = 0;
  char path[320];
  /* A long cast can overflow the buffer; the page does without it then. */
  static const char *const trims[] = {
      "&excludeElements=Country,Writer,Producer,Collection,Label,Location,"
      "UltraBlurColors",
      "&excludeElements=Country,Writer,Producer,Collection,Label,Location,"
      "UltraBlurColors,Role,Similar,Guid,Rating,Field"};
  CatalogCollection arr;
  MpxStatus st = MPX_ERR_BUFFER_TOO_SMALL;
  for (size_t i = 0; i < 2 && st == MPX_ERR_BUFFER_TOO_SMALL; ++i) {
    int n = snprintf(path, sizeof(path),
                     "/library/metadata/%s?includeMarkers=1&includeOnDeck=1%s%s%s",
                     key, trims[i], mpx_px_no_logos(c),
                     player ? "&includeChapters=1" : ",Chapter");
    if (n < 0 || (size_t)n >= sizeof(path))
      return MPX_ERR_INVALID_ARG;
    st = mpx_px_collection(c, path, "Metadata", &arr, NULL);
  }
  if (st != MPX_OK)
    return st;
  MpxStrSlice obj;
  st = mpx_px_catalog_title(&arr, key, &obj);
  if (st != MPX_OK || arr.xml)
    return st != MPX_OK ? st : MPX_ERR_UNSUPPORTED;
  if (item) {
    MpxCatalogItem full;
    if (mpx_px_read_item(false, obj, MPX_ITEM_UNKNOWN, &full) == MPX_OK) {
      full.slot = item->slot;
      *item = full;
    }
  }
  if (detail) {
    MpxDetail d = {.load = MPX_LOAD_READY, .watchlist = detail->watchlist};
    if (!read_score(obj, "audienceRating", d.score, sizeof(d.score)))
      (void)read_score(obj, "rating", d.score, sizeof(d.score));
    join_tags(obj, "Director", "Directed by ", d.director, sizeof(d.director));
    join_tags(obj, "Genre", "", d.genres, sizeof(d.genres));
    MpxStrSlice deck, next;
    MpxCatalogItem episode;
    if (mpx_json_find_value(obj, "OnDeck", &deck) == MPX_OK &&
        mpx_json_find_value(deck, "Metadata", &next) == MPX_OK && next.len) {
      bool first = true;
      MpxStrSlice row = next;
      if ((next.ptr[0] != '[' ||
           mpx_json_array_next(&next, &first, &row) == MPX_OK) &&
          mpx_px_read_item(false, row, MPX_ITEM_EPISODE, &episode) == MPX_OK &&
          episode.season && episode.episode)
        (void)mpx_format_episode_code(episode.season, episode.episode, d.next,
                                      sizeof(d.next));
    }
    read_text(false, obj, "guid", d.guid, sizeof(d.guid));
    read_media(obj, &d);
    *detail = d;
  }
  if (cast)
    read_cast(obj, cast);
  if (player) {
    player->marker_count =
        read_markers(obj, player->markers, MPX_APP_MAX_MARKERS);
    player->chapter_count =
        read_chapters(obj, player->chapters, MPX_APP_CHAPTERS);
  }
  return MPX_OK;
}

MpxStatus mpx_plex_load_view(MpxPlexClient *c, const char *key,
                             MpxPlexView *out) {
  if (!c || !mpx_px_path_id(key) || !out)
    return MPX_ERR_INVALID_ARG;
  char path[320];
  snprintf(path, sizeof(path), "/library/metadata/%.32s?" MPX_PX_TRIM, key,
           mpx_px_no_logos(c));
  CatalogCollection arr;
  MpxStrSlice obj;
  MpxStatus st = mpx_px_collection(c, path, "Metadata", &arr, NULL);
  if (st == MPX_OK)
    st = mpx_px_catalog_title(&arr, key, &obj);
  if (st == MPX_OK)
    *out = (MpxPlexView){.viewed_s = number(arr.xml, obj, "lastViewedAt"),
                         .at_ms = number(arr.xml, obj, "viewOffset"),
                         .count = number(arr.xml, obj, "viewCount")};
  return st;
}

/* The server makes every stream here, so it has to know the tracks. */
static MpxStatus choose_tracks(MpxPlexClient *c, MpxApp *app) {
  const MpxDetail *d = &app->detail;
  if (!d->part_id)
    return MPX_OK;
  const MpxTracks set = mpx_tracks_of_server(d->streams, d->stream_count);
  const MpxTracks wanted = mpx_app_tracks(app);
  MpxStatus st = MPX_OK;
  if (wanted.audio != set.audio)
    st = mpx_plex_choose_track(c, app, false, wanted.audio);
  if (st == MPX_OK && wanted.subtitle != set.subtitle)
    st = mpx_plex_choose_track(c, app, true, wanted.subtitle);
  if (st != MPX_OK && st != MPX_ERR_UNAUTHORIZED && st != MPX_ERR_CANCELLED)
    mpx_app_say(app, "This plays with the audio and subtitles Plex chose, not the "
                     "ones in your settings.");
  return st;
}

MpxStatus mpx_plex_prepare_playback(MpxPlexClient *c, MpxApp *app) {
  if (!c || !app)
    return MPX_ERR_INVALID_ARG;
  app->marker_count = app->chapter_count = 0;
  memset(&app->detail, 0, sizeof(app->detail));
  app->burn_subtitles = false;
  if (app->player_kind != MPX_MEDIA_MOVIE && app->player_kind != MPX_MEDIA_TV)
    return MPX_OK;
  MpxStatus st = mpx_plex_load_detail(c, app->playing.rating_key, NULL,
                                      &app->detail, NULL, app);
  app->burn_subtitles =
      mpx_tracks_of_server(app->detail.streams, app->detail.stream_count)
          .subtitle != NULL;
  return st == MPX_OK ? choose_tracks(c, app) : st;
}

MpxStatus mpx_plex_select_stream(MpxPlexClient *c, uint32_t part_id,
                                 bool subtitles, uint32_t stream_id) {
  if (!c || !part_id)
    return MPX_ERR_INVALID_ARG;
  char path[128];
  snprintf(path, sizeof(path),
           "/library/parts/%" PRIu32 "?%sStreamID=%" PRIu32 "&allParts=1",
           part_id, subtitles ? "subtitle" : "audio", stream_id);
  return mpx_px_request(c, PMS, "PUT", path, NULL);
}

MpxStatus mpx_plex_choose_track(MpxPlexClient *c, MpxApp *app, bool subtitles,
                                const MpxStream *track) {
  if (!c || !app)
    return MPX_ERR_INVALID_ARG;
  MpxDetail *d = &app->detail;
  MpxStatus st =
      mpx_plex_select_stream(c, d->part_id, subtitles, track ? track->id : 0);
  if (st != MPX_OK)
    return st;
  for (size_t i = 0; i < d->stream_count; ++i)
    if ((d->streams[i].type == MPX_STREAM_SUBTITLE) == subtitles)
      d->streams[i].selected = &d->streams[i] == track;
  if (subtitles)
    app->burn_subtitles = track != NULL;
  return MPX_OK;
}

MpxStatus mpx_plex_find_next(MpxPlexClient *c, const char *key,
                             MpxCatalogItem *out) {
  if (!c || !mpx_px_path_id(key) || !out)
    return MPX_ERR_INVALID_ARG;
  char path[96];
  size_t count;
  uint32_t total;
  /* What the server would play next, then the first unwatched, then the first. */
  snprintf(path, sizeof(path), "/library/metadata/%.32s?includeOnDeck=1", key);
  CatalogCollection arr;
  MpxStatus st = mpx_px_collection(c, path, "Metadata", &arr, NULL);
  MpxStrSlice obj, deck, next;
  if (st != MPX_OK)
    return st;
  if (!arr.xml && mpx_px_catalog_title(&arr, key, &obj) == MPX_OK &&
      mpx_json_find_value(obj, "OnDeck", &deck) == MPX_OK &&
      mpx_json_find_value(deck, "Metadata", &next) == MPX_OK && next.len) {
    bool first = true;
    MpxStrSlice row = next;
    if (next.ptr[0] != '[' ||
        mpx_json_array_next(&next, &first, &row) == MPX_OK)
      if (mpx_px_read_item(false, row, MPX_ITEM_EPISODE, out) == MPX_OK)
        return MPX_OK;
  }
  static const char *const filters[] = {"?unwatched=1", ""};
  for (size_t i = 0; i < 2; ++i) {
    snprintf(path, sizeof(path), "/library/metadata/%.32s/allLeaves%s", key,
             filters[i]);
    st = mpx_plex_fetch_rows(c, MPX_SOURCE_SERVER, path, MPX_ITEM_EPISODE, 0, 1,
                             out, 1, &count, &total);
    if (st == MPX_OK && count)
      return MPX_OK;
    if (st != MPX_OK && st != MPX_ERR_NOT_FOUND)
      return st;
  }
  return MPX_ERR_NOT_FOUND;
}

/* "/library/sections/1/all?actor=5" of a person that a search found. */
static bool read_person(MpxStrSlice obj, MpxCatalogItem *person) {
  static const char before[] = "/library/sections/", between[] = "/all?";
  char key[96];
  *person = (MpxCatalogItem){.type = MPX_ITEM_PERSON};
  read_text(false, obj, "tag", person->title, sizeof(person->title));
  read_text(false, obj, "librarySectionTitle", person->subtitle,
            sizeof(person->subtitle));
  read_text(false, obj, "key", key, sizeof(key));
  (void)path_text(false, obj, "thumb", person->thumb);
  if (strncmp(key, before, sizeof(before) - 1u))
    return false;
  const char *section = key + sizeof(before) - 1u;
  const size_t digits = strspn(section, "0123456789");
  if (digits == 0u || digits >= sizeof(person->parent_key) ||
      strncmp(section + digits, between, sizeof(between) - 1u))
    return false;
  memcpy(person->parent_key, section, digits);
  return person->title[0] &&
         person_filter(section + digits + sizeof(between) - 1u, person);
}

/* A server lists somebody once for every library that knows them. */
static bool same_person(MpxShelf *shelf, size_t count, const MpxCatalogItem *is) {
  for (size_t i = 0u; i < count; ++i) {
    MpxCatalogItem *known = &shelf->items[i];
    const size_t len = strlen(known->parent_key);
    if (strcmp(known->rating_key, is->rating_key) ||
        len + strlen(is->parent_key) + 2u > sizeof(known->parent_key))
      continue;
    snprintf(known->parent_key + len, sizeof(known->parent_key) - len, ",%s",
             is->parent_key);
    mpx_join_text(known->subtitle, sizeof(known->subtitle), is->subtitle);
    if (!known->thumb[0])
      memcpy(known->thumb, is->thumb, sizeof(known->thumb));
    return true;
  }
  return false;
}

static size_t read_people(MpxStrSlice hub, MpxShelf *shelf) {
  MpxStrSlice arr, obj;
  bool first = true;
  size_t count = 0u;
  if (mpx_json_find_value(hub, "Directory", &arr) != MPX_OK)
    return 0u;
  while (count < MPX_APP_SHELF_ITEMS &&
         mpx_json_array_next(&arr, &first, &obj) == MPX_OK)
    if (read_person(obj, &shelf->items[count]) &&
        !same_person(shelf, count, &shelf->items[count]))
      ++count;
  return count;
}

MpxStatus mpx_plex_search(MpxPlexClient *c, MpxApp *app) {
  if (!c || !app)
    return MPX_ERR_INVALID_ARG;
  char text[MPX_APP_QUERY_MAX], query[3 * MPX_APP_QUERY_MAX], path[640];
  mpx_copy_text(text, sizeof(text), app->query);
  text[mpx_app_query_len(app)] = '\0';
  MpxStatus st = mpx_px_percent_encode(text, query, sizeof(query));
  if (st != MPX_OK)
    return st;
  /* Big servers answer every group at once, so ask for fewer if it is too
   * much. */
  CatalogCollection arr;
  st = MPX_ERR_BUFFER_TOO_SMALL;
  for (int limit = 10; limit > 1 && st == MPX_ERR_BUFFER_TOO_SMALL;
       limit /= 2) {
    snprintf(path, sizeof(path),
             "/hubs/search?query=%s&limit=%d&" MPX_PX_TRIM "&includeCollections=1",
             query, limit, mpx_px_no_logos(c));
    st = mpx_px_collection(c, path, "Hub", &arr, NULL);
  }
  if (st != MPX_OK)
    return st;
  static const struct {
    const char *type, *heading; /* None goes on with the row before. */
    MpxTileShape shape;
    MpxItemType item;
  } groups[] = {{"movie", "Movies", MPX_SHAPE_POSTER, MPX_ITEM_MOVIE},
                {"show", "Shows", MPX_SHAPE_POSTER, MPX_ITEM_SHOW},
                {"episode", "Episodes", MPX_SHAPE_STILL, MPX_ITEM_EPISODE},
                {"artist", "Music", MPX_SHAPE_ALBUM, MPX_ITEM_ARTIST},
                {"album", NULL, MPX_SHAPE_ALBUM, MPX_ITEM_ALBUM},
                {"track", NULL, MPX_SHAPE_ALBUM, MPX_ITEM_TRACK},
                {"actor", "People", MPX_SHAPE_AVATAR, MPX_ITEM_PERSON},
                {"director", "Directors", MPX_SHAPE_AVATAR, MPX_ITEM_PERSON},
                {"collection", "Collections", MPX_SHAPE_POSTER,
                 MPX_ITEM_COLLECTION}};
  const CatalogCollection hubs = arr;
  size_t used = 0;
  for (size_t g = 0;
       g < sizeof(groups) / sizeof(*groups) && used < MPX_APP_PAGE_SHELVES; ++g) {
    CatalogCollection scan = hubs;
    const bool people = groups[g].item == MPX_ITEM_PERSON;
    MpxStrSlice hub, rows;
    while (mpx_px_catalog_next(&scan, "Hub", &hub) == MPX_OK && !scan.xml) {
      char type[16];
      read_text(false, hub, "type", type, sizeof(type));
      if (strcmp(type, groups[g].type) ||
          (!people && mpx_json_find_list(hub, "Metadata", &rows) != MPX_OK))
        continue;
      const bool more = groups[g].heading == NULL && used > 0 &&
                        app->shelves[used - 1].list.shape == groups[g].shape;
      MpxShelf *shelf = &app->shelves[more ? used - 1 : used];
      const size_t had = more ? shelf->list.total : 0;
      if (!more)
        mpx_list_init(&shelf->list, shelf->items, MPX_APP_SHELF_ITEMS,
                      MPX_APP_SHELF_PAGE, groups[g].shape,
                      groups[g].heading != NULL ? groups[g].heading : "Music");
      size_t count = 0;
      if (people)
        count = read_people(hub, shelf);
      else
        st = read_rows((CatalogCollection){.cursor = rows, .first = true},
                       groups[g].item, false, shelf->items + had,
                       MPX_APP_SHELF_ITEMS - had, &count);
      if (st != MPX_OK)
        return st;
      count += had;
      for (size_t i = 0; i < count; ++i)
        shelf->items[i].slot = (uint32_t)i + 1;
      shelf->list.total = (uint32_t)count;
      shelf->list.load = MPX_LOAD_READY;
      used += count > 0 && !more;
      break;
    }
  }
  app->shelf_count = used;
  if (app->row > used)
    app->row = (uint8_t)used;
  return MPX_OK;
}
