/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_XmGpio: GPIO access for the Xiongmai drivers (vendor module
 * XmGpio.ko), /dev/xm_gpio.
 *
 * A pin is addressed as XM group index + pin number (see xm_pins.h:
 * group 0..5 = C, J, P, E, D, S) and must be requested first; the request
 * returns a handle that the other calls take. Requests are global, not
 * per file descriptor: a handle stays valid until it is cancelled (or
 * XM_GPIO_CLEAR / module unload), as with the vendor module.
 *
 * Structures and ioctl numbers are the ABI of libXmDvr.so.
 */
#ifndef XM_GPIO_H
#define XM_GPIO_H

#include <linux/types.h>
#include <linux/ioctl.h>

#define XM_GPIO_DEV_NAME	"xm_gpio"
#define XM_GPIO_OWNER_LEN	16

/* XM_GPIO_REQUEST argument and XmGpioApi_request() request (0x20 bytes). */
struct xm_gpio_request {
	__u32 handle;			/* +0x00 out: nonzero handle */
	__s32 group;			/* +0x04 XM group index 0..5 */
	__s32 num;			/* +0x08 pin within the group */
	char  owner[XM_GPIO_OWNER_LEN];	/* +0x0c owner tag; byte 15 is forced to '\0' */
	__u32 demux_ctrl;		/* +0x1c XM_DEMUX_CTRL_* pad settings (xm_demux.h) */
};

/*
 * Argument of the other ioctls (8 bytes). For XM_GPIO_DIRECTION_SET value
 * is direction | (level << 8): direction 0 = input, 1 = output, level =
 * the initial output level.
 */
struct xm_gpio_value {
	__u32 handle;		/* +0x00 */
	__u32 value;		/* +0x04 in or out, see the ioctl */
};

_Static_assert(sizeof(struct xm_gpio_request) == 0x20, "ABI");
_Static_assert(sizeof(struct xm_gpio_value) == 0x08, "ABI");

#define XM_GPIO_DIR_IN		0
#define XM_GPIO_DIR_OUT		1

#define XM_GPIO_MAGIC		'G'
#define XM_GPIO_REQUEST		_IOW(XM_GPIO_MAGIC, 1, struct xm_gpio_request)	/* 0x40204701 */
#define XM_GPIO_CANCEL_REQUEST	_IOW(XM_GPIO_MAGIC, 2, __u32)			/* 0x40044702 */
#define XM_GPIO_DIRECTION_GET	_IOWR(XM_GPIO_MAGIC, 3, struct xm_gpio_value)	/* 0xc0084703 */
#define XM_GPIO_DIRECTION_SET	_IOW(XM_GPIO_MAGIC, 4, struct xm_gpio_value)	/* 0x40084704 */
#define XM_GPIO_READ		_IOWR(XM_GPIO_MAGIC, 5, struct xm_gpio_value)	/* 0xc0084705 */
#define XM_GPIO_WRITE		_IOW(XM_GPIO_MAGIC, 6, struct xm_gpio_value)	/* 0x40084706 */
#define XM_GPIO_GROUP_READ	_IOWR(XM_GPIO_MAGIC, 7, struct xm_gpio_value)	/* 0xc0084707 */
#define XM_GPIO_GROUP_WRITE	_IOW(XM_GPIO_MAGIC, 8, struct xm_gpio_value)	/* 0x40084708 */
#define XM_GPIO_PRINT		_IOW(XM_GPIO_MAGIC, 9, int)			/* 0x40044709 */
#define XM_GPIO_CLEAR		_IOW(XM_GPIO_MAGIC, 10, int)			/* 0x4004470a */

#ifdef __KERNEL__

/*
 * Request GPIO<req->group>_<req->num> for req->owner.
 *
 * req: caller-allocated (stack is fine), read and written: on success
 *	req->handle is set and req->owner[15] is set to '\0'.
 * fixed: 0 for user-space requests (dropped by XM_GPIO_CLEAR), 1 for
 *	kernel-owned ones (what XmPse, XmGpioI2c, ... pass).
 *
 * The pin is put in GPIO mode and its pads configured from
 * req->demux_ctrl through XmDemuxApi_request() (function name
 * "GPIO<g>_<n>", owner req->owner or "XmGpio_Demux" if empty), then
 * claimed with gpio_request(). Direction and level are not changed.
 * If the pin is already requested by the same owner (case-insensitive),
 * the existing handle is returned (no reference counting: one
 * XmGpioApi_cancelRequest() releases it); a different owner gets -EBUSY.
 *
 * Returns 0, -EINVAL (bad group/num), -EBUSY, -ENOMEM or a gpiolib/demux
 * error. Process context only (may sleep).
 */
int XmGpioApi_request(struct xm_gpio_request *req, int fixed);

/*
 * Release a handle: gpio_free() and XmDemuxApi_cancelRequest(); the pin
 * keeps its mode, direction and level. Waits for operations still running
 * on the handle. Returns 0 or -ENOENT. Process context only.
 */
int XmGpioApi_cancelRequest(u32 handle);

/*
 * Set the direction. output == 0: input (the line floats/is pulled);
 * otherwise output driving 'value' (0 or nonzero = 1).
 * Returns 0, -ENOENT (unknown handle) or a gpiolib error.
 * Any context (does not sleep).
 */
int XmGpioApi_setDirection(u32 handle, int output, u32 value);

/* 1 if the pin is an output, 0 if an input, or -ENOENT. Any context. */
int XmGpioApi_getDirection(u32 handle);

/*
 * Drive an output pin: value 0 = low, nonzero = high. Fails with -EPERM
 * (and a warning) if the pin is an input, -ENOENT for an unknown handle.
 * Any context.
 */
int XmGpioApi_write(u32 handle, u32 value);

/* Input level (raw, 0 or 1), or -ENOENT. Any context. */
int XmGpioApi_read(u32 handle);

/* Not supported with gpiolib (as in the vendor module): -EOPNOTSUPP. */
int XmGpioApi_readGroup(u32 handle);
int XmGpioApi_writeGroup(u32 handle, u32 value);

/*
 * One-shot output: request GPIO<group>_<num> for owner (fixed), make it an
 * output driving high (setHigh) or low (setLow), and release it again.
 * demux_ctrl as in struct xm_gpio_request. If owner already holds the pin,
 * its request is used and left in place. owner may be NULL.
 * Returns 0 or a negative error from the steps above. Process context.
 */
int XmGpioApi_setHigh(const char *owner, int group, int num, u32 demux_ctrl);
int XmGpioApi_setLow(const char *owner, int group, int num, u32 demux_ctrl);

/*
 * Kept for symbol compatibility. init() does nothing (the module
 * initialises itself) and returns 0; destroy() releases every request,
 * as on module unload, and returns 0. Other modules should not call them.
 */
int XmGpioApi_init(void);
int XmGpioApi_destroy(void);

#endif /* __KERNEL__ */

#endif /* XM_GPIO_H */
