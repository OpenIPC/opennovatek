// SPDX-License-Identifier: GPL-2.0
/* Host tests for open_kdrv_ssca: checks, scale factors, stripes, registers, link list. */
#include <stddef.h>
#include "host.h"
#include "../kdrv_ssca/ssca_logic.h"

static struct ssca_job_cfg cfg(uint32_t iw, uint32_t ih, uint32_t ifmt, uint32_t ow, uint32_t oh,
			       uint32_t ofmt)
{
	struct ssca_job_cfg c;

	memset(&c, 0, sizeof(c));
	c.in.addr[0] = 0x09600000;
	c.in.addr[1] = 0x09600000 + iw * ih;
	c.in.width = iw;
	c.in.height = ih;
	c.in.lofs = iw * ssca_fmt_tab[ifmt].bpp;
	c.in.fmt = ifmt;
	c.out.addr[0] = 0x09a00000;
	c.out.addr[1] = 0x09a00000 + ow * oh;
	c.out.width = ow;
	c.out.height = oh;
	c.out.lofs = ow * ssca_fmt_tab[ofmt].bpp;
	c.out.fmt = ofmt;
	return c;
}

static void test_layout(void)
{
	CHECK_EQ(sizeof(struct ssca_img), 0x1c);
	CHECK_EQ(offsetof(struct ssca_img, width), 0x0a);
	CHECK_EQ(offsetof(struct ssca_img, fmt), 0x10);
	CHECK_EQ(offsetof(struct ssca_img, alpha), 0x18);
	CHECK_EQ(offsetof(struct ssca_job_cfg, in), 0x04);
	CHECK_EQ(offsetof(struct ssca_job_cfg, out), 0x20);
	CHECK_EQ(offsetof(struct ssca_job_cfg, status), 0x40);
}

static void test_rate(void)
{
	struct ssca_rate r;

	/* 2:1 down: integer step 2, no fraction */
	ssca_cal_rate(1920, 960, &r);
	CHECK_EQ(r.up, 0);
	CHECK_EQ(r.dnrate, 1);
	CHECK_EQ(ssca_step(&r), 0x20044);	/* (1919 << 16) / 959 */
	/* 1.5:1 down */
	ssca_cal_rate(1501, 1001, &r);
	CHECK_EQ(r.dnrate, 0);
	CHECK_EQ(r.sfact, 0x8000);
	CHECK_EQ(ssca_step(&r), 0x18000);
	/* 1:2 up */
	ssca_cal_rate(641, 1281, &r);
	CHECK_EQ(r.up, 1);
	CHECK_EQ(r.dnrate, 0);
	CHECK_EQ(r.sfact, 0x8000);
	CHECK_EQ(ssca_step(&r), 0x8000);
	/* same size */
	ssca_cal_rate(704, 704, &r);
	CHECK_EQ(r.up, 0);
	CHECK_EQ(ssca_step(&r), 0x10000 + 0);
	CHECK_EQ(r.sfact, 0);
}

static void test_lpf(void)
{
	int i;

	CHECK_EQ(ssca_lpf_idx(704, 704), 0);
	CHECK_EQ(ssca_lpf_idx(1000, 2000), 0);
	CHECK_EQ(ssca_lpf_idx(1040, 1000), 0);	/* 1.04 */
	CHECK_EQ(ssca_lpf_idx(1060, 1000), 1);	/* 1.06 */
	CHECK_EQ(ssca_lpf_idx(1250, 1000), 1);	/* 1.25 = 0x500 */
	CHECK_EQ(ssca_lpf_idx(1300, 1000), 2);
	CHECK_EQ(ssca_lpf_idx(1920, 960), 4);	/* 2.0 = 0x800 */
	CHECK_EQ(ssca_lpf_idx(1600, 100), 12);
	for (i = 0; i < 13; i++)
		CHECK_EQ(2 * (ssca_lpf_tab[i][0] + ssca_lpf_tab[i][1] + ssca_lpf_tab[i][2]) +
			 ssca_lpf_tab[i][3], 64);
}

