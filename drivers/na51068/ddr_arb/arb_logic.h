/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51068 DDR arbiter ("MAU", nvt_arb@fc400000): register layout, field
 * packing and the /proc/nvt_drv_sys/dram_info command parser. Also built on
 * the host by tests/ddr_arb_test.c. See docs/ddr-arb.md.
 *
 * Register names follow the NT9832x SDK's GPL ddr_arb_reg.h.
 */
#ifndef NA51068_ARB_LOGIC_H
#define NA51068_ARB_LOGIC_H

#ifndef HOST_TEST
#include <linux/kernel.h>
#include <linux/string.h>
#endif

#define MAU_LEVEL		0x004	/* 2 bits per master 0..7: 0 high, 1 mid, 2 low */
#define MAU_SETTING		0x008	/* [31:24] variant: (v & 0x48) == 0x08 selects BUSY_DDR4_1X */
#define MAU_PROT_START(s)	(0x118 + 8 * (s))	/* in-range set 0..4 */
#define MAU_PROT_END(s)		(0x11c + 8 * (s))
#define MAU_INT_ENABLE		0x190	/* [7:0] protect, [15:8] write, [16] read timeout, [17] monitor update */
#define MAU_INT_STATUS		0x194	/* write 1 to clear */
#define MAU_MON_PERIOD		0x330	/* [31:4] window in arbiter clocks, [0] start */
#define MAU_MON_SETTING(n)	(0x334 + 4 * (n))	/* monitor 0..3 */
#define MAU_MON_COUNTER(n)	(0x344 + 4 * (n))	/* words in the last window */
#define MAU_OUT_PROT_START	0x360
#define MAU_OUT_PROT_END	0x364
#define MAU_PROT_EN0(s)		(0x440 + 8 * (s))	/* masters 0..3, 8 channels each; set 5 = out-range */
#define MAU_PROT_EN1(s)		(0x444 + 8 * (s))	/* masters 4..7 */
#define MAU_PROT_LV3_EN(s)	(0x480 + 4 * ((s) / 2))	/* 16 bits per set, low half even sets */
#define MAU_PROT_MODE		0x48c	/* 2 bits per set at 4 * set; out-range at [21:20] */
#define MAU_BUSY_COUNT		0x600	/* busy cycles in the last window */
#define MAU_BUSY_COUNT_DDR4_1X	0x604
#define MAU_DATA_COUNT		0x608	/* data cycles in the last window */
#define MAU_W_GRANT_CNT		0x61c	/* 4 bits per master */
#define MAU_R_GRANT_CNT		0x620
#define MAU_CHANNEL_DISABLE	0x62c	/* [7:0] write, [15:8] read, per master */
#define MAU_DYNAMIC_PRI		0x630	/* 2 bits per master: 0 off, 1 mid, 2 high */

/* the clock generator word whose bits turn dynamic priority on per master */
#define CG_BASE			0xfe000000
#define CG_DYN_PRI_EN		0x024

#define ARB_MASTERS		8	/* priority, grant, dynamic priority */
#define ARB_DMA_CHANNELS	80	/* 8 masters x 8 + 16 level-3 ids */
#define ARB_MONITORS		4
#define ARB_WP_SETS		6	/* 0..4 in range, 5 out of range */
#define ARB_WP_OUT		5
#define ARB_PRI_MAX		3
#define ARB_DYN_MAX		3
#define ARB_GRANT_MAX		15

static inline unsigned int arb_field_set(unsigned int v, unsigned int shift,
					 unsigned int width, unsigned int x)
{
	unsigned int mask = ((1u << width) - 1) << shift;

	return (v & ~mask) | ((x << shift) & mask);
}

static inline unsigned int arb_field_get(unsigned int v, unsigned int shift, unsigned int width)
{
	return (v >> shift) & ((1u << width) - 1);
}

/* MAU_LEVEL */
static inline unsigned int arb_level_set(unsigned int v, unsigned int m, unsigned int pri)
{
	return arb_field_set(v, 2 * m, 2, pri);
}

/* MAU_W_GRANT_CNT and MAU_R_GRANT_CNT get the same value */
static inline unsigned int arb_grant_set(unsigned int v, unsigned int m, unsigned int cnt)
{
	return arb_field_set(v, 4 * m, 4, cnt);
}

/* dynamic priority exists on masters 1 (LCD), 3 (VPE536/SSCA) and 7 (VCAP) */
static inline bool arb_dyn_supported(unsigned int m)
{
	return m == 1 || m == 3 || m == 7;
}

