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

# vpd_uaccess_test: kernel headers from vpd_host/ (a simulated user/kernel
# address space, no way to raise the limit)
vpd_uaccess_test: CFLAGS += -Ivpd_host
vpd_uaccess_test: $(wildcard vpd_host/*.h vpd_host/linux/*.h)

clean:
	rm -f $(TESTS)

.PHONY: all clean

# open_kdrv_jpgdec: the IJG library is many files with clashing static
# names, so it is linked rather than included, built with kernel-header
# shims (kdrv_jpgdec_host/) and its own warning level, under ASan/UBSan
# (IJG shifts signed bit buffers on purpose; the kernel builds with -fwrapv).
JPGDEC_SRC := $(filter-out ../kdrv_jpgdec/sw_dec_proc.c ../kdrv_jpgdec/jpgdec_main.c \
	../kdrv_jpgdec/%.mod.c,$(wildcard ../kdrv_jpgdec/*.c))
kdrv_jpgdec_test: kdrv_jpgdec_test.c kdrv_jpgdec_data.h $(JPGDEC_SRC) $(wildcard ../kdrv_jpgdec/*.h) host.h
	$(CC) -std=gnu11 -O1 -g -w -fsanitize=address,undefined -fno-sanitize-recover=undefined \
		-fno-sanitize=shift -fwrapv \
		-D__LINUX -Ikdrv_jpgdec_host -I../include -I../kdrv_jpgdec \
		-o $@ $(JPGDEC_SRC) $(filter-out -Werror,$(CFLAGS)) -Werror=implicit-function-declaration kdrv_jpgdec_test.c
