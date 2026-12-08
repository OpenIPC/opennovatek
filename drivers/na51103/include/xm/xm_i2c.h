/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Xiongmai register-oriented I2C transfer description, shared by
 * XmComm_I2C_processReadWrite() (open_XmCommon), the GPIO-I2C bus driver
 * (open_XmGpioI2c) and its users (XmE2prom, XmPse, XmLT8612C), and by the
 * user-space ioctls of /dev/xm_gpioi2c and /dev/at24c16 (XmE2prom).
 *
 * The layout is ABI: it is what the vendor modules and libXmDvr use, with
 * pointer-sized data/msgs pointers and handle (AArch32 / AArch64 sizes are
 * given as 32 / 64).
 */
#ifndef XM_I2C_H
#define XM_I2C_H

#include <linux/types.h>
#include <nvt_abi.h>

/*
 * One register transaction (0x18 / 0x20 bytes).
 *
 * Write: START, dev_addr|W, [reg_addr[15:8] if reg_addr_bytes == 2],
 *        reg_addr[7:0], data[0..len-1], STOP.
 * Read:  START, dev_addr|W, [reg_addr[15:8]], reg_addr[7:0],
 *        repeated START, dev_addr|R, data[0..len-1] (ACK all but the last
 *        byte, NACK the last), STOP.
 * Afterwards the bus driver waits delay_us microseconds (only when
 * 1 <= delay_us < 20000 for writes, < 10000 for reads, as the vendor did).
 */
struct xm_i2c_msg {
	__u8  addr_bytes;	/* +0x00 device address length; callers set 1, unused */
	__u8  reserved0;	/* +0x01 */
	__u16 dev_addr;		/* +0x02 8-bit bus address, R/W bit clear; only bits 7..0 go on the bus */
	__u8  reg_addr_bytes;	/* +0x04 2: 16-bit register address (MSB first); else 8-bit */
	__u8  reserved1[3];	/* +0x05 */
	__u32 reg_addr;		/* +0x08 register (sub-)address */
	__u32 len;		/* +0x0c data length in bytes */
	__u8 *data;		/* +0x10 data buffer (user pointer in ioctls, kernel pointer in-kernel) */
	__u32 delay_us;		/* +0x14 / +0x18 settle time after this message, microseconds */
};

/*
 * A batch of messages for one bus handle (0x0c / 0x18 bytes). The handle is
 * pointer-sized as in the vendor build (its handles are kernel addresses);
 * ours are small numbers, and the bus drivers treat one above U32_MAX as
 * unknown.
 */
struct xm_i2c_rw {
	unsigned long handle;		/* +0x00 handle from XmGpioI2cApi_request() / XM_GPIOI2C_REQUEST */
	__u32 count;			/* +0x04 / +0x08 number of entries in msgs */
	struct xm_i2c_msg *msgs;	/* +0x08 / +0x10 array of count messages */
};

NVT_ABI_SIZE(struct xm_i2c_msg, 0x18, 0x20);
NVT_ABI_OFFSET(struct xm_i2c_msg, data, 0x10, 0x10);
NVT_ABI_OFFSET(struct xm_i2c_msg, delay_us, 0x14, 0x18);
NVT_ABI_SIZE(struct xm_i2c_rw, 0x0c, 0x18);
NVT_ABI_OFFSET(struct xm_i2c_rw, count, 0x04, 0x08);
NVT_ABI_OFFSET(struct xm_i2c_rw, msgs, 0x08, 0x10);

#endif /* XM_I2C_H */
