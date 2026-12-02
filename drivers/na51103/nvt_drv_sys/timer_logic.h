/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Timer block register map and the hardware-independent arithmetic of
 * open_nvt_drv_sys; also built on the host by tests/nvt_drv_sys_test.c.
 * See docs/hdal-core.md.
 */
#ifndef NVT_DRV_SYS_TIMER_LOGIC_H
#define NVT_DRV_SYS_TIMER_LOGIC_H

#ifndef HOST_TEST
#include <linux/types.h>
#include <linux/bits.h>
#else
#define BIT(n)	(1u << (n))
#endif

/* timer@f0100000 */
#define TMR_STS			0x10	/* expiry status, bit n = timer n, W1C */
#define TMR_INTEN		0x20	/* expiry interrupt enable, bit n = timer n */
#define TMR_CLKCFG		0x30
#define   TMR_CLKCFG_DIV1_SHIFT	8	/* [15:8] divider 1: 3 MHz / (n + 1) */
#define   TMR_CLKCFG_DIV1_MASK	(0xffu << TMR_CLKCFG_DIV1_SHIFT)
#define   TMR_CLKCFG_DIV0_EN	BIT(16)	/* 1 MHz clock in use */
#define   TMR_CLKCFG_DIV1_EN	BIT(17)	/* divider 1 clock in use */
#define TMR_CTRL(n)		(0x100 + 0x10 * (n))
#define   TMR_CTRL_EN		BIT(0)	/* running; reads back once synced */
#define   TMR_CTRL_FREE_RUN	BIT(1)	/* restart at target (else one shot) */
#define   TMR_CTRL_CLK_DIV1	BIT(2)	/* count divider 1 (else 1 MHz) */
#define TMR_TARGET(n)		(0x104 + 0x10 * (n))
#define TMR_COUNT(n)		(0x108 + 0x10 * (n))	/* counts up */
#define TMR_RELOAD(n)		(0x10c + 0x10 * (n))
#define   TMR_RELOAD_GO		BIT(0)	/* take TARGET at next expiry; 1 = pending */

#define TMR_NUM		16	/* timer 0 = system timer, 1..15 for timer_open() */
#define TMR_SYS		0
#define TMR_SRC_HZ	3000000u	/* divider 1 input */

/* divider 1 field for the fastest clock not above hz (vendor rounding) */
static inline unsigned int tmr_div1_for_hz(u32 hz)
{
	unsigned int div;

	for (div = 1; div <= 256; div++)
		if (TMR_SRC_HZ / div <= hz)
			return div - 1;
	return 255;
}

static inline u32 tmr_hz_for_div1(unsigned int field)
{
	return TMR_SRC_HZ / ((field & 0xff) + 1);
}

/* timer_open() allocation: next free id in 1..TMR_NUM-1 after *last */
static inline int tmr_pick(u32 used_mask, int *last)
{
	int i, id = *last;

	for (i = 1; i < TMR_NUM; i++) {
		id = id >= TMR_NUM - 1 ? 1 : id + 1;
		if (!(used_mask & BIT(id))) {
			*last = id;
			return id;
		}
	}
	return -1;
}

/*
 * A 32-bit microsecond counter extended to 64 bits. Must be fed at least
 * once per wrap (71.58 min).
 */
struct us_ext {
	u32 last;
	u32 high;
};

static inline u64 us_ext_update(struct us_ext *e, u32 now)
{
	if (now < e->last)
		e->high++;
	e->last = now;
	return ((u64)e->high << 32) | now;
}

/*
 * nvt_jiffies bookkeeping: total microseconds since the counter started,
 * accumulated from 32-bit deltas.
 */
struct nvt_jif {
	u32 last;
	u64 us;
	u32 calls;
};

static inline void nvt_jif_update(struct nvt_jif *j, u32 now)
{
	j->us += (u32)(now - j->last);
	j->last = now;
	j->calls++;
}

#endif
