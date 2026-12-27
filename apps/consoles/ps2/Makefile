# PlayStation 2 (EE + GS Direct DMA/GIF + Hardware IPU + ps2ip/Mbed TLS)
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
LIBS := -lgskit_toolkit -lgskit -ldmakit -laudsrv -lpad -lpatches \
	-lps2ip -lnetman -ldma -lgraph -lm

# The sound and network drivers are not in the boot ROM: embed them and load
# them from EE RAM.
IRX_C := $(addprefix $(BUILD_DIR)/,$(addsuffix _irx.c,audsrv ps2dev9 netman smap))

SRCS := \
	$(CURDIR)/main.c \
	$(CURDIR)/ps2_hal.c \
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
	$(CORE_DIR)/src/mpx_jpeg.c \
	$(MPX_APP_SRCS)

# Optional Mbed TLS for https:// and wss://: make ENABLE_TLS=1. Point
# MBEDTLS_CFLAGS / MBEDTLS_LIBS at a target build of Mbed TLS (3.6 or 4.x).
MBEDTLS_CFLAGS ?=
MBEDTLS_LIBS ?= -lmbedtls -lmbedx509 -lmbedcrypto
ifeq ($(ENABLE_TLS),1)
CFLAGS += -DMPX_ENABLE_TLS $(MBEDTLS_CFLAGS)
SRCS += $(CORE_DIR)/src/mpx_tls_mbedtls.c
LIBS += $(MBEDTLS_LIBS)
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

PODMAN_OPTIONS := $(PLEX_ENDPOINTS) ENABLE_TLS MBEDTLS_CFLAGS MBEDTLS_LIBS
podman-build:
	podman build -f $(CURDIR)/Containerfile -t multiplex-ps2dev $(ROOT_DIR)
	podman run --rm -v "$(ROOT_DIR):/workspace:Z" multiplex-ps2dev make -C apps/consoles/ps2 $(foreach var,$(PODMAN_OPTIONS),$(if $($(var)),'$(var)=$($(var))'))

clean:
	rm -rf $(BUILD_DIR)
