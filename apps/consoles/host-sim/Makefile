ifeq ($(origin CC), default)
CC := clang
endif
CFLAGS = -std=c11 -Wall -Wextra -Werror -pedantic -O2 -g
ROOT_DIR := $(abspath $(CURDIR)/../../..)
CORE_DIR := $(ROOT_DIR)/packages/mpx-core
include $(CORE_DIR)/sources.mk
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
	$(CORE_DIR)/src/mpx_stretch.c \
	$(CORE_DIR)/src/mpx_jpeg.c \
	$(MPX_APP_SRCS)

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

HOST_SRCS := $(addprefix $(CURDIR)/,main.c scenes.c live_tour.c sim_raster.c \
	avcodec_decode.c)
TARGET := $(BUILD_DIR)/mpx-host-sim

# Permanent two-console HTTPS/WSS Watch Together test: console_app.h with the
# real PS4 and Switch HALs, Mbed TLS clients and an OpenSSL test proxy.
SYNC_TEST := $(BUILD_DIR)/test-console-sync
SYNC_TEST_SRCS := $(CURDIR)/test_console_sync.c $(CURDIR)/../ps4/ps4_hal.c \
	$(CURDIR)/../switch/switch_hal.c
# Each group has its own emulator, so `make -j test` runs them side by side.
SYNC_GROUPS := watch next people rooms recovery library
# What the controller feels like: real journeys against a server that can be
# slow, large or gone.
JOURNEY_TEST := $(BUILD_DIR)/test-journeys
JOURNEYS := first-start browse logos filters playlists play speed held episodes trouble music book photos back search letters korean live room people touch away revoked \
	search-start start-page reach-off reach-error reach-slow reach-network reach-moved reach-refused reach-other reach-profile reach-sign-out \
	settings settings-picked
SANITIZE := -fsanitize=address,undefined -fno-sanitize-recover=undefined \
	-fno-omit-frame-pointer

.PHONY: all run bench test clean $(addprefix test-,$(SYNC_GROUPS)) \
	$(addprefix journey-,$(JOURNEYS))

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
JOURNEY_OBJS := $(patsubst %.c,$(BUILD_DIR)/san/%.o,\
	$(notdir $(CORE_SRCS) $(TLS_SRCS) test_journeys.c))
vpath %.c $(sort $(CURDIR)/ $(CORE_DIR)/tests/ $(dir $(CORE_SRCS) $(TLS_SRCS) $(HOST_SRCS) $(SYNC_TEST_SRCS) \
	$(CURDIR)/test_journeys.c))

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

$(JOURNEY_TEST): $(JOURNEY_OBJS)
	$(CC) $(SANITIZE) $(JOURNEY_OBJS) $(TLS_LIBS) -lm -o $@

test: $(addprefix test-,$(SYNC_GROUPS)) $(addprefix journey-,$(JOURNEYS)) \
	$(addprefix draw-,$(DRAWN))
$(addprefix journey-,$(JOURNEYS)): journey-%: $(JOURNEY_TEST)
	sh $(CURDIR)/test-journeys.sh $(JOURNEY_TEST) $*
$(addprefix test-,$(SYNC_GROUPS)): test-%: $(SYNC_TEST)
	sh $(CURDIR)/test-console-sync.sh $(SYNC_TEST) $*

# How long drawing takes on one core. BENCH_TIER=4 (480p), 3 (720p) or 2
# (1080p) picks one tier.
BENCH := $(BUILD_DIR)/fb-bench
$(BENCH): $(addprefix $(BUILD_DIR)/rel/,bench.o scenes.o \
	$(patsubst %.c,%.o,$(notdir $(CORE_SRCS))))
	$(CC) $^ -lm -o $@

bench: $(BENCH)
	$(BENCH) $(BENCH_TIER)

# The fast renderer against the plain one, pixel for pixel. Its integer code is
# a second path, for CPUs without vectors.
FAST_SRCS := test_fast_draw.c scenes.c fb_reference.c fb_reference_render.c
FAST_TESTS := $(BUILD_DIR)/test-fast-draw $(BUILD_DIR)/test-fast-draw-integer
$(BUILD_DIR)/test-fast-draw: $(addprefix $(BUILD_DIR)/rel/,\
	$(FAST_SRCS:.c=.o) $(patsubst %.c,%.o,$(notdir $(CORE_SRCS))))
	$(CC) $^ -lm -o $@
$(BUILD_DIR)/rel/integer_%.o: %.c Makefile
	@mkdir -p $(@D)
	$(CC) $(REL_FLAGS) -DMPX_FB_NO_SIMD -MMD -c $< -o $@
$(BUILD_DIR)/test-fast-draw-integer: $(addprefix $(BUILD_DIR)/rel/,\
	$(FAST_SRCS:.c=.o) $(patsubst %.c,%.o,$(notdir \
	$(filter-out %/mpx_fb_prims.c,$(CORE_SRCS)))) integer_mpx_fb_prims.o)
	$(CC) $^ -lm -o $@
DRAWN := 4 3 2
$(addprefix draw-,$(DRAWN)): draw-%: $(FAST_TESTS)
	$(BUILD_DIR)/test-fast-draw $* $(if $(filter 2,$*),12,40)
	$(BUILD_DIR)/test-fast-draw-integer $* $(if $(filter 2,$*),4,15)

run: $(TARGET)
	@mkdir -p $(OUT_DIR)
	$(TARGET) $(OUT_DIR)

clean:
	rm -rf $(BUILD_DIR) $(OUT_DIR)
