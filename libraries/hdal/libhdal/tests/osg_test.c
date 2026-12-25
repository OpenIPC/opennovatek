// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Host test: stamps and masks against the fake kernel. The window and mask
 * sets hd_videoout sends to /dev/kflow_osg (the vendor NA51103 library's
 * entries, from its ioctl traces of tools/hdal-play.c -S and
 * tools/hdal-osg.c), a virtual display's OSG trigger, and the capture's
 * privacy masks on /dev/vcap0.
 */
#include <string.h>

#include "fake_sys.h"
#include "hdal.h"
#include "kapi.h"

#define IMG	0x11900000u

static void rect(HD_UPOINT *p, UINT32 x0, UINT32 y0, UINT32 x1, UINT32 y1)
{
	p[0].x = x0; p[0].y = y0;
	p[1].x = x1; p[1].y = y0;
	p[2].x = x1; p[2].y = y1;
	p[3].x = x0; p[3].y = y1;
}

static void display(unsigned int dev)
{
	HD_PATH_ID s, m[3], win;
	HD_OSG_STAMP_IMG img;
	HD_OSG_STAMP_ATTR at, got;
	HD_OSG_MASK_ATTR ma;
	HD_OSG_MOSAIC_ATTR z;
	HD_PALETTE_TBL pal;
	UINT32 tbl[3] = { 0, 0xa0a03050u, 0x5050c040u }, back[3] = { 0 };
	unsigned int k, fd = 0x41000000 | dev;

	CHECK_EQ(hd_videoout_open(HD_VIDEOOUT_IN(dev, 0), HD_VIDEOOUT_OUT(dev, 0), &win), HD_OK);
	CHECK_EQ(hd_videoout_open(HD_VIDEOOUT_IN(dev, 0), HD_VIDEOOUT_OUT(dev, HD_STAMP_EX(0)), &s), HD_OK);
	CHECK_EQ(s, (0x2100 + dev) << 16 | 0x01a2);
	CHECK_EQ(hd_videoout_open(HD_VIDEOOUT_IN(dev, 0), HD_VIDEOOUT_OUT(dev, HD_STAMP_EX(0)), &s), HD_ERR_ALREADY_OPEN);
	for (k = 0; k < 3; k++)
		CHECK_EQ(hd_videoout_open(HD_VIDEOOUT_IN(dev, 0), HD_VIDEOOUT_OUT(dev, HD_MASK_EX(k)), &m[k]), HD_OK);
	CHECK_EQ(m[0], (0x2100 + dev) << 16 | 0x01d2);
	/* a stamp: nothing reaches the kernel until it starts */
	memset(&img, 0, sizeof(img));
	img.fmt = HD_VIDEO_PXLFMT_ARGB1555;
	img.dim.w = 64;
	img.dim.h = 32;
	img.p_addr = IMG;
	CHECK_EQ(hd_videoout_set(s, HD_VIDEOOUT_PARAM_OUT_STAMP_IMG, &img), HD_OK);
	{
		/* a picture at no DDR address is refused and does not replace the one set */
		HD_OSG_STAMP_IMG bad = img, kept;

		bad.p_addr = 0;
		bad.dim.w = 16;
		CHECK_EQ(hd_videoout_set(s, HD_VIDEOOUT_PARAM_OUT_STAMP_IMG, &bad), HD_ERR_PARAM);
		CHECK_EQ(hd_videoout_get(s, HD_VIDEOOUT_PARAM_OUT_STAMP_IMG, &kept), HD_OK);
		CHECK_EQ(kept.p_addr, IMG);
		CHECK_EQ(kept.dim.w, 64);
	}
	memset(&at, 0, sizeof(at));
	at.alpha = 7;
	at.position.x = 64;
	at.position.y = 48;
	at.align_type = HD_OSG_ALIGN_TYPE_BOTTOM_RIGHT;
	CHECK_EQ(hd_videoout_set(s, HD_VIDEOOUT_PARAM_OUT_STAMP_ATTR, &at), HD_OK);
	CHECK_EQ(hd_videoout_set(s, HD_VIDEOOUT_PARAM_OUT_STAMP_BUF, &img), HD_ERR_NG);
	CHECK_EQ(hd_videoout_get(s, HD_VIDEOOUT_PARAM_OUT_STAMP_ATTR, &got), HD_OK);
	CHECK_EQ(got.position.y, 48);
	fk.nr_osg_win = 0;
	CHECK_EQ(hd_videoout_start(s), HD_OK);
	if (dev < 2) {
		CHECK_EQ(fk.nr_osg_win, 1);
		CHECK_EQ(fk.osg_win_fd, fd);
		CHECK_EQ(fk.osg_win_num, 1);
		CHECK_EQ(fk.osg_win[0].enable, 1);
		CHECK_EQ(fk.osg_win[0].grap.type, 0);
		CHECK_EQ(fk.osg_win[0].grap.width, 64);
		CHECK_EQ(fk.osg_win[0].grap.height, 32);
		CHECK_EQ(fk.osg_win[0].grap.pa_addr, IMG);
		CHECK_EQ(fk.osg_win[0].disp.pos_x, 64);
		CHECK_EQ(fk.osg_win[0].disp.pos_y, 48);
		CHECK_EQ(fk.osg_win[0].disp.fg_alpha, 7);
		CHECK_EQ(fk.osg_win[0].disp.align_type, OSG_ALIGN_BOTTOM_RIGHT);
	} else {
		CHECK_EQ(fk.nr_osg_win, 0);	/* a virtual display's: with the next push */
	}
	/* masks: the palette, the checks, the entries */
	memset(&pal, 0, sizeof(pal));
	pal.table_size = 3;
	pal.p_table = tbl;
	CHECK_EQ(hd_videoout_set(m[0], HD_VIDEOOUT_PARAM_OUT_PALETTE_TABLE, &pal), HD_OK);
	CHECK_EQ(fk.osg_pal[1].v[1][0], 0xa0);
	CHECK_EQ(fk.osg_pal[1].v[2][2], 0xc0);
	pal.p_table = back;
	CHECK_EQ(hd_videoout_get(m[0], HD_VIDEOOUT_PARAM_OUT_PALETTE_TABLE, &pal), HD_OK);
	CHECK_EQ(back[2], 0x5050c040u);
	memset(&ma, 0, sizeof(ma));
	ma.type = HD_OSG_MASK_TYPE_SOLID;
	ma.color = 1;
	ma.alpha = 300;
	rect(ma.position, 160, 48, 240, 112);
	CHECK_EQ(hd_videoout_set(m[0], HD_VIDEOOUT_PARAM_OUT_MASK_ATTR, &ma), HD_OK);
	ma.type = HD_OSG_MASK_TYPE_HOLLOW;
	ma.color = 2;
	rect(ma.position, 256, 48, 260, 112);
	CHECK_EQ(hd_videoout_set(m[1], HD_VIDEOOUT_PARAM_OUT_MASK_ATTR, &ma), HD_ERR_NOT_SUPPORT);	/* < 8 wide */
	ma.position[1].y = 50;
	CHECK_EQ(hd_videoout_set(m[1], HD_VIDEOOUT_PARAM_OUT_MASK_ATTR, &ma), HD_ERR_NG);	/* not a rectangle */
	rect(ma.position, 256, 48, 336, 112);
	CHECK_EQ(hd_videoout_set(m[1], HD_VIDEOOUT_PARAM_OUT_MASK_ATTR, &ma), HD_OK);
	memset(&z, 0, sizeof(z));
	z.type = HD_OSG_MASK_TYPE_HOLLOW;
	z.alpha = 255;
	z.mosaic_blk_w = z.mosaic_blk_h = 16;
	rect(z.position, 353, 49, 449, 145);
	CHECK_EQ(hd_videoout_set(m[2], HD_VIDEOOUT_PARAM_OUT_MOSAIC_ATTR, &z), HD_ERR_NOT_SUPPORT);
	z.type = HD_OSG_MASK_TYPE_SOLID;
	CHECK_EQ(hd_videoout_set(m[2], HD_VIDEOOUT_PARAM_OUT_MOSAIC_ATTR, &z), HD_OK);
	fk.nr_osg_mask = 0;
	CHECK_EQ(hd_videoout_start_list(m, 3), HD_OK);
	if (dev < 2) {
		CHECK_EQ(fk.nr_osg_mask, 3);	/* one apply a path, as the vendor's */
		CHECK_EQ(fk.osg_mask_fd, fd);
		CHECK_EQ(fk.osg_mask_num, 3);
		CHECK_EQ(fk.osg_mask[0].enable, 1);
		CHECK_EQ(fk.osg_mask[0].mosaic_en, 0);
		CHECK_EQ(fk.osg_mask[0].pos[2][0], 240);
		CHECK_EQ(fk.osg_mask[0].pos[2][1], 112);
		CHECK_EQ(fk.osg_mask[0].alpha, 255);
		CHECK_EQ(fk.osg_mask[0].pal_sel, 1);
		CHECK_EQ(fk.osg_mask[0].border, 2);
		CHECK_EQ(fk.osg_mask[0].line_hit_opt, 0);
		CHECK_EQ(fk.osg_mask[1].mask_idx, 1);
		CHECK_EQ(fk.osg_mask[1].line_hit_opt, 1);
		CHECK_EQ(fk.osg_mask[1].pal_sel, 2);
		CHECK_EQ(fk.osg_mask[2].mosaic_en, 1);
		CHECK_EQ(fk.osg_mask[2].pos[0][0], 352);	/* made even */
		CHECK_EQ(fk.osg_mask[2].pos[0][1], 48);
		CHECK_EQ(fk.osg_mask[2].blk_w, 16);
		CHECK_EQ(fk.osg_mask[2].blk_h, 16);
	}
	if (dev >= 2) {
		HD_VIDEO_FRAME f, o;

		memset(&f, 0, sizeof(f));
		f.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
		f.dim.w = 320;
		f.dim.h = 240;
		f.phy_addr[0] = 0x11a00000;
		fk.nr_osg_win = fk.nr_osg_mask = fk.nr_trig_osg = 0;
		CHECK_EQ(hd_videoout_push_in_buf(win, &f, NULL, 500), HD_OK);
		CHECK_EQ(fk.nr_osg_win, 1);
		CHECK_EQ(fk.osg_win_fd, fd);
		CHECK_EQ(fk.osg_win_num, 1);
		CHECK_EQ(fk.nr_osg_mask, 1);
		CHECK_EQ(fk.osg_mask_num, 3);
		CHECK_EQ(fk.nr_trig_osg, 1);
		CHECK_EQ(fk.trig_osg.fd, fd);
		CHECK_EQ(fk.trig_osg.in.addr_pa, 0x11a00000);
		CHECK_EQ(fk.trig_osg.in.size, 320 * 240 * 3 / 2);
		CHECK_EQ(fk.trig_osg.info.w, 320);
		CHECK_EQ(fk.trig_osg.info.h, 240);
		CHECK_EQ(fk.trig_osg.info.pathid, win);
		CHECK(fk.trig_osg.queue_handle != 0);
		memset(&o, 0, sizeof(o));
		CHECK_EQ(hd_videoout_pull_out_buf(win, &o, 500), HD_OK);
		CHECK_EQ(o.phy_addr[0], 0x11a00000);
	}
	/* stop: the set without them */
	CHECK_EQ(hd_videoout_stop_list(m, 3), HD_OK);
	CHECK_EQ(fk.osg_mask_num, 1);
	CHECK_EQ(fk.osg_mask[0].enable, 0);
	CHECK_EQ(hd_videoout_stop(s), HD_OK);
	CHECK_EQ(fk.osg_win_num, 1);
	CHECK_EQ(fk.osg_win[0].enable, 0);
	/* a mosaic whose blocks are not square: the start fails as the vendor's */
	z.mosaic_blk_h = 8;
	CHECK_EQ(hd_videoout_set(m[2], HD_VIDEOOUT_PARAM_OUT_MOSAIC_ATTR, &z), HD_OK);
	CHECK_EQ(hd_videoout_start(m[2]), dev < 2 ? HD_ERR_SYS : HD_OK);	/* virtual: at the push */
	for (k = 0; k < 3; k++)
		CHECK_EQ(hd_videoout_close(m[k]), HD_OK);
	CHECK_EQ(hd_videoout_close(s), HD_OK);
	CHECK_EQ(hd_videoout_set(s, HD_VIDEOOUT_PARAM_OUT_STAMP_ATTR, &at), HD_ERR_NOT_OPEN);
	CHECK_EQ(hd_videoout_close(win), HD_OK);
}

