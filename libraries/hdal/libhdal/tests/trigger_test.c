// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Host test: user triggers (unbound push/pull/release on videodec,
 * videoproc, videoout), decoder STATUS, a crop change on a running line,
 * buffers pulled from a running line, start batching. The expected words
 * are what the vendor NA51103 library sent for the same calls (tools/
 * hdal-play -u, 640x360 H.264 into 4 windows of a 1920x1080 display),
 * except the handles the kernel gives out.
 */
#include <string.h>
#include <unistd.h>

#include "fake_sys.h"
#include "hdal.h"
#include "kapi.h"

HD_RESULT hd_common_set_max_queue_pathid(UINT32 n);
HD_RESULT hd_common_set_start_wait(UINT32 ms);

static uint32_t W(const unsigned char *b, unsigned int off)
{
	uint32_t v;

	memcpy(&v, b + off, 4);
	return v;
}

static void put(unsigned char *b, unsigned int off, uint32_t v)
{
	memcpy(b + off, &v, 4);
}

static HD_PATH_ID dec, proc, out, ctrl;

static void open_paths(void)
{
	HD_VIDEODEC_PATH_CONFIG dc;
	HD_VIDEOPROC_OUT po;
	HD_VIDEOPROC_IN pi;
	HD_VIDEOPROC_CROP crop;

	CHECK_EQ(hd_common_init(1), HD_OK);
	CHECK_EQ(hd_videodec_init(), HD_OK);
	CHECK_EQ(hd_videoproc_init(), HD_OK);
	CHECK_EQ(hd_videoout_init(), HD_OK);
	CHECK_EQ(hd_videoout_open(0, (HD_OUT_ID)HD_VIDEOOUT_0_CTRL, &ctrl), HD_OK);
	CHECK_EQ(hd_videodec_open(HD_VIDEODEC_IN(0, 0), HD_VIDEODEC_OUT(0, 0), &dec), HD_OK);
	CHECK_EQ(hd_videoproc_open(HD_VIDEOPROC_IN(0, 0), HD_VIDEOPROC_OUT(0, 0), &proc), HD_OK);
	CHECK_EQ(hd_videoout_open(HD_VIDEOOUT_IN(0, 0), HD_VIDEOOUT_OUT(0, 0), &out), HD_OK);
	memset(&dc, 0, sizeof(dc));
	dc.max_mem.codec_type = HD_CODEC_TYPE_H264;
	dc.max_mem.dim.w = 640;
	dc.max_mem.dim.h = 384;
	dc.max_mem.frame_rate = 10;
	dc.max_mem.bs_counts = 8;
	dc.max_mem.max_ref_num = 1;
	dc.data_pool[0].mode = dc.data_pool[1].mode = HD_VIDEODEC_POOL_ENABLE;
	dc.data_pool[0].counts = dc.data_pool[1].counts = HD_VIDEODEC_SET_COUNT(3, 0);
	CHECK_EQ(hd_videodec_set(dec, HD_VIDEODEC_PARAM_PATH_CONFIG, &dc), HD_OK);
	memset(&po, 0, sizeof(po));
	po.rect.w = 960;
	po.rect.h = 540;
	po.bg.w = 1920;
	po.bg.h = 1080;
	po.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
	CHECK_EQ(hd_videoproc_set(proc, HD_VIDEOPROC_PARAM_OUT, &po), HD_OK);
	memset(&pi, 0, sizeof(pi));
	pi.dim.w = 640;
	pi.dim.h = 384;
	pi.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
	CHECK_EQ(hd_videoproc_set(proc, HD_VIDEOPROC_PARAM_IN, &pi), HD_OK);
	memset(&crop, 0, sizeof(crop));
	crop.mode = HD_CROP_ON;
	crop.win.coord.w = 640;
	crop.win.coord.h = 384;
	crop.win.rect.w = 640;
	crop.win.rect.h = 360;
	CHECK_EQ(hd_videoproc_set(proc, HD_VIDEOPROC_PARAM_IN_CROP, &crop), HD_OK);
}

