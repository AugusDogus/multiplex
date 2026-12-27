#ifndef MPX_PNG_H
#define MPX_PNG_H

#include "mpx_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Decode a picture with a clear background: 8 bits a channel, or a palette of
 * any depth, not interlaced. MPX_ERR_CAPACITY when it is larger than max_w x
 * max_h or out_cap, which needs height * (width * 4 + 1) bytes. Only on success
 * are the first width * height * 4 bytes valid, packed in RGBA order. */
MpxStatus mpx_png_decode_rgba(const uint8_t *png, size_t png_len,
                              uint8_t *out_rgba, size_t out_cap, uint32_t max_w,
                              uint32_t max_h, uint32_t *width,
                              uint32_t *height);

#ifdef __cplusplus
}
#endif
#endif
