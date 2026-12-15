// SPDX-License-Identifier: GPL-2.0
/* Host test of LCD310's register logic (flcd300-common/lcd310_logic.h). */
#include "host.h"
#include <errno.h>
#include "../flcd300-common/lcd310_logic.h"
#include <nvt_abi.h>

/*
 * The user ABI as the vendor's AArch32 / AArch64 flcd300-pip copies it
 * (the host lays it out as AArch64; the module checks its own width).
 */
NVT_ABI_SIZE(struct lcd300_mp, 0xd0, 0x110);
NVT_ABI_OFFSET(struct lcd300_mp, plane[1].buf_paddr, 0x58, 0x70);
NVT_ABI_SIZE(struct lcd300_fhd_wb, 0x20, 0x28);
NVT_ABI_SIZE(struct lcd300_write_back_xm, 0x34, 0x38);
NVT_ABI_SIZE(struct lcd300_wb_job, 0x2c, 0x30);
NVT_ABI_SIZE(struct lcd300_wbaddr_ex, 0x40, 0x60);
NVT_ABI_OFFSET(struct lcd300_wbaddr_ex, share_mem_sz, 0x3c, 0x58);
NVT_ABI_SIZE(struct lcd300_fb_cursor, 72, 104);
NVT_ABI_VALUE(LCD300_IOC_SET_MP_INIT, 0x40d06723, 0x41106723);
NVT_ABI_VALUE(LCD300_IOC_SET_WBADDR_EX, 0x40406732, 0x40606732);
NVT_ABI_VALUE(LCD300_IOC_WB_53, 0x402c6735, 0x40306735);
NVT_ABI_VALUE(LCD300_IOC_SET_SCALEOUT, 0x4014673d, 0x4014673d);

/* the AArch32 layouts a 32-bit caller of the AArch64 kernel uses (compat) */
static_assert(sizeof(struct lcd300_mp32) == 0xd0, "mp32");
static_assert(offsetof(struct lcd300_mp32, plane[1].buf_paddr) == 0x58, "mp32 plane 1");
static_assert(sizeof(struct lcd300_fhd_wb32) == 0x20, "fhd_wb32");
static_assert(sizeof(struct lcd300_write_back_xm32) == 0x34, "write_back_xm32");
static_assert(sizeof(struct lcd300_wb_job32) == 0x2c, "wb_job32");
static_assert(sizeof(struct lcd300_wbaddr_ex32) == 0x40, "wbaddr_ex32");
static_assert(offsetof(struct lcd300_wbaddr_ex32, share_mem_sz) == 0x3c, "wbaddr_ex32 shm");
static_assert(sizeof(struct lcd300_fb_cursor32) == 72, "fb_cursor32");
static_assert(offsetof(struct lcd300_fb_cursor32, image.data) == 44, "fb_cursor32 data");
static_assert(offsetof(struct lcd300_fb_cursor32, image.cmap.red) == 56, "fb_cursor32 red");
static_assert(LCD300_IOC_SET_MP_INIT32 == 0x40d06723, "SET_MP_INIT32");
static_assert(LCD300_IOC_GET_MP32 == 0x80d06725, "GET_MP32");
static_assert(LCD300_IOC_SET_WRITEBACK32 == 0x40346716, "SET_WRITEBACK32");
static_assert(LCD300_IOC_GET_FHD_WB32 == 0x8020672a, "GET_FHD_WB32");
static_assert(LCD300_IOC_SET_WBADDR_EX32 == 0x40406732, "SET_WBADDR_EX32");
static_assert(LCD300_IOC_WB_53_32 == 0x402c6735, "WB_53_32");

static unsigned int regs[0x1000 / 4 * 4];	/* 16 KiB window */
static unsigned int writes;
static unsigned int preload_at_vtc[2][2];	/* plane 0's and 1's windows (both words) when the generator started */
static unsigned int ch1_at_vtc;			/* plane 1's CH_CTRL then */

static void fw(void *ctx, unsigned int off, unsigned int val)
{
	(void)ctx;
	if (off == L3_VTC_CTRL && (val & VTC_EN) && !(regs[off / 4] & VTC_EN)) {
		preload_at_vtc[0][0] = regs[L3_PRELOAD(0) / 4];
		preload_at_vtc[0][1] = regs[L3_PRELOAD(0) / 4 + 1];
		preload_at_vtc[1][0] = regs[L3_PRELOAD(1) / 4];
		preload_at_vtc[1][1] = regs[L3_PRELOAD(1) / 4 + 1];
		ch1_at_vtc = regs[(L3_CH(1) + CH_CTRL) / 4];
	}
	regs[off / 4] = val;
	writes++;
}

