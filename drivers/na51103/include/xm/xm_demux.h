/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_XmDemux: pin multiplexing for the Xiongmai drivers (vendor module
 * XmDemux.ko), /dev/xm_demux.
 *
 * A "function name" is either a GPIO, "GPIO<group>_<num>" (see xm_pins.h),
 * which puts the pin in GPIO mode and applies the pad settings of the
 * control mask, or "<FUNC>:<cfg>[|<cfg>...]" with FUNC one of the Novatek
 * pinmux groups (UART, I2C, SDIO, SPI, EXTCLK, SSP, LCD, REMOTE, VCAP, ETH,
 * MISC, PWM, VCAPINT; case-insensitive) and cfg numbers (0x.. hex or
 * decimal) ORed into the PIN_<FUNC>_CFG value given to nvt_pinmux_update().
 *
 * The structures and ioctl numbers are the ABI of libXmDvr.so.
 */
#ifndef XM_DEMUX_H
#define XM_DEMUX_H

#include <linux/types.h>
#include <linux/ioctl.h>
#include <nvt_abi.h>

#define XM_DEMUX_DEV_NAME	"xm_demux"
#define XM_DEMUX_NAME_LEN	64
#define XM_DEMUX_OWNER_LEN	16

/*
 * Control mask of a GPIO request (struct xm_demux_request.ctrl_mask,
 * struct xm_gpio_request.demux_ctrl). libXmDvr passes it in the bits above
 * the pin number of its "pin" arguments. Names are libXmDvr's.
 */
#define XM_DEMUX_CTRL_DRIVE_MASK	0x00000f00 /* 0: keep, n (1..8): PAD_DRIVINGSINK_LEVEL_(n-1) */
#define XM_DEMUX_CTRL_DRIVE_SHIFT	8
#define XM_DEMUX_CTRL_DRIVE(level)	((((level) + 1) << XM_DEMUX_CTRL_DRIVE_SHIFT) & XM_DEMUX_CTRL_DRIVE_MASK)
#define XM_DEMUX_CTRL_UP		0x00001000 /* "up":      pull-up */
#define XM_DEMUX_CTRL_UPDIS		0x00002000 /* "updis":   pad set to keeper (vendor behaviour) */
#define XM_DEMUX_CTRL_DOWN		0x00004000 /* "down":    pull-down */
#define XM_DEMUX_CTRL_DOWNDIS		0x00008000 /* "downdis": pad set to keeper (vendor behaviour) */
#define XM_DEMUX_CTRL_FAST		0x00010000 /* "fast" slew: no NA51103 control, ignored */
#define XM_DEMUX_CTRL_SLOW		0x00020000 /* "slow" slew: ignored */

/* Request / cancel a function (0x54 bytes). */
struct xm_demux_request {
	char  func_name[XM_DEMUX_NAME_LEN];	/* +0x00 */
	char  owner[XM_DEMUX_OWNER_LEN];	/* +0x40 */
	__u32 ctrl_mask;			/* +0x50 XM_DEMUX_CTRL_* (GPIO names only) */
};

/*
 * XM_DEMUX_REGISTER_FIXED argument (0x44 / 0x48 bytes); accepted and
 * ignored. The mask is a long in the vendor build (the AArch64 module
 * loads it as 64 bits).
 */
struct xm_demux_fixed {
	char  func_name[XM_DEMUX_NAME_LEN];	/* +0x00 */
	unsigned long ctrl_mask;		/* +0x40 */
};

/* xm_demux_func_info.state bits for a GPIO name */
#define XM_DEMUX_STATE_GPIO		0x00000001 /* pin is in GPIO mode */
#define XM_DEMUX_STATE_DRIVE_MASK	0x000000f0 /* raw PAD_DRIVINGSINK level */
#define XM_DEMUX_STATE_DRIVE_SHIFT	4
#define XM_DEMUX_STATE_PULLUP		0x00000100
#define XM_DEMUX_STATE_PULLDOWN		0x00000200

/*
 * Current state of one function (0x4c / 0x58 bytes). id and reserved are
 * longs in the vendor build: the AArch64 module stores -1 and 0 there as
 * 64-bit values, at +0x00 and +0x50.
 */
struct xm_demux_func_info {
	long  id;				/* +0x00 always -1 (libXmDvr treats 0 as invalid) */
	__u32 state;				/* +0x04 / +0x08 GPIO: XM_DEMUX_STATE_*; FUNC: its pinmux config */
	char  desc[XM_DEMUX_NAME_LEN];		/* +0x08 / +0x0c name, "NOT_GPIO", or "'Refer to top.h'" for FUNC */
	unsigned long reserved;			/* +0x48 / +0x50 0 */
};

