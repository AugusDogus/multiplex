# PlayStation 3 (PSL1GHT + RSX libgcm + sys_net/Mbed TLS)
PS3DEV ?= /usr/local/ps3dev
PSL1GHT ?= $(PS3DEV)/psl1ght
CC := $(PS3DEV)/ppu/bin/powerpc64-ps3-elf-gcc

ROOT_DIR := $(abspath $(CURDIR)/../../..)
CORE_DIR := $(ROOT_DIR)/packages/mpx-core
BUILD_DIR := $(CURDIR)/build

CFLAGS := -std=c11 -Wall -Wextra -Werror -pedantic -O2 -g -D__PSL1GHT__ \
	-I$(CORE_DIR)/include -I$(CURDIR) -I$(PSL1GHT)/ppu/include
LDFLAGS := -L$(PSL1GHT)/ppu/lib
LIBS := -lrsx -lgcm_sys -lnet -lio -lsysutil -lm

SRCS := \
	$(CURDIR)/main.c \
	$(CURDIR)/ps3_hal.c \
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

.PHONY: all clean podman-build

all: $(BUILD_DIR)/multiplex-ps3.elf

$(BUILD_DIR)/multiplex-ps3.elf: $(SRCS)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $(SRCS) $(LDFLAGS) $(LIBS) -o $@

podman-build:
	podman build -f $(CURDIR)/Containerfile -t multiplex-ps3dev $(ROOT_DIR)
	podman run --rm -v "$(ROOT_DIR):/workspace:Z" multiplex-ps3dev make -C apps/consoles/ps3

clean:
	rm -rf $(BUILD_DIR)
