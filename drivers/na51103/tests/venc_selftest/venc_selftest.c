// SPDX-License-Identifier: GPL-2.0
/*
 * venc_selftest.ko: on-target test of open_kdrv_venc through the kdrv API,
 * the way kflow_videoenc drives it.  For H.264 and then H.265 it opens a
 * channel, sets it up for a 320x240 NV12 gradient (H.264 with the driver's
 * own working memory, H.265 with a buffer of ours of VDOENC_GET_MEM_SIZE
 * bytes), queues FRAMES pictures at once, waits for their callbacks and
 * checks each result: status, bitstream length, start code at bs_offset,
 * the parameter sets (VPS) SPS PPS on the IDR, slice types, and that
 * VDOENC_SET_RESET_IFRAME makes the next picture an IDR (H.264 in slices
 * of 5 MB rows, H.265 of a CTB row); then a channel a codec with temporal
 * layers and a long-term reference of a moving source (run_svc), and one
 * with TMNR (run_tmnr), rotated ones (run_rotate) and ones with a
 * compressed (SCE) source (run_sce).  One
 * "venc_selftest: <check> PASS/FAIL" line each; insmod fails (-EINVAL) if
 * one does not hold.
 *
 * With dump_bs=1 (the default) the coded pictures also go to the log,
 * as "venc_selftest: bs ..." lines (see venc_bs_dump.h): venc_psnr.py
 * decodes them on the host with ffmpeg and checks them against the
 * source, which needs an engine that codes real pictures (qemu-bench with
 * x264 / x265).
 */
#include <linux/completion.h>
#include <linux/gfp.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <kwrap/cpu.h>
#include <kdrv_videoenc/kdrv_videoenc.h>
#include "../venc_bs_dump.h"

#define W		320
#define H		240
#define FRAMES		5
#define BS_SIZE		0x10000

static int failures, checks;
static int dump_bs = 1;
module_param(dump_bs, int, 0444);
MODULE_PARM_DESC(dump_bs, "log run_codec's bitstreams for venc_psnr.py (default 1)");

static void check(bool ok, const char *what, int a, int b)
{
	checks++;
	if (!ok)
		failures++;
	pr_info("venc_selftest: %s (%d, %d) %s\n", what, a, b, ok ? "PASS" : "FAIL");
}

struct st_buf {
	void *va;
	size_t size;
	u32 pa;
};

static int buf_alloc(struct st_buf *b, size_t size)
{
	b->size = PAGE_ALIGN(size);
	b->va = alloc_pages_exact(b->size, GFP_KERNEL | __GFP_ZERO);
	if (!b->va)
		return -ENOMEM;
	b->pa = virt_to_phys(b->va);
	return 0;
}

static void buf_free(struct st_buf *b)
{
	if (b->va)
		free_pages_exact(b->va, b->size);
	b->va = NULL;
}

static struct completion done;
static atomic_t ncb;
static KDRV_VDOENC_FRAME frames[FRAMES + 1];
static KDRV_VDOENC_FRAME svc_frames[12];

static INT32 st_callback(VOID *info, VOID *user)
{
	KDRV_VDOENC_FRAME *f = info;

	if (user != &f->result)
		pr_err("venc_selftest: callback arguments: %px %px\n", info, user);
	if (atomic_inc_return(&ncb) == (int)(uintptr_t)f->user_priv)
		complete(&done);
	return 0;
}

/* the NAL type at p (after its start code), -1 without one */
static int nal_type(const u8 *p, u32 len, int h265, u32 *hdr)
{
	u32 i = 0;

	if (len >= 4 && !p[0] && !p[1] && !p[2] && p[3] == 1)
		i = 4;
	else if (len >= 3 && !p[0] && !p[1] && p[2] == 1)
		i = 3;
	else
		return -1;
	*hdr = i;
	if (i >= len)
		return -1;
	return h265 ? (p[i] >> 1) & 0x3f : p[i] & 0x1f;
}

/* the source: a gradient, grey chroma */
static void fill_gradient(struct st_buf *src)
{
	u8 *y = src->va;
	int i;

	for (i = 0; i < W * H; i++)
		y[i] = (i % W) * 255 / W / 2 + (i / W) * 255 / H / 2;
	memset(y + W * H, 0x80, W * H / 2);
	vos_cpu_dcache_sync((VOS_ADDR)(uintptr_t)src->va, src->size, VOS_DMA_TO_DEVICE);
}

/*
 * Picture pic of a moving source: the gradient with a 32x32 box at
 * (16 + 8 pic, 64), so a picture coded against the wrong reference shows
 * (venc_psnr.py's "move").
 */
static void fill_move(u8 *y, int pic)
{
	int i, r;

	for (i = 0; i < W * H; i++)
		y[i] = (i % W) * 255 / W / 2 + (i / W) * 255 / H / 2;
	for (r = 64; r < 96; r++)
		memset(y + r * W + 16 + 8 * pic, 235, 32);
	memset(y + W * H, 0x80, W * H / 2);
}

