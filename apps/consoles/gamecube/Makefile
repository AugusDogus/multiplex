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
	-I$(CORE_DIR)/include -I$(GX_DIR) -isystem $(LIBOGC)/include

LDFLAGS := -mogc -mcpu=750 -meabi -mhard-float -Wl,--gc-sections -L$(LIBOGC)/lib/cube
LIBS := -logc -lm

SRCS := \
	$(CURDIR)/main.c \
	$(GX_DIR)/gx_hal.c \
	$(CORE_DIR)/src/mpx_syncplay.c \
	$(CORE_DIR)/src/mpx_social.c \
	$(CORE_DIR)/src/mpx_drawlist.c \
	$(CORE_DIR)/src/mpx_http.c \
	$(CORE_DIR)/src/mpx_hls.c \
	$(CORE_DIR)/src/mpx_app.c

.PHONY: all clean podman-build

all: $(BUILD_DIR)/multiplex-gc.dol

include $(GX_DIR)/cinema.mk

$(BUILD_DIR)/multiplex-gc.elf: $(SRCS) $(BUILD_DIR)/gx_cinema.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $(SRCS) $(LDFLAGS) $(LIBS) -o $@

$(BUILD_DIR)/multiplex-gc.dol: $(BUILD_DIR)/multiplex-gc.elf
	$(ELF2DOL) $< $@

podman-build:
	podman run --rm -v "$(ROOT_DIR):/workspace" -w /workspace $(DEVKITPPC_IMAGE) make -C apps/consoles/gamecube

clean:
	rm -rf $(BUILD_DIR)
