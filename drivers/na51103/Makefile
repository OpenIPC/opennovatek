# SPDX-License-Identifier: GPL-2.0
#
# Open replacements for the NA51103 (NT98331/NT98332) vendor kernel modules.
#
#   make KERNELDIR=/path/to/linux CROSS_COMPILE=arm-openipc-linux-musleabihf-
#   make test            # host unit tests, no kernel needed
#   make tools           # static user-space exercisers for the devices
#
# KERNELDIR is a built Linux 5.10 tree configured for NA51103 in AArch32
# (na51103_evb_defconfig_release from the NS02501 SDK); with only
# modules_prepare done, modpost cannot check unresolved symbols.

KERNELDIR     ?= /lib/modules/$(shell uname -r)/build
CROSS_COMPILE ?= arm-linux-gnueabihf-
ARCH          ?= arm

all:
	$(MAKE) -C $(KERNELDIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) M=$(CURDIR) modules

clean:
	$(MAKE) -C $(KERNELDIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) M=$(CURDIR) clean
	$(MAKE) -C tests clean
	$(MAKE) -C tools clean

test:
	$(MAKE) -C tests

tools:
	$(MAKE) -C tools CROSS_COMPILE=$(CROSS_COMPILE)

.PHONY: all clean test tools
