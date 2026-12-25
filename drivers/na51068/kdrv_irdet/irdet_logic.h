/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51068 IR receiver: register fields, the protocol presets and the
 * /proc/irdet/cmd parser, without kernel dependencies (also built by
 * tests/irdet_test.c).
 *
 * Registers (window 0xFE540000, from the SDK's irdet_reg.h):
 *   0x00 CTRL    bit 0 EN, 1 NSCD (no header detect), 2 IIL (input inverse),
 *                3 BI_PHASE, 4 MSB_F
 *   0x04 PARAM0  [14:0] HIGH_TH0, [31:16] TIMEOUT_TH       (10 us ticks)
 *   0x08 PARAM1  [15:0] LOW_TH0, [31:16] LOW_TH1           (10 us ticks)
 *   0x0C PARAM2  [7:0] CLK_DIV, [13:8] length - 1, [20:16] input channel
 *   0x10 STS     bit 0 frame, 1 repeat, 2 timeout (write 1 to clear);
 *                [8:3] bits received
 *   0x14/0x18    the frame, bits 31..0 / 63..32
 *   0x1C INTEN   bits 0..2 as STS
 * The block clears EN when it has latched a frame; the driver sets it again.
 */
#ifndef _IRDET_LOGIC_H
#define _IRDET_LOGIC_H

#define IRDET_REG_CTRL		0x00
#define IRDET_REG_PARAM0	0x04
#define IRDET_REG_PARAM1	0x08
#define IRDET_REG_PARAM2	0x0C
#define IRDET_REG_STS		0x10
#define IRDET_REG_DATA_LO	0x14
#define IRDET_REG_DATA_HI	0x18
#define IRDET_REG_INTEN		0x1C
#define IRDET_REG_LAST		IRDET_REG_INTEN
#define IRDET_NREGS		8

#define IRDET_CTRL_EN		(1u << 0)
#define IRDET_STS_EVENTS	0x7u

/* microseconds per threshold tick: 12 MHz / (118 + 2) */
#define IRDET_TICK_US		10

static inline u32 irdet_bits(u32 reg, unsigned int shift, unsigned int width, u32 v)
{
	u32 mask = (width == 32 ? ~0u : ((1u << width) - 1)) << shift;

	return (reg & ~mask) | ((v << shift) & mask);
}

static inline u32 irdet_us_to_ticks(u32 us, u32 max)
{
	u32 t = us / IRDET_TICK_US;

	return t > max ? max : t;
}

/*
 * Apply one IRDET_CONFIG_ID to the register file r[] (indexed by offset/4).
 * Returns the offset of the register that changed, or -1 for an unknown
 * id. CLK_SRC_SEL only has the 12 MHz source, value 0 (no register).
 */
static inline int irdet_apply_config(u32 *r, u32 id, u32 value)
{
	switch (id) {
	case IRDET_CONFIG_ID_HIGH_TH:
		r[1] = irdet_bits(r[1], 0, 15, irdet_us_to_ticks(value, 0x7FFF));
		return IRDET_REG_PARAM0;
	case IRDET_CONFIG_ID_LOW_TH0:
		r[2] = irdet_bits(r[2], 0, 16, irdet_us_to_ticks(value, 0xFFFF));
		return IRDET_REG_PARAM1;
	case IRDET_CONFIG_ID_LOW_TH1:
		r[2] = irdet_bits(r[2], 16, 16, irdet_us_to_ticks(value, 0xFFFF));
		return IRDET_REG_PARAM1;
	case IRDET_CONFIG_ID_TIMEOUT_TH:
		r[1] = irdet_bits(r[1], 16, 16, irdet_us_to_ticks(value, 0xFFFF));
		return IRDET_REG_PARAM0;
	case IRDET_CONFIG_ID_HEADER_DETECT:
		r[0] = irdet_bits(r[0], 1, 1, value);
		return IRDET_REG_CTRL;
	case IRDET_CONFIG_ID_INPUT_INVERSE:
		r[0] = irdet_bits(r[0], 2, 1, value);
		return IRDET_REG_CTRL;
	case IRDET_CONFIG_ID_BI_PHASE_SEL:
		r[0] = irdet_bits(r[0], 3, 1, value);
		return IRDET_REG_CTRL;
	case IRDET_CONFIG_ID_DATA_ORDER:
		r[0] = irdet_bits(r[0], 4, 1, value);
		return IRDET_REG_CTRL;
	case IRDET_CONFIG_ID_CLK_SRC_SEL:
		return value == 0 ? IRDET_REG_PARAM2 : -1;
	case IRDET_CONFIG_ID_CLK_DIV:
		r[3] = irdet_bits(r[3], 0, 8, value);
		return IRDET_REG_PARAM2;
	case IRDET_CONFIG_ID_DATA_LENGTH:
		if (value < 1 || value > 64)
			return -1;
		r[3] = irdet_bits(r[3], 8, 6, value - 1);
		return IRDET_REG_PARAM2;
	case IRDET_CONFIG_ID_INPUT_CH_SEL:
		r[3] = irdet_bits(r[3], 16, 5, value);
		return IRDET_REG_PARAM2;
	}
	return -1;
}

struct irdet_preset {
	const char *name;
	u32 high_th, low_th0, low_th1, timeout_th;	/* us */
	u8 no_header, inverse, bi_phase, msb_first;
	u8 length;					/* bits */
};

/* the vendor's "receiver test" presets, IRDET_PROTOCOL_* order */
static const struct irdet_preset irdet_presets[IRDET_PROTOCOL_NUM] = {
	{ "NEC",             500, 4000, 1120, 10240, 0, 1, 0, 0, 32 },
	{ "Sharp",           280, 4000, 1180, 40320, 1, 1, 0, 0, 13 },
	{ "RCA",             450, 3800, 1120, 10240, 0, 1, 0, 0, 24 },
	{ "JVC",             500, 4000, 1120, 10240, 0, 1, 0, 0, 16 },
	{ "Philips RC-5",      0,    0, 1350,  2720, 1, 0, 1, 1, 14 },
	{ "Nokia NRC17",     230, 2480,  750,  3040, 0, 0, 1, 1, 17 },
};

/*
 * The configuration steps of a preset, in the order the vendor writes them
 * (the receiver is off meanwhile); the input channel comes last.
 */
static inline int irdet_preset_steps(u32 proto, u32 ch, u32 id[12], u32 val[12])
{
	const struct irdet_preset *p;
	int n = 0;

	if (proto >= IRDET_PROTOCOL_NUM)
		return -1;
	p = &irdet_presets[proto];
	id[n] = IRDET_CONFIG_ID_HIGH_TH;	val[n++] = p->high_th;
	id[n] = IRDET_CONFIG_ID_LOW_TH0;	val[n++] = p->low_th0;
	id[n] = IRDET_CONFIG_ID_LOW_TH1;	val[n++] = p->low_th1;
	id[n] = IRDET_CONFIG_ID_TIMEOUT_TH;	val[n++] = p->timeout_th;
	id[n] = IRDET_CONFIG_ID_HEADER_DETECT;	val[n++] = p->no_header;
	id[n] = IRDET_CONFIG_ID_INPUT_INVERSE;	val[n++] = p->inverse;
	id[n] = IRDET_CONFIG_ID_BI_PHASE_SEL;	val[n++] = p->bi_phase;
	id[n] = IRDET_CONFIG_ID_DATA_ORDER;	val[n++] = p->msb_first;
	id[n] = IRDET_CONFIG_ID_CLK_DIV;	val[n++] = 118;
	id[n] = IRDET_CONFIG_ID_DATA_LENGTH;	val[n++] = p->length;
	id[n] = IRDET_CONFIG_ID_INPUT_CH_SEL;	val[n++] = ch;
	return n;
}

/* the input channel a PIN_FUNC_REMOTE pinmux selects (one bit per pad) */
static inline int irdet_ch_from_pinmux(u32 cfg)
{
	int ch;

	for (ch = 0; ch < IRDET_INPUT_CH_NUM; ch++)
		if (cfg & (1u << ch))
			return ch;
	return -1;
}

/* /proc/irdet/cmd */
enum irdet_cmd_op {
	IRDET_CMD_BAD,
	IRDET_CMD_READ_REG,	/* r reg <offset> */
	IRDET_CMD_WRITE_REG,	/* w reg <offset> <value> */
	IRDET_CMD_PROTOCOL,	/* w rt <protocol> */
	IRDET_CMD_CHANNEL,	/* w ch <channel> */
};

struct irdet_cmd {
	enum irdet_cmd_op op;
	u32 a, b;
};

/* strtoul-like: decimal, 0x hex or 0 octal; false if s is not all digits */
static inline bool irdet_parse_num(const char *s, u32 *out)
{
	unsigned int base = 10;
	u32 v = 0;

	if (!*s)
		return false;
	if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
		base = 16;
		s += 2;
		if (!*s)
			return false;
	} else if (s[0] == '0' && s[1]) {
		base = 8;
	}
	for (; *s; s++) {
		unsigned int d;

		if (*s >= '0' && *s <= '9')
			d = *s - '0';
		else if (*s >= 'a' && *s <= 'f')
			d = *s - 'a' + 10;
		else if (*s >= 'A' && *s <= 'F')
			d = *s - 'A' + 10;
		else
			return false;
		if (d >= base)
			return false;
		v = v * base + d;
	}
	*out = v;
	return true;
}

