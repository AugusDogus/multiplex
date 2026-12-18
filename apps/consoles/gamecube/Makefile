# Nintendo GameCube (DOL-001 + DOL-015 BBA) - devkitPPC + libogc2 + Mbed TLS 3.6.7
DEVKITPPC ?= /opt/devkitpro/devkitPPC
LIBOGC ?= /opt/devkitpro/libogc
PREFIX := $(DEVKITPPC)/bin/powerpc-eabi-
CC := $(PREFIX)gcc
ELF2DOL := /opt/devkitpro/tools/bin/elf2dol

ROOT_DIR := $(abspath $(CURDIR)/../../..)
CORE_DIR := $(ROOT_DIR)/packages/mpx-core
GX_DIR := $(CURDIR)/../gx-common
BUILD_DIR := $(CURDIR)/build

CFLAGS := -std=c11 -Wall -Wextra -Werror -pedantic -O2 -g \
	-D__GAMECUBE__ -DGEKKO -mrvl -mogc -mcpu=750 -meabi -mhard-float \
	-DMBEDTLS_USER_CONFIG_FILE=\"mbedtls_gx_config.h\" \
	-I$(CORE_DIR)/include -I$(GX_DIR) -I$(LIBOGC)/include

LDFLAGS := -mogc -mcpu=750 -meabi -mhard-float -L$(LIBOGC)/lib/cube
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

all: $(BUILD_DIR)/multiplex-gamecube.dol

$(BUILD_DIR)/multiplex-gamecube.elf: $(SRCS)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $(SRCS) $(LDFLAGS) $(LIBS) -o $@

$(BUILD_DIR)/multiplex-gamecube.dol: $(BUILD_DIR)/multiplex-gamecube.elf
	$(ELF2DOL) $< $@

podman-build:
	podman build -f $(GX_DIR)/Containerfile -t multiplex-devkitppc $(ROOT_DIR)
	podman run --rm -v "$(ROOT_DIR):/workspace:Z" multiplex-devkitppc make -C apps/consoles/gamecube

clean:
	rm -rf $(BUILD_DIR)
