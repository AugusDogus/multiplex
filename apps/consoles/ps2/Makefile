# PlayStation 2 (EE + GS Direct DMA/GIF + Hardware IPU + ps2ip/Mbed TLS)
PS2SDK ?= /usr/local/ps2dev/ps2sdk
EE_CC ?= mips64r5900el-ps2-elf-gcc

ROOT_DIR := $(abspath $(CURDIR)/../../..)
CORE_DIR := $(ROOT_DIR)/packages/mpx-core
BUILD_DIR := $(CURDIR)/build

CFLAGS := -std=c11 -Wall -Wextra -Werror -pedantic -O2 -g -D_EE \
	-I$(CORE_DIR)/include -I$(CURDIR) \
	-I$(PS2SDK)/ee/include -I$(PS2SDK)/common/include

# Optional live endpoints, e.g. make PLEX_SERVER_URL=http://192.168.1.10:32400
PLEX_ENDPOINTS := PLEX_SERVER_URL PLEX_AUTH_URL PLEX_SYNCPLAY_URL
CFLAGS += $(foreach var,$(PLEX_ENDPOINTS),$(if $($(var)),'-DMPX_$(var)="$($(var))"'))

LDFLAGS := -L$(PS2SDK)/ee/lib -T$(PS2SDK)/ee/startup/linkfile
LIBS := -ldma -lgraph -lpad -lps2ip -lnetman -lm

SRCS := \
	$(CURDIR)/main.c \
	$(CURDIR)/ps2_hal.c \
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

all: $(BUILD_DIR)/multiplex-ps2.elf

$(BUILD_DIR)/multiplex-ps2.elf: $(SRCS)
	@mkdir -p $(BUILD_DIR)
	$(EE_CC) $(CFLAGS) $(SRCS) $(LDFLAGS) $(LIBS) -o $@

podman-build:
	podman build -f $(CURDIR)/Containerfile -t multiplex-ps2dev $(ROOT_DIR)
	podman run --rm -v "$(ROOT_DIR):/workspace:Z" multiplex-ps2dev make -C apps/consoles/ps2

clean:
	rm -rf $(BUILD_DIR)