static void run_codec(int h265)
{
	const char *name = h265 ? "H.265" : "H.264";
	struct st_buf src = { 0 }, bs = { 0 }, work = { 0 }, osg = { 0 };
	KDRV_VDOENC_CALLBACK_FUNC cb = { .callback = st_callback };
	KDRV_VDOENC_INIT init;
	KDRV_VDOENC_MEM_INFO mem;
	char what[96];
	int id, i, ret, sps = h265 ? 33 : 7, pps = h265 ? 34 : 8, t;
	u32 hdr;

	if (buf_alloc(&src, W * H * 3 / 2) || buf_alloc(&bs, (FRAMES + 1) * BS_SIZE) ||
	    buf_alloc(&osg, 64 * 16)) {
		check(false, "allocate buffers", 0, 0);
		goto out;
	}
	memset(osg.va, 0xff, 64 * 16);	/* opaque white */
	vos_cpu_dcache_sync((VOS_ADDR)(uintptr_t)osg.va, osg.size, VOS_DMA_TO_DEVICE);
	fill_gradient(&src);

	id = kdrv_videoenc_open(0, 0);
	snprintf(what, sizeof(what), "%s open", name);
	check(id >= 0, what, id, 0);
	if (id < 0)
		goto out;
	ret = kdrv_videoenc_trigger(id, &frames[0]);
	snprintf(what, sizeof(what), "%s trigger before set-up refused", name);
	check(ret < 0, what, ret, 0);

	memset(&init, 0, sizeof(init));
	init.codec_type = h265 ? VDOENC_TYPE_H265 : VDOENC_TYPE_H264;
	init.width = W;
	init.height = H;
	init.frame_rate = 30000;
	init.byte_rate = 64000;
	init.gop = 30;
	init.init_i_qp = 28;
	init.init_p_qp = 30;
	init.min_i_qp = init.min_p_qp = 10;
	init.max_i_qp = init.max_p_qp = 45;
	init.e_profile = KDRV_VDOENC_PROFILE_HIGH;
	init.e_entropy = KDRV_VDOENC_CABAC;
	init.bVUIEn = 1;
	init.colour_primaries = init.transfer_characteristics = init.matrix_coef = 2;
	init.video_format = 5;
	init.time_present_flag = 1;
	init.sao_en = 1;
	init.sao_luma_flag = init.sao_chroma_flag = 1;
	if (h265) {
		memset(&mem, 0, sizeof(mem));
		mem.width = W;
		mem.height = H;
		ret = kdrv_videoenc_get(id, VDOENC_GET_MEM_SIZE, &mem);
		snprintf(what, sizeof(what), "%s GET_MEM_SIZE", name);
		check(!ret && mem.size, what, ret, mem.size);
		if (buf_alloc(&work, mem.size))
			goto close;
		init.buf_addr = (UINT32)(uintptr_t)work.va;
		init.buf_size = mem.size;
	}
	ret = kdrv_videoenc_set(id, VDOENC_SET_CB_FUN, &cb);
	ret |= kdrv_videoenc_set(id, VDOENC_SET_INIT, &init);
	snprintf(what, sizeof(what), "%s SET_CB_FUN, SET_INIT", name);
	check(!ret, what, ret, 0);
	if (ret)
		goto close;

	/* an OSD window (ARGB1555 graphic) and a mask, as kflow forwards them */
	{
		KDRV_VDOENC_OSG_WIN w, g;
		KDRV_VDOENC_MASK_WIN m, mg;

		memset(&w, 0, sizeof(w));
		w.win_idx = 1;
		w.enable = 1;
		w.st_grap.type = 0;
		w.st_grap.width = 32;
		w.st_grap.height = 16;
		w.st_grap.line_offset = 64;
		w.st_grap.addr = osg.pa;
		w.st_disp.str_x = 16;
		w.st_disp.str_y = 16;
		w.st_disp.fg_alpha = 255;
		ret = kdrv_videoenc_set(id, VDOENC_SET_OSG_WIN, &w);
		memset(&g, 0, sizeof(g));
		g.win_idx = 1;
		ret |= kdrv_videoenc_get(id, VDOENC_GET_OSG_WIN, &g);
		snprintf(what, sizeof(what), "%s OSG window set and read back", name);
		check(!ret && !memcmp(&g, &w, sizeof(w)), what, ret, g.st_grap.width);
		w.win_idx = 2;
		w.st_grap.type = 1;
		ret = kdrv_videoenc_set(id, VDOENC_SET_OSG_WIN, &w);
		snprintf(what, sizeof(what), "%s OSG type 1 refused", name);
		check(ret < 0, what, ret, 0);

		memset(&m, 0, sizeof(m));
		m.mask_idx = 0;
		m.enable = 1;
		m.pal_sel = 2;
		m.st_pos[0].pos_x = 100;
		m.st_pos[0].pos_y = 100;
		m.st_pos[1].pos_x = 160;
		m.st_pos[1].pos_y = 100;
		m.st_pos[2].pos_x = 160;
		m.st_pos[2].pos_y = 140;
		m.st_pos[3].pos_x = 100;
		m.st_pos[3].pos_y = 140;
		ret = kdrv_videoenc_set(id, VDOENC_SET_MASK_WIN, &m);
		memset(&mg, 0, sizeof(mg));
		ret |= kdrv_videoenc_get(id, VDOENC_GET_MASK_WIN, &mg);
		snprintf(what, sizeof(what), "%s mask window set and read back", name);
		check(!ret && !memcmp(&mg, &m, sizeof(m)), what, ret, mg.st_pos[2].pos_x);
	}

	/* row-level rate control and AQ, as kflow sends them */
	{
		KDRV_VDOENC_ROW_RC r = { .enable = 1, .i_qp_range = 3, .i_qp_step = 1,
					 .p_qp_range = 5, .p_qp_step = 2, .min_i_qp = 10,
					 .max_i_qp = 45, .min_p_qp = 12, .max_p_qp = 46 }, rg;
		KDRV_VDOENC_AQ a, ag;
		int k;

		ret = kdrv_videoenc_set(id, VDOENC_SET_ROWRC, &r);
		memset(&rg, 0, sizeof(rg));
		ret |= kdrv_videoenc_get(id, VDOENC_GET_ROWRC, &rg);
		snprintf(what, sizeof(what), "%s row RC set and read back", name);
		check(!ret && !memcmp(&rg, &r, sizeof(r)), what, ret, rg.p_qp_range);
		memset(&a, 0, sizeof(a));
		a.enable = 1;
		a.i_str = 3;
		a.p_str = 9;		/* clamped to 8 */
		a.max_delta_qp = 6;
		a.min_delta_qp = -6;
		a.depth = 2;
		for (k = 0; k < 30; k++)
			a.thd_table[k] = k * 10 - 150;
		ret = kdrv_videoenc_set(id, VDOENC_SET_AQ, &a);
		ret |= kdrv_videoenc_get(id, VDOENC_GET_AQ, &ag);
		snprintf(what, sizeof(what), "%s AQ set and read back (P strength 8)", name);
		check(!ret && ag.p_str == 8 && ag.i_str == 3 && ag.thd_table[29] == 140,
		      what, ret, ag.p_str);
	}

	/* ROI and the QP map */
	{
		KDRV_VDOENC_ROI roi, rg;
		KDRV_VDOENC_USR_QP q;

		memset(&roi, 0, sizeof(roi));
		roi.st_roi[0].enable = 1;
		roi.st_roi[0].coord_X = 64;
		roi.st_roi[0].coord_Y = 32;
		roi.st_roi[0].width = 96;
		roi.st_roi[0].height = 64;
		roi.st_roi[0].qp = -4;
		ret = kdrv_videoenc_set(id, VDOENC_SET_ROI, &roi);
		ret |= kdrv_videoenc_get(id, VDOENC_GET_ROI, &rg);
		snprintf(what, sizeof(what), "%s ROI set and read back", name);
		check(!ret && !memcmp(&rg, &roi, sizeof(roi)), what, ret, rg.st_roi[0].qp);
		memset(&q, 0, sizeof(q));
		q.enable = 1;
		ret = kdrv_videoenc_set(id, VDOENC_SET_QPMAP, &q);
		snprintf(what, sizeof(what), "%s QP map without a buffer refused", name);
		check(ret < 0, what, ret, 0);
		q.enable = 0;
		kdrv_videoenc_set(id, VDOENC_SET_QPMAP, &q);
	}

	/* GDR: one CTB / MB row a picture, sweeps back to back */
	{
		KDRV_VDOENC_GDR g = { .enable = 1, .period = 0, .number = 1 }, gg;

		ret = kdrv_videoenc_set(id, VDOENC_SET_GDR, &g);
		ret |= kdrv_videoenc_get(id, VDOENC_GET_GDR, &gg);
		snprintf(what, sizeof(what), "%s GDR set and read back", name);
		check(!ret && gg.enable && gg.number == 1, what, ret, gg.number);
		g.number = 0;
		ret = kdrv_videoenc_set(id, VDOENC_SET_GDR, &g);
		snprintf(what, sizeof(what), "%s GDR of 0 rows refused", name);
		check(ret < 0, what, ret, 0);
	}

	/* H.264 in slices of 5 MB rows (3 a picture), H.265 of a CTB row (4) */
	{
		u32 rows = h265 ? 1 : 5;
		KDRV_VDOENC_SLICE_SPLIT sl = { .enable = 1, .slice_row_num = rows }, sg;

		ret = kdrv_videoenc_set(id, VDOENC_SET_SLICESPLIT, &sl);
		ret |= kdrv_videoenc_get(id, VDOENC_GET_SLICESPLIT, &sg);
		snprintf(what, sizeof(what), "%s slice split set and read back", name);
		check(!ret && sg.slice_row_num == rows, what, ret, sg.slice_row_num);
	}

	/* FRAMES pictures at once, then one more after RESET_IFRAME */
	atomic_set(&ncb, 0);
	init_completion(&done);
	memset(frames, 0, sizeof(frames));
	for (i = 0; i < FRAMES; i++) {
		KDRV_VDOENC_PARAM *p = &frames[i].param;

		frames[i].frame_id = i;
		frames[i].user_priv = (void *)(uintptr_t)FRAMES;
		p->y_addr = src.pa;
		p->c_addr = src.pa + W * H;
		p->y_line_offset = p->c_line_offset = W;
		p->bs_addr_pa = bs.pa + i * BS_SIZE;
		p->bs_size = BS_SIZE;
		ret = kdrv_videoenc_trigger(id, &frames[i]);
		if (ret)
			break;
	}
	snprintf(what, sizeof(what), "%s trigger %d pictures", name, FRAMES);
	check(!ret, what, ret, i);
	if (ret)
		goto close;
	ret = wait_for_completion_timeout(&done, msecs_to_jiffies(10000));
	snprintf(what, sizeof(what), "%s callbacks", name);
	check(ret > 0, what, atomic_read(&ncb), FRAMES);
	if (!ret)
		goto close;

	ret = kdrv_videoenc_set(id, VDOENC_SET_RESET_IFRAME, NULL);
	atomic_set(&ncb, 0);
	reinit_completion(&done);
	frames[FRAMES] = frames[FRAMES - 1];
	memset(&frames[FRAMES].result, 0, sizeof(frames[FRAMES].result));
	frames[FRAMES].frame_id = FRAMES;
	frames[FRAMES].user_priv = (void *)1;
	frames[FRAMES].param.bs_addr_pa = bs.pa + FRAMES * BS_SIZE;
	ret |= kdrv_videoenc_trigger(id, &frames[FRAMES]);
	if (!ret)
		ret = !wait_for_completion_timeout(&done, msecs_to_jiffies(5000));
	snprintf(what, sizeof(what), "%s RESET_IFRAME picture", name);
	check(!ret, what, ret, 0);

	vos_cpu_dcache_sync((VOS_ADDR)(uintptr_t)bs.va, bs.size, VOS_DMA_FROM_DEVICE);
	for (i = 0; i <= FRAMES; i++) {
		KDRV_VDOENC_RESULT *r = &frames[i].result;
		u8 *b = (u8 *)bs.va + i * BS_SIZE;
		bool idr = i == 0 || i == FRAMES;

		snprintf(what, sizeof(what), "%s picture %d status OK, length", name, i);
		check(r->status == KDRV_VDOENC_OK && r->bs_len > 0 &&
		      r->bs_len <= BS_SIZE, what, r->bs_len, r->frame_qp);
		if (r->status != KDRV_VDOENC_OK)
			continue;
		snprintf(what, sizeof(what), "%s picture %d %s slice", name, i,
			 idr ? "I" : "P");
		check(r->slice_type == (idr ? KDRV_VODENC_I_SLICE : KDRV_VODENC_P_SLICE),
		      what, r->slice_type, idr ? KDRV_VODENC_I_SLICE : KDRV_VODENC_P_SLICE);
		t = r->bs_offset >= 0 && r->bs_offset < r->bs_len ?
		    nal_type(b + r->bs_offset, r->bs_len - r->bs_offset, h265, &hdr) : -1;
		snprintf(what, sizeof(what), "%s picture %d start code at bs_offset, NAL type", name, i);
		check(t >= 0, what, r->bs_offset, t);
		if (!idr) {
			snprintf(what, sizeof(what), "%s picture %d no parameter sets", name, i);
			check(r->sps_offset < 0 && r->pps_offset < 0 && r->bs_offset == 0,
			      what, r->sps_offset, r->bs_offset);
			continue;
		}
		t = r->sps_offset >= 0 ? nal_type(b + r->sps_offset,
						  r->bs_len - r->sps_offset, h265, &hdr) : -1;
		snprintf(what, sizeof(what), "%s picture %d SPS at sps_offset", name, i);
		check(t == sps, what, r->sps_offset, t);
		t = r->pps_offset >= 0 ? nal_type(b + r->pps_offset,
						  r->bs_len - r->pps_offset, h265, &hdr) : -1;
		snprintf(what, sizeof(what), "%s picture %d PPS at pps_offset", name, i);
		check(t == pps, what, r->pps_offset, t);
		if (h265) {
			t = r->vps_offset >= 0 ? nal_type(b + r->vps_offset,
							  r->bs_len, 1, &hdr) : -1;
			snprintf(what, sizeof(what), "%s picture %d VPS at vps_offset", name, i);
			check(t == 32, what, r->vps_offset, t);
		}
		pr_info("venc_selftest: %s picture %d: %u bytes, qp %u, starts %*ph\n",
			name, i, r->bs_len, r->frame_qp, 16, b);
	}
	/*
	 * The stream in coding order: pictures 0..FRAMES, all of the
	 * gradient; the OSD window and the mask cover (16, 16) 32x16 and
	 * (100, 100)..(160, 140), which venc_psnr.py leaves out.
	 */
	for (i = 0; dump_bs && i <= FRAMES; i++) {
		KDRV_VDOENC_RESULT *r = &frames[i].result;

		if (r->status == KDRV_VDOENC_OK && r->bs_len <= BS_SIZE)
			venc_bs_dump("venc_selftest", h265 ? "codec265" : "codec264",
				     h265, "grad", W, H, i, (u8 *)bs.va + i * BS_SIZE,
				     r->bs_len);
	}
close:
	ret = kdrv_videoenc_close(id);
	snprintf(what, sizeof(what), "%s close", name);
	check(!ret, what, ret, 0);
out:
	buf_free(&osg);
	buf_free(&work);
	buf_free(&bs);
	buf_free(&src);
}

