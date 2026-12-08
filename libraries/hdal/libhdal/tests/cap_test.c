// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Host test: video capture. The capture host set up through
 * hd_videocap_drv_set (what reaches /dev/vcap0), then the lines
 * tools/hdal-cap.c builds, against what the vendor library sent for the same
 * calls in qemu (runs c-v1 .. c-v7: four channels of 1280x720 at 25 fps,
 * channel n = VI n): live view of 4 windows (videocap -> videoproc ->
 * videoout), recording beside it (one graph, the encoder's line at index
 * 64), recording through a videoproc that changes nothing (no vpe) or
 * scales, recording straight from the capture, the parameters, and pictures
 * pulled bound (the capture entity's buffer) and unbound (a user trigger).
 */
#include <stddef.h>
#include <string.h>

#include "fake_sys.h"
#include "hdal.h"
#include "kapi.h"

#define G32(off)	(*(uint32_t *)(fk.graph + (off)))
#define ENT(o)		((o) + 8)		/* vpd_entity_t of the record at o */
#define POOL0(o)	((o) + 8 + 0xc)		/* its pool 0 */
#define DATA(o)		((o) + 8 + 0x214)	/* its data */

static HD_PATH_ID cap[4], cap2, proc[4], out[4], enc, rproc;

static void init_host(void)
{
	HD_VIDEOCAP_HOST host;
	HD_VIDEOCAP_VI vi;
	HD_VIDEOCAP_VI_CH_PARAM cp;
	HD_VIDEOCAP_VI_CH_NORM norm;
	HD_VIDEOCAP_VI_CH_NORM3 n3;
	int i;

	memset(&host, 0, sizeof(host));
	host.nr_of_vi = 4;
	for (i = 0; i < 4; i++) {
		host.vi[i].vi = i;
		host.vi[i].mode = HD_VIDEOCAP_VI_MODE_1CH;
	}
	host.md.enable = 1;
	host.md.mb_x_num_max = 64;
	CHECK_EQ(hd_videocap_drv_set(HD_VIDEOCAP_DRV_PARAM_INIT_HOST, &host), HD_OK);
	CHECK_EQ(fk.vcap_host.version, 0x301);
	CHECK_EQ(fk.vcap_host.nr_of_vi, 4);
	CHECK_EQ(fk.vcap_host.vi[3].vi, 3);
	CHECK_EQ(fk.vcap_host.vi[3].mode, 1);
	CHECK_EQ(fk.vcap_host.md, 1 | 64 << 1);

	/* VI sources and formats renumbered as the vendor library does */
	memset(&vi, 0, sizeof(vi));
	vi.vi = 2;
	vi.global.src = HD_VIDEOCAP_VI_SRC_XCAP2_3;
	vi.global.format = HD_VIDEOCAP_VI_FMT_BT1120;
	vi.global.tdm = HD_VIDEOCAP_VI_TDM_2CH_MUX;
	vi.vport[1].clk_dly = 5;
	CHECK_EQ(hd_videocap_drv_set(HD_VIDEOCAP_DRV_PARAM_REGISTER_VI, &vi), HD_OK);
	CHECK_EQ(fk.vcap_vi.version, 0x301);
	CHECK_EQ(fk.vcap_vi.vi, 2);
	CHECK_EQ(fk.vcap_vi.src, 9);
	CHECK_EQ(fk.vcap_vi.format, 1);
	CHECK_EQ(fk.vcap_vi.tdm, 3);
	CHECK_EQ(fk.vcap_vi.vport[1].clk_dly, 5);
	vi.global.src = HD_VIDEOCAP_VI_SRC_CSI1;
	vi.global.format = HD_VIDEOCAP_VI_FMT_CSI_16BIT;
	CHECK_EQ(hd_videocap_drv_set(HD_VIDEOCAP_DRV_PARAM_REGISTER_VI, &vi), HD_OK);
	CHECK_EQ(fk.vcap_vi.src, 13);
	CHECK_EQ(fk.vcap_vi.format, 2);
	vi.global.format = HD_VIDEOCAP_VI_FMT_BT656DH;	/* no such VI format: refused */
	CHECK_EQ(hd_videocap_drv_set(HD_VIDEOCAP_DRV_PARAM_REGISTER_VI, &vi), HD_ERR_SYS);
	/* GET_VI gives the driver's numbers back */
	memset(&vi, 0, sizeof(vi));
	vi.vi = 2;
	CHECK_EQ(hd_videocap_drv_get(HD_VIDEOCAP_DRV_PARAM_GET_VI, &vi), HD_OK);
	CHECK_EQ(vi.global.src, 13);

	memset(&cp, 0, sizeof(cp));
	cp.vi = 1;
	cp.pid = HD_VIDEOCAP_VI_CH_PARAM_VCH_ID;
	cp.value = 1;
	CHECK_EQ(hd_videocap_drv_set(HD_VIDEOCAP_DRV_PARAM_VI_CH_PARAM, &cp), HD_OK);
	CHECK_EQ(fk.vcap_param.vi, 1);
	CHECK_EQ(fk.vcap_param.pid, 4);
	CHECK_EQ(fk.vcap_param.value, 1);
	cp.value = 0;
	CHECK_EQ(hd_videocap_drv_get(HD_VIDEOCAP_DRV_PARAM_VI_CH_PARAM, &cp), HD_OK);
	CHECK_EQ(cp.value, 1);

	/* a norm change keeps the channel's data source, NORM3 sets it; the platform information is read again */
	fk.vcap_norm.data_src = 1;
	memset(&norm, 0, sizeof(norm));
	norm.vi = 3;
	norm.cap_width = norm.org_width = 1280;
	norm.cap_height = norm.org_height = 720;
	norm.fps = 25;
	norm.prog = HD_VIDEOCAP_VI_CH_PROG_PROGRESSIVE;
	fk.nr_env = 0;
	CHECK_EQ(hd_videocap_drv_set(HD_VIDEOCAP_DRV_PARAM_VI_CH_NORM, &norm), HD_OK);
	CHECK_EQ(fk.vcap_norm.vi, 3);
	CHECK_EQ(fk.vcap_norm.cap_height, 720);
	CHECK_EQ(fk.vcap_norm.prog, 1);
	CHECK_EQ(fk.vcap_norm.data_src, 1);
	CHECK(fk.nr_env > 0);
	memset(&n3, 0, sizeof(n3));
	memcpy(&n3, &norm, sizeof(norm) - sizeof(norm.reserved));
	n3.data_src = HD_VIDEOCAP_VI_CH_DATA_SRC_VI;
	CHECK_EQ(hd_videocap_drv_set(HD_VIDEOCAP_DRV_PARAM_VI_CH_NORM3, &n3), HD_OK);
	CHECK_EQ(fk.vcap_norm.data_src, 0);
	memset(&norm, 0, sizeof(norm));
	norm.vi = 3;
	CHECK_EQ(hd_videocap_drv_get(HD_VIDEOCAP_DRV_PARAM_VI_CH_NORM, &norm), HD_OK);
	CHECK_EQ(norm.fps, 25);
	CHECK_EQ(hd_videocap_drv_get(HD_VIDEOCAP_DRV_PARAM_INIT_HOST, &norm), HD_ERR_NOT_SUPPORT);
}

static void set_cap(HD_PATH_ID p, unsigned int w, unsigned int h, unsigned int counts)
{
	HD_VIDEOCAP_PATH_CONFIG cfg;
	HD_VIDEOCAP_OUT o;

	memset(&cfg, 0, sizeof(cfg));
	cfg.data_pool[0].mode = HD_VIDEOCAP_POOL_ENABLE;
	cfg.data_pool[0].counts = HD_VIDEOCAP_SET_COUNT(counts, 0);
	cfg.data_pool[1].mode = cfg.data_pool[2].mode = cfg.data_pool[3].mode = HD_VIDEOCAP_POOL_DISABLE;
	CHECK_EQ(hd_videocap_set(p, HD_VIDEOCAP_PARAM_PATH_CONFIG, &cfg), HD_OK);
	memset(&o, 0, sizeof(o));
	o.dim.w = w;
	o.dim.h = h;
	o.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
	o.frc = HD_VIDEO_FRC_RATIO(1, 1);
	CHECK_EQ(hd_videocap_set(p, HD_VIDEOCAP_PARAM_OUT, &o), HD_OK);
}

static void set_proc(HD_PATH_ID p, unsigned int x, unsigned int y, unsigned int w, unsigned int h,
		     unsigned int bw, unsigned int bh, unsigned int counts)
{
	HD_VIDEOPROC_DEV_CONFIG pc;
	HD_VIDEOPROC_OUT po;

	memset(&pc, 0, sizeof(pc));
	pc.data_pool[0].mode = HD_VIDEOPROC_POOL_ENABLE;
	pc.data_pool[0].counts = HD_VIDEOPROC_SET_COUNT(counts, 0);
	pc.data_pool[1].mode = pc.data_pool[2].mode = pc.data_pool[3].mode = HD_VIDEOPROC_POOL_DISABLE;
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_DEV_CONFIG, &pc), HD_OK);
	memset(&po, 0, sizeof(po));
	po.rect.x = x;
	po.rect.y = y;
	po.rect.w = w;
	po.rect.h = h;
	po.bg.w = bw;
	po.bg.h = bh;
	po.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_OUT, &po), HD_OK);
}

