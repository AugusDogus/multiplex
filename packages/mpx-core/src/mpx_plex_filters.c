#include "mpx_plex_internal.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* What a library can be narrowed by, as its server offers it. */

MpxStatus mpx_plex_load_filters(MpxPlexClient *c, const char *section,
                                MpxItemType type, MpxFilter *out, size_t cap,
                                size_t *count) {
  if (!c || !mpx_px_path_id(section) || !out || !count)
    return MPX_ERR_INVALID_ARG;
  const char *kind_name = type == MPX_ITEM_SHOW     ? "show"
                          : type == MPX_ITEM_ARTIST ? "artist"
                                                    : "movie";
  char path[160];
  snprintf(path, sizeof(path),
           "/library/sections/%.16s/all?includeMeta=1&type=%d"
           "&X-Plex-Container-Start=0&X-Plex-Container-Size=0",
           section, (int)mpx_item_type_number(type));
  CatalogCollection arr;
  MpxStrSlice meta, types, one, filters, obj;
  MpxStatus st = mpx_px_media_container(c, path, &arr, NULL);
  if (st != MPX_OK)
    return st;
  if (arr.xml || mpx_json_find_value(arr.cursor, "Meta", &meta) != MPX_OK ||
      mpx_json_find_value(meta, "Type", &types) != MPX_OK)
    return MPX_ERR_NOT_FOUND;
  bool first = true;
  char name[16];
  do {
    if (mpx_json_array_next(&types, &first, &one) != MPX_OK)
      return MPX_ERR_NOT_FOUND;
    name[0] = '\0';
    (void)mpx_json_find_str(one, "type", name, sizeof(name));
  } while (strcmp(name, kind_name));
  if (mpx_json_find_value(one, "Filter", &filters) != MPX_OK)
    return MPX_ERR_NOT_FOUND;
  size_t n = 0;
  first = true;
  while (n < cap && mpx_json_array_next(&filters, &first, &obj) == MPX_OK) {
    MpxFilter filter = {0};
    char kind[16] = "";
    (void)mpx_json_find_str(obj, "filterType", kind, sizeof(kind));
    filter.flag = !strcmp(kind, "boolean");
    if (mpx_json_find_str(obj, "filter", filter.name, sizeof(filter.name)) !=
            MPX_OK ||
        mpx_json_find_str(obj, "title", filter.title, sizeof(filter.title)) !=
            MPX_OK ||
        !mpx_px_identifier(filter.name) || !filter.title[0])
      continue;
    if (!filter.flag &&
        (mpx_json_find_str(obj, "key", filter.path, sizeof(filter.path)) !=
             MPX_OK ||
         strncmp(filter.path, "/library/sections/", 18)))
      continue;
    out[n++] = filter;
  }
  *count = n;
  return n ? MPX_OK : MPX_ERR_NOT_FOUND;
}

MpxStatus mpx_plex_load_values(MpxPlexClient *c, const MpxFilter *filter,
                               uint32_t start, MpxFilterValue *out, size_t cap,
                               size_t *count, uint32_t *total) {
  if (!c || !filter || filter->path[0] != '/' || !out || !count || !total)
    return MPX_ERR_INVALID_ARG;
  *count = 0;
  *total = 0;
  char path[224];
  snprintf(path, sizeof(path),
           "%s%cX-Plex-Container-Start=%" PRIu32
           "&X-Plex-Container-Size=%u",
           filter->path, strchr(filter->path, '?') ? '&' : '?', start,
           (unsigned)cap);
  CatalogCollection arr;
  MpxStrSlice obj;
  MpxStatus st = mpx_px_collection(c, path, "Directory", &arr, total);
  if (st == MPX_ERR_NOT_FOUND)
    return MPX_OK;
  if (st != MPX_OK || arr.xml)
    return st != MPX_OK ? st : MPX_ERR_UNSUPPORTED;
  /* A server that pays no attention to paging sends all of them. */
  CatalogCollection all = arr;
  uint32_t sent = 0;
  while (mpx_px_catalog_next(&all, "Directory", &obj) == MPX_OK)
    ++sent;
  uint32_t skip = sent > cap || (start && sent >= *total) ? start : 0;
  *total = *total > sent ? *total : sent;
  while (*count < cap && mpx_px_catalog_next(&arr, "Directory", &obj) == MPX_OK) {
    if (skip) {
      --skip;
      continue;
    }
    /* Kept in its place even when it cannot be asked for, so that the rest are
     * in theirs. */
    MpxFilterValue *value = &out[(*count)++];
    char key[48] = "";
    uint64_t number;
    *value = (MpxFilterValue){0};
    (void)mpx_json_find_str(obj, "title", value->title, sizeof(value->title));
    if (mpx_json_find_str(obj, "key", key, sizeof(key)) != MPX_OK &&
        mpx_json_find_u64(obj, "key", &number) == MPX_OK)
      snprintf(key, sizeof(key), "%" PRIu64, number);
    if (!key[0] || strlen(key) + 1 >= sizeof(key) ||
        mpx_px_percent_encode(key, value->key, sizeof(value->key)) != MPX_OK)
      value->key[0] = '\0';
    if (!value->title[0]) {
      mpx_copy_text(value->title, sizeof(value->title), "Unavailable");
      value->key[0] = '\0';
    }
  }
  return MPX_OK;
}
