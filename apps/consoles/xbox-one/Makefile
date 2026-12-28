# Xbox One / Xbox One X (Win32/GDK desktop build) cross-compiled with MinGW-w64.
#   make                 -> build/multiplex.exe    (Xbox One, 1080p)
#   make x               -> build/multiplex-x.exe  (Xbox One X profile)
#   make run             -> boot under Wine
#   make dump            -> render 5 frames headless-safe, write build/frame.ppm
# Optional live endpoints, e.g.
#   make PLEX_SERVER_URL=http://127.0.0.1:32401 PLEX_AUTH_URL=http://127.0.0.1:32401
CC := x86_64-w64-mingw32-gcc
WINE ?= wine

ROOT_DIR := $(abspath $(CURDIR)/../../..)
CORE_DIR := $(ROOT_DIR)/packages/mpx-core
include $(CORE_DIR)/sources.mk
BUILD_DIR := $(CURDIR)/build

CFLAGS := -std=c11 -Wall -Wextra -Werror -pedantic -O2 \
	-I$(CORE_DIR)/include -I$(CURDIR)
PLEX_ENDPOINTS := PLEX_SERVER_URL PLEX_AUTH_URL PLEX_SYNCPLAY_URL
CFLAGS += $(foreach var,$(PLEX_ENDPOINTS),$(if $($(var)),'-DMPX_$(var)="$($(var))"'))
LDFLAGS := -static
LIBS := -lgdi32 -luser32 -lwinmm -lxinput9_1_0 -lws2_32 -lbcrypt

SRCS := \
	$(CURDIR)/main.c \
	$(CURDIR)/xbox_one_hal.c \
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
	$(MPX_APP_SRCS) \
	$(CORE_DIR)/src/mpx_fb_render.c

# Optional Mbed TLS for https:// and wss://: make ENABLE_TLS=1. Point
# MBEDTLS_CFLAGS / MBEDTLS_LIBS at a target build of Mbed TLS (3.6 or 4.x).
MBEDTLS_CFLAGS ?=
MBEDTLS_LIBS ?= -lmbedtls -lmbedx509 -lmbedcrypto
ifeq ($(ENABLE_TLS),1)
CFLAGS += -DMPX_ENABLE_TLS $(MBEDTLS_CFLAGS)
SRCS += $(CORE_DIR)/src/mpx_tls_mbedtls.c
LIBS := $(MBEDTLS_LIBS) $(LIBS)
endif

# Always built: a change of endpoints, options or headers has no newer source.
.PHONY: all x run dump clean $(BUILD_DIR)/multiplex.exe $(BUILD_DIR)/multiplex-x.exe

all: $(BUILD_DIR)/multiplex.exe

x: $(BUILD_DIR)/multiplex-x.exe

$(BUILD_DIR)/multiplex.exe: $(SRCS)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $(SRCS) $(LDFLAGS) $(LIBS) -o $@

$(BUILD_DIR)/multiplex-x.exe: $(SRCS)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -D_XBOX_ONE_X=1 $(SRCS) $(LDFLAGS) $(LIBS) -o $@

run: $(BUILD_DIR)/multiplex.exe
	$(WINE) $<

dump: $(BUILD_DIR)/multiplex.exe
	$(WINE) $< --max-frames 5 --dump-frame $(BUILD_DIR)/frame.ppm

clean:
	rm -rf $(BUILD_DIR)