static void set_enc(HD_PATH_ID p, unsigned int w, unsigned int h)
{
	HD_VIDEOENC_PATH_CONFIG pc;
	HD_VIDEOENC_IN in;
	HD_VIDEOENC_OUT o;
	HD_H26XENC_RATE_CONTROL2 rc;

	memset(&pc, 0, sizeof(pc));
	pc.max_mem.codec_type = HD_CODEC_TYPE_H264;
	pc.data_pool[0].mode = HD_VIDEOENC_POOL_ENABLE;
	pc.data_pool[0].counts = HD_VIDEOENC_SET_COUNT(3, 0);
	pc.data_pool[1].mode = pc.data_pool[2].mode = pc.data_pool[3].mode = HD_VIDEOENC_POOL_DISABLE;
	CHECK_EQ(hd_videoenc_set(p, HD_VIDEOENC_PARAM_PATH_CONFIG, &pc), HD_OK);
	memset(&in, 0, sizeof(in));
	in.dim.w = w;
	in.dim.h = h;
	in.pxl_fmt = HD_VIDEO_PXLFMT_YUV420;
	CHECK_EQ(hd_videoenc_set(p, HD_VIDEOENC_PARAM_IN, &in), HD_OK);
	memset(&o, 0, sizeof(o));
	o.codec_type = HD_CODEC_TYPE_H264;
	o.h26x.gop_num = 15;
	o.h26x.profile = HD_H264E_HIGH_PROFILE;
	o.h26x.level_idc = HD_H264E_LEVEL_4_1;
	o.h26x.entropy_mode = HD_H264E_CABAC_CODING;
	CHECK_EQ(hd_videoenc_set(p, HD_VIDEOENC_PARAM_OUT_ENC_PARAM, &o), HD_OK);
	memset(&rc, 0, sizeof(rc));
	rc.rc_mode = HD_RC_MODE_CBR;
	rc.cbr.bitrate = 1000000;
	rc.cbr.frame_rate_base = 25;
	rc.cbr.frame_rate_incr = 1;
	rc.cbr.init_i_qp = rc.cbr.init_p_qp = 26;
	rc.cbr.min_i_qp = rc.cbr.min_p_qp = 10;
	rc.cbr.max_i_qp = rc.cbr.max_p_qp = 45;
	rc.cbr.static_time = 4;
	CHECK_EQ(hd_videoenc_set(p, HD_VIDEOENC_PARAM_OUT_RATE_CONTROL2, &rc), HD_OK);
}

