# GameCube and Wii share everything but the machine flags. Set CONSOLE, MACHINE
# (-mogc or -mrvl), MACHINE_LIBS, LIBOGC_LIB and DOL first.
DEVKITPPC ?= /opt/devkitpro/devkitPPC
LIBOGC ?= /opt/devkitpro/libogc
DEVKITPPC_IMAGE ?= multiplex-devkitppc:latest
CC := $(DEVKITPPC)/bin/powerpc-eabi-gcc
ELF2DOL := /opt/devkitpro/tools/bin/elf2dol

ROOT_DIR := $(abspath $(CURDIR)/../../..)
CORE_DIR := $(ROOT_DIR)/packages/mpx-core
include $(CORE_DIR)/sources.mk
GX_DIR := $(ROOT_DIR)/apps/consoles/gx-common
# Its decoder needs no KallistiOS. These consoles keep up with a larger picture.
DECODER_DIR := $(ROOT_DIR)/apps/consoles/dreamcast
BUILD_DIR ?= $(CURDIR)/build

MACHINE_FLAGS := -DGEKKO $(MACHINE) -mcpu=750 -meabi -mhard-float
CFLAGS := -std=c11 -Wall -Wextra -Werror -pedantic -O2 -g $(MACHINE_FLAGS) \
	-ffunction-sections -fdata-sections \
	-DMPX_DC_VIDEO_MAX_W=320 -DMPX_DC_VIDEO_MAX_H=240 -DMPX_DC_VIDEO_KBPS=500 \
	-I$(CORE_DIR)/include -I$(GX_DIR) -I$(DECODER_DIR) -isystem $(LIBOGC)/include \
	-isystem /opt/devkitpro/portlibs/ppc/include

PLEX_ENDPOINTS := PLEX_SERVER_URL PLEX_AUTH_URL PLEX_SYNCPLAY_URL
GX_ENDPOINTS := MPX_GX_TOGETHER_URL MPX_GX_SYNCPLAY_URL
GX_OPTIONS := $(PLEX_ENDPOINTS) $(GX_ENDPOINTS) MPX_GX_EXTRA_CA_PEM_HEADER
CFLAGS += -DMPX_ENABLE_TLS '-DMBEDTLS_USER_CONFIG_FILE="mbedtls_gx_config.h"'
CFLAGS += $(if $(MPX_GX_EXTRA_CA_PEM_HEADER),'-DMPX_GX_EXTRA_CA_PEM_HEADER="$(MPX_GX_EXTRA_CA_PEM_HEADER)"')
CFLAGS += $(foreach var,$(GX_ENDPOINTS),$(if $($(var)),'-D$(var)="$($(var))"'))
CFLAGS += $(foreach var,$(PLEX_ENDPOINTS),$(if $($(var)),'-DMPX_$(var)="$($(var))"'))

LDFLAGS := $(MACHINE_FLAGS) -Wl,--gc-sections -L/opt/devkitpro/portlibs/ppc/lib \
	-L$(LIBOGC)/lib/$(LIBOGC_LIB)
LIBS := -lavcodec -lavutil -lmbedtls -lmbedx509 -lmbedcrypto $(MACHINE_LIBS) -logc -lm

SRCS := \
	$(CURDIR)/main.c \
	$(GX_DIR)/gx_app.c \
	$(GX_DIR)/gx_hal.c \
	$(GX_DIR)/gx_tls.c \
	$(CORE_DIR)/src/mpx_tls_mbedtls.c \
	$(DECODER_DIR)/dreamcast_media.c \
	$(CORE_DIR)/src/mpx_syncplay.c \
	$(CORE_DIR)/src/mpx_drawlist.c \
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
# The reference scenes instead of the app: see ../smoke/gallery.h.
ifeq ($(GALLERY),1)
SRCS += $(ROOT_DIR)/apps/consoles/host-sim/scenes.c
CFLAGS += -DMPX_GALLERY
endif
OBJS := $(patsubst %.c,$(BUILD_DIR)/%.o,$(notdir $(SRCS)))
vpath %.c $(CURDIR) $(GX_DIR) $(ROOT_DIR)/apps/consoles/host-sim $(DECODER_DIR) $(CORE_DIR)/src

.PHONY: all clean podman-build smoke FORCE

all: $(BUILD_DIR)/$(DOL)

include $(GX_DIR)/cinema.mk

$(BUILD_DIR)/gx_hal.o: $(BUILD_DIR)/gx_cinema.h

# Rewritten only when an endpoint, option or trust root changes.
$(BUILD_DIR)/flags: FORCE
	@mkdir -p $(BUILD_DIR)
	@printf '%s\n' "$(subst ",\",$(CFLAGS))" | cmp -s - $@ || printf '%s\n' "$(subst ",\",$(CFLAGS))" >$@

$(BUILD_DIR)/%.o: %.c $(BUILD_DIR)/flags
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

-include $(OBJS:.o=.d)

$(BUILD_DIR)/multiplex.elf: $(OBJS)
	$(CC) $(OBJS) $(LDFLAGS) $(LIBS) -o $@

$(BUILD_DIR)/$(DOL): $(BUILD_DIR)/multiplex.elf
	$(ELF2DOL) $< $@
	# Dolphin and IOS read DOL sections in complete 32-byte blocks.
	truncate -s %32 $@

# Rebuilds the image only when its Containerfile changed.
podman-build:
	podman build -f $(GX_DIR)/Containerfile -t $(DEVKITPPC_IMAGE) $(GX_DIR)
	podman run --rm -v "$(ROOT_DIR):/workspace" -w /workspace $(DEVKITPPC_IMAGE) make -j4 -C apps/consoles/$(CONSOLE) $(foreach var,$(GX_OPTIONS),$(if $($(var)),'$(var)=$($(var))'))

# In Dolphin, on a private display in a container and without sound.
smoke:
	podman build -f $(GX_DIR)/dolphin.Containerfile -t multiplex-dolphin $(GX_DIR)
	sh $(GX_DIR)/smoke-dolphin.sh $(CONSOLE)

clean:
	rm -rf $(BUILD_DIR)
