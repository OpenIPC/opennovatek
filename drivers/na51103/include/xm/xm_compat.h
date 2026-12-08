/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The Xiongmai board modules' 32-bit callers on the AArch64 kernel.
 *
 * The AArch32 layouts of the pointer-carrying structures (handles are
 * pointer-sized in the vendor ABI, see xm_gpio.h): the native AArch32
 * structures with every pointer / unsigned long field as a __u32. They
 * are plain fixed-width structures, so the AArch32 build, the host tests
 * and the AArch64 kernel all check the same sizes and offsets; only the
 * AArch64 kernel's compat handlers use them (nvt_compat.h).
 */
#ifndef XM_COMPAT_H
#define XM_COMPAT_H

#include <linux/ioctl.h>
#include <linux/types.h>
#include <nvt_abi.h>
#include <nvt_compat.h>
#include <xm/xm_gpio.h>
#include <xm/xm_gpioi2c.h>
#include <xm/xm_i2c.h>

/* a native command with the size field of the AArch32 structure t32 */
#define XM_IOC32(cmd, t32) \
	(((cmd) & ~(_IOC_SIZEMASK << _IOC_SIZESHIFT)) | \
	 ((sizeof(t32) & _IOC_SIZEMASK) << _IOC_SIZESHIFT))

struct xm_gpio_request32 {		/* struct xm_gpio_request */
	__u32 handle;
	__s32 group;
	__s32 num;
	char  owner[XM_GPIO_OWNER_LEN];
	__u32 demux_ctrl;
};

struct xm_gpio_value32 {		/* struct xm_gpio_value */
	__u32 handle;
	__u32 value;
};

struct xm_gpioi2c_request32 {		/* struct xm_gpioi2c_request */
	__u32 handle;
	__u32 speed;
	struct xm_gpio_request32 scl;
	struct xm_gpio_request32 sda;
};

struct xm_i2c_msg32 {			/* struct xm_i2c_msg */
	__u8  addr_bytes;
	__u8  reserved0;
	__u16 dev_addr;
	__u8  reg_addr_bytes;
	__u8  reserved1[3];
	__u32 reg_addr;
	__u32 len;
	__u32 data;			/* user pointer */
	__u32 delay_us;
};

struct xm_i2c_rw32 {			/* struct xm_i2c_rw */
	__u32 handle;
	__u32 count;
	__u32 msgs;			/* user pointer to count xm_i2c_msg32 */
};

struct xm_e2prom_request32 {		/* struct xm_e2prom_request */
	__u32 handle;
	struct xm_gpioi2c_request32 i2c;
	__u32 size;
	__u32 page_size;
	__u32 timeout_ms;
};

struct xm_e2prom_buf32 {		/* struct xm_e2prom_buf */
	__u8  dev_addr;
	__u8  reserved0[3];
	__u32 reg;
	__u32 data;			/* user pointer */
	__u32 len;
	__u32 reserved1;
};

struct xm_pse_reg32 {			/* struct xm_pse_reg */
	__u32 dev_addr;
	__u32 page;
	__u32 reg;
	__u32 data;			/* user pointer */
	__u32 len;
	__u32 reserved;
};

struct xm_pse_port_map32 {		/* struct xm_pse_port_map */
	__u32 count;
	__u32 ports;			/* user pointer to count __u32 */
};

/* the AArch32 numbers (the s32 values of the native NVT_ABI pins) */
NVT_ABI_SIZE(struct xm_gpio_request32, 0x20, 0x20);
NVT_ABI_OFFSET(struct xm_gpio_request32, owner, 0x0c, 0x0c);
NVT_ABI_OFFSET(struct xm_gpio_request32, demux_ctrl, 0x1c, 0x1c);
NVT_ABI_SIZE(struct xm_gpio_value32, 0x08, 0x08);
NVT_ABI_SIZE(struct xm_gpioi2c_request32, 0x48, 0x48);
NVT_ABI_OFFSET(struct xm_gpioi2c_request32, sda, 0x28, 0x28);
NVT_ABI_SIZE(struct xm_i2c_msg32, 0x18, 0x18);
NVT_ABI_OFFSET(struct xm_i2c_msg32, data, 0x10, 0x10);
NVT_ABI_OFFSET(struct xm_i2c_msg32, delay_us, 0x14, 0x14);
NVT_ABI_SIZE(struct xm_i2c_rw32, 0x0c, 0x0c);
NVT_ABI_SIZE(struct xm_e2prom_request32, 0x58, 0x58);
NVT_ABI_OFFSET(struct xm_e2prom_request32, size, 0x4c, 0x4c);
NVT_ABI_SIZE(struct xm_e2prom_buf32, 0x14, 0x14);
NVT_ABI_OFFSET(struct xm_e2prom_buf32, len, 0x0c, 0x0c);
NVT_ABI_SIZE(struct xm_pse_reg32, 0x18, 0x18);
NVT_ABI_OFFSET(struct xm_pse_reg32, len, 0x10, 0x10);
NVT_ABI_SIZE(struct xm_pse_port_map32, 0x08, 0x08);

#if NVT_HAVE_COMPAT
#include <linux/string.h>

static inline void xm_gpio_request_from32(struct xm_gpio_request *r,
					  const struct xm_gpio_request32 *r32)
{
	r->handle = r32->handle;
	r->group = r32->group;
	r->num = r32->num;
	memcpy(r->owner, r32->owner, sizeof(r->owner));
	r->demux_ctrl = r32->demux_ctrl;
}

/* our handles are small IDR numbers: they fit a 32-bit caller's field */
static inline void xm_gpio_request_to32(struct xm_gpio_request32 *r32,
					const struct xm_gpio_request *r)
{
	r32->handle = r->handle;
	r32->group = r->group;
	r32->num = r->num;
	memcpy(r32->owner, r->owner, sizeof(r32->owner));
	r32->demux_ctrl = r->demux_ctrl;
}

static inline void xm_gpioi2c_request_from32(struct xm_gpioi2c_request *r,
					     const struct xm_gpioi2c_request32 *r32)
{
	r->handle = r32->handle;
	r->speed = r32->speed;
	xm_gpio_request_from32(&r->scl, &r32->scl);
	xm_gpio_request_from32(&r->sda, &r32->sda);
}

static inline void xm_gpioi2c_request_to32(struct xm_gpioi2c_request32 *r32,
					   const struct xm_gpioi2c_request *r)
{
	r32->handle = r->handle;
	r32->speed = r->speed;
	xm_gpio_request_to32(&r32->scl, &r->scl);
	xm_gpio_request_to32(&r32->sda, &r->sda);
}

#endif /* NVT_HAVE_COMPAT */

#endif /* XM_COMPAT_H */