static void test_sizes(void)
{
	HD_VIDEO_FRAME f;

	memset(&f, 0, sizeof(f));
	f.sign = MAKEFOURCC('2', '6', '4', 'D');
	f.dim.w = 640;
	f.dim.h = 384;
	CHECK_EQ(hd_common_mem_calc_buf_size(&f), 440320);	/* the vendor's 0x6b800 */
	f.sign = MAKEFOURCC('V', 'F', 'R', 'M');
	f.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
	f.dim.w = 1920;
	f.dim.h = 1080;
	CHECK_EQ(hd_common_mem_calc_buf_size(&f), 0x2f7600);
}

static void test_decode(void)
{
	HD_VIDEODEC_BS bs;
	HD_VIDEO_FRAME f;
	HD_VIDEODEC_STATUS st;
	const unsigned char *d = fk.trig_dec;

	memset(&bs, 0, sizeof(bs));
	bs.sign = MAKEFOURCC('V', 'S', 'T', 'M');
	bs.phy_addr = 0x19aeb000;
	bs.size = 0x7c33;
	bs.timestamp = 0x2d2aa25;
	memset(&f, 0, sizeof(f));
	f.sign = MAKEFOURCC('V', 'F', 'R', 'M');
	f.phy_addr[0] = 0x19b40000;
	f.dim.w = 640;
	f.dim.h = 384;
	/* the frame's sign has to name the path's codec */
	CHECK_EQ(hd_videodec_push_in_buf(dec, &bs, &f, 1000), HD_ERR_NG);
	f.sign = MAKEFOURCC('2', '6', '4', 'D');
	f.blk = 0x19b40000;
	CHECK_EQ(hd_videodec_push_in_buf(dec, &bs, &f, 1000), HD_OK);
	CHECK_EQ(fk.nr_trig_dec, 1);
	CHECK_EQ(W(d, 0), 0x20000000);
	CHECK_EQ(W(d, 8), 0x19aeb000);
	CHECK_EQ(W(d, 16), 0x7c33);
	CHECK(!strcmp((const char *)d + 32, "disp_dec_out"));
	CHECK_EQ(W(d, 68), 0x19b40000);
	CHECK_EQ(W(d, 76), 0x6b800);
	CHECK_EQ(W(d, 364), 0x10);
	CHECK_EQ(W(d, 368), 640);
	CHECK_EQ(W(d, 372), 384);
	CHECK_EQ(W(d, 388), 1);			/* H.264 */
	CHECK_EQ(W(d, 396), 0x2d2aa25);
	CHECK_EQ(W(d, 404), 2);			/* sub-yuv ratio */
	CHECK_EQ(W(d, 408), 0x23000101);	/* path id */
	CHECK_EQ(W(d, 416), 1);
	CHECK(W(d, 428) != 0);			/* the path's queue */
	CHECK_EQ(W(d, 432), 0x19b40000);	/* blk */
	CHECK_EQ(f.reserved[0], 0x23000101);

	/* the result, as the vendor's kernel answered it */
	memset(fk.recv_dec, 0, sizeof(fk.recv_dec));
	put(fk.recv_dec, 8, 0x20000000);
	put(fk.recv_dec, 12, 1);
	put(fk.recv_dec, 16, 640);
	put(fk.recv_dec, 20, 360);
	put(fk.recv_dec, 32, 640);
	put(fk.recv_dec, 36, 384);
	put(fk.recv_dec, 48, 0x10);
	put(fk.recv_dec, 56, 0x19b40000);
	put(fk.recv_dec, 72, 0x19b40000);
	put(fk.recv_dec, 76, 0x2d2aa25);
	memset(&f, 0, sizeof(f));
	CHECK_EQ(hd_videodec_pull_out_buf(dec, &f, 1000), HD_OK);
	CHECK_EQ(f.sign, MAKEFOURCC('2', '6', '4', 'D'));
	CHECK_EQ(f.dim.w, 640);
	CHECK_EQ(f.dim.h, 360);
	CHECK_EQ(f.reserved[0], 640);
	CHECK_EQ(f.reserved[1], 384);
	CHECK_EQ(f.pxlfmt, HD_VIDEO_PXLFMT_YUV420);
	CHECK_EQ(f.phy_addr[0], 0x19b40000);
	CHECK_EQ(f.phy_addr[1], 0x19b40000 + 640 * 384);
	CHECK_EQ(f.timestamp, 0x2d2aa25);
	CHECK_EQ(f.blk, 0x19b40000);
	put(fk.recv_dec, 12, -2);
	CHECK_EQ(hd_videodec_pull_out_buf(dec, &f, 1000), HD_ERR_FAIL);

	fk.status_left = 3;
	fk.status_done = 1;
	CHECK_EQ(hd_videodec_get(dec, HD_VIDEODEC_PARAM_STATUS, &st), HD_OK);
	CHECK_EQ(fk.nr_status, 1);
	CHECK_EQ(st.left_frames, 3);
	CHECK_EQ(st.done_frames, 1);
}