/* One XM_DEMUX_GET_INFO result entry (0x9c / 0xa8 bytes). */
struct xm_demux_info {
	char  func_name[XM_DEMUX_NAME_LEN];	/* +0x00 matched name */
	char  owner[XM_DEMUX_OWNER_LEN];	/* +0x40 owner of a request for it, or "" */
	struct xm_demux_func_info info;		/* +0x50 */
};

/* XM_DEMUX_GET_INFO argument (0x48 / 0x50 bytes). */
struct xm_demux_info_mgr {
	char  pattern[XM_DEMUX_NAME_LEN];	/* +0x00 name, may contain '*' and '?' */
	__s32 entries;				/* +0x40 in: capacity of infos[]; out: entries filled */
	struct xm_demux_info *infos;		/* +0x44 / +0x48 user buffer of 'entries' elements */
};

NVT_ABI_SIZE(struct xm_demux_request, 0x54, 0x54);
NVT_ABI_SIZE(struct xm_demux_fixed, 0x44, 0x48);
NVT_ABI_SIZE(struct xm_demux_func_info, 0x4c, 0x58);
NVT_ABI_OFFSET(struct xm_demux_func_info, state, 0x04, 0x08);
NVT_ABI_OFFSET(struct xm_demux_func_info, desc, 0x08, 0x0c);
NVT_ABI_OFFSET(struct xm_demux_func_info, reserved, 0x48, 0x50);
NVT_ABI_SIZE(struct xm_demux_info, 0x9c, 0xa8);
NVT_ABI_OFFSET(struct xm_demux_info, info, 0x50, 0x50);
NVT_ABI_SIZE(struct xm_demux_info_mgr, 0x48, 0x50);
NVT_ABI_OFFSET(struct xm_demux_info_mgr, infos, 0x44, 0x48);

#define XM_DEMUX_MAGIC	'D'
#define XM_DEMUX_REQUEST	_IOW(XM_DEMUX_MAGIC, 1, struct xm_demux_request)	/* 0x40544401 */
#define XM_DEMUX_CANCEL_REQUEST	_IOW(XM_DEMUX_MAGIC, 2, struct xm_demux_request)	/* 0x40544402 */
#define XM_DEMUX_REGISTER_FIXED	_IOW(XM_DEMUX_MAGIC, 3, struct xm_demux_fixed)		/* 0x40444403 / 0x40484403 */
#define XM_DEMUX_PRINT		_IOW(XM_DEMUX_MAGIC, 4, int)				/* 0x40044404 */
/* the size field is that of one entry, though the argument is the manager */
#define XM_DEMUX_GET_INFO	_IOWR(XM_DEMUX_MAGIC, 5, struct xm_demux_info)		/* 0xc09c4405 / 0xc0a84405 */
#define XM_DEMUX_CLEAR		_IOW(XM_DEMUX_MAGIC, 6, int)				/* 0x40044406 */
#define XM_DEMUX_IS_SUPPORTED	_IOW(XM_DEMUX_MAGIC, 200, int)				/* 0x400444c8 */

NVT_ABI_VALUE(XM_DEMUX_REGISTER_FIXED, 0x40444403, 0x40484403);
NVT_ABI_VALUE(XM_DEMUX_GET_INFO, 0xc09c4405, 0xc0a84405);

#ifdef __KERNEL__

/*
 * Apply a function's pinmux and pad settings and record the request.
 *
 * req: caller-owned, only read. func_name and owner need not be
 *	NUL-terminated within their arrays. An empty owner is allowed.
 * fixed: 0 for requests that XM_DEMUX_CLEAR may drop (user-space ones),
 *	1 for kernel-owned requests.
 *
 * The hardware is (re)programmed on every call. If the same function is
 * already recorded for the same owner (case-insensitive) no second record
 * is made; if it is recorded for another owner a warning is logged and the
 * request still succeeds (vendor behaviour).
 *
 * Returns 0, -EINVAL for an unknown/malformed name, -ENOMEM, or the error
 * of the pinmux layer. Process context only (may sleep).
 */
int XmDemuxApi_request(const struct xm_demux_request *req, int fixed);

/*
 * Forget the record made by XmDemuxApi_request() for (func_name, owner).
 * The pin configuration is left as it is. Returns 0, or -ENOENT if there is
 * no such record. Process context only.
 */
int XmDemuxApi_cancelRequest(const struct xm_demux_request *req);

#endif /* __KERNEL__ */

#endif /* XM_DEMUX_H */