/*
 * Temporal layers and a long-term reference: H.264 with two layers and
 * key P pictures every 4 (refreshing the long-term picture), H.265 with
 * three layers and key P pictures every 4 referring to the IDR.  Checks
 * each result's slice type (key P every 4) and SVC layer.
 */
#define SVC_FRAMES	12

static void run_svc(int h265)
{
	const char *name = h265 ? "H.265" : "H.264";
	struct st_buf src = { 0 }, bs = { 0 };
	KDRV_VDOENC_CALLBACK_FUNC cb = { .callback = st_callback };
	KDRV_VDOENC_INIT init;
	KDRV_VDOENC_MEM_INFO mem, mem0;
	char what[112];
	int id, i, ret = 0, t, bad = 0;
	u32 svc = h265 ? 2 : 1, hdr;

	memset(&mem0, 0, sizeof(mem0));
	mem0.width = W;
	mem0.height = H;
	mem = mem0;
	mem.svc_layer = svc;
	mem.ltr_interval = 4;
	ret = kdrv_videoenc_get(0, VDOENC_GET_MEM_SIZE, &mem0);
	ret |= kdrv_videoenc_get(0, VDOENC_GET_MEM_SIZE, &mem);
	snprintf(what, sizeof(what), "%s SVC %u + long-term: GET_MEM_SIZE grows", name, svc);
	check(!ret && mem.size > mem0.size, what, mem0.size, mem.size);

	if (buf_alloc(&src, SVC_FRAMES * W * H * 3 / 2) ||
	    buf_alloc(&bs, SVC_FRAMES * BS_SIZE)) {
		check(false, "SVC: allocate buffers", 0, 0);
		goto out;
	}
	for (i = 0; i < SVC_FRAMES; i++)
		fill_move((u8 *)src.va + i * W * H * 3 / 2, i);
	vos_cpu_dcache_sync((VOS_ADDR)(uintptr_t)src.va, src.size, VOS_DMA_TO_DEVICE);
	id = kdrv_videoenc_open(0, 0);
	if (id < 0) {
		check(false, "SVC: open", id, 0);
		goto out;
	}
	memset(&init, 0, sizeof(init));
	init.codec_type = h265 ? VDOENC_TYPE_H265 : VDOENC_TYPE_H264;
	init.width = W;
	init.height = H;
	init.frame_rate = 30000;
	init.byte_rate = 64000;
	init.gop = 30;
	init.init_i_qp = 28;
	init.init_p_qp = 30;
	init.min_i_qp = init.min_p_qp = 10;
	init.max_i_qp = init.max_p_qp = 45;
	init.e_profile = KDRV_VDOENC_PROFILE_HIGH;
	init.e_entropy = KDRV_VDOENC_CABAC;
	init.e_svc = svc;
	init.ltr_interval = 4;
	init.ltr_pre_ref = !h265;
	ret = kdrv_videoenc_set(id, VDOENC_SET_CB_FUN, &cb);
	ret |= kdrv_videoenc_set(id, VDOENC_SET_INIT, &init);
	snprintf(what, sizeof(what), "%s SVC %u + long-term 4 (pre ref %u) set-up", name,
		 svc, init.ltr_pre_ref);
	check(!ret, what, ret, 0);
	if (ret)
		goto close;
	atomic_set(&ncb, 0);
	init_completion(&done);
	for (i = 0; i < SVC_FRAMES && !ret; i++) {
		KDRV_VDOENC_FRAME *f = &svc_frames[i];
		KDRV_VDOENC_PARAM *p = &f->param;

		memset(f, 0, sizeof(*f));
		f->frame_id = i;
		f->user_priv = (void *)(uintptr_t)SVC_FRAMES;
		p->y_addr = src.pa + i * W * H * 3 / 2;
		p->c_addr = p->y_addr + W * H;
		p->y_line_offset = p->c_line_offset = W;
		p->bs_addr_pa = bs.pa + i * BS_SIZE;
		p->bs_size = BS_SIZE;
		ret = kdrv_videoenc_trigger(id, f);
	}
	if (!ret)
		ret = !wait_for_completion_timeout(&done, msecs_to_jiffies(10000));
	snprintf(what, sizeof(what), "%s SVC: %d pictures coded", name, SVC_FRAMES);
	check(!ret, what, ret, atomic_read(&ncb));
	if (ret)
		goto close;
	vos_cpu_dcache_sync((VOS_ADDR)(uintptr_t)bs.va, bs.size, VOS_DMA_FROM_DEVICE);
	for (i = 0; i < SVC_FRAMES; i++) {
		KDRV_VDOENC_RESULT *r = &svc_frames[i].result;
		u8 *b = (u8 *)bs.va + i * BS_SIZE;
		u32 want_type = !i ? KDRV_VODENC_I_SLICE : i % 4 ? KDRV_VODENC_P_SLICE :
				KDRV_VODENC_KP_SLICE;
		/* layers counted from the top: H.264 odd pictures are the top
		 * layer (0); H.265 odd 0, POC 2 mod 4 1, key pictures svc */
		u32 want_layer = !i || !(i % 4) ? svc : h265 ? (i & 1 ? 0 : 1) : (i & 1 ? 0 : 1);

		if (r->status != KDRV_VDOENC_OK || r->slice_type != want_type ||
		    r->svc_layer != want_layer) {
			pr_info("venc_selftest: %s SVC picture %d: status %u type %u (want %u) layer %u (want %u)\n",
				name, i, r->status, r->slice_type, want_type, r->svc_layer,
				want_layer);
			bad++;
			continue;
		}
		/* the slice headers are checked on the host
		 * (tests/kdrv_venc_test.c); the pictures, coded against the
		 * references they name, by venc_psnr.py from dump_bs */
		t = nal_type(b + r->bs_offset, r->bs_len - r->bs_offset, h265, &hdr);
		if (t < 0)
			bad++;
	}
	snprintf(what, sizeof(what), "%s SVC: slice types (key P every 4), layers", name);
	check(!bad, what, bad, SVC_FRAMES);
	for (i = 0; dump_bs && !bad && i < SVC_FRAMES; i++)
		if (svc_frames[i].result.bs_len <= BS_SIZE)
			venc_bs_dump("venc_selftest", h265 ? "svc265" : "svc264", h265, "move",
				     W, H, i, (u8 *)bs.va + i * BS_SIZE,
				     svc_frames[i].result.bs_len);
close:
	ret = kdrv_videoenc_close(id);
	snprintf(what, sizeof(what), "%s SVC close", name);
	check(!ret, what, ret, 0);
out:
	buf_free(&bs);
	buf_free(&src);
}

