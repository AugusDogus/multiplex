# Nintendo GameCube (DOL-001 + DOL-015 BBA) - devkitPPC + libogc
DEVKITPPC ?= /opt/devkitpro/devkitPPC
LIBOGC ?= /opt/devkitpro/libogc
DEVKITPPC_IMAGE ?= docker.io/devkitpro/devkitppc:latest
PREFIX := $(DEVKITPPC)/bin/powerpc-eabi-
CC := $(PREFIX)gcc
ELF2DOL := /opt/devkitpro/tools/bin/elf2dol

ROOT_DIR := $(abspath $(CURDIR)/../../..)
CORE_DIR := $(ROOT_DIR)/packages/mpx-core
GX_DIR := $(CURDIR)/../gx-common
BUILD_DIR := $(CURDIR)/build

CFLAGS := -std=c11 -Wall -Wextra -Werror -pedantic -O2 -g \
	-D__GAMECUBE__ -DGEKKO -mogc -mcpu=750 -meabi -mhard-float \
	-ffunction-sections -fdata-sections \
	-I$(CORE_DIR)/include -I$(GX_DIR) -isystem $(LIBOGC)/include \
	-isystem /opt/devkitpro/portlibs/ppc/include

PLEX_ENDPOINTS := PLEX_SERVER_URL PLEX_AUTH_URL PLEX_SYNCPLAY_URL
CFLAGS += $(foreach var,$(PLEX_ENDPOINTS),$(if $($(var)),'-DMPX_$(var)="$($(var))"'))

LDFLAGS := -mogc -mcpu=750 -meabi -mhard-float -Wl,--gc-sections -L/opt/devkitpro/portlibs/ppc/lib -L$(LIBOGC)/lib/cube
LIBS := -lbba -lfaad -logc -lm

SRCS := \
	$(CURDIR)/main.c \
	$(GX_DIR)/gx_app.c \
	$(GX_DIR)/gx_aac_faad.c \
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

.PHONY: all clean podman-build FORCE

all: $(BUILD_DIR)/multiplex-gc.dol

include $(GX_DIR)/cinema.mk

$(BUILD_DIR)/gx_hal.o: $(GX_DIR)/gx_hal.c $(GX_DIR)/gx_hal.h $(BUILD_DIR)/gx_cinema.h $(wildcard $(CORE_DIR)/include/*.h) Makefile
	$(CC) $(CFLAGS) -c $< -o $@

# Recompile the entry point when switching between a server override and DHCP.
$(BUILD_DIR)/multiplex-gc.elf: $(SRCS) $(BUILD_DIR)/gx_hal.o FORCE
	$(CC) $(CFLAGS) $(SRCS) $(BUILD_DIR)/gx_hal.o $(LDFLAGS) $(LIBS) -o $@

$(BUILD_DIR)/multiplex-gc.dol: $(BUILD_DIR)/multiplex-gc.elf
	$(ELF2DOL) $< $@

podman-build:
	podman run --rm -v "$(ROOT_DIR):/workspace" -w /workspace $(DEVKITPPC_IMAGE) make -C apps/consoles/gamecube $(foreach var,$(PLEX_ENDPOINTS),$(if $($(var)),'$(var)=$($(var))'))

clean:
	rm -rf $(BUILD_DIR)
