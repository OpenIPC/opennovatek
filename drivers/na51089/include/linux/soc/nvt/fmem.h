/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51103's <linux/soc/nvt/fmem.h> on NA51089. The 4.19 kernel has the same
 * fmem interface as NA51068's 4.9 (<mach/fmem.h>, CMA areas only,
 * fmem_dcache_sync_by_cpu()), so NA51068's glue is used as it is.
 */
#ifndef _NA51089_SOC_NVT_FMEM_H
#define _NA51089_SOC_NVT_FMEM_H

#include "../../../../../na51068/include/linux/soc/nvt/fmem.h"

#endif
