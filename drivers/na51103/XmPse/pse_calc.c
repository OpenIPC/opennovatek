// SPDX-License-Identifier: GPL-2.0
/* Hardware-independent part of open_XmPse (see pse_calc.h). */
#ifndef HOST_TEST
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/math64.h>
#define pse_div_u64(n, d)	div_u64((n), (d))
#else
#define pse_div_u64(n, d)	((n) / (d))
#endif

#include "pse_calc.h"

/* ---- IP808AR ---- */

int ip808_mv(u16 raw)
{
	return ((raw & 0xfff) >> 4) * 1000 + (((raw & 0xf) * 1000 + 8) >> 4);
}

u32 ip808_ua(u16 raw)
{
	return ((raw & 0xfff) >> 2) * 1000 + (((raw & 0x3) * 1000) >> 2);
}

int ip808_mc(u16 raw)
{
	return ((raw & 0x1fff) >> 4) * 1000 + (((raw & 0xf) * 1000 + 8) >> 4);
}

int ip808_port_ctl(u8 old, int on, u8 *out)
{
	u8 want = (old & 0xfc) | (on ? 1 : 0);

	if (want == old)
		return 0;
	*out = want | 0x80;	/* bit 7 set on every update, as the vendor */
	return 1;
}

/*
 * Raw port status (page 1 0x90+p, bits 4:0) -> class, from the vendor's
 * table: 0 off, 4..13 detection/classification, 15/16 powered, 19 fault.
 */
static const u8 ip808_class[] = {
	0, 30, 30, 30, 1, 1, 1, 1, 1, 1, 1,
	1, 1, 1, 30, 2, 2, 30, 30, 3, 30,
};

int ip808_status_class(u32 raw)
{
	return raw < sizeof(ip808_class) ? ip808_class[raw] : PSE_STATUS_UNKNOWN;
}

/* ---- TME7628R ---- */

int tme_mv(u16 raw)
{
	/* 10-bit reading in bits 13:4, 62.25 mV per step */
	return ((u32)(raw & 0x3ff0) * 1245) / 320;
}

u32 tme_ua(u16 raw)
{
	/* 10-bit reading in bits 12:3, 0.978 mA per step */
	return ((u32)(raw & 0x1ff8) * 1956) >> 4;
}

int tme_mc(u16 raw)
{
	/* 0 °C at 280, 1.0876 steps per °C; below 0 °C reads as 0 */
	if (raw <= 280)
		return 0;
	return (int)pse_div_u64((u64)(raw - 280) * 10000000, 10876);
}

u16 tme_mode_set(u16 mode, unsigned int p, int on)
{
	unsigned int shift = 2 * p;

	mode &= ~(3u << shift);
	if (on)
		mode |= TME_MODE_AUTO << shift;
	return mode;
}

/* Driver state -> class, from the vendor's table. */
static const u8 tme_class[] = {
	0, 3, 1, 3, 3, 3, 3, 3, 1, 3, 1, 1, 3, 1, 2, 2, 3,
};

int tme_status_class(u32 raw)
{
	return raw < sizeof(tme_class) ? tme_class[raw] : PSE_STATUS_UNKNOWN;
}

static u32 tme_power_state(unsigned int p, u32 state, pse_rd_fn rd,
			   void *ctx)
{
	u8 v;

	if (rd(ctx, TME_REG_CLASS_DONE, &v) || !((v >> p) & 1))
		return state;
	if (rd(ctx, TME_REG_POWER_GOOD, &v))
		return 14;
	return (v >> p) & 1 ? 15 : 14;
}

u32 tme_port_state(unsigned int p, unsigned int mode, pse_rd_fn rd,
		   void *ctx)
{
	static const u8 det_state[8] = { 1, 3, 4, 5, 8, 2, 6, 3 };
	u32 state;
	u8 v, cls;

	if (mode == TME_MODE_SHUTDOWN || rd(ctx, TME_REG_PORT(p), &v))
		return 0;
	state = det_state[v & 7];
	if ((v & 7) != 4 && (v & 7) != 7)
		return state;

	/* detection done: look at the classification result */
	if (rd(ctx, TME_REG_PORT(p), &v))
		return state;
	cls = v >> 4;
	if (cls == 0) {
		if (rd(ctx, TME_REG_CLASS_EN, &v))
			return 10;
		return (v >> p) & 1 ? 10 : 9;
	}
	if (cls == 7)
		return 11;
	if ((cls >= 1 && cls <= 6) || (cls >= 8 && cls <= 11))
		return tme_power_state(p, 13, rd, ctx);
	if (cls != 15 && state != 3)
		return 12;
	return tme_power_state(p, TME_STATUS_I2C_ERROR, rd, ctx);
}

/* ---- common ---- */

u64 pse_power_uw(int mv, u32 ua)
{
	if (mv <= 0 || !ua)
		return 0;
	return pse_div_u64((u64)mv * ua, 1000);
}

int pse_check_port_map(const u32 *ports, u32 count)
{
	u32 i, j;

	if (!count || count > PSE_PORTS)
		return -EINVAL;
	for (i = 0; i < count; i++) {
		if (ports[i] >= PSE_PORTS)
			return -EINVAL;
		for (j = 0; j < i; j++)
			if (ports[j] == ports[i])
				return -EINVAL;
	}
	return 0;
}

int pse_format_line(char *buf, unsigned int size, unsigned int port1,
		    int s_class, u32 raw, int mc, int mv, u32 ua, u64 uw)
{
	return snprintf(buf, size, "P:%u S:%d<%u> T:%dmc V:%dmv I:%uuA W:%lluuW\n",
			port1, s_class, raw, mc, mv, ua,
			(unsigned long long)uw);
}