/* four windows of 960x540 on the 1920x1080 display */
static void open_lv(void)
{
	int i;

	for (i = 0; i < 4; i++) {
		HD_VIDEOOUT_WIN_ATTR win;

		CHECK_EQ(hd_videocap_open(HD_VIDEOCAP_IN(i, 0), HD_VIDEOCAP_OUT(i, 0), &cap[i]), HD_OK);
		CHECK_EQ(hd_videoproc_open(HD_VIDEOPROC_IN(i, 0), HD_VIDEOPROC_OUT(i, 0), &proc[i]), HD_OK);
		CHECK_EQ(hd_videoout_open(HD_VIDEOOUT_IN(0, i), HD_VIDEOOUT_OUT(0, 0), &out[i]), HD_OK);
		set_cap(cap[i], 960, 540, 4);
		set_proc(proc[i], (i % 2) * 960, (i / 2) * 540, 960, 540, 1920, 1080, 3);
		memset(&win, 0, sizeof(win));
		win.rect.x = (i % 2) * 960;
		win.rect.y = (i / 2) * 540;
		win.rect.w = 960;
		win.rect.h = 540;
		win.visible = 1;
		CHECK_EQ(hd_videoout_set(out[i], HD_VIDEOOUT_PARAM_IN_WIN_ATTR, &win), HD_OK);
		CHECK_EQ(hd_videocap_bind(HD_VIDEOCAP_OUT(i, 0), HD_VIDEOPROC_IN(i, 0)), HD_OK);
		CHECK_EQ(hd_videoproc_bind(HD_VIDEOPROC_OUT(i, 0), HD_VIDEOOUT_IN(0, i)), HD_OK);
	}
}

struct want {
	unsigned int off, val;
};

static void check_words(const char *what, const struct want *w, unsigned int n)
{
	unsigned int i;

	for (i = 0; i < n; i++)
		if (G32(w[i].off) != w[i].val) {
			printf("FAIL %s: graph word %#x = %#x, want %#x\n", what, w[i].off, G32(w[i].off), w[i].val);
			test_failures++;
		}
}

/* the vendor's live view (c-v1): cap 0x48, vpe 0x2e4, osg 0x60c, display 0x83c, cap 0xa90 .. lines 0x1bdc */
static void check_lv(void)
{
	static const struct want w[] = {
		{ ENT(0x48), 1 }, { ENT(0x48) + 4, 0x2005 }, { ENT(0x48) + 8, 0xfe },
		{ ENT(0x48) + 0x1fc, 0x10000000 }, { ENT(0x48) + 0x208, 0x20000101 },
		{ POOL0(0x48), 6 }, { POOL0(0x48) + 0x44, 960 }, { POOL0(0x48) + 0x48, 544 }, { POOL0(0x48) + 0x4c, 30 },
		{ POOL0(0x48) + 0x50, 0 }, { POOL0(0x48) + 0x54, 0x10 }, { POOL0(0x48) + 0x58, 0x10001 },
		{ POOL0(0x48) + 0x64, 0xbf400 }, { POOL0(0x48) + 0x6c, 40 }, { POOL0(0x48) + 0x70, 3 },
		{ POOL0(0x48) + 0x78, 1 }, { POOL0(0x48) + 0x7c, 0 },
		{ DATA(0x48) + 0x0, 0 }, { DATA(0x48) + 0xc, VPD_NULL }, { DATA(0x48) + 0x10, 0xbf400 },
		{ DATA(0x48) + 0x14, 0x10 }, { DATA(0x48) + 0x18, 1280 }, { DATA(0x48) + 0x1c, 720 },
		{ DATA(0x48) + 0x20, 960 }, { DATA(0x48) + 0x24, 540 }, { DATA(0x48) + 0x30, 960 },
		{ DATA(0x48) + 0x34, 540 }, { DATA(0x48) + 0x38, VPD_NULL }, { DATA(0x48) + 0x48, 30 },
		{ DATA(0x48) + 0x4c, 0x10001 }, { DATA(0x48) + 0x54, 0 }, { DATA(0x48) + 0x6c, 1 },
		{ DATA(0x48) + 0x7c, VPD_NULL },
		/* the vpe reads the capture's pictures */
		{ ENT(0x2e4), 3 }, { ENT(0x2e4) + 4, 0x2c75 }, { ENT(0x2e4) + 8, 0x2010000 },
		{ DATA(0x2e4) + offsetof(vpd_vpe_entity_t, src_fmt), 0x10 },
		{ DATA(0x2e4) + offsetof(vpd_vpe_entity_t, src_bg_dim), 960 },
		{ DATA(0x2e4) + offsetof(vpd_vpe_entity_t, src_bg_dim) + 4, 540 },
		{ DATA(0x2e4) + offsetof(vpd_vpe_entity_t, buf_size), 0xbdd80 },
		/* a live display */
		{ ENT(0x83c), 7 }, { ENT(0x83c) + 4, 0x104 }, { DATA(0x83c) + 0x34, 1 },
		/* channel 1 */
		{ ENT(0xa90) + 0x1fc, 0x10004000 }, { ENT(0xa90) + 0x208, 0x20010101 }, { POOL0(0xa90) + 0x50, 1 },
		{ DATA(0xa90), 1 }, { DATA(0xa90) + 4, 1 },
		/* lines: cap, vpe, osg, display; cap, vpe -> the osg */
		{ 0x1bdc + 8, 0 }, { 0x1bdc + 12, 3 }, { 0x1bdc + 16, 0x48 }, { 0x1bdc + 20, 0x2e4 },
		{ 0x1c04 + 8, 1 }, { 0x1c04 + 12, 2 }, { 0x1c04 + 16, 0xa90 }, { 0x1c04 + 28, 0x60c },
	};

	if (KAPI_LP64)
		return;
	CHECK_EQ(fk.graph_len, 7272);
	CHECK_EQ(G32(0x28), 10);
	CHECK_EQ(G32(0x2c), 4);
	CHECK_EQ(G32(0x40), 0x1bdc);
	check_words("live view", w, sizeof(w) / sizeof(w[0]));
	CHECK(!strcmp((char *)fk.graph + POOL0(0x48) + 4, "disp0_cap_out_0x10000000"));
	CHECK(!strcmp((char *)fk.graph + POOL0(0xa90) + 4, "disp0_cap_out_0x10004000"));
}

