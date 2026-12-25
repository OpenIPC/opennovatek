// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_XmLT8612C's register data (XmLT8612C/lt8619c_seq.c):
 * EDID validity and preferred timing, the BT.1120 output timing for
 * progressive and field-based inputs, the colour-space converter and the
 * NVP6201 start-up sequences.
 */
#include "host.h"
#include "../XmLT8612C/lt8619c_seq.c"

static int find(const struct lt_step *s, unsigned int n, u8 reg)
{
	unsigned int i;

	for (i = 0; i < n; i++)
		if (s[i].op == LT_WR && s[i].reg == reg)
			return s[i].val;
	return -1;
}

static void test_edid(void)
{
	static const u8 hdr[8] = { 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0 };
	const u8 *d = lt8619c_edid + 0x36;	/* first detailed timing */
	unsigned int sum0 = 0, sum1 = 0, i;
	unsigned int pclk, hact, hblank, vact, vblank;

	for (i = 0; i < 128; i++) {
		sum0 += lt8619c_edid[i];
		sum1 += lt8619c_edid[128 + i];
	}
	CHECK_EQ(sum0 & 0xff, 0);
	CHECK_EQ(sum1 & 0xff, 0);
	CHECK(!memcmp(lt8619c_edid, hdr, 8));
	CHECK_EQ(lt8619c_edid[0x7e], 1);	/* one extension */
	CHECK_EQ(lt8619c_edid[0x80], 0x02);	/* CEA-861 */

	pclk = d[0] | d[1] << 8;
	hact = d[2] | (d[4] >> 4) << 8;
	hblank = d[3] | (d[4] & 0xf) << 8;
	vact = d[5] | (d[7] >> 4) << 8;
	vblank = d[6] | (d[7] & 0xf) << 8;
	CHECK_EQ(pclk, 7425);			/* 74.25 MHz */
	CHECK_EQ(hact, 1920);
	CHECK_EQ(hblank, 280);
	CHECK_EQ(vact, 1080);
	CHECK_EQ(vblank, 45);
	CHECK_EQ(d[17] & 0x80, 0);		/* progressive */
	/* 74.25 MHz / (2200 * 1125) = 30 Hz */
	CHECK_EQ(pclk * 10000 / ((hact + hblank) * (vact + vblank)), 30);
}

static void test_tables(void)
{
	CHECK_EQ(lt8619c_rx_init[0].reg, LT8619C_PAGE);
	CHECK_EQ(lt8619c_rx_init[1].op, LT_RMW);
	CHECK_EQ(find(lt8619c_rx_init, lt8619c_rx_init_len, 0xa4), 0x10);
	CHECK_EQ(lt8619c_rx_init_len, 23);
	CHECK_EQ(lt8619c_audio_i2s_len, 5);
	CHECK_EQ(find(lt8619c_audio_i2s, lt8619c_audio_i2s_len, 0x5d), 0xc9);
	CHECK(lt8619c_clk_detected_len > 10);
	CHECK_EQ(lt8619c_eq_unused_len, 46);
}

static void test_csc(void)
{
	u8 r52 = 0xee, r53 = 0xee;

	CHECK_EQ(lt8619c_csc(LT_CS_RGB, LT_QUANT_LIMITED, LT_COLORIMETRY_601, &r52, &r53), 0);
	CHECK_EQ(r52, 0x0a);
	CHECK_EQ(r53, 0x00);
	CHECK_EQ(lt8619c_csc(LT_CS_RGB, LT_QUANT_LIMITED, LT_COLORIMETRY_709, &r52, &r53), 0);
	CHECK_EQ(r52, 0x2a);
	CHECK_EQ(lt8619c_csc(LT_CS_RGB, LT_QUANT_FULL, LT_COLORIMETRY_601, &r52, &r53), 0);
	CHECK_EQ(r52, 0x1a);
	CHECK_EQ(lt8619c_csc(LT_CS_RGB, LT_QUANT_FULL, LT_COLORIMETRY_709, &r52, &r53), 0);
	CHECK_EQ(r52, 0x3a);
	CHECK_EQ(lt8619c_csc(LT_CS_YCBCR444, 0, 0, &r52, &r53), 0);
	CHECK_EQ(r52, 0x02);
	CHECK_EQ(lt8619c_csc(LT_CS_YCBCR422, 0, 0, &r52, &r53), 0);
	CHECK_EQ(r52, 0x00);
	CHECK_EQ(lt8619c_csc(0x60, 0, 0, &r52, &r53), -1);
}