static void test_vpe(void)
{
	/* the vendor library's USR_PROC_TRIGGER_VPE for window 0 (queue and fd aside) */
	static const uint32_t want[88] = {
		0x40000000, 0, 0x19b40000, 0, 0x00054600, 0, 0, 0,
		0, 0, 0, 0, 0, 0, 0, 0,
		0, 0x19bab800, 0, 0x002f7600, 0, 0, 0, 0,
		0, 0, 0, 0, 0, 0, 0, 0x10,
		0x280, 0x180, 0, 0, 0, 0, 0, 0,
		0, 0, 0x24000101, 0, 0, 0, 0, 0x10,
		0x780, 0x438, 0, 0, 0, 0, 0, 0,
		0, 0, 0, 0, 0, 0, 0, 0,
		0, 0x280, 0x168, 0, 0, 0x3c0, 0x21c, 0,
		0, 0, 0, 0, 0, 0, 0, 0,
		0x19bab800, 0, 1, 0, 0, 0x5a000, 0x5000, 0xfefefefe,
	};
	HD_VIDEO_FRAME in, o;
	unsigned int i;

	memset(&in, 0, sizeof(in));
	in.sign = MAKEFOURCC('2', '6', '4', 'D');
	in.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
	in.dim.w = 640;
	in.dim.h = 360;
	in.phy_addr[0] = 0x19b40000;
	memset(&o, 0, sizeof(o));
	o.sign = MAKEFOURCC('V', 'F', 'R', 'M');
	o.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
	o.dim.w = 1920;
	o.dim.h = 1080;
	o.phy_addr[0] = 0x19bab800;
	o.blk = 0x19bab800;
	CHECK_EQ(hd_videoproc_push_in_buf(proc, &in, &o, 1000), HD_OK);
	CHECK_EQ(fk.nr_trig_vpe, 1);
	for (i = 0; i < 88; i++)
		if (i != 316 / 4)		/* the queue handle */
			CHECK_EQ(W(fk.trig_vpe, i * 4), want[i]);
	CHECK(W(fk.trig_vpe, 316) != 0);

	memset(fk.recv_vpe, 0, sizeof(fk.recv_vpe));
	put(fk.recv_vpe, 8, 0x40000000);
	put(fk.recv_vpe, 16, 0x19bab800);
	put(fk.recv_vpe, 20, 1);
	put(fk.recv_vpe, 24, 0x19bab800);
	memset(&o, 0, sizeof(o));
	CHECK_EQ(hd_videoproc_pull_out_buf(proc, &o, 1000), HD_OK);
	CHECK_EQ(o.phy_addr[0], 0x19bab800);
	CHECK_EQ(o.dim.w, 1920);
	CHECK_EQ(o.dim.h, 1080);
	CHECK_EQ(o.pxlfmt, HD_VIDEO_PXLFMT_YUV420);
	CHECK_EQ(o.blk, 0x19bab800);
	CHECK_EQ(hd_videoproc_release_out_buf(proc, &o), HD_OK);
	/* NA51103 has no extension outputs */
	CHECK_EQ(hd_videoproc_set(proc, HD_VIDEOPROC_PARAM_OUT_EX, &o), HD_ERR_NG);
}