/* recording beside it from path 1 of channel 0 (c-v3): one graph, the encoder's line at 64 */
static void check_lvrec(void)
{
	static const struct want w[] = {
		{ ENT(0x1bdc), 1 }, { ENT(0x1bdc) + 0x1fc, 0x10000001 }, { ENT(0x1bdc) + 0x208, 0x20000102 },
		{ POOL0(0x1bdc), 27 }, { POOL0(0x1bdc) + 0x44, 1280 }, { POOL0(0x1bdc) + 0x48, 720 },
		{ POOL0(0x1bdc) + 0x4c, 25 }, { POOL0(0x1bdc) + 0x70, 3 },
		{ DATA(0x1bdc) + 8, 1 }, { DATA(0x1bdc) + 0x48, 25 }, { DATA(0x1bdc) + 0x54, 1 },
		{ ENT(0x1e78), 5 }, { POOL0(0x1e78) + 0x58, 0x190019 }, { ENT(0x2370), 9 },
		{ 0x262c + 8, 64 }, { 0x262c + 12, 2 }, { 0x262c + 16, 0x1bdc }, { 0x262c + 20, 0x1e78 },
	};

	if (KAPI_LP64)
		return;
	CHECK_EQ(fk.graph_len, 9808);
	CHECK_EQ(G32(0x20), 16384);
	CHECK_EQ(G32(0x28), 13);
	CHECK_EQ(G32(0x2c), 5);
	check_words("live view + recording", w, sizeof(w) / sizeof(w[0]));
	CHECK(!strcmp((char *)fk.graph + POOL0(0x1bdc) + 4, "enc_cap_out_0x10000001"));
}

static void test_lv_rec(void)
{
	HD_VIDEOENC_BS bs;
	HD_VIDEO_FRAME f;
	int n;

	open_lv();
	n = fk.nr_set_graph;
	CHECK_EQ(hd_videocap_start_list(cap, 4), HD_OK);
	CHECK_EQ(hd_videoproc_start_list(proc, 4), HD_OK);
	CHECK_EQ(fk.nr_set_graph, n);
	CHECK_EQ(hd_videoout_start_list(out, 4), HD_OK);
	CHECK_EQ(fk.nr_set_graph, n + 1);
	check_lv();

	/* a channel's capture output size changed and its path started again: the graph without the live view, then all */
	{
		HD_VIDEOCAP_OUT o;

		CHECK_EQ(hd_videocap_get(cap[0], HD_VIDEOCAP_PARAM_OUT, &o), HD_OK);
		o.dim.w = 480;
		o.dim.h = 270;
		CHECK_EQ(hd_videocap_set(cap[0], HD_VIDEOCAP_PARAM_OUT, &o), HD_OK);
		n = fk.nr_set_graph;
		CHECK_EQ(hd_videocap_start(cap[0]), HD_OK);
		CHECK_EQ(fk.nr_set_graph, n + 2);
		CHECK(KAPI_LP64 || G32(DATA(0x48) + 0x20) == 480);
		/* started again unchanged: one apply */
		CHECK_EQ(hd_videocap_start(cap[0]), HD_OK);
		CHECK_EQ(fk.nr_set_graph, n + 3);
		o.dim.w = 960;
		o.dim.h = 540;
		CHECK_EQ(hd_videocap_set(cap[0], HD_VIDEOCAP_PARAM_OUT, &o), HD_OK);
		CHECK_EQ(hd_videocap_start(cap[0]), HD_OK);
		CHECK_EQ(fk.nr_set_graph, n + 5);
		check_lv();
	}

	/* a bound pull: the capture entity's buffer of line 1 */
	memset(&fk.vg_reply, 0, sizeof(fk.vg_reply));
	fk.vg_reply.buf.addr_pa = 0x8af7000;
	fk.vg_reply.info.type = 0x10;
	fk.vg_reply.info.w = 960;
	fk.vg_reply.info.h = 540;
	memset(&f, 0, sizeof(f));
	CHECK_EQ(hd_videocap_pull_out_buf(cap[1], &f, 500), HD_OK);
	CHECK_EQ(fk.vg_get.bind_fd, 0x01010002);
	CHECK_EQ(fk.vg_get.entity_type, 1);
	CHECK_EQ(fk.vg_get.entity_fd, 0x10004000);
	CHECK_EQ(fk.vg_get.post_handling, 1);
	CHECK_EQ(fk.vg_get.timeout_ms, 500);
	CHECK_EQ(f.phy_addr[0], 0x8af7000);
	CHECK_EQ(f.dim.h, 540);
	CHECK_EQ(hd_videocap_release_out_buf(cap[1], &f), HD_OK);
	CHECK_EQ(fk.vg_rel.bind_fd, 0x01010002);
	CHECK_EQ(fk.vg_rel.buf.addr_pa, 0x8af7000);
	/* a bound path takes no user pushes */
	f.phy_addr[0] = 0x8000000;
	CHECK_EQ(hd_videocap_push_in_buf(cap[1], &f, 0), HD_ERR_NOT_SUPPORT);

	/* recording from channel 0 path 1 through videoproc 8, which changes nothing */
	CHECK_EQ(hd_videocap_open(HD_VIDEOCAP_IN(0, 0), HD_VIDEOCAP_OUT(0, 1), &cap2), HD_OK);
	CHECK_EQ(hd_videoproc_open(HD_VIDEOPROC_IN(8, 0), HD_VIDEOPROC_OUT(8, 0), &rproc), HD_OK);
	CHECK_EQ(hd_videoenc_open(HD_VIDEOENC_IN(0, 0), HD_VIDEOENC_OUT(0, 0), &enc), HD_OK);
	set_cap(cap2, 1280, 720, 3);
	set_proc(rproc, 0, 0, 1280, 720, 1280, 720, 2);
	set_enc(enc, 1280, 720);
	CHECK_EQ(hd_videocap_bind(HD_VIDEOCAP_OUT(0, 1), HD_VIDEOPROC_IN(8, 0)), HD_OK);
	CHECK_EQ(hd_videoproc_bind(HD_VIDEOPROC_OUT(8, 0), HD_VIDEOENC_IN(0, 0)), HD_OK);
	CHECK_EQ(hd_videocap_start(cap2), HD_OK);
	CHECK_EQ(hd_videoproc_start(rproc), HD_OK);
	CHECK_EQ(hd_videoenc_start(enc), HD_OK);
	check_lvrec();
	/* the encoder's line is line 64 of the graph */
	memset(&bs, 0, sizeof(bs));
	memset(&fk.pull, 0, sizeof(fk.pull));
	hd_videoenc_pull_out_buf(enc, &bs, 100);
	CHECK_EQ(fk.pull_in.channel_fd.line_idx, 64);

	/* stopping the recording: the live view alone again, in the grown buffer */
	CHECK_EQ(hd_videoenc_stop(enc), HD_OK);
	CHECK(KAPI_LP64 || fk.graph_len == 7272);
	CHECK_EQ(G32(0x20), 16384);
	CHECK_EQ(hd_videocap_stop(cap2), HD_OK);
	CHECK_EQ(hd_videoproc_stop(rproc), HD_OK);
	CHECK_EQ(hd_videocap_unbind(HD_VIDEOCAP_OUT(0, 1)), HD_OK);
	CHECK_EQ(hd_videoproc_unbind(HD_VIDEOPROC_OUT(8, 0)), HD_OK);
	CHECK_EQ(hd_videoenc_close(enc), HD_OK);
	CHECK_EQ(hd_videoproc_close(rproc), HD_OK);
	CHECK_EQ(hd_videocap_close(cap2), HD_OK);
	/* the last stop: an empty description of the same graph */
	CHECK_EQ(hd_videoout_stop_list(out, 4), HD_OK);
	CHECK_EQ(fk.graph_len, (int)sizeof(vpd_graph_t));
	CHECK_EQ(G32(0x20), 16384);
	CHECK_EQ(hd_videocap_stop_list(cap, 4), HD_OK);
	CHECK_EQ(hd_videoproc_stop_list(proc, 4), HD_OK);
}

