#include "mpx_http.h"

#include <ctype.h>
#include <string.h>

/* ============================================================================
 * Internal String Helpers (Zero Malloc)
 * ============================================================================ */

static int ascii_tolower(unsigned char c) {
  if (c >= 'A' && c <= 'Z') {
    return (int)(c - 'A' + 'a');
  }
  return (int)c;
}

static bool ascii_ieq_n(const char *a, const char *b, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    if (ascii_tolower((unsigned char)a[i]) !=
        ascii_tolower((unsigned char)b[i])) {
      return false;
    }
  }
  return true;
}

static bool ascii_ieq_cstr(const char *s, size_t len, const char *lit) {
  size_t lit_len = strlen(lit);
  if (len != lit_len) {
    return false;
  }
  return ascii_ieq_n(s, lit, len);
}

static bool ascii_icontains(const char *hay, size_t hay_len,
                            const char *needle) {
  size_t nlen = strlen(needle);
  if (nlen == 0u || nlen > hay_len) {
    return false;
  }
  for (size_t i = 0; i + nlen <= hay_len; ++i) {
    if (ascii_ieq_n(hay + i, needle, nlen)) {
      return true;
    }
  }
  return false;
}

static void copy_slice_trimmed(char *dst, size_t dst_cap, const char *src,
                               size_t src_len) {
  if (dst == NULL || dst_cap == 0u) {
    return;
  }
  while (src_len > 0u && (*src == ' ' || *src == '\t')) {
    src++;
    src_len--;
  }
  while (src_len > 0u && (src[src_len - 1u] == ' ' ||
                          src[src_len - 1u] == '\t' ||
                          src[src_len - 1u] == '\r')) {
    src_len--;
  }
  size_t n = src_len < (dst_cap - 1u) ? src_len : (dst_cap - 1u);
  if (n > 0u) {
    memcpy(dst, src, n);
  }
  dst[n] = '\0';
}

static bool parse_u64_dec(const char *s, size_t len, uint64_t *out) {
  while (len > 0u && (*s == ' ' || *s == '\t')) {
    s++;
    len--;
  }
  while (len > 0u && (s[len - 1u] == ' ' || s[len - 1u] == '\t')) {
    len--;
  }
  if (len == 0u) {
    return false;
  }
  uint64_t v = 0u;
  for (size_t i = 0; i < len; ++i) {
    unsigned char ch = (unsigned char)s[i];
    if (ch < '0' || ch > '9') {
      return false;
    }
    uint64_t digit = (uint64_t)(ch - '0');
    if (v > (UINT64_MAX - digit) / 10u) {
      return false;
    }
    v = v * 10u + digit;
  }
  *out = v;
  return true;
}

static bool parse_u64_hex(const char *s, size_t len, uint64_t *out) {
  while (len > 0u && (*s == ' ' || *s == '\t')) {
    s++;
    len--;
  }
  size_t digits = 0u;
  uint64_t v = 0u;
  for (size_t i = 0; i < len; ++i) {
    unsigned char ch = (unsigned char)s[i];
    if (ch == ';' || ch == ' ' || ch == '\t') {
      break;
    }
    uint64_t nib = 0u;
    if (ch >= '0' && ch <= '9') {
      nib = (uint64_t)(ch - '0');
    } else if (ch >= 'a' && ch <= 'f') {
      nib = (uint64_t)(10u + (ch - 'a'));
    } else if (ch >= 'A' && ch <= 'F') {
      nib = (uint64_t)(10u + (ch - 'A'));
    } else {
      return false;
    }
    if (v > (UINT64_MAX >> 4)) {
      return false;
    }
    v = (v << 4) | nib;
    digits++;
  }
  if (digits == 0u) {
    return false;
  }
  *out = v;
  return true;
}

/* ============================================================================
 * Streaming HTTP/1.1 Response Parser
 * ============================================================================ */

