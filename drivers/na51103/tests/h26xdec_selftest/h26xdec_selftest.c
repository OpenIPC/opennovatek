// SPDX-License-Identifier: GPL-2.0
/*
 * Test only (qemu-smoke.sh): decodes a 176x144 H.264 stream (Baseline,
 * IDR + 5 P, ../h26xdec_data.h) through open_h26xdec's exported interface,
 * as kflow_videodec would, and checks each picture against ffmpeg's decode
 * of the same stream (FNV-1a of the Y plane and of the interleaved UV
 * plane); then a Main stream with B-frames (I P B B P B in decode order),
 * whose pictures must come back in display order (POC ascending, every
 * job once, references balanced) and match ffmpeg's display-order
 * pictures. In qemu-bench the decoder model decodes with libavcodec what the
 * driver programs: the bitstream descriptor, the picture size, strides
 * and buffers, the link list and its interrupt. It also checks that an
 * H.265 picture fails cleanly and that every reference reserved is freed.
 * Then four more streams (../h26xdec_more.h), decoded whole and checked in
 * display order: H.264 with list reordering, two slices a picture and
 * fall-back scaling matrices; H.264 B-pyramid with MMCO, weighted P
 * prediction and explicit scaling lists; H.265 B-pyramid with two slices
 * and the default scaling lists; H.265 GOPs of IDR then CRAs with explicit
 * scaling lists. qemu-bench's decoder model checks every job's register
 * image against its access unit (sequence / picture words, POC, reference
 * tables and lists, scaling matrices) and fails the job on a mismatch, so
 * these also check what open_h26xdec programs.
 */
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/io.h>
#include <linux/completion.h>
#include <linux/delay.h>
#include <kdrv_videodec/kdrv_videodec.h>
#include <kwrap/cpu.h>
#include "h26xdec_data.h"
#include "h26xdec_more.h"

#define W	176
#define H	144
#define BG_W	192
#define BG_H	192
#define OUT_SIZE	(BG_W * BG_H * 3 / 2)
#define MB_SIZE		(BG_W * BG_H * 5 / 16)

static DECLARE_COMPLETION(done);
static int reserved, freed;
static KDRV_VDODEC_H26X_CB_DATA last;
static KDRV_VDODEC_H26X_CB_DATA cb_log[16];
static int n_cb;

static int cb(KDRV_VDODEC_H26X_CB_DATA *r)
{
	last = *r;
	if (n_cb < ARRAY_SIZE(cb_log))
		cb_log[n_cb] = *r;
	n_cb++;
	complete(&done);
	return 0;
}

static int reserve(unsigned int pa, unsigned int priv, unsigned int frame_id)
{
	reserved++;
	return 0;
}

static int free_buf(unsigned int pa, unsigned int priv, unsigned int frame_id)
{
	freed++;
	return 0;
}

static KDRV_VDODEC_H26X_CB_OPS ops = { cb, reserve, free_buf };

/*
 * Close a channel and let the driver's close work run: it outputs the
 * pictures still waiting and releases the references after close returns
 * (close may be called in atomic context, so it does not wait itself).
 */
static void close_settle(int h)
{
	int i;

	kdrv_videodec_h26x_close(h);
	for (i = 0; i < 100 && READ_ONCE(freed) != READ_ONCE(reserved); i++)
		msleep(10);
	msleep(20);
}

static u32 fnv(const u8 *p, int rows, int w, int stride)
{
	u32 h = 0x811c9dc5;
	int r, x;

	for (r = 0; r < rows; r++)
		for (x = 0; x < w; x++)
			h = (h ^ p[r * stride + x]) * 0x01000193;
	return h;
}

/*
 * FNV-1a over a 16x2-tiled plane (H.265 output): a line of `line` bytes
 * holds two rows as 32-byte tiles, 16 bytes of the upper row then 16 of
 * the lower (qemu-bench's layout for NA51103's 16x2 format).
 */
static u32 fnv_tiled(const u8 *p, int rows, int w, int line)
{
	u32 h = 0x811c9dc5;
	int r, x;

	for (r = 0; r < rows; r++)
		for (x = 0; x < w; x++)
			h = (h ^ p[(r / 2) * line + (x / 16) * 32 + (r & 1) * 16 + x % 16]) * 0x01000193;
	return h;
}

