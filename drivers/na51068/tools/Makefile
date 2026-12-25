# SPDX-License-Identifier: GPL-2.0
# Static user-space exercisers for the modules' character devices, to run on
# the board or under qemu-bench: one program per <name>.c here, plus the
# NA51103 ones whose device ABI NA51068 shares (SHARED).
CROSS_COMPILE ?= arm-linux-gnueabihf-
CC      := $(CROSS_COMPILE)gcc
NA51103 := ../../na51103
CFLAGS  += -std=gnu11 -Wall -Wextra -Werror -O2 -static -DCHIP_NA51068 -I../include -I$(NA51103)/include
SHARED  := nvt_vos log_vg dma_util vpd gs xm_video xm_e2prom flcd300 flcd200 vcap_ioctl lcd300mp nvtm_run nue2_run
TOOLS   := $(patsubst %.c,%,$(wildcard *.c)) $(SHARED)

all: $(TOOLS)

%: %.c
	$(CC) $(CFLAGS) -o $@ $<

$(SHARED): %: $(NA51103)/tools/%.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TOOLS)

.PHONY: all clean