static void test_checks(void)
{
	struct ssca_job_cfg c = cfg(704, 576, SSCA_FMT_420SP_UV, 352, 288, SSCA_FMT_420SP_UV);

	CHECK_EQ(ssca_check_cfg(&c), 0);
	c.in.width = 703;			/* 4:2:0 wants even widths */
	CHECK_EQ(ssca_check_cfg(&c), -1);
	c = cfg(704, 576, SSCA_FMT_420SP_UV, 352, 288, SSCA_FMT_420SP_UV);
	c.in.addr[1] = 0;			/* no UV plane */
	CHECK_EQ(ssca_check_cfg(&c), -1);
	c = cfg(1920, 1080, SSCA_FMT_Y8, 100, 60, SSCA_FMT_Y8);	/* 19.2x */
	CHECK_EQ(ssca_check_cfg(&c), -1);
	c = cfg(1600, 960, SSCA_FMT_Y8, 100, 60, SSCA_FMT_Y8);	/* 16x */
	CHECK_EQ(ssca_check_cfg(&c), 0);
	c = cfg(64, 64, SSCA_FMT_Y8, 64, 64, SSCA_FMT_ARGB8888);
	CHECK_EQ(ssca_check_cfg(&c), -1);	/* Y8 to colour */
	c = cfg(4097, 64, SSCA_FMT_Y8, 64, 64, SSCA_FMT_Y8);
	CHECK_EQ(ssca_check_cfg(&c), -1);
	c = cfg(64, 3, SSCA_FMT_Y8, 64, 64, SSCA_FMT_Y8);
	CHECK_EQ(ssca_check_cfg(&c), -1);
	c = cfg(64, 64, SSCA_FMT_ARGB8888, 32, 32, SSCA_FMT_ARGB8888);
	c.in.lofs = 64 * 4 - 4;			/* line offset too small */
	CHECK_EQ(ssca_check_cfg(&c), -1);
	c = cfg(64, 64, SSCA_FMT_Y8, 32, 32, SSCA_FMT_Y8);
	c.in.fmt = 9;
	CHECK_EQ(ssca_check_cfg(&c), -1);
	c = cfg(64, 64, SSCA_FMT_Y8, 32, 32, SSCA_FMT_Y8);
	c.op = SSCA_OP_INTEGRAL;
	CHECK_EQ(ssca_check_cfg(&c), 0);
	c.in.width = 1026;
	c.in.lofs = 1026;
	CHECK_EQ(ssca_check_cfg(&c), -1);
}

/* stripes cover the input with overlap and the output exactly */
static void check_stripes(uint32_t in_w, uint32_t out_w, int expect_n)
{
	struct ssca_stripe st[SSCA_MAX_STRIPES];
	struct ssca_rate r;
	uint32_t j = 0;
	int n, k;

	ssca_cal_rate(in_w, out_w, &r);
	n = ssca_plan_stripes(in_w, out_w, ssca_step(&r), st);
	CHECK_EQ(n, expect_n);
	if (n < 1)
		return;
	CHECK_EQ(st[0].in_x, 0);
	CHECK_EQ(st[n - 1].in_x + st[n - 1].in_w, in_w);
	for (k = 0; k < n; k++) {
		uint64_t first = (uint64_t)st[k].out_x * ssca_step(&r);
		uint64_t last = (uint64_t)(st[k].out_x + st[k].out_w - 1) * ssca_step(&r);

		CHECK_EQ(st[k].out_x, j);
		CHECK(st[k].in_w <= 2047);
		CHECK(st[k].out_w > 0);
		/* the first sample's position, relative to the stripe */
		CHECK_EQ(((uint64_t)st[k].ofs_int << 16 | st[k].ofs_frac) +
			 ((uint64_t)st[k].in_x << 16), first);
		/* every sample of the stripe inside it */
		CHECK((last >> 16) < (uint64_t)st[k].in_x + st[k].in_w);
		if (k + 1 < n) {
			CHECK_EQ(st[k].out_w % 2, 0);
			CHECK_EQ(st[k + 1].in_x, st[k].in_x + st[k].in_w - SSCA_STRIPE_OVERLAP);
			CHECK(st[k].ofs_int <= 0x1ff);
		}
		j += st[k].out_w;
	}
	CHECK_EQ(j, out_w);
}

