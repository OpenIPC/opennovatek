# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Open HDAL user library: libhdal.so and libhdal.a.
#
#   make CROSS_COMPILE=arm-openipc-linux-musleabihf-        # ARMv7
#   make CROSS_COMPILE=aarch64-openipc-linux-musl-          # AArch64
#   make test                                               # host unit tests
#   make test HOSTCC="arm-linux-gnueabihf-gcc -static"      # + the AArch32 layout checks
#   make tools                                              # tools/hdal-*
#   make install DESTDIR=/path/to/rootfs PREFIX=/usr
#
# CHIPARCH selects the chip: its kernel interface (src/$(CHIPARCH)) and the
# few public header values that differ (include/hd_chip.h): na51103 (NT98331,
# NT98332, NT98631, NT98632; the default) or na51068 (NT98321, NT98323), which
# builds src/na51103's sources too (one-line wrappers in src/na51068).
# Plain C99 + POSIX, no width assumptions: the same sources build for 32-
# and 64-bit targets, against musl or glibc.

CROSS_COMPILE	?=
CC		:= $(CROSS_COMPILE)gcc
AR		:= $(CROSS_COMPILE)ar
CHIPARCH	?= na51103
PREFIX		?= /usr
DESTDIR		?=
O		?= build

VERSION_MAJOR	:= 0
VERSION		:= 0.1.0

WARN		:= -Wall -Wextra -Werror -Wno-unused-parameter -Wshadow \
		   -Wstrict-prototypes -Wmissing-prototypes -Wpointer-arith
CFLAGS		?= -O2 -g
HD_CHIP		:= HD_CHIP_$(shell echo $(CHIPARCH) | tr a-z A-Z)
CHIP_FLAGS	:= -DHD_CHIP=$(HD_CHIP) -DHDAL_CHIPARCH=\"$(CHIPARCH)\"
CFLAGS		+= -std=gnu99 $(WARN) -fPIC -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -pthread \
		   -Iinclude -Isrc -Isrc/$(CHIPARCH) -Isrc/na51103 $(CHIP_FLAGS) -DLIBHDAL_VERSION=\"$(VERSION)\"
LDFLAGS		?=
LDLIBS		:= -pthread

SRCS		:= $(wildcard src/*.c) $(wildcard src/$(CHIPARCH)/*.c)
OBJS		:= $(SRCS:%.c=$(O)/%.o)
HDRS		:= $(wildcard include/*.h)

SONAME		:= libhdal.so.$(VERSION_MAJOR)

all: $(O)/libhdal.so $(O)/libhdal.a

# The build's configuration (chip, compilers, flags), rewritten only when it
# changes: everything in $(O) depends on it, so building another chip or
# with another toolchain in the same directory rebuilds it all.
CONFIG		:= $(CHIPARCH) | $(CC) | $(CFLAGS) | $(HOSTCC)
$(O)/.config: FORCE
	@mkdir -p $(O)
	@echo '$(CONFIG)' | cmp -s - $@ || echo '$(CONFIG)' > $@

$(O)/%.o: %.c $(HDRS) $(wildcard src/*.h src/*/*.h) $(O)/.config
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# made afresh: ar would keep members of an earlier configuration
$(O)/libhdal.a: $(OBJS)
	rm -f $@
	$(AR) rcs $@ $^

$(O)/libhdal.so: $(OBJS) $(O)/.config
	$(CC) -shared -Wl,-soname,$(SONAME) -Wl,--no-undefined $(LDFLAGS) -o $@ $(OBJS) $(LDLIBS)

# Host unit tests: the logic that needs no hardware (graph and pool encoding,
# frame size maths, id parsing), against a fake ioctl layer. Native compiler.
HOSTCC		?= gcc
TEST_CFLAGS	:= -std=gnu99 $(WARN) -O1 -g -D_GNU_SOURCE -pthread -Iinclude -Isrc \
		   -Isrc/$(CHIPARCH) -Isrc/na51103 $(CHIP_FLAGS) -DLIBHDAL_VERSION=\"$(VERSION)\" \
		   -DHDAL_HOST_TEST
# the tests of a chip: tests/*_test.c (NA51103's fake kernel), tests/<chiparch>/*_test.c
ifeq ($(CHIPARCH),na51103)
TESTS		:= $(patsubst tests/%.c,$(O)/host/%,$(wildcard tests/*_test.c))
else
TESTS		:= $(patsubst tests/$(CHIPARCH)/%.c,$(O)/host/%,$(wildcard tests/$(CHIPARCH)/*_test.c))
endif

$(O)/host/%: tests/%.c tests/fake_sys.c $(SRCS) $(HDRS) $(wildcard tests/*.h src/*.h src/*/*.h) $(O)/.config
	@mkdir -p $(dir $@)
	$(HOSTCC) $(TEST_CFLAGS) -o $@ $< $(filter-out src/hd_sys.c,$(SRCS)) tests/fake_sys.c -pthread

# a chip's own tests bring their own system calls
$(O)/host/%: tests/$(CHIPARCH)/%.c $(SRCS) $(HDRS) $(wildcard tests/*.h tests/$(CHIPARCH)/*.h src/*.h src/*/*.h) $(O)/.config
	@mkdir -p $(dir $@)
	$(HOSTCC) $(TEST_CFLAGS) -o $@ $< $(filter-out src/hd_sys.c,$(SRCS)) -pthread

# each against a fake kernel of either vpd build (FAKE_VPD_BUILD; only AArch32 tells them apart)
test: $(TESTS)
	@set -e; for t in $(TESTS); do for b in v2.132 v2.132-xm v2.133; do echo "== $$t ($$b)"; FAKE_VPD_BUILD=$$b $$t; done; done

# Test programs (public API only), statically linked against libhdal.a.
tools: $(O)/hdal-play $(O)/hdal-enc $(O)/hdal-cap $(O)/hdal-vout $(O)/hdal-audio $(O)/hdal-gfx $(O)/hdal-osg $(O)/hdal-common

$(O)/hdal-%: tools/hdal-%.c tools/hdal-base.h $(O)/libhdal.a $(HDRS) $(O)/.config
	$(CC) -std=gnu99 -O2 $(WARN) -Iinclude -DHD_CHIP=$(HD_CHIP) -o $@ $< $(O)/libhdal.a -static -pthread -lm

install: all
	install -d $(DESTDIR)$(PREFIX)/lib $(DESTDIR)$(PREFIX)/include/hdal
	install -m 0755 $(O)/libhdal.so $(DESTDIR)$(PREFIX)/lib/libhdal.so.$(VERSION)
	ln -sf libhdal.so.$(VERSION) $(DESTDIR)$(PREFIX)/lib/$(SONAME)
	ln -sf $(SONAME) $(DESTDIR)$(PREFIX)/lib/libhdal.so
	install -m 0644 $(O)/libhdal.a $(DESTDIR)$(PREFIX)/lib/
	install -m 0644 $(HDRS) $(DESTDIR)$(PREFIX)/include/hdal/
	sed -i 's/^#define HD_CHIP HD_CHIP_NA51103$$/#define HD_CHIP $(HD_CHIP)/' $(DESTDIR)$(PREFIX)/include/hdal/hd_chip.h

clean:
	rm -rf $(O)

FORCE:

.PHONY: all test tools install clean FORCE
