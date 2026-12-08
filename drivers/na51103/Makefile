# SPDX-License-Identifier: GPL-2.0
#
# Open replacements for the NA51103 (NT98331/NT98332) vendor kernel modules.
#
#   make KERNELDIR=/path/to/linux CROSS_COMPILE=arm-openipc-linux-musleabihf-
#   make test            # host unit tests, no kernel needed
#   make tools           # static user-space exercisers for the devices
#   make selftest        # the test modules under tests/ (SELFTESTS, after make), for qemu-smoke.sh
#
#   make KERNELDIR=/path/to/linux-arm64 CROSS_COMPILE=aarch64-openipc-linux-musl-
#
# KERNELDIR is a built Linux 5.10 tree configured for NA51103, in AArch32
# (na51103_evb_defconfig_nor_release) or AArch64
# (na51103_a64_evb_defconfig_nor_release); ARCH follows CROSS_COMPILE.
# With only modules_prepare done, modpost cannot check unresolved symbols.

KERNELDIR     ?= /lib/modules/$(shell uname -r)/build
CROSS_COMPILE ?= arm-linux-gnueabihf-
ARCH          ?= $(if $(findstring aarch64,$(CROSS_COMPILE)),arm64,arm)

SELFTESTS := em_selftest
SELFTESTS += vcap_selftest
SELFTESTS += venc_selftest jpg_selftest venc_e2e
SELFTESTS += h26xdec_selftest
SELFTESTS += vpe_selftest osg_selftest dei_selftest
SELFTESTS += flcd300_selftest flcd200_selftest au_selftest wb_selftest hdmi_selftest
SELFTESTS += jpgview_selftest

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