/*
 * TMNR: the vendor's defaults read back, a parameter set and read back,
 * GET_TMNR_MEM_SIZE, pictures coded with it on (the qemu model does not
 * filter: this checks the driver side and that the engine finishes).
 */
/* the vendor's TMNR defaults: NA51103's; another chip's through ccflags */
#ifndef VENC_ST_TMNR_Y3D
#define VENC_ST_TMNR_Y3D	8
#define VENC_ST_TMNR_C2D	20
#define VENC_ST_TMNR_YBASE	256
#endif

static void run_tmnr(void)
{
	struct st_buf src = { 0 }, bs = { 0 };
	KDRV_VDOENC_CALLBACK_FUNC cb = { .callback = st_callback };
	KDRV_VDOENC_INIT init;
	KDRV_VDOENC_TMNR_MEM_INFO mi;
	static KDRV_VODENC_TMNR_PARAM tp, tg;
	UINT32 en = 1, eg = 0;
	int id, i, ret = 0, bad = 0;

	memset(&mi, 0, sizeof(mi));
	mi.width = W;
	mi.height = H;
	ret = kdrv_videoenc_get(0, VDOENC_GET_TMNR_MEM_SIZE, &mi);
	check(!ret && mi.size >= W * H * 3 / 2, "TMNR GET_TMNR_MEM_SIZE", ret, mi.size);
	if (buf_alloc(&src, W * H * 3 / 2) || buf_alloc(&bs, 3 * BS_SIZE)) {
		check(false, "TMNR: allocate buffers", 0, 0);
		goto out;
	}
	id = kdrv_videoenc_open(0, 0);
	if (id < 0) {
		check(false, "TMNR: open", id, 0);
		goto out;
	}
	memset(&init, 0, sizeof(init));
	init.codec_type = VDOENC_TYPE_H264;
	init.width = W;
	init.height = H;
	init.gop = 30;
	init.init_i_qp = init.init_p_qp = 30;
	init.max_i_qp = init.max_p_qp = 51;
	init.e_profile = KDRV_VDOENC_PROFILE_MAIN;
	ret = kdrv_videoenc_set(id, VDOENC_SET_CB_FUN, &cb);
	ret |= kdrv_videoenc_set(id, VDOENC_SET_INIT, &init);
	ret |= kdrv_videoenc_get(id, VDOENC_GET_TMNR_PARAM, &tp);
	check(!ret && tp.luma_dn_en == 1 && tp.nr_str_y_3d == VENC_ST_TMNR_Y3D &&
	      tp.nr_str_c_2d == VENC_ST_TMNR_C2D && tp.y_base[0] == VENC_ST_TMNR_YBASE && tp.lut_y_3d_2_th[0] == 40 && tp.ref_cmpr_en == 1,
	      "TMNR vendor defaults read back", ret, tp.nr_str_y_3d);
	tp.nr_str_y_3d = 10;
	tp.y_std[7] = 99;
	tp.dithering_enable = 1;
	ret = kdrv_videoenc_set(id, VDOENC_SET_TMNR_PARAM, &tp);
	ret |= kdrv_videoenc_set(id, VDOENC_SET_TMNR_EN, &en);
	ret |= kdrv_videoenc_get(id, VDOENC_GET_TMNR_PARAM, &tg);
	ret |= kdrv_videoenc_get(id, VDOENC_GET_TMNR_EN, &eg);
	check(!ret && eg == 1 && !memcmp(&tp, &tg, sizeof(tp)),
	      "TMNR parameters and enable set and read back", ret, tg.nr_str_y_3d);
	atomic_set(&ncb, 0);
	init_completion(&done);
	for (i = 0; i < 3 && !ret; i++) {
		KDRV_VDOENC_FRAME *f = &svc_frames[i];

		memset(f, 0, sizeof(*f));
		f->user_priv = (void *)3;
		f->param.y_addr = src.pa;
		f->param.c_addr = src.pa + W * H;
		f->param.y_line_offset = f->param.c_line_offset = W;
		f->param.bs_addr_pa = bs.pa + i * BS_SIZE;
		f->param.bs_size = BS_SIZE;
		ret = kdrv_videoenc_trigger(id, f);
	}
	if (!ret)
		ret = !wait_for_completion_timeout(&done, msecs_to_jiffies(5000));
	for (i = 0; !ret && i < 3; i++)
		bad += svc_frames[i].result.status != KDRV_VDOENC_OK;
	check(!ret && !bad, "TMNR on: 3 pictures coded", ret, bad);
	en = 0;
	ret = kdrv_videoenc_set(id, VDOENC_SET_TMNR_EN, &en);
	ret |= kdrv_videoenc_close(id);
	check(!ret, "TMNR off, close", ret, 0);
out:
	buf_free(&bs);
	buf_free(&src);
}

