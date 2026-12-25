/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Hardware-independent part of open_XmPse: IP808AR and TME7628R register
 * fields and unit conversions, the TME7628R port state decoder, status
 * classes, the /proc/pseinfo line and port map checks. Host-testable.
 * Register maps: docs/board-peripherals.md.
 */
#ifndef PSE_CALC_H
#define PSE_CALC_H

#ifndef HOST_TEST
#include <linux/types.h>
#endif

#define PSE_PORTS		8
#define PSE_STATUS_UNKNOWN	30	/* S value for raw states outside the tables */

/* ---- IP808AR ---- */
#define IP808_REV		0x808a
#define IP808_REG_PAGE		0x00	/* bit 6: register page (any page) */
#define IP808_PAGE_BIT		0x40
#define IP808_P1_REV		0x03	/* page 1, 16-bit big endian */
#define IP808_P1_MODE		0x01	/* page 1, bits 7:6 system mode */
#define IP808_P1_STATUS(p)	(0x90 + (p))	/* page 1, bits 4:0 */
#define IP808_P1_PORT_CTL(p)	(0x98 + (p))	/* page 1, bits 1:0 power */
#define IP808_P0_VMAIN		0xe0	/* page 0, 16-bit BE */
#define IP808_P0_IVT_CTL	0xe2
#define IP808_P0_IVT_POLL	0xe3	/* bit 5: measurement polling */
#define IP808_P0_CURRENT(p)	(0xa0 + 2 * (p))
#define IP808_P0_VDROP(p)	(0xb0 + 2 * (p))
#define IP808_P0_TEMP(p)	(0xc0 + 2 * (p))
#define IP808_MODE_AUTO		0
#define IP808_MODE_MANUAL	1
#define IP808_MODE_I2C_ERROR	4	/* driver value: mode register unreadable */
#define IP808_STATUS_I2C_ERROR	0x1f

/* 12.4 fixed point volts -> mV (main supply and per-port drop). */
int ip808_mv(u16 raw);
/* 10.2 fixed point mA -> uA. */
u32 ip808_ua(u16 raw);
/* 9.4 fixed point °C -> m°C. */
int ip808_mc(u16 raw);
/* New port control value: 0 if old already says on/off, else 1 and *out. */
int ip808_port_ctl(u8 old, int on, u8 *out);
/* Status class for /proc/pseinfo. */
int ip808_status_class(u32 raw);

/* ---- TME7628R ---- */
#define TME_REV			0xd0
#define TME_REG_REV		0x2c
#define TME_REG_PORT(p)		(0x14 + (p))	/* 2:0 detection, 7:4 class */
#define TME_REG_CLASS_DONE	0x1c	/* bit p */
#define TME_REG_POWER_GOOD	0x1d	/* bit p */
#define TME_REG_MODE		0x1f	/* 16-bit LE, 2 bits per port */
#define TME_REG_DC_DETECT_EN	0x21
#define TME_REG_DETECT_EN	0x22
#define TME_REG_CLASS_EN	0x23
#define TME_REG_ATL		0x24
#define TME_REG_CLASS4_EN	0x2d
#define TME_REG_CURRENT(p)	(0x33 + 4 * (p))	/* 16-bit LE */
#define TME_REG_VOLTAGE(p)	(0x35 + 4 * (p))
#define TME_REG_TEMP(p)		(0xe0 + 2 * (p))
#define TME_MODE_SHUTDOWN	0
#define TME_MODE_AUTO		3
#define TME_STATUS_I2C_ERROR	16

int tme_mv(u16 raw);
u32 tme_ua(u16 raw);
int tme_mc(u16 raw);
/* Mode register with port p's field set to auto (on) or shutdown. */
u16 tme_mode_set(u16 mode, unsigned int p, int on);
static inline unsigned int tme_mode_get(u16 mode, unsigned int p)
{
	return (mode >> (2 * p)) & 3;
}
int tme_status_class(u32 raw);

/* Register reader for the decoder: 0 and *val, or negative. */
typedef int (*pse_rd_fn)(void *ctx, u8 reg, u8 *val);

/*
 * Driver state of TME7628R port p (0 disabled ... 16 I2C error), reading
 * the registers it needs through rd. mode: the port's 2-bit mode.
 */
u32 tme_port_state(unsigned int p, unsigned int mode, pse_rd_fn rd,
		   void *ctx);

/* ---- common ---- */

/* V * I in uW, 0 unless both are positive. */
u64 pse_power_uw(int mv, u32 ua);

/* 0 if ports[0..count-1] is a valid map (1..8 distinct ports < 8). */
int pse_check_port_map(const u32 *ports, u32 count);

/* One /proc/pseinfo line into buf (NUL-terminated); returns its length. */
int pse_format_line(char *buf, unsigned int size, unsigned int port1,
		    int s_class, u32 raw, int mc, int mv, u32 ua, u64 uw);

#endif /* PSE_CALC_H */
