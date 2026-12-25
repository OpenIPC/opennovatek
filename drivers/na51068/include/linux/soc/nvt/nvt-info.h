/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51103's <linux/soc/nvt/nvt-info.h> on NA51068: nvt_get_time(), the
 * microsecond timestamp, is the 4.9 kernel's get_nvt_jiffies_us() here.
 */
#ifndef _NA51068_NVT_INFO_H
#define _NA51068_NVT_INFO_H

/* plat-na51068/nvt_jiffies.c */
unsigned long get_nvt_jiffies_us(void);

static inline unsigned long nvt_get_time(void)
{
	return get_nvt_jiffies_us();
}

#endif