/* the CG_DYN_PRI_EN bit of a master with dynamic priority */
static inline unsigned int arb_dyn_cg_bit(unsigned int m)
{
	return m == 7 ? 1 : m == 3 ? 7 : 5;
}

static inline unsigned int arb_dyn_set(unsigned int v, unsigned int m, unsigned int pri)
{
	return arb_field_set(v, 2 * m, 2, pri);
}

/*
 * MAU_CHANNEL_DISABLE bits of DMA channel ch (master ch / 8; the level-3
 * ids 64..79 are behind master 0): write and read of the whole master.
 */
static inline unsigned int arb_chan_disable_bits(unsigned int ch)
{
	unsigned int m = ch < 64 ? ch / 8 : 0;

	if (ch >= ARB_DMA_CHANNELS)
		return 0;
	return (1u << m) | (1u << (m + 8));
}

/*
 * MAU_MON_SETTING value that makes a monitor count DMA channel ch;
 * rw 0 write, 1 read, 2 both. Channels 0..63: master in [10:8], channel in
 * [14:12]; level-3 ids 64..79: master 0 channel 5, id in [19:16], [0] on.
 */
static inline unsigned int arb_monitor_cfg(unsigned int ch, unsigned int rw)
{
	unsigned int v = (rw & 3) << 4;

	if (ch < 64)
		return v | ((ch / 8) << 8) | ((ch % 8) << 12);
	return v | (5u << 12) | (((ch - 64) & 0xf) << 16) | 1;
}

/*
 * mau_ch_mon_start()/stop() channel ids: 0 CPU, 1 CNN, 3 NUE, 4 NUE2,
 * 6 DSP (two monitors). Returns the number of DMA channels (0: unknown id).
 */
static inline int arb_mau_channels(int id, unsigned int dma[2])
{
	switch (id) {
	case 0: dma[0] = 40; return 1;		/* CPU_0 */
	case 1: dma[0] = 32; return 1;		/* CNN */
	case 3: dma[0] = 33; return 1;		/* NUE */
	case 4: dma[0] = 34; return 1;		/* NUE2 */
	case 6: dma[0] = 43; dma[1] = 44; return 2;	/* DSP_0, DSP_1 */
	}
	return 0;
}

/* monitor window: the arbiter clock (twice pll3 unless the variant says so) / 640 */
static inline unsigned int arb_mon_period(unsigned int pll3_hz, unsigned int setting)
{
	unsigned int f = (((setting >> 24) & 0x48) == 0x08) ? pll3_hz : pll3_hz * 2;

	return ((f / 640) << 4) | 1;
}

static inline unsigned int arb_busy_reg(unsigned int setting)
{
	return (((setting >> 24) & 0x48) == 0x08) ? MAU_BUSY_COUNT_DDR4_1X : MAU_BUSY_COUNT;
}

/* ---- write protection ---------------------------------------------------- */

/* the SDK's DMA_WRITEPROT_ATTR: 10-byte channel mask (bit ch), level, range */
struct arb_wp_attr {
	unsigned char mask[10];	/* bytes 0..7 masters 0..7, 8..9 level-3 ids */
	unsigned char pad[2];
	unsigned int level;	/* 0 protect write, 1 detect write, 2 protect read, 3 detect read */
	unsigned int start;	/* physical, 256-byte aligned */
	unsigned int size;	/* 256-byte multiple */
};

/* the level-3 ids count only when master 0's channel 5 (LV3) is in the mask */
static inline unsigned int arb_wp_lv3_mask(const struct arb_wp_attr *a)
{
	return (a->mask[0] & 0x20) ? (a->mask[8] | (a->mask[9] << 8)) : 0;
}

static inline unsigned int arb_wp_en0(const struct arb_wp_attr *a)
{
	return a->mask[0] | (a->mask[1] << 8) | (a->mask[2] << 16) | ((unsigned int)a->mask[3] << 24);
}

static inline unsigned int arb_wp_en1(const struct arb_wp_attr *a)
{
	return a->mask[4] | (a->mask[5] << 8) | (a->mask[6] << 16) | ((unsigned int)a->mask[7] << 24);
}

/*
 * The last byte of [start, start + size): 0, or -1 for an empty range or
 * one past 4 GiB (the vendor programmed start + size - 1 as it came).
 */
static inline int arb_wp_end(unsigned int start, unsigned int size, unsigned int *end)
{
	if (!size || size - 1 > 0xffffffffu - start)
		return -1;
	*end = start + (size - 1);
	return 0;
}

static inline unsigned int arb_wp_mode_shift(unsigned int set)
{
	return set == ARB_WP_OUT ? 20 : 4 * set;
}

