// SPDX-License-Identifier: GPL-2.0
/* Host tests for open_nvt_tse: filter registers, frequencies, buffer checks. */
#include "host.h"
#include <errno.h>
typedef struct _TSE_BUF_INFO {
	u32 addr;
	u32 size;
	struct _TSE_BUF_INFO *pnext;
} TSDE_BUF_INFO;
#define TSE_TS_PACKET_SIZE 188
#include "../nvt_tse/tse_logic.h"

static void test_regs(void)
{
	struct tsde_filter f = { 0x1FFF, true, true, 0xA, 0 };

	CHECK_EQ(tsde_filter_reg(&f), 0x0A031FFF);
	f.pid = 0x2100;			/* 13 bits */
	f.enable = false;
	CHECK_EQ(tsde_filter_reg(&f), 0x0A020100);
	CHECK_EQ(tsde_filter_last(0x5A000000), 5);
	CHECK_EQ(tsde_cfg_reg(0x47, 0x20), 0x2047);
	CHECK_EQ(TSDE_OUT_TOTAL(31), 0x2FC);
}

static void test_freq(void)
{
	CHECK_EQ(tse_round_freq(0), 240);
	CHECK_EQ(tse_round_freq(240), 240);
	CHECK_EQ(tse_round_freq(241), 300);
	CHECK_EQ(tse_round_freq(300), 300);
	CHECK_EQ(tse_round_freq(301), 320);
	CHECK_EQ(tse_round_freq(1000), 320);
}

static void test_lists(void)
{
	TSDE_BUF_INFO c = { 0x3000, 188 * 3, NULL };
	TSDE_BUF_INFO b = { 0x2000, 188, &c };
	TSDE_BUF_INFO a = { 0x1000, 188 * 4, &b };

	CHECK_EQ(tsde_check_src(&a, 64), 3);
	CHECK_EQ(tsde_check_src(&a, 2), -EINVAL);
	c.size = 188 * 3 + 4;			/* not whole packets */
	CHECK_EQ(tsde_check_src(&a, 64), -EINVAL);
	c.size = 188 * 3;
	b.addr = 0x2002;			/* not word aligned */
	CHECK_EQ(tsde_check_src(&a, 64), -EINVAL);
	CHECK_EQ(tsde_check_src(NULL, 64), -EINVAL);
	b.addr = 0x2000;
	c.size = 5;				/* the last output block may be any size */
	CHECK_EQ(tsde_check_dst(&a, 64), 3);
	a.size = 6;
	CHECK_EQ(tsde_check_dst(&a, 64), -EINVAL);
}

int main(void)
{
	test_regs();
	test_freq();
	test_lists();
	TEST_DONE();
}