static void test_timing(void)
{
	struct lt_step s[LT8619C_BT_REGS_MAX];
	struct lt8619c_timing t1080p = {
		.h_active = 1920, .v_active = 1080, .h_total = 2200,
		.v_total = 1125, .h_sync = 44, .v_sync = 5, .h_bp = 148,
		.v_bp = 36, .h_pol = 1, .v_pol = 1,
	};
	struct lt8619c_timing t1080i = {
		.h_active = 1920, .v_active = 540, .h_total = 2200,
		.v_total = 562, .h_sync = 44, .v_sync = 5, .h_bp = 148,
		.v_bp = 15, .h_pol = 1, .v_pol = 1,
	};
	struct lt8619c_timing t576i = {
		.h_active = 1440, .v_active = 288, .h_total = 1728,
		.v_total = 313, .h_sync = 126, .v_sync = 3, .h_bp = 138,
		.v_bp = 19,
	};
	unsigned int n;

	/* HDMI 1080p60 (VIC 16): progressive, 0x68 = 0 */
	n = lt8619c_bt_regs(&t1080p, 1, 16, 0xff, s);
	CHECK_EQ(n, 13);
	CHECK_EQ(find(s, n, 0x68), 0);
	CHECK_EQ(find(s, n, 0x60), 0xc7 | 0x30);
	CHECK_EQ(find(s, n, 0x61) << 8 | find(s, n, 0x62), 192);
	CHECK_EQ(find(s, n, 0x63) << 8 | find(s, n, 0x64), 1920);
	CHECK_EQ(find(s, n, 0x65) << 8 | find(s, n, 0x66), 2200);
	CHECK_EQ(find(s, n, 0x67), 41);
	CHECK_EQ(find(s, n, 0x69) << 8 | find(s, n, 0x6a), 1080);
	CHECK_EQ(find(s, n, 0x6b) << 8 | find(s, n, 0x6c), 1125);

	/* HDMI 1080i60 (VIC 5): fields doubled, interlace bit, 0x68 = 0x17 */
	n = lt8619c_bt_regs(&t1080i, 1, 5, 0x00, s);
	CHECK_EQ(find(s, n, 0x68), 0x17);
	CHECK_EQ(find(s, n, 0x60), 0x38);
	CHECK_EQ(find(s, n, 0x69) << 8 | find(s, n, 0x6a), 1080);
	CHECK_EQ(find(s, n, 0x6b) << 8 | find(s, n, 0x6c), 1125);

	/* same signal as DVI: recognised by its size */
	n = lt8619c_bt_regs(&t1080i, 0, 0, 0x00, s);
	CHECK_EQ(find(s, n, 0x68), 0x17);
	CHECK_EQ(find(s, n, 0x6b) << 8 | find(s, n, 0x6c), 1125);

	/* DVI 576i: 0x19, odd field total 313 -> 625 */
	n = lt8619c_bt_regs(&t576i, 0, 0, 0x00, s);
	CHECK_EQ(find(s, n, 0x68), 0x19);
	CHECK_EQ(find(s, n, 0x60), 0x08);
	CHECK_EQ(find(s, n, 0x69) << 8 | find(s, n, 0x6a), 576);
	CHECK_EQ(find(s, n, 0x6b) << 8 | find(s, n, 0x6c), 625);

	/* HDMI 576i (VIC 21) */
	n = lt8619c_bt_regs(&t576i, 1, 21, 0x00, s);
	CHECK_EQ(find(s, n, 0x68), 0x19);

	/* DVI progressive: 0x68 untouched */
	n = lt8619c_bt_regs(&t1080p, 0, 0, 0x00, s);
	CHECK_EQ(n, 12);
	CHECK_EQ(find(s, n, 0x68), -1);
	CHECK_EQ(find(s, n, 0x60), 0x30);

	/* VIC beyond the field tables */
	n = lt8619c_bt_regs(&t1080p, 1, 97, 0x00, s);
	CHECK_EQ(find(s, n, 0x68), 0);
}

static void test_nvp(void)
{
	struct lt_step s[NVP6201_SEQ_MAX];
	static const u8 mode[4] = { 0xf0, 0xf1, 0xe2, 0xe3 };
	unsigned int n, f, i, writes01;

	CHECK_EQ(nvp6201_init_seq(4, s), 0);
	for (f = 0; f < 4; f++) {
		n = nvp6201_init_seq(f, s);
		CHECK(n > 90 && n <= NVP6201_SEQ_MAX);
		CHECK_EQ(s[0].reg, 0xff);
		CHECK_EQ(s[0].val, 0x00);
		CHECK_EQ(s[2].reg, 0x01);
		CHECK_EQ(s[2].val, mode[f]);
		for (i = 0, writes01 = 0; i < n; i++) {
			CHECK_EQ(s[i].op, LT_WR);
			if (s[i].reg == 0x01)
				writes01++;
		}
		CHECK_EQ(writes01, 2);
		CHECK_EQ(s[n - 1].reg, 0x37);
		CHECK_EQ(s[n - 1].val, 0xb0);
	}
	n = nvp6201_init_seq(1, s);
	CHECK_EQ(s[n - 4].reg, 0x5f);
	CHECK_EQ(s[n - 4].val, 0xc8);
	CHECK_EQ(s[n - 5].val, 0x7d);
}

int main(void)
{
	test_edid();
	test_tables();
	test_csc();
	test_timing();
	test_nvp();
	TEST_DONE();
}