static void test_stripes(void)
{
	check_stripes(704, 352, 1);
	check_stripes(1024, 2048, 1);
	check_stripes(1920, 960, 2);
	check_stripes(1920, 1920, 2);
	check_stripes(2560, 640, 3);
	check_stripes(3840, 1920, 4);
	check_stripes(4096, 4096, 5);
	check_stripes(4096, 256, 5);
	check_stripes(1280, 2560, 2);
	/* 1984 = 1024 + 960: the last stripe would be 64 wide, 896-wide stripes instead */
	check_stripes(1985, 1000, 3);
}

#define R(off) regs[(off) / 4]

static void test_program(void)
{
	struct ssca_job_cfg c = cfg(1920, 1080, SSCA_FMT_420SP_UV, 960, 540, SSCA_FMT_420SP_UV);
	struct ssca_write w[SSCA_MAX_WRITES];
	struct ssca_stripe st[SSCA_MAX_STRIPES];
	struct ssca_rate r;
	uint32_t regs[SSCA_REG_SIZE / 4];
	int n, i;

	c.in.data_type = SSCA_TYPE_BT601;
	c.out.data_type = SSCA_TYPE_BT709;	/* both types come from the input */
	ssca_cal_rate(1920, 960, &r);
	CHECK_EQ(ssca_plan_stripes(1920, 960, ssca_step(&r), st), 2);
	memset(regs, 0, sizeof(regs));
	n = ssca_program_scale(&c, &st[1], SSCA_INT_FRM_END, w);
	CHECK(n <= SSCA_MAX_WRITES);
	for (i = 0; i < n; i++) {
		CHECK(w[i].off < SSCA_REG_SIZE);
		regs[w[i].off / 4] = w[i].val;
	}
	CHECK_EQ(R(SSCA_CFG), 0x5 | 0x50 | SSCA_CFG_SCALE_EN | (1 << 16) | (1 << 18));
	CHECK_EQ(R(SSCA_INTEN), SSCA_INT_FRM_END);
	CHECK_EQ(R(SSCA_IN_SIZE), st[1].in_w | (1080u << 16));
	CHECK_EQ(R(SSCA_IN_ADDR), 0x09600000 + st[1].in_x);
	CHECK_EQ(R(SSCA_IN_UV), 0x09600000 + 1920 * 1080 + st[1].in_x);
	CHECK_EQ(R(SSCA_IN_LOFS), 1920);
	CHECK_EQ(R(SSCA_OUT_SIZE), st[1].out_w | (540u << 16));
	CHECK_EQ(R(SSCA_OUT_ADDR), 0x09a00000 + st[1].out_x);
	CHECK_EQ(R(SSCA_OUT_UV), 0x09a00000 + 960 * 540 + st[1].out_x);
	CHECK_EQ(R(SSCA_INIT_OFS), st[1].ofs_int | ((uint32_t)st[1].ofs_frac << 16));
	CHECK_EQ(R(SSCA_SCALE_CTRL), (1 << 2) | (1 << 7));
	CHECK_EQ(R(SSCA_SFACT), 0x0044 | (0x0079u << 16));	/* 1919 / 959, 1079 / 539 */
	/* 2:1: row 4 of the taps, UV modes 2 */
	CHECK_EQ(R(SSCA_LPF_H_Y), 0 | (1u << 16));
	CHECK_EQ(R(SSCA_LPF_H_Y + 4), 13 | (36u << 16));
	CHECK_EQ(R(SSCA_LPF_H_UV), (1u << 16) | (2u << 28) | (2u << 30));
	CHECK_EQ(R(SSCA_LPF_V_A + 4), 13 | (36u << 16));
	CHECK_EQ(R(SSCA_CLAMP_YU), 16 | (235 << 8) | (16 << 16) | (240u << 24));
	CHECK_EQ(R(SSCA_CLAMP_V), 16 | (240 << 8));
	CHECK_EQ(R(SSCA_H_WET), 0xffffffff);
	CHECK_EQ(R(SSCA_ALPHA), 0xff00);

	/* YUV to ARGB: alpha from the source's alpha value, full range clamps */
	c = cfg(64, 64, SSCA_FMT_422UYVY, 64, 64, SSCA_FMT_ARGB8888);
	c.in.alpha = 0x80;
	c.out.alpha = 7;
	ssca_cal_rate(64, 64, &r);
	CHECK_EQ(ssca_plan_stripes(64, 64, ssca_step(&r), st), 1);
	n = ssca_program_scale(&c, &st[0], 0, w);
	memset(regs, 0, sizeof(regs));
	for (i = 0; i < n; i++)
		regs[w[i].off / 4] = w[i].val;
	CHECK_EQ(R(SSCA_ALPHA), 0x8007);
	CHECK_EQ(R(SSCA_CLAMP_YU), 0 | (255 << 8) | (0 << 16) | (255u << 24));
	CHECK_EQ(R(SSCA_IN_UV), 0);
	CHECK_EQ(R(SSCA_OUT_UV), 0);
}

