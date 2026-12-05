/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_XmE2prom: AT24C04/08/16-style EEPROM on an XM GPIO-I2C bus (vendor
 * module XmE2prom.ko), /dev/at24c16.
 *
 * Two user interfaces, both kept from the vendor:
 *  - handle based (magic 'E'): request a bus + geometry, then read/write
 *    with struct xm_i2c_rw batches whose reg_addr is the byte address in
 *    the EEPROM;
 *  - "old type" ioctls with raw command numbers 7..13 that always use the
 *    pins from the module parameters g_aSCL/g_aSDA and a 1 KiB 24C08
 *    geometry. libXMcrypto.so (Sofia's licence/HWID store) uses 7, 8, 10
 *    and 13.
 *
 * Byte addresses above 0xff select the 256-byte block through bits 3..1 of
 * the bus address (A10..A8), as AT24C04/08/16 do.
 *
 * All structures are ABI (AArch32, 4-byte pointers).
 */
#ifndef XM_E2PROM_H
#define XM_E2PROM_H

#include <linux/types.h>
#include <linux/ioctl.h>
#include <xm/xm_gpioi2c.h>
#include <xm/xm_i2c.h>
#include <nvt_abi.h>

#define XM_E2PROM_DEV_NAME	"at24c16"

/*
 * XM_E2PROM_REQUEST argument and XmE2promApi_request() request
 * (0x58 / 0x78). The handle is pointer-sized as in the vendor build (see
 * xm_gpio.h).
 */
struct xm_e2prom_request {
	unsigned long handle;		/* +0x00 out: nonzero EEPROM handle */
	struct xm_gpioi2c_request i2c;	/* +0x04 / +0x08 bus pins and speed (xm_gpioi2c.h) */
	__u32 size;			/* +0x4c / +0x68 device size in bytes (1..2048) */
	__u32 page_size;		/* +0x50 / +0x6c write page, power of two 1..256 */
	__u32 timeout_ms;		/* +0x54 / +0x70 write-cycle ACK polling limit */
};

/* Old type 7/8: one byte (0x0c). Only the low byte of dev_addr is used. */
struct xm_e2prom_byte {
	__u8  dev_addr;			/* +0x00 8-bit bus address, 0xa0 */
	__u8  reserved0[3];
	__u32 reg;			/* +0x04 byte address */
	__u8  data;			/* +0x08 in (7) / out (8) */
	__u8  reserved1[3];
};

/* Old type 9/10: up to 1 KiB inline (0x410). */
struct xm_e2prom_page {
	__u8  dev_addr;			/* +0x000 */
	__u8  reserved0[3];
	__u32 reg;			/* +0x004 */
	__u8  data[1024];		/* +0x008 */
	__u32 len;			/* +0x408 in: 1..1024; 10 writes back the length read */
	__u32 reserved1;		/* +0x40c */
};

/* Old type 11: page write of up to 256 bytes inline (0x10c). */
struct xm_e2prom_page256 {
	__u32 dev_addr;			/* +0x000 low byte used */
	__u32 reg;			/* +0x004 */
	__u32 len;			/* +0x008 1..256 */
	__u8  data[256];		/* +0x00c */
};

/* Old type 12/13: user buffer (0x14 / 0x18). */
struct xm_e2prom_buf {
	__u8  dev_addr;			/* +0x00 */
	__u8  reserved0[3];
	__u32 reg;			/* +0x04 */
	__u8 *data;			/* +0x08 user buffer */
	__u32 len;			/* +0x0c / +0x10 1..2048 */
	__u32 reserved1;		/* +0x10 / +0x14 */
};

#define XM_E2PROM_MAGIC			'E'
/* _IOW although the structure is written back with the handle (vendor ABI) */
#define XM_E2PROM_REQUEST		_IOW(XM_E2PROM_MAGIC, 1, struct xm_e2prom_request)	/* 0x40584501 / 0x40784501 */
/* the argument is a pointer-sized handle, the size field 4 in both builds */
#define XM_E2PROM_CANCEL_REQUEST	_IOW(XM_E2PROM_MAGIC, 2, __u32)			/* 0x40044502 */
#define XM_E2PROM_READ			_IOWR(XM_E2PROM_MAGIC, 3, struct xm_i2c_rw)	/* 0xc00c4503 / 0xc0184503 */
#define XM_E2PROM_WRITE			_IOW(XM_E2PROM_MAGIC, 4, struct xm_i2c_rw)	/* 0x400c4504 / 0x40184504 */

/* Old type commands: plain numbers, no _IOC encoding. */
#define XM_E2PROM_OLD_WRITE_BYTE	7	/* struct xm_e2prom_byte */
#define XM_E2PROM_OLD_READ_BYTE		8	/* struct xm_e2prom_byte, copied back */
#define XM_E2PROM_OLD_WRITE_PAGE	9	/* struct xm_e2prom_page */
#define XM_E2PROM_OLD_READ_PAGE		10	/* struct xm_e2prom_page, copied back */
#define XM_E2PROM_OLD_WRITE_PAGE256	11	/* struct xm_e2prom_page256 */
#define XM_E2PROM_OLD_WRITE_BUF		12	/* struct xm_e2prom_buf */
#define XM_E2PROM_OLD_READ_BUF		13	/* struct xm_e2prom_buf */

NVT_ABI_SIZE(struct xm_e2prom_request, 0x58, 0x78);
NVT_ABI_OFFSET(struct xm_e2prom_request, i2c, 0x04, 0x08);
NVT_ABI_OFFSET(struct xm_e2prom_request, size, 0x4c, 0x68);
NVT_ABI_OFFSET(struct xm_e2prom_request, timeout_ms, 0x54, 0x70);
NVT_ABI_SIZE(struct xm_e2prom_byte, 0x0c, 0x0c);
NVT_ABI_SIZE(struct xm_e2prom_page, 0x410, 0x410);
NVT_ABI_SIZE(struct xm_e2prom_page256, 0x10c, 0x10c);
NVT_ABI_SIZE(struct xm_e2prom_buf, 0x14, 0x18);
NVT_ABI_OFFSET(struct xm_e2prom_buf, len, 0x0c, 0x10);
NVT_ABI_VALUE(XM_E2PROM_REQUEST, 0x40584501, 0x40784501);
NVT_ABI_VALUE(XM_E2PROM_CANCEL_REQUEST, 0x40044502, 0x40044502);
NVT_ABI_VALUE(XM_E2PROM_READ, 0xc00c4503, 0xc0184503);
NVT_ABI_VALUE(XM_E2PROM_WRITE, 0x400c4504, 0x40184504);

#ifdef __KERNEL__

/*
 * Get an EEPROM handle for the bus and geometry in req (caller-allocated,
 * read and written: req->handle and the bus/pin handles in req->i2c are
 * set). An EEPROM already requested on the same SCL/SDA pins is returned
 * as is (no reference count, geometry of the first request). fixed is
 * passed to XmGpioI2cApi_request(). Returns 0, -EINVAL (bad geometry),
 * -ENOMEM or the bus request's error. Process context.
 */
int XmE2promApi_request(struct xm_e2prom_request *req, int fixed);

/* Release an EEPROM handle and its bus. 0 or -ENOENT. Process context. */
int XmE2promApi_cancelRequest(unsigned long handle);

/*
 * Read/write rw->count messages on EEPROM rw->handle (kernel pointers).
 * Per message: dev_addr = 8-bit base address (0xa0), reg_addr = byte
 * address (0..size-1), len, data, delay_us; reg_addr_bytes and
 * addr_bytes are ignored. Reads are cut at the end of the device and the
 * message's len is updated; writes are split at page boundaries and each
 * page is followed by ACK polling (timeout_ms). A write past the end is
 * -EINVAL. Returns 0, -ENOENT, -EINVAL, or -ETIMEDOUT (write cycle).
 * Process context; operations are serialised.
 */
int XmE2promApi_read(struct xm_i2c_rw *rw);
int XmE2promApi_write(struct xm_i2c_rw *rw);

/* Compatibility: init() does nothing, destroy() releases every handle. */
int XmE2promApi_init(void);
int XmE2promApi_destroy(void);

#endif /* __KERNEL__ */

#endif /* XM_E2PROM_H */
