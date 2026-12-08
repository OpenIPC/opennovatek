// SPDX-License-Identifier: GPL-2.0
/* Host test of the LCD210 register arithmetic (include/videoout/lcd200_logic.h). */
#include "host.h"
#include <videoout/lcd200_logic.h>
#include <nvt_abi.h>

int main(void)
{
	struct lcd200_mode_regs r;
	unsigned int w, h;

	/* ioctl words, as the NA51103 module compares them (AArch32 / AArch64 vendor) */
	CHECK_EQ(LCD200_IOC_SET_MP_INIT, NVT_ABI(0x40a86823, 0x40b86823));
	CHECK_EQ(LCD200_IOC_GET_MP_INIT_DONE, 0x80046825);
	CHECK_EQ(LCD200_IOC_GET_MP, 0x80046826);
	CHECK_EQ(LCD200_IOC_SET_MP_UNINIT, 0x40046824);
	CHECK_EQ(LCD200_IOC_GET_EDID, 0x80546801);
	CHECK_EQ(LCD200_IOC_SET_IQ, 0x40206829);
	CHECK_EQ(LCD200_IOC_GET_INFO, 0x8014681f);
	CHECK_EQ(LCD200_IOC_SET_COLOR_KEY, 0x4014680c);
	CHECK_EQ(LCD200_IOC_SET_WBADDR_EX, NVT_ABI(0x40406833, 0x40606833));
	CHECK_EQ(LCD200_IOC_SET_WB_XY_OFT, 0x401c6834);
	CHECK_EQ(LCD200_IOC_GET_WB_XY_OFT_EN, 0x80046835);
	CHECK_EQ(LCD200_IOC_GET_LAYER_MAPPING, 0x800c6818);
	CHECK_EQ(sizeof(lcd200_drv_mp_t), NVT_ABI(168, 184));
	CHECK_EQ(offsetof(lcd200_drv_mp_t, plane[1].buf_paddr), NVT_ABI(0x4c, 0x50));
	CHECK_EQ(sizeof(struct lcd200_wbaddr_ex), NVT_ABI(64, 96));
	CHECK_EQ(sizeof(struct lcd200_fb_cursor), NVT_ABI(72, 104));
	/* the AArch32 layouts a 32-bit caller of the AArch64 kernel uses (compat) */
	CHECK_EQ(sizeof(lcd200_drv_mp32_t), 168);
	CHECK_EQ(offsetof(lcd200_drv_mp32_t, plane[1].buf_paddr), 0x4c);
	CHECK_EQ(sizeof(struct lcd200_wbaddr_ex32), 64);
	CHECK_EQ(sizeof(struct lcd200_fb_cursor32), 72);
	CHECK_EQ(offsetof(struct lcd200_fb_cursor32, image.cmap.red), 56);
	CHECK_EQ(LCD200_IOC_SET_MP_INIT32, 0x40a86823);
	CHECK_EQ(LCD200_IOC_SET_WBADDR_EX32, 0x40406833);

	/* BT.656 NTSC: 1716 cycles x 525 lines, fields at 4 and 266 */
	lcd200_mode_regs(lcd200_timing_of(LCD200_OTYPE_CVBS_NTSC), &r);
	CHECK_EQ(r.ccir_res, 525 << 12 | 1716);
	CHECK_EQ(r.field, 266 << 12 | 4);
	CHECK_EQ(r.vblk01, 23 << 12 | 22);
	CHECK_EQ(r.vact, 240 << 12 | 240);
	CHECK_EQ(r.hblk01, 268);
	CHECK_EQ(r.hact, 1440);
	CHECK_EQ(r.htiming, 0xffffff2c);
	CHECK_EQ(r.vtiming0, 0x3f01df);
	/* PAL: 1728 x 625 */
	lcd200_mode_regs(lcd200_timing_of(LCD200_OTYPE_CVBS_PAL), &r);
	CHECK_EQ(r.ccir_res, 625 << 12 | 1728);
	CHECK_EQ(r.field, 313 << 12 | 1);
	CHECK_EQ(r.vblk23, 2);

	/* 1080p60 RGB: hsync 44, hbp 148, hfp 88; vsync 5, vbp 36, vfp 4 */
	lcd200_mode_regs(lcd200_timing_of(LCD200_OTYPE_VGA_1920x1080x60), &r);
	CHECK_EQ(r.htiming, 147u << 24 | 87 << 16 | 43 << 8 | 119);
	CHECK_EQ(r.vtiming0, 4u << 24 | 4 << 16 | 1079);
	CHECK_EQ(r.vtiming1, 36);
	CHECK_EQ(r.hv_ex, 0);
	CHECK_EQ(r.polarity, 0);
	/* 1600x1200: hbp 304 needs the high bits */
	lcd200_mode_regs(lcd200_timing_of(LCD200_OTYPE_VGA_1600x1200x60), &r);
	CHECK_EQ(r.htiming >> 24, 303 & 0xff);
	CHECK_EQ(r.hv_ex & 0x300, 0x100);
	CHECK_EQ(lcd200_timing_of(LCD200_OTYPE_VGA_1024x768x60)->polarity, 3);
	CHECK(lcd200_timing_of(LCD200_OTYPE_HDMI_720x480x60) == 0);

	CHECK_EQ(lcd200_otype_codec(LCD200_OTYPE_CVBS_PAL), 1);
	CHECK_EQ(lcd200_otype_codec(LCD200_OTYPE_VGA_1920x1080x60), 11);
	CHECK_EQ(lcd200_otype_codec(LCD200_OTYPE_HDMI_720x480x60), -1);
	CHECK_EQ(lcd200_indim_size(LCD200_INDIM_PAL, &w, &h), 0);
	CHECK_EQ(w, 720);
	CHECK_EQ(h, 576);
	CHECK_EQ(lcd200_indim_size(LCD200_INDIM_MAX, &w, &h), -1);

	/* formats */
	CHECK_EQ(lcd200_img_fmt(0, 0, LCD200_VIM_YUV422), 8);
	CHECK_EQ(lcd200_img_fmt(0, 1, LCD200_VIM_ARGB1555), 0x70 | 1 << 26);
	CHECK_EQ(lcd200_img_fmt(0x04000070, 1, LCD200_VIM_RGB565), 0x40);
	CHECK_EQ(lcd200_img_fmt(0, 2, LCD200_VIM_ARGB8888), 0x600);
	CHECK_EQ(lcd200_img_fmt(0, 0, LCD200_VIM_YUV420), ~0u);
	CHECK_EQ(lcd200_infmt_vim(LCD200_INFMT_ARGB1555), LCD200_VIM_ARGB1555);
	CHECK_EQ(lcd200_vim_infmt(LCD200_VIM_RGB8), LCD200_INFMT_RGB8BPP);
	CHECK_EQ(lcd200_vim_bpp(LCD200_VIM_YUV422), 16);
	CHECK_EQ(lcd200_vim_bpp(LCD200_VIM_RGB555), 0);

	CHECK_EQ(lcd200_palette_word(0x11112222, 3, 0xabcd), 0xabcd2222);
	CHECK_EQ(lcd200_palette_word(0x11112222, 2, 0xabcd), 0x1111abcd);
	/* colour management as the vendor's pip_set_iq() / proc files write it */
	CHECK_EQ(lcd200_cm3(4), 0x40000);		/* its dev_reset() default */
	CHECK_EQ(lcd200_cm3(31), 31 << 16 | 1 << 12 | (31 * 128 - 512));
	CHECK_EQ(lcd200_cm3(1), 1 << 16 | 384);
	CHECK_EQ(lcd200_cm1(32, 0), 0x2000);		/* dev_reset() */
	CHECK_EQ(lcd200_cm1(-1, 1), 0x4101);
	CHECK_EQ(lcd200_cm1(5, -7), 0x0547);
	CHECK_EQ(lcd200_cm0(-13, 32), 0x208d);		/* the PAL default */
	CHECK_EQ(lcd200_cm0(127, 0), 0x7f);
	CHECK_EQ(lcd200_cm2(2, 4, 8, 32), 0x422008);	/* dev_reset() */
	CHECK_EQ(lcd200_cm_brightness(0x208d), -13);
	CHECK_EQ(lcd200_cm_saturation(0x208d), 32);
	CHECK_EQ(lcd200_cm_cos(0x4101), -1);
	CHECK_EQ(lcd200_cm_sin(0x0547), -7);

	TEST_DONE();
}