/*
 * Rotation: H.264 counter-clockwise with driver memory, H.265 clockwise
 * in a caller buffer of VDOENC_GET_MEM_SIZE bytes (the query has no
 * rotation); three pictures each of the gradient, the IDR's SPS where the
 * result says; with dump_bs the pictures (H x W) for venc_psnr.py.
 */
static void run_rotate(int h265)
{
	const char *name = h265 ? "H.265" : "H.264";
	struct st_buf src = { 0 }, bs = { 0 }, work = { 0 };
	KDRV_VDOENC_CALLBACK_FUNC cb = { .callback = st_callback };
	KDRV_VDOENC_INIT init;
	KDRV_VDOENC_MEM_INFO mem;
	char what[96];
	int id, i, ret = 0, bad = 0, t;
	u32 hdr;

	if (buf_alloc(&src, W * H * 3 / 2) || buf_alloc(&bs, 3 * BS_SIZE)) {
		check(false, "rotation: allocate buffers", 0, 0);
		goto out;
	}
	fill_gradient(&src);
	id = kdrv_videoenc_open(0, 0);
	if (id < 0) {
		check(false, "rotation: open", id, 0);
		goto out;
	}
	memset(&init, 0, sizeof(init));
	init.codec_type = h265 ? VDOENC_TYPE_H265 : VDOENC_TYPE_H264;
	init.width = W;
	init.height = H;
	init.gop = 30;
	init.init_i_qp = init.init_p_qp = 30;
	init.max_i_qp = init.max_p_qp = 51;
	init.e_profile = KDRV_VDOENC_PROFILE_MAIN;
	init.rotate = h265 ? 2 : 1;
	if (h265) {
		memset(&mem, 0, sizeof(mem));
		mem.width = W;
		mem.height = H;
		ret = kdrv_videoenc_get(id, VDOENC_GET_MEM_SIZE, &mem);
		if (ret || buf_alloc(&work, mem.size))
			goto close;
		init.buf_addr = (UINT32)(uintptr_t)work.va;
		init.buf_size = mem.size;
	}
	ret = kdrv_videoenc_set(id, VDOENC_SET_CB_FUN, &cb);
	ret |= kdrv_videoenc_set(id, VDOENC_SET_INIT, &init);
	snprintf(what, sizeof(what), "%s rotation %u set-up", name, init.rotate);
	check(!ret, what, ret, 0);
	if (ret)
		goto close;
	atomic_set(&ncb, 0);
	init_completion(&done);
	for (i = 0; i < 3 && !ret; i++) {
		KDRV_VDOENC_FRAME *f = &svc_frames[i];

		memset(f, 0, sizeof(*f));
		f->user_priv = (void *)3;
		f->param.y_addr = src.pa;
		f->param.c_addr = src.pa + W * H;
		f->param.y_line_offset = f->param.c_line_offset = W;
		f->param.bs_addr_pa = bs.pa + i * BS_SIZE;
		f->param.bs_size = BS_SIZE;
		ret = kdrv_videoenc_trigger(id, f);
	}
	if (!ret)
		ret = !wait_for_completion_timeout(&done, msecs_to_jiffies(5000));
	vos_cpu_dcache_sync((VOS_ADDR)(uintptr_t)bs.va, bs.size, VOS_DMA_FROM_DEVICE);
	for (i = 0; !ret && i < 3; i++)
		bad += svc_frames[i].result.status != KDRV_VDOENC_OK;
	t = !ret && !bad ? nal_type((u8 *)bs.va + svc_frames[0].result.sps_offset,
				    svc_frames[0].result.bs_len, h265, &hdr) : -1;
	snprintf(what, sizeof(what), "%s rotation: 3 pictures, SPS", name);
	check(!ret && !bad && t == (h265 ? 33 : 7), what, bad, t);
	for (i = 0; dump_bs && !ret && !bad && i < 3; i++)
		if (svc_frames[i].result.bs_len <= BS_SIZE)
			venc_bs_dump("venc_selftest", h265 ? "rotate265" : "rotate264", h265,
				     h265 ? "grad_cw" : "grad_ccw", H, W, i,
				     (u8 *)bs.va + i * BS_SIZE, svc_frames[i].result.bs_len);
close:
	ret = kdrv_videoenc_close(id);
	snprintf(what, sizeof(what), "%s rotation close", name);
	check(!ret, what, ret, 0);
out:
	buf_free(&work);
	buf_free(&bs);
	buf_free(&src);
}

