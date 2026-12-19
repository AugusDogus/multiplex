# Bake the host renderer's procedural art once, outside the PowerPC frame loop.
HOSTCC ?= cc
CFLAGS += -I$(BUILD_DIR)

$(BUILD_DIR)/gx_cinema.h: $(GX_DIR)/bake_cinema.c $(GX_DIR)/../cinema.h
	@mkdir -p $(BUILD_DIR)
	$(HOSTCC) -std=c11 -Wall -Wextra -Werror -pedantic -O2 $< -lm -o $(BUILD_DIR)/bake_cinema
	$(BUILD_DIR)/bake_cinema > $@.tmp
	mv $@.tmp $@
