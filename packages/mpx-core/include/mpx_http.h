#ifndef MPX_HTTP_H
#define MPX_HTTP_H

#include "mpx_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Zero-Malloc Streaming HTTP/1.1 Response Parser & Plex JSON/XML Extractors
 * ============================================================================ */

enum {
  MPX_HTTP_LINE_MAX = 512,
  MPX_HTTP_CONTENT_TYPE_MAX = 64,
  MPX_JSON_MAX_DEPTH = 16
};

typedef enum MpxHttpState {
  MPX_HTTP_STATE_STATUS_LINE = 0,
  MPX_HTTP_STATE_HEADERS = 1,
  MPX_HTTP_STATE_BODY_IDENTITY = 2,
  MPX_HTTP_STATE_BODY_CHUNK_SIZE = 3,
  MPX_HTTP_STATE_BODY_CHUNK_DATA = 4,
  MPX_HTTP_STATE_BODY_CHUNK_CRLF = 5,
  MPX_HTTP_STATE_BODY_TRAILERS = 6,
  MPX_HTTP_STATE_BODY_EOF = 7,
  MPX_HTTP_STATE_COMPLETE = 8,
  MPX_HTTP_STATE_ERROR = 9
} MpxHttpState;

typedef struct MpxHttpParser {
  MpxHttpState state;
  uint8_t http_major;
  uint8_t http_minor;
  uint16_t status_code;
  bool headers_complete;
  bool has_content_length;
  bool chunked;
  bool connection_close;
  uint64_t content_length;
  uint64_t body_bytes_received;
  uint64_t chunk_remaining;
  uint8_t crlf_stage;
  char content_type[MPX_HTTP_CONTENT_TYPE_MAX];
  uint32_t date_unix_s; /* Date header, or 0. */
  char line_buf[MPX_HTTP_LINE_MAX];
  size_t line_len;
  bool line_overflow;
  MpxStatus last_error;
} MpxHttpParser;

MpxStatus mpx_http_parser_init(MpxHttpParser *parser);

/*
 * Feeds raw socket bytes into the HTTP/1.1 streaming parser.
 * Decoded body bytes (including de-chunked Transfer-Encoding: chunked) are
 * written into body_out[0..body_cap). For in-place decoding body_out may
 * equal in_data. If body_out fills before in_data is
 * exhausted, *out_consumed reports exact input bytes consumed so the caller
 * can drain body_out and call feed() again with the remaining input slice.
 */
MpxStatus mpx_http_parser_feed(MpxHttpParser *parser, const uint8_t *in_data,
                               size_t in_len, size_t *out_consumed,
                               uint8_t *body_out, size_t body_cap,
                               size_t *out_body_written);

/* Signals remote TCP FIN/EOF for close-delimited responses. */
MpxStatus mpx_http_parser_finish_eof(MpxHttpParser *parser);

/* "Wed, 23 Dec 2026 20:50:21 GMT" as Unix time, or 0 if it is anything else. */
uint32_t mpx_http_parse_date(const char *value);

bool mpx_http_parser_is_complete(const MpxHttpParser *parser);

/* ============================================================================
 * Non-Owning Slice & Bounded Plex JSON Extractor (Zero Malloc)
 * ============================================================================ */

typedef struct MpxStrSlice {
  const char *ptr;
  size_t len;
} MpxStrSlice;

MpxStrSlice mpx_slice_from_cstr(const char *s);

MpxStatus mpx_json_find_value(MpxStrSlice obj, const char *key,
                              MpxStrSlice *out_val);

MpxStatus mpx_json_find_str(MpxStrSlice obj, const char *key, char *out,
                            size_t out_cap);

/* Decode a JSON string containing one complete object, without truncation.
 * out may start at or before the string in the same buffer. */
MpxStatus mpx_json_decode_object(MpxStrSlice value, char *out, size_t cap,
                                 MpxStrSlice *object);

MpxStatus mpx_json_find_u64(MpxStrSlice obj, const char *key, uint64_t *out);

MpxStatus mpx_json_find_u64_or_string(MpxStrSlice obj, const char *key,
                                      uint64_t *out);

MpxStatus mpx_json_find_bool(MpxStrSlice obj, const char *key, bool *out);

/* The list under key. MPX_ERR_PARSE when what is there is no list, which must
 * never look like an empty one. */
MpxStatus mpx_json_find_list(MpxStrSlice obj, const char *key,
                             MpxStrSlice *out_list);

/* The first object in the list under key, past anything else in it. */
MpxStatus mpx_json_find_first(MpxStrSlice obj, const char *key,
                              MpxStrSlice *out_object);

MpxStatus mpx_json_array_next(MpxStrSlice *arr_cursor, bool *is_first,
                              MpxStrSlice *out_item);

MpxStatus mpx_json_object_next(MpxStrSlice *obj_cursor, bool *is_first,
                               char *out_key, size_t key_cap,
                               MpxStrSlice *out_val);

/* ============================================================================
 * Bounded Plex XML Tag & Attribute Extractor (Zero Malloc)
 * ============================================================================ */

/*
 * Advances *cursor to the next opening or self-closing <tag_name ...> tag.
 * If tag_name is NULL, matches the next element tag of any name.
 * Writes the attribute body slice into *out_attrs.
 */
MpxStatus mpx_xml_next_tag(MpxStrSlice *cursor, const char *tag_name,
                           MpxStrSlice *out_attrs);

/*
 * Finds an attribute value inside a tag's attribute slice, unescaping standard
 * XML entities (&amp;, &lt;, &gt;, &quot;, &apos;) into out[0..out_cap).
 */
MpxStatus mpx_xml_find_attr(MpxStrSlice attrs, const char *attr_name, char *out,
                            size_t out_cap);

MpxStatus mpx_xml_find_attr_u64(MpxStrSlice attrs, const char *attr_name,
                                uint64_t *out);

#ifdef __cplusplus
}
#endif

#endif /* MPX_HTTP_H */