/* recording alone (c-v2, c-v4, c-v5): 640x360 pictures, encoded as they are or scaled to 320x176 */
static void test_rec(void)
{
	int i;

	for (i = 0; i < 4; i++) {
		CHECK_EQ(hd_videocap_unbind(HD_VIDEOCAP_OUT(i, 0)), HD_OK);
		CHECK_EQ(hd_videoproc_unbind(HD_VIDEOPROC_OUT(i, 0)), HD_OK);
	}
	CHECK_EQ(hd_videoproc_open(HD_VIDEOPROC_IN(8, 0), HD_VIDEOPROC_OUT(8, 0), &rproc), HD_OK);
	CHECK_EQ(hd_videoenc_open(HD_VIDEOENC_IN(0, 0), HD_VIDEOENC_OUT(0, 0), &enc), HD_OK);
	set_cap(cap[0], 640, 360, 3);
	set_proc(rproc, 0, 0, 640, 360, 640, 360, 2);
	set_enc(enc, 640, 360);
	CHECK_EQ(hd_videocap_bind(HD_VIDEOCAP_OUT(0, 0), HD_VIDEOPROC_IN(8, 0)), HD_OK);
	CHECK_EQ(hd_videoproc_bind(HD_VIDEOPROC_OUT(8, 0), HD_VIDEOENC_IN(0, 0)), HD_OK);
	CHECK_EQ(hd_videocap_start(cap[0]), HD_OK);
	CHECK_EQ(hd_videoproc_start(rproc), HD_OK);
	CHECK_EQ(hd_videoenc_start(enc), HD_OK);
	/* no scaler: capture, h26x, dataout; the bitstream pool at the capture's rate */
	CHECK_EQ(G32(0x28), 3);
	if (KAPI_LP64)
		goto stop1;
	CHECK_EQ(fk.graph_len, 2608);
	CHECK_EQ(G32(ENT(0x48)), 1);
	CHECK_EQ(G32(POOL0(0x48)), 27);
	CHECK_EQ(G32(POOL0(0x48) + 0x48), 368);
	CHECK_EQ(G32(POOL0(0x48) + 0x64), 0x56400);
	CHECK_EQ(G32(ENT(0x2e4)), 5);
	CHECK_EQ(G32(POOL0(0x2e4) + 0x58), 0x190019);
	CHECK_EQ(G32(0xa10 + 8), 0);
stop1:
	CHECK_EQ(hd_videoenc_stop(enc), HD_OK);
	CHECK_EQ(fk.graph_len, (int)sizeof(vpd_graph_t));

	/* scaled to 320x176: a vpe from the capture */
	set_proc(rproc, 0, 0, 320, 176, 320, 176, 2);
	set_enc(enc, 320, 176);
	CHECK_EQ(hd_videoenc_start(enc), HD_OK);
	CHECK_EQ(G32(0x28), 4);
	if (KAPI_LP64)
		goto stop2;
	CHECK_EQ(fk.graph_len, 3424);
	CHECK_EQ(G32(ENT(0x2e4)), 3);
	CHECK_EQ(G32(ENT(0x2e4) + 4), 0x8601);
	CHECK_EQ(G32(ENT(0x2e4) + 8), 0xf1000000);
	CHECK_EQ(G32(POOL0(0x2e4)), 28);
	CHECK_EQ(G32(POOL0(0x2e4) + 0x58), 0x190019);
	CHECK_EQ(G32(POOL0(0x2e4) + 0x6c), 20);
	CHECK_EQ(G32(POOL0(0x2e4) + 0x70), 2);
	CHECK_EQ(G32(DATA(0x2e4) + offsetof(vpd_vpe_entity_t, src_bg_dim)), 640);
	CHECK_EQ(G32(DATA(0x2e4) + offsetof(vpd_vpe_entity_t, buf_size)), 0x54600);
	CHECK_EQ(G32(DATA(0x2e4) + offsetof(vpd_vpe_entity_t, is_combined_job)), 1);
	CHECK_EQ(G32(POOL0(0x60c) + 0x58), 0x1e001e);
stop2:
	CHECK_EQ(hd_videoenc_stop(enc), HD_OK);

	/* straight into the encoder */
	CHECK_EQ(hd_videoproc_stop(rproc), HD_OK);
	CHECK_EQ(hd_videocap_stop(cap[0]), HD_OK);
	CHECK_EQ(hd_videocap_unbind(HD_VIDEOCAP_OUT(0, 0)), HD_OK);
	CHECK_EQ(hd_videoproc_unbind(HD_VIDEOPROC_OUT(8, 0)), HD_OK);
	set_enc(enc, 640, 360);
	CHECK_EQ(hd_videocap_bind(HD_VIDEOCAP_OUT(0, 0), HD_VIDEOENC_IN(0, 0)), HD_OK);
	CHECK_EQ(hd_videocap_start(cap[0]), HD_OK);
	CHECK_EQ(hd_videoenc_start(enc), HD_OK);
	CHECK_EQ(G32(0x28), 3);
	if (!KAPI_LP64) {
		CHECK_EQ(fk.graph_len, 2608);
		CHECK_EQ(G32(ENT(0x2e4)), 5);
		CHECK_EQ(G32(POOL0(0x2e4) + 0x58), 0x190019);
	}
	CHECK_EQ(hd_videoenc_stop(enc), HD_OK);
	CHECK_EQ(hd_videocap_stop(cap[0]), HD_OK);
	CHECK_EQ(hd_videocap_unbind(HD_VIDEOCAP_OUT(0, 0)), HD_OK);
	CHECK_EQ(hd_videoenc_close(enc), HD_OK);
	CHECK_EQ(hd_videoproc_close(rproc), HD_OK);
}

