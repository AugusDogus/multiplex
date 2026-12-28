# Sega Dreamcast (SH-4 + PowerVR2 + AICA, KallistiOS). Needs environ.sh sourced;
# podman-build provides it.
ROOT_DIR := $(abspath $(CURDIR)/../../..)
CORE_DIR := $(ROOT_DIR)/packages/mpx-core
SHARED_DIR := $(CURDIR)/../shared
include $(CORE_DIR)/sources.mk
BUILD_DIR ?= $(CURDIR)/build
CONTAINER := podman run --rm -v "$(ROOT_DIR):/workspace:Z" multiplex-kos
# SH-4 Mbed TLS and FFmpeg built by the Containerfile.
DC_LIBS ?= /opt/dc-libs
ENABLE_TLS ?= 1

# KOS headers are not pedantic-clean: demote them to system headers.
KOS_SYSTEM := $(patsubst -I%,-isystem %,$(filter -I%,$(KOS_INC_PATHS)))
CFLAGS := -std=c11 -Wall -Wextra -Werror -pedantic -O2 -g \
	-I$(CORE_DIR)/include -I$(CURDIR) -I$(SHARED_DIR) $(KOS_SYSTEM) -isystem $(DC_LIBS)/include

# Optional live endpoints, e.g. make PLEX_SERVER_URL=http://192.168.1.10:32400
PLEX_ENDPOINTS := PLEX_SERVER_URL PLEX_AUTH_URL PLEX_SYNCPLAY_URL
CFLAGS += $(foreach var,$(PLEX_ENDPOINTS),$(if $($(var)),'-DMPX_$(var)="$($(var))"'))

SRCS := \
	$(CURDIR)/main.c \
	$(CURDIR)/dreamcast_hal.c \
	$(SHARED_DIR)/mpx_media_decoder.c \
	$(CURDIR)/dreamcast_pvr.c \
	$(CURDIR)/dreamcast_vmu.c \
	$(CORE_DIR)/src/mpx_fb_render.c \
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

LIBS := -L$(DC_LIBS)/lib -lavcodec -lavutil

# https:// and wss://. Live plex.tv sign-in needs it; ENABLE_TLS=0 is only for
# cleartext emulator builds. The HAL attaches TLS, so console_app.h must not see
# MPX_ENABLE_TLS and attach it a second time.
ifeq ($(ENABLE_TLS),1)
SRCS += $(CURDIR)/dreamcast_tls.c $(CORE_DIR)/src/mpx_tls_mbedtls.c
LIBS += -lmbedtls -lmbedx509 -lmbedcrypto
TLS_CFLAGS := -DMPX_ENABLE_TLS '-DMBEDTLS_USER_CONFIG_FILE="mbedtls_dreamcast_config.h"'
# Emulator tests only: trust one more CA, given as a header with a PEM string.
TLS_CFLAGS += $(if $(MPX_DC_EXTRA_CA_HEADER),'-DMPX_DC_EXTRA_CA_HEADER="$(MPX_DC_EXTRA_CA_HEADER)"')
$(BUILD_DIR)/dreamcast_tls.o $(BUILD_DIR)/mpx_tls_mbedtls.o: CFLAGS += $(TLS_CFLAGS)
$(BUILD_DIR)/dreamcast_hal.o $(BUILD_DIR)/main.o: CFLAGS += -DMPX_DC_TLS
endif

# The reference scenes instead of the app: see ../smoke/gallery.h.
ifeq ($(GALLERY),1)
SRCS += $(ROOT_DIR)/apps/consoles/host-sim/scenes.c
$(BUILD_DIR)/main.o: CFLAGS += -DMPX_GALLERY
endif

# Keep the serial log on without dc-load (Flycast tests).
ifeq ($(MPX_DC_LOG),1)
$(BUILD_DIR)/main.o: CFLAGS += -DMPX_DC_LOG
endif

OBJS := $(patsubst %.c,$(BUILD_DIR)/%.o,$(notdir $(SRCS)))
vpath %.c $(CURDIR) $(SHARED_DIR) $(CORE_DIR)/src $(ROOT_DIR)/apps/consoles/host-sim

.PHONY: all clean image podman-build podman-cdi cdi smoke

# Building elsewhere needs only the KOS toolchain; cdi also needs mkdcdisc.
all: $(BUILD_DIR)/multiplex.elf

cdi: $(BUILD_DIR)/multiplex.cdi

$(BUILD_DIR)/multiplex.elf: $(OBJS) $(wildcard $(KOS_BASE)/lib/$(KOS_ARCH)/libkallisti.a)
	kos-cc -Wl,--gc-sections $(OBJS) $(LIBS) -lm -o $@
	$(KOS_SIZE) $@

# Self-booting MIL-CD image for emulators, optical drive emulators and CD-R.
# -N skips the 700 MB of padding that only moves data to a CD-R's faster edge.
$(BUILD_DIR)/multiplex.cdi: $(BUILD_DIR)/multiplex.elf
	mkdcdisc --no-banner --allow-overwrite -N -e $< -o $@ -n Multiplex -a Multiplex

$(BUILD_DIR)/%.o: %.c $(CURDIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	kos-cc $(CFLAGS) -MMD -MP -c $< -o $@

-include $(OBJS:.o=.d)

image:
	podman build -f $(CURDIR)/Containerfile -t multiplex-kos $(CURDIR)

# Builds multiplex.elf and multiplex.cdi.
podman-build podman-cdi: image
	$(CONTAINER) make -j$(shell nproc) -C apps/consoles/dreamcast all cdi $(foreach var,$(PLEX_ENDPOINTS),$(if $($(var)),'$(var)=$($(var))'))

# Boots the ELF, then the CDI, in Flycast on a private Xvfb in the container.
smoke:
	sh $(CURDIR)/scripts/smoke-flycast-headless.sh

clean:
	rm -rf $(BUILD_DIR)