static unsigned int fr(void *ctx, unsigned int off)
{
	(void)ctx;
	return regs[off / 4];
}

static const struct l3_io io = { NULL, fw, fr };

static void test_timings(void)
{
	enum l3_out out;
	const struct l3_timing *t;
	int o, n = 0;

	t = l3_otype_timing(LCD300_OTYPE_HDMI_1920x1080x60, &out);
	CHECK(t && out == L3_OUT_HDMI && t->pclk_khz == 148500 && t->vic == 16);
	/* every timing: the frame rate it claims, within 1 % (VESA 800x600 is 60.3 Hz) */
	for (o = 0; o < LCD300_OTYPE_MAX; o++) {
		unsigned long long tot;

		t = l3_otype_timing(o, &out);
		if (!t)
			continue;
		n++;
		tot = (unsigned long long)(t->w + t->hsync + t->hbp + t->hfp) *
		      (t->h + t->vsync + t->vbp + t->vfp);
		CHECK(t->pclk_khz * 1000ULL * 1000 / tot > t->fps * 990ULL);
		CHECK(t->pclk_khz * 1000ULL * 1000 / tot < t->fps * 1010ULL);
	}
	CHECK_EQ(n, 32);
	t = l3_otype_timing(LCD300_OTYPE_VGA_1024x768x60, &out);
	CHECK(t && out == L3_OUT_VGA && t->w == 1024 && !t->vic);
	CHECK(!l3_otype_timing(LCD300_OTYPE_CVBS_NTSC, &out));
	CHECK(!l3_otype_timing(LCD300_OTYPE_MAX, &out));
}

/*
 * The App's otype numbers are the vendor's: flcd300-pip's __otype_to_outputtype()
 * turns otype n into the lcd_codec output id vendor_out[n] (-1: none). Every
 * otype LCD310 drives here must come out on that output (HDMI or VGA codec),
 * except VGA 1440x900, 1680x1050 and 1920x1200 (outputs 9, 17, 10), for which
 * open_nvt_tve100 registers no codec (l3_codec_ids() gives -1).
 */
static void test_otype_numbers(void)
{
	static const signed char vendor_out[LCD300_OTYPE_MAX] = {
		0, 1, 31, 7, 8, 18, 13, 16, 11, 42, 43, 46, 53, 50, 57, 51, 56, 54, 52, 9,
		17, 10, 40, 49, 41, 45, 92, 93, 81, 94, 83, 82, 97, 95, 96, 70, 85, 84, 71, 73,
		72, 74, 98, 91, 100, 87, 86, 101, 102,
	};
	enum l3_out out;
	int o, hd, vg, n = 0;

	CHECK_EQ(LCD300_OTYPE_MAX, 49);
	CHECK_EQ(LCD300_OTYPE_HDMI_1280x1024x60, 13);	/* the NBD80N32RA-KL-V3 App's */
	CHECK_EQ(LCD300_OTYPE_HDMI_1920x1080x60, 15);
	for (o = 0; o < LCD300_OTYPE_MAX; o++) {
		const struct l3_timing *t = l3_otype_timing(o, &out);

		if (!t || out == L3_OUT_BT1120)
			continue;
		l3_codec_ids(t, &hd, &vg);
		if (o == LCD300_OTYPE_VGA_1440x900x60 || o == LCD300_OTYPE_VGA_1680x1050x60 ||
		    o == LCD300_OTYPE_VGA_1920x1200x60)
			CHECK_EQ(vg, -1);
		else
			CHECK_EQ(out == L3_OUT_VGA ? vg : hd, vendor_out[o]);
		n++;
	}
	CHECK_EQ(n, 31);
}

