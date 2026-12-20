#ifndef MPX_WS_H
#define MPX_WS_H
#include "mpx_core.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
  MPX_WS_CONTINUATION = 0,
  MPX_WS_TEXT = 1,
  MPX_WS_BINARY = 2,
  MPX_WS_CLOSE = 8,
  MPX_WS_PING = 9,
  MPX_WS_PONG = 10
};
typedef struct MpxWsFrame {
  bool fin, masked;
  uint8_t opcode;
  uint32_t mask_key;
  size_t payload_len;
} MpxWsFrame;

MpxStatus mpx_ws_client_key(const uint8_t nonce[16], char out_key[25]);
MpxStatus mpx_ws_compute_accept(const char *client_key, char *out_accept,
                                size_t out_cap);
MpxStatus mpx_ws_build_handshake(const char *host, uint16_t port,
                                 const char *path, const char *client_key,
                                 char *out_req, size_t out_cap,
                                 size_t *out_len);
MpxStatus mpx_ws_verify_handshake(const uint8_t *resp, size_t resp_len,
                                  const char *client_key,
                                  size_t *out_header_len);
/* Mask bytes are applied in network order. Encoded frames always have FIN set.
 */
MpxStatus mpx_ws_encode_frame(uint8_t opcode, bool masked, uint32_t mask_key,
                              const uint8_t *payload, size_t payload_len,
                              uint8_t *out_buf, size_t out_cap,
                              size_t *out_len);
/* Server frames must be unmasked. Client frames must be masked. */
MpxStatus mpx_ws_decode_frame(const uint8_t *buf, size_t buf_len,
                              MpxWsFrame *out_frame, uint8_t *payload_out,
                              size_t payload_cap, size_t *out_consumed);
MpxStatus mpx_ws_decode_client_frame(const uint8_t *buf, size_t buf_len,
                                     MpxWsFrame *out_frame,
                                     uint8_t *payload_out, size_t payload_cap,
                                     size_t *out_consumed);

#ifdef __cplusplus
}
#endif
#endif
