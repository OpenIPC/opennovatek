// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Host test: the display controls of hd_videoout against the fake kernel,
 * the words the vendor NA51103 library sends for them (its ioctl traces of
 * tools/hdal-vout.c): LCD210 (CVBS) and LCD310 set-up, modes and their
 * tables, the plane controls of LCD210, MODE's wait for clear windows and
 * its line clearing, EDID, and the parameters NA51103 has not.
 */
#include <string.h>

#include "fake_sys.h"
#include "hdal.h"
#include "kapi.h"

static unsigned int w32(const unsigned char *b, unsigned int off)
{
	unsigned int v;

	memcpy(&v, b + off, 4);
	return v;
}

static void dev_config(unsigned int d, HD_VIDEOOUT_DEV_CONFIG *c)
{
	HD_VIDEOOUT_DEVNVR_CONFIG *n = &c->devnvr_cfg;
	unsigned int p;

	memset(c, 0, sizeof(*c));
	if (d) {
		n->mode.output_type = HD_COMMON_VIDEO_OUT_CVBS;
		n->mode.input_dim = HD_VIDEOOUT_IN_720x480;
		n->mode.output_mode.cvbs = HD_VIDEOOUT_CVBS_NTSC;
	} else {
		n->mode.output_type = HD_COMMON_VIDEO_OUT_HDMI;
		n->mode.input_dim = HD_VIDEOOUT_IN_1920x1080;
		n->mode.output_mode.hdmi = HD_VIDEOOUT_HDMI_1920X1080P60;
		n->homology = 1 << HD_COMMON_VIDEO_OUT_VGA;
	}
	n->chip_state = 1;
	for (p = 0; p < 3; p++) {
		n->plane[p].max_w = d ? 720 : 1920;
		n->plane[p].max_h = d ? 480 : 1080;
		n->plane[p].max_bpp = p == 2 ? 8 : 16;
		n->plane[p].ddr_id = 0;
		n->plane[p].buf_paddr = 0x12000000 + p * 0x100000;
		n->plane[p].buf_len = 0x100000;
		n->plane[p].gui_rld_enable = p == 1;
	}
}