static void capture(void)
{
	HD_PATH_ID m, main_path;
	HD_OSG_MASK_ATTR a, got;
	HD_OSG_PALETTE_TBL p, q;

	CHECK_EQ(hd_videocap_init(), HD_OK);
	CHECK_EQ(hd_videocap_open(HD_VIDEOCAP_IN(1, 0), HD_VIDEOCAP_OUT(1, 0), &main_path), HD_OK);
	CHECK_EQ(hd_videocap_open(HD_VIDEOCAP_IN(1, 0), HD_VIDEOCAP_OUT(1, HD_MASK(0)), &m), HD_OK);
	CHECK_EQ(m, (HD_PATH_ID)HD_DAL_VIDEOCAP(1) << 16 | 0x01c2);
	memset(&a, 0, sizeof(a));
	a.type = HD_OSG_MASK_TYPE_SOLID;
	a.color = 1;
	a.alpha = 128;
	rect(a.position, 64, 64, 320, 256);
	fk.nr_vcap_mask_ctrl = fk.nr_vcap_mask_win = 0;
	CHECK_EQ(hd_videocap_set(m, HD_VIDEOCAP_PARAM_OUT_MASK_ATTR, &a), HD_OK);
	/* off on the 4 paths, the window, on on the 4 paths */
	CHECK_EQ(fk.nr_vcap_mask_ctrl, 8);
	CHECK_EQ(fk.vcap_mask_ctrl[3].path, 3);
	CHECK_EQ(fk.vcap_mask_ctrl[3].win_enb, 0);
	CHECK_EQ(fk.vcap_mask_ctrl[7].win_enb, 1);
	CHECK_EQ(fk.nr_vcap_mask_win, 1);
	CHECK_EQ(fk.vcap_mask_win.version, 0x301);
	CHECK_EQ(fk.vcap_mask_win.vi, 1);
	CHECK_EQ(fk.vcap_mask_win.win_idx, 0);
	CHECK_EQ(fk.vcap_mask_win.x, 64);
	CHECK_EQ(fk.vcap_mask_win.y, 64);
	CHECK_EQ(fk.vcap_mask_win.w, 256);
	CHECK_EQ(fk.vcap_mask_win.h, 192);
	CHECK_EQ(fk.vcap_mask_win.bg_w, 1280);
	CHECK_EQ(fk.vcap_mask_win.bg_h, 720);
	CHECK_EQ(fk.vcap_mask_win.color, 1);
	CHECK_EQ(fk.vcap_mask_win.alpha, 4);
	CHECK_EQ(hd_videocap_get(m, HD_VIDEOCAP_PARAM_OUT_MASK_ATTR, &got), HD_OK);
	CHECK_EQ(got.position[2].x, 320);
	a.position[0].x = 65;
	CHECK_EQ(hd_videocap_set(m, HD_VIDEOCAP_PARAM_OUT_MASK_ATTR, &a), HD_ERR_NG);	/* odd x */
	a.position[0].x = 64;
	a.color = 8;
	CHECK_EQ(hd_videocap_set(m, HD_VIDEOCAP_PARAM_OUT_MASK_ATTR, &a), HD_ERR_NG);	/* 8 colours */
	fk.nr_vcap_mask_ctrl = 0;
	CHECK_EQ(hd_videocap_stop(m), HD_OK);
	CHECK_EQ(fk.nr_vcap_mask_ctrl, 4);
	CHECK_EQ(fk.vcap_mask_ctrl[0].win_enb, 0);
	CHECK_EQ(hd_videocap_start(m), HD_OK);
	CHECK_EQ(fk.vcap_mask_ctrl[4].win_enb, 1);
	memset(&p, 0, sizeof(p));
	p.pal_y[1] = 0xa0;
	p.pal_cb[1] = 0x30;
	p.pal_cr[1] = 0x50;
	CHECK_EQ(hd_videocap_set(main_path, HD_VIDEOCAP_PARAM_IN_PALETTE_TABLE, &p), HD_OK);
	CHECK_EQ(fk.vcap_pal[1], 0x5030a0);
	memset(&q, 0, sizeof(q));
	CHECK_EQ(hd_videocap_get(main_path, HD_VIDEOCAP_PARAM_IN_PALETTE_TABLE, &q), HD_OK);
	CHECK(!memcmp(&p, &q, sizeof(p)));
	fk.nr_vcap_mask_ctrl = 0;
	CHECK_EQ(hd_videocap_close(m), HD_OK);
	CHECK_EQ(fk.nr_vcap_mask_ctrl, 4);
	CHECK_EQ(hd_videocap_get(m, HD_VIDEOCAP_PARAM_OUT_MASK_ATTR, &got), HD_ERR_NG);
	CHECK_EQ(hd_videocap_close(main_path), HD_OK);
	CHECK_EQ(hd_videocap_uninit(), HD_OK);
}

