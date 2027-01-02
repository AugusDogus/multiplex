#ifndef MPX_PLEX_INTERNAL_H
#define MPX_PLEX_INTERNAL_H

/* Requests and response readers shared by the mpx_plex_*.c sources. */

#include "mpx_http.h"
#include "mpx_plex.h"
#include "mpx_sock_hal.h"

/* Which token and headers a request carries. */
typedef enum PlexRoute {
  PIN,
  RESOURCES, /* plex.tv and its services, with the account token. */
  SETTINGS,
  IDENTITY,
  PMS,
  PMS_ONCE, /* A change made with a GET, which must not be sent twice. */
  ARTWORK
} PlexRoute;

/* Rows of a MediaContainer, in JSON or in the XML older servers answer. */
typedef struct {
  MpxStrSlice cursor;
  bool xml, first;
} CatalogCollection;

char mpx_ascii_lower(char c);
bool mpx_px_identifier(const char *s);
bool mpx_px_path_id(const char *key);
MpxStatus mpx_px_read_id(MpxStrSlice obj, const char *key, char *out,
                         size_t cap);
MpxStatus mpx_px_percent_encode(const char *src, char *out, size_t cap);
/* Caller reserves six bytes per input byte. Returns the end, unterminated. */
char *mpx_px_escape_json(char *out, const char *value);

bool mpx_px_unsafe_server(const char *auth, const char *server);
const char *mpx_px_account_token(const MpxPlexClient *c);
void mpx_px_unauthorized(MpxPlexClient *c);
MpxStatus mpx_px_request_at(MpxPlexClient *c, PlexRoute route, const char *base,
                            const char *method, const char *path,
                            const char *json, MpxStrSlice *body);
MpxStatus mpx_px_request(MpxPlexClient *c, PlexRoute route, const char *method,
                         const char *path, MpxStrSlice *body);
MpxStatus mpx_px_try_server(MpxPlexClient *c, MpxStrSlice resource);

/* The audio and subtitle tracks of a file, after those detail has. */
void mpx_px_read_streams(MpxStrSlice streams, MpxDetail *detail);

/* total may be NULL. A container that names none counts what it sent. */
MpxStatus mpx_px_media_container(MpxPlexClient *c, const char *path,
                                 CatalogCollection *arr, uint32_t *total);
MpxStatus mpx_px_collection(MpxPlexClient *c, const char *path,
                            const char *name, CatalogCollection *arr,
                            uint32_t *total);
MpxStatus mpx_px_catalog_next(CatalogCollection *arr, const char *tag,
                              MpxStrSlice *obj);
/* The title an answer is about, by its key. A row without one will do if none
 * has it. */
MpxStatus mpx_px_catalog_title(const CatalogCollection *arr, const char *key,
                               MpxStrSlice *obj);
MpxStatus mpx_px_catalog_id(bool xml, MpxStrSlice obj, const char *key,
                            char *out, size_t cap);
/* One row as an item. MPX_ERR_NOT_FOUND skips a row nothing can show. */
MpxStatus mpx_px_read_item(bool xml, MpxStrSlice obj, MpxItemType assume,
                           MpxCatalogItem *out);
/* Leaves out what no list shows, so a page fits the response buffer. The %s is
 * mpx_px_no_logos. */
#define MPX_PX_TRIM                                                            \
  "excludeElements=Media,Genre,Country,Director,Writer,Role,Producer,"         \
  "Collection,Label,Guid,Field,Rating,Location,UltraBlurColors%s"              \
  "&excludeFields=tagline,file"

/* Where title logos are named, for a client that shows none. */
static inline const char *mpx_px_no_logos(const MpxPlexClient *c) {
  return c->logos ? "" : ",Image";
}

#endif
