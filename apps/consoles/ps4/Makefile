# PlayStation 4 (OpenOrbis Toolchain + libSceVideoOut + FFmpeg + Mbed TLS)
OO_PS4_TOOLCHAIN ?= /opt/OpenOrbis/PS4Toolchain
CC := clang
LD := ld.lld

ROOT_DIR := $(abspath $(CURDIR)/../../..)
CORE_DIR := $(ROOT_DIR)/packages/mpx-core
include $(CORE_DIR)/sources.mk
BUILD_DIR := $(CURDIR)/build

CFLAGS := --target=x86_64-pc-freebsd12-elf -march=btver2 -std=c11 -Wall -Wextra -Werror -pedantic -O2 -fPIC \
	-D__ORBIS__ -I$(CORE_DIR)/include -I$(CURDIR) -isystem $(OO_PS4_TOOLCHAIN)/include

# Optional live endpoints, e.g. make PLEX_SERVER_URL=http://192.168.1.10:32400
PLEX_ENDPOINTS := PLEX_SERVER_URL PLEX_AUTH_URL PLEX_SYNCPLAY_URL
CFLAGS += $(foreach var,$(PLEX_ENDPOINTS),$(if $($(var)),'-DMPX_$(var)="$($(var))"'))
LDFLAGS := -m elf_x86_64 -pie --script $(OO_PS4_TOOLCHAIN)/link.x --eh-frame-hdr \
	-L$(OO_PS4_TOOLCHAIN)/lib -lc -lkernel -lSceVideoOut -lScePad -lSceAudioOut -lSceUserService -lSceSystemService -lSceNet -lSceRandom

SRCS := \
	$(CURDIR)/main.c \
	$(CURDIR)/ps4_hal.c \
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

# Mbed TLS and FFmpeg for this target, as the Containerfile builds them.
PS4_LIBS ?= /opt/ps4-libs
# https:// and wss://. Signing in to plex.tv needs it.
ENABLE_TLS ?= 1
MBEDTLS_CFLAGS ?= -isystem $(PS4_LIBS)/include '-DMBEDTLS_USER_CONFIG_FILE="mbedtls_ps4_config.h"'
MBEDTLS_LIBS ?= -L$(PS4_LIBS)/lib -lmbedtls -lmbedx509 -lmbedcrypto
ifeq ($(ENABLE_TLS),1)
CFLAGS += -DMPX_ENABLE_TLS $(MBEDTLS_CFLAGS)
SRCS += $(CORE_DIR)/src/mpx_tls_mbedtls.c $(CURDIR)/../shared/mpx_console_tls.c
LDFLAGS += $(MBEDTLS_LIBS)
endif

# H.264, MPEG-2 and AAC. Without it a title plays as an empty screen.
ENABLE_CODECS ?= 1
ifeq ($(ENABLE_CODECS),1)
CFLAGS += -DMPX_ENABLE_CODECS -DMPX_CODEC_MAX_W=1920 -DMPX_CODEC_MAX_H=1080 \
	'-DMPX_CODEC_VIDEO_FIFO_BYTES=(32 * 1024 * 1024)' -isystem $(PS4_LIBS)/include
SRCS += $(CURDIR)/../shared/mpx_console_codec.c
LDFLAGS += -L$(PS4_LIBS)/lib -lavcodec -lavutil
endif

# For a console of your own. MPX_LOG=1 adds decoder numbers and keeps the log in
# a file (README.md).
ifeq ($(MPX_LOG),1)
MPX_LOG_MEDIA := 1
CFLAGS += -DMPX_LOG
LDFLAGS += --wrap=printf --wrap=puts --wrap=putchar
endif

# Unattended emulator runs: log what is decoded once a second.
ifeq ($(MPX_LOG_MEDIA),1)
CFLAGS += -DMPX_LOG_MEDIA
endif

OBJS := $(addprefix $(BUILD_DIR)/,$(addsuffix .o,$(basename $(notdir $(SRCS)))))

# Always built: a change of endpoints, options or headers has no newer source.
.PHONY: all package clean podman-build FORCE

all: $(BUILD_DIR)/eboot.bin