static void test_indim_fmt_ids(void)
{
	unsigned int w = 0, h = 0, bpp = 0;
	int hd, vg;

	CHECK(l3_indim_size(LCD300_INDIM_1920x1080, &w, &h) && w == 1920 && h == 1080);
	CHECK(l3_indim_size(LCD300_INDIM_800x600, &w, &h) && w == 800 && h == 600);
	CHECK(!l3_indim_size(LCD300_INDIM_MAX, &w, &h));
	CHECK_EQ(l3_infmt(LCD300_INFMT_ARGB1555, &bpp), L3_FMT_ARGB1555);
	CHECK_EQ(bpp, 16);
	CHECK_EQ(l3_infmt(LCD300_INFMT_YUV420, &bpp), L3_FMT_YUV420);
	CHECK_EQ(bpp, 12);
	CHECK_EQ(l3_infmt(LCD300_INFMT_ARGB8888_RLE, &bpp), -EINVAL);
	/* the vendor's CH_CTRL codes (dev_channel_cfg of both chips' flcd300) */
	CHECK_EQ(l3_infmt(LCD300_INFMT_RGB565, &bpp), 0);
	CHECK_EQ(l3_infmt(LCD300_INFMT_ARGB8888, &bpp), 3);
	CHECK_EQ(l3_infmt(LCD300_INFMT_RGB888, &bpp), 2);
	CHECK_EQ(l3_infmt(LCD300_INFMT_RGB2BPP, &bpp), 5);	/* the NA51103 App's cursor */
	CHECK_EQ(bpp, 2);
	CHECK_EQ(l3_infmt(LCD300_INFMT_RGB4BPP, &bpp), 6);	/* Sofia's (NA51068) */
	CHECK_EQ(bpp, 4);
	CHECK_EQ(l3_infmt(LCD300_INFMT_RGB1BPP, &bpp), 4);
	CHECK_EQ(l3_infmt(LCD300_INFMT_RGB8BPP, &bpp), 7);
	CHECK_EQ(bpp, 8);
	CHECK_EQ(l3_infmt(LCD300_INFMT_ARGB5551, &bpp), -EINVAL);
	/* palette RAM: two RGB565 entries a word, even in [15:0] */
	CHECK_EQ(L3_PALETTE_OFF(0), 0xF000);
	CHECK_EQ(L3_PALETTE_OFF(5), 0xF008);
	CHECK_EQ(L3_PALETTE_OFF(255), 0xF1FC);
	CHECK_EQ(l3_palette_word(0x12345678, 4, 0xF800), 0x1234F800);
	CHECK_EQ(l3_palette_word(0x12345678, 5, 0x001F), 0x001F5678);
	CHECK_EQ(l3_palette_default[0], 0xFFFF);	/* white */
	CHECK_EQ(l3_palette_default[7], 0x0000);	/* black */
	l3_codec_ids(l3_otype_timing(LCD300_OTYPE_HDMI_1920x1080x60, NULL), &hd, &vg);
	CHECK(hd == 51 && vg == 11);
	l3_codec_ids(l3_otype_timing(LCD300_OTYPE_HDMI_1920x1080x50, NULL), &hd, &vg);
	CHECK(hd == 92 && vg == -1);
	l3_codec_ids(l3_otype_timing(LCD300_OTYPE_VGA_1024x768x60, NULL), &hd, &vg);
	CHECK(hd == 46 && vg == 8);
}

static void test_scaler(void)
{
	CHECK_EQ(l3_hdiv(1920, 1920), 0x1000);
	CHECK_EQ(l3_hdiv(720, 1920), 0x1000);		/* up */
	CHECK_EQ(l3_hdiv(1920, 1280), 0x800);
	CHECK_EQ(l3_hdiv(1920, 960), 0x800);
	CHECK_EQ(l3_hdiv(1920, 900), 0x555);
	CHECK_EQ(l3_hdiv(1920, 640), 0x555);
	CHECK_EQ(l3_hdiv(1920, 480), 0x400);
	CHECK_EQ(l3_hdiv(1920, 320), 0x2ab);
	CHECK_EQ(l3_hdiv(1920, 240), 0x200);
	CHECK_EQ(l3_hdiv(1920, 200), -1);
	CHECK_EQ(l3_havg(1920, 960), 0x18);
	CHECK_EQ(l3_havg(1920, 640), 0x1c);
	CHECK_EQ(l3_havg(1920, 700), 0x38);
	CHECK_EQ(l3_havg(1920, 1920), 8);
	CHECK_EQ(l3_vdiv(1080, 540), 0x800);
	CHECK_EQ(l3_vdiv(1080, 360), 0x555);
	CHECK_EQ(l3_vdiv(1080, 400), 0x400);
	CHECK_EQ(l3_vavg(1080, 540), 6);
	CHECK_EQ(l3_vavg(1080, 360), 7);
	CHECK_EQ(l3_vavg(1080, 1080), 2);
}

