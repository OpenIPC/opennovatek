// SPDX-License-Identifier: GPL-2.0
/* Host tests for open_ddr_arb (NA51068): dram_info commands and register fields. */
#include <stddef.h>
#include "host.h"
#include "../ddr_arb/arb_logic.h"

static int parse(const char *s, struct arb_cmd *c)
{
	char buf[128];

	strncpy(buf, s, sizeof(buf) - 1);
	buf[sizeof(buf) - 1] = '\0';
	return arb_parse(buf, c);
}

static void test_vg_boot(void)
{
	struct arb_cmd c;
	unsigned int level = 0, grant = 0, dyn = 0;
	static const unsigned int g[8] = { 2, 2, 4, 2, 2, 2, 8, 2 };
	int ch;

	/* the boards' vg_boot.sh, as echo writes it (trailing newline) */
	CHECK_EQ(parse("w pri 5 0\n", &c), 0);
	CHECK_EQ(c.kind, ARB_CMD_PRI);
	level = arb_level_set(0xaaaa, c.a, c.b);
	CHECK_EQ(level, 0xa2aa);			/* MAU_LEVEL[11:10] = 0 */

	CHECK_EQ(parse("w dynamic_pri 1 2\n", &c), 0);
	CHECK_EQ(c.kind, ARB_CMD_DYN_PRI);
	dyn = arb_dyn_set(dyn, c.a, c.b);
	CHECK_EQ(arb_dyn_cg_bit(c.a), 5);
	CHECK_EQ(parse("w dynamic_pri 7 2\n", &c), 0);
	dyn = arb_dyn_set(dyn, c.a, c.b);
	CHECK_EQ(arb_dyn_cg_bit(c.a), 1);
	CHECK_EQ(dyn, 0x8008);				/* masters 1 and 7 high */
	CHECK_EQ(arb_dyn_letter(arb_field_get(dyn, 2, 2)), 'H');
	CHECK_EQ(arb_dyn_letter(arb_field_get(dyn, 6, 2)), 'X');

	for (ch = 0; ch < 8; ch++) {
		char line[32];

		snprintf(line, sizeof(line), "w grant %d %u\n", ch, g[ch]);
		CHECK_EQ(parse(line, &c), 0);
		CHECK_EQ(c.kind, ARB_CMD_GRANT);
		grant = arb_grant_set(grant, c.a, c.b);
	}
	CHECK_EQ(grant, 0x28222422);
	CHECK_EQ(arb_pri_letter(arb_field_get(level, 10, 2)), 'H');
	CHECK_EQ(arb_pri_letter(arb_field_get(level, 0, 2)), 'L');
}

static void test_errors(void)
{
	struct arb_cmd c;

	CHECK_EQ(parse("r anything", &c), 0);
	CHECK_EQ(c.kind, ARB_CMD_READ);
	CHECK_EQ(parse("w dy_pri 5 1 0", &c), -1);	/* NA51103's command */
	CHECK_EQ(parse("w pri 5", &c), -2);
	CHECK_EQ(c.kind, ARB_CMD_PRI);
	CHECK_EQ(parse("w pri 8 0", &c), -2);
	CHECK_EQ(parse("w pri 1 4", &c), -2);
	CHECK_EQ(parse("w pri x 1", &c), -1);
	CHECK_EQ(parse("w dynamic_pri 2 1", &c), -2);	/* no dynamic priority on master 2 */
	CHECK_EQ(parse("w grant 3 16", &c), -2);
	CHECK_EQ(parse("w", &c), -1);
	CHECK_EQ(parse("", &c), -1);
	CHECK_EQ(parse("x pri 1 1", &c), -1);
	CHECK_EQ(parse("w monitor_start 4 1 0", &c), -2);
	CHECK_EQ(parse("w monitor_start 3 79 2", &c), 0);
	CHECK_EQ(c.kind, ARB_CMD_MONITOR_START);
	CHECK_EQ(parse("w monitor_stop 3", &c), 0);
	CHECK_EQ(parse("w mon_start 6", &c), 0);
	CHECK_EQ(c.kind, ARB_CMD_MON_START);
}