static void test_params(void)
{
	HD_VIDEOCAP_SYSCAPS caps;
	HD_VIDEOCAP_SYSINFO info;
	HD_VIDEOCAP_PATH_CONFIG pc;
	HD_VIDEOCAP_CROP crop;
	HD_VIDEOCAP_OUT o;
	HD_VIDEOCAP_IN in;
	HD_PATH_ID p;
	UINT32 n = 0;

	memset(&caps, 0, sizeof(caps));
	CHECK_EQ(hd_videocap_get(cap[2], HD_VIDEOCAP_PARAM_SYSCAPS, &caps), HD_OK);
	CHECK_EQ(caps.dev_id, 0x2002);
	CHECK_EQ(caps.max_in_count, 1);
	CHECK_EQ(caps.max_out_count, 4);
	CHECK_EQ(caps.out_caps[3], 0xb160);
	CHECK_EQ(caps.out_caps[4], 0);
	CHECK_EQ(caps.max_dim.w, 1280);
	CHECK_EQ(caps.max_frame_rate, 25);
	CHECK_EQ(caps.max_w_scaleup, 4088);
	memset(&info, 0, sizeof(info));
	CHECK_EQ(hd_videocap_get(cap[2], HD_VIDEOCAP_PARAM_SYSINFO, &info), HD_OK);
	CHECK_EQ(info.cur_fps[3], 25);
	/* as the vendor library: the highest channel index */
	CHECK_EQ(hd_videocap_get(cap[0], HD_VIDEOCAP_PARAM_DEVCOUNT, &n), HD_OK);
	CHECK_EQ(n, 3);
	memset(&pc, 0xff, sizeof(pc));
	CHECK_EQ(hd_videocap_get(cap[0], HD_VIDEOCAP_PARAM_PATH_CONFIG, &pc), HD_OK);
	CHECK_EQ(pc.data_pool[0].counts, 30);
	CHECK_EQ(pc.data_pool[0].pxlfmt, 0);
	CHECK_EQ(pc.data_pool[1].mode, HD_VIDEOCAP_POOL_DISABLE);
	/* OUT: a zero size keeps the last; the scaler shrinks 16x at most */
	memset(&o, 0, sizeof(o));
	o.pxlfmt = HD_VIDEO_PXLFMT_YUV422_ONE;
	CHECK_EQ(hd_videocap_set(cap[0], HD_VIDEOCAP_PARAM_OUT, &o), HD_OK);
	CHECK_EQ(hd_videocap_get(cap[0], HD_VIDEOCAP_PARAM_OUT, &o), HD_OK);
	CHECK_EQ(o.dim.w, 640);
	CHECK_EQ(o.pxlfmt, HD_VIDEO_PXLFMT_YUV422_ONE);
	o.dim.w = 64;
	o.dim.h = 40;
	CHECK_EQ(hd_videocap_set(cap[0], HD_VIDEOCAP_PARAM_OUT, &o), HD_ERR_NG);
	o.dim.w = 640;
	o.dim.h = 360;
	o.pxlfmt = HD_VIDEO_PXLFMT_ARGB1555;
	CHECK_EQ(hd_videocap_set(cap[0], HD_VIDEOCAP_PARAM_OUT, &o), HD_ERR_NG);
	/* IN: its size is the output's */
	memset(&in, 0, sizeof(in));
	in.dim.w = 704;
	in.dim.h = 576;
	CHECK_EQ(hd_videocap_set(cap[0], HD_VIDEOCAP_PARAM_IN, &in), HD_OK);
	CHECK_EQ(hd_videocap_get(cap[0], HD_VIDEOCAP_PARAM_OUT, &o), HD_OK);
	CHECK_EQ(o.dim.w, 704);
	/* IN_CROP: within the source crop's limits */
	memset(&crop, 0, sizeof(crop));
	crop.mode = HD_CROP_ON;
	crop.win.coord.w = 1280;
	crop.win.coord.h = 720;
	crop.win.rect.w = 32;
	crop.win.rect.h = 720;
	CHECK_EQ(hd_videocap_set(cap[0], HD_VIDEOCAP_PARAM_IN_CROP, &crop), HD_ERR_NG);
	crop.win.rect.w = 640;
	CHECK_EQ(hd_videocap_set(cap[0], HD_VIDEOCAP_PARAM_IN_CROP, &crop), HD_OK);
	memset(&crop, 0, sizeof(crop));
	CHECK_EQ(hd_videocap_get(cap[0], HD_VIDEOCAP_PARAM_IN_CROP, &crop), HD_OK);
	CHECK_EQ(crop.mode, HD_CROP_ON);
	CHECK_EQ(crop.win.rect.w, 640);
	crop.mode = 7;
	CHECK_EQ(hd_videocap_set(cap[0], HD_VIDEOCAP_PARAM_IN_CROP, &crop), HD_ERR_NOT_SUPPORT);
	CHECK_EQ(hd_videocap_set(cap[0], HD_VIDEOCAP_PARAM_OUT_CROP, &crop), HD_ERR_NG);
	CHECK_EQ(hd_videocap_get(cap[0], HD_VIDEOCAP_PARAM_FUNC_CONFIG, &crop), HD_ERR_PARAM);
	/* devices past the capture channels, outputs past their paths */
	CHECK_EQ(hd_videocap_open(HD_VIDEOCAP_IN(4, 0), HD_VIDEOCAP_OUT(4, 0), &p), HD_ERR_NOT_AVAIL);
	CHECK_EQ(hd_videocap_open(HD_VIDEOCAP_IN(0, 0), HD_VIDEOCAP_OUT(0, 4), &p), HD_ERR_NOT_AVAIL);
	/* a capture binds to a videoproc or a videoenc only */
	CHECK_EQ(hd_videocap_bind(HD_VIDEOCAP_OUT(0, 0), HD_VIDEOOUT_IN(0, 0)), HD_ERR_NOT_SUPPORT);
}

