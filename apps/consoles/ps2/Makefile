# PlayStation 2 (EE + GS through gsKit + ps2ip + Mbed TLS + FFmpeg)
PS2SDK ?= /usr/local/ps2dev/ps2sdk
GSKIT ?= /usr/local/ps2dev/gsKit
EE_CC ?= mips64r5900el-ps2-elf-gcc
BIN2C ?= $(PS2SDK)/bin/bin2c

ROOT_DIR := $(abspath $(CURDIR)/../../..)
CORE_DIR := $(ROOT_DIR)/packages/mpx-core
include $(CORE_DIR)/sources.mk
BUILD_DIR := $(CURDIR)/build

CFLAGS := -std=c11 -Wall -Wextra -Werror -pedantic -O2 -g -D_EE \
	-I$(CORE_DIR)/include -I$(CURDIR) \
	-isystem $(GSKIT)/include \
	-isystem $(PS2SDK)/ee/include -isystem $(PS2SDK)/common/include

# Optional live endpoints, e.g. make PLEX_SERVER_URL=http://192.168.1.10:32400
PLEX_ENDPOINTS := PLEX_SERVER_URL PLEX_AUTH_URL PLEX_SYNCPLAY_URL
CFLAGS += $(foreach var,$(PLEX_ENDPOINTS),$(if $($(var)),'-DMPX_$(var)="$($(var))"'))

LDFLAGS := -L$(GSKIT)/lib -L$(PS2SDK)/ee/lib -T$(PS2SDK)/ee/startup/linkfile
# gsKit (toolkit -> core -> dmaKit), IOP RPC clients, then ps2sdk base libs.
LIBS := -lgskit_toolkit -lgskit -ldmakit -laudsrv -lpad -lmc -lpatches \
	-lps2ip -lnetman -ldma -lgraph -lm

# The sound and network drivers are not in the boot ROM: embed them and load
# them from EE RAM.
IRX_C := $(addprefix $(BUILD_DIR)/,$(addsuffix _irx.c,audsrv ps2dev9 netman smap))

SRCS := \
	$(CURDIR)/main.c \
	$(CURDIR)/ps2_hal.c \
	$(CURDIR)/ps2_gs.c \
	$(CURDIR)/../dreamcast/dreamcast_pvr.c \
	$(CURDIR)/ps2_card.c \
	$(CURDIR)/ps2_card_io.c \
	$(IRX_C) \
	$(CORE_DIR)/src/mpx_fb_render.c \
	$(CORE_DIR)/src/mpx_syncplay.c \
	$(CORE_DIR)/src/mpx_drawlist.c \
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
PS2_LIBS ?= /opt/ps2-libs
# https:// and wss://. Signing in to plex.tv needs it.
ENABLE_TLS ?= 1
MBEDTLS_CFLAGS ?= -isystem $(PS2_LIBS)/include '-DMBEDTLS_USER_CONFIG_FILE="mbedtls_ps2_config.h"'
MBEDTLS_LIBS ?= -L$(PS2_LIBS)/lib -lmbedtls -lmbedx509 -lmbedcrypto
ifeq ($(ENABLE_TLS),1)
CFLAGS += -DMPX_ENABLE_TLS $(MBEDTLS_CFLAGS)
SRCS += $(CORE_DIR)/src/mpx_tls_mbedtls.c $(CURDIR)/../shared/mpx_console_tls.c
LIBS := $(MBEDTLS_LIBS) $(LIBS)
endif

# H.264, MPEG-2 and AAC. Without it a title plays as an empty screen.
ENABLE_CODECS ?= 1
ifeq ($(ENABLE_CODECS),1)
# The largest picture that leaves time for sound, the network and drawing. A film
# of 24 pictures a second allows 41.7 ms for each. One that is mostly action, as
# x264's veryfast preset makes it, takes 17 ms at 256x144 and 28 ms at 320x180 in
# PCSX2, which has no cache misses, and by the estimate of ../host-sim/estimate
# 22 and 37 ms with them. In 4:3, 256x192 takes 27 ms and 320x240 takes 44.
CFLAGS += -DMPX_ENABLE_CODECS -DMPX_CODEC_MAX_W=256 -DMPX_CODEC_MAX_H=192 \
	-DMPX_CODEC_KBPS=300 -DMPX_CODEC_FAST=1 -DMPX_CODEC_FIFO_UNITS=1024 \
	'-DMPX_CODEC_VIDEO_FIFO_BYTES=(1536 * 1024)' \
	'-DMPX_CODEC_AUDIO_FIFO_BYTES=(384 * 1024)' -isystem $(PS2_LIBS)/include
SRCS += $(CURDIR)/../shared/mpx_console_codec.c $(CURDIR)/ps2_atomic.c
LIBS := -L$(PS2_LIBS)/lib -lavcodec -lavutil $(LIBS)
endif

# For a console of your own. MPX_LOG=1 adds decoder numbers and sends the log to
# the local network (README.md).
ifeq ($(MPX_LOG),1)
MPX_LOG_MEDIA := 1
CFLAGS += -DMPX_LOG
endif

# Unattended emulator runs: log what is decoded once a second.
ifeq ($(MPX_LOG_MEDIA),1)
CFLAGS += -DMPX_LOG_MEDIA
endif

# Always built: a change of endpoints, options or headers has no newer source.
.PHONY: all clean podman-build $(BUILD_DIR)/multiplex.elf

all: $(BUILD_DIR)/multiplex.elf

$(BUILD_DIR)/%_irx.c: $(PS2SDK)/iop/irx/%.irx
	@mkdir -p $(BUILD_DIR)
	$(BIN2C) $< $@ $*_irx

$(BUILD_DIR)/multiplex.elf: $(SRCS) $(CURDIR)/ps2_hal.h
	@mkdir -p $(BUILD_DIR)
	$(EE_CC) $(CFLAGS) $(SRCS) $(LDFLAGS) $(LIBS) -o $@

PODMAN_OPTIONS := $(PLEX_ENDPOINTS) ENABLE_TLS ENABLE_CODECS MPX_LOG_MEDIA MPX_LOG
podman-build:
	podman build -f $(CURDIR)/Containerfile -t multiplex-ps2dev $(CURDIR)
	podman run --rm -v "$(ROOT_DIR):/workspace:Z" multiplex-ps2dev make -C apps/consoles/ps2 $(foreach var,$(PODMAN_OPTIONS),$(if $($(var)),'$(var)=$($(var))'))

clean:
	rm -rf $(BUILD_DIR)
