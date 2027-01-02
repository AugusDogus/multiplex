# The interface and its Plex client, for every console Makefile. Set CORE_DIR
# first. xbox-one/CMakeLists.txt lists the same files.
MPX_APP_SRCS := $(addprefix $(CORE_DIR)/src/, \
	mpx_plex.c mpx_plex_items.c mpx_plex_live.c mpx_plex_account.c mpx_plex_info.c \
	mpx_plex_playlists.c mpx_plex_filters.c mpx_succession.c mpx_standstill.c \
	mpx_fb_prims.c \
	mpx_cjk.c mpx_loader.c mpx_format.c mpx_settings.c mpx_places.c mpx_recall.c mpx_known.c mpx_app.c mpx_nav.c mpx_play_list.c mpx_panel.c mpx_draw_ui.c \
	mpx_touch.c mpx_png.c \
	mpx_page_browse.c mpx_page_item.c mpx_page_search.c mpx_hangul.c mpx_page_guide.c \
	mpx_page_room.c mpx_page_player.c mpx_page_pin.c mpx_page_reach.c \
	mpx_page_music.c mpx_page_idle.c mpx_page_photo.c)