/*
 * The gradient as qemu-bench takes an SCE source. NA51068 (nt98323): its
 * nvt-sce.h stand-in, what its capture writes for an SCE output -- each
 * W-pixel line kept resampled (nearest) in ((W + 31) & ~31) * 3 / 4 bytes
 * at line offset lofs, the CbCr lines lofs * H on. NA51103: the plain
 * picture (lines of 4/3 the line offset, the chroma as many lines down).
 */
static void fill_gradient_sce(struct st_buf *src, u32 lofs)
{
#ifdef CHIP_NA51068
	u32 n = ((W + 31) & ~31) * 3 / 4, i, r;
	u8 *p = src->va;

	memset(p, 0x80, src->size);
	for (r = 0; r < H; r++)
		for (i = 0; i < n; i++)
			p[r * lofs + i] = (i * W / n) * 255 / W / 2 + r * 255 / H / 2;
	vos_cpu_dcache_sync((VOS_ADDR)(uintptr_t)src->va, src->size, VOS_DMA_TO_DEVICE);
#else
	(void)lofs;
	fill_gradient(src);
#endif
}

/*
 * A compressed (SCE) source, as kflow_videoenc passes HDAL's YUV420 SCE
 * buffers: src_cmps_en, line offsets of 3/4 of the width (240 for 320),
 * the chroma 240 such lines down.  The buffer holds the gradient as
 * qemu-bench reads an SCE source (fill_gradient_sce), so with dump_bs the
 * pictures decode to the gradient (venc_psnr.py); on hardware the engine
 * would decompress nonsense and only the completion checks mean
 * something.  A plain line offset of 240 is refused.
 */