static void encoder(void)
{
	HD_PATH_ID enc, s, m, z;
	HD_VIDEOENC_IN in;
	HD_OSG_STAMP_IMG img;
	HD_OSG_STAMP_ATTR at;
	HD_OSG_MASK_ATTR ma;
	HD_OSG_MOSAIC_ATTR mo;
	HD_OSG_PALETTE_TBL pal, back;

	CHECK_EQ(hd_videoenc_init(), HD_OK);
	/* a stamp of a channel not open */
	CHECK_EQ(hd_videoenc_open(HD_VIDEOENC_IN(0, HD_STAMP(0)), HD_VIDEOENC_OUT(0, 0), &s), HD_ERR_NG);
	CHECK_EQ(hd_videoenc_open(HD_VIDEOENC_IN(0, 0), HD_VIDEOENC_OUT(0, 0), &enc), HD_OK);
	memset(&in, 0, sizeof(in));
	in.dim.w = 640;
	in.dim.h = 352;
	in.pxl_fmt = HD_VIDEO_PXLFMT_YUV420;
	CHECK_EQ(hd_videoenc_set(enc, HD_VIDEOENC_PARAM_IN, &in), HD_OK);
	CHECK_EQ(hd_videoenc_open(HD_VIDEOENC_IN(0, HD_STAMP(0)), HD_VIDEOENC_OUT(0, 0), &s), HD_OK);
	CHECK_EQ(s, (HD_PATH_ID)HD_DAL_VIDEOENC(0) << 16 | 0x8201);
	CHECK_EQ(hd_videoenc_open(HD_VIDEOENC_IN(0, HD_MASK(0)), HD_VIDEOENC_OUT(0, 0), &m), HD_OK);
	CHECK_EQ(m, (HD_PATH_ID)HD_DAL_VIDEOENC(0) << 16 | 0xc201);
	CHECK_EQ(hd_videoenc_open(HD_VIDEOENC_IN(0, HD_MASK(1)), HD_VIDEOENC_OUT(0, 0), &z), HD_OK);
	memset(&img, 0, sizeof(img));
	img.fmt = HD_VIDEO_PXLFMT_ARGB1555;
	img.dim.w = 63;	/* stored as 64 */
	img.dim.h = 33;	/* 32 */
	img.p_addr = IMG;
	CHECK_EQ(hd_videoenc_set(s, HD_VIDEOENC_PARAM_IN_STAMP_IMG, &img), HD_OK);
	{
		/*
		 * as the display's: a picture at no DDR address (none, below or past
		 * the DDR, another DDR than it names) is refused and does not replace
		 * the one set; nothing reaches the kernel
		 */
		static const struct { UINT32 pa, ddr; } bad[] = {
			{ 0, 0 }, { 0x1000, 0 }, { 0x80008000u, 0 }, { 0x40000000, 0 }, { IMG, 1 },
		};
		HD_OSG_STAMP_IMG b = img, kept;
		unsigned int i;

		fk.nr_venc_osd = 0;
		for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
			b.p_addr = bad[i].pa;
			b.ddr_id = bad[i].ddr;
			b.dim.w = 16;
			CHECK_EQ(hd_videoenc_set(s, HD_VIDEOENC_PARAM_IN_STAMP_IMG, &b), HD_ERR_PARAM);
		}
		CHECK_EQ(hd_videoenc_get(s, HD_VIDEOENC_PARAM_IN_STAMP_IMG, &kept), HD_OK);
		CHECK_EQ(kept.p_addr, IMG);
		CHECK_EQ(kept.dim.w, 64);
		CHECK_EQ(fk.nr_venc_osd, 0);
	}
	memset(&at, 0, sizeof(at));
	at.alpha = 8;
	CHECK_EQ(hd_videoenc_set(s, HD_VIDEOENC_PARAM_IN_STAMP_ATTR, &at), HD_ERR_NOT_SUPPORT);
	at.alpha = 7;
	at.position.x = 600;
	CHECK_EQ(hd_videoenc_set(s, HD_VIDEOENC_PARAM_IN_STAMP_ATTR, &at), HD_ERR_NG);	/* past 640 */
	at.position.x = 16;
	at.position.y = 16;
	CHECK_EQ(hd_videoenc_set(s, HD_VIDEOENC_PARAM_IN_STAMP_ATTR, &at), HD_OK);
	fk.nr_venc_osd = 0;
	CHECK_EQ(hd_videoenc_start(s), HD_OK);
	CHECK_EQ(fk.nr_venc_osd, 1);
	CHECK_EQ(fk.venc_osd.osg_idx, 0);
	CHECK_EQ(fk.venc_osd.enable, 1);
	CHECK_EQ(fk.venc_osd.grap.type, 0);
	CHECK_EQ(fk.venc_osd.grap.width, 64);
	CHECK_EQ(fk.venc_osd.grap.height, 32);
	CHECK_EQ(fk.venc_osd.grap.pa_addr, IMG);
	CHECK_EQ(fk.venc_osd.grap.line_offset, 128);
	CHECK_EQ(fk.venc_osd.disp.pos_x, 16);
	CHECK_EQ(fk.venc_osd.disp.fg_alpha, 7);
	memset(&pal, 0, sizeof(pal));
	pal.pal_y[1] = 0xa0;
	pal.pal_cr[1] = 0x50;
	CHECK_EQ(hd_videoenc_set(enc, HD_VIDEOENC_PARAM_IN_PALETTE_TABLE, &pal), HD_OK);
	memset(&back, 0, sizeof(back));
	CHECK_EQ(hd_videoenc_get(enc, HD_VIDEOENC_PARAM_IN_PALETTE_TABLE, &back), HD_OK);
	CHECK(!memcmp(&pal, &back, sizeof(pal)));
	memset(&ma, 0, sizeof(ma));
	ma.type = HD_OSG_MASK_TYPE_HOLLOW;
	ma.color = 9;
	ma.alpha = 200;
	rect(ma.position, 96, 16, 160, 64);
	CHECK_EQ(hd_videoenc_set(m, HD_VIDEOENC_PARAM_IN_MASK_ATTR, &ma), HD_OK);
	memset(&mo, 0, sizeof(mo));
	mo.type = HD_OSG_MASK_TYPE_INVERSE;
	mo.alpha = 55;
	mo.mosaic_blk_w = mo.mosaic_blk_h = 32;
	rect(mo.position, 177, 17, 273, 113);
	CHECK_EQ(hd_videoenc_set(z, HD_VIDEOENC_PARAM_IN_MOSAIC_ATTR, &mo), HD_OK);
	HD_PATH_ID both[2] = { m, z };
	CHECK_EQ(hd_videoenc_start_list(both, 2), HD_OK);
	CHECK_EQ(fk.nr_venc_mask, 2);
	CHECK_EQ(fk.venc_mask.mask_idx, 1);
	CHECK_EQ(fk.venc_mask.mosaic_en, 1);
	CHECK_EQ(fk.venc_mask.line_hit_opt, 1);
	CHECK_EQ(fk.venc_mask.alpha, 200);	/* 255 - alpha, as the vendor's */
	CHECK_EQ(fk.venc_mask.pos[0][0], 176);
	CHECK_EQ(fk.venc_mosaic.blk_w, 32);
	CHECK_EQ(hd_videoenc_stop(s), HD_OK);
	CHECK_EQ(fk.venc_osd.enable, 0);
	CHECK_EQ(hd_videoenc_close(z), HD_OK);
	CHECK_EQ(fk.venc_mask.enable, 0);
	CHECK_EQ(fk.venc_mosaic.blk_w, 8);
	CHECK_EQ(hd_videoenc_close(m), HD_OK);
	CHECK_EQ(hd_videoenc_close(s), HD_OK);
	CHECK_EQ(hd_videoenc_close(enc), HD_OK);
	CHECK_EQ(hd_videoenc_uninit(), HD_OK);
}