/* an unbound path: a user trigger into the frame's buffer (c-v6: 640x360 of the left half; an address in the fake DDR) */
static void test_user(void)
{
	HD_VIDEOCAP_OUT o;
	HD_VIDEOCAP_CROP crop;
	HD_VIDEO_FRAME f;

	memset(&o, 0, sizeof(o));
	o.dim.w = 640;
	o.dim.h = 360;
	o.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
	o.frc = HD_VIDEO_FRC_RATIO(1, 1);
	CHECK_EQ(hd_videocap_set(cap[0], HD_VIDEOCAP_PARAM_OUT, &o), HD_OK);
	memset(&crop, 0, sizeof(crop));
	crop.mode = HD_CROP_ON;
	crop.win.coord.w = 1280;
	crop.win.coord.h = 720;
	crop.win.rect.w = 640;
	crop.win.rect.h = 720;
	CHECK_EQ(hd_videocap_set(cap[0], HD_VIDEOCAP_PARAM_IN_CROP, &crop), HD_OK);
	memset(&f, 0, sizeof(f));
	f.dim.w = 640;
	f.dim.h = 360;
	f.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
	f.phy_addr[0] = 0x1d7a5a00;
	CHECK_EQ(hd_videocap_push_in_buf(cap[0], &f, 0), HD_OK);
	f.phy_addr[0] = 0;
	memset(&fk.recv_cap, 0, sizeof(fk.recv_cap));
	fk.recv_cap.status = 1;
	fk.recv_cap.addr_pa = 0x1d7a5a00;
	fk.recv_cap.timestamp = 23215;
	CHECK_EQ(hd_videocap_pull_out_buf(cap[0], &f, 1000), HD_OK);
	CHECK_EQ(fk.nr_trig_cap, 1);
	CHECK_EQ(fk.trig_cap.fd, 0x10000000);	/* the fake's fd: type << 24, minor 0 */
	CHECK_EQ(fk.trig_cap.out.addr_pa, 0x1d7a5a00);
	CHECK_EQ(fk.trig_cap.out.size, 0x54600);
	CHECK_EQ(fk.trig_cap.info.type, 0x10);
	CHECK_EQ(fk.trig_cap.info.w, 640);
	CHECK_EQ(fk.trig_cap.src_bg_w, 1280);
	CHECK_EQ(fk.trig_cap.src_bg_h, 720);
	CHECK_EQ(fk.trig_cap.frame_rate, 30);
	CHECK_EQ(fk.trig_cap.scale_enable, 1);
	CHECK_EQ(fk.trig_cap.src_crop.w, 640);
	CHECK_EQ(fk.trig_cap.src_crop.h, 720);
	CHECK_EQ(fk.trig_cap.dst_rect.w, 640);
	CHECK_EQ(fk.trig_cap.dst_rect.h, 360);
	CHECK_EQ(fk.trig_cap.dst_bg_w, 640);	/* the vendor library's 0 is refused by every capture */
	CHECK_EQ(fk.trig_cap.dst_bg_h, 360);
	CHECK_EQ(fk.trig_cap.info.pathid, cap[0]);	/* the buffer's owner when the frame names none */
	CHECK(fk.trig_cap.queue_handle != 0);
	CHECK_EQ(fk.recv_cap.wait_ms, 1000);
	CHECK_EQ(f.phy_addr[0], 0x1d7a5a00);
	CHECK_EQ(f.timestamp, 23215000);
	if (!KAPI_LP64) {
		/* the words as they came: the v2.132 trigger (216 bytes) or the v2.133 one (224) */
		unsigned int s = fake_build() == VPD_ABI_V2132 ? 0 : 4;

		CHECK_EQ(fk.raw_cmd, fake_build() == VPD_ABI_V2132 ? 0xc0d8550e : 0xc0e0550e);
		CHECK_EQ(*(uint32_t *)(fk.raw + 0x04 + 4), 0x1d7a5a00);	/* out.addr_pa */
		CHECK_EQ(*(uint32_t *)(fk.raw + 0x98 + s + 8), 640);	/* src_crop.w */
		CHECK_EQ(*(uint32_t *)(fk.raw + 0xc8 + s), 640);		/* dst_bg_w */
		CHECK_EQ(*(uint32_t *)(fk.raw + 0xd0 + s), fk.trig_cap.queue_handle);
	}
	/* a failed job, and no buffer at all */
	fk.recv_cap.status = -1;
	CHECK_EQ(hd_videocap_pull_out_buf(cap[0], &f, 1000), HD_ERR_FAIL);
	CHECK_EQ(hd_videocap_release_out_buf(cap[0], &f), HD_OK);
	memset(&f, 0, sizeof(f));
	CHECK_EQ(hd_videocap_pull_out_buf(cap[1], &f, 1000), HD_ERR_PARAM);
}

