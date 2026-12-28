# Nintendo Switch (devkitA64 + libnx + devkitPro's Mbed TLS + LGPL FFmpeg)
DEVKITA64 ?= /opt/devkitpro/devkitA64
LIBNX ?= /opt/devkitpro/libnx
CC := $(DEVKITA64)/bin/aarch64-none-elf-gcc
ELF2NRO := /opt/devkitpro/tools/bin/elf2nro
NACPTOOL := /opt/devkitpro/tools/bin/nacptool

ROOT_DIR := $(abspath $(CURDIR)/../../..)
CORE_DIR := $(ROOT_DIR)/packages/mpx-core
include $(CORE_DIR)/sources.mk
BUILD_DIR := $(CURDIR)/build

CFLAGS := -std=c11 -Wall -Wextra -Werror -pedantic -O2 -g \
	-D__SWITCH__ -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE \
	-I$(CORE_DIR)/include -I$(CURDIR) -isystem $(LIBNX)/include -isystem /opt/devkitpro/portlibs/switch/include

# Optional live endpoints, e.g. make PLEX_SERVER_URL=http://192.168.1.10:32400
PLEX_ENDPOINTS := PLEX_SERVER_URL PLEX_AUTH_URL PLEX_SYNCPLAY_URL
CFLAGS += $(foreach var,$(PLEX_ENDPOINTS),$(if $($(var)),'-DMPX_$(var)="$($(var))"'))
LDFLAGS := -specs=$(LIBNX)/switch.specs -march=armv8-a+crc+crypto -mtune=cortex-a57 -fPIE \
	-L$(LIBNX)/lib -L/opt/devkitpro/portlibs/switch/lib
LIBS :=

SRCS := \
	$(CURDIR)/main.c \
	$(CURDIR)/switch_hal.c \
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

# https:// and wss://, which signing in at plex.tv needs. ENABLE_TLS=0 leaves
# Mbed TLS out.
ENABLE_TLS ?= 1
MBEDTLS_CFLAGS ?=
MBEDTLS_LIBS ?= -lmbedtls -lmbedx509 -lmbedcrypto
ifeq ($(ENABLE_TLS),1)
CFLAGS += -DMPX_ENABLE_TLS $(MBEDTLS_CFLAGS)
SRCS += $(CORE_DIR)/src/mpx_tls_mbedtls.c
$(BUILD_DIR)/mpx_tls_mbedtls.o: CFLAGS += -include $(CURDIR)/switch_tls_compat.h
LIBS += $(MBEDTLS_LIBS)
endif

# Video and sound, with the FFmpeg the Containerfile builds. ENABLE_CODECS=0
# leaves it out.
ENABLE_CODECS ?= 1
ifeq ($(ENABLE_CODECS),1)
SWITCH_LIBS ?= /opt/switch-libs
CFLAGS += -DMPX_ENABLE_CODECS -DMPX_CODEC_THREADS=3 -isystem $(SWITCH_LIBS)/include
# FFmpeg's threads all start on the main thread's core. switch_hal.c moves them.
LDFLAGS += -Wl,--wrap=threadCreate
SRCS += $(CURDIR)/../shared/mpx_console_codec.c
LIBS += -L$(SWITCH_LIBS)/lib -lavcodec -lavutil
endif

LIBS += -lnx -lm

OBJS := $(addprefix $(BUILD_DIR)/,$(notdir $(SRCS:.c=.o)))
vpath %.c $(sort $(dir $(SRCS)))

# Always built: a change of endpoints, options or headers has no newer source.
.PHONY: all clean podman-build FORCE

all: $(BUILD_DIR)/multiplex.nro

$(BUILD_DIR)/%.o: %.c FORCE
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/multiplex.elf: $(OBJS)
	$(CC) $(OBJS) $(LDFLAGS) $(LIBS) -o $@

# The name, version and picture the Homebrew Menu shows.
$(BUILD_DIR)/multiplex.nro: $(BUILD_DIR)/multiplex.elf $(CURDIR)/icon.jpg
	$(NACPTOOL) --create Multiplex Multiplex 2.0.0 $(BUILD_DIR)/multiplex.nacp
	$(ELF2NRO) $< $@ --icon=$(CURDIR)/icon.jpg --nacp=$(BUILD_DIR)/multiplex.nacp

PODMAN_OPTIONS := $(PLEX_ENDPOINTS) ENABLE_TLS MBEDTLS_CFLAGS MBEDTLS_LIBS ENABLE_CODECS
podman-build:
	podman build -f $(CURDIR)/Containerfile -t multiplex-devkita64 $(ROOT_DIR)
	podman run --rm -v "$(ROOT_DIR):/workspace:Z" multiplex-devkita64 make -j4 -C apps/consoles/switch $(foreach var,$(PODMAN_OPTIONS),$(if $($(var)),'$(var)=$($(var))'))

clean:
	rm -rf $(BUILD_DIR)
