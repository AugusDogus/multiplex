#include "mpx_plex_internal.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

MpxStatus mpx_plex_load_playlists(MpxPlexClient *c, bool music, MpxPerson *out,
                                  size_t cap, size_t *count) {
  const char *holds = music ? "audio" : "video";
  if (!c || !out || !count)
    return MPX_ERR_INVALID_ARG;
  *count = 0;
  char path[128];
  snprintf(path, sizeof(path),
           "/playlists?playlistType=%s&smart=0&X-Plex-Container-Start=0"
           "&X-Plex-Container-Size=%u",
           holds, (unsigned)cap);
  CatalogCollection arr;
  MpxStatus st = mpx_px_collection(c, path, "Metadata", &arr, NULL);
  if (st == MPX_ERR_NOT_FOUND)
    return MPX_OK; /* There are none yet. */
  if (st != MPX_OK)
    return st;
  MpxStrSlice obj;
  while (*count < cap && !arr.xml &&
         mpx_px_catalog_next(&arr, NULL, &obj) == MPX_OK) {
    MpxPerson playlist = {0};
    char type[16] = "";
    bool smart = false;
    uint64_t held = 0;
    (void)mpx_json_find_str(obj, "playlistType", type, sizeof(type));
    (void)mpx_json_find_bool(obj, "smart", &smart);
    /* Smart ones fill themselves. */
    if (smart || strcmp(type, holds) ||
        mpx_px_catalog_id(false, obj, "ratingKey", playlist.key,
                          sizeof(playlist.key)) != MPX_OK)
      continue;
    (void)mpx_json_find_str(obj, "title", playlist.name, sizeof(playlist.name));
    if (mpx_json_find_u64_or_string(obj, "leafCount", &held) == MPX_OK &&
        held <= UINT32_MAX)
      (void)mpx_format_item_count((uint32_t)held, playlist.note,
                                  sizeof(playlist.note));
    if (playlist.name[0])
      out[(*count)++] = playlist;
  }
  return MPX_OK;
}

MpxStatus mpx_plex_add_to_playlist(MpxPlexClient *c, const char *playlist,
                                   const char *name, const char *key,
                                   bool music) {
  if (!c || !mpx_px_path_id(key) ||
      (playlist ? !mpx_px_path_id(playlist) : !name || !name[0]))
    return MPX_ERR_INVALID_ARG;
  char source[320], uri[3 * sizeof(source)], path[1280];
  int n = snprintf(source, sizeof(source),
                   "server://%s/com.plexapp.plugins.library/library/metadata/%s",
                   c->machine_id, key);
  if (n < 0 || (size_t)n >= sizeof(source))
    return MPX_ERR_BUFFER_TOO_SMALL;
  MpxStatus st = mpx_px_percent_encode(source, uri, sizeof(uri));
  if (st != MPX_OK)
    return st;
  if (playlist) {
    n = snprintf(path, sizeof(path), "/playlists/%s/items?uri=%s", playlist, uri);
  } else {
    char title[3 * MPX_APP_NAME_MAX];
    st = mpx_px_percent_encode(name, title, sizeof(title));
    if (st != MPX_OK)
      return st;
    n = snprintf(path, sizeof(path),
                 "/playlists?type=%s&title=%s&smart=0&uri=%s",
                 music ? "audio" : "video", title, uri);
  }
  if (n < 0 || (size_t)n >= sizeof(path))
    return MPX_ERR_BUFFER_TOO_SMALL;
  return mpx_px_request(c, PMS, playlist ? "PUT" : "POST", path, NULL);
}

MpxStatus mpx_plex_delete_playlist(MpxPlexClient *c, const char *playlist) {
  if (!c || !mpx_px_path_id(playlist))
    return MPX_ERR_INVALID_ARG;
  char path[96];
  snprintf(path, sizeof(path), "/playlists/%.64s", playlist);
  return mpx_px_request(c, PMS, "DELETE", path, NULL);
}