/* the entity record of type t in the last description (its offset), 0 if none */
static unsigned int find_ent(unsigned int t)
{
	unsigned int o = sizeof(vpd_graph_t), next;

	while (o && o + 8 + sizeof(vpd_entity_t) <= (unsigned int)fk.graph_len) {
		const vpd_entity_t *e = (const vpd_entity_t *)(fk.graph + o + 8);

		if (e->type == t)
			return o;
		memcpy(&next, fk.graph + o + 4, 4);
		o = next;
	}
	return 0;
}

/*
 * Deinterlacing (CTRL DI) on a YUV422 capture line: a di entity between
 * the capture and the vpe, the vendor library's words (u7-d-v1)
 */
static void test_di(void)
{
	HD_VIDEOPROC_CTRL ctrl;
	HD_VIDEOCAP_OUT o;
	const vpd_entity_t *ce, *de, *ve;
	const vpd_di_entity_t *dd;
	const vpd_vpe_entity_t *vd;
	const vpd_cap_entity_t *cd;
	unsigned int c, d, v;

	open_lv();
	CHECK_EQ(hd_videocap_get(cap[0], HD_VIDEOCAP_PARAM_OUT, &o), HD_OK);
	o.pxlfmt = HD_VIDEO_PXLFMT_YUV422_ONE;
	CHECK_EQ(hd_videocap_set(cap[0], HD_VIDEOCAP_PARAM_OUT, &o), HD_OK);
	memset(&ctrl, 0, sizeof(ctrl));
	ctrl.func = HD_VIDEOPROC_FUNC_DI;
	CHECK_EQ(hd_videoproc_set(proc[0], HD_VIDEOPROC_PARAM_CTRL, &ctrl), HD_OK);
	CHECK_EQ(hd_videocap_start(cap[0]), HD_OK);
	CHECK_EQ(hd_videoproc_start(proc[0]), HD_OK);
	CHECK_EQ(hd_videoout_start(out[0]), HD_OK);
	c = find_ent(VPD_CAP_ENTITY);
	d = find_ent(VPD_DI_ENTITY);
	v = find_ent(VPD_VPE_1_ENTITY);
	CHECK(c && d && v && c < d && d < v);
	if (!c || !d || !v)
		return;
	ce = (const vpd_entity_t *)(fk.graph + c + 8);
	de = (const vpd_entity_t *)(fk.graph + d + 8);
	ve = (const vpd_entity_t *)(fk.graph + v + 8);
	dd = (const vpd_di_entity_t *)(fk.graph + d + 8 + sizeof(vpd_entity_t));
	vd = (const vpd_vpe_entity_t *)(fk.graph + v + 8 + sizeof(vpd_entity_t));
	cd = (const vpd_cap_entity_t *)(fk.graph + c + 8 + sizeof(vpd_entity_t));
	CHECK_EQ(de->sn, 0x42000000);
	CHECK_EQ(de->feature, 0x2001);
	CHECK_EQ(de->group_id, 0xfe);
	CHECK_EQ(de->ap_bindfd, 0x20000101);
	CHECK(!strcmp(ce->pool[0].name, "disp0_cap_out_di_0x10000000"));
	CHECK(!strcmp(de->pool[0].name, "disp0_cap_out_0x10000000"));
	CHECK_EQ(de->pool[0].type, 6);
	CHECK_EQ(de->pool[0].width, 960);
	CHECK_EQ(de->pool[0].height, 528);
	CHECK_EQ(de->pool[0].max_counts, 4);
	CHECK_EQ(ce->pool[0].max_counts, 3);
	CHECK_EQ((unsigned)dd->attr_vch, 0xfefefefe);
	CHECK_EQ(dd->pch_count, 1);
	CHECK_EQ(dd->src_fmt, 0x20);
	CHECK_EQ(dd->src_dim.w, 960);
	CHECK_EQ(dd->src_dim.h, 528);
	CHECK_EQ(dd->dst_fmt, 0x10);
	CHECK_EQ(dd->dst_dim.h, 528);
	CHECK_EQ(dd->di_mode, 3);
	CHECK_EQ(dd->dn_mode, 3);
	/* the capture's picture in 16 x 16 steps; the vpe reads the di's */
	CHECK_EQ(cd->dst_rect.h, 528);
	CHECK_EQ(cd->ext_manual_v, 0);
	CHECK_EQ(vd->src_fmt, 0x10);
	CHECK_EQ(vd->src_bg_dim.h, 528);
	(void)ve;
	CHECK_EQ(hd_videoout_stop(out[0]), HD_OK);
	CHECK_EQ(hd_videoproc_stop(proc[0]), HD_OK);
	CHECK_EQ(hd_videocap_stop(cap[0]), HD_OK);
}

int main(void)
{
	int i;

	fk.caps = 4;
	fk.mem_state = 1;
	CHECK_EQ(hd_common_init(1), HD_OK);
	init_host();
	CHECK_EQ(hd_videocap_init(), HD_OK);
	CHECK_EQ(hd_videoproc_init(), HD_OK);
	CHECK_EQ(hd_videoout_init(), HD_OK);
	CHECK_EQ(hd_videoenc_init(), HD_OK);
	test_lv_rec();
	test_rec();
	test_params();
	test_user();
	for (i = 0; i < 4; i++) {
		hd_videocap_close(cap[i]);
		hd_videoproc_close(proc[i]);
		hd_videoout_close(out[i]);
	}
	test_di();
	for (i = 0; i < 4; i++) {
		CHECK_EQ(hd_videocap_close(cap[i]), HD_OK);
		hd_videoproc_close(proc[i]);
		hd_videoout_close(out[i]);
	}
	CHECK_EQ(hd_videocap_uninit(), HD_OK);
	hd_videoenc_uninit();
	hd_videoout_uninit();
	hd_videoproc_uninit();
	hd_common_uninit();
	printf("cap_test: ok (%d failures%s)\n", test_failures, KAPI_LP64 ? ", LP64" : "");
	return test_failures != 0;
}