$(BUILD_DIR)/%.o: $(CURDIR)/%.c FORCE
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(CURDIR)/../shared/%.c FORCE
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(CORE_DIR)/src/%.c FORCE
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/multiplex.elf: $(OBJS)
	$(LD) $(OO_PS4_TOOLCHAIN)/lib/crt1.o $(OBJS) $(LDFLAGS) -o $@

$(BUILD_DIR)/eboot.bin: $(BUILD_DIR)/multiplex.elf
	$(OO_PS4_TOOLCHAIN)/bin/linux/create-fself -in=$< -out=$(BUILD_DIR)/eboot.oelf --eboot=$@ --paid 0x3800000000000011

# What a console installs. Emulators run eboot.bin. The three modules are
# OpenOrbis's own, which every program of its toolchain comes with.
package: $(BUILD_DIR)/multiplex.pkg
CONTENT_ID := IV0000-MPLX00001_00-MULTIPLEX0000000
PKG_DIR := $(BUILD_DIR)/pkg
OO_SAMPLE := $(OO_PS4_TOOLCHAIN)/samples/hello_world
PKG_TOOL := DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 $(OO_PS4_TOOLCHAIN)/bin/linux/PkgTool.Core
SFO := $(PKG_DIR)/sce_sys/param.sfo
SFO_NUMBER = $(PKG_TOOL) sfo_setentry $(SFO) $(1) --type Integer --maxsize 4 --value $(2)
SFO_TEXT = $(PKG_TOOL) sfo_setentry $(SFO) $(1) --type Utf8 --maxsize $(2) --value $(3)
$(BUILD_DIR)/multiplex.pkg: $(BUILD_DIR)/eboot.bin $(CURDIR)/icon0.png
	@mkdir -p $(PKG_DIR)/sce_sys/about $(PKG_DIR)/sce_module
	cp $< $(PKG_DIR)/
	cp $(CURDIR)/icon0.png $(PKG_DIR)/sce_sys/
	cp $(OO_SAMPLE)/sce_sys/about/right.sprx $(PKG_DIR)/sce_sys/about/
	cp $(OO_SAMPLE)/sce_module/libc.prx $(OO_SAMPLE)/sce_module/libSceFios2.prx $(PKG_DIR)/sce_module/
	$(PKG_TOOL) sfo_new $(SFO)
	$(call SFO_NUMBER,APP_TYPE,1)
	$(call SFO_TEXT,APP_VER,8,01.00)
	$(call SFO_NUMBER,ATTRIBUTE,0)
	$(call SFO_TEXT,CATEGORY,4,gd)
	$(call SFO_TEXT,CONTENT_ID,48,$(CONTENT_ID))
	$(call SFO_NUMBER,DOWNLOAD_DATA_SIZE,0)
	$(call SFO_NUMBER,SYSTEM_VER,0)
	$(call SFO_TEXT,TITLE,128,Multiplex)
	$(call SFO_TEXT,TITLE_ID,12,MPLX00001)
	$(call SFO_TEXT,VERSION,8,01.00)
	cd $(PKG_DIR) && $(OO_PS4_TOOLCHAIN)/bin/linux/create-gp4 -out multiplex.gp4 --content-id=$(CONTENT_ID) \
		--files "eboot.bin sce_sys/about/right.sprx sce_sys/param.sfo sce_sys/icon0.png sce_module/libc.prx sce_module/libSceFios2.prx"
	cd $(PKG_DIR) && $(PKG_TOOL) pkg_build multiplex.gp4 .
	mv $(PKG_DIR)/$(CONTENT_ID).pkg $@

PODMAN_OPTIONS := $(PLEX_ENDPOINTS) ENABLE_TLS ENABLE_CODECS MPX_LOG_MEDIA MPX_LOG
podman-build:
	podman build -f $(CURDIR)/Containerfile -t multiplex-openorbis $(CURDIR)
	podman run --rm -v "$(ROOT_DIR):/workspace:Z" multiplex-openorbis make -j4 -C apps/consoles/ps4 package $(foreach var,$(PODMAN_OPTIONS),$(if $($(var)),'$(var)=$($(var))'))

clean:
	rm -rf $(BUILD_DIR)