static void test_plane(void)
{
	struct l3_plane p = { 0 };
	struct l3_plane_regs r;

	/* GUI: ARGB1555 1280x720 full screen on a 1920x1080 desktop */
	p.enable = 1;
	p.fmt = L3_FMT_ARGB1555;
	p.bpp = 16;
	p.pa = 0x1400000;
	p.bg_w = p.w = 1280;
	p.bg_h = p.h = 720;
	p.dst_w = 1920;
	p.dst_h = 1080;
	p.alpha1 = 255;
	p.global_alpha = 255;
	CHECK_EQ(l3_plane_regs(&p, &r), 0);
	CHECK_EQ(r.addr0, 0x1400000);
	CHECK_EQ(r.size, 720u << 16 | 1280);
	CHECK_EQ(r.sc_size, 1080u << 16 | 1920);
	CHECK_EQ(r.y_xy, 0);
	CHECK_EQ(r.y_ofs, 0);
	CHECK_EQ(r.alpha, 0xFF00FF00);
	CHECK_EQ(r.ctrl, CH_EN | CH_CTRL_FIXED | L3_FMT_ARGB1555);
	CHECK_EQ(r.bypass, 0);
	CHECK_EQ(r.sdi_step, (720u * 4096 / 1080) << 16 | 1280u * 4096 / 1920);

	/* video: a 704x576 crop of a 720x576 4:2:0 frame, 1:1 */
	memset(&p, 0, sizeof(p));
	p.enable = 1;
	p.fmt = L3_FMT_YUV420;
	p.bpp = 12;
	p.pa = 0x8000000;
	p.bg_w = 720;
	p.bg_h = 576;
	p.x = 16;
	p.y = 2;
	p.w = 704 - 16;
	p.h = 574;
	CHECK_EQ(l3_plane_regs(&p, &r), 0);
	CHECK_EQ(r.addr1, 0x8000000 + 720 * 576);
	CHECK_EQ(r.y_xy, 2 * 720 + 16);
	CHECK_EQ(r.cbr_xy, 720 + 16);
	CHECK_EQ(r.y_ofs, 720 - 688);
	CHECK_EQ(r.bypass, 1);

	/* not 128-bit aligned, out of the buffer, too much scaling */
	p.x = 3;
	CHECK_EQ(l3_plane_regs(&p, &r), -EINVAL);
	p.x = 16;
	p.w = 720;
	CHECK_EQ(l3_plane_regs(&p, &r), -EINVAL);
	p.w = 688;
	p.dst_w = 4 * 688 + 16;
	CHECK_EQ(l3_plane_regs(&p, &r), -EINVAL);
	p.enable = 0;
	CHECK_EQ(l3_plane_regs(&p, &r), 0);
	CHECK(r.bypass);
}

/* the line buffer's split: the vendor's dev_set_preload_fifo() */
static void test_preload(void)
{
	struct l3_plane p[LCD300_PLANES] = { { 0 } };
	unsigned int w0[LCD300_PLANES], w1[LCD300_PLANES];

	/* video 4:2:0 alone: all 1536 entries, half luma, half chroma */
	p[0].enable = 1;
	p[0].fmt = L3_FMT_YUV420;
	p[0].bpp = 12;
	l3_preload_split(p, 1920, 1080, w0, w1);
	CHECK_EQ(w0[0], l3_pair(0, 767));
	CHECK_EQ(w1[0], l3_pair(768, 1535));
	CHECK_EQ(w0[1], 0);
	/* with the ARGB8888 GUI: 1536 / 44 = 34 a bit; 408 for the video, 1088 for the GUI */
	p[1].enable = 1;
	p[1].fmt = L3_FMT_ARGB8888;
	p[1].bpp = 32;
	l3_preload_split(p, 1920, 1080, w0, w1);
	CHECK_EQ(w0[0], l3_pair(0, 203));
	CHECK_EQ(w1[0], l3_pair(204, 407));
	CHECK_EQ(w0[1], l3_pair(408, 1495));
	CHECK_EQ(w1[1], 0);
	CHECK_EQ(w0[2], 0);
	/* a 1 bpp plane counts as 8 */
	p[2].enable = 1;
	p[2].fmt = L3_FMT_PAL1;
	p[2].bpp = 1;
	l3_preload_split(p, 1920, 1080, w0, w1);
	CHECK_EQ(w0[0], l3_pair(0, 167));		/* 1536 / 52 = 29, even: 28; 6 * 28 luma */
	CHECK_EQ(w0[2], l3_pair(1232, 1455));
	/* a window past the desktop is off: no share, the others as without it */
	p[2].dst_x = 1920;
	l3_preload_split(p, 1920, 1080, w0, w1);
	CHECK_EQ(w0[2], 0);
	CHECK_EQ(w0[1], l3_pair(408, 1495));
	/* ... and back on a desktop it is on */
	l3_preload_split(p, 2560, 1440, w0, w1);
	CHECK_EQ(w0[2], l3_pair(1232, 1455));
}

