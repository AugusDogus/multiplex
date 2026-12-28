# Original Xbox (nxdk: NV2A over pbkit, lwIP; Mbed TLS and FFmpeg from Containerfile)
XBE_TITLE = Multiplex
GEN_XISO = $(XBE_TITLE).iso
NXDK_DIR ?= /opt/nxdk
NXDK_NET = y
LDFLAGS += -stack:1048576

ROOT_DIR := $(abspath $(CURDIR)/../../..)
CORE_DIR := $(ROOT_DIR)/packages/mpx-core
include $(CORE_DIR)/sources.mk

MPX_SRCS := \
	$(CURDIR)/main.c \
	$(CURDIR)/xbox_hal.c \
	$(CURDIR)/xbox_gpu.c \
	$(CURDIR)/../dreamcast/dreamcast_pvr.c \
	$(CORE_DIR)/src/mpx_syncplay.c \
	$(CORE_DIR)/src/mpx_drawlist.c \
	$(CORE_DIR)/src/mpx_fb_render.c \
	$(CORE_DIR)/src/mpx_http.c \
	$(CORE_DIR)/src/mpx_hls.c \
	$(CORE_DIR)/src/mpx_ws.c \
	$(CORE_DIR)/src/mpx_ts.c \
	$(CORE_DIR)/src/mpx_sock_hal.c \
	$(CORE_DIR)/src/mpx_console_io.c \
	$(CORE_DIR)/src/mpx_player.c \
	$(CORE_DIR)/src/mpx_stretch.c \
	$(CORE_DIR)/src/mpx_jpeg.c \
	$(MPX_APP_SRCS)

# Both libraries come with the podman image. ENABLE_TLS=0 or ENABLE_CODECS=0
# leaves one out.
XBOX_LIBS ?= /opt/xbox-libs
ENABLE_TLS ?= 1
ENABLE_CODECS ?= 1
ifeq ($(ENABLE_TLS),1)
CFLAGS += -DMPX_ENABLE_TLS -DMBEDTLS_USER_CONFIG_FILE=\"mbedtls_xbox_config.h\"
MPX_SRCS += $(CURDIR)/xbox_tls.c $(CORE_DIR)/src/mpx_tls_mbedtls.c
LDFLAGS += $(addprefix $(XBOX_LIBS)/lib/,mbedtls.lib mbedx509.lib mbedcrypto.lib)
endif
ifeq ($(ENABLE_CODECS),1)
CFLAGS += -DMPX_XBOX_CODECS
MPX_SRCS += $(CURDIR)/xbox_libm.c $(CURDIR)/../dreamcast/dreamcast_media.c
# FFmpeg's nasm objects carry no SafeSEH mark, which the Xbox kernel ignores.
LDFLAGS += -safeseh:no $(addprefix $(XBOX_LIBS)/lib/,avcodec.lib avutil.lib)
endif
# What a 733 MHz Pentium III decodes in time (README.md has the numbers), with
# room for 10 s of it. 4:3 fills the height, 16:9 uses 480x270.
CFLAGS += -DMPX_DC_VIDEO_MAX_W=480 -DMPX_DC_VIDEO_MAX_H=360 -DMPX_DC_VIDEO_KBPS=1000 \
	-DMPX_DC_VIDEO_FIFO_BYTES=1572864 -DMPX_DC_AUDIO_FIFO_BYTES=262144 -DMPX_DC_FIFO_UNITS=768
# Emulator runs against a TLS server with its own root (a PEM string literal).
ifneq ($(EXTRA_CA_HEADER),)
CFLAGS += -DMPX_XBOX_EXTRA_CA_HEADER=\"$(EXTRA_CA_HEADER)\"
endif

CFLAGS += -std=gnu11 -O2 -DNXDK \
	-I$(CORE_DIR)/include -I$(CURDIR) -I$(CURDIR)/../dreamcast -isystem $(XBOX_LIBS)/include

MPX_CFLAGS := -std=c11 -Wall -Wextra -Werror -pedantic -Wno-strict-prototypes -Wno-keyword-macro

# Optional live endpoints, e.g. make PLEX_SERVER_URL=http://192.168.1.10:32400
PLEX_ENDPOINTS := PLEX_SERVER_URL PLEX_AUTH_URL PLEX_SYNCPLAY_URL
CFLAGS += $(foreach var,$(PLEX_ENDPOINTS),$(if $($(var)),'-DMPX_$(var)="$($(var))"'))

ifneq ($(wildcard $(NXDK_DIR)/Makefile),)
include $(NXDK_DIR)/Makefile

# nxdk's own rule puts objects beside the shared sources, and does not notice
# a change of endpoints or options.
BUILD_DIR := $(CURDIR)/build
MPX_OBJS := $(addprefix $(BUILD_DIR)/,$(notdir $(MPX_SRCS:.c=.obj)))
vpath %.c $(sort $(dir $(MPX_SRCS)))
vpath %.cg $(CURDIR)
.PHONY: FORCE
$(BUILD_DIR)/flags: FORCE
	@mkdir -p $(@D)
	@printf '%s\n' $(foreach flag,$(CFLAGS),'$(flag)') | cmp -s - $@ || \
		printf '%s\n' $(foreach flag,$(CFLAGS),'$(flag)') > $@
$(MPX_OBJS): $(BUILD_DIR)/%.obj: %.c $(BUILD_DIR)/flags
	@echo "[ CC       ] $(@F)"
	$(VE) $(CC) $(NXDK_CFLAGS) $(CFLAGS) $(MPX_CFLAGS) -MD -MP -MT '$@' -MF '$(@:.obj=.d)' -c -o '$@' '$<'
$(BUILD_DIR)/%.inl: %.cg $(VP20COMPILER) $(FP20COMPILER) $(BUILD_DIR)/flags
	@echo "[ CG       ] $(@F)"
	$(VE) $(CGC) -profile $(if $(findstring .vs,$<),vp20,fp20) -o $@.tmp $< $(QUIET)
	$(VE) $(if $(findstring .vs,$<),$(VP20COMPILER),$(FP20COMPILER)) $@.tmp > $@
$(BUILD_DIR)/xbox_gpu.obj: $(BUILD_DIR)/quad.vs.inl $(BUILD_DIR)/quad.ps.inl
$(BUILD_DIR)/xbox_gpu.obj: CFLAGS += -I$(BUILD_DIR)
main.exe: $(MPX_OBJS)
-include $(MPX_OBJS:.obj=.d)
else
.PHONY: all podman-build
all:
	@echo "Set NXDK_DIR to your nxdk checkout or run: make -C apps/consoles/xbox podman-build"
	@exit 1
endif

PODMAN_OPTIONS := $(PLEX_ENDPOINTS) ENABLE_TLS ENABLE_CODECS EXTRA_CA_HEADER
podman-build:
	podman build -f $(CURDIR)/Containerfile -t multiplex-nxdk $(CURDIR)
	podman run --rm -v "$(ROOT_DIR):/workspace:Z" multiplex-nxdk make -C apps/consoles/xbox $(foreach var,$(PODMAN_OPTIONS),$(if $($(var)),'$(var)=$($(var))'))
