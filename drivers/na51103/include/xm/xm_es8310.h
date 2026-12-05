/* SPDX-License-Identifier: GPL-2.0 */
/*
 * User-space interface of /dev/xm_es8310 (open_XmEs8310.ko), the same as
 * the vendor XmEs8310.ko's.
 */
#ifndef XM_ES8310_H
#define XM_ES8310_H

#include <linux/ioctl.h>
#include <linux/types.h>
#include <nvt_abi.h>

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

NVT_ABI_SIZE(struct xm_es8310_reg, 12, 12);

/*
 * The size field of the register ioctls is not the structure's in the
 * AArch64 vendor build: its module compares against 0xc0084800 /
 * 0x40084801 and still copies 12 bytes (a newer header that encodes 8).
 * The 64-bit App only issues XM_ES8310_INIT.
 */
#define XM_ES8310_REG_IOC_SIZE	NVT_ABI(sizeof(struct xm_es8310_reg), 8)

#define XM_ES8310_READ_REG	_IOC(_IOC_READ | _IOC_WRITE, 'H', 0, XM_ES8310_REG_IOC_SIZE)	/* 0xc00c4800 / 0xc0084800 */
#define XM_ES8310_WRITE_REG	_IOC(_IOC_WRITE, 'H', 1, XM_ES8310_REG_IOC_SIZE)		/* 0x400c4801 / 0x40084801 */
#define XM_ES8310_INIT		_IO('H', 2)							/* 0x00004802 */

NVT_ABI_VALUE(XM_ES8310_READ_REG, 0xc00c4800, 0xc0084800);
NVT_ABI_VALUE(XM_ES8310_WRITE_REG, 0x400c4801, 0x40084801);

#endif
