ifeq ($(origin CC), default)
CC := clang
endif
CFLAGS = -std=c11 -Wall -Wextra -Werror -pedantic -O2 -g
ROOT_DIR := $(abspath $(CURDIR)/../../..)
CORE_DIR := $(ROOT_DIR)/packages/mpx-core
BUILD_DIR := $(CURDIR)/build
OUT_DIR := $(CURDIR)/out

CORE_SRCS := \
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

# Host-only FFmpeg H.264 + AAC decoding for live playback verification.
AV_CFLAGS := $(shell pkg-config --cflags libavcodec libavutil)
AV_LIBS := $(shell pkg-config --libs libavcodec libavutil)
ifeq ($(AV_LIBS),)
$(error host-sim needs libavcodec and libavutil (FFmpeg) visible to pkg-config)
endif

# Optional Mbed TLS for https:// and wss:// live servers.
TLS_SRCS :=
TLS_CFLAGS :=
TLS_LIBS :=
ifeq ($(shell pkg-config --exists mbedtls mbedx509 mbedcrypto && echo yes),yes)
TLS_SRCS := $(CORE_DIR)/src/mpx_tls_mbedtls.c
TLS_CFLAGS := -DMPX_ENABLE_TLS $(shell pkg-config --cflags mbedtls mbedx509 mbedcrypto)
TLS_LIBS := $(shell pkg-config --libs mbedtls mbedx509 mbedcrypto)
endif

HOST_SRCS := $(CURDIR)/main.c $(CURDIR)/avcodec_decode.c
TARGET := $(BUILD_DIR)/mpx-host-sim

.PHONY: all run clean

all: $(TARGET)

$(TARGET): $(HOST_SRCS) $(CURDIR)/avcodec_decode.h $(CURDIR)/../cinema.h $(CORE_DIR)/include/mpx_font_atlas.h $(CORE_SRCS) $(TLS_SRCS) Makefile
	@mkdir -p $(BUILD_DIR) $(OUT_DIR)
	$(CC) $(CFLAGS) -I$(CORE_DIR)/include $(AV_CFLAGS) $(TLS_CFLAGS) \
		$(CORE_SRCS) $(TLS_SRCS) $(HOST_SRCS) $(AV_LIBS) $(TLS_LIBS) -lm -o $@

run: $(TARGET)
	@mkdir -p $(OUT_DIR)
	$(TARGET) $(OUT_DIR)

clean:
	rm -rf $(BUILD_DIR) $(OUT_DIR)
