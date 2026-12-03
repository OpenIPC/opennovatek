# SPDX-License-Identifier: GPL-2.0
#
# Open replacements for the NA51068 (NT98321/NT98323) vendor kernel modules.
#
#   make KERNELDIR=/path/to/linux CROSS_COMPILE=arm-openipc-linux-musleabihf-
#   make test            # host unit tests, no kernel needed
#   make tools           # static user-space exercisers for the devices
#   make selftest        # the test modules under tests/ (SELFTESTS, after make)
#
# KERNELDIR is a built Linux 4.9.118 tree for NA51068: OpenIPC/linux branch
# novatek-nt9832x configured with OpenIPC's nt98323.generic.config (the
# firmware's output/build/linux-custom after a nt98321_lite/nt98323_lite
# build is one). Many modules compile sources from ../na51103 (see chip.mk).

KERNELDIR     ?= /lib/modules/$(shell uname -r)/build
CROSS_COMPILE ?= arm-linux-gnueabihf-
ARCH          ?= arm

SELFTESTS ?= $(patsubst tests/%/Kbuild,%,$(wildcard tests/*/Kbuild))

all:
	$(MAKE) -C $(KERNELDIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) M=$(CURDIR) modules

selftest:
	for t in $(SELFTESTS); do \
		$(MAKE) -C $(KERNELDIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) \
			M=$(CURDIR)/tests/$$t KBUILD_EXTRA_SYMBOLS=$(CURDIR)/Module.symvers modules || exit 1; \
	done

clean:
	$(MAKE) -C $(KERNELDIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) M=$(CURDIR) clean
	for t in $(SELFTESTS); do \
		$(MAKE) -C $(KERNELDIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) M=$(CURDIR)/tests/$$t clean; \
	done
	$(MAKE) -C tests clean
	$(MAKE) -C tools clean

test:
	$(MAKE) -C tests

tools:
	$(MAKE) -C tools CROSS_COMPILE=$(CROSS_COMPILE)

.PHONY: all clean test tools selftest
