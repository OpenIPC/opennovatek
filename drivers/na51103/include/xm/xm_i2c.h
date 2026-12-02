/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Xiongmai register-oriented I2C transfer description, shared by
 * XmComm_I2C_processReadWrite() (open_XmCommon), the GPIO-I2C bus driver
 * (open_XmGpioI2c) and its users (XmE2prom, XmPse, XmLT8612C), and by the
 * user-space ioctls of /dev/xm_gpioi2c and /dev/at24c16 (XmE2prom).
 *
 * The layout is ABI: it is what the vendor modules and libXmDvr use on
 * AArch32 (4-byte pointers).
 */
#ifndef XM_I2C_H
#define XM_I2C_H

#include <linux/types.h>

/*
 * One register transaction (0x18 bytes).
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
	__u32 delay_us;		/* +0x14 settle time after this message, microseconds */
};

/* A batch of messages for one bus handle (0x0c bytes). */
struct xm_i2c_rw {
	__u32 handle;			/* +0x00 handle from XmGpioI2cApi_request() / XM_GPIOI2C_REQUEST */
	__u32 count;			/* +0x04 number of entries in msgs */
	struct xm_i2c_msg *msgs;	/* +0x08 array of count messages */
};

#if defined(__arm__) && !defined(__aarch64__)
_Static_assert(sizeof(struct xm_i2c_msg) == 0x18, "xm_i2c_msg is ABI");
_Static_assert(sizeof(struct xm_i2c_rw) == 0x0c, "xm_i2c_rw is ABI");
#endif

#endif /* XM_I2C_H */
