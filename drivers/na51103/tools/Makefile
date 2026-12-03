# SPDX-License-Identifier: GPL-2.0
# Static user-space exercisers for the modules' character devices, to run on
# the board or under qemu-bench: one program per <name>.c.
CROSS_COMPILE ?= arm-linux-gnueabihf-
CC      := $(CROSS_COMPILE)gcc
CFLAGS  += -std=gnu11 -Wall -Wextra -Werror -O2 -static -I../include
TOOLS   := $(patsubst %.c,%,$(wildcard *.c))

all: $(TOOLS)

%: %.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TOOLS)

.PHONY: all clean
