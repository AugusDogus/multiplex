# PlayStation 5 (ps5-payload-dev/sdk + FreeBSD POSIX + libSceVideodec2)
PS5_PAYLOAD_SDK ?= /opt/ps5-payload-sdk
CC := $(PS5_PAYLOAD_SDK)/bin/prospero-clang

ROOT_DIR := $(abspath $(CURDIR)/../../..)
CORE_DIR := $(ROOT_DIR)/packages/mpx-core
include $(CORE_DIR)/sources.mk
BUILD_DIR := $(CURDIR)/build

CFLAGS := -std=c11 -Wall -Wextra -Werror -pedantic -O2 -g -D__PROSPERO__ \
	-I$(CORE_DIR)/include -I$(CURDIR)

# Optional live endpoints, e.g. make PLEX_SERVER_URL=http://192.168.1.10:32400
PLEX_ENDPOINTS := PLEX_SERVER_URL PLEX_AUTH_URL PLEX_SYNCPLAY_URL
CFLAGS += $(foreach var,$(PLEX_ENDPOINTS),$(if $($(var)),'-DMPX_$(var)="$($(var))"'))
LIBS := -lSceVideoOut -lScePad -lSceAudioOut -lSceUserService

SRCS := \
	$(CURDIR)/main.c \
	$(CURDIR)/ps5_hal.c \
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

$(BUILD_DIR)/multiplex.elf: $(SRCS)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $(SRCS) $(LIBS) -o $@

PODMAN_OPTIONS := $(PLEX_ENDPOINTS) ENABLE_TLS MBEDTLS_CFLAGS MBEDTLS_LIBS
podman-build:
	podman build -f $(CURDIR)/Containerfile -t multiplex-ps5sdk $(ROOT_DIR)
	podman run --rm -v "$(ROOT_DIR):/workspace:Z" multiplex-ps5sdk make -C apps/consoles/ps5 $(foreach var,$(PODMAN_OPTIONS),$(if $($(var)),'$(var)=$($(var))'))

clean:
	rm -rf $(BUILD_DIR)
