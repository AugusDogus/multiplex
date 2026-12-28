# Xbox 360 (libxenon + Xenos xe GPU + lwIP/Mbed TLS)
DEVKITXENON ?= /usr/local/xenon
CC := $(DEVKITXENON)/bin/xenon-gcc
OBJCOPY := $(DEVKITXENON)/bin/xenon-objcopy
STRIP := $(DEVKITXENON)/bin/xenon-strip

ROOT_DIR := $(abspath $(CURDIR)/../../..)
CORE_DIR := $(ROOT_DIR)/packages/mpx-core
include $(CORE_DIR)/sources.mk
BUILD_DIR := $(CURDIR)/build

# GCC 16.2 crashes when it vectorizes for this processor by itself.
CFLAGS := -std=c11 -Wall -Wextra -Werror -pedantic -O2 -g -D__XENON__ \
	-mcpu=cell -mtune=cell -m32 -fno-pic -mpowerpc64 -maltivec \
	-fno-tree-vectorize \
	-D_POSIX_TIMERS=200112L -D_POSIX_MONOTONIC_CLOCK=200112L \
	-I$(CORE_DIR)/include -I$(CURDIR) -I$(CURDIR)/sockets \
	-isystem $(DEVKITXENON)/usr/include

# Optional live endpoints, e.g. make PLEX_SERVER_URL=http://192.168.1.10:32400
PLEX_ENDPOINTS := PLEX_SERVER_URL PLEX_AUTH_URL PLEX_SYNCPLAY_URL
CFLAGS += $(foreach var,$(PLEX_ENDPOINTS),$(if $($(var)),'-DMPX_$(var)="$($(var))"'))
LDFLAGS := -L$(DEVKITXENON)/xenon/lib/32 -L$(DEVKITXENON)/usr/lib \
	-u read -u _start -u exc_base -n -T $(DEVKITXENON)/app.lds
LIBS := -lxenon -lm

SRCS := \
	$(CURDIR)/main.c \
	$(CURDIR)/xbox360_hal.c \
	$(CURDIR)/x360_sockets.c \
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
	$(MPX_APP_SRCS) \
	$(CORE_DIR)/src/mpx_fb_render.c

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
.PHONY: all clean podman-build $(BUILD_DIR)/multiplex.elf32

all: $(BUILD_DIR)/multiplex.elf32

# XeLL loads physical addresses, so the last step moves the 0x80000000 base off,
# as libxenon's own rules do.
$(BUILD_DIR)/multiplex.elf32: $(SRCS)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $(SRCS) $(LDFLAGS) $(LIBS) -o $(BUILD_DIR)/multiplex.elf
	$(OBJCOPY) -O elf32-powerpc --adjust-vma 0x80000000 $(BUILD_DIR)/multiplex.elf $@
	$(STRIP) $@

PODMAN_OPTIONS := $(PLEX_ENDPOINTS) ENABLE_TLS MBEDTLS_CFLAGS MBEDTLS_LIBS
podman-build:
	podman build -f $(CURDIR)/Containerfile -t multiplex-libxenon $(CURDIR)
	podman run --rm -v "$(ROOT_DIR):/workspace:Z" multiplex-libxenon make -C apps/consoles/xbox360 $(foreach var,$(PODMAN_OPTIONS),$(if $($(var)),'$(var)=$($(var))'))

clean:
	rm -rf $(BUILD_DIR)