static void test_fields(void)
{
	unsigned int dma[2];
	struct arb_wp_attr a;

	/* monitors */
	CHECK_EQ(arb_monitor_cfg(0, 0), 0x0000);
	CHECK_EQ(arb_monitor_cfg(13, 1), 0x5110);	/* master 1, channel 5, read */
	CHECK_EQ(arb_monitor_cfg(63, 2), 0x7720);
	CHECK_EQ(arb_monitor_cfg(70, 2), 0x65021);	/* level-3 id 6 */
	CHECK_EQ(arb_mau_channels(0, dma), 1);
	CHECK_EQ(dma[0], 40);
	CHECK_EQ(arb_mau_channels(6, dma), 2);
	CHECK_EQ(dma[0], 43);
	CHECK_EQ(dma[1], 44);
	CHECK_EQ(arb_mau_channels(2, dma), 0);
	/* window: clock / 640, doubled unless the variant bit says so */
	CHECK_EQ(arb_mon_period(640000000, 0), (2000000u << 4) | 1);
	CHECK_EQ(arb_mon_period(640000000, 0x08000000), (1000000u << 4) | 1);
	CHECK_EQ(arb_busy_reg(0x08000000), MAU_BUSY_COUNT_DDR4_1X);
	CHECK_EQ(arb_busy_reg(0x48000000), MAU_BUSY_COUNT);
	/* channel disable: the whole master, write and read */
	CHECK_EQ(arb_chan_disable_bits(0), 0x0101);
	CHECK_EQ(arb_chan_disable_bits(15), 0x0202);
	CHECK_EQ(arb_chan_disable_bits(63), 0x8080);
	CHECK_EQ(arb_chan_disable_bits(70), 0x0101);
	CHECK_EQ(arb_chan_disable_bits(80), 0);
	/* write protection registers */
	memset(&a, 0, sizeof(a));
	a.mask[1] = 0x04;	/* LCD310_0 */
	a.mask[7] = 0x01;	/* VCAP316_0 */
	a.mask[9] = 0x80;	/* level-3 id 15, ignored without the LV3 bit */
	CHECK_EQ(arb_wp_en0(&a), 0x0400);
	CHECK_EQ(arb_wp_en1(&a), 0x01000000);
	CHECK_EQ(arb_wp_lv3_mask(&a), 0);
	a.mask[0] = 0x20;
	CHECK_EQ(arb_wp_lv3_mask(&a), 0x8000);
	CHECK_EQ(MAU_PROT_LV3_EN(0), 0x480);
	CHECK_EQ(MAU_PROT_LV3_EN(3), 0x484);
	CHECK_EQ(MAU_PROT_LV3_EN(ARB_WP_OUT), 0x488);
	CHECK_EQ(arb_wp_lv3_shift(ARB_WP_OUT), 16);
	CHECK_EQ(arb_wp_mode_shift(ARB_WP_OUT), 20);
	CHECK_EQ(arb_wp_mode_shift(3), 12);
	CHECK_EQ(MAU_PROT_EN0(ARB_WP_OUT), 0x468);
	CHECK_EQ(MAU_PROT_EN1(2), 0x454);
	CHECK_EQ(offsetof(struct arb_wp_attr, level), 12);
	CHECK_EQ(offsetof(struct arb_wp_attr, start), 16);
	CHECK_EQ(sizeof(struct arb_wp_attr), 24);
	{
		unsigned int end = 0;

		CHECK_EQ(arb_wp_end(0x10000000, 0x100, &end), 0);
		CHECK_EQ(end, 0x100000ff);
		CHECK_EQ(arb_wp_end(0xffffff00, 0x100, &end), 0);
		CHECK_EQ(end, 0xffffffff);
		CHECK_EQ(arb_wp_end(0, 0, &end), -1);
		CHECK_EQ(arb_wp_end(0xffffff00, 0x200, &end), -1);
		CHECK_EQ(arb_wp_end(0x200, 0xffffff00, &end), -1);
	}
}

int main(void)
{
	test_vg_boot();
	test_errors();
	test_fields();
	return test_failures ? 1 : 0;
}
