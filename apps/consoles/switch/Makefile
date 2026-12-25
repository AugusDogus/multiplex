# Nintendo Switch (devkitA64 + libnx, optional Mbed TLS and FFmpeg)
DEVKITA64 ?= /opt/devkitpro/devkitA64
LIBNX ?= /opt/devkitpro/libnx
CC := $(DEVKITA64)/bin/aarch64-none-elf-gcc
ELF2NRO := /opt/devkitpro/tools/bin/elf2nro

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
	$(CORE_DIR)/src/mpx_jpeg.c \
	$(MPX_APP_SRCS)

# Optional Mbed TLS for https:// and wss://: make ENABLE_TLS=1.
MBEDTLS_CFLAGS ?=
MBEDTLS_LIBS ?= -lmbedtls -lmbedx509 -lmbedcrypto
ifeq ($(ENABLE_TLS),1)
CFLAGS += -DMPX_ENABLE_TLS $(MBEDTLS_CFLAGS)
TLS_OBJ := $(BUILD_DIR)/mpx_tls_mbedtls.o
LIBS += $(MBEDTLS_LIBS)
endif

ifeq ($(ENABLE_CODECS),1)
AV_LIBS ?= $(shell /opt/devkitpro/portlibs/switch/bin/aarch64-none-elf-pkg-config --libs libavcodec)
CFLAGS += -DMPX_ENABLE_CODECS
SRCS += $(CURDIR)/../shared/mpx_console_codec.c
LIBS += $(AV_LIBS)
endif

LIBS += -lnx -lm

# Rebuild the single compiler invocation when callers toggle features or
# endpoints, even if the source timestamps have not changed.
.PHONY: all clean podman-build $(BUILD_DIR)/multiplex.elf

all: $(BUILD_DIR)/multiplex.nro

ifeq ($(ENABLE_TLS),1)
$(TLS_OBJ): $(CORE_DIR)/src/mpx_tls_mbedtls.c $(CURDIR)/switch_tls_compat.h Makefile
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -include $(CURDIR)/switch_tls_compat.h -c $< -o $@
endif

$(BUILD_DIR)/multiplex.elf: $(SRCS) $(TLS_OBJ) $(CURDIR)/switch_hal.h $(CURDIR)/../console_app.h $(CURDIR)/../console_artwork.h Makefile
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $(SRCS) $(TLS_OBJ) $(LDFLAGS) $(LIBS) -o $@

$(BUILD_DIR)/multiplex.nro: $(BUILD_DIR)/multiplex.elf
	$(ELF2NRO) $< $@

PODMAN_OPTIONS := $(PLEX_ENDPOINTS) ENABLE_TLS MBEDTLS_CFLAGS MBEDTLS_LIBS ENABLE_CODECS
podman-build:
	podman build -f $(CURDIR)/Containerfile -t multiplex-devkita64 $(ROOT_DIR)
	podman run --rm -v "$(ROOT_DIR):/workspace:Z" multiplex-devkita64 make -C apps/consoles/switch $(foreach var,$(PODMAN_OPTIONS),$(if $($(var)),'$(var)=$($(var))'))

clean:
	rm -rf $(BUILD_DIR)
