# SPDX-License-Identifier: GPL-2.0
# Host unit tests: each <name>_test.c is a program that includes the
# hardware-independent part of a driver and exits non-zero on failure.
# The NA51103 tests cover the code shared with NA51103 (make -C ../../na51103 test);
# these cover what is NA51068's own. host.h is NA51103's.
CC      ?= cc
NA51103 := ../../na51103
CFLAGS  += -std=gnu11 -Wall -Wextra -Werror -O1 -g -I../include -I$(NA51103)/include -I$(NA51103)/tests -I.
TESTS   := $(patsubst %.c,%,$(wildcard *_test.c))

all: $(TESTS)
	@set -e; for t in $(TESTS); do echo "  RUN  $$t"; ./$$t; done

%_test: %_test.c $(wildcard ../*/*.[ch] ../include/*/*.h ../include/*.h) $(NA51103)/tests/host.h \
	  $(NA51103)/include/kdrv_videoprocess/dei_motion_abi.h
	$(CC) $(CFLAGS) -o $@ $<

# vpd68_uaccess_test: kernel headers from NA51103's tests/vpd_host (a
# simulated user/kernel address space, no way to raise the limit)
vpd68_uaccess_test: CFLAGS += -I$(NA51103)/tests/vpd_host
vpd68_uaccess_test: $(wildcard $(NA51103)/tests/vpd_host/*.h $(NA51103)/tests/vpd_host/linux/*.h $(NA51103)/vpd/*.[ch])

clean:
	rm -f $(TESTS)

.PHONY: all clean