static void run_sce(int h265)
{
	const char *name = h265 ? "H.265" : "H.264";
	struct st_buf src = { 0 }, bs = { 0 };
	KDRV_VDOENC_CALLBACK_FUNC cb = { .callback = st_callback };
	KDRV_VDOENC_INIT init;
	char what[96];
	int id, i, ret = 0, bad = 0, t;
	u32 hdr, lofs = W * 3 / 4;

	if (buf_alloc(&src, W * H * 3 / 2) || buf_alloc(&bs, 3 * BS_SIZE)) {
		check(false, "SCE: allocate buffers", 0, 0);
		goto out;
	}
	fill_gradient_sce(&src, lofs);
	id = kdrv_videoenc_open(0, 0);
	if (id < 0) {
		check(false, "SCE: open", id, 0);
		goto out;
	}
	memset(&init, 0, sizeof(init));
	init.codec_type = h265 ? VDOENC_TYPE_H265 : VDOENC_TYPE_H264;
	init.width = W;
	init.height = H;
	init.gop = 30;
	init.init_i_qp = init.init_p_qp = 30;
	init.max_i_qp = init.max_p_qp = 51;
	init.e_profile = KDRV_VDOENC_PROFILE_MAIN;
	ret = kdrv_videoenc_set(id, VDOENC_SET_CB_FUN, &cb);
	ret |= kdrv_videoenc_set(id, VDOENC_SET_INIT, &init);
	snprintf(what, sizeof(what), "%s SCE source set-up", name);
	check(!ret, what, ret, 0);
	if (ret)
		goto close;
	memset(&svc_frames[0], 0, sizeof(svc_frames[0]));
	svc_frames[0].param.y_addr = src.pa;
	svc_frames[0].param.c_addr = src.pa + lofs * H;
	svc_frames[0].param.y_line_offset = svc_frames[0].param.c_line_offset = lofs;
	svc_frames[0].param.bs_addr_pa = bs.pa;
	svc_frames[0].param.bs_size = BS_SIZE;
	ret = kdrv_videoenc_trigger(id, &svc_frames[0]);
	snprintf(what, sizeof(what), "%s line offset %u without SCE refused", name, lofs);
	check(ret < 0, what, ret, 0);
	ret = 0;
	atomic_set(&ncb, 0);
	init_completion(&done);
	for (i = 0; i < 3 && !ret; i++) {
		KDRV_VDOENC_FRAME *f = &svc_frames[i];

		memset(f, 0, sizeof(*f));
		f->user_priv = (void *)3;
		f->param.y_addr = src.pa;
		f->param.c_addr = src.pa + lofs * H;
		f->param.y_line_offset = f->param.c_line_offset = lofs;
		f->param.src_cmps_en = 1;
		f->param.bs_addr_pa = bs.pa + i * BS_SIZE;
		f->param.bs_size = BS_SIZE;
		ret = kdrv_videoenc_trigger(id, f);
	}
	if (!ret)
		ret = !wait_for_completion_timeout(&done, msecs_to_jiffies(5000));
	vos_cpu_dcache_sync((VOS_ADDR)(uintptr_t)bs.va, bs.size, VOS_DMA_FROM_DEVICE);
	for (i = 0; !ret && i < 3; i++)
		bad += svc_frames[i].result.status != KDRV_VDOENC_OK;
	t = !ret && !bad ? nal_type((u8 *)bs.va + svc_frames[0].result.sps_offset,
				    svc_frames[0].result.bs_len, h265, &hdr) : -1;
	snprintf(what, sizeof(what), "%s SCE source: 3 pictures, SPS", name);
	check(!ret && !bad && t == (h265 ? 33 : 7), what, bad, t);
	for (i = 0; dump_bs && !ret && !bad && i < 3; i++)
		if (svc_frames[i].result.bs_len <= BS_SIZE)
			venc_bs_dump("venc_selftest", h265 ? "sce265" : "sce264", h265,
				     "grad", W, H, i, (u8 *)bs.va + i * BS_SIZE,
				     svc_frames[i].result.bs_len);
close:
	ret = kdrv_videoenc_close(id);
	snprintf(what, sizeof(what), "%s SCE close", name);
	check(!ret, what, ret, 0);
out:
	buf_free(&bs);
	buf_free(&src);
}