static void test_lcd(void)
{
	HD_VIDEO_FRAME f;
	const unsigned char *l = fk.trig_lcd;

	memset(&f, 0, sizeof(f));
	f.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
	f.dim.w = 960;
	f.dim.h = 540;
	f.phy_addr[0] = 0x19bab800;
	/* not the display's input size */
	CHECK_EQ(hd_videoout_push_in_buf(out, &f, NULL, 1000), HD_ERR_NOT_SUPPORT);
	f.dim.w = 1920;
	f.dim.h = 1080;
	CHECK_EQ(hd_videoout_push_in_buf(out, &f, NULL, 1000), HD_OK);
	CHECK_EQ(fk.nr_trig_lcd, 1);
	CHECK_EQ(W(l, 0), 0x60000000);
	CHECK_EQ(W(l, 8), 0x19bab800);
	CHECK_EQ(W(l, 16), 0x2f7600);
	CHECK_EQ(W(l, 64), 0x10);
	CHECK_EQ(W(l, 68), 1920);
	CHECK_EQ(W(l, 72), 1080);
	CHECK_EQ(W(l, 108), 0x21000101);
	CHECK_EQ(W(l, 128), 0);
	CHECK_EQ(W(l, 132), 30);
	CHECK_EQ(W(l, 136), 0x10);
	CHECK_EQ(W(l, 144), 1920);
	CHECK_EQ(W(l, 148), 1080);
	CHECK_EQ(W(l, 152), 1920);
	CHECK_EQ(W(l, 156), 1080);
	CHECK_EQ(W(l, 172), 1);
	CHECK_EQ(W(l, 176), 0);
	CHECK(W(l, 180) != 0);
	CHECK_EQ(W(l, 184), 0x7b);
	/* unbound: nothing to pull */
	CHECK_EQ(hd_videoout_pull_out_buf(out, &f, 100), HD_ERR_NOT_SUPPORT);
}