static void test_ll(void)
{
	struct ssca_job_cfg c = cfg(1920, 1080, SSCA_FMT_420SP_UV, 960, 540, SSCA_FMT_420SP_UV);
	static uint32_t ll[2 * SSCA_LL_MAX_CMDS];
	const uint32_t pa = 0x08000000;
	int n, k, nexts = 0, writes = 0;

	n = ssca_build_ll(&c, pa, ll, SSCA_LL_MAX_CMDS);
	CHECK(n > 0);
	for (k = 0; k < n; k++) {
		uint32_t lo = ll[2 * k], hi = ll[2 * k + 1];

		if ((hi >> 28) == 8) {
			CHECK_EQ(hi & 0xfff0000, 0xf000000);
			CHECK((hi & 0x1fff) < SSCA_REG_SIZE);
			writes++;
		} else if ((hi >> 28) == 2) {
			uint32_t next = ((hi & 0xffff) << 24) | (lo >> 8);

			/* to the following command, 16-byte aligned */
			CHECK_EQ(next, pa + (uint32_t)(k + 1) * 8);
			CHECK_EQ(next & 0xf, 0);
			nexts++;
		} else {
			CHECK_EQ(hi, 0);
			CHECK_EQ(k, n - 1);
		}
	}
	CHECK_EQ(nexts, 1);		/* two stripes */
	CHECK(writes >= 2 * 32);
	CHECK_EQ(ll[2 * (n - 1) + 1], 0);

	/* one stripe: writes and the end */
	c = cfg(704, 576, SSCA_FMT_Y8, 352, 288, SSCA_FMT_Y8);
	n = ssca_build_ll(&c, pa, ll, SSCA_LL_MAX_CMDS);
	CHECK(n > 0);
	CHECK_EQ(ll[2 * (n - 1) + 1], 0);
	CHECK_EQ(ll[1], SSCA_LL_WRITE_HI(SSCA_CTRL));
	CHECK_EQ(ll[0], 0);
	CHECK_EQ(ll[3], SSCA_LL_WRITE_HI(SSCA_CFG));
	CHECK_EQ(ll[2], SSCA_CFG_SCALE_EN);
	/* too small a buffer, a bad job */
	CHECK_EQ(ssca_build_ll(&c, pa, ll, 10), -1);
	c.out.addr[0] = 0;
	CHECK_EQ(ssca_build_ll(&c, pa, ll, SSCA_LL_MAX_CMDS), -1);
	/* integral image */
	c = cfg(640, 480, SSCA_FMT_Y8, 640, 480, SSCA_FMT_Y8);
	c.op = SSCA_OP_INTEGRAL;
	n = ssca_build_ll(&c, pa, ll, SSCA_LL_MAX_CMDS);
	CHECK_EQ(n, 10);
	CHECK_EQ(ll[0], SSCA_CFG_INTEGRAL_EN);
}
/* 1920x1080->960x540 NV12 (probe 772), recorded from the vendor modules; hi 0 = next / end */
static const uint32_t ssca_vec772[][2] = {
	{ 0x000, 0x00000000 }, { 0x004, 0x00051055 }, { 0x008, 0x40000000 }, { 0x020, 0x04380400 },
	{ 0x028, 0x00000780 }, { 0x02c, 0x09600000 }, { 0x030, 0x00000000 }, { 0x034, 0x00000084 },
	{ 0x038, 0x00790044 }, { 0x03c, 0x00010000 }, { 0x040, 0x0024000d }, { 0x044, 0x00010000 },
	{ 0x048, 0x0024000d }, { 0x04c, 0xa0010000 }, { 0x050, 0x0024000d }, { 0x054, 0x00010000 },
	{ 0x058, 0x0024000d }, { 0x05c, 0x0000ff00 }, { 0x060, 0xffffffff }, { 0x064, 0x021c01f8 },
	{ 0x068, 0xf010eb10 }, { 0x06c, 0x0000f010 }, { 0x070, 0x000003c0 }, { 0x074, 0x0c840000 },
	{ 0x080, 0x00010000 }, { 0x084, 0x0024000d }, { 0x088, 0x00010000 }, { 0x08c, 0x0024000d },
	{ 0x090, 0xffffffff }, { 0x098, 0x00000000 }, { 0x09c, 0x09800000 }, { 0x0a0, 0x00000000 },
	{ 0x0a4, 0x0ca40000 }, { 0xfff, 0 }, { 0x000, 0x00000000 }, { 0x004, 0x00051055 },
	{ 0x008, 0x40000000 }, { 0x020, 0x043803c0 }, { 0x028, 0x00000780 }, { 0x02c, 0x096003c0 },
	{ 0x030, 0x85e00030 }, { 0x034, 0x00000084 }, { 0x038, 0x00790044 }, { 0x03c, 0x00010000 },
	{ 0x040, 0x0024000d }, { 0x044, 0x00010000 }, { 0x048, 0x0024000d }, { 0x04c, 0xa0010000 },
	{ 0x050, 0x0024000d }, { 0x054, 0x00010000 }, { 0x058, 0x0024000d }, { 0x05c, 0x0000ff00 },
	{ 0x060, 0xffffffff }, { 0x064, 0x021c01c8 }, { 0x068, 0xf010eb10 }, { 0x06c, 0x0000f010 },
	{ 0x070, 0x000003c0 }, { 0x074, 0x0c8401f8 }, { 0x080, 0x00010000 }, { 0x084, 0x0024000d },
	{ 0x088, 0x00010000 }, { 0x08c, 0x0024000d }, { 0x090, 0xffffffff }, { 0x098, 0x00000000 },
	{ 0x09c, 0x098003c0 }, { 0x0a0, 0x00000000 }, { 0x0a4, 0x0ca401f8 }, { 0xfff, 0 },
};
/* 3840x64->1920x32 NV12 (probe 775), recorded from the vendor modules; hi 0 = next / end */
static const uint32_t ssca_vec775[][2] = {
	{ 0x000, 0x00000000 }, { 0x004, 0x00051055 }, { 0x008, 0x40000000 }, { 0x020, 0x00400400 },
	{ 0x028, 0x00000f00 }, { 0x02c, 0x09600000 }, { 0x030, 0x00000000 }, { 0x034, 0x00000084 },
	{ 0x038, 0x08420022 }, { 0x03c, 0x00010000 }, { 0x040, 0x0024000d }, { 0x044, 0x00010000 },
	{ 0x048, 0x0024000d }, { 0x04c, 0xa0010000 }, { 0x050, 0x0024000d }, { 0x054, 0x00010000 },
	{ 0x058, 0x0024000d }, { 0x05c, 0x0000ff00 }, { 0x060, 0xffffffff }, { 0x064, 0x002001f8 },
	{ 0x068, 0xf010eb10 }, { 0x06c, 0x0000f010 }, { 0x070, 0x00000780 }, { 0x074, 0x0c870000 },
	{ 0x080, 0x00010000 }, { 0x084, 0x0024000d }, { 0x088, 0x00010000 }, { 0x08c, 0x0024000d },
	{ 0x090, 0xffffffff }, { 0x098, 0x00000000 }, { 0x09c, 0x09800000 }, { 0x0a0, 0x00000000 },
	{ 0x0a4, 0x0ca70000 }, { 0xfff, 0 }, { 0x000, 0x00000000 }, { 0x004, 0x00051055 },
	{ 0x008, 0x40000000 }, { 0x020, 0x00400400 }, { 0x028, 0x00000f00 }, { 0x02c, 0x096003c0 },
	{ 0x030, 0x42f00030 }, { 0x034, 0x00000084 }, { 0x038, 0x08420022 }, { 0x03c, 0x00010000 },
	{ 0x040, 0x0024000d }, { 0x044, 0x00010000 }, { 0x048, 0x0024000d }, { 0x04c, 0xa0010000 },
	{ 0x050, 0x0024000d }, { 0x054, 0x00010000 }, { 0x058, 0x0024000d }, { 0x05c, 0x0000ff00 },
	{ 0x060, 0xffffffff }, { 0x064, 0x002001e0 }, { 0x068, 0xf010eb10 }, { 0x06c, 0x0000f010 },
	{ 0x070, 0x00000780 }, { 0x074, 0x0c8701f8 }, { 0x080, 0x00010000 }, { 0x084, 0x0024000d },
	{ 0x088, 0x00010000 }, { 0x08c, 0x0024000d }, { 0x090, 0xffffffff }, { 0x098, 0x00000000 },
	{ 0x09c, 0x098003c0 }, { 0x0a0, 0x00000000 }, { 0x0a4, 0x0ca701f8 }, { 0xfff, 0 },
	{ 0x000, 0x00000000 }, { 0x004, 0x00051055 }, { 0x008, 0x40000000 }, { 0x020, 0x00400400 },
	{ 0x028, 0x00000f00 }, { 0x02c, 0x09600780 }, { 0x030, 0x82b00030 }, { 0x034, 0x00000084 },
	{ 0x038, 0x08420022 }, { 0x03c, 0x00010000 }, { 0x040, 0x0024000d }, { 0x044, 0x00010000 },
	{ 0x048, 0x0024000d }, { 0x04c, 0xa0010000 }, { 0x050, 0x0024000d }, { 0x054, 0x00010000 },
	{ 0x058, 0x0024000d }, { 0x05c, 0x0000ff00 }, { 0x060, 0xffffffff }, { 0x064, 0x002001e0 },
	{ 0x068, 0xf010eb10 }, { 0x06c, 0x0000f010 }, { 0x070, 0x00000780 }, { 0x074, 0x0c8703d8 },
	{ 0x080, 0x00010000 }, { 0x084, 0x0024000d }, { 0x088, 0x00010000 }, { 0x08c, 0x0024000d },
	{ 0x090, 0xffffffff }, { 0x098, 0x00000000 }, { 0x09c, 0x09800780 }, { 0x0a0, 0x00000000 },
	{ 0x0a4, 0x0ca703d8 }, { 0xfff, 0 }, { 0x000, 0x00000000 }, { 0x004, 0x00051055 },
	{ 0x008, 0x40000000 }, { 0x020, 0x004003c0 }, { 0x028, 0x00000f00 }, { 0x02c, 0x09600b40 },
	{ 0x030, 0xc2700030 }, { 0x034, 0x00000084 }, { 0x038, 0x08420022 }, { 0x03c, 0x00010000 },
	{ 0x040, 0x0024000d }, { 0x044, 0x00010000 }, { 0x048, 0x0024000d }, { 0x04c, 0xa0010000 },
	{ 0x050, 0x0024000d }, { 0x054, 0x00010000 }, { 0x058, 0x0024000d }, { 0x05c, 0x0000ff00 },
	{ 0x060, 0xffffffff }, { 0x064, 0x002001c8 }, { 0x068, 0xf010eb10 }, { 0x06c, 0x0000f010 },
	{ 0x070, 0x00000780 }, { 0x074, 0x0c8705b8 }, { 0x080, 0x00010000 }, { 0x084, 0x0024000d },
	{ 0x088, 0x00010000 }, { 0x08c, 0x0024000d }, { 0x090, 0xffffffff }, { 0x098, 0x00000000 },
	{ 0x09c, 0x09800b40 }, { 0x0a0, 0x00000000 }, { 0x0a4, 0x0ca705b8 }, { 0xfff, 0 },
};

