/* SPDX-License-Identifier: GPL-2.0 */
/*
 * User-space interface of /dev/xm_es8310 (open_XmEs8310.ko), the same as
 * the vendor XmEs8310.ko's.
 */
#ifndef XM_ES8310_H
#define XM_ES8310_H

#include <linux/ioctl.h>
#include <linux/types.h>

#define XM_ES8310_DEVICE	"/dev/xm_es8310"

/*
 * One register access. Only the low byte of each field is used; the device
 * address is ignored, the codec found at load time is always the target.
 * XM_ES8310_READ_REG replaces the low byte of .value and copies the whole
 * structure back.
 */
struct xm_es8310_reg {
	__u32 dev_addr;		/* 8-bit I2C address, 0x20 or 0x22 */
	__u32 reg;
	__u32 value;
};

#define XM_ES8310_READ_REG	_IOWR('H', 0, struct xm_es8310_reg)	/* 0xc00c4800 */
#define XM_ES8310_WRITE_REG	_IOW('H', 1, struct xm_es8310_reg)	/* 0x400c4801 */
#define XM_ES8310_INIT		_IO('H', 2)				/* 0x00004802 */

#endif
