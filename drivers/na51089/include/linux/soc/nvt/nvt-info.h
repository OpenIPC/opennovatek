/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51103's <linux/soc/nvt/nvt-info.h> on NA51089. The 4.19 kernel keeps
 * its nvt_get_time() static, so the microsecond timestamp is read from the
 * counter of timer 0, which the kernel maps at boot.
 */
#ifndef _NA51089_NVT_INFO_H
#define _NA51089_NVT_INFO_H

#include <linux/io.h>
#include <plat/hardware.h>

#define NA51089_TIMER_TM0_CNT	0x108

static inline unsigned long nvt_get_time(void)
{
	return readl((void __iomem *)(NVT_TIMER_BASE_VIRT + NA51089_TIMER_TM0_CNT));
}

#endif
