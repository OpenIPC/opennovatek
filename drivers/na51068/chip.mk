# SPDX-License-Identifier: GPL-2.0
#
# Included by every module Kbuild here: NA51068 (Linux 4.9) build flags.
#
# Sources shared with NA51103 stay in ../na51103/<module>/ and are compiled
# here through one-line wrappers (#include "../../na51103/<module>/x.c"), so
# the objects land in this tree and the NA51103 tree is not touched.
# Headers: ours (include/) first, then NA51103's, then stubs for kernel
# headers that 4.9 does not have yet (after the kernel's own paths).
# kcompat.h maps the 5.10 interfaces the shared sources use onto 4.9.
NA51068_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
NA51103_DIR := $(abspath $(NA51068_DIR)/../na51103)
KCOMPAT_DIR := $(abspath $(NA51068_DIR)/../common/kcompat)

ccflags-y += -include $(KCOMPAT_DIR)/kcompat.h
ccflags-y += -I$(NA51068_DIR)/include -I$(NA51103_DIR)/include -I$(KCOMPAT_DIR)/include
ccflags-y += -DCHIP_NA51068 -Werror
# 4.9's module_init() predates GCC's attribute copying, and its Makefile does
# not yet turn off the packed-member warning that newer kernels disable.
ccflags-y += -Wno-missing-attributes -Wno-address-of-packed-member