/* close with pictures queued: each comes back (coded or failed) before close returns */
static void run_close(void)
{
	struct st_buf src = { 0 }, bs = { 0 };
	KDRV_VDOENC_CALLBACK_FUNC cb = { .callback = st_callback };
	KDRV_VDOENC_INIT init;
	int id, i, ret = 0;

	if (buf_alloc(&src, W * H * 3 / 2) || buf_alloc(&bs, FRAMES * BS_SIZE)) {
		check(false, "close: allocate buffers", 0, 0);
		goto out;
	}
	id = kdrv_videoenc_open(0, 0);
	if (id < 0) {
		check(false, "close: open", id, 0);
		goto out;
	}
	memset(&init, 0, sizeof(init));
	init.codec_type = VDOENC_TYPE_H264;
	init.width = W;
	init.height = H;
	init.gop = 10;
	init.init_i_qp = init.init_p_qp = 30;
	init.max_i_qp = init.max_p_qp = 51;
	init.e_profile = KDRV_VDOENC_PROFILE_MAIN;
	ret |= kdrv_videoenc_set(id, VDOENC_SET_CB_FUN, &cb);
	ret |= kdrv_videoenc_set(id, VDOENC_SET_INIT, &init);
	atomic_set(&ncb, 0);
	init_completion(&done);
	memset(frames, 0, sizeof(frames));
	for (i = 0; !ret && i < FRAMES; i++) {
		KDRV_VDOENC_PARAM *p = &frames[i].param;

		frames[i].user_priv = (void *)(uintptr_t)FRAMES;
		p->y_addr = src.pa;
		p->c_addr = src.pa + W * H;
		p->y_line_offset = p->c_line_offset = W;
		p->bs_addr_pa = bs.pa + i * BS_SIZE;
		p->bs_size = BS_SIZE;
		ret |= kdrv_videoenc_trigger(id, &frames[i]);
	}
	ret |= kdrv_videoenc_close(id);
	check(!ret && atomic_read(&ncb) == FRAMES,
	      "close with pictures queued: every callback before close returns",
	      ret, atomic_read(&ncb));
out:
	buf_free(&bs);
	buf_free(&src);
}

static int __init venc_selftest_init(void)
{
	run_codec(0);
	run_codec(1);
	run_svc(0);
	run_svc(1);
	run_tmnr();
	run_rotate(0);
	run_rotate(1);
	run_sce(0);
	run_sce(1);
	run_close();
	pr_info("venc_selftest: %d checks, %d failed: %s\n", checks, failures,
		failures ? "FAIL" : "PASS");
	return failures ? -EINVAL : 0;
}

static void __exit venc_selftest_exit(void)
{
}

module_init(venc_selftest_init);
module_exit(venc_selftest_exit);
MODULE_DESCRIPTION("open_kdrv_venc self test");
MODULE_LICENSE("GPL");