int main(void)
{
	HD_PATH_ID c0, c1, in;
	HD_VIDEOOUT_DEV_CONFIG cfg;
	HD_VIDEOOUT_MODE m;
	HD_DEVCOUNT dc;
	unsigned int p;

	fk.lcd0_absent = 1;	/* neither display set up yet */
	CHECK_EQ(hd_common_init(1), HD_OK);
	CHECK_EQ(hd_videoout_init(), HD_OK);
	CHECK_EQ(hd_videoout_open(0, (HD_OUT_ID)HD_VIDEOOUT_CTRL(0), &c0), HD_OK);
	CHECK_EQ(hd_videoout_open(0, (HD_OUT_ID)HD_VIDEOOUT_CTRL(1), &c1), HD_OK);
	CHECK_EQ(hd_videoout_get(c0, HD_VIDEOOUT_PARAM_DEVCOUNT, &dc), HD_OK);
	CHECK_EQ(dc.max_dev_count, 6);
	CHECK_EQ(hd_videoout_set(c0, HD_VIDEOOUT_PARAM_DEVCOUNT, &dc), HD_ERR_NG);
	/* no display yet: gets fail as the drivers do, sets are refused */
	CHECK_EQ(hd_videoout_get(c1, HD_VIDEOOUT_PARAM_MODE, &m), HD_ERR_NOT_SUPPORT);
	CHECK_EQ(hd_videoout_set(c1, HD_VIDEOOUT_PARAM_MODE, &m), HD_ERR_NG);

	/* LCD310: MP init, the HDMI and VGA (homology) devices; the caller's homology stays */
	dev_config(0, &cfg);
	CHECK_EQ(hd_videoout_set(c0, HD_VIDEOOUT_PARAM_DEV_CONFIG, &cfg), HD_OK);
	CHECK_EQ(cfg.devnvr_cfg.homology, 0x10);
	CHECK_EQ(w32(fk.lcd300_mp, 0), 8);		/* indim 1080 */
	CHECK_EQ(w32(fk.lcd300_mp, 4), 15);		/* HDMI 1080p60 */
	if (!KAPI_LP64) {
		CHECK_EQ(w32(fk.lcd300_mp, 8 + 60 + 12), 1);		/* plane 1 gui_rld_enable */
		CHECK_EQ(w32(fk.lcd300_mp, 8 + 60 + 36), 50);		/* plane 1 rle_buf_ratio */
		CHECK_EQ(w32(fk.lcd300_mp, 188), 0x10);		/* homology as given */
		CHECK_EQ(w32(fk.lcd300_mp, 192), 1);		/* chip_state */
	}
	CHECK_EQ(fk.lcd_dispdev[0], 0x11);
	CHECK_EQ(hd_videoout_set(c0, HD_VIDEOOUT_PARAM_DEV_CONFIG, &cfg), HD_ERR_NG);	/* once */

	/* LCD210: MP init (168 bytes: no DDR id, run-length buffer or homology), chip state, CVBS */
	dev_config(1, &cfg);
	CHECK_EQ(hd_videoout_set(c1, HD_VIDEOOUT_PARAM_DEV_CONFIG, &cfg), HD_OK);
	CHECK_EQ(cfg.devnvr_cfg.homology, 0);
	CHECK_EQ(fk.lcd1_up, 1);
	CHECK_EQ(w32(fk.lcd200_mp, 0), 0);		/* indim NTSC */
	CHECK_EQ(w32(fk.lcd200_mp, 4), 0);		/* CVBS NTSC */
	CHECK_EQ(w32(fk.lcd200_mp, 12), 0);		/* homology */
	for (p = 0; p < 3 && !KAPI_LP64; p++) {
		CHECK_EQ(w32(fk.lcd200_mp, 16 + 44 * p), 720);
		CHECK_EQ(w32(fk.lcd200_mp, 16 + 44 * p + 4), 480);
		CHECK_EQ(w32(fk.lcd200_mp, 16 + 44 * p + 8), p == 2 ? 8 : 16);
		CHECK_EQ(w32(fk.lcd200_mp, 16 + 44 * p + 12), 0);
		CHECK_EQ(w32(fk.lcd200_mp, 16 + 44 * p + 16), 0x12000000 + p * 0x100000);
		CHECK_EQ(w32(fk.lcd200_mp, 16 + 44 * p + 20), 0x100000);
	}
	CHECK_EQ(fk.lcd_chipstate, 1);
	CHECK_EQ(fk.lcd_dispdev[1], 0x10000);
	CHECK_EQ(hd_videoout_set(c1, HD_VIDEOOUT_PARAM_DEV_CONFIG, &cfg), HD_ERR_NG);
	/* DEV_CONFIG read back: LCD310's from its MP set-up, LCD210's not returned */
	memset(&cfg, 0, sizeof(cfg));
	CHECK_EQ(hd_videoout_get(c0, HD_VIDEOOUT_PARAM_DEV_CONFIG, &cfg), HD_OK);
	CHECK_EQ(cfg.devnvr_cfg.mode.output_type, HD_COMMON_VIDEO_OUT_HDMI);
	CHECK_EQ(cfg.devnvr_cfg.mode.input_dim, HD_VIDEOOUT_IN_1920x1080);
	CHECK_EQ(cfg.devnvr_cfg.mode.output_mode.hdmi, HD_VIDEOOUT_HDMI_1920X1080P60);
	CHECK_EQ(cfg.devnvr_cfg.homology, 0x10);
	CHECK_EQ(cfg.devnvr_cfg.plane[1].gui_rld_enable, 1);
	CHECK_EQ(cfg.devnvr_cfg.plane[2].buf_paddr, 0x12200000);
	memset(&cfg, 0x5a, sizeof(cfg));
	CHECK_EQ(hd_videoout_get(c1, HD_VIDEOOUT_PARAM_DEV_CONFIG, &cfg), HD_OK);
	CHECK_EQ(cfg.devnvr_cfg.homology, 0x5a5a5a5a);

	/* MODE: LCD210 to PAL (indim 1, otype 1), back; unchanged: no ioctl; lines cleared first */
	memset(&m, 0, sizeof(m));
	m.output_type = HD_COMMON_VIDEO_OUT_CVBS;
	m.input_dim = HD_VIDEOOUT_IN_720x576;
	m.output_mode.cvbs = HD_VIDEOOUT_CVBS_PAL;
	fk.draw_lines = 3;
	CHECK_EQ(hd_videoout_set(c1, HD_VIDEOOUT_PARAM_MODE, &m), HD_OK);
	CHECK_EQ(fk.nr_draw_line, 1);
	CHECK_EQ(fk.draw_lines, 0);
	CHECK_EQ(fk.lcd_indim_otype[1][0], 1);
	CHECK_EQ(fk.lcd_indim_otype[1][1], 1);
	p = fk.nr_lcd_ioctl[1];
	CHECK_EQ(hd_videoout_set(c1, HD_VIDEOOUT_PARAM_MODE, &m), HD_OK);
	CHECK_EQ(fk.nr_lcd_ioctl[1], p);
	CHECK_EQ(fk.nr_draw_line, 1);			/* no lines: nothing cleared */
	memset(&m, 0xee, sizeof(m));
	CHECK_EQ(hd_videoout_get(c1, HD_VIDEOOUT_PARAM_MODE, &m), HD_OK);
	CHECK_EQ(m.output_type, HD_COMMON_VIDEO_OUT_CVBS);
	CHECK_EQ(m.input_dim, HD_VIDEOOUT_IN_720x576);
	CHECK_EQ(m.output_mode.cvbs, HD_VIDEOOUT_CVBS_PAL);
	/* the driver's VGA 1024x768 timing read back */
	fk.lcd_indim_otype[1][0] = 3;
	fk.lcd_indim_otype[1][1] = 2;
	CHECK_EQ(hd_videoout_get(c1, HD_VIDEOOUT_PARAM_MODE, &m), HD_OK);
	CHECK_EQ(m.output_type, HD_COMMON_VIDEO_OUT_VGA);
	CHECK_EQ(m.input_dim, HD_VIDEOOUT_IN_1024x768);
	CHECK_EQ(m.output_mode.vga, HD_VIDEOOUT_VGA_1024X768);
	/* a clear window still waiting for its apply: five looks, then the MODE fails */
	m.output_type = HD_COMMON_VIDEO_OUT_CVBS;
	m.input_dim = HD_VIDEOOUT_IN_720x480;
	m.output_mode.cvbs = HD_VIDEOOUT_CVBS_NTSC;
	fk.clear_state = 2;
	fk.nr_clear_state = 0;
	CHECK_EQ(hd_videoout_set(c1, HD_VIDEOOUT_PARAM_MODE, &m), HD_ERR_NG);
	CHECK_EQ(fk.nr_clear_state, 5);
	fk.clear_state = 0;
	m.output_type = HD_COMMON_VIDEO_OUT_LVDS_;
	CHECK_EQ(hd_videoout_set(c1, HD_VIDEOOUT_PARAM_MODE, &m), HD_ERR_NOT_SUPPORT);
	m.output_type = HD_COMMON_VIDEO_OUT_HDMI;
	m.output_mode.hdmi = HD_VIDEOOUT_HDMI_2560X1440P60;	/* not an LCD210 timing */
	CHECK_EQ(hd_videoout_set(c1, HD_VIDEOOUT_PARAM_MODE, &m), HD_ERR_NOT_SUPPORT);
	m.output_type = HD_COMMON_VIDEO_OUT_CVBS;
	m.output_mode.cvbs = HD_VIDEOOUT_CVBS_NTSC;
	CHECK_EQ(hd_videoout_set(c1, HD_VIDEOOUT_PARAM_MODE, &m), HD_OK);
	CHECK_EQ(fk.lcd_indim_otype[1][0], 0);
	CHECK_EQ(fk.lcd_indim_otype[1][1], 0);
	/* LCD310 to 720p60 (indim 5, otype 12) */
	m.output_type = HD_COMMON_VIDEO_OUT_HDMI;
	m.input_dim = HD_VIDEOOUT_IN_1280x720;
	m.output_mode.hdmi = HD_VIDEOOUT_HDMI_1280X720P60;
	CHECK_EQ(hd_videoout_set(c0, HD_VIDEOOUT_PARAM_MODE, &m), HD_OK);
	CHECK_EQ(fk.lcd_indim_otype[0][0], 5);
	CHECK_EQ(fk.lcd_indim_otype[0][1], 12);

	/* LCD210 planes */
	{
		HD_FB_FMT f = { HD_FB0, HD_VIDEO_PXLFMT_ARGB8888 };
		HD_FB_ENABLE e = { HD_FB0, 1 };
		HD_FB_ATTR a = { HD_FB0, 0x80, 0x40, 1, 1, 2, 3 };
		HD_FB_DIM d;

		CHECK_EQ(hd_videoout_set(c1, HD_VIDEOOUT_PARAM_FB_FMT, &f), HD_ERR_NOT_SUPPORT);
		f.fmt = HD_VIDEO_PXLFMT_YUV420;
		CHECK_EQ(hd_videoout_set(c1, HD_VIDEOOUT_PARAM_FB_FMT, &f), HD_ERR_SYS);
		f.fb_id = HD_FB2;
		f.fmt = HD_VIDEO_PXLFMT_ARGB8888;
		CHECK_EQ(hd_videoout_set(c1, HD_VIDEOOUT_PARAM_FB_FMT, &f), HD_OK);
		CHECK_EQ(fk.lcd_infmt[1][2], 1);
		f.fb_id = HD_FB1;
		f.fmt = HD_VIDEO_PXLFMT_I8;
		CHECK_EQ(hd_videoout_set(c1, HD_VIDEOOUT_PARAM_FB_FMT, &f), HD_OK);
		CHECK_EQ(fk.lcd_infmt[1][1], 8);
		f.fmt = 0;
		CHECK_EQ(hd_videoout_get(c1, HD_VIDEOOUT_PARAM_FB_FMT, &f), HD_OK);
		CHECK_EQ(f.fmt, HD_VIDEO_PXLFMT_I8);
		p = fk.nr_lcd_ioctl[1];
		CHECK_EQ(hd_videoout_set(c1, HD_VIDEOOUT_PARAM_FB_ENABLE, &e), HD_OK);	/* plane 0: always on */
		CHECK_EQ(fk.nr_lcd_ioctl[1], p);
		e.fb_id = HD_FB1;
		CHECK_EQ(hd_videoout_set(c1, HD_VIDEOOUT_PARAM_FB_ENABLE, &e), HD_OK);
		CHECK_EQ(fk.lcd_plane_state[1][1], 1);
		e.enable = 2;
		CHECK_EQ(hd_videoout_set(c1, HD_VIDEOOUT_PARAM_FB_ENABLE, &e), HD_ERR_NOT_SUPPORT);
		e.enable = 0;
		CHECK_EQ(hd_videoout_get(c1, HD_VIDEOOUT_PARAM_FB_ENABLE, &e), HD_OK);
		CHECK_EQ(e.enable, 1);
		/* plane 0: its blending weight is the second word, no colour key */
		fk.lcd_blend[1][0] = 7;
		memset(fk.lcd_ckey[1], 0, sizeof(fk.lcd_ckey[1]));
		CHECK_EQ(hd_videoout_set(c1, HD_VIDEOOUT_PARAM_FB_ATTR, &a), HD_OK);
		CHECK_EQ(fk.lcd_blend[1][0], 7);
		CHECK_EQ(fk.lcd_blend[1][1], 0x80);
		CHECK_EQ(fk.lcd_ckey[1][1], 0);
		/* plane 1: the first word, and its colour key */
		a.fb_id = HD_FB1;
		a.alpha_blend = 0x30;
		CHECK_EQ(hd_videoout_set(c1, HD_VIDEOOUT_PARAM_FB_ATTR, &a), HD_OK);
		CHECK_EQ(fk.lcd_blend[1][0], 0x30);
		CHECK_EQ(fk.lcd_blend[1][1], 0x80);
		CHECK_EQ(fk.lcd_ckey[1][0], 1);
		CHECK_EQ(fk.lcd_ckey[1][1], 1);
		CHECK_EQ(fk.lcd_ckey[1][4], 3);
		memset(&a, 0, sizeof(a));
		a.fb_id = HD_FB1;
		CHECK_EQ(hd_videoout_get(c1, HD_VIDEOOUT_PARAM_FB_ATTR, &a), HD_OK);
		CHECK_EQ(a.alpha_blend, 0x30);
		CHECK_EQ(a.colorkey_en, 1);
		CHECK_EQ(a.g_ckey, 2);
		/* FB_DIM: LCD210 has no plane scaler (the set does nothing), the get its sizes */
		memset(&d, 0, sizeof(d));
		p = fk.nr_lcd_ioctl[1];
		CHECK_EQ(hd_videoout_set(c1, HD_VIDEOOUT_PARAM_FB_DIM, &d), HD_OK);
		CHECK_EQ(fk.nr_lcd_ioctl[1], p);
		fk.lcd200_info[1] = 720;
		fk.lcd200_info[2] = 480;
		fk.lcd200_info[3] = 720;
		fk.lcd200_info[4] = 576;
		CHECK_EQ(hd_videoout_get(c1, HD_VIDEOOUT_PARAM_FB_DIM, &d), HD_OK);
		CHECK_EQ(d.input_dim.h, 480);
		CHECK_EQ(d.output_rect.h, 576);
		/* LCD310's plane scaler read back */
		fk.lcd_chscale[1] = 1280;
		fk.lcd_chscale[2] = 720;
		fk.lcd_chscale[3] = 1920;
		fk.lcd_chscale[4] = 1080;
		fk.lcd_chscale[5] = 8;
		fk.lcd_chscale[6] = 4;
		CHECK_EQ(hd_videoout_get(c0, HD_VIDEOOUT_PARAM_FB_DIM, &d), HD_OK);
		CHECK_EQ(d.input_dim.w, 1280);
		CHECK_EQ(d.output_rect.w, 1920);
		CHECK_EQ(d.output_rect.y, 4);
	}

	/* EDID */
	{
		UINT32 vic[32];
		UINT8 data[256];
		HD_VIDEOOUT_EDID_DATA e;

		fk.hdmi_edid_len = 256;
		memset(fk.hdmi_edid, 0x33, 256);
		fk.hdmi_edid[0] = 0;
		fk.hdmi_edid[1] = 0xff;
		memset(fk.hdmi_svd, 0, 32);
		fk.hdmi_svd[0] = 16;
		fk.hdmi_svd[1] = 4;
		fk.hdmi_svd[2] = 31;
		memset(&e, 0, sizeof(e));
		e.p_video_id = vic;
		e.video_id_len = 32;
		e.p_edid_data = data;
		e.edid_data_len = sizeof(data);
		e.interface_id = HD_COMMON_VIDEO_OUT_HDMI;
		CHECK_EQ(hd_videoout_get(c0, HD_VIDEOOUT_PARAM_EDID_DATA, &e), HD_OK);
		CHECK_EQ(e.edid_data_len, 256);
		CHECK_EQ(data[1], 0xff);
		CHECK_EQ(data[255], 0x33);
		CHECK_EQ(e.video_id_len, 3);
		CHECK_EQ(vic[2], 31);
		e.video_id_len = 16;	/* the VIC list needs room for 32 */
		CHECK_EQ(hd_videoout_get(c0, HD_VIDEOOUT_PARAM_EDID_DATA, &e), HD_ERR_SYS);
		e.video_id_len = 32;
		e.edid_data_len = 128;	/* too small */
		CHECK_EQ(hd_videoout_get(c0, HD_VIDEOOUT_PARAM_EDID_DATA, &e), HD_ERR_SYS);
		e.p_edid_data = NULL;
		CHECK_EQ(hd_videoout_get(c0, HD_VIDEOOUT_PARAM_EDID_DATA, &e), HD_ERR_INV);
		e.p_edid_data = data;
		fk.no_hdmi = 1;
		CHECK_EQ(hd_videoout_get(c0, HD_VIDEOOUT_PARAM_EDID_DATA, &e), HD_ERR_TIMEDOUT);
		fk.no_hdmi = 0;
		e.interface_id = HD_COMMON_VIDEO_OUT_CVBS;
		CHECK_EQ(hd_videoout_get(c0, HD_VIDEOOUT_PARAM_EDID_DATA, &e), HD_ERR_NOT_SUPPORT);
		/* VGA: through LCD310's homology; the TV encoder names no bus, then bus 2 */
		e.interface_id = HD_COMMON_VIDEO_OUT_VGA;
		fk.vga_bus = -1;
		CHECK_EQ(hd_videoout_get(c0, HD_VIDEOOUT_PARAM_EDID_DATA, &e), HD_ERR_NO_CONFIG);
		fk.vga_bus = 2;
		memset(data, 0, sizeof(data));
		CHECK_EQ(hd_videoout_get(c0, HD_VIDEOOUT_PARAM_EDID_DATA, &e), HD_OK);
		CHECK_EQ(data[1], 1 ^ 0x5a);
		e.edid_data_len = 256;	/* a short read */
		CHECK_EQ(hd_videoout_get(c0, HD_VIDEOOUT_PARAM_EDID_DATA, &e), HD_ERR_FAIL);
		e.edid_data_len = 128;
		CHECK_EQ(hd_videoout_get(c1, HD_VIDEOOUT_PARAM_EDID_DATA, &e), HD_OK);
		e.interface_id = HD_COMMON_VIDEO_OUT_HDMI;
		CHECK_EQ(hd_videoout_get(c1, HD_VIDEOOUT_PARAM_EDID_DATA, &e), HD_ERR_NOT_SUPPORT);
	}

	/* what NA51103 has not (the vendor's -10), and nothing binds from a display */
	{
		HD_VIDEO_FRAME f;
		HD_VIDEOOUT_HDMI_ABILITY ab;

		CHECK_EQ(hd_videoout_set(c0, HD_VIDEOOUT_PARAM_WRITEBACK_BUF, &f), HD_ERR_NG);
		/* write-back (get): one picture of LCD310 into the caller's frame */
		memset(&f, 0, sizeof(f));
		CHECK_EQ(hd_videoout_get(c0, HD_VIDEOOUT_PARAM_WRITEBACK_BUF, &f), HD_ERR_PARAM);
		f.phy_addr[0] = 0x13000000;
		f.dim.w = 640;
		f.dim.h = 360;
		f.pxlfmt = HD_VIDEO_PXLFMT_RGB565;
		CHECK_EQ(hd_videoout_get(c0, HD_VIDEOOUT_PARAM_WRITEBACK_BUF, &f), HD_ERR_PARAM);
		f.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
		CHECK_EQ(hd_videoout_get(c0, HD_VIDEOOUT_PARAM_WRITEBACK_BUF, &f), HD_OK);
		CHECK_EQ(w32(fk.wb_job, 0), 640);
		CHECK_EQ(w32(fk.wb_job, 4), 360);
		CHECK_EQ(w32(fk.wb_job, 16), 1);	/* 4:2:0 */
		CHECK_EQ(w32(fk.wb_job, 20), 1);	/* valid */
		CHECK_EQ(w32(fk.wb_job, 24), 0x13000000);
		CHECK_EQ(f.phy_addr[1], 0x13000000 + 640 * 360);
		CHECK_EQ(f.sign, MAKEFOURCC('V', 'F', 'R', 'M'));
		CHECK_EQ(fk.nr_wb_queue, 0);
		CHECK_EQ(hd_videoout_get(c1, HD_VIDEOOUT_PARAM_WRITEBACK_BUF, &f), HD_ERR_NOT_SUPPORT);
		CHECK_EQ(hd_videoout_get(c0, HD_VIDEOOUT_PARAM_HDMI_ABILITY, &ab), HD_ERR_NG);
		CHECK_EQ(hd_videoout_open(HD_VIDEOOUT_IN(1, 0), HD_VIDEOOUT_OUT(1, 0), &in), HD_OK);
		CHECK_EQ(hd_videoout_bind(HD_VIDEOOUT_OUT(1, 0), HD_VIDEOENC_IN(0, 0)), HD_ERR_NG);
		CHECK_EQ(hd_videoout_close(in), HD_OK);
	}
	/* SYSCAPS of LCD210 from the platform information */
	{
		HD_VIDEOOUT_SYSCAPS s;

		CHECK_EQ(hd_videoout_get(c1, HD_VIDEOOUT_PARAM_SYSCAPS, &s), HD_OK);
		CHECK_EQ(s.dev_id, HD_DAL_VIDEOOUT(1));
		CHECK_EQ(s.input_dim.w, 720);
		CHECK_EQ(s.input_dim.h, 480);
		CHECK_EQ(s.fps, 30);
		CHECK_EQ(s.out_caps[0], HD_VIDEO_CAPS_YUV422);
	}
	CHECK_EQ(hd_videoout_close(c0), HD_OK);
	CHECK_EQ(hd_videoout_close(c1), HD_OK);
	CHECK_EQ(hd_videoout_uninit(), HD_OK);
	hd_common_uninit();
	printf("vout_test: ok (%d failures%s)\n", test_failures, KAPI_LP64 ? ", LP64" : "");
	return test_failures != 0;
}
