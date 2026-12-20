# Nintendo Switch (devkitA64 + libnx + deko3d + optional ffmpeg-nvtegra NVDEC)
DEVKITA64 ?= /opt/devkitpro/devkitA64
LIBNX ?= /opt/devkitpro/libnx
CC := $(DEVKITA64)/bin/aarch64-none-elf-gcc
ELF2NRO := /opt/devkitpro/tools/bin/elf2nro

ROOT_DIR := $(abspath $(CURDIR)/../../..)
CORE_DIR := $(ROOT_DIR)/packages/mpx-core
BUILD_DIR := $(CURDIR)/build

CFLAGS := -std=c11 -Wall -Wextra -Werror -pedantic -O2 -g \
	-D__SWITCH__ -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE \
	-I$(CORE_DIR)/include -I$(CURDIR) -I$(LIBNX)/include -I/opt/devkitpro/portlibs/switch/include

# Optional live endpoints, e.g. make PLEX_SERVER_URL=http://192.168.1.10:32400
PLEX_ENDPOINTS := PLEX_SERVER_URL PLEX_AUTH_URL PLEX_SYNCPLAY_URL
CFLAGS += $(foreach var,$(PLEX_ENDPOINTS),$(if $($(var)),'-DMPX_$(var)="$($(var))"'))
LDFLAGS := -specs=$(LIBNX)/switch.specs -march=armv8-a+crc+crypto -mtune=cortex-a57 -fPIE \
	-L$(LIBNX)/lib -L/opt/devkitpro/portlibs/switch/lib
LIBS := -ldeko3d -lnx -lm

SRCS := \
	$(CURDIR)/main.c \
	$(CURDIR)/switch_hal.c \
	$(CORE_DIR)/src/mpx_syncplay.c \
	$(CORE_DIR)/src/mpx_social.c \
	$(CORE_DIR)/src/mpx_drawlist.c \
	$(CORE_DIR)/src/mpx_http.c \
	$(CORE_DIR)/src/mpx_hls.c \
	$(CORE_DIR)/src/mpx_ws.c \
	$(CORE_DIR)/src/mpx_ts.c \
	$(CORE_DIR)/src/mpx_sock_hal.c \
	$(CORE_DIR)/src/mpx_console_io.c \
	$(CORE_DIR)/src/mpx_player.c \
	$(CORE_DIR)/src/mpx_plex.c \
	$(CORE_DIR)/src/mpx_app.c

# Optional Mbed TLS for https:// and wss://: make ENABLE_TLS=1. Point
# MBEDTLS_CFLAGS / MBEDTLS_LIBS at a target build of Mbed TLS (3.6 or 4.x).
MBEDTLS_CFLAGS ?=
MBEDTLS_LIBS ?= -lmbedtls -lmbedx509 -lmbedcrypto
ifeq ($(ENABLE_TLS),1)
CFLAGS += -DMPX_ENABLE_TLS $(MBEDTLS_CFLAGS)
SRCS += $(CORE_DIR)/src/mpx_tls_mbedtls.c
LIBS += $(MBEDTLS_LIBS)
endif

.PHONY: all clean podman-build

all: $(BUILD_DIR)/multiplex-switch.nro

$(BUILD_DIR)/multiplex-switch.elf: $(SRCS)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $(SRCS) $(LDFLAGS) $(LIBS) -o $@

$(BUILD_DIR)/multiplex-switch.nro: $(BUILD_DIR)/multiplex-switch.elf
	$(ELF2NRO) $< $@

podman-build:
	podman build -f $(CURDIR)/Containerfile -t multiplex-devkita64 $(ROOT_DIR)
	podman run --rm -v "$(ROOT_DIR):/workspace:Z" multiplex-devkita64 make -C apps/consoles/switch

clean:
	rm -rf $(BUILD_DIR)
