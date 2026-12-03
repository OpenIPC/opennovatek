# SPDX-License-Identifier: GPL-2.0
# Host unit tests: each <name>_test.c is a program that includes the
# hardware-independent part of a driver and exits non-zero on failure.
CC      ?= cc
CFLAGS  += -std=gnu11 -Wall -Wextra -Werror -O1 -g -I../include -I.
TESTS   := $(patsubst %.c,%,$(wildcard *_test.c))

all: $(TESTS)
	@set -e; for t in $(TESTS); do echo "  RUN  $$t"; ./$$t; done

%_test: %_test.c $(wildcard ../*/*.[ch]) host.h
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TESTS)

.PHONY: all clean
