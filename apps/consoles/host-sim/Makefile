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
	$(CORE_DIR)/src/mpx_drawlist.c \
	$(CORE_DIR)/src/mpx_fb_render.c \
	$(CORE_DIR)/src/mpx_http.c \
	$(CORE_DIR)/src/mpx_hls.c \
	$(CORE_DIR)/src/mpx_ws.c \
	$(CORE_DIR)/src/mpx_ts.c \
	$(CORE_DIR)/src/mpx_sock_hal.c \
	$(CORE_DIR)/src/mpx_console_io.c \
	$(CORE_DIR)/src/mpx_player.c \
	$(CORE_DIR)/src/mpx_plex.c \
	$(CORE_DIR)/src/mpx_jpeg.c \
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

# Permanent two-console HTTPS/WSS Watch Together test: console_app.h with the
# real PS4 and Switch HALs, Mbed TLS clients and an OpenSSL test proxy.
SYNC_TEST := $(BUILD_DIR)/test-console-sync
SYNC_TEST_SRCS := $(CURDIR)/test_console_sync.c $(CURDIR)/../ps4/ps4_hal.c \
	$(CURDIR)/../switch/switch_hal.c
SYNC_TEST_DEPS := $(SYNC_TEST_SRCS) $(CURDIR)/../console_app.h $(CURDIR)/../console_artwork.h \
	$(CURDIR)/../ps4/ps4_hal.h $(CURDIR)/../switch/switch_hal.h \
	$(CURDIR)/test-console-sync.sh $(CORE_SRCS) $(TLS_SRCS) Makefile
SANITIZE := -fsanitize=address,undefined -fno-sanitize-recover=undefined \
	-fno-omit-frame-pointer

.PHONY: all run test clean

all: $(TARGET)

$(TARGET): $(HOST_SRCS) $(CURDIR)/avcodec_decode.h $(CURDIR)/../cinema.h $(CORE_DIR)/include/mpx_font_atlas.h $(CORE_SRCS) $(TLS_SRCS) Makefile
	@mkdir -p $(BUILD_DIR) $(OUT_DIR)
	$(CC) $(CFLAGS) -I$(CORE_DIR)/include $(AV_CFLAGS) $(TLS_CFLAGS) \
		$(CORE_SRCS) $(TLS_SRCS) $(HOST_SRCS) $(AV_LIBS) $(TLS_LIBS) -lm -o $@

$(SYNC_TEST): $(SYNC_TEST_DEPS)
ifeq ($(TLS_SRCS),)
	$(error make test needs Mbed TLS (mbedtls, mbedx509, mbedcrypto) visible to pkg-config)
endif
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $(SANITIZE) -DMPX_HOST_CONTRACT_CHECK -I$(CORE_DIR)/include \
		$(TLS_CFLAGS) $(shell pkg-config --cflags openssl) \
		$(CORE_SRCS) $(TLS_SRCS) $(SYNC_TEST_SRCS) \
		$(TLS_LIBS) $(shell pkg-config --libs openssl) -lm -o $@

test: $(SYNC_TEST)
	sh $(CURDIR)/test-console-sync.sh $(SYNC_TEST)

run: $(TARGET)
	@mkdir -p $(OUT_DIR)
	$(TARGET) $(OUT_DIR)

clean:
	rm -rf $(BUILD_DIR) $(OUT_DIR)
