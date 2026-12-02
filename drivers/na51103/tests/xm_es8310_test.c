// SPDX-License-Identifier: GPL-2.0
/* Host tests for XmEs8310's start-up sequence (XmEs8310/es8310_seq.c). */
#include "host.h"
#include <xm/gpio_group.h>
#include "../XmEs8310/es8310_seq.c"

struct op {
	int delay;
	u8 reg, val;
};

static int expand(enum es8310_variant v, struct op *ops, int max)
{
	unsigned int i;
	int n = 0;

	for (i = 0; i < es8310_init_seq_len && n < max; i++) {
		const struct es8310_step *s = &es8310_init_seq[i];

		if (s->when == ES8310_DELAY)
			ops[n++] = (struct op){ .delay = s->val };
		else if (es8310_step_applies(s, v))
			ops[n++] = (struct op){ 0, s->reg, s->val };
	}
	return n;
}

static int writes(const struct op *ops, int n)
{
	int i, w = 0;

	for (i = 0; i < n; i++)
		w += !ops[i].delay;
	return w;
}

/* Value of the last write to reg, -1 if none. */
static int last(const struct op *ops, int n, u8 reg)
{
	int i, v = -1;

	for (i = 0; i < n; i++)
		if (!ops[i].delay && ops[i].reg == reg)
			v = ops[i].val;
	return v;
}

static void test_common(const struct op *ops, int n)
{
	int i;

	/* reset, 10 ms, ..., start (0x00 = 0x80), 10 ms, ... */
	CHECK_EQ(ops[0].reg, 0x00);
	CHECK_EQ(ops[0].val, 0x3f);
	CHECK_EQ(ops[1].delay, 10);
	CHECK_EQ(ops[2].reg, 0x00);
	CHECK_EQ(ops[2].val, 0x03);
	for (i = 0; i < n; i++)
		if (!ops[i].delay && ops[i].reg == 0x00 && ops[i].val == 0x80)
			break;
	CHECK(i < n - 1);
	CHECK_EQ(ops[i + 1].delay, 10);

	/* ends with a 0x36 bit-6 pulse, 10 ms apart */
	CHECK_EQ(ops[n - 4].delay, 10);
	CHECK_EQ(ops[n - 3].reg, 0x36);
	CHECK_EQ(ops[n - 3].val, 0x40);
	CHECK_EQ(ops[n - 2].delay, 10);
	CHECK_EQ(ops[n - 1].reg, 0x36);
	CHECK_EQ(ops[n - 1].val, 0x00);

	/* the 20-byte block at 0x45 is repeated at 0x59 */
	for (i = 0; i < 20; i++)
		CHECK_EQ(last(ops, n, 0x45 + i), last(ops, n, 0x59 + i));
	CHECK_EQ(last(ops, n, 0x45), 0x03);
	CHECK_EQ(last(ops, n, 0x4d), 0x22);
	CHECK_EQ(last(ops, n, 0x58), 0xcf);
	CHECK_EQ(last(ops, n, 0x09), 0x41);
	CHECK_EQ(last(ops, n, 0x6d), 0x60);
	CHECK_EQ(last(ops, n, 0x72), 0x41);
}

static void test_variants(void)
{
	struct op a[128], b[128];
	int na = expand(ES8310_AT_10, a, 128);
	int nb = expand(ES8310_AT_11, b, 128);

	CHECK_EQ(writes(a, na), 89);
	CHECK_EQ(writes(b, nb), 88);
	CHECK_EQ(na - writes(a, na), 4);	/* four 10 ms pauses */
	test_common(a, na);
	test_common(b, nb);

	/* where the two board types differ */
	CHECK_EQ(last(a, na, 0x2c), 0x06);
	CHECK_EQ(last(b, nb, 0x2c), -1);
	CHECK_EQ(last(a, na, 0x21), 0x24);
	CHECK_EQ(last(b, nb, 0x21), 0x22);
	CHECK_EQ(last(a, na, 0x22), 0x55);
	CHECK_EQ(last(b, nb, 0x22), 0x11);
	CHECK_EQ(last(a, na, 0x26), 0x4b);
	CHECK_EQ(last(b, nb, 0x26), 0x44);
	CHECK_EQ(last(a, na, 0x28), 0x00);
	CHECK_EQ(last(b, nb, 0x28), 0x70);
	CHECK_EQ(last(a, na, 0x2b), 0x3f);
	CHECK_EQ(last(b, nb, 0x2b), 0x6f);
	CHECK_EQ(last(a, na, 0x2d), 0x85);
	CHECK_EQ(last(b, nb, 0x2d), 0x06);
	CHECK_EQ(ES8310_ADDR(ES8310_AT_10), 0x10);
	CHECK_EQ(ES8310_ADDR(ES8310_AT_11), 0x11);
}

static void test_pins(void)
{
	CHECK_EQ(xm_gpio_group_pin(2, 8), 72);		/* default SCL, P_GPIO8 */
	CHECK_EQ(xm_gpio_group_pin(2, 9), 73);		/* default SDA, P_GPIO9 */
	CHECK_EQ(xm_gpio_group_pin(0, 7), 7);
	CHECK_EQ(xm_gpio_group_pin(0, 8), -1);
	CHECK_EQ(xm_gpio_group_pin(5, 35), 0xa0 + 35);
	CHECK_EQ(xm_gpio_group_pin(-1, 0), -1);
}

int main(void)
{
	test_variants();
	test_pins();
	TEST_DONE();
}
