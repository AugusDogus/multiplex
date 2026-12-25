# Original Xbox (NV2A pbkit + Mbed TLS 3.6.7 SSE + nxdk lwIP)
XBE_TITLE = Multiplex
GEN_XISO = $(XBE_TITLE).iso
NXDK_DIR ?= /opt/nxdk
NXDK_NET = y
LDFLAGS += -stack:1048576

ROOT_DIR := $(abspath $(CURDIR)/../../..)
CORE_DIR := $(ROOT_DIR)/packages/mpx-core
include $(CORE_DIR)/sources.mk

SRCS := \
	$(CURDIR)/main.c \
	$(CURDIR)/xbox_hal.c \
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
# MBEDTLS_CFLAGS / MBEDTLS_LIBS at an nxdk build of Mbed TLS (lld-link takes
# the .lib paths), configured by mbedtls_xbox_config.h.
MBEDTLS_CFLAGS ?=
MBEDTLS_LIBS ?=
ifeq ($(ENABLE_TLS),1)
CFLAGS += -DMPX_ENABLE_TLS $(MBEDTLS_CFLAGS)
SRCS += $(CORE_DIR)/src/mpx_tls_mbedtls.c
LDFLAGS += $(MBEDTLS_LIBS)
endif

CFLAGS += -std=gnu11 -O2 -DNXDK \
	-DMBEDTLS_USER_CONFIG_FILE=\"mbedtls_xbox_config.h\" \
	-I$(CORE_DIR)/include -I$(CURDIR)

MPX_OBJS := $(patsubst %.c,%.obj,$(SRCS))
$(MPX_OBJS): CFLAGS += -std=c11 -Wall -Wextra -Werror -pedantic -Wno-strict-prototypes -Wno-keyword-macro

# Optional live endpoints, e.g. make PLEX_SERVER_URL=http://192.168.1.10:32400
PLEX_ENDPOINTS := PLEX_SERVER_URL PLEX_AUTH_URL PLEX_SYNCPLAY_URL
CFLAGS += $(foreach var,$(PLEX_ENDPOINTS),$(if $($(var)),'-DMPX_$(var)="$($(var))"'))

ifneq ($(wildcard $(NXDK_DIR)/Makefile),)
include $(NXDK_DIR)/Makefile
else
.PHONY: all podman-build
all:
	@echo "Set NXDK_DIR to your nxdk checkout or run: make -C apps/consoles/xbox podman-build"
	@exit 1
endif

PODMAN_OPTIONS := $(PLEX_ENDPOINTS) ENABLE_TLS MBEDTLS_CFLAGS MBEDTLS_LIBS
podman-build:
	podman build -f $(CURDIR)/Containerfile -t multiplex-nxdk $(ROOT_DIR)
	podman run --rm -v "$(ROOT_DIR):/workspace:Z" multiplex-nxdk make -C apps/consoles/xbox $(foreach var,$(PODMAN_OPTIONS),$(if $($(var)),'$(var)=$($(var))'))
