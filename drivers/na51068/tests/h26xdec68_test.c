// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_h26xdec's NA51068 parts: the chip constants the
 * shared sources take from include/kdrv_videodec/h26xd_chip.h, the H.264
 * picture list in the vendor's order and values (h26xdec/h26xd_hw68.c,
 * docs/h26xdec.md), and the reduced copy's 0x1894 word and layout for
 * the four NA51068 sub ratios. The shared link-list encoding and tables
 * are covered by NA51103's h26xdec_test.
 */
#include "host.h"
#include <kdrv_videodec/h26xd_chip.h>
#include "../../na51103/h26xdec/h26xd_hw.c"
#include "../h26xdec/h26xd_hw68.c"

/* the commands of a list: register (or op tag) and value */
struct cmd {
	u32 reg, val;
};

#define POLL(r)		(0x80000000u | (r))
#define LINK		0xc0000000u

static int decode(const u32 *buf, int n, struct cmd *out)
{
	int i, k = 0;

	for (i = 0; i < n; i += 2, k++) {
		u32 op = buf[i] >> 28;

		CHECK_EQ((buf[i] >> 20) & 0xff, 7);	/* the job id on every command */
		if (op == H26XD_LL_OP_LINK)
			out[k].reg = LINK;
		else if (op == H26XD_LL_OP_POLL)
			out[k].reg = POLL(buf[i] & 0x7ffff);
		else
			out[k].reg = buf[i] & 0x7ffff;
		out[k].val = buf[i + 1];
	}
	return k;
}

static void test_chip(void)
{
	static const char *const clk[5] = H26XD_CHIP_CLOCKS;

	CHECK(!strcmp(H26XD_CHIP_NAME, "NA51068"));
	CHECK(!strcmp(clk[4], "h26xd_pclk"));
	CHECK(!strcmp(H26XD_CHIP_PROC_LEVEL, "dbglevel"));
	CHECK_EQ(H26XD_CHIP_LL_RESET_POLL, 0);
	CHECK_EQ(H26XD_CHIP_H264_IRQ_FLG, 1);
	CHECK_EQ(H26XD_CHIP_WRAP_ENABLE, 0x20222);
	CHECK_EQ(H26XD_CHIP_BIN_CFG_INIT, 0x11f);
	CHECK_EQ(H264D_SUB_CTRL_WORD(6), 7);
}

