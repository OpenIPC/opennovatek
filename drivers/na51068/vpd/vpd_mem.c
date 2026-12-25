// SPDX-License-Identifier: GPL-2.0
/*
 * Shared with NA51103. kcompat.h pulls in <linux/mm.h> on 4.9, which
 * declares the kernel's mem_init(): rename the file's table pointer.
 */
#define mem_init vpd_mem_init_tbl
#include "../../na51103/vpd/vpd_mem.c"
