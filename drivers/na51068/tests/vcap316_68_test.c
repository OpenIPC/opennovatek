// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_vcap316 on NA51068: NA51103's hardware-independent
 * code (vcap_logic.c) built with NA51068's vcap316_chip.h, against the
 * register offsets and values vcap316_common.ko 0.2.12 uses
 * (docs/vcap316-68.md), plus the NA51068 tables (vcap68_logic.h): the
 * MD parameter numbering, the pinmux words, the input mux byte.
 */
#include <stddef.h>
#include "host.h"
#include "../../na51103/vcap316/vcap_logic.c"
#include "../vcap316/vcap68_logic.h"

static void test_layout(void)
{
	CHECK_EQ(VCAP_CH_STRIDE, 0x280);
	CHECK_EQ(VCAP_CH_BASE(15), 15 * 0x280);
	/* unchanged below the mask windows */
	CHECK_EQ(CH_SUBCH(3), 0x006);
	CHECK_EQ(CH_SD_OUT(2), 0x010);
	CHECK_EQ(CH_DMA_W(3), 0x01c);
	CHECK_EQ(CH_DMA_CW(1), 0x020);
	CHECK_EQ(CH_MASK_X(15), 0x0a0);
	CHECK_EQ(CH_MASK_Y(15), 0x0a4);
	/* vcap_dev_ch_param_init: SC +0xA8, SD +0xC8 (0x20 a path), TC +0x1D0, EXT +0x240 */
	CHECK_EQ(CH_SC_X(0), 0x0a8);
	CHECK_EQ(CH_SC_Y(1), 0x0b4);
	CHECK_EQ(CH_SD_CTRL(0), 0x0c8);
	CHECK_EQ(CH_SD_STEP(0), 0x0cc);
	CHECK_EQ(CH_SD_DIV(0), 0x0d0);
	CHECK_EQ(CH_SD_AVG(0), 0x0d4);
	CHECK_EQ(CH_SD_HCOEF(0, 0), 0x0d8);
	CHECK_EQ(CH_SD_VCOEF(0, 1), 0x0e4);
	CHECK_EQ(CH_SD_CTRL(3), 0x0c8 + 3 * 0x20);
	CHECK_EQ(CH_TC_X(0), 0x1d0);
	CHECK_EQ(CH_TC_Y(3), 0x1d4 + 3 * 8);
	CHECK_EQ(CH_EXT_V(0), 0x240);
	CHECK_EQ(CH_EXT_H(3), 0x244 + 3 * 8);
	/* the SDK's sub-block bases: MD +0x178, DMA +0x1F0, LL +0x260 */
	CHECK_EQ(CH_MD_BASE, 0x178);
	CHECK_EQ(CH_MD_END, 0x1d0);
	CHECK_EQ(CH_DMA_ADDR0(0), 0x1f0);
	CHECK_EQ(CH_DMA_UVOFS(3), 0x1fc + 3 * 0x10);
	/* ch_param_init writes the four MD buffer words at +0x230..+0x23C */
	CHECK_EQ(CH_MD_DMA(0), 0x230);
	CHECK_EQ(CH_MD_DMA(3), 0x23c);
	/* vcap_lli_dev_init: LL_CUR +0x260, LL_NEXT +0x268, a halfword a path */
	CHECK_EQ(CH_LL_CUR(0), 0x260);
	CHECK_EQ(CH_LL_NEXT(3), 0x26e);
	CHECK(CH_LL_NEXT(3) + 2 <= VCAP_CH_STRIDE);
	CHECK(CH_EXT_H(3) + 4 <= CH_LL_CUR(0));
}

static void test_lli(void)
{
	/* the park NULL: ch << 24, byte enables 3 / C, the SUBCH word of the 0x280 block */
	CHECK_EQ(vcap_lli_null_ctrl(0, 0), 0x3 << 20 | 0x0);
	CHECK_EQ(vcap_lli_null_ctrl(2, 2), 2 << 24 | 0x3 << 20 | (2 * 0x280 + 4));
	CHECK_EQ(vcap_lli_null_ctrl(15, 3), 15 << 24 | 0xc << 20 | (15 * 0x280 + 4));
	CHECK_EQ(vcap_lli_ctrl_reg(LLI_OP_UPDATE, 1, 0xf, 0x280 + CH_DMA_ADDR0(0)),
		 0x2u << 29 | 1 << 24 | 0xf << 20 | 0x470);
}

