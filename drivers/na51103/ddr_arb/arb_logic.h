/* SPDX-License-Identifier: GPL-2.0 */
/*
 * DDR arbiter priority registers and the /proc/nvt_drv_sys/dram_info
 * command parser; also built on the host by tests/ddr_arb_test.c.
 * See docs/hdal-core.md.
 */
#ifndef DDR_ARB_LOGIC_H
#define DDR_ARB_LOGIC_H

#ifndef HOST_TEST
#include <linux/kernel.h>
#include <linux/string.h>
#endif

/* nvt_arb@f0080000, first register range (DRAM 1 arbiter) */
#define ARB_CHIP_VER		0x008	/* [31:24]: variant, selects ARB_MON_UTIL */
#define ARB_MON_PERIOD		0x330	/* [31:4] window in arbiter clocks, [0] enable */
#define ARB_WPRI(ch)		(0x540 + 4 * ((ch) >> 4))	/* write priority, 2 bits/channel */
#define ARB_RPRI(ch)		(0x550 + 4 * ((ch) >> 4))	/* read priority */
#define ARB_DYN_EN		0x560	/* [7:0] write, [23:16] read: dynamic priority on */
#define ARB_DYN_PRI		0x564	/* [15:0] write, [31:16] read: 2 bits/channel */
#define ARB_MON_UTIL_A		0x600	/* busy cycles in the window */
#define ARB_MON_UTIL_B		0x604	/* the same on variant (ver & 0x48) == 0x08 */
#define ARB_MON_EFF		0x608	/* data cycles in the window */
#define ARB_GRANT_A		0x61c	/* 4 bits/channel, channels 0..7 */
#define ARB_GRANT_B		0x620	/* written together with ARB_GRANT_A */

#define ARB_PRI_CHANNELS	64	/* static priority */
#define ARB_DYN_CHANNELS	8	/* dynamic priority, grant count */
#define ARB_PRI_MAX		3	/* 0 urgent, 1 high, 2 middle, 3 low */
#define ARB_GRANT_MAX		15

/* one register field */
struct arb_field {
	unsigned int reg;
	unsigned int shift;
	unsigned int width;
};

static inline struct arb_field arb_pri_field(unsigned int ch, int write)
{
	struct arb_field f = {
		.reg = write ? ARB_WPRI(ch) : ARB_RPRI(ch),
		.shift = (ch & 15) * 2,
		.width = 2,
	};
	return f;
}

static inline struct arb_field arb_dyn_pri_field(unsigned int ch, int write)
{
	struct arb_field f = { ARB_DYN_PRI, (ch + (write ? 0 : 8)) * 2, 2 };
	return f;
}

static inline unsigned int arb_dyn_en_bit(unsigned int ch, int write)
{
	return ch + (write ? 0 : 16);
}

static inline struct arb_field arb_grant_field(unsigned int ch)
{
	struct arb_field f = { ARB_GRANT_A, ch * 4, 4 };
	return f;
}

static inline unsigned int arb_field_set(unsigned int reg_val, struct arb_field f, unsigned int v)
{
	unsigned int mask = ((1u << f.width) - 1) << f.shift;

	return (reg_val & ~mask) | ((v << f.shift) & mask);
}

static inline unsigned int arb_field_get(unsigned int reg_val, struct arb_field f)
{
	return (reg_val >> f.shift) & ((1u << f.width) - 1);
}

enum arb_cmd_kind {
	ARB_CMD_PRI,		/* w pri <ch> <pri> [rw]   (no rw: read and write) */
	ARB_CMD_DY_PRI,		/* w dy_pri <ch> <pri> <rw> */
	ARB_CMD_GRANT,		/* w grant <dram> <ch> <cnt> */
};

#define ARB_RW_BOTH	-1

struct arb_cmd {
	enum arb_cmd_kind kind;
	unsigned int dram;
	unsigned int ch;
	unsigned int val;
	int rw;			/* 0 read, 1 write, ARB_RW_BOTH */
};

static inline int arb_parse_uint(const char *s, unsigned int *out)
{
	unsigned int v = 0;

	if (!*s)
		return -1;
	for (; *s; s++) {
		if (*s < '0' || *s > '9' || v > 100000)
			return -1;
		v = v * 10 + (*s - '0');
	}
	*out = v;
	return 0;
}

/*
 * Parse one dram_info command, e.g. "w dy_pri 5 1 0". line is modified.
 * Returns 0, or -1 for a syntax or range error.
 */
static inline int arb_parse(char *line, struct arb_cmd *c)
{
	char *tok[6];
	unsigned int num[3];
	int n = 0, i;
	char *p = line;

	while (n < 6) {
		while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
			*p++ = '\0';
		if (!*p)
			break;
		tok[n++] = p;
		while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r')
			p++;
	}
	/* every command is "w <kind>" and two or three numbers */
	if (n < 4 || n > 2 + (int)(sizeof(num) / sizeof(num[0])) || strcmp(tok[0], "w"))
		return -1;
	for (i = 2; i < n; i++)
		if (arb_parse_uint(tok[i], &num[i - 2]))
			return -1;

	c->dram = 0;
	c->rw = ARB_RW_BOTH;
	if (!strcmp(tok[1], "pri")) {
		if (n > 5)
			return -1;
		c->kind = ARB_CMD_PRI;
		c->ch = num[0];
		c->val = num[1];
		if (n == 5)
			c->rw = num[2];
		if (c->ch >= ARB_PRI_CHANNELS)
			return -1;
	} else if (!strcmp(tok[1], "dy_pri")) {
		if (n != 5)
			return -1;
		c->kind = ARB_CMD_DY_PRI;
		c->ch = num[0];
		c->val = num[1];
		c->rw = num[2];
		if (c->ch >= ARB_DYN_CHANNELS)
			return -1;
	} else if (!strcmp(tok[1], "grant")) {
		if (n != 5)
			return -1;
		c->kind = ARB_CMD_GRANT;
		c->dram = num[0];
		c->ch = num[1];
		c->val = num[2];
		return c->ch < ARB_DYN_CHANNELS && c->val <= ARB_GRANT_MAX ? 0 : -1;
	} else {
		return -1;
	}
	if (c->val > ARB_PRI_MAX || (c->rw != ARB_RW_BOTH && c->rw != 0 && c->rw != 1))
		return -1;
	return 0;
}

#endif
