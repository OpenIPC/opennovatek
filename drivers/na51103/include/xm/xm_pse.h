/* SPDX-License-Identifier: GPL-2.0 */
/*
 * User-space interface of /dev/xm_pse and /proc/pseinfo (open_XmPse.ko),
 * the same as the vendor XmPse.ko's: an 8-port PoE PSE controller, IP808AR
 * or TME7628R, on a GPIO-I2C bus. libXmDvr.so (xmdvr_poe_i2c.c) sets the
 * port map, reads the version, switches ports and parses /proc/pseinfo.
 *
 * Ports: the driver works on physical ports 0..7; user space addresses
 * logical ports 0..count-1 through the port map (logical i -> physical
 * map[i]). The default map is 3,1,7,5,2,0,6,4.
 *
 * /proc/pseinfo, one line per logical port (P is 1-based):
 *   "P:%d S:%d<%d> T:%dmc V:%dmv I:%duA W:%lluuW\n"
 *   S = status class (0 off/idle, 1 detecting/searching, 2 powered,
 *       3 fault, 30 unknown), <raw chip status>, temperature in m°C, port
 *   voltage in mV, current in uA, power in uW.
 */
#ifndef XM_PSE_H
#define XM_PSE_H

#include <linux/ioctl.h>
#include <linux/types.h>
#include <nvt_abi.h>

#define XM_PSE_DEVICE		"/dev/xm_pse"
#define XM_PSE_PROC		"/proc/pseinfo"
#define XM_PSE_PORTS		8

/* XM_PSE_REG_READ / XM_PSE_REG_WRITE: raw register access (0x18). */
struct xm_pse_reg {
	__u32 dev_addr;		/* +0x00 8-bit I2C address (low byte used) */
	__u32 page;		/* +0x04 IP808AR register page 0/1; TME7628R: ignored */
	__u32 reg;		/* +0x08 first register */
	__u8 *data;		/* +0x0c / +0x10 user buffer */
	__u32 len;		/* +0x10 / +0x18 1..4096 */
	__u32 reserved;		/* +0x14 / +0x1c */
};

/* XM_PSE_SET_PORT_MAP (8 bytes). */
struct xm_pse_port_map {
	__u32 count;		/* 1..8 logical ports */
	__u32 *ports;		/* count distinct physical ports 0..7 */
};

/* XM_PSE_GET_VERSION (0x1c): driver build date and chip revision. */
struct xm_pse_version {
	__u32 year, month, day;
	__u32 hour, minute, second;
	__u32 hw_rev;		/* IP808AR 0x808a, TME7628R 0xd0 */
};

/* XM_PSE_SET_PORT_POWER (8 bytes). */
struct xm_pse_port_power {
	__u32 port;		/* logical port, 0-based */
	__u32 on;		/* 0 off, else on */
};

#define XM_PSE_MAGIC		'P'
#define XM_PSE_REG_READ		_IOWR(XM_PSE_MAGIC, 0, struct xm_pse_reg)		/* 0xc0185000 / 0xc0205000 */
#define XM_PSE_REG_WRITE	_IOW(XM_PSE_MAGIC, 1, struct xm_pse_reg)		/* 0x40185001 / 0x40205001 */
#define XM_PSE_SET_PORT_MAP	_IOW(XM_PSE_MAGIC, 2, struct xm_pse_port_map)	/* 0x40085002 / 0x40105002 */
#define XM_PSE_GET_VERSION	_IOR(XM_PSE_MAGIC, 3, struct xm_pse_version)	/* 0x801c5003 */
#define XM_PSE_SET_PORT_POWER	_IOW(XM_PSE_MAGIC, 4, struct xm_pse_port_power)	/* 0x40085004 */
#define XM_PSE_RESET		_IO(XM_PSE_MAGIC, 5)				/* 0x00005005 */

/*
 * AArch32 numbers: the vendor module (AHB80N04R-MH-V3). No AArch64 build
 * of XmPse exists (the 64-bit NBD firmware does not ship it); the AArch64
 * numbers are what the same structures come to LP64.
 */
NVT_ABI_SIZE(struct xm_pse_version, 0x1c, 0x1c);
NVT_ABI_SIZE(struct xm_pse_port_power, 0x08, 0x08);
NVT_ABI_SIZE(struct xm_pse_reg, 0x18, 0x20);
NVT_ABI_OFFSET(struct xm_pse_reg, data, 0x0c, 0x10);
NVT_ABI_OFFSET(struct xm_pse_reg, len, 0x10, 0x18);
NVT_ABI_SIZE(struct xm_pse_port_map, 0x08, 0x10);
NVT_ABI_OFFSET(struct xm_pse_port_map, ports, 0x04, 0x08);

#endif /* XM_PSE_H */