static void fill(KDRV_VDODEC_H26X_DATA *d, int i, u8 *bs, u32 len, u8 *out, u8 *mb)
{
	memset(d, 0, sizeof(*d));
	d->param.frame_id = 100 + i;
	d->param.codec_type = KDRV_VDODEC_CODEC_H264;
	d->param.bs_size = len;
	d->param.hdal_max_ref_num = 3;
	d->param.hdal_rec_bg_dim = BG_W << 16 | BG_H;
	d->param.in_bs_buffer.addr_pa = virt_to_phys(bs);
	d->param.in_bs_buffer.addr_va = (int)(uintptr_t)bs;
	d->param.in_bs_buffer.size = len;
	d->param.out_frame_buffer.addr_pa = virt_to_phys(out);
	d->param.out_frame_buffer.addr_va = (int)(uintptr_t)out;
	d->param.out_frame_buffer.size = OUT_SIZE;
	d->param.mbinfo_buffer.addr_pa = virt_to_phys(mb);
	d->param.mbinfo_buffer.size = MB_SIZE;
}

struct more_stream {
	const char *name;
	int hevc;
	const unsigned char *const *aus;
	const unsigned int *lens, *y_fnv, *uv_fnv;
	int n;
};

static const struct more_stream more[] = {
	{ "hpm", 0, hpm_aus, hpm_lens, hpm_y_fnv, hpm_uv_fnv, HPM_N },
	{ "bpyr", 0, bpyr_aus, bpyr_lens, bpyr_y_fnv, bpyr_uv_fnv, BPYR_N },
	{ "hsl", 1, hsl_aus, hsl_lens, hsl_y_fnv, hsl_uv_fnv, HSL_N },
	{ "hcra", 1, hcra_aus, hcra_lens, hcra_y_fnv, hcra_uv_fnv, HCRA_N },
};

static int run(int h, KDRV_VDODEC_H26X_DATA *d)
{
	reinit_completion(&done);
	if (kdrv_videodec_h26x_set(h, H26XD_SET_INIT, d) || kdrv_videodec_h26x_trigger(h, d))
		return -1;
	if (!wait_for_completion_timeout(&done, 3 * HZ))
		return -2;
	return 0;
}

/*
 * A stream of more[]: every picture queued with its own bitstream copy
 * and buffer, the callbacks (display order) checked against ffmpeg's
 * pictures in display order. Returns the failures.
 */
