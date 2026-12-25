// SPDX-License-Identifier: GPL-2.0
/* Host tests for open_ddr_arb: dram_info parsing and register fields. */
#include "host.h"
#include "../ddr_arb/arb_logic.h"

static int parse(const char *s, struct arb_cmd *c)
{
	char buf[64];

	snprintf(buf, sizeof(buf), "%s", s);
	return arb_parse(buf, c);
}

static void test_parse(void)
{
	struct arb_cmd c;

	/* Load_NT98331: "Set DDR to dynamic high" */
	CHECK_EQ(parse("w dy_pri 5 1 0\n", &c), 0);
	CHECK_EQ(c.kind, ARB_CMD_DY_PRI);
	CHECK_EQ(c.ch, 5);
	CHECK_EQ(c.val, 1);
	CHECK_EQ(c.rw, 0);

	CHECK_EQ(parse("w pri 55 1", &c), 0);
	CHECK_EQ(c.kind, ARB_CMD_PRI);
	CHECK_EQ(c.ch, 55);
	CHECK_EQ(c.val, 1);
	CHECK_EQ(c.rw, ARB_RW_BOTH);

	CHECK_EQ(parse("  w   pri 3 0 1 ", &c), 0);
	CHECK_EQ(c.rw, 1);

	CHECK_EQ(parse("w grant 0 3 9", &c), 0);
	CHECK_EQ(c.kind, ARB_CMD_GRANT);
	CHECK_EQ(c.dram, 0);
	CHECK_EQ(c.ch, 3);
	CHECK_EQ(c.val, 9);

	CHECK_EQ(parse("w pri 64 1", &c), -1);
	CHECK_EQ(parse("w pri 1 4", &c), -1);
	CHECK_EQ(parse("w pri 1 1 2", &c), -1);
	CHECK_EQ(parse("w dy_pri 8 1 0", &c), -1);
	CHECK_EQ(parse("w dy_pri 1 1", &c), -1);
	CHECK_EQ(parse("w grant 0 3 16", &c), -1);
	CHECK_EQ(parse("r pri 1 1", &c), -1);
	CHECK_EQ(parse("w foo 1 2", &c), -1);
	CHECK_EQ(parse("w pri x 1", &c), -1);
	CHECK_EQ(parse("w pri -1 1", &c), -1);
	CHECK_EQ(parse("", &c), -1);
	/* six or more words: rejected before any number is stored */
	CHECK_EQ(parse("w pri 1 2 0 x", &c), -1);
	CHECK_EQ(parse("w pri 1 2 0 3", &c), -1);
	CHECK_EQ(parse("w grant 0 3 9 1 2 3", &c), -1);
}

static void test_fields(void)
{
	struct arb_field f;

	f = arb_pri_field(55, 1);
	CHECK_EQ(f.reg, 0x54c);
	CHECK_EQ(f.shift, 14);
	f = arb_pri_field(55, 0);
	CHECK_EQ(f.reg, 0x55c);
	f = arb_pri_field(0, 0);
	CHECK_EQ(f.reg, 0x550);
	CHECK_EQ(f.shift, 0);

	f = arb_dyn_pri_field(5, 0);
	CHECK_EQ(f.reg, 0x564);
	CHECK_EQ(f.shift, 26);
	CHECK_EQ(arb_dyn_en_bit(5, 0), 21);
	f = arb_dyn_pri_field(5, 1);
	CHECK_EQ(f.shift, 10);
	CHECK_EQ(arb_dyn_en_bit(5, 1), 5);

	f = arb_grant_field(7);
	CHECK_EQ(f.reg, 0x61c);
	CHECK_EQ(f.shift, 28);

	f = arb_pri_field(5, 0);
	CHECK_EQ(arb_field_set(0xffffffffu, f, 1), 0xfffff7ffu);
	CHECK_EQ(arb_field_get(0x00000c00u, f), 3);
	f = arb_grant_field(1);
	CHECK_EQ(arb_field_set(0, f, 0x1f), 0xf0);	/* masked to the field */
}

int main(void)
{
	test_parse();
	test_fields();
	TEST_DONE();
}
