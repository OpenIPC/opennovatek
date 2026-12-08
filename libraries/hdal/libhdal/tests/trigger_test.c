// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Host test: user triggers (unbound push/pull/release on videodec,
 * videoproc, videoout), decoder STATUS, a crop change on a running line,
 * buffers pulled from a running line, start batching. The expected words
 * are what the vendor NA51103 library sent for the same calls (tools/
 * hdal-play -u, 640x360 H.264 into 4 windows of a 1920x1080 display),
 * except the handles the kernel gives out. They are checked by field (the
 * fields' offsets are pinned in kapi.h for both widths: on an LP64 host the
 * AArch64 v2.136 layouts), the scaler trigger also word for word against
 * the vendor's AArch32 one.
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
	const usr_trigger_decode_t *d = &fk.trig_dec;
	usr_recv_dec_t *r = &fk.recv_dec;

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
	CHECK_EQ(d->fd, 0x20000000);
	CHECK_EQ(d->in_bs.addr_pa, 0x19aeb000);
	CHECK_EQ(d->in_bs.size, 0x7c33);
	CHECK(!strcmp(d->in_bs.pool_name, "disp_dec_out"));
	CHECK_EQ(d->out.addr_pa, 0x19b40000);
	CHECK_EQ(d->out.size, 0x6b800);
	CHECK_EQ(d->info.type, 0x10);
	CHECK_EQ(d->info.w, 640);
	CHECK_EQ(d->info.h, 384);
	CHECK_EQ(d->info.src_fmt, 1);		/* H.264 */
	CHECK_EQ(d->info.timestamp, 0x2d2aa25);
	CHECK_EQ(d->info.sub_yuv_ratio, 2);
	CHECK_EQ(d->info.pathid, 0x23000101);
	CHECK_EQ(d->info.max_ref_num, 1);
	CHECK(d->queue_handle != 0);		/* the path's queue */
	CHECK_EQ(d->p_user_data, 0x19b40000);	/* blk */
	CHECK_EQ(f.reserved[0], 0x23000101);

	/* the result, as the vendor's kernel answered it */
	memset(r, 0, sizeof(*r));
	r->fd = 0x20000000;
	r->status = 1;
	r->w = 640;
	r->h = 360;
	r->bg_w = 640;
	r->bg_h = 384;
	r->buf_type = 0x10;
	r->addr_pa = 0x19b40000;
	r->p_user_data = 0x19b40000;
	r->timestamp = 0x2d2aa25;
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
	r->status = -2;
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
	const usr_trigger_vpe_t *v = &fk.trig_vpe;
	usr_recv_vpe_t *r = &fk.recv_vpe;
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
	if (!KAPI_LP64 && fake_build() == VPD_ABI_V2132) {
		/* the vendor's words as the kernel got them */
		CHECK_EQ(fk.raw_cmd, 0xc160550a);
		for (i = 0; i < 88; i++)
			if (i != 316 / 4)	/* the queue handle */
				CHECK_EQ(W(fk.raw, i * 4), want[i]);
	} else if (!KAPI_LP64) {
		/* v2.133: the same words with a zero after each buffer's size (words 5 and 21) */
		unsigned int j = 0;

		CHECK_EQ(fk.raw_cmd, 0xc168550a);
		for (i = 0; i < 90; i++) {
			if (i == 5 || i == 21) {
				CHECK_EQ(W(fk.raw, i * 4), 0);
				continue;
			}
			if (i != 324 / 4)
				CHECK_EQ(W(fk.raw, i * 4), want[j]);
			j++;
		}
	}
	CHECK_EQ(v->fd, 0x40000000);
	CHECK_EQ(v->in.addr_pa, 0x19b40000);
	CHECK_EQ(v->in.size, 0x54600);
	CHECK_EQ(v->out.addr_pa, 0x19bab800);
	CHECK_EQ(v->out.size, 0x2f7600);
	CHECK_EQ(v->in_info.type, 0x10);
	CHECK_EQ(v->in_info.w, 640);
	CHECK_EQ(v->in_info.h, 384);
	CHECK_EQ(v->in_info.pathid, 0x24000101);
	CHECK_EQ(v->out_info.type, 0x10);
	CHECK_EQ(v->out_info.w, 1920);
	CHECK_EQ(v->out_info.h, 1080);
	CHECK_EQ(v->src_rect.w, 640);
	CHECK_EQ(v->src_rect.h, 360);
	CHECK_EQ(v->dst_rect.w, 960);
	CHECK_EQ(v->dst_rect.h, 540);
	CHECK(v->queue_handle != 0);
	CHECK_EQ(v->p_user_data, 0x19bab800);
	CHECK_EQ(v->p_next, 0);
	CHECK_EQ(v->vpe_num, 1);
	CHECK_EQ(v->side_info_ofs, 0x5a000);
	CHECK_EQ(v->side_info_size, 0x5000);
	CHECK_EQ(v->tail, VPD_NULL);
	/* a bad input with no output frame: refused before a frame is taken from the pool */
	{
		HD_VIDEO_FRAME bad = in;
		int a = fk.nr_ms_alloc, t = fk.nr_trig_vpe;

		bad.phy_addr[0] = 0;
		CHECK_EQ(hd_videoproc_push_in_buf(proc, &bad, NULL, 1000), HD_ERR_PARAM);
		CHECK_EQ(fk.nr_ms_alloc, a);
		CHECK_EQ(fk.nr_trig_vpe, t);
	}

	memset(r, 0, sizeof(*r));
	r->fd = 0x40000000;
	r->addr_pa = 0x19bab800;
	r->status = 1;
	r->p_user_data = 0x19bab800;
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
	const usr_trigger_lcd_t *l = &fk.trig_lcd;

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
	CHECK_EQ(l->fd, 0x60000000);
	CHECK_EQ(l->in.addr_pa, 0x19bab800);
	CHECK_EQ(l->in.size, 0x2f7600);
	CHECK_EQ(l->info.type, 0x10);
	CHECK_EQ(l->info.w, 1920);
	CHECK_EQ(l->info.h, 1080);
	CHECK_EQ(l->info.pathid, 0x21000101);
	CHECK_EQ(l->lcd_ch, 0);
	CHECK_EQ(l->src_fps, 30);
	CHECK_EQ(l->src_fmt, 0x10);
	CHECK_EQ(l->src_w, 1920);
	CHECK_EQ(l->src_h, 1080);
	CHECK_EQ(l->bg_w, 1920);
	CHECK_EQ(l->bg_h, 1080);
	CHECK_EQ(l->feature, 1);
	CHECK_EQ(l->is_cb_put_queue, 0);
	CHECK(l->queue_handle != 0);
	CHECK_EQ(l->p_user_data, 0x7b);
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

	/* the scaler's next output on the running line */
	memset(&fk.vg_reply, 0, sizeof(fk.vg_reply));
	fk.vg_reply.buf.addr_pa = 0x1a000000;
	fk.vg_reply.info.type = 0x10;
	fk.vg_reply.info.w = 1920;
	fk.vg_reply.info.h = 1079;
	memset(&f, 0, sizeof(f));
	CHECK_EQ(hd_videoproc_pull_out_buf(proc, &f, 500), HD_OK);
	CHECK_EQ(fk.nr_vg_get, 1);
	CHECK_EQ(fk.vg_get.entity_type, 3);		/* vpe */
	CHECK_EQ(fk.vg_get.entity_fd, 0x40000000);
	CHECK_EQ(fk.vg_get.post_handling, 1);		/* its output */
	CHECK_EQ(fk.vg_get.timeout_ms, 500);
	CHECK_EQ(f.phy_addr[0], 0x1a000000);
	CHECK_EQ(f.dim.h, 1080);			/* aligned up */
	CHECK_EQ(f.pxlfmt, HD_VIDEO_PXLFMT_YUV420);
	CHECK_EQ(hd_videoproc_release_out_buf(proc, &f), HD_OK);
	CHECK_EQ(fk.nr_vg_rel, 1);
	CHECK_EQ(fk.vg_rel.entity_type, 3);
	CHECK_EQ(fk.vg_rel.buf.addr_pa, 0x1a000000);
	CHECK_EQ(fk.vg_get.bind_fd >> 24, 1);		/* line fd: group 1 */
	CHECK_EQ(hd_videoout_pull_out_buf(out, &f, 500), HD_OK);
	CHECK_EQ(fk.vg_get.entity_type, 7);		/* the display's input */
	CHECK_EQ(fk.vg_get.entity_fd, 0x60000000);
	CHECK_EQ(fk.vg_get.post_handling, 0);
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
	test_decode();
	test_vpe();
	test_lcd();
	test_bound();
	CHECK_EQ(hd_common_uninit(), HD_OK);
	printf("trigger_test: %s (%d failures, %s layouts)\n", test_failures ? "FAILED" : "ok", test_failures,
	       KAPI_LP64 ? "AArch64 v2.136" : fake_build() == VPD_ABI_V2132 ? "AArch32 v2.132" : "AArch32 v2.133");
	return test_failures != 0;
}
