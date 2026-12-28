# PlayStation 5 (ps5-payload-dev/sdk + FreeBSD POSIX + Mbed TLS + FFmpeg)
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
# Mbed TLS and FFmpeg for the console, built by the Containerfile.
PS5_LIBS ?= /opt/ps5-libs
LIBS := -lSceVideoOut -lSceSystemService -lScePad -lSceAudioOut -lSceUserService -lSceRandom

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
	$(CORE_DIR)/src/mpx_stretch.c \
	$(CORE_DIR)/src/mpx_jpeg.c \
	$(MPX_APP_SRCS)

# https:// and wss://, which signing in at plex.tv needs. ENABLE_TLS=0 leaves
# Mbed TLS out.
ENABLE_TLS ?= 1
MBEDTLS_CFLAGS ?= -isystem $(PS5_LIBS)/include \
	'-DMBEDTLS_USER_CONFIG_FILE="mbedtls_ps5_config.h"'
MBEDTLS_LIBS ?= -L$(PS5_LIBS)/lib -lmbedtls -lmbedx509 -lmbedcrypto
ifeq ($(ENABLE_TLS),1)
CFLAGS += -DMPX_ENABLE_TLS $(MBEDTLS_CFLAGS)
SRCS += $(CORE_DIR)/src/mpx_tls_mbedtls.c
LIBS += $(MBEDTLS_LIBS)
endif

# Video and sound, decoded on the CPU at up to 1080p. ENABLE_CODECS=0 leaves
# FFmpeg out.
ENABLE_CODECS ?= 1
ifeq ($(ENABLE_CODECS),1)
CFLAGS += -DMPX_ENABLE_CODECS -DMPX_CODEC_MAX_W=1920 -DMPX_CODEC_MAX_H=1080 \
	-DMPX_CODEC_VIDEO_FIFO_BYTES=33554432 -DMPX_CODEC_THREADS=4 \
	-isystem $(PS5_LIBS)/include
SRCS += $(CURDIR)/../shared/mpx_console_codec.c
LIBS += -L$(PS5_LIBS)/lib -lavcodec -lavutil -lpthread
endif

OBJS := $(addprefix $(BUILD_DIR)/,$(notdir $(SRCS:.c=.o)))
vpath %.c $(sort $(dir $(SRCS)))

# Always built: a change of endpoints, options or headers has no newer source.
.PHONY: all clean podman-build FORCE

all: $(BUILD_DIR)/multiplex.elf

$(BUILD_DIR)/%.o: %.c FORCE
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/multiplex.elf: $(OBJS)
	$(CC) $(OBJS) $(LIBS) -o $@

PODMAN_OPTIONS := $(PLEX_ENDPOINTS) ENABLE_TLS ENABLE_CODECS
podman-build:
	podman build -f $(CURDIR)/Containerfile -t multiplex-ps5sdk $(CURDIR)
	podman run --rm -v "$(ROOT_DIR):/workspace:Z" multiplex-ps5sdk make -j4 -C apps/consoles/ps5 $(foreach var,$(PODMAN_OPTIONS),$(if $($(var)),'$(var)=$($(var))'))

clean:
	rm -rf $(BUILD_DIR)