static void test_md(void)
{
	u32 ch[VCAP_CH_STRIDE / 4], v;
	int l;

	memset(ch, 0, sizeof(ch));
	vcap_md_defaults(ch);
	/* vcap_md_init's values at +0x180.. (NA51103's +0x140.. moved by 0x40) */
	CHECK_EQ(ch[0x180 / 4], 0x73320020);
	CHECK_EQ(ch[0x184 / 4], 0x40000a00);
	CHECK_EQ(ch[0x188 / 4], 0x4646401e);
	for (l = 0; l < 4; l++) {
		CHECK_EQ(ch[(0x190 + l * 0x10) / 4], 0x7fe00020);
		CHECK_EQ(ch[(0x194 + l * 0x10) / 4], 0x00334e72);
		CHECK_EQ(ch[(0x198 + l * 0x10) / 4], 0x00007f00);
		CHECK_EQ(ch[(0x19c + l * 0x10) / 4], 0x00800c80);
	}
	CHECK_EQ(ch[0x140 / 4], 0);		/* nothing at NA51103's offsets */

	/* ABI ids: 0..3 as NA51103, no OUTPUT_MODE, 4..16 are NA51103's 5..17 */
	CHECK_EQ(VCAP_IOC_MD_PID_IN(3), 3);
	CHECK_EQ(VCAP_IOC_MD_PID_IN(4), 5);		/* LVL_ALPHA */
	CHECK_EQ(VCAP_IOC_MD_PID_IN(12), 13);		/* LVL_LUMA_DIFF_THRES */
	CHECK_EQ(VCAP_IOC_MD_PID_IN(16), 17);		/* LVL_GM_MD2_THRES */
	CHECK(VCAP_IOC_MD_PID_IN(17) >= VCAP_MD_PARAM_MAX);
	CHECK(VCAP_IOC_MD_PID_IN(0xffffffffu) >= VCAP_MD_PARAM_MAX);
	CHECK_EQ(VCAP_IOC_MD_PID_OUT(13), 12);
	CHECK_EQ(VCAP_IOC_MD_PID_OUT(2), 2);
	/* luma difference of level 1 (ABI 12): +0x1A8 [7:0] */
	CHECK_EQ(vcap_md_param_set(ch, VCAP_IOC_MD_PID_IN(12), 1, 77), 0);
	CHECK_EQ(ch[0x1a8 / 4] & 0xff, 77);
	CHECK_EQ(vcap_md_param_get(ch, VCAP_IOC_MD_PID_IN(12), 1, &v), 0);
	CHECK_EQ(v, 77);
	/* alpha of level 0 (ABI 4) writes 1 - alpha too: +0x190 */
	CHECK_EQ(vcap_md_param_set(ch, VCAP_IOC_MD_PID_IN(4), 0, 100), 0);
	CHECK_EQ(ch[0x190 / 4], (32768u - 100) << 16 | 100);
	/* the texture threshold (ABI 14) splits over +0x198 [31:27] and +0x19C [5:0] */
	CHECK_EQ(vcap_md_param_set(ch, VCAP_IOC_MD_PID_IN(14), 0, 0x5a5), 0);
	CHECK_EQ(ch[0x198 / 4] >> 27, 0x5);
	CHECK_EQ(ch[0x19c / 4] & 0x3f, 0x5a5 >> 5);
	/* tamper: type and thresholds at +0x184 / +0x188 */
	CHECK_EQ(vcap_td_param_set(ch, 0, 1), 0);
	CHECK_EQ(ch[0x184 / 4], 0x40010a00);
	CHECK_EQ(vcap_td_param_set(ch, 3, 0x80), 0);
	CHECK_EQ(ch[0x188 / 4], 0x4680401e);
	/* the region at +0x178 / +0x17C */
	CHECK_EQ(CH_MD(0x138), 0x178);
	CHECK_EQ(CH_MD(0x13c), 0x17c);
}

static void test_abi(void)
{
	CHECK_EQ(VCAP_IOC_VERSION, 0x203);
	CHECK_EQ(VCAP_KDRV_VERSION, 0x202);
	/* structures 0x203 (0.2.12) and 0x202 (0.2.11, the AHB88N04R-LM's HDAL) */
	CHECK(vcap_ioc_version_ok(0x203));
	CHECK(vcap_ioc_version_ok(0x202));
	CHECK(!vcap_ioc_version_ok(0x301));
	CHECK(!vcap_ioc_version_ok(0x201));
	CHECK(!vcap_ioc_version_ok(0));
	CHECK_EQ(sizeof(struct vcap_ioc_host_t), 0xb0);
	CHECK_EQ(VCAP_IOC_SIZE(VCAP_IOC_HOST_INIT), 0xb0);
	CHECK_EQ(offsetof(struct vcap_ioc_host_t, md), 0x8c);
	CHECK_EQ(VCAP_IOC_MASK_WIN_MAX, 16);
	CHECK_EQ(VCAP_IOC_VI_SRC_MAX, 12);
	CHECK_EQ(VCAP_IOC_VI_FMT_MAX, 2);
	CHECK_EQ(VCAP_IOC_VI_CH_FMT_MAX, 3);
	CHECK_EQ(VCAP_IOC_VI_CH_PARAM_MAX, 6);
#ifdef VCAP_IOC_MISC_GET_PARAM
	CHECK(0);
#endif
	/* the VI_CH_SET_NORM formats: no CSI one */
	CHECK_EQ(vcap_norm_format(VCAP_IOC_VI_CH_FMT_BT1120, 0, 0, 0), VCAP_INPUT_FMT_BT1120);
	CHECK_EQ(vcap_norm_format(3, 0, VCAP_IOC_VI_TDM_4CH_MUX, 0), VCAP_INPUT_FMT_BT656);
}

