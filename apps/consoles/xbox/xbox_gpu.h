#ifndef MPX_XBOX_GPU_H
#define MPX_XBOX_GPU_H

/*
 * Draws the shared quad list (../dreamcast/dreamcast_pvr.h) on the NV2A with
 * pbkit. Target builds only. Texture and vertex memory is one allocation of
 * contiguous pages at start, never the C heap.
 */
#include "../dreamcast/dreamcast_media.h"
#include "../dreamcast/dreamcast_pvr.h"

/* Call after XVideoSetMode(640, 480, 32). pbkit owns the screen from here. */
MpxStatus mpx_xbox_gpu_start(
    const uint8_t sheet[MPX_DC_SHEET_W * MPX_DC_SHEET_H]);
void mpx_xbox_gpu_stop(void);

/* Copies an RGBA picture into a slot below MPX_DC_TEX_VIDEO. */
MpxStatus mpx_xbox_gpu_store(uint8_t slot, uint16_t w, uint16_t h,
                             const uint8_t *rgba);

/* MpxDcQuadList.store_cell: one letter of Chinese, Japanese or Korean. */
void mpx_xbox_gpu_store_cell(void *ctx, uint32_t cell, const uint8_t *texels);

/* Draws the quads and queues the picture for the next vertical blank. A video
 * frame is copied first when it is new; NULL keeps the last one. */
void mpx_xbox_gpu_present(const MpxDcQuadList *q, const MpxDcVideoFrame *video);

#endif /* MPX_XBOX_GPU_H */