static void test_mode(void)
{
	const struct l3_timing *t = l3_otype_timing(LCD300_OTYPE_HDMI_1920x1080x60, NULL);
	int map[3] = { 0, 1, 2 };

	memset(regs, 0, sizeof(regs));
	regs[L3_VTC_CTRL / 4] = VTC_EN;
	CHECK_EQ(l3_write_mode(&io, t, 1280, 720, NULL), 0);
	CHECK_EQ(regs[L3_BG_SIZE / 4], 720u << 16 | 1280);
	CHECK_EQ(regs[L3_VTC_H1 / 4], 148u << 16 | 88);
	CHECK_EQ(regs[L3_VTC_H2 / 4], 44u << 16 | 1920);
	CHECK_EQ(regs[L3_VTC_V1 / 4], 36u << 16 | 4);
	CHECK_EQ(regs[L3_VTC_V2 / 4], 5u << 16 | 1080);
	CHECK_EQ(regs[L3_TV_SIZE / 4], 1125u << 16 | 2200);
	CHECK_EQ(regs[L3_VTC_CTRL / 4], VTC_MODE | VTC_EN);
	CHECK_EQ(regs[L3_INT_EN / 4], L3_INT_FRAME);
	CHECK(regs[L3_CTRL / 4] & L3_UPDATE);
	CHECK_EQ(regs[L3_SDO_BYPASS / 4], 1u << 8);	/* scaling 720p up to 1080p */
	CHECK_EQ(regs[L3_SDO_SRC / 4], 720u << 16 | 1280);
	CHECK_EQ(regs[L3_SDO_DST / 4], 1080u << 16 | 1920);
	/* the vendor's YUV-to-RGB coefficients, packed in pairs */
	CHECK_EQ(regs[L3_VTC_CSC / 4], (unsigned int)(-2048 & 0xFFFF) << 16 | (unsigned int)(-256 & 0xFFFF));
	CHECK_EQ(regs[L3_VTC_CSC_EN / 4], 3);
	/* NA51068: the vendor's default, all of the line buffer to plane 0 */
	CHECK_EQ(regs[L3_PRELOAD(0) / 4], l3_pair(0, 511));
	CHECK_EQ(regs[L3_PRELOAD(0) / 4 + 1], l3_pair(512, 1023));
	/* the desktop equal to the screen: bypass */
	CHECK_EQ(l3_write_mode(&io, t, 1920, 1080, NULL), 0);
	CHECK_EQ(regs[L3_SDO_BYPASS / 4], 1u << 8 | 3);
	/*
	 * NA51103 with the video and the GUI planes up: their split is in
	 * place before the generator starts again (the GUI's window not
	 * overlapped by plane 0's default)
	 */
	{
		struct l3_plane pl[LCD300_PLANES] = { { 0 } };

		pl[0].enable = 1;
		pl[0].fmt = L3_FMT_YUV420;
		pl[0].bpp = 12;
		pl[1].enable = 1;
		pl[1].fmt = L3_FMT_ARGB8888;
		pl[1].bpp = 32;
		memset(regs, 0, sizeof(regs));
		/* an earlier layout, overlapping: all of it written again */
		regs[L3_PRELOAD(0) / 4] = l3_pair(0, 511);
		regs[L3_PRELOAD(0) / 4 + 1] = l3_pair(512, 1023);
		regs[L3_PRELOAD(1) / 4] = l3_pair(100, 900);
		regs[L3_PRELOAD(1) / 4 + 1] = l3_pair(1, 2);
		memset(preload_at_vtc, 0, sizeof(preload_at_vtc));
		CHECK_EQ(l3_write_mode(&io, t, 1920, 1080, pl), 0);
		CHECK_EQ(preload_at_vtc[0][0], l3_pair(0, 203));
		CHECK_EQ(preload_at_vtc[0][1], l3_pair(204, 407));
		CHECK_EQ(preload_at_vtc[1][0], l3_pair(408, 1495));
		CHECK_EQ(preload_at_vtc[1][1], 0);
		/*
		 * a smaller desktop that leaves the GUI's window out: the GUI
		 * plane is off and has no window when the generator starts
		 */
		pl[1].dst_x = 1280;
		regs[L3_CH(1) / 4 + CH_CTRL / 4] = CH_EN;
		memset(preload_at_vtc, 0xff, sizeof(preload_at_vtc));
		ch1_at_vtc = CH_EN;
		CHECK_EQ(l3_write_mode(&io, t, 1280, 720, pl), 0);
		CHECK_EQ(ch1_at_vtc & CH_EN, 0);
		CHECK_EQ(preload_at_vtc[1][0], 0);
		CHECK_EQ(preload_at_vtc[1][1], 0);
		CHECK_EQ(preload_at_vtc[0][0], l3_pair(0, 767));
		CHECK_EQ(preload_at_vtc[0][1], l3_pair(768, 1535));
	}
	/* more than the scalers do */
	CHECK_EQ(l3_write_mode(&io, t, 320, 200, NULL), -EINVAL);
	CHECK_EQ(l3_mixer(map), 0x24);
}

