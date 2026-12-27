#ifndef FB_REFERENCE_H
#define FB_REFERENCE_H

/*
 * The renderer again, under other names, with the plain primitives of
 * fb_reference.c and none of the shortcuts: what mpx_fb_render_drawlist() must
 * draw. Text layout is shared with it.
 */
#define mpx_fb_renderer_init reference_renderer_init
#define mpx_fb_renderer_set_video_hook reference_set_video_hook
#define mpx_fb_renderer_set_video_position_ms reference_set_video_position_ms
#define mpx_fb_upload_texture reference_upload_texture
#define mpx_fb_destroy_texture reference_destroy_texture
#define mpx_fb_render_drawlist reference_render_drawlist
#define mpx_fb_clear reference_clear
#define mpx_fb_round_rect reference_round_rect
#define mpx_fb_gradient reference_gradient
#define mpx_fb_shadow reference_shadow
#define mpx_fb_texture reference_texture
#define mpx_fb_video reference_video
#define mpx_fb_mask_row reference_mask_row

#endif