static int run_more(const struct more_stream *m, u8 *bs, u8 **out, u8 *mb, int fid0)
{
	KDRV_VDODEC_H26X_DATA *dm = kcalloc(m->n, sizeof(*dm), GFP_KERNEL);
	int i, h, fails = 0, ok = 0;
	u32 off = 0;

	h = dm ? kdrv_videodec_h26x_open(0, m->hevc ? KDRV_VDODEC_ENGINE_H265 :
					  KDRV_VDODEC_ENGINE_H264) : -1;
	if (h < 0) {
		kfree(dm);
		return 1;
	}
	n_cb = 0;
	reserved = freed = 0;
	/*
	 * nothing of an earlier stream between the pictures: H.265's table
	 * gives the hardware the buffer from the first slice on
	 */
	memset(bs, 0, 65536);
	for (i = 0; i < m->n; i++) {
		if (off + m->lens[i] > 65536) {
			fails++;
			continue;
		}
		memcpy(bs + off, m->aus[i], m->lens[i]);
		memset(out[i], 0, OUT_SIZE);
		vos_cpu_dcache_sync((VOS_ADDR)out[i], OUT_SIZE, VOS_DMA_BIDIRECTIONAL);
		fill(&dm[i], i, bs + off, m->lens[i], out[i], mb);
		dm[i].param.frame_id = fid0 + i;
		dm[i].param.codec_type = m->hevc ? KDRV_VDODEC_CODEC_H265 : KDRV_VDODEC_CODEC_H264;
		if (kdrv_videodec_h26x_set(h, H26XD_SET_INIT, &dm[i]) ||
		    kdrv_videodec_h26x_trigger(h, &dm[i]))
			fails++;
		msleep(100);
		off = ALIGN(off + m->lens[i], 64);
	}
	close_settle(h);
	for (i = 0; i < n_cb && i < m->n; i++) {
		KDRV_VDODEC_H26X_CB_DATA *r = &cb_log[i];
		int k = r->frame_id - fid0;
		u32 y = 0, uv = 0;

		if (k >= 0 && k < m->n) {
			vos_cpu_dcache_sync((VOS_ADDR)out[k], OUT_SIZE, VOS_DMA_FROM_DEVICE);
			if (m->hevc) {
				y = fnv_tiled(out[k], H, W, 2 * BG_W);
				uv = fnv_tiled(out[k] + BG_W * BG_H, H / 2, W, 2 * BG_W);
			} else {
				y = fnv(out[k], H, W, BG_W);
				uv = fnv(out[k] + BG_W * BG_H, H / 2, W, BG_W);
			}
		}
		pr_info("h26xdec_selftest: %s output %d: job %u status %d poc %d y %08x/%08x uv %08x/%08x\n",
			m->name, i, r->frame_id, r->status, r->poc, y, m->y_fnv[i], uv, m->uv_fnv[i]);
		if (r->status || (i && r->poc <= cb_log[i - 1].poc) ||
		    y != m->y_fnv[i] || uv != m->uv_fnv[i])
			fails++;
		else
			ok++;
	}
	if (n_cb != m->n || reserved != freed)
		fails++;
	pr_info("h26xdec_selftest: %s: %d/%d pictures in display order match ffmpeg (refs %d/%d)\n",
		m->name, ok, m->n, reserved, freed);
	kfree(dm);
	return fails;
}