static void test_write_plane(void)
{
	struct l3_plane p = { 0 };
	struct l3_plane_regs r;

	memset(regs, 0, sizeof(regs));
	p.enable = 1;
	p.fmt = L3_FMT_ARGB8888;
	p.bpp = 32;
	p.pa = 0x2000000;
	p.bg_w = p.w = 64;
	p.bg_h = p.h = 64;
	p.dst_x = 100;
	p.dst_y = 200;
	CHECK_EQ(l3_plane_regs(&p, &r), 0);
	l3_write_plane(&io, 2, &p, &r);
	CHECK_EQ(regs[(L3_CH(2) + CH_ADDR0) / 4], 0x2000000);
	CHECK_EQ(regs[(L3_CH(2) + CH_CTRL) / 4], CH_EN | CH_CTRL_FIXED | L3_FMT_ARGB8888);
	CHECK_EQ(regs[L3_CH_XY(2) / 4], 200u << 16 | 100);
	CHECK_EQ(regs[L3_SDI_BYPASS / 4], 1u << 2);
	CHECK_EQ(regs[L3_SDI_CROP(2) / 4], 64u << 16);
	/* RGB planes get the RGB-to-YUV conversion */
	CHECK_EQ(regs[(L3_CH_CSC(2) + 4) / 4], 0);
	CHECK_EQ(regs[(L3_CH_CSC(2) + 8) / 4], 2048u << 16 | 256);
	p.enable = 0;
	l3_write_plane(&io, 2, &p, &r);
	CHECK_EQ(regs[(L3_CH(2) + CH_CTRL) / 4] & CH_EN, 0);
}

