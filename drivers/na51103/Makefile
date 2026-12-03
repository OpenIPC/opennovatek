# SPDX-License-Identifier: GPL-2.0
#
# Open replacements for the NA51103 (NT98331/NT98332) vendor kernel modules.
#
#   make KERNELDIR=/path/to/linux CROSS_COMPILE=arm-openipc-linux-musleabihf-
#   make test            # host unit tests, no kernel needed
#   make tools           # static user-space exercisers for the devices
#   make selftest        # tests/em_selftest/em_selftest.ko, tests/vcap_selftest/vcap_selftest.ko
#                        # (after make), for qemu-smoke.sh
#
# KERNELDIR is a built Linux 5.10 tree configured for NA51103 in AArch32
# (na51103_evb_defconfig_release from the NS02501 SDK); with only
# modules_prepare done, modpost cannot check unresolved symbols.

KERNELDIR     ?= /lib/modules/$(shell uname -r)/build
CROSS_COMPILE ?= arm-linux-gnueabihf-
ARCH          ?= arm

all:
	$(MAKE) -C $(KERNELDIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) M=$(CURDIR) modules

selftest:
	$(MAKE) -C $(KERNELDIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) \
		M=$(CURDIR)/tests/em_selftest KBUILD_EXTRA_SYMBOLS=$(CURDIR)/Module.symvers modules
	$(MAKE) -C $(KERNELDIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) \
		M=$(CURDIR)/tests/vcap_selftest KBUILD_EXTRA_SYMBOLS=$(CURDIR)/Module.symvers modules

clean:
	$(MAKE) -C $(KERNELDIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) M=$(CURDIR) clean
	$(MAKE) -C $(KERNELDIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) M=$(CURDIR)/tests/em_selftest clean
	$(MAKE) -C $(KERNELDIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) M=$(CURDIR)/tests/vcap_selftest clean
	$(MAKE) -C tests clean
	$(MAKE) -C tools clean

test:
	$(MAKE) -C tests

tools:
	$(MAKE) -C tools CROSS_COMPILE=$(CROSS_COMPILE)

.PHONY: all clean test tools selftest
