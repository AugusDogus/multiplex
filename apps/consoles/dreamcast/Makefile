# Sega Dreamcast (SH-4 + PowerVR2 + AICA, KallistiOS). Needs environ.sh sourced;
# podman-build provides it.
ROOT_DIR := $(abspath $(CURDIR)/../../..)
CORE_DIR := $(ROOT_DIR)/packages/mpx-core
BUILD_DIR ?= $(CURDIR)/build
CONTAINER := podman run --rm -v "$(ROOT_DIR):/workspace:Z" multiplex-kos

# KOS headers are not pedantic-clean: demote them to system headers.
KOS_SYSTEM := $(patsubst -I%,-isystem %,$(filter -I%,$(KOS_INC_PATHS)))
CFLAGS := -std=c11 -Wall -Wextra -Werror -pedantic -O2 -g \
	-I$(CORE_DIR)/include -I$(CURDIR) $(KOS_SYSTEM)

# Optional live endpoints, e.g. make PLEX_SERVER_URL=http://192.168.1.10:32400
PLEX_ENDPOINTS := PLEX_SERVER_URL PLEX_AUTH_URL PLEX_SYNCPLAY_URL
CFLAGS += $(foreach var,$(PLEX_ENDPOINTS),$(if $($(var)),'-DMPX_$(var)="$($(var))"'))

SRCS := \
	$(CURDIR)/main.c \
	$(CURDIR)/dreamcast_hal.c \
	$(CURDIR)/dreamcast_pvr.c \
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
	$(CORE_DIR)/src/mpx_plex.c \
	$(CORE_DIR)/src/mpx_jpeg.c \
	$(CORE_DIR)/src/mpx_app.c

# Optional Mbed TLS for https:// and wss://: make ENABLE_TLS=1. Point
# MBEDTLS_CFLAGS / MBEDTLS_LIBS at an SH-4 build of Mbed TLS (3.6 or 4.x).
MBEDTLS_CFLAGS ?=
MBEDTLS_LIBS ?= -lmbedtls -lmbedx509 -lmbedcrypto
ifeq ($(ENABLE_TLS),1)
CFLAGS += -DMPX_ENABLE_TLS $(MBEDTLS_CFLAGS)
SRCS += $(CORE_DIR)/src/mpx_tls_mbedtls.c
LIBS += $(MBEDTLS_LIBS)
endif

OBJS := $(patsubst %.c,$(BUILD_DIR)/%.o,$(notdir $(SRCS)))
vpath %.c $(CURDIR) $(CORE_DIR)/src

.PHONY: all clean image podman-build smoke

all: $(BUILD_DIR)/multiplex.elf

$(BUILD_DIR)/multiplex.elf: $(OBJS) $(wildcard $(KOS_BASE)/lib/$(KOS_ARCH)/libkallisti.a)
	kos-cc $(OBJS) $(LIBS) -lm -o $@
	$(KOS_SIZE) $@

$(BUILD_DIR)/%.o: %.c $(CURDIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	kos-cc $(CFLAGS) -MMD -c $< -o $@

-include $(OBJS:.o=.d)

image:
	podman build -f $(CURDIR)/Containerfile -t multiplex-kos $(CURDIR)

podman-build: image
	$(CONTAINER) make -j$(shell nproc) -C apps/consoles/dreamcast $(foreach var,$(PLEX_ENDPOINTS),$(if $($(var)),'$(var)=$($(var))'))

# Boots the ELF in Flycast on a private Xvfb inside the container.
smoke:
	sh $(CURDIR)/scripts/smoke-flycast-headless.sh

clean:
	rm -rf $(BUILD_DIR)