/* the write-back: l3_wb_regs() / l3_write_wb() (the vendor's FHD path) */
static void test_writeback(void)
{
	struct l3_wb wb = { 0 };
	struct l3_wb_regs r;

	/* off: nothing */
	CHECK_EQ(l3_wb_regs(&wb, 1920, 1080, 0, &r), 0);
	CHECK_EQ(r.ctrl, 0);
	/* the AHB80N04R-MH-V3 App's: 720x480 4:2:2 from a 1080p desktop */
	wb.enable = 1;
	wb.w = 720;
	wb.h = 480;
	wb.pa = 0x8000000;
	CHECK_EQ(l3_wb_regs(&wb, 1920, 1080, 0, &r), 0);
	CHECK_EQ(r.ctrl, WB_EN | WB_FIFO_TH(16));
	CHECK_EQ(r.size, 480u << 16 | 720);
	CHECK_EQ(r.xy, 0);
	CHECK_EQ(r.lofs, 720 / 2);		/* 32-bit words */
	CHECK_EQ(r.sdo1_dst, 480u << 16 | 720);
	CHECK_EQ(r.sdo1_step, ((1080u << 12) / 480) << 16 | (1920u << 12) / 720);
	CHECK_EQ(r.sdo1_div, l3_pair(l3_vdiv(1080, 480), l3_hdiv(1920, 720)));
	CHECK(!r.bypass);
	memset(regs, 0, sizeof(regs));
	regs[L3_SDO_BYPASS / 4] = 1u << 8 | 3;
	l3_write_wb(&io, &r, 0);
	CHECK_EQ(regs[L3_WB_CTRL / 4], WB_EN | WB_FIFO_TH(16));
	CHECK_EQ(regs[L3_WB_ADDR / 4], 0x8000000);
	CHECK_EQ(regs[L3_WB_FMT / 4], L3_WB_YUV422);
	CHECK_EQ(regs[L3_WB_LOFS / 4], 360);
	CHECK_EQ(regs[L3_SDO1_DST / 4], 480u << 16 | 720);
	/* SDO1 on and scaling, SDO0 as it was */
	CHECK_EQ(regs[L3_SDO_BYPASS / 4], 1u << 8 | 1 | SDO1_EN);
	/* a margin: lx / rx even, the scaler's size the inside */
	wb.lx = 9;
	wb.rx = 8;
	wb.ty = 4;
	wb.by = 4;
	CHECK_EQ(l3_wb_regs(&wb, 1920, 1080, 0, &r), 0);
	CHECK_EQ(r.xy, 4u << 16 | 8);
	CHECK_EQ(r.sdo1_dst, 472u << 16 | 704);
	/* 4:2:0: CbCr after the Y plane, two DMAs; not on NA51068 */
	wb.lx = wb.rx = wb.ty = wb.by = 0;
	wb.fmt = L3_WB_YUV420;
	CHECK_EQ(l3_wb_regs(&wb, 1920, 1080, 0, &r), 0);
	CHECK_EQ(r.ctrl & WB_CBR_DMA, WB_CBR_DMA);
	CHECK_EQ(r.caddr, 0x8000000 + 720 * 480);
	CHECK_EQ(r.lofs, 180);
	CHECK_EQ(r.clofs, 180);
	CHECK_EQ(l3_wb_regs(&wb, 1920, 1080, 1, &r), -EINVAL);
	/* NA51068: no format / CbCr / line offset registers written */
	wb.fmt = L3_WB_YUV422;
	CHECK_EQ(l3_wb_regs(&wb, 1920, 1080, 1, &r), 0);
	memset(regs, 0, sizeof(regs));
	CHECK_EQ(r.ctrl, WB_EN | WB_FIFO_TH(WB_FIFO_TH_NA51068));
	l3_write_wb(&io, &r, 1);
	CHECK_EQ(regs[L3_WB_LOFS / 4], 0);
	CHECK_EQ(regs[L3_WB_CTRL / 4], WB_EN | WB_FIFO_TH(8));
	/* the screen instead: no scaler */
	wb.from_vtc = 1;
	CHECK_EQ(l3_wb_regs(&wb, 1920, 1080, 0, &r), 0);
	CHECK_EQ(r.ctrl, WB_EN | WB_FIFO_TH(16) | WB_FROM_VTC);
	CHECK_EQ(r.sdo1_dst, 0);
	memset(regs, 0, sizeof(regs));
	l3_write_wb(&io, &r, 0);
	CHECK_EQ(regs[L3_SDO_BYPASS / 4] & SDO1_EN, 0);
	wb.from_vtc = 0;
	/* refused: no memory, unaligned, past the FHD path, nothing inside, past 1/8 */
	wb.pa = 0;
	CHECK_EQ(l3_wb_regs(&wb, 1920, 1080, 0, &r), -EINVAL);
	wb.pa = 0x8000004;
	CHECK_EQ(l3_wb_regs(&wb, 1920, 1080, 0, &r), -EINVAL);
	wb.pa = 0x8000000;
	wb.w = 1922;
	CHECK_EQ(l3_wb_regs(&wb, 1920, 1080, 0, &r), -EINVAL);
	wb.w = 720;
	wb.lx = 360;
	wb.rx = 360;
	CHECK_EQ(l3_wb_regs(&wb, 1920, 1080, 0, &r), -EINVAL);
	wb.lx = wb.rx = 0;
	wb.w = 200;
	CHECK_EQ(l3_wb_regs(&wb, 1920, 1080, 0, &r), -EINVAL);
	wb.w = 721;
	CHECK_EQ(l3_wb_regs(&wb, 1920, 1080, 0, &r), -EINVAL);	/* odd 4:2:2 width */
	/* off: SDO1 bypassed and disabled */
	wb.enable = 0;
	CHECK_EQ(l3_wb_regs(&wb, 1920, 1080, 0, &r), 0);
	regs[L3_SDO_BYPASS / 4] = 1u << 8 | SDO1_EN;
	regs[L3_WB_CTRL / 4] = WB_EN | WB_FIFO_TH(16);
	l3_write_wb(&io, &r, 0);
	CHECK_EQ(regs[L3_WB_CTRL / 4], WB_FIFO_TH(16));
	CHECK_EQ(regs[L3_SDO_BYPASS / 4], 1u << 8 | SDO1_BYPASS);
	CHECK_EQ(L3_WB_MAGIC, 0x35738968u);
}

