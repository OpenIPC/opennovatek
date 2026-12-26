# SPDX-License-Identifier: GPL-2.0
#
# Open replacements for the NA51089 (NT98562/NT98566) vendor kernel modules.
#
#   make KERNELDIR=/path/to/linux CROSS_COMPILE=arm-openipc-linux-musleabihf-
#
# KERNELDIR is a built Linux 4.19.91 tree for NA51089: OpenIPC/linux branch
# novatek-nt9856x (the firmware's output/build/linux-custom after a
# nt98562/nt98566 build is one). The modules compile sources from ../na51103
# (see chip.mk).

KERNELDIR     ?= /lib/modules/$(shell uname -r)/build
CROSS_COMPILE ?= arm-linux-gnueabihf-
ARCH          ?= arm

all:
	$(MAKE) -C $(KERNELDIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) M=$(CURDIR) modules

clean:
	$(MAKE) -C $(KERNELDIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) M=$(CURDIR) clean

.PHONY: all clean