/* a bound line: crop changes while running, pulled buffers, batched starts */
static void test_bound(void)
{
	HD_VIDEOOUT_WIN_ATTR w;
	HD_VIDEOPROC_CROP crop;
	HD_VIDEO_FRAME f;
	int sets;

	memset(&w, 0, sizeof(w));
	w.visible = 1;
	w.rect.w = 960;
	w.rect.h = 540;
	CHECK_EQ(hd_videoout_set(out, HD_VIDEOOUT_PARAM_IN_WIN_ATTR, &w), HD_OK);
	CHECK_EQ(hd_videodec_bind(HD_VIDEODEC_OUT(0, 0), HD_VIDEOPROC_IN(0, 0)), HD_OK);
	CHECK_EQ(hd_videoproc_bind(HD_VIDEOPROC_OUT(0, 0), HD_VIDEOOUT_IN(0, 0)), HD_OK);

	/* three single starts batched into one apply */
	CHECK_EQ(hd_common_set_max_queue_pathid(3), HD_OK);
	CHECK_EQ(hd_common_set_max_queue_pathid(0), HD_ERR_NOT_SUPPORT);
	sets = fk.nr_set_graph;
	CHECK_EQ(hd_videodec_start(dec), HD_OK);
	CHECK_EQ(hd_videoproc_start(proc), HD_OK);
	CHECK_EQ(fk.nr_set_graph, sets);	/* still queued */
	CHECK_EQ(hd_videoout_start(out), HD_OK);
	CHECK_EQ(fk.nr_set_graph, sets + 1);
	CHECK_EQ(hd_common_set_max_queue_pathid(1), HD_OK);

	/* a crop change while running: the vpe entity's new data, no new graph */
	memset(&crop, 0, sizeof(crop));
	crop.mode = HD_CROP_ON;
	crop.win.coord.w = 640;
	crop.win.coord.h = 384;
	crop.win.rect.w = 320;
	crop.win.rect.h = 360;
	sets = fk.nr_set_graph;
	CHECK_EQ(hd_videoproc_set(proc, HD_VIDEOPROC_PARAM_IN_CROP, &crop), HD_OK);
	CHECK_EQ(fk.nr_set_graph, sets);
	CHECK_EQ(fk.nr_update, 1);
	CHECK_EQ(W(fk.update, 0), 0x454e5459);		/* "ENTY" */
	CHECK_EQ(W(fk.update, 4), (uint32_t)sizeof(vpd_update_entity_t) + 268);
	CHECK_EQ(W(fk.update, 8), 0);			/* line index */
	CHECK_EQ(W(fk.update, 12), 1);			/* graph id */
	if (!KAPI_LP64) {
		CHECK_EQ(W(fk.update, 28), 1);
		CHECK_EQ(W(fk.update, 32), 3);		/* vpe entity */
		const unsigned char *data = fk.update + 0x238;

		CHECK_EQ(W(fk.update, 0x234), 0x238);
		CHECK_EQ(W(fk.update, 20), 0x40000000);	/* its em fd */
		CHECK_EQ(W(data, 0x24 + 8), 320);	/* crop_rect.w */
		CHECK_EQ(W(data, 0x24 + 12), 360);
		CHECK_EQ(W(data, 0x34), 640);		/* crop_bg_dim */
	}

	if (KAPI_LP64)
		goto stop;
	/* the scaler's next output on the running line */
	memset(fk.vg_reply, 0, sizeof(fk.vg_reply));
	put(fk.vg_reply, 16, 0x1a000000);		/* buffer pa */
	put(fk.vg_reply, 72, 0x10);			/* type */
	put(fk.vg_reply, 76, 1920);
	put(fk.vg_reply, 80, 1079);
	memset(&f, 0, sizeof(f));
	CHECK_EQ(hd_videoproc_pull_out_buf(proc, &f, 500), HD_OK);
	CHECK_EQ(fk.nr_vg_get, 1);
	CHECK_EQ(W(fk.vg_get, 4), 3);			/* vpe */
	CHECK_EQ(W(fk.vg_get, 8), 0x40000000);
	CHECK_EQ(W(fk.vg_get, 240), 1);			/* its output */
	CHECK_EQ(W(fk.vg_get, 244), 500);
	CHECK_EQ(f.phy_addr[0], 0x1a000000);
	CHECK_EQ(f.dim.h, 1080);			/* aligned up */
	CHECK_EQ(f.pxlfmt, HD_VIDEO_PXLFMT_YUV420);
	CHECK_EQ(hd_videoproc_release_out_buf(proc, &f), HD_OK);
	CHECK_EQ(fk.nr_vg_rel, 1);
	CHECK_EQ(W(fk.vg_rel, 4), 3);
	CHECK_EQ(W(fk.vg_rel, 16), 0x1a000000);
	CHECK_EQ(W(fk.vg_get, 0) >> 24, 1);		/* line fd: group 1 */
	CHECK_EQ(hd_videoout_pull_out_buf(out, &f, 500), HD_OK);
	CHECK_EQ(W(fk.vg_get, 4), 7);			/* the display's input */
	CHECK_EQ(W(fk.vg_get, 8), 0x60000000);
	CHECK_EQ(W(fk.vg_get, 240), 0);
stop:
	CHECK_EQ(hd_videodec_stop(dec), HD_OK);
	CHECK_EQ(hd_videoproc_stop(proc), HD_OK);
	CHECK_EQ(hd_videoout_stop(out), HD_OK);
	/* an unbound videoout input does not start (the vendor's -1) */
	CHECK_EQ(hd_videoproc_unbind(HD_VIDEOPROC_OUT(0, 0)), HD_OK);
	CHECK_EQ(hd_videoout_start(out), HD_ERR_NOT_SUPPORT);
}

int main(void)
{
	fk.mem_state = 1;	/* the pools exist: addresses are checked against the HDAL memory */
	test_sizes();
	open_paths();
	if (!KAPI_LP64) {	/* the trigger structures are known for AArch32 kernels only */
		test_decode();
		test_vpe();
		test_lcd();
	}
	test_bound();
	CHECK_EQ(hd_common_uninit(), HD_OK);
	printf("trigger_test: %s (%d failures)%s\n", test_failures ? "FAILED" : "ok", test_failures,
	       KAPI_LP64 ? " (LP64: triggers refused, layouts not checked)" : "");
	return test_failures != 0;
}