MpxStatus mpx_http_parser_init(MpxHttpParser *parser) {
  if (parser == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(parser, 0, sizeof(*parser));
  parser->state = MPX_HTTP_STATE_STATUS_LINE;
  return MPX_OK;
}

static MpxStatus parse_status_line(MpxHttpParser *p) {
  size_t len = p->line_len;
  if (len > 0u && p->line_buf[len - 1u] == '\r') {
    len--;
  }
  /* Minimum: "HTTP/1.1 200" (12 chars) */
  if (len < 12u || memcmp(p->line_buf, "HTTP/", 5) != 0) {
    return MPX_ERR_PARSE;
  }
  if (p->line_buf[5] < '0' || p->line_buf[5] > '9' || p->line_buf[6] != '.' ||
      p->line_buf[7] < '0' || p->line_buf[7] > '9' || p->line_buf[8] != ' ') {
    return MPX_ERR_PARSE;
  }
  p->http_major = (uint8_t)(p->line_buf[5] - '0');
  p->http_minor = (uint8_t)(p->line_buf[7] - '0');

  if (p->line_buf[9] < '1' || p->line_buf[9] > '5' ||
      p->line_buf[10] < '0' || p->line_buf[10] > '9' ||
      p->line_buf[11] < '0' || p->line_buf[11] > '9') {
    return MPX_ERR_PARSE;
  }
  if (len > 12u && p->line_buf[12] != ' ') {
    return MPX_ERR_PARSE;
  }

  p->status_code = (uint16_t)((p->line_buf[9] - '0') * 100 +
                              (p->line_buf[10] - '0') * 10 +
                              (p->line_buf[11] - '0'));
  p->state = MPX_HTTP_STATE_HEADERS;
  p->line_len = 0u;
  return MPX_OK;
}

static MpxStatus parse_header_line(MpxHttpParser *p) {
  size_t len = p->line_len;
  if (len > 0u && p->line_buf[len - 1u] == '\r') {
    len--;
  }
  p->line_len = 0u;

  if (len == 0u) {
    /* An interim answer (100 Continue, 103 Early Hints): the real one follows.
     * 101 is final, because the connection stops speaking HTTP. */
    if (p->status_code >= 100u && p->status_code < 200u &&
        p->status_code != 101u) {
      return mpx_http_parser_init(p);
    }
    p->headers_complete = true;
    /* 1xx, 204, 304 have no response body */
    if ((p->status_code >= 100u && p->status_code < 200u) ||
        p->status_code == 204u || p->status_code == 304u) {
      p->state = MPX_HTTP_STATE_COMPLETE;
    } else if (p->chunked) {
      p->state = MPX_HTTP_STATE_BODY_CHUNK_SIZE;
    } else if (p->has_content_length) {
      p->state = p->content_length == 0u ? MPX_HTTP_STATE_COMPLETE
                                         : MPX_HTTP_STATE_BODY_IDENTITY;
    } else {
      p->state = MPX_HTTP_STATE_BODY_EOF;
    }
    return MPX_OK;
  }

  const char *colon = (const char *)memchr(p->line_buf, ':', len);
  if (colon == NULL || colon == p->line_buf) {
    return MPX_ERR_PARSE;
  }

  size_t name_len = (size_t)(colon - p->line_buf);
  const char *val = colon + 1;
  size_t val_len = len - name_len - 1u;

  if (ascii_ieq_cstr(p->line_buf, name_len, "Content-Length")) {
    uint64_t cl = 0u;
    if (!parse_u64_dec(val, val_len, &cl)) {
      return MPX_ERR_PARSE;
    }
    if (p->has_content_length && p->content_length != cl) {
      return MPX_ERR_PROTOCOL;
    }
    p->has_content_length = true;
    p->content_length = cl;
  } else if (ascii_ieq_cstr(p->line_buf, name_len, "Transfer-Encoding")) {
    if (ascii_icontains(val, val_len, "chunked")) {
      p->chunked = true;
    }
  } else if (ascii_ieq_cstr(p->line_buf, name_len, "Content-Type")) {
    copy_slice_trimmed(p->content_type, sizeof(p->content_type), val, val_len);
  } else if (ascii_ieq_cstr(p->line_buf, name_len, "Date")) {
    char date[40];
    copy_slice_trimmed(date, sizeof(date), val, val_len);
    p->date_unix_s = mpx_http_parse_date(date);
  } else if (ascii_ieq_cstr(p->line_buf, name_len, "Connection")) {
    if (ascii_icontains(val, val_len, "close")) {
      p->connection_close = true;
    }
  }
  return MPX_OK;
}

static bool is_tracked_header_name(const char *name, size_t name_len) {
  return ascii_ieq_cstr(name, name_len, "Content-Length") ||
         ascii_ieq_cstr(name, name_len, "Transfer-Encoding") ||
         ascii_ieq_cstr(name, name_len, "Content-Type") ||
         ascii_ieq_cstr(name, name_len, "Connection");
}

static MpxStatus consume_line_byte(MpxHttpParser *p, uint8_t b,
                                   bool skip_ignored_header,
                                   bool skip_any_overflow, bool *got_eol) {
  *got_eol = false;
  if (b == '\n') {
    *got_eol = true;
    return MPX_OK;
  }
  if (p->line_overflow) {
    return MPX_OK;
  }
  if (p->line_len + 1u >= MPX_HTTP_LINE_MAX) {
    if (skip_any_overflow) {
      p->line_overflow = true;
      return MPX_OK;
    }
    if (skip_ignored_header) {
      const char *colon = (const char *)memchr(p->line_buf, ':', p->line_len);
      if (colon != NULL && colon > p->line_buf &&
          !is_tracked_header_name(p->line_buf, (size_t)(colon - p->line_buf))) {
        p->line_overflow = true;
        return MPX_OK;
      }
    }
    p->state = MPX_HTTP_STATE_ERROR;
    p->last_error = MPX_ERR_CAPACITY;
    return MPX_ERR_CAPACITY;
  }
  p->line_buf[p->line_len++] = (char)b;
  return MPX_OK;
}

MpxStatus mpx_http_parser_feed(MpxHttpParser *parser, const uint8_t *in_data,
                               size_t in_len, size_t *out_consumed,
                               uint8_t *body_out, size_t body_cap,
                               size_t *out_body_written) {
  if (parser == NULL || (in_len > 0u && in_data == NULL)) {
    return MPX_ERR_INVALID_ARG;
  }
  size_t consumed = 0u;
  size_t written = 0u;
  MpxStatus err_status = MPX_ERR_PARSE;

  while (consumed < in_len && parser->state != MPX_HTTP_STATE_COMPLETE &&
         parser->state != MPX_HTTP_STATE_ERROR) {
    switch (parser->state) {
    case MPX_HTTP_STATE_STATUS_LINE: {
      bool eol = false;
      MpxStatus st =
          consume_line_byte(parser, in_data[consumed++], false, false, &eol);
      if (st != MPX_OK) {
        err_status = st;
        goto done_err;
      }
      if (eol) {
        st = parse_status_line(parser);
        if (st != MPX_OK) {
          parser->state = MPX_HTTP_STATE_ERROR;
          err_status = st;
          goto done_err;
        }
      }
      break;
    }

    case MPX_HTTP_STATE_HEADERS: {
      bool eol = false;
      MpxStatus st =
          consume_line_byte(parser, in_data[consumed++], true, false, &eol);
      if (st != MPX_OK) {
        err_status = st;
        goto done_err;
      }
      if (eol) {
        if (parser->line_overflow) {
          parser->line_len = 0u;
          parser->line_overflow = false;
        } else {
          st = parse_header_line(parser);
          if (st != MPX_OK) {
            parser->state = MPX_HTTP_STATE_ERROR;
            err_status = st;
            goto done_err;
          }
        }
      }
      break;
    }

    case MPX_HTTP_STATE_BODY_IDENTITY: {
      uint64_t rem = parser->content_length - parser->body_bytes_received;
      size_t avail_in = in_len - consumed;
      size_t avail_out = body_out != NULL ? (body_cap - written) : avail_in;
      if (body_out != NULL && avail_out == 0u) {
        if (out_consumed != NULL) {
          *out_consumed = consumed;
        }
        if (out_body_written != NULL) {
          *out_body_written = written;
        }
        return MPX_ERR_BUFFER_TOO_SMALL;
      }
      size_t take = avail_in;
      if ((uint64_t)take > rem) {
        take = (size_t)rem;
      }
      if (body_out != NULL && take > avail_out) {
        take = avail_out;
      }
      if (body_out != NULL && take > 0u) {
        memmove(body_out + written, in_data + consumed, take);
        written += take;
      }
      consumed += take;
      parser->body_bytes_received += (uint64_t)take;
      if (parser->body_bytes_received >= parser->content_length) {
        parser->state = MPX_HTTP_STATE_COMPLETE;
      }
      break;
    }

    case MPX_HTTP_STATE_BODY_CHUNK_SIZE: {
      bool eol = false;
      MpxStatus st =
          consume_line_byte(parser, in_data[consumed++], false, false, &eol);
      if (st != MPX_OK) {
        err_status = st;
        goto done_err;
      }
      if (eol) {
        size_t len = parser->line_len;
        if (len > 0u && parser->line_buf[len - 1u] == '\r') {
          len--;
        }
        uint64_t chunk_sz = 0u;
        if (!parse_u64_hex(parser->line_buf, len, &chunk_sz)) {
          parser->state = MPX_HTTP_STATE_ERROR;
          err_status = MPX_ERR_PARSE;
          goto done_err;
        }
        parser->line_len = 0u;
        parser->chunk_remaining = chunk_sz;
        parser->state = chunk_sz == 0u ? MPX_HTTP_STATE_BODY_TRAILERS
                                       : MPX_HTTP_STATE_BODY_CHUNK_DATA;
      }
      break;
    }

    case MPX_HTTP_STATE_BODY_CHUNK_DATA: {
      size_t avail_in = in_len - consumed;
      size_t avail_out = body_out != NULL ? (body_cap - written) : avail_in;
      if (body_out != NULL && avail_out == 0u) {
        if (out_consumed != NULL) {
          *out_consumed = consumed;
        }
        if (out_body_written != NULL) {
          *out_body_written = written;
        }
        return MPX_ERR_BUFFER_TOO_SMALL;
      }
      size_t take = avail_in;
      if ((uint64_t)take > parser->chunk_remaining) {
        take = (size_t)parser->chunk_remaining;
      }
      if (body_out != NULL && take > avail_out) {
        take = avail_out;
      }
      if (body_out != NULL && take > 0u) {
        memmove(body_out + written, in_data + consumed, take);
        written += take;
      }
      consumed += take;
      parser->chunk_remaining -= (uint64_t)take;
      parser->body_bytes_received += (uint64_t)take;
      if (parser->chunk_remaining == 0u) {
        parser->crlf_stage = 0u;
        parser->state = MPX_HTTP_STATE_BODY_CHUNK_CRLF;
      }
      break;
    }

    case MPX_HTTP_STATE_BODY_CHUNK_CRLF: {
      uint8_t b = in_data[consumed++];
      if (parser->crlf_stage == 0u) {
        if (b == '\r') {
          parser->crlf_stage = 1u;
        } else if (b == '\n') {
          parser->state = MPX_HTTP_STATE_BODY_CHUNK_SIZE;
        } else {
          parser->state = MPX_HTTP_STATE_ERROR;
          err_status = MPX_ERR_PARSE;
          goto done_err;
        }
      } else {
        if (b != '\n') {
          parser->state = MPX_HTTP_STATE_ERROR;
          err_status = MPX_ERR_PARSE;
          goto done_err;
        }
        parser->state = MPX_HTTP_STATE_BODY_CHUNK_SIZE;
      }
      break;
    }

    case MPX_HTTP_STATE_BODY_TRAILERS: {
      bool eol = false;
      MpxStatus st =
          consume_line_byte(parser, in_data[consumed++], false, true, &eol);
      if (st != MPX_OK) {
        err_status = st;
        goto done_err;
      }
      if (eol) {
        if (parser->line_overflow) {
          parser->line_len = 0u;
          parser->line_overflow = false;
        } else {
          size_t len = parser->line_len;
          if (len > 0u && parser->line_buf[len - 1u] == '\r') {
            len--;
          }
          parser->line_len = 0u;
          if (len == 0u) {
            parser->state = MPX_HTTP_STATE_COMPLETE;
          }
        }
      }
      break;
    }

    case MPX_HTTP_STATE_BODY_EOF: {
      size_t avail_in = in_len - consumed;
      size_t avail_out = body_out != NULL ? (body_cap - written) : avail_in;
      if (body_out != NULL && avail_out == 0u) {
        if (out_consumed != NULL) {
          *out_consumed = consumed;
        }
        if (out_body_written != NULL) {
          *out_body_written = written;
        }
        return MPX_ERR_BUFFER_TOO_SMALL;
      }
      size_t take = avail_in;
      if (body_out != NULL && take > avail_out) {
        take = avail_out;
      }
      if (body_out != NULL && take > 0u) {
        memmove(body_out + written, in_data + consumed, take);
        written += take;
      }
      consumed += take;
      parser->body_bytes_received += (uint64_t)take;
      break;
    }

    case MPX_HTTP_STATE_COMPLETE:
    case MPX_HTTP_STATE_ERROR:
      break;
    }
  }

  if (out_consumed != NULL) {
    *out_consumed = consumed;
  }
  if (out_body_written != NULL) {
    *out_body_written = written;
  }
  if (parser->state == MPX_HTTP_STATE_ERROR) {
    return parser->last_error != MPX_OK ? parser->last_error : MPX_ERR_PARSE;
  }
  return MPX_OK;

done_err:
  parser->last_error = err_status;
  if (out_consumed != NULL) {
    *out_consumed = consumed;
  }
  if (out_body_written != NULL) {
    *out_body_written = written;
  }
  return err_status;
}

MpxStatus mpx_http_parser_finish_eof(MpxHttpParser *parser) {
  if (parser == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  if (parser->state == MPX_HTTP_STATE_BODY_EOF) {
    parser->state = MPX_HTTP_STATE_COMPLETE;
    return MPX_OK;
  }
  if (parser->state == MPX_HTTP_STATE_COMPLETE) {
    return MPX_OK;
  }
  return MPX_ERR_INCOMPLETE;
}

bool mpx_http_parser_is_complete(const MpxHttpParser *parser) {
  return parser != NULL && parser->state == MPX_HTTP_STATE_COMPLETE;
}

/* ============================================================================
 * Bounded Plex JSON Key Extractor (Zero Malloc)
 * ============================================================================ */

MpxStrSlice mpx_slice_from_cstr(const char *s) {
  MpxStrSlice sl;
  sl.ptr = s;
  sl.len = s != NULL ? strlen(s) : 0u;
  return sl;
}

typedef struct JsonReader {
  const char *p;
  const char *end;
  uint8_t depth;
} JsonReader;

static void jr_skip_ws(JsonReader *r) {
  while (r->p < r->end &&
         (*r->p == ' ' || *r->p == '\t' || *r->p == '\r' || *r->p == '\n')) {
    r->p++;
  }
}

static bool parse_hex4(const char *p, uint16_t *out) {
  uint16_t v = 0u;
  for (size_t i = 0u; i < 4u; ++i) {
    unsigned char ch = (unsigned char)p[i];
    uint16_t nib = 0u;
    if (ch >= '0' && ch <= '9') {
      nib = (uint16_t)(ch - '0');
    } else if (ch >= 'a' && ch <= 'f') {
      nib = (uint16_t)(10u + (ch - 'a'));
    } else if (ch >= 'A' && ch <= 'F') {
      nib = (uint16_t)(10u + (ch - 'A'));
    } else {
      return false;
    }
    v = (uint16_t)((v << 4) | nib);
  }
  *out = v;
  return true;
}

/* Append one character as UTF-8, whole or not at all, leaving room for the
 * terminator. */
static bool put_utf8(char *out, size_t cap, size_t *len, uint32_t cp) {
  static const unsigned char lead[] = {0, 0, 0xc0, 0xe0, 0xf0};
  size_t bytes = cp < 128u ? 1u : cp < 2048u ? 2u : cp < 65536u ? 3u : 4u;
  if (*len + bytes >= cap)
    return false;
  for (size_t i = bytes - 1u; i; --i) {
    out[*len + i] = (char)(0x80u | (cp & 63u));
    cp >>= 6;
  }
  out[*len] = (char)(lead[bytes] | cp);
  *len += bytes;
  return true;
}

static bool jr_read_string(JsonReader *r, char *out, size_t out_cap) {
  jr_skip_ws(r);
  if (r->p >= r->end || *r->p != '"') {
    return false;
  }
  r->p++;
  size_t len = 0u;
  while (r->p < r->end && *r->p != '"') {
    char ch = *r->p++;
    if ((unsigned char)ch < 32u)
      return false;
    if (ch == '\\') {
      if (r->p >= r->end) {
        return false;
      }
      char esc = *r->p++;
      switch (esc) {
      case '"':
      case '\\':
      case '/':
        ch = esc;
        break;
      case 'b':
        ch = '\b';
        break;
      case 'f':
        ch = '\f';
        break;
      case 'n':
        ch = '\n';
        break;
      case 'r':
        ch = '\r';
        break;
      case 't':
        ch = '\t';
        break;
      case 'u': {
        uint16_t hi, lo;
        if (r->end - r->p < 4 || !parse_hex4(r->p, &hi))
          return false;
        r->p += 4;
        uint32_t cp = hi;
        if (hi >= 0xd800 && hi <= 0xdfff) {
          if (hi > 0xdbff || r->end - r->p < 6 || memcmp(r->p, "\\u", 2) ||
              !parse_hex4(r->p + 2, &lo) || lo < 0xdc00 || lo > 0xdfff)
            return false;
          cp = 0x10000u + ((hi - 0xd800u) << 10) + lo - 0xdc00u;
          r->p += 6;
        }
        if (!out)
          continue;
        if (!cp)
          return false;
        /* Preserve Unicode when decoding JSON embedded in another string. */
        if (!put_utf8(out, out_cap, &len, cp))
          out_cap = len + 1;
        continue;
      }
      default:
        return false;
      }
    }
    if (out != NULL && len + 1u < out_cap) {
      out[len++] = ch;
    }
  }
  if (r->p >= r->end || *r->p != '"') {
    return false;
  }
  r->p++;
  if (out != NULL && out_cap > 0u) {
    out[len] = '\0';
  }
  return true;
}

static bool jr_skip_value(JsonReader *r);

static bool jr_skip_container(JsonReader *r, char open_ch, char close_ch) {
  jr_skip_ws(r);
  if (r->p >= r->end || *r->p != open_ch) {
    return false;
  }
  if (r->depth >= MPX_JSON_MAX_DEPTH) {
    return false;
  }
  r->depth++;
  r->p++;
  jr_skip_ws(r);
  if (r->p < r->end && *r->p == close_ch) {
    r->p++;
    r->depth--;
    return true;
  }
  for (;;) {
    if (open_ch == '{') {
      if (!jr_read_string(r, NULL, 0u)) {
        return false;
      }
      jr_skip_ws(r);
      if (r->p >= r->end || *r->p != ':') {
        return false;
      }
      r->p++;
    }
    if (!jr_skip_value(r)) {
      return false;
    }
    jr_skip_ws(r);
    if (r->p < r->end && *r->p == ',') {
      r->p++;
      continue;
    }
    if (r->p >= r->end || *r->p != close_ch) {
      return false;
    }
    r->p++;
    r->depth--;
    return true;
  }
}

static bool jr_skip_value(JsonReader *r) {
  jr_skip_ws(r);
  if (r->p >= r->end) {
    return false;
  }
  char c = *r->p;
  if (c == '{') {
    return jr_skip_container(r, '{', '}');
  }
  if (c == '[') {
    return jr_skip_container(r, '[', ']');
  }
  if (c == '"') {
    return jr_read_string(r, NULL, 0u);
  }
  if ((size_t)(r->end - r->p) >= 4u && memcmp(r->p, "true", 4) == 0) {
    r->p += 4;
    return true;
  }
  if ((size_t)(r->end - r->p) >= 5u && memcmp(r->p, "false", 5) == 0) {
    r->p += 5;
    return true;
  }
  if ((size_t)(r->end - r->p) >= 4u && memcmp(r->p, "null", 4) == 0) {
    r->p += 4;
    return true;
  }
  /* Number */
  const char *start = r->p;
  if (*r->p == '-') {
    r->p++;
  }
  bool has_digit = false;
  while (r->p < r->end && *r->p >= '0' && *r->p <= '9') {
    has_digit = true;
    r->p++;
  }
  if (!has_digit) {
    r->p = start;
    return false;
  }
  if (r->p < r->end && *r->p == '.') {
    r->p++;
    while (r->p < r->end && *r->p >= '0' && *r->p <= '9') {
      r->p++;
    }
  }
  if (r->p < r->end && (*r->p == 'e' || *r->p == 'E')) {
    r->p++;
    if (r->p < r->end && (*r->p == '+' || *r->p == '-')) {
      r->p++;
    }
    while (r->p < r->end && *r->p >= '0' && *r->p <= '9') {
      r->p++;
    }
  }
  return true;
}

MpxStatus mpx_json_decode_object(MpxStrSlice value, char *out, size_t cap,
                                 MpxStrSlice *object) {
  if (!value.ptr || !out || !object)
    return MPX_ERR_INVALID_ARG;
  if (value.len > cap)
    return MPX_ERR_BUFFER_TOO_SMALL;
  JsonReader r = {value.ptr, value.ptr + value.len, 0};
  if (!jr_read_string(&r, out, cap) || r.p != r.end)
    return MPX_ERR_PARSE;
  r = (JsonReader){out, out + strlen(out), 0};
  jr_skip_ws(&r);
  const char *start = r.p;
  if (!jr_skip_container(&r, '{', '}'))
    return MPX_ERR_PARSE;
  *object = (MpxStrSlice){start, (size_t)(r.p - start)};
  jr_skip_ws(&r);
  return r.p == r.end ? MPX_OK : MPX_ERR_PARSE;
}

MpxStatus mpx_json_find_value(MpxStrSlice obj, const char *key,
                              MpxStrSlice *out_val) {
  if (obj.ptr == NULL || key == NULL || out_val == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  JsonReader r = {obj.ptr, obj.ptr + obj.len, 0u};
  jr_skip_ws(&r);
  if (r.p >= r.end || *r.p != '{') {
    return MPX_ERR_PARSE;
  }
  r.p++;
  jr_skip_ws(&r);
  if (r.p < r.end && *r.p == '}') {
    return MPX_ERR_NOT_FOUND;
  }

  char name[128];
  for (;;) {
    if (!jr_read_string(&r, name, sizeof(name))) {
      return MPX_ERR_PARSE;
    }
    jr_skip_ws(&r);
    if (r.p >= r.end || *r.p != ':') {
      return MPX_ERR_PARSE;
    }
    r.p++;
    jr_skip_ws(&r);
    const char *vstart = r.p;
    if (!jr_skip_value(&r)) {
      return MPX_ERR_PARSE;
    }
    if (strcmp(name, key) == 0) {
      out_val->ptr = vstart;
      out_val->len = (size_t)(r.p - vstart);
      return MPX_OK;
    }
    jr_skip_ws(&r);
    if (r.p < r.end && *r.p == ',') {
      r.p++;
      continue;
    }
    if (r.p < r.end && *r.p == '}') {
      return MPX_ERR_NOT_FOUND;
    }
    return MPX_ERR_PARSE;
  }
}

MpxStatus mpx_json_find_str(MpxStrSlice obj, const char *key, char *out,
                            size_t out_cap) {
  if (out == NULL || out_cap == 0u) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxStrSlice val;
  MpxStatus st = mpx_json_find_value(obj, key, &val);
  if (st != MPX_OK) {
    return st;
  }
  JsonReader r = {val.ptr, val.ptr + val.len, 0u};
  if (!jr_read_string(&r, out, out_cap)) {
    return MPX_ERR_PARSE;
  }
  return MPX_OK;
}

static MpxStatus json_find_u64(MpxStrSlice obj, const char *key, uint64_t *out,
                               bool allow_string) {
  if (out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxStrSlice val;
  MpxStatus st = mpx_json_find_value(obj, key, &val);
  if (st != MPX_OK) {
    return st;
  }
  if (allow_string && val.len >= 2 && val.ptr[0] == '"') {
    val.ptr++;
    val.len -= 2;
  }
  if (!parse_u64_dec(val.ptr, val.len, out)) {
    return MPX_ERR_PARSE;
  }
  return MPX_OK;
}

MpxStatus mpx_json_find_u64(MpxStrSlice obj, const char *key, uint64_t *out) {
  return json_find_u64(obj, key, out, false);
}

MpxStatus mpx_json_find_u64_or_string(MpxStrSlice obj, const char *key,
                                      uint64_t *out) {
  return json_find_u64(obj, key, out, true);
}

MpxStatus mpx_json_find_bool(MpxStrSlice obj, const char *key, bool *out) {
  if (out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  MpxStrSlice val;
  MpxStatus st = mpx_json_find_value(obj, key, &val);
  if (st != MPX_OK) {
    return st;
  }
  if (val.len == 4u && memcmp(val.ptr, "true", 4) == 0) {
    *out = true;
    return MPX_OK;
  }
  if (val.len == 5u && memcmp(val.ptr, "false", 5) == 0) {
    *out = false;
    return MPX_OK;
  }
  return MPX_ERR_PARSE;
}

MpxStatus mpx_json_array_next(MpxStrSlice *arr_cursor, bool *is_first,
                              MpxStrSlice *out_item) {
  if (arr_cursor == NULL || arr_cursor->ptr == NULL || is_first == NULL ||
      out_item == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  JsonReader r = {arr_cursor->ptr, arr_cursor->ptr + arr_cursor->len, 0u};
  jr_skip_ws(&r);
  if (*is_first) {
    if (r.p >= r.end || *r.p != '[') {
      return MPX_ERR_PARSE;
    }
    r.p++;
    jr_skip_ws(&r);
    if (r.p < r.end && *r.p == ']') {
      r.p++;
      arr_cursor->ptr = r.p;
      arr_cursor->len = (size_t)(r.end - r.p);
      return MPX_ERR_NOT_FOUND;
    }
    *is_first = false;
  } else {
    if (r.p >= r.end || *r.p == ']') {
      if (r.p < r.end) {
        r.p++;
      }
      arr_cursor->ptr = r.p;
      arr_cursor->len = (size_t)(r.end - r.p);
      return MPX_ERR_NOT_FOUND;
    }
    if (*r.p != ',') {
      return MPX_ERR_PARSE;
    }
    r.p++;
    jr_skip_ws(&r);
  }
  const char *start = r.p;
  if (!jr_skip_value(&r)) {
    return MPX_ERR_PARSE;
  }
  out_item->ptr = start;
  out_item->len = (size_t)(r.p - start);
  arr_cursor->ptr = r.p;
  arr_cursor->len = (size_t)(r.end - r.p);
  return MPX_OK;
}

MpxStatus mpx_json_find_list(MpxStrSlice obj, const char *key,
                             MpxStrSlice *out_list) {
  const MpxStatus st = mpx_json_find_value(obj, key, out_list);
  return st == MPX_OK && out_list->ptr[0] != '[' ? MPX_ERR_PARSE : st;
}

MpxStatus mpx_json_find_first(MpxStrSlice obj, const char *key,
                              MpxStrSlice *out_object) {
  MpxStrSlice list;
  bool first = true;
  MpxStatus st = mpx_json_find_list(obj, key, &list);
  while (st == MPX_OK &&
         (st = mpx_json_array_next(&list, &first, out_object)) == MPX_OK)
    if (out_object->ptr[0] == '{')
      return MPX_OK;
  return st;
}

MpxStatus mpx_json_object_next(MpxStrSlice *obj_cursor, bool *is_first,
                               char *out_key, size_t key_cap,
                               MpxStrSlice *out_val) {
  if (obj_cursor == NULL || obj_cursor->ptr == NULL || is_first == NULL ||
      out_key == NULL || key_cap == 0u || out_val == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  JsonReader r = {obj_cursor->ptr, obj_cursor->ptr + obj_cursor->len, 0u};
  jr_skip_ws(&r);
  if (*is_first) {
    if (r.p >= r.end || *r.p != '{') {
      return MPX_ERR_PARSE;
    }
    r.p++;
    jr_skip_ws(&r);
    if (r.p < r.end && *r.p == '}') {
      r.p++;
      obj_cursor->ptr = r.p;
      obj_cursor->len = (size_t)(r.end - r.p);
      return MPX_ERR_NOT_FOUND;
    }
    *is_first = false;
  } else {
    if (r.p >= r.end || *r.p == '}') {
      if (r.p < r.end) {
        r.p++;
      }
      obj_cursor->ptr = r.p;
      obj_cursor->len = (size_t)(r.end - r.p);
      return MPX_ERR_NOT_FOUND;
    }
    if (*r.p != ',') {
      return MPX_ERR_PARSE;
    }
    r.p++;
    jr_skip_ws(&r);
  }
  if (!jr_read_string(&r, out_key, key_cap)) {
    return MPX_ERR_PARSE;
  }
  jr_skip_ws(&r);
  if (r.p >= r.end || *r.p != ':') {
    return MPX_ERR_PARSE;
  }
  r.p++;
  jr_skip_ws(&r);
  const char *vstart = r.p;
  if (!jr_skip_value(&r)) {
    return MPX_ERR_PARSE;
  }
  out_val->ptr = vstart;
  out_val->len = (size_t)(r.p - vstart);
  obj_cursor->ptr = r.p;
  obj_cursor->len = (size_t)(r.end - r.p);
  return MPX_OK;
}

/* ============================================================================
 * Bounded Plex XML Tag & Attribute Extractor (Zero Malloc)
 * ============================================================================ */

static bool is_xml_name_char(char c) {
  unsigned char u = (unsigned char)c;
  return isalnum(u) || c == '_' || c == '-' || c == ':' || c == '.';
}

static const char *find_substr(const char *hay, const char *end,
                               const char *needle, size_t nlen) {
  if (nlen == 0u || hay == NULL || end == NULL || (size_t)(end - hay) < nlen) {
    return NULL;
  }
  for (const char *p = hay; p + nlen <= end; ++p) {
    if (p[0] == needle[0] && memcmp(p, needle, nlen) == 0) {
      return p;
    }
  }
  return NULL;
}

MpxStatus mpx_xml_next_tag(MpxStrSlice *cursor, const char *tag_name,
                           MpxStrSlice *out_attrs) {
  if (cursor == NULL || cursor->ptr == NULL || out_attrs == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  const char *p = cursor->ptr;
  const char *end = cursor->ptr + cursor->len;
  size_t want_len = tag_name != NULL ? strlen(tag_name) : 0u;

  while (p < end) {
    const char *lt = (const char *)memchr(p, '<', (size_t)(end - p));
    if (lt == NULL) {
      cursor->ptr = end;
      cursor->len = 0u;
      return MPX_ERR_NOT_FOUND;
    }
    p = lt + 1;
    if (p >= end) {
      break;
    }
    /* Skip XML declarations (?>), comments (-->), CDATA (]]>), and closing tags */
    if (*p == '?') {
      const char *close_pi = find_substr(p + 1, end, "?>", 2u);
      if (close_pi == NULL) {
        return MPX_ERR_PARSE;
      }
      p = close_pi + 2;
      continue;
    }
    if (*p == '!') {
      if ((size_t)(end - p) >= 3u && memcmp(p, "!--", 3) == 0) {
        const char *close_cmt = find_substr(p + 3, end, "-->", 3u);
        if (close_cmt == NULL) {
          return MPX_ERR_PARSE;
        }
        p = close_cmt + 3;
        continue;
      }
      if ((size_t)(end - p) >= 8u && memcmp(p, "![CDATA[", 8) == 0) {
        const char *close_cd = find_substr(p + 8, end, "]]>", 3u);
        if (close_cd == NULL) {
          return MPX_ERR_PARSE;
        }
        p = close_cd + 3;
        continue;
      }
      const char *gt = (const char *)memchr(p, '>', (size_t)(end - p));
      if (gt == NULL) {
        return MPX_ERR_PARSE;
      }
      p = gt + 1;
      continue;
    }
    if (*p == '/') {
      const char *gt = (const char *)memchr(p, '>', (size_t)(end - p));
      if (gt == NULL) {
        return MPX_ERR_PARSE;
      }
      p = gt + 1;
      continue;
    }

    const char *name_start = p;
    while (p < end && is_xml_name_char(*p)) {
      p++;
    }
    size_t name_len = (size_t)(p - name_start);

    /* Find closing '>' respecting quoted attribute values */
    const char *attr_start = p;
    char quote = '\0';
    while (p < end) {
      char ch = *p;
      if (quote != '\0') {
        if (ch == quote) {
          quote = '\0';
        }
      } else if (ch == '"' || ch == '\'') {
        quote = ch;
      } else if (ch == '>') {
        break;
      }
      p++;
    }
    if (p >= end) {
      return MPX_ERR_PARSE;
    }
    const char *attr_end = p;
    if (attr_end > attr_start && attr_end[-1] == '/') {
      attr_end--;
    }
    p++; /* consume '>' */

    if (tag_name == NULL ||
        (name_len == want_len && memcmp(name_start, tag_name, want_len) == 0)) {
      out_attrs->ptr = attr_start;
      out_attrs->len = (size_t)(attr_end - attr_start);
      cursor->ptr = p;
      cursor->len = (size_t)(end - p);
      return MPX_OK;
    }
  }

  cursor->ptr = end;
  cursor->len = 0u;
  return MPX_ERR_NOT_FOUND;
}

/* Length of a "&#39;" or "&#x27;" at the start of p, or 0 when it names no
 * character. */
static size_t numeric_reference(const char *p, size_t len, uint32_t *cp) {
  if (len < 4u || p[1] != '#')
    return 0u;
  bool hex = p[2] == 'x';
  uint32_t base = hex ? 16u : 10u, v = 0u;
  size_t i = hex ? 3u : 2u, first = i;
  for (; i < len && p[i] != ';'; ++i) {
    char c = p[i];
    uint32_t d = c >= '0' && c <= '9'          ? (uint32_t)(c - '0')
                 : hex && c >= 'a' && c <= 'f' ? (uint32_t)(c - 'a') + 10u
                 : hex && c >= 'A' && c <= 'F' ? (uint32_t)(c - 'A') + 10u
                                               : 16u;
    if (d >= base)
      return 0u;
    v = v * base + d;
    if (v > 0x10ffffu)
      return 0u;
  }
  if (i == len || i == first || v == 0u || (v >= 0xd800u && v <= 0xdfffu))
    return 0u;
  *cp = v;
  return i + 1u;
}

MpxStatus mpx_xml_find_attr(MpxStrSlice attrs, const char *attr_name, char *out,
                            size_t out_cap) {
  if (attrs.ptr == NULL || attr_name == NULL || out == NULL || out_cap == 0u) {
    return MPX_ERR_INVALID_ARG;
  }
  const char *p = attrs.ptr;
  const char *end = attrs.ptr + attrs.len;
  size_t want_len = strlen(attr_name);

  while (p < end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
      p++;
    }
    if (p >= end) {
      break;
    }
    const char *kstart = p;
    while (p < end && is_xml_name_char(*p)) {
      p++;
    }
    size_t klen = (size_t)(p - kstart);
    while (p < end && (*p == ' ' || *p == '\t')) {
      p++;
    }
    if (p >= end || *p != '=') {
      break;
    }
    p++;
    while (p < end && (*p == ' ' || *p == '\t')) {
      p++;
    }
    if (p >= end || (*p != '"' && *p != '\'')) {
      return MPX_ERR_PARSE;
    }
    char q = *p++;
    const char *vstart = p;
    while (p < end && *p != q) {
      p++;
    }
    if (p >= end) {
      return MPX_ERR_PARSE;
    }
    const char *vend = p;
    p++; /* consume closing quote */

    if (klen == want_len && memcmp(kstart, attr_name, want_len) == 0) {
      size_t out_len = 0u;
      const char *vp = vstart;
      while (vp < vend && out_len + 1u < out_cap) {
        if (*vp == '&') {
          size_t rem = (size_t)(vend - vp);
          if (rem >= 5u && memcmp(vp, "&amp;", 5) == 0) {
            out[out_len++] = '&';
            vp += 5;
            continue;
          }
          if (rem >= 4u && memcmp(vp, "&lt;", 4) == 0) {
            out[out_len++] = '<';
            vp += 4;
            continue;
          }
          if (rem >= 4u && memcmp(vp, "&gt;", 4) == 0) {
            out[out_len++] = '>';
            vp += 4;
            continue;
          }
          if (rem >= 6u && memcmp(vp, "&quot;", 6) == 0) {
            out[out_len++] = '"';
            vp += 6;
            continue;
          }
          if (rem >= 6u && memcmp(vp, "&apos;", 6) == 0) {
            out[out_len++] = '\'';
            vp += 6;
            continue;
          }
          uint32_t cp = 0u;
          size_t ref = numeric_reference(vp, rem, &cp);
          if (ref != 0u) {
            if (!put_utf8(out, out_cap, &out_len, cp))
              break;
            vp += ref;
            continue;
          }
        }
        out[out_len++] = *vp++;
      }
      out[out_len] = '\0';
      return MPX_OK;
    }
  }
  return MPX_ERR_NOT_FOUND;
}

MpxStatus mpx_xml_find_attr_u64(MpxStrSlice attrs, const char *attr_name,
                                uint64_t *out) {
  if (out == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  char tmp[32];
  MpxStatus st = mpx_xml_find_attr(attrs, attr_name, tmp, sizeof(tmp));
  if (st != MPX_OK) {
    return st;
  }
  if (!parse_u64_dec(tmp, strlen(tmp), out)) {
    return MPX_ERR_PARSE;
  }
  return MPX_OK;
}

uint32_t mpx_http_parse_date(const char *value) {
  static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
  /* "Wed, 23 Dec 2026 20:50:21 GMT", the one form servers send today. */
  if (value == NULL || strlen(value) != 29u || value[3] != ',' ||
      strcmp(value + 25, " GMT") != 0)
    return 0u;
  static const uint8_t digits[] = {5, 6, 12, 13, 14, 15, 17, 18, 20, 21, 23, 24};
  for (size_t i = 0u; i < sizeof(digits); ++i)
    if (value[digits[i]] < '0' || value[digits[i]] > '9')
      return 0u;
  uint32_t month = 0u;
  while (month < 12u && memcmp(value + 8, months + 3u * month, 3u) != 0)
    ++month;
#define TWO(at) ((uint32_t)(value[at] - '0') * 10u + (uint32_t)(value[at + 1] - '0'))
  const uint32_t day = TWO(5), year = TWO(12) * 100u + TWO(14);
  const uint32_t seconds = TWO(17) * 3600u + TWO(20) * 60u + TWO(23);
#undef TWO
  if (month == 12u || day == 0u || day > 31u || year < 1970u || year > 2105u)
    return 0u;
  /* Days since 1970-03-01 counting years from March, plus that date. */
  const uint32_t m = (month + 10u) % 12u;
  const uint32_t y = month < 2u ? year - 1u : year;
  const uint32_t days = 365u * y + y / 4u - y / 100u + y / 400u +
                        (m * 306u + 5u) / 10u + day - 1u;
  return (days - 719468u) * 86400u + seconds;
}
