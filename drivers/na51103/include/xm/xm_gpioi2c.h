/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_XmGpioI2c: bit-banged I2C master on two XM GPIOs (vendor module
 * XmGpioI2c.ko), /dev/xm_gpioi2c. Used by XmE2prom, XmPse, XmLT8612C.
 *
 * The lines are driven open-drain style: '1' = pin switched to input (the
 * external pull-up raises it), '0' = output low. No clock stretching.
 * Bit timing (busy-waits): standard speed 5 us before / 4 us after the SCL
 * rising edge (~100 kHz), fast speed 2 us / 1 us. Each byte (8 bits + ACK)
 * is clocked with local interrupts off.
 *
 * Structures and ioctl numbers are the vendor ABI.
 */
#ifndef XM_GPIOI2C_H
#define XM_GPIOI2C_H

#include <linux/types.h>
#include <linux/ioctl.h>
#include <xm/xm_gpio.h>
#include <xm/xm_i2c.h>

#define XM_GPIOI2C_DEV_NAME	"xm_gpioi2c"

#define XM_GPIOI2C_SPEED_STANDARD	0	/* any nonzero value selects fast timing */
#define XM_GPIOI2C_SPEED_FAST		1

/*
 * XM_GPIOI2C_REQUEST argument and XmGpioI2cApi_request() request
 * (0x48 / 0x60). The handle is pointer-sized as in the vendor build (see
 * xm_gpio.h); ours fit in 32 bits.
 */
struct xm_gpioi2c_request {
	unsigned long handle;		/* +0x00 out: nonzero bus handle */
	__u32 speed;			/* +0x04 / +0x08 XM_GPIOI2C_SPEED_* */
	struct xm_gpio_request scl;	/* +0x08 / +0x10 group/num/owner/demux_ctrl in, handle out */
	struct xm_gpio_request sda;	/* +0x28 / +0x38 likewise */
};

NVT_ABI_SIZE(struct xm_gpioi2c_request, 0x48, 0x60);
NVT_ABI_OFFSET(struct xm_gpioi2c_request, speed, 0x04, 0x08);
NVT_ABI_OFFSET(struct xm_gpioi2c_request, scl, 0x08, 0x10);
NVT_ABI_OFFSET(struct xm_gpioi2c_request, sda, 0x28, 0x38);

#define XM_GPIOI2C_MAGIC		'I'
#define XM_GPIOI2C_REQUEST		_IOWR(XM_GPIOI2C_MAGIC, 1, struct xm_gpioi2c_request)	/* 0xc0484901 / 0xc0604901 */
#define XM_GPIOI2C_CANCEL_REQUEST	_IOW(XM_GPIOI2C_MAGIC, 2, unsigned long)		/* 0x40044902 / 0x40084902 */
#define XM_GPIOI2C_READ			_IOWR(XM_GPIOI2C_MAGIC, 3, struct xm_i2c_rw)		/* 0xc00c4903 / 0xc0184903 */
#define XM_GPIOI2C_WRITE		_IOW(XM_GPIOI2C_MAGIC, 4, struct xm_i2c_rw)		/* 0x400c4904 / 0x40184904 */

NVT_ABI_VALUE(XM_GPIOI2C_REQUEST, 0xc0484901, 0xc0604901);
NVT_ABI_VALUE(XM_GPIOI2C_CANCEL_REQUEST, 0x40044902, 0x40084902);
NVT_ABI_VALUE(XM_GPIOI2C_READ, 0xc00c4903, 0xc0184903);
NVT_ABI_VALUE(XM_GPIOI2C_WRITE, 0x400c4904, 0x40184904);

#ifdef __KERNEL__

/*
 * Get a bus handle for the SCL/SDA pins in req.
 *
 * req: caller-allocated, read and written: req->handle, req->scl.handle and
 *	req->sda.handle are set on success.
 * fixed: passed on to XmGpioApi_request() for both pins (1 for kernel
 *	users).
 *
 * If a bus with the same SCL and SDA pins exists, its handle is returned
 * and nothing else happens (no reference count). Otherwise both pins are
 * requested with XmGpioApi_request() (the SCL request is undone if SDA
 * fails). The lines are not touched until the first transfer.
 *
 * Returns 0, -ENOMEM, or XmGpioApi_request()'s error. Process context.
 */
int XmGpioI2cApi_request(struct xm_gpioi2c_request *req, int fixed);

/*
 * Release a bus handle and both GPIO requests. Waits for a transfer in
 * progress. Returns 0, -ENOENT, or the first XmGpioApi_cancelRequest()
 * error (the bus is released regardless). Process context.
 */
int XmGpioI2cApi_cancelRequest(unsigned long handle);

/*
 * Run rw->count messages (struct xm_i2c_msg, kernel pointers, data
 * buffers owned by the caller) on bus rw->handle, see xm_i2c.h for the
 * sequences. Transfers on one bus are serialised.
 *
 * As with the vendor module a NACK is only logged (rate-limited), not
 * returned: the result is 0 once the handle is valid, -ENOENT otherwise,
 * -EINVAL if rw is NULL or count > 0 with msgs NULL. Process context
 * (takes a mutex).
 */
int XmGpioI2cApi_write(struct xm_i2c_rw *rw);
int XmGpioI2cApi_read(struct xm_i2c_rw *rw);

/*
 * Acknowledge polling (e.g. EEPROM write cycle): repeat START + dev_addr|W
 * until the device ACKs or timeout_ms milliseconds pass, then STOP.
 * Returns 0 on ACK, -ETIMEDOUT, or -ENOENT. Process context.
 */
int XmGpioI2cApi_pollACK(u32 handle, u8 dev_addr, u32 timeout_ms);

/*
 * Kept for symbol compatibility: init() does nothing and returns 0,
 * destroy() releases every bus (as on unload) and returns 0.
 */
int XmGpioI2cApi_init(void);
int XmGpioI2cApi_destroy(void);

#endif /* __KERNEL__ */

#endif /* XM_GPIOI2C_H */