static inline unsigned int arb_wp_lv3_shift(unsigned int set)
{
	return (set & 1) ? 16 : 0;
}

/* ---- /proc/nvt_drv_sys/dram_info ------------------------------------------ */

enum arb_cmd_kind {
	ARB_CMD_READ,		/* r ...: accepted, does nothing */
	ARB_CMD_PRI,		/* w pri <master> <pri> */
	ARB_CMD_DYN_PRI,	/* w dynamic_pri <master> <pri> */
	ARB_CMD_GRANT,		/* w grant <master> <cnt> */
	ARB_CMD_MONITOR_START,	/* w monitor_start <monitor> <ch> <rw> */
	ARB_CMD_MONITOR_STOP,	/* w monitor_stop <monitor> */
	ARB_CMD_MON_START,	/* w mon_start <id> */
	ARB_CMD_MON_STOP,	/* w mon_stop <id> */
};

struct arb_cmd {
	enum arb_cmd_kind kind;
	unsigned int a, b, c;
};

static inline int arb_parse_uint(const char *s, unsigned int *out)
{
	unsigned int v = 0;

	if (!*s)
		return -1;
	for (; *s; s++) {
		if (*s < '0' || *s > '9' || v > 100000000)
			return -1;
		v = v * 10 + (*s - '0');
	}
	*out = v;
	return 0;
}

/*
 * Parse one dram_info command, e.g. "w dynamic_pri 1 2". line is modified.
 * Returns 0; -1 for an unknown command or a malformed number; -2 for too
 * few arguments or a value out of range (the caller prints the usage).
 */
static inline int arb_parse(char *line, struct arb_cmd *c)
{
	static const struct { const char *name; enum arb_cmd_kind kind; int n; } cmds[] = {
		{ "pri", ARB_CMD_PRI, 2 },
		{ "dynamic_pri", ARB_CMD_DYN_PRI, 2 },
		{ "grant", ARB_CMD_GRANT, 2 },
		{ "monitor_start", ARB_CMD_MONITOR_START, 3 },
		{ "monitor_stop", ARB_CMD_MONITOR_STOP, 1 },
		{ "mon_start", ARB_CMD_MON_START, 1 },
		{ "mon_stop", ARB_CMD_MON_STOP, 1 },
	};
	char *tok[8];
	unsigned int num[3] = { 0, 0, 0 };
	int n = 0, i, k;
	char *p = line;

	while (n < 8) {
		while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
			*p++ = '\0';
		if (!*p)
			break;
		tok[n++] = p;
		while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r')
			p++;
	}
	if (n >= 1 && !strcmp(tok[0], "r")) {
		c->kind = ARB_CMD_READ;
		return 0;
	}
	if (n < 2 || strcmp(tok[0], "w"))
		return -1;
	for (k = 0; k < (int)(sizeof(cmds) / sizeof(cmds[0])); k++)
		if (!strcmp(tok[1], cmds[k].name))
			break;
	if (k == (int)(sizeof(cmds) / sizeof(cmds[0])))
		return -1;
	c->kind = cmds[k].kind;
	if (n - 2 < cmds[k].n)
		return -2;
	for (i = 0; i < cmds[k].n; i++)
		if (arb_parse_uint(tok[2 + i], &num[i]))
			return -1;
	c->a = num[0];
	c->b = num[1];
	c->c = num[2];

	switch (c->kind) {
	case ARB_CMD_PRI:
		return c->a < ARB_MASTERS && c->b <= ARB_PRI_MAX ? 0 : -2;
	case ARB_CMD_DYN_PRI:
		return arb_dyn_supported(c->a) && c->b <= ARB_DYN_MAX ? 0 : -2;
	case ARB_CMD_GRANT:
		return c->a < ARB_MASTERS && c->b <= ARB_GRANT_MAX ? 0 : -2;
	case ARB_CMD_MONITOR_START:
		return c->a < ARB_MONITORS && c->b < ARB_DMA_CHANNELS && c->c <= 2 ? 0 : -2;
	case ARB_CMD_MONITOR_STOP:
		return c->a < ARB_MONITORS ? 0 : -2;
	default:
		return 0;
	}
}

/* dram_info letters: priority H/M/L/X, dynamic priority X(off)/M/H */
static inline char arb_pri_letter(unsigned int pri)
{
	return "HMLX"[pri & 3];
}

static inline char arb_dyn_letter(unsigned int dyn)
{
	return "XMH?"[dyn & 3];
}

#endif /* NA51068_ARB_LOGIC_H */
