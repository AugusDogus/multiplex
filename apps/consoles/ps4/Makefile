# PlayStation 4 (OpenOrbis Toolchain + libSceVideoOut + FFmpeg + Mbed TLS)
OO_PS4_TOOLCHAIN ?= /opt/OpenOrbis/PS4Toolchain
CC := clang
LD := ld.lld

ROOT_DIR := $(abspath $(CURDIR)/../../..)
CORE_DIR := $(ROOT_DIR)/packages/mpx-core
include $(CORE_DIR)/sources.mk
BUILD_DIR := $(CURDIR)/build

CFLAGS := --target=x86_64-pc-freebsd12-elf -march=btver2 -std=c11 -Wall -Wextra -Werror -pedantic -O2 -fPIC \
	-D__ORBIS__ -I$(CORE_DIR)/include -I$(CURDIR) -isystem $(OO_PS4_TOOLCHAIN)/include

# Optional live endpoints, e.g. make PLEX_SERVER_URL=http://192.168.1.10:32400
PLEX_ENDPOINTS := PLEX_SERVER_URL PLEX_AUTH_URL PLEX_SYNCPLAY_URL
CFLAGS += $(foreach var,$(PLEX_ENDPOINTS),$(if $($(var)),'-DMPX_$(var)="$($(var))"'))
LDFLAGS := -m elf_x86_64 -pie --script $(OO_PS4_TOOLCHAIN)/link.x --eh-frame-hdr \
	-L$(OO_PS4_TOOLCHAIN)/lib -lc -lkernel -lSceVideoOut -lScePad -lSceAudioOut -lSceUserService -lSceNet -lSceRandom

SRCS := \
	$(CURDIR)/main.c \
	$(CURDIR)/ps4_hal.c \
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

# Mbed TLS and FFmpeg for this target, as the Containerfile builds them.
PS4_LIBS ?= /opt/ps4-libs
# https:// and wss://. Signing in to plex.tv needs it.
ENABLE_TLS ?= 1
MBEDTLS_CFLAGS ?= -isystem $(PS4_LIBS)/include '-DMBEDTLS_USER_CONFIG_FILE="mbedtls_ps4_config.h"'
MBEDTLS_LIBS ?= -L$(PS4_LIBS)/lib -lmbedtls -lmbedx509 -lmbedcrypto
ifeq ($(ENABLE_TLS),1)
CFLAGS += -DMPX_ENABLE_TLS $(MBEDTLS_CFLAGS)
SRCS += $(CORE_DIR)/src/mpx_tls_mbedtls.c $(CURDIR)/../shared/mpx_console_tls.c
LDFLAGS += $(MBEDTLS_LIBS)
endif

# H.264, MPEG-2 and AAC. Without it a title plays as an empty screen.
ENABLE_CODECS ?= 1
ifeq ($(ENABLE_CODECS),1)
CFLAGS += -DMPX_ENABLE_CODECS -DMPX_CODEC_MAX_W=1920 -DMPX_CODEC_MAX_H=1080 \
	'-DMPX_CODEC_VIDEO_FIFO_BYTES=(32 * 1024 * 1024)' -isystem $(PS4_LIBS)/include
SRCS += $(CURDIR)/../shared/mpx_console_codec.c
LDFLAGS += -L$(PS4_LIBS)/lib -lavcodec -lavutil
endif

# Unattended emulator runs: log what is decoded once a second.
ifeq ($(MPX_LOG_MEDIA),1)
CFLAGS += -DMPX_LOG_MEDIA
endif

OBJS := $(addprefix $(BUILD_DIR)/,$(addsuffix .o,$(basename $(notdir $(SRCS)))))

# Always built: a change of endpoints, options or headers has no newer source.
.PHONY: all clean podman-build FORCE

all: $(BUILD_DIR)/eboot.bin

$(BUILD_DIR)/%.o: $(CURDIR)/%.c FORCE
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(CURDIR)/../shared/%.c FORCE
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(CORE_DIR)/src/%.c FORCE
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/multiplex.elf: $(OBJS)
	$(LD) $(OO_PS4_TOOLCHAIN)/lib/crt1.o $(OBJS) $(LDFLAGS) -o $@

$(BUILD_DIR)/eboot.bin: $(BUILD_DIR)/multiplex.elf
	$(OO_PS4_TOOLCHAIN)/bin/linux/create-fself -in=$< -out=$(BUILD_DIR)/eboot.oelf --eboot=$@ --paid 0x3800000000000011

PODMAN_OPTIONS := $(PLEX_ENDPOINTS) ENABLE_TLS ENABLE_CODECS MPX_LOG_MEDIA
podman-build:
	podman build -f $(CURDIR)/Containerfile -t multiplex-openorbis $(CURDIR)
	podman run --rm -v "$(ROOT_DIR):/workspace:Z" multiplex-openorbis make -j4 -C apps/consoles/ps4 $(foreach var,$(PODMAN_OPTIONS),$(if $($(var)),'$(var)=$($(var))'))

clean:
	rm -rf $(BUILD_DIR)
