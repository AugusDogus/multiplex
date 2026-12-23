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
SANITIZE := -fsanitize=address,undefined -fno-sanitize-recover=undefined \
	-fno-omit-frame-pointer

.PHONY: all run test clean

all: $(TARGET)

# One object per source, so `make -j` compiles in parallel and an edit only
# rebuilds what it touches.
REL_FLAGS = $(CFLAGS) -I$(CORE_DIR)/include $(AV_CFLAGS) $(TLS_CFLAGS)
SAN_FLAGS = $(CFLAGS) $(SANITIZE) -DMPX_HOST_CONTRACT_CHECK \
	-I$(CORE_DIR)/include $(TLS_CFLAGS) $(shell pkg-config --cflags openssl)
REL_OBJS := $(patsubst %.c,$(BUILD_DIR)/rel/%.o,\
	$(notdir $(CORE_SRCS) $(TLS_SRCS) $(HOST_SRCS)))
SAN_OBJS := $(patsubst %.c,$(BUILD_DIR)/san/%.o,\
	$(notdir $(CORE_SRCS) $(TLS_SRCS) $(SYNC_TEST_SRCS)))
vpath %.c $(sort $(dir $(CORE_SRCS) $(TLS_SRCS) $(HOST_SRCS) $(SYNC_TEST_SRCS)))

$(BUILD_DIR)/rel/%.o: %.c Makefile
	@mkdir -p $(@D)
	$(CC) $(REL_FLAGS) -MMD -c $< -o $@

$(BUILD_DIR)/san/%.o: %.c Makefile
	@mkdir -p $(@D)
	$(CC) $(SAN_FLAGS) -MMD -c $< -o $@

-include $(wildcard $(BUILD_DIR)/rel/*.d $(BUILD_DIR)/san/*.d)

$(TARGET): $(REL_OBJS)
	@mkdir -p $(OUT_DIR)
	$(CC) $(REL_OBJS) $(AV_LIBS) $(TLS_LIBS) -lm -o $@

$(SYNC_TEST): $(SAN_OBJS)
ifeq ($(TLS_SRCS),)
	$(error make test needs Mbed TLS (mbedtls, mbedx509, mbedcrypto) visible to pkg-config)
endif
	$(CC) $(SANITIZE) $(SAN_OBJS) $(TLS_LIBS) $(shell pkg-config --libs openssl) \
		-lm -o $@

test: $(SYNC_TEST)
	sh $(CURDIR)/test-console-sync.sh $(SYNC_TEST)

run: $(TARGET)
	@mkdir -p $(OUT_DIR)
	$(TARGET) $(OUT_DIR)

clean:
	rm -rf $(BUILD_DIR) $(OUT_DIR)