/* compare a configuration's list with a vendor list (writes; "next"/end as 0xfff) */
static void check_vec(const struct ssca_job_cfg *c, const uint32_t (*v)[2], int nv)
{
	static uint32_t ll[2 * SSCA_LL_MAX_CMDS];
	int n, k, j = 0;

	n = ssca_build_ll(c, 0x08000000, ll, SSCA_LL_MAX_CMDS);
	CHECK(n > 0);
	for (k = 0; k < n && j < nv; k++) {
		uint32_t hi = ll[2 * k + 1], lo = ll[2 * k];

		if ((hi >> 28) == 8) {
			/* the open driver pads before a "next" by repeating the last write */
			if (k && ll[2 * k - 1] == hi && ll[2 * k - 2] == lo && v[j][0] == 0xfff)
				continue;
			if (v[j][0] != (hi & 0x1fff) || v[j][1] != lo)
				fprintf(stderr, "cmd %d: [0x%03x] = 0x%08x, vendor [0x%03x] = 0x%08x\n", k,
					hi & 0x1fff, lo, v[j][0], v[j][1]);
			CHECK_EQ(hi & 0x1fff, v[j][0]);
			CHECK_EQ(lo, v[j][1]);
		} else {
			CHECK_EQ(v[j][0], 0xfff);
		}
		j++;
	}
	CHECK_EQ(j, nv);
	CHECK_EQ(k, n);
}

static void test_vendor(void)
{
	struct ssca_job_cfg c = cfg(1920, 1080, SSCA_FMT_420SP_UV, 960, 540, SSCA_FMT_420SP_UV);

	/* the probe's pictures */
	c.in.addr[1] = c.out.addr[0] = 0x09800000;
	c.out.addr[0] = 0x0c840000;
	c.out.addr[1] = 0x0c840000 + 0x200000;
	c.in.data_type = c.out.data_type = 1;
	check_vec(&c, ssca_vec772, sizeof(ssca_vec772) / sizeof(ssca_vec772[0]));
	c = cfg(3840, 64, SSCA_FMT_420SP_UV, 1920, 32, SSCA_FMT_420SP_UV);
	c.in.addr[1] = 0x09800000;
	c.out.addr[0] = 0x0c870000;
	c.out.addr[1] = 0x0c870000 + 0x200000;
	c.in.data_type = c.out.data_type = 1;
	check_vec(&c, ssca_vec775, sizeof(ssca_vec775) / sizeof(ssca_vec775[0]));
}

int main(void)
{
	test_layout();
	test_rate();
	test_lpf();
	test_checks();
	test_stripes();
	test_program();
	test_ll();
	test_vendor();
	TEST_DONE();
}
