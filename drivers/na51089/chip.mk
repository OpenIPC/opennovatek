# SPDX-License-Identifier: GPL-2.0
#
# Included by every module Kbuild here: NA51089 (Linux 4.19) build flags.
#
# Sources shared with NA51103 stay in ../na51103/<module>/ and are compiled
# here through one-line wrappers (#include "../../na51103/<module>/x.c").
# Headers: ours (include/) first, then NA51103's, then stubs for kernel
# headers that 4.19 does not have yet (after the kernel's own paths).
# kcompat.h maps the 5.10 interfaces the shared sources use onto 4.19.
NA51089_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
NA51103_DIR := $(abspath $(NA51089_DIR)/../na51103)
KCOMPAT_DIR := $(abspath $(NA51089_DIR)/../common/kcompat)

ccflags-y += -include $(KCOMPAT_DIR)/kcompat.h
ccflags-y += -I$(NA51089_DIR)/include -I$(NA51103_DIR)/include -I$(KCOMPAT_DIR)/include
ccflags-y += -DCHIP_NA51089 -Werror
