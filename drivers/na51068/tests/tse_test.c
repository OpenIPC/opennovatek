// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_nvt_tse: filter registers, frequencies, buffer checks,
 * the payload rules and the self test's packets.
 */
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

static void test_packets(void)
{
	u8 p[TSE_TS_PACKET_SIZE];
	u32 off = 0;

	tsde_make_packet(p, 0x1abc, 0x17, 1, 0, 0x40);
	CHECK_EQ(p[0], 0x47);
	CHECK_EQ(p[1], 0x1a);			/* 13-bit PID */
	CHECK_EQ(p[2], 0xbc);
	CHECK_EQ(p[3], 0x17);			/* payload only, counter 7 */
	CHECK_EQ(tsde_payload(p, &off), 184);
	CHECK_EQ(off, 4);
	CHECK_EQ(p[4], 0x40);
	CHECK_EQ(p[187], (u8)(0x40 + 183));

	tsde_make_packet(p, 0x100, 2, 3, 10, 0);	/* field + payload */
	CHECK_EQ(p[4], 10);
	CHECK_EQ(p[14], 0xFF);
	CHECK_EQ(tsde_payload(p, &off), 173);
	CHECK_EQ(off, 15);
	CHECK_EQ(p[15], 0);

	tsde_make_packet(p, 0x100, 2, 3, 182, 0);	/* one payload byte */
	CHECK_EQ(tsde_payload(p, &off), 1);
	CHECK_EQ(off, 187);
	p[4] = 183;					/* too long with a payload */
	CHECK_EQ(tsde_payload(p, &off), 0);
	tsde_make_packet(p, 0x100, 2, 2, 183, 0);	/* the field alone */
	CHECK_EQ(tsde_payload(p, &off), 0);
	tsde_make_packet(p, 0x100, 2, 0, 0, 0);		/* reserved */
	CHECK_EQ(tsde_payload(p, &off), 0);
	CHECK_EQ(tsde_err_sts[TSDE_ERR_ADAP_LEN], 0x0D0);
	CHECK_EQ(tsde_err_en[TSDE_ERR_ADAP_LEN], 0x0C0);
}

int main(void)
{
	test_regs();
	test_freq();
	test_lists();
	test_packets();
	TEST_DONE();
}