static void mux_eq(int vi, bool bt1120, u32 src, u32 pin, u32 vc, u32 vs, u32 ic, u32 is)
{
	struct vi_mux m;

	CHECK_EQ(vcap68_vi_mux(vi, bt1120, src, pin, &m), 0);
	CHECK_EQ(m.vcap_clr, vc);
	CHECK_EQ(m.vcap_set, vs);
	CHECK_EQ(m.int_clr, ic);
	CHECK_EQ(m.int_set, is);
}

static void test_pinmux(void)
{
	struct vi_mux m;

	/* BT.656: X_CAP n into VI n (VI 2/3 can also take X_CAP0/1) */
	mux_eq(0, false, 0, 0, 0x70007, 0x1, 0xf, 0x1);
	mux_eq(0, false, 0, 1, 0x70007, 0x2, 0xf, 0x1);		/* CAP0 clock at X_EXT1_CLK */
	mux_eq(1, false, 1, 0, 0x70030, 0x10, 0xf00, 0x100);
	mux_eq(2, false, 2, 0, 0x1f00700, 0x100, 0x1f0000, 0x10000);
	mux_eq(2, false, 2, 1, 0x1f00700, 0x200, 0x1f0000, 0x10000);
	mux_eq(2, false, 0, 0, 0x70007, 0x1, 0x1f0000, 0x20000);
	mux_eq(3, false, 3, 0, 0x1f0f000, 0x1000, 0x1f000000, 0x1000000);
	mux_eq(3, false, 3, 2, 0x1f0f000, 0x4000, 0x1f000000, 0x1000000);
	mux_eq(3, false, 1, 0, 0x70030, 0x10, 0x1f000000, 0x2000000);
	/* BT.1120 */
	mux_eq(0, true, VCAP_IOC_VI_SRC_XCAP0_1, 0, 0x70037, 0x10000, 0xf, 0x2);
	mux_eq(0, true, VCAP_IOC_VI_SRC_XCAP0_1, 1, 0x70037, 0x20000, 0xf, 0x4);
	mux_eq(1, true, VCAP_IOC_VI_SRC_XCAP0_1, 2, 0x70037, 0x40000, 0xf00, 0x200);
	mux_eq(2, true, VCAP_IOC_VI_SRC_XCAP2_3, 0, 0x1f0f700, 0x100000, 0x1f0000, 0x40000);
	mux_eq(2, true, VCAP_IOC_VI_SRC_XCAP2_3, 3, 0x1f0f700, 0x800000, 0x1f0000, 0x80000);
	mux_eq(3, true, VCAP_IOC_VI_SRC_XCAP2_3, 4, 0x1f0f700, 0x1000000, 0x1f000000, 0x8000000);
	mux_eq(3, true, VCAP_IOC_VI_SRC_XCAP2_3, 2, 0x1f0f700, 0x400000, 0x1f000000, 0x4000000);
	/* no pads */
	CHECK_EQ(vcap68_vi_mux(0, false, 2, 0, &m), -1);
	CHECK_EQ(vcap68_vi_mux(1, true, VCAP_IOC_VI_SRC_XCAP2_3, 0, &m), -1);
	CHECK_EQ(vcap68_vi_mux(3, false, 0, 0, &m), -1);
	CHECK_EQ(vcap68_vi_mux(4, false, 0, 0, &m), -1);
}

static void test_inmux(void)
{
	struct vcap_input_dev_t in;

	memset(&in, 0, sizeof(in));
	/* BT.656: port 1 on its own clock, the pad's byte (bits 1, 5, 6) */
	CHECK_EQ(vcap68_inmux_byte(&in), 0x62);
	in.clk_inv[0] = 1;
	CHECK_EQ(vcap68_inmux_byte(&in), 0x63);
	in.clk_dly[0] = 5;
	CHECK_EQ(vcap68_inmux_byte(&in), 0xe3);	/* the AHB80N04R-MH's Sofia: 0xe3 */
	in.data_swap[0] = 1;
	in.data_swap[1] = 1;
	CHECK_EQ(vcap68_inmux_byte(&in), 0xfb);
	in.clk_inv[1] = 1;			/* port 1's invert: not in the mux */
	in.clk_dly[0] = 0x10;			/* only the nibble counts */
	CHECK_EQ(vcap68_inmux_byte(&in), 0x7b);
	/* 1CH_2P_DUP: port 1 repeats port 0 (clock and data 0) */
	memset(&in, 0, sizeof(in));
	in.tdm = VCAP_IOC_VI_TDM_1CH_2P_DUP;
	CHECK_EQ(vcap68_inmux_byte(&in), 0);
	/* BT.1120: port 0's clock, the pair's high byte (bits 2, 5) */
	in.tdm = VCAP_IOC_VI_TDM_1CH_BYPASS;
	in.vi_fmt = VCAP_IOC_VI_FMT_BT1120;
	CHECK_EQ(vcap68_inmux_byte(&in), 0x24);
}

int main(void)
{
	test_layout();
	test_lli();
	test_md();
	test_abi();
	test_pinmux();
	test_inmux();
	TEST_DONE();
}