/* split buf (modified) into at most max words */
static inline int irdet_split(char *buf, char **argv, int max)
{
	int n = 0;

	while (*buf && n < max) {
		while (*buf == ' ' || *buf == '\t' || *buf == '\n' || *buf == '\r')
			*buf++ = 0;
		if (!*buf)
			break;
		argv[n++] = buf;
		while (*buf && *buf != ' ' && *buf != '\t' && *buf != '\n' && *buf != '\r')
			buf++;
	}
	return n;
}

static inline struct irdet_cmd irdet_parse_cmd(char *buf)
{
	struct irdet_cmd c = { IRDET_CMD_BAD, 0, 0 };
	char *argv[5];
	int argc = irdet_split(buf, argv, 5);

	if (argc < 3)
		return c;
	if (!strcmp(argv[0], "r") && !strcmp(argv[1], "reg") && argc == 3) {
		if (irdet_parse_num(argv[2], &c.a) && c.a <= IRDET_REG_LAST && !(c.a & 3))
			c.op = IRDET_CMD_READ_REG;
	} else if (!strcmp(argv[0], "w") && !strcmp(argv[1], "reg") && argc == 4) {
		if (irdet_parse_num(argv[2], &c.a) && c.a <= IRDET_REG_LAST && !(c.a & 3) &&
		    irdet_parse_num(argv[3], &c.b))
			c.op = IRDET_CMD_WRITE_REG;
	} else if (!strcmp(argv[0], "w") && !strcmp(argv[1], "rt") && argc == 3) {
		if (irdet_parse_num(argv[2], &c.a) && c.a < IRDET_PROTOCOL_NUM)
			c.op = IRDET_CMD_PROTOCOL;
	} else if (!strcmp(argv[0], "w") && !strcmp(argv[1], "ch") && argc == 3) {
		if (irdet_parse_num(argv[2], &c.a) && c.a < IRDET_INPUT_CH_NUM)
			c.op = IRDET_CMD_CHANNEL;
	}
	return c;
}

#endif
