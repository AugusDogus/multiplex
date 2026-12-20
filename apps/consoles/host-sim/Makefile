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

TARGET := $(BUILD_DIR)/mpx-host-sim

.PHONY: all run clean

all: $(TARGET)

$(TARGET): $(CURDIR)/main.c $(CURDIR)/../cinema.h $(CORE_DIR)/include/mpx_font_atlas.h $(CORE_SRCS)
	@mkdir -p $(BUILD_DIR) $(OUT_DIR)
	$(CC) $(CFLAGS) -I$(CORE_DIR)/include $(CORE_SRCS) $(CURDIR)/main.c -lm -o $@

run: $(TARGET)
	@mkdir -p $(OUT_DIR)
	$(TARGET) $(OUT_DIR)

clean:
	rm -rf $(BUILD_DIR) $(OUT_DIR)
