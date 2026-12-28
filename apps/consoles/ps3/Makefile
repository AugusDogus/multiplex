# PlayStation 3 (PSL1GHT + RSX libgcm + sys_net/Mbed TLS)
PS3DEV ?= /usr/local/ps3dev
PSL1GHT ?= $(PS3DEV)/psl1ght
CC := $(PS3DEV)/ppu/bin/powerpc64-ps3-elf-gcc

ROOT_DIR := $(abspath $(CURDIR)/../../..)
CORE_DIR := $(ROOT_DIR)/packages/mpx-core
include $(CORE_DIR)/sources.mk
BUILD_DIR := $(CURDIR)/build

# __PS3__ selects the lv2 socket backend in mpx_sock_hal.c; PSL1GHT headers use GNU asm.
CFLAGS := -std=gnu11 -Wall -Wextra -Werror -pedantic -O2 -g -D__PSL1GHT__ -D__PS3__ \
	-I$(CORE_DIR)/include -I$(CURDIR) -isystem $(PSL1GHT)/ppu/include

# Optional live endpoints, e.g. make PLEX_SERVER_URL=http://192.168.1.10:32400
PLEX_ENDPOINTS := PLEX_SERVER_URL PLEX_AUTH_URL PLEX_SYNCPLAY_URL
CFLAGS += $(foreach var,$(PLEX_ENDPOINTS),$(if $($(var)),'-DMPX_$(var)="$($(var))"'))
LDFLAGS := -L$(PSL1GHT)/ppu/lib
LIBS := -lrsx -lgcm_sys -lnet -lsysmodule -lio -laudio -lsysutil -lm

SRCS := \
	$(CURDIR)/main.c \
	$(CURDIR)/ps3_hal.c \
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
PS3_LIBS ?= /opt/ps3-libs
# https:// and wss://. Signing in to plex.tv needs it.
ENABLE_TLS ?= 1
MBEDTLS_CFLAGS ?= -isystem $(PS3_LIBS)/include '-DMBEDTLS_USER_CONFIG_FILE="mbedtls_ps3_config.h"'
MBEDTLS_LIBS ?= -L$(PS3_LIBS)/lib -lmbedtls -lmbedx509 -lmbedcrypto
ifeq ($(ENABLE_TLS),1)
CFLAGS += -DMPX_ENABLE_TLS $(MBEDTLS_CFLAGS)
SRCS += $(CORE_DIR)/src/mpx_tls_mbedtls.c $(CURDIR)/../shared/mpx_console_tls.c
LIBS := $(MBEDTLS_LIBS) $(LIBS)
endif

# H.264, MPEG-2 and AAC. Without it a title plays as an empty screen.
ENABLE_CODECS ?= 1
ifeq ($(ENABLE_CODECS),1)
CFLAGS += -DMPX_ENABLE_CODECS \
	-isystem $(PS3_LIBS)/include
SRCS += $(CURDIR)/../shared/mpx_console_codec.c
LIBS := -L$(PS3_LIBS)/lib -lavcodec -lavutil $(LIBS)
endif

# For a console of your own. MPX_LOG=1 adds decoder numbers and keeps the log in
# a file (README.md).
ifeq ($(MPX_LOG),1)
MPX_LOG_MEDIA := 1
CFLAGS += -DMPX_LOG
endif

# Unattended emulator runs: log what is decoded once a second.
ifeq ($(MPX_LOG_MEDIA),1)
CFLAGS += -DMPX_LOG_MEDIA
endif

# Always built: a change of endpoints, options or headers has no newer source.
.PHONY: all package clean podman-build $(BUILD_DIR)/multiplex.elf

all: $(BUILD_DIR)/multiplex.elf

$(BUILD_DIR)/multiplex.elf: $(SRCS)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $(SRCS) $(LDFLAGS) $(LIBS) -o $@
	$(PS3DEV)/bin/sprxlinker $@

# What a console installs. Emulators run the ELF.
package: $(BUILD_DIR)/multiplex.pkg
CONTENT_ID := UP0001-MPLX00001_00-MULTIPLEX0000000
$(BUILD_DIR)/multiplex.pkg: $(BUILD_DIR)/multiplex.elf $(CURDIR)/ICON0.PNG
	@mkdir -p $(BUILD_DIR)/pkg/USRDIR
	cp $(CURDIR)/ICON0.PNG $(BUILD_DIR)/pkg/
	$(PS3DEV)/ppu/bin/powerpc64-ps3-elf-strip $< -o $(BUILD_DIR)/stripped.elf
	$(PS3DEV)/bin/make_self_npdrm $(BUILD_DIR)/stripped.elf $(BUILD_DIR)/pkg/USRDIR/EBOOT.BIN $(CONTENT_ID) >/dev/null
	$(PS3DEV)/bin/sfo.py --title Multiplex --appid MPLX00001 -f $(PS3DEV)/bin/sfo.xml $(BUILD_DIR)/pkg/PARAM.SFO
	$(PS3DEV)/bin/pkg.py --contentid $(CONTENT_ID) $(BUILD_DIR)/pkg/ $@ >/dev/null
	$(PS3DEV)/bin/package_finalize $@ >/dev/null

PODMAN_OPTIONS := $(PLEX_ENDPOINTS) ENABLE_TLS ENABLE_CODECS MPX_LOG_MEDIA MPX_LOG
podman-build:
	podman build -f $(CURDIR)/Containerfile -t multiplex-ps3dev $(CURDIR)
	podman run --rm -v "$(ROOT_DIR):/workspace:Z" multiplex-ps3dev make -C apps/consoles/ps3 package $(foreach var,$(PODMAN_OPTIONS),$(if $($(var)),'$(var)=$($(var))'))

clean:
	rm -rf $(BUILD_DIR)