static void test_list(void)
{
	/* LLD_H264DEC_TriggerBin's order and constants (0x00102b00) */
	static const struct cmd want[] = {
		{ LINK, 0x1000 + 8 },
		{ 0x1800, 2 }, { 0x0000, 0 }, { 0x103c, 0x1f },
		{ 0x1814, 0 }, { 0x1000, 1 }, { POLL(0x1000), 1 << 16 },
		{ 0x1814, 1 }, { POLL(0x1814), 1 << 16 }, { 0x1814, 2 },
		{ 0x104c, 0 }, { 0x1050, 0x8000 }, { 0x1054, 3 },
		{ 0x1100, 0x7fffffff }, { 0x1038, 7 },
		{ 0x1024, 0xa024 }, { 0x180c, 0x321 },
		{ 0x1894, 7 }, { 0x1898, 0xb000 }, { 0x189c, 0xb800 }, { 0x18a0, 0x30 },
		{ 0x1004, 0x10a0 }, { 0x100c, 0x2c }, { 0x1010, 0x100 }, { 0x1014, 0x1a },
		{ 0x101c, 8 }, { 0x1020, 9 }, { 0x1008, 0x00c000c0 },
		{ 0x1018, 0xa018 }, { 0x1028, 0xa028 }, { 0x102c, 0xa02c }, { 0x1030, 1234 },
		{ 0x1040, 0x20000 }, { 0x1044, 0x29000 }, { 0x1048, 0x2e000 },
		{ 0x1068, 1 }, { 0x10c8, 0x2000 }, { 0x10d0, 0xffff0005 }, { 0x10d8, 7 },
		{ 0x1814, 0 }, { 0x1000, 1 }, { POLL(0x1000), 1 << 16 },
		{ 0x1814, 1 }, { POLL(0x1814), 1 << 16 }, { 0x1814, 2 },
		{ 0x1000, 2 },
		{ LINK, H26XD_LL_END },
	};
	struct h264d_pic_cfg c = {
		.pic_size = 0x10a0, .seq_cfg = 0x2c, .pic_cfg_i = 0x100, .pic_cfg_ii = 0x1a,
		.top_poc = 8, .bottom_poc = 9, .line_offset = 0x00c000c0,
		.qmat_pa = 0xa018, .rpic_dpb_pa = 0xa024, .rpic_list_pa = 0xa028,
		.bsdma_pa = 0xa02c, .dec_max_len = 1234,
		.y = 0x20000, .uv = 0x29000, .col = 0x2e000, .bin_list = 0x321,
		.hw_timeout = 0x1234,	/* not used on NA51068 */
		.sub_ctrl = 7, .sub_y = 0xb000, .sub_uv = 0xb800, .sub_stride = 0x30,
	};
	static u32 buf[256];
	struct cmd got[128];
	struct h26xd_ll ll;
	int n, i;

	h26xd_ll_init(&ll, buf, 0x1000, 256, 7);
	h264d_build_ll(&ll, &c);
	CHECK(!ll.overflow);
	n = decode(buf, ll.n, got);
	CHECK_EQ(n, (int)(sizeof(want) / sizeof(want[0])));
	for (i = 0; i < n && i < (int)(sizeof(want) / sizeof(want[0])); i++) {
		if (got[i].reg != want[i].reg || got[i].val != want[i].val)
			fprintf(stderr, "command %d: %08x = %08x, want %08x = %08x\n", i,
				got[i].reg, got[i].val, want[i].reg, want[i].val);
		CHECK_EQ(got[i].reg, want[i].reg);
		CHECK_EQ(got[i].val, want[i].val);
	}
	/* no NA51103-only words */
	for (i = 0; i < n; i++)
		CHECK(got[i].reg != 0x1808 && got[i].reg != 0x1104);

	/* the vendor's default, disable_mv_wo: REC_COL 0, EOS_ERR_MODE 0xf */
	c.col = 0;
	h26xd_ll_init(&ll, buf, 0x1000, 256, 7);
	h264d_build_ll(&ll, &c);
	n = decode(buf, ll.n, got);
	for (i = 0; i < n; i++) {
		if (got[i].reg == 0x1048)
			CHECK_EQ(got[i].val, 0);
		if (got[i].reg == 0x10d8)
			CHECK_EQ(got[i].val, 0xf);
	}
}

static void test_sub(void)
{
	/* ratio -> 0x1894 bits, line offset, lines; 1920x1088 (120 x 68 MBs) and 176x144 */
	static const struct {
		u32 ratio, mbs_w, mbs_h, code, stride, height;
	} t[] = {
		{ 2, 120, 68, 0, 960, 544 },
		{ 4, 120, 68, 6, 480, 272 },
		{ 8, 120, 68, 2, 960, 272 },	/* half the width, a quarter of the height */
		{ 16, 120, 68, 4, 480, 544 },	/* a quarter of the width, half the height */
		{ 4, 11, 9, 6, 48, 48 },	/* 44 x 36: 16-aligned */
		{ 2, 11, 9, 0, 96, 80 },
	};
	u32 code = 0, stride = 0, height = 0;
	unsigned int i;

	for (i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		CHECK(h264d_sub_layout(t[i].ratio, 0, t[i].mbs_w, t[i].mbs_h, &code, &stride, &height));
		CHECK_EQ(code, t[i].code);
		CHECK_EQ(stride, t[i].stride);
		CHECK_EQ(height, t[i].height);
		CHECK_EQ(H264D_SUB_CTRL_WORD(code), 1 | t[i].code);
	}
	/* NA51103's 3/4 and 5/8, other values and a compressed copy: none */
	CHECK(!h264d_sub_layout(32, 0, 120, 68, &code, &stride, &height));
	CHECK(!h264d_sub_layout(64, 0, 120, 68, &code, &stride, &height));
	CHECK(!h264d_sub_layout(3, 0, 120, 68, &code, &stride, &height));
	CHECK(!h264d_sub_layout(2, 1, 120, 68, &code, &stride, &height));
}

int main(void)
{
	test_chip();
	test_list();
	test_sub();
	TEST_DONE();
}
