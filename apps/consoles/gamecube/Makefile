# Nintendo GameCube (DOL-001 + DOL-015 BBA) - devkitPPC + libogc
DEVKITPPC ?= /opt/devkitpro/devkitPPC
LIBOGC ?= /opt/devkitpro/libogc
DEVKITPPC_IMAGE ?= multiplex-devkitppc:latest
PREFIX := $(DEVKITPPC)/bin/powerpc-eabi-
CC := $(PREFIX)gcc
ELF2DOL := /opt/devkitpro/tools/bin/elf2dol

ROOT_DIR := $(abspath $(CURDIR)/../../..)
CORE_DIR := $(ROOT_DIR)/packages/mpx-core
include $(CORE_DIR)/sources.mk
GX_DIR := $(CURDIR)/../gx-common
BUILD_DIR := $(CURDIR)/build

CFLAGS := -std=c11 -Wall -Wextra -Werror -pedantic -O2 -g \
	-D__GAMECUBE__ -DGEKKO -mogc -mcpu=750 -meabi -mhard-float \
	-ffunction-sections -fdata-sections \
	-I$(CORE_DIR)/include -I$(GX_DIR) -isystem $(LIBOGC)/include \
	-isystem /opt/devkitpro/portlibs/ppc/include

PLEX_ENDPOINTS := PLEX_SERVER_URL PLEX_AUTH_URL PLEX_SYNCPLAY_URL
GX_ENDPOINTS := MPX_GX_TOGETHER_URL MPX_GX_SYNCPLAY_URL
GX_OPTIONS := $(PLEX_ENDPOINTS) $(GX_ENDPOINTS) MPX_GX_EXTRA_CA_PEM_HEADER MPX_GX_AUTO_PLAY MPX_GX_DEBUG_STATS
CFLAGS += -DMPX_ENABLE_TLS '-DMBEDTLS_USER_CONFIG_FILE="mbedtls_gx_config.h"'
CFLAGS += $(if $(MPX_GX_EXTRA_CA_PEM_HEADER),'-DMPX_GX_EXTRA_CA_PEM_HEADER="$(MPX_GX_EXTRA_CA_PEM_HEADER)"')
CFLAGS += $(if $(filter 1,$(MPX_GX_AUTO_PLAY)),-DMPX_GX_AUTO_PLAY)
CFLAGS += $(if $(filter 1,$(MPX_GX_DEBUG_STATS)),-DMPX_GX_DEBUG_STATS)
CFLAGS += $(foreach var,$(GX_ENDPOINTS),$(if $($(var)),'-D$(var)="$($(var))"'))
CFLAGS += $(foreach var,$(PLEX_ENDPOINTS),$(if $($(var)),'-DMPX_$(var)="$($(var))"'))

LDFLAGS := -mogc -mcpu=750 -meabi -mhard-float -Wl,--gc-sections -L/opt/devkitpro/portlibs/ppc/lib -L$(LIBOGC)/lib/cube
LIBS := -lavcodec -lavutil -lfaad -lmbedtls -lmbedx509 -lmbedcrypto -lbba -logc -lm

SRCS := \
	$(CURDIR)/main.c \
	$(GX_DIR)/gx_app.c \
	$(GX_DIR)/gx_media_codec.c \
	$(GX_DIR)/gx_tls.c \
	$(CORE_DIR)/src/mpx_tls_mbedtls.c \
	$(GX_DIR)/gx_aac_faad.c \
	$(CORE_DIR)/src/mpx_syncplay.c \
	$(CORE_DIR)/src/mpx_drawlist.c \
	$(CORE_DIR)/src/mpx_http.c \
	$(CORE_DIR)/src/mpx_hls.c \
	$(CORE_DIR)/src/mpx_ws.c \
	$(CORE_DIR)/src/mpx_ts.c \
	$(CORE_DIR)/src/mpx_sock_hal.c \
	$(CORE_DIR)/src/mpx_console_io.c \
	$(CORE_DIR)/src/mpx_player.c \
	$(CORE_DIR)/src/mpx_jpeg.c \
	$(MPX_APP_SRCS)

.PHONY: all clean podman-build FORCE

all: $(BUILD_DIR)/multiplex.dol

include $(GX_DIR)/cinema.mk

$(BUILD_DIR)/gx_hal.o: $(GX_DIR)/gx_hal.c $(GX_DIR)/gx_hal.h $(BUILD_DIR)/gx_cinema.h $(wildcard $(CORE_DIR)/include/*.h) $(ROOT_DIR)/packages/tokens/generated/mpx_tokens.h Makefile
	$(CC) $(CFLAGS) -c $< -o $@

# Recompile the entry point when changing endpoints or trust roots.
$(BUILD_DIR)/multiplex.elf: $(SRCS) $(BUILD_DIR)/gx_hal.o FORCE
	$(CC) $(CFLAGS) $(SRCS) $(BUILD_DIR)/gx_hal.o $(LDFLAGS) $(LIBS) -o $@

$(BUILD_DIR)/multiplex.dol: $(BUILD_DIR)/multiplex.elf
	$(ELF2DOL) $< $@
	# Dolphin and IOS read DOL sections in complete 32-byte blocks.
	truncate -s %32 $@

podman-build:
	podman image exists $(DEVKITPPC_IMAGE) || podman build -f $(GX_DIR)/Containerfile -t $(DEVKITPPC_IMAGE) $(GX_DIR)
	podman run --rm -v "$(ROOT_DIR):/workspace" -w /workspace $(DEVKITPPC_IMAGE) make -C apps/consoles/gamecube $(foreach var,$(GX_OPTIONS),$(if $($(var)),'$(var)=$($(var))'))

clean:
	rm -rf $(BUILD_DIR)