static void vpemask(void)
{
	HD_PATH_ID p;
	HD_VIDEOPROC_VPEMASK_ONEINFO m, g;

	CHECK_EQ(hd_videoproc_init(), HD_OK);
	CHECK_EQ(hd_videoproc_open(HD_VIDEOPROC_IN(3, 0), HD_VIDEOPROC_OUT(3, 0), &p), HD_OK);
	memset(&m, 0, sizeof(m));
	m.index = 1;
	m.mask_idx = 2;
	m.mask_area = 1;
	rect((HD_UPOINT *)m.point, 320, 200, 480, 300);
	m.mosaic_en = 1;
	m.alpha = 256;
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_VPEMASK_ATTR, &m), HD_OK);
	CHECK_EQ(fk.vpe_win[2].enable, 1);
	CHECK_EQ(fk.vpe_win[2].mask_area, 1);
	CHECK_EQ(fk.vpe_win[2].point[2][0], 480);
	CHECK_EQ((unsigned)fk.vpe_win[2].fd >> 24, 0x40);
	CHECK_EQ(fk.vpe_param[2].mosaic_en, 1);
	CHECK_EQ(fk.vpe_param[2].alpha, 256);
	memset(&g, 0, sizeof(g));
	g.mask_idx = 2;
	CHECK_EQ(hd_videoproc_get(p, HD_VIDEOPROC_PARAM_VPEMASK_ATTR, &g), HD_OK);
	CHECK_EQ(g.index, 1);
	CHECK_EQ(g.point[1].x, 480);
	g.mask_idx = 9;
	CHECK_EQ(hd_videoproc_get(p, HD_VIDEOPROC_PARAM_VPEMASK_ATTR, &g), HD_ERR_NG);
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_IN_STAMP_ATTR, &g), HD_ERR_NG);
	CHECK_EQ(hd_videoproc_close(p), HD_OK);
	CHECK_EQ(fk.vpe_win[2].enable, 0);	/* its own window off (the vendor: window 7) */
	CHECK_EQ(hd_videoproc_uninit(), HD_OK);
}

int main(void)
{
	fk.caps = 2;
	fk.mem_state = 1;
	CHECK_EQ(hd_common_init(1), HD_OK);
	CHECK_EQ(hd_videoout_init(), HD_OK);
	display(0);
	display(2);
	CHECK_EQ(hd_videoout_uninit(), HD_OK);
	capture();
	encoder();
	vpemask();
	hd_common_uninit();
	printf("osg_test: %s (%d failures)\n", test_failures ? "FAILED" : "ok", test_failures);
	return test_failures != 0;
}