/* the colour blocks and the cursor, against what the vendor's flcd300 writes */
static void test_iq_cursor(void)
{
	static const struct { unsigned int w, h, r[5]; } cev[] = {
		{ 1920, 1080, { 0x00770077, 0x00b300bf, 0x2468, 0x0f2b, 0x80140380 } },
		{ 1280, 720, { 0x004f004f, 0x00ef00ff, 0x51eb, 0x0888, 0x80140380 } },
		{ 3840, 2160, { 0x00ef00ef, 0x00b300bf, 0x091a, 0x0f2b, 0x80140380 } },
	};
	unsigned int r[16], idx[5], font[512];
	unsigned char img[2048], mask[2048];
	struct l3_iq q;
	int i, k;

	l3_iq_default(&q);
	CHECK_EQ(l3_iq_check(&q), 0);
	l3_yuvadj_regs(&q, r);
	CHECK_EQ(r[0], 0x00800000);			/* dev_construct()'s 0x300 */
	CHECK_EQ(r[1], 0);
	CHECK_EQ(r[3], 0x80808080);
	CHECK_EQ(r[4], 0x8080);
	l3_gamma_regs(&q, idx, r);
	for (i = 0; i < 5; i++)
		CHECK_EQ(idx[i], l3_gamma_default_idx[i]);
	CHECK_EQ(r[0], 0x003f001f);
	CHECK_EQ(r[12], 0x0e800e3f);
	CHECK_EQ(r[15], 0x0fff0fc1);
	for (i = 0; i < 3; i++) {
		l3_ce_regs(&q, cev[i].w, cev[i].h, r);
		for (k = 0; k < 5; k++)
			CHECK_EQ(r[k], cev[i].r[k]);
	}
	l3_sharp_regs(&q, r);
	CHECK_EQ(r[1], 0x80800008);
	CHECK_EQ(r[3], 0x80800010);
	CHECK_EQ(r[5], 0x00108080);
	q.brightness = -20;
	q.contrast = 64;
	q.contrast_mode = 2;
	q.hue_sat_enable = 1;
	q.hue[0] = -45;
	q.hue[5] = 30;
	q.sat[4] = 0;
	l3_yuvadj_regs(&q, r);
	CHECK_EQ(r[0], 1 | 2 | 4 | 2 << 4 | 0xec << 8 | 64 << 16);
	CHECK_EQ(r[1], 0xd3);
	CHECK_EQ(r[2], 30 << 8);
	CHECK_EQ(r[4], 0x8000);
	q.hue[1] = 46;
	CHECK_EQ(l3_iq_check(&q), -EINVAL);
	/* the cursor: position, colours, the font's nibble swap and mask */
	CHECK_EQ(l3_cursor_pos(1, 100, 50), 1u << 31 | 50 << 16 | 100);
	CHECK_EQ(l3_cursor_pos(0, 4096 + 3, 2), 2 << 16 | 3);
	CHECK_EQ(l3_cursor_color(0, 0, 0), 16 << 16 | 128 << 8 | 128);
	CHECK_EQ(l3_cursor_color(0xff, 0xff, 0xff), 235 << 16 | 128 << 8 | 128);
	/* the low byte; C's division: (81, 91, 239) */
	CHECK_EQ(l3_cursor_color(0x12ff, 0, 0), 81 << 16 | 91 << 8 | 239);
	memset(img, 0, sizeof(img));
	memset(mask, 0xff, sizeof(mask));
	img[0] = 0x12;					/* pixel 0: 1, pixel 1: 2 */
	img[1] = 0xf0;
	img[32] = 0x33;
	mask[32] = 0x0f;
	l3_cursor_font(img, mask, font);
	CHECK_EQ(font[0], 0x0f21);
	CHECK_EQ(font[8], 0x30);			/* line 1: pixel 1 masked out */
	l3_cursor_font(img, NULL, font);
	CHECK_EQ(font[8], 0x33);
}

/* the high-priority DDR requests: the vendor's defaults and register words */
static void test_ddr_req(void)
{
	struct l3_ddr_req q;
	int i;

	l3_ddr_req_default(&q);
	CHECK_EQ(l3_ddr_req_check(&q), 0);
	memset(regs, 0, sizeof(regs));
	l3_write_ddr_req(&io, &q);
	/* NA51103's stock firmware: 0x80000001, then 0x00800020 per plane and component */
	CHECK_EQ(regs[L3_DDR_REQ / 4], 0x80000001);
	for (i = 0; i < LCD300_PLANES; i++) {
		CHECK_EQ(regs[L3_DDR_REQ_TH(i) / 4], 0x00800020);
		CHECK_EQ(regs[L3_DDR_REQ_TH(i) / 4 + 1], 0x00800020);
	}
	CHECK_EQ(L3_DDR_REQ_TH(2) + 4, 0x75C);
	CHECK_EQ(regs[L3_DDR_REQ_CNT / 4], 0);		/* read-only counters untouched */
	q.enable = 0;
	q.level[1][2] = 1023;
	q.level[1][3] = 0;
	l3_write_ddr_req(&io, &q);
	CHECK_EQ(regs[L3_DDR_REQ / 4], 1);		/* off: bit 0 still written */
	CHECK_EQ(regs[L3_DDR_REQ_TH(1) / 4 + 1], 0x03ff0000);
	q.level[0][1] = 129;				/* low above high */
	CHECK_EQ(l3_ddr_req_check(&q), -EINVAL);
	q.level[0][1] = 32;
	q.level[2][0] = 1024;
	CHECK_EQ(l3_ddr_req_check(&q), -EINVAL);
}

int main(void)
{
	test_timings();
	test_otype_numbers();
	test_indim_fmt_ids();
	test_scaler();
	test_plane();
	test_preload();
	test_mode();
	test_write_plane();
	test_writeback();
	test_iq_cursor();
	test_ddr_req();
	TEST_DONE();
}