static int __init st_init(void)
{
	KDRV_VDODEC_H26X_DATA *d = kzalloc(sizeof(*d), GFP_KERNEL);
	u8 *out[8] = { 0 }, *bs = kmalloc(65536, GFP_KERNEL), *mb = kzalloc(MB_SIZE, GFP_KERNEL);
	int i, h, fails = 0, ok = 0;
	u8 info[4];

	if (!d || !bs || !mb)
		goto out;
	for (i = 0; i < ARRAY_SIZE(out); i++) {
		out[i] = kzalloc(OUT_SIZE, GFP_KERNEL);
		if (!out[i])
			goto out;
	}
	kdrv_videodec_h26x_set(0, H26XD_SET_CB_FUNC, &ops);
	if (kdrv_videodec_h26x_get(0, H26XD_GET_CHIP_INFO, info) || info[0] != 1) {
		pr_err("h26xdec_selftest: chip info\n");
		fails++;
	}
	h = kdrv_videodec_h26x_open(0, KDRV_VDODEC_ENGINE_H264);
	if (h < 0) {
		pr_err("h26xdec_selftest: open %d\n", h);
		fails++;
		goto out;
	}
	for (i = 0; i < BP_N; i++) {
		u32 y, uv;
		int r;

		memcpy(bs, bp_aus[i], bp_lens[i]);
		vos_cpu_dcache_sync((VOS_ADDR)out[i], OUT_SIZE, VOS_DMA_BIDIRECTIONAL);
		fill(d, i, bs, bp_lens[i], out[i], mb);
		r = run(h, d);
		vos_cpu_dcache_sync((VOS_ADDR)out[i], OUT_SIZE, VOS_DMA_FROM_DEVICE);
		y = fnv(out[i], H, W, BG_W);
		uv = fnv(out[i] + BG_W * BG_H, H / 2, W, BG_W);
		pr_info("h26xdec_selftest: frame %d: run %d status %d job %u %ux%u (bg %ux%u) poc %d y %08x/%08x uv %08x/%08x\n",
			i, r, last.status, last.frame_id, last.out_dim.w, last.out_dim.h,
			last.out_bg_dim.w, last.out_bg_dim.h, last.poc, y, bp_y_fnv[i], uv, bp_uv_fnv[i]);
		if (r || last.status || last.frame_id != 100 + i || last.out_dim.w != W ||
		    last.out_dim.h != H || y != bp_y_fnv[i] || uv != bp_uv_fnv[i])
			fails++;
		else
			ok++;
	}
	/*
	 * A bitstream that wrapped its ring buffer: the IDR again, its first
	 * half at the end of one buffer and the rest at the start of another
	 * (in_bs_buffer2), on a fresh channel.
	 */
	close_settle(h);
	h = kdrv_videodec_h26x_open(0, KDRV_VDODEC_ENGINE_H264);
	if (h >= 0) {
		u32 half = bp_lens[0] / 2, y, uv;
		u8 *tail = bs + 32768;
		int r;

		memcpy(bs + 16384 - half, bp_aus[0], half);
		memcpy(tail, bp_aus[0] + half, bp_lens[0] - half);
		memset(out[0], 0, OUT_SIZE);
		vos_cpu_dcache_sync((VOS_ADDR)out[0], OUT_SIZE, VOS_DMA_BIDIRECTIONAL);
		fill(d, 0, bs + 16384 - half, bp_lens[0], out[0], mb);
		d->param.in_bs_buffer.size = half;
		d->param.in_bs_buffer2.addr_pa = virt_to_phys(tail);
		d->param.in_bs_buffer2.addr_va = (int)(uintptr_t)tail;
		d->param.in_bs_buffer2.size = 16384;
		r = run(h, d);
		vos_cpu_dcache_sync((VOS_ADDR)out[0], OUT_SIZE, VOS_DMA_FROM_DEVICE);
		y = fnv(out[0], H, W, BG_W);
		uv = fnv(out[0] + BG_W * BG_H, H / 2, W, BG_W);
		pr_info("h26xdec_selftest: wrapped bitstream (%u + %u): run %d status %d y %08x/%08x uv %08x/%08x\n",
			half, bp_lens[0] - half, r, last.status, y, bp_y_fnv[0], uv, bp_uv_fnv[0]);
		if (r || last.status || y != bp_y_fnv[0] || uv != bp_uv_fnv[0])
			fails++;
		close_settle(h);
		reserved--;	/* the extra IDR's reference, freed at close */
		freed--;
	} else {
		fails++;
	}
	if (reserved != freed || reserved != BP_N) {
		pr_err("h26xdec_selftest: references reserved %d freed %d\n", reserved, freed);
		fails++;
	}

	/*
	 * H.265 IDR + 5 P (x265), through the CABAC buffer kflow would set.
	 * The output is 16x2 tiles at line offset 2 x width (fnv_tiled()).
	 */
	{
		u32 sz[3] = { 0, W, H };
		KDRV_VDODEC_H265_CABAC_BUF cb = { { 0 } };
		u8 *cabac_buf;
		int okh = 0;

		kdrv_videodec_h26x_get(0, H265D_GET_CABAC_BUF_SIZE, sz);
		cabac_buf = kzalloc(max_t(u32, sz[0], 65536), GFP_KERNEL);
		h = cabac_buf ? kdrv_videodec_h26x_open(0, KDRV_VDODEC_ENGINE_H265) : -1;
		if (h < 0) {
			fails++;
			goto h265_out;
		}
		cb.cabac_buffer.addr_pa = virt_to_phys(cabac_buf);
		cb.cabac_buffer.addr_va = (int)(uintptr_t)cabac_buf;
		cb.cabac_buffer.size = max_t(u32, sz[0], 65536);
		kdrv_videodec_h26x_set(0, H265D_SET_CABAC_BUF, &cb);
		reserved = freed = 0;
		for (i = 0; i < HEVC_N; i++) {
			u32 y, uv;
			int r;

			memcpy(bs, hevc_aus[i], hevc_lens[i]);
			memset(out[i], 0, OUT_SIZE);
			vos_cpu_dcache_sync((VOS_ADDR)out[i], OUT_SIZE, VOS_DMA_BIDIRECTIONAL);
			fill(d, i, bs, hevc_lens[i], out[i], mb);
			d->param.frame_id = 300 + i;
			d->param.codec_type = KDRV_VDODEC_CODEC_H265;
			r = run(h, d);
			vos_cpu_dcache_sync((VOS_ADDR)out[i], OUT_SIZE, VOS_DMA_FROM_DEVICE);
			y = fnv_tiled(out[i], H, W, 2 * BG_W);
			uv = fnv_tiled(out[i] + BG_W * BG_H, H / 2, W, 2 * BG_W);
			pr_info("h26xdec_selftest: H.265 frame %d: run %d status %d job %u %ux%u poc %d y %08x/%08x uv %08x/%08x\n",
				i, r, last.status, last.frame_id, last.out_dim.w, last.out_dim.h, last.poc,
				y, hevc_y_fnv[i], uv, hevc_uv_fnv[i]);
			if (r || last.status || last.frame_id != 300 + i || last.poc != i ||
			    y != hevc_y_fnv[i] || uv != hevc_uv_fnv[i])
				fails++;
			else
				okh++;
		}
		close_settle(h);
		if (reserved != freed || reserved != HEVC_N)
			fails++;
		pr_info("h26xdec_selftest: H.265: %d/%d pictures match ffmpeg (refs %d/%d)\n",
			okh, HEVC_N, reserved, freed);

		/* H.265 with B-frames: every job back, in POC order */
		{
			KDRV_VDODEC_H26X_DATA *dh = kcalloc(HEVCB_N, sizeof(*dh), GFP_KERNEL);
			int okb = 0;

			h = dh ? kdrv_videodec_h26x_open(0, KDRV_VDODEC_ENGINE_H265) : -1;
			if (h < 0) {
				fails++;
				kfree(dh);
				goto h265_done;
			}
			n_cb = 0;
			reserved = freed = 0;
			for (i = 0; i < HEVCB_N; i++) {
				if (hevcb_lens[i] > 4096) {
					fails++;
					continue;
				}
				memcpy(bs + 4096 * i, hevcb_aus[i], hevcb_lens[i]);
				fill(&dh[i], i, bs + 4096 * i, hevcb_lens[i], out[i], mb);
				dh[i].param.frame_id = 400 + i;
				dh[i].param.codec_type = KDRV_VDODEC_CODEC_H265;
				if (kdrv_videodec_h26x_set(h, H26XD_SET_INIT, &dh[i]) ||
				    kdrv_videodec_h26x_trigger(h, &dh[i]))
					fails++;
				msleep(100);
			}
			close_settle(h);
			for (i = 0; i < n_cb && i < HEVCB_N; i++) {
				int k = cb_log[i].frame_id - 400;
				u32 y = 0, uv = 0;

				if (k >= 0 && k < HEVCB_N) {
					vos_cpu_dcache_sync((VOS_ADDR)out[k], OUT_SIZE, VOS_DMA_FROM_DEVICE);
					y = fnv_tiled(out[k], H, W, 2 * BG_W);
					uv = fnv_tiled(out[k] + BG_W * BG_H, H / 2, W, 2 * BG_W);
				}
				pr_info("h26xdec_selftest: H.265 B output %d: job %u status %d poc %d y %08x/%08x uv %08x/%08x\n",
					i, cb_log[i].frame_id, cb_log[i].status, cb_log[i].poc,
					y, hevcb_y_fnv[i], uv, hevcb_uv_fnv[i]);
				if (cb_log[i].status || cb_log[i].poc != i ||
				    y != hevcb_y_fnv[i] || uv != hevcb_uv_fnv[i])
					fails++;
				else
					okb++;
			}
			if (n_cb != HEVCB_N || reserved != freed)
				fails++;
			pr_info("h26xdec_selftest: H.265 B: %d/%d pictures in display order match ffmpeg (refs %d/%d)\n",
				okb, HEVCB_N, reserved, freed);
			kfree(dh);
		}
h265_done:
		kdrv_videodec_h26x_set(0, H265D_RELEASE_CABAC_BUF, &cb);
h265_out:
		kfree(cabac_buf);
	}
	/* B-frames: decode all, the callbacks come in display order */
	{
		KDRV_VDODEC_H26X_DATA *db = kcalloc(B_N, sizeof(*db), GFP_KERNEL);
		int okb = 0;

		h = db ? kdrv_videodec_h26x_open(0, KDRV_VDODEC_ENGINE_H264) : -1;
		if (h < 0) {
			fails++;
			goto b_out;
		}
		n_cb = 0;
		reserved = freed = 0;
		for (i = 0; i < B_N; i++) {
			memset(out[i], 0, OUT_SIZE);
			vos_cpu_dcache_sync((VOS_ADDR)out[i], OUT_SIZE, VOS_DMA_BIDIRECTIONAL);
			/* each picture keeps its bitstream until decoded: give it its own copy */
			fill(&db[i], i, (u8 *)b_aus[i], b_lens[i], out[i], mb);
			db[i].param.frame_id = 200 + i;
			db[i].param.in_bs_buffer.addr_pa = virt_to_phys(bs + 4096 * i);
			db[i].param.in_bs_buffer.addr_va = (int)(uintptr_t)(bs + 4096 * i);
			if (b_lens[i] > 4096) {
				fails++;
				continue;
			}
			memcpy(bs + 4096 * i, b_aus[i], b_lens[i]);
			if (kdrv_videodec_h26x_set(h, H26XD_SET_INIT, &db[i]) ||
			    kdrv_videodec_h26x_trigger(h, &db[i]))
				fails++;
			msleep(100);
		}
		pr_info("h26xdec_selftest: B: %d of %d called back before close\n", n_cb, B_N);
		close_settle(h);	/* outputs what is still waiting */
		for (i = 0; i < n_cb && i < B_N; i++) {
			KDRV_VDODEC_H26X_CB_DATA *r = &cb_log[i];
			int k = r->frame_id - 200;
			u32 y = 0, uv = 0;

			if (k >= 0 && k < B_N) {
				vos_cpu_dcache_sync((VOS_ADDR)out[k], OUT_SIZE, VOS_DMA_FROM_DEVICE);
				y = fnv(out[k], H, W, BG_W);
				uv = fnv(out[k] + BG_W * BG_H, H / 2, W, BG_W);
			}
			pr_info("h26xdec_selftest: B output %d: job %u status %d poc %d y %08x/%08x uv %08x/%08x\n",
				i, r->frame_id, r->status, r->poc, y, b_y_fnv[i], uv, b_uv_fnv[i]);
			if (r->status || (i && r->poc <= cb_log[i - 1].poc) ||
			    y != b_y_fnv[i] || uv != b_uv_fnv[i])
				fails++;
			else
				okb++;
		}
		if (n_cb != B_N || reserved != freed)
			fails++;
		pr_info("h26xdec_selftest: B: %d/%d pictures in display order match ffmpeg (refs %d/%d)\n",
			okb, B_N, reserved, freed);
b_out:
		kfree(db);
	}
	/* the streams of h26xdec_more.h, H.265 through the CABAC buffer */
	{
		u32 sz[3] = { 0, W, H };
		KDRV_VDODEC_H265_CABAC_BUF cb = { { 0 } };
		u8 *cabac_buf;

		kdrv_videodec_h26x_get(0, H265D_GET_CABAC_BUF_SIZE, sz);
		cabac_buf = kzalloc(max_t(u32, sz[0], 65536), GFP_KERNEL);
		if (!cabac_buf) {
			fails++;
		} else {
			cb.cabac_buffer.addr_pa = virt_to_phys(cabac_buf);
			cb.cabac_buffer.addr_va = (int)(uintptr_t)cabac_buf;
			cb.cabac_buffer.size = max_t(u32, sz[0], 65536);
			kdrv_videodec_h26x_set(0, H265D_SET_CABAC_BUF, &cb);
			for (i = 0; i < ARRAY_SIZE(more); i++)
				fails += run_more(&more[i], bs, out, mb, 500 + 100 * i);
			kdrv_videodec_h26x_set(0, H265D_RELEASE_CABAC_BUF, &cb);
			kfree(cabac_buf);
		}
	}
	pr_info("h26xdec_selftest: %s (%d/%d pictures match ffmpeg, %d failures)\n",
		fails ? "FAIL" : "PASS", ok, BP_N, fails);
out:
	for (i = 0; i < ARRAY_SIZE(out); i++)
		kfree(out[i]);
	kfree(bs);
	kfree(mb);
	kfree(d);
	return 0;
}

static void __exit st_exit(void)
{
}

module_init(st_init);
module_exit(st_exit);
MODULE_LICENSE("GPL");
