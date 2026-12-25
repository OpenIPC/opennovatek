// SPDX-License-Identifier: GPL-2.0
/*
 * open_kdrv_jpg (NA51068): driver for the JPEG codec of NT98321/NT98323
 * (Faraday FTMCP100 JPEG, "nvt,nvt_jpg", 0xFAC00000, SPI 26), the open
 * replacement for the vendor's hdal/kdrv_videojpeg/kdrv_jpg.ko 1.00.022.
 *
 * Encode: kdrv_videoenc_jpeg_open/close/set/get/trigger as NA51068's
 * kflow_videoenc uses them (include/kdrv_videojpeg/kdrv_videoenc_jpeg.h):
 * one parameter block (VDOJPGE_SET_JPEG_PARAM), one callback
 * (VDOJPGE_SET_JPEG_CB_FUN), trigger(id, user_data).  The engine codes
 * NV12 4:2:0 at physical addresses into the bitstream buffer: the driver
 * hands it the JPEG header through its VLC, loads the quantisation and
 * Huffman tables and starts the sequencer; the engine appends the scan.
 *
 * Decode: kdrv_videodec_jpeg_* (include/kdrv_videojpeg/kdrv_videodec_jpeg.h):
 * trigger(handle, KDRV_VDODEC_PARAM *).  Baseline 4:2:0 pictures are
 * decoded by the engine, programmed as the vendor does (multi-level
 * Huffman tables, docs/jpeg68.md); everything else, and what the engine
 * fails on, by the IJG library port shared with NA51103's
 * open_kdrv_jpgdec.
 *
 * Jobs (both kinds) run one at a time on an ordered workqueue; callbacks
 * are made from it, with no lock held.
 */
#include <linux/clk.h>
#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/sched/clock.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <linux/workqueue.h>
#include <kwrap/cpu.h>
#include <kdrv_videojpeg/kdrv_videoenc_jpeg.h>
#include <kdrv_videojpeg/kdrv_videodec_jpeg.h>
#include "jpg68_hw.h"
#include "jpg68_dec.h"

/* the vendor's module parameters */
static int jpeg_debug_level = 2;
module_param(jpeg_debug_level, int, 0644);
MODULE_PARM_DESC(jpeg_debug_level, "Debug message level");
static int jpg_hal_debug_level = 2;
module_param(jpg_hal_debug_level, int, 0644);
MODULE_PARM_DESC(jpg_hal_debug_level, "jpg debug level");
/* not the vendor's: 0 decodes everything in software */
static int jpeg_hw_decode = 1;
module_param(jpeg_hw_decode, int, 0644);
MODULE_PARM_DESC(jpeg_hw_decode, "1: the engine decodes baseline 4:2:0 JPEG, 0: software only");

#define jpg_err(fmt, ...) do { \
	if (jpeg_debug_level >= 1) \
		pr_err("kdrv_jpg: %s: " fmt, __func__, ##__VA_ARGS__); \
} while (0)
#define jpg_dbg(fmt, ...) do { \
	if (jpeg_debug_level >= 5) \
		pr_info("kdrv_jpg: %s: " fmt, __func__, ##__VA_ARGS__); \
} while (0)

#define JPG_ENC_ID		0x420001u
#define JPG_DEC_ID		0x330001u
#define JPG_ID_ENGINE(id)	(((id) & 0xffffff) >> 8)
#define JPG_ENC_ENGINE		0x4200
#define JPG_DEC_ENGINE		KDRV_VDODEC_JPEG_ENGINE
#define JPG_MAX_QUEUE		64
#define JPG_TIMEOUT_MS		2000

enum { JOB_ENC, JOB_DEC };

struct jpg_job {
	struct list_head node;
	int type;
	KDRV_VDOJPGE_PARAM ep;		/* encode: the block at trigger time */
	void *user_data;
	KDRV_VDODEC_PARAM *dp;		/* decode: the caller's */
	struct completion *sync;	/* a caller without a callback */
	int status;			/* 0 / -1 */
	u32 bs_len;
};

struct jpg_dev {
	struct device *dev;
	void __iomem *base;
	phys_addr_t base_pa;
	int irq;
	struct clk *clk;
	bool clk_on;
	struct workqueue_struct *wq;
	struct work_struct work;
	spinlock_t lock;		/* queue, callbacks, parameters */
	struct list_head queue;
	u32 queued;
	struct completion done;
	u32 int_sts;			/* J68_INT_* of the last frame */
	/* statistics */
	u32 enc_done, enc_fail, dec_done, dec_fail, dec_hw, timeouts;
	u64 busy_ns, busy_since, period_start;
	u32 util;			/* % of the last period */
	struct proc_dir_entry *proc;
};

static struct jpg_dev *jdev;
static KDRV_VDOJPGE_PARAM enc_param;	/* VDOJPGE_SET_JPEG_PARAM */
static bool enc_param_set;
static KDRV_CALLBACK_FUNC *enc_cb, *dec_cb;
static int enc_open, dec_open;
static int sw_gating = 1;		/* /proc/kdrv_jpg/swgating */
static int util_period = 5;		/* s, /proc/kdrv_jpg/utilization */
static u32 huf_ac[2][256], huf_dc[2][16];

static u32 rd(u32 off)
{
	return readl(jdev->base + off);
}

static void wr(u32 off, u32 v)
{
	writel(v, jdev->base + off);
}

static void io_wr(void *ctx, u32 off, u32 v)
{
	writel(v, (u8 __iomem *)ctx + off);
}

static void jpg_clk(bool on)
{
	struct jpg_dev *d = jdev;

	if (!d->clk || d->clk_on == on || (!on && !sw_gating))
		return;
	if (on) {
		if (clk_enable(d->clk))
			return;
	} else {
		clk_disable(d->clk);
	}
	d->clk_on = on;
}

static void util_mark(bool busy)
{
	struct jpg_dev *d = jdev;
	u64 now = local_clock();

	if (busy) {
		d->busy_since = now;
		return;
	}
	if (d->busy_since)
		d->busy_ns += now - d->busy_since;
	d->busy_since = 0;
	if (now - d->period_start >= (u64)util_period * NSEC_PER_SEC) {
		d->util = (u32)div64_u64(d->busy_ns * 100, max_t(u64, now - d->period_start, 1));
		d->busy_ns = 0;
		d->period_start = now;
	}
}

static irqreturn_t jpg_isr(int irq, void *data)
{
	struct jpg_dev *d = data;
	u32 sts = rd(J68_INTSTS), pend = j68_int_pending(rd(J68_INTMASK), sts);

	if (!pend)
		return IRQ_NONE;
	wr(J68_INTMASK, 0);
	wr(J68_INTSTS, sts);
	d->int_sts = sts >> J68_INT_SHIFT_STS;
	complete(&d->done);
	return IRQ_HANDLED;
}

/* ---- encode ---- */

/* the encoder's tables: the jobs run one at a time on the ordered workqueue */
static struct {
	u8 qy[64], qc[64];
	u32 qwy[64], qwc[64];
} etab;

static int jpg_encode(struct jpg_job *j)
{
	struct jpg_dev *d = jdev;
	const KDRV_VDOJPGE_PARAM *p = &j->ep;
	const u32 *ac[2] = { huf_ac[0], huf_ac[1] }, *dc[2] = { huf_dc[0], huf_dc[1] };
	struct j68_io io = { .ctx = d->base, .wr = io_wr };
	struct j68_enc e;
	u8 *qy = etab.qy, *qc = etab.qc, *hdr;
	u32 *qwy = etab.qwy, *qwc = etab.qwc, w, h, ow, oh, hdr_len;
	unsigned long left;
	int r = -1;

	if (p->in_fmt == KDRV_JPEGYUV_FORMAT_422)
		jpg_err("4:2:2 source: coded as 4:2:0, as the vendor\n");
	w = ALIGN16_UP(p->encode_width);
	h = ALIGN16_UP(p->encode_height);
	ow = p->rotation_type == 1 || p->rotation_type == 2 ? h : w;
	oh = p->rotation_type == 1 || p->rotation_type == 2 ? w : h;
	hdr = kmalloc(JPG_HDR_MAX, GFP_KERNEL);
	if (!hdr)
		return -1;
	jpg_gen_qtables(p->quality ? min_t(u32, p->quality, 100) : 1, qy, qc);
	/* zig-zag tables: the header's DQT, and the engine's words for the SRAM */
	hdr_len = j68_header(hdr, JPG_HDR_MAX, ow, oh, qy, qc, p->retstart_interval);
	j68_qtable(qy, p->rotation_type == 1 || p->rotation_type == 2, qwy);
	j68_qtable(qc, p->rotation_type == 1 || p->rotation_type == 2, qwc);
	memset(&e, 0, sizeof(e));
	e.y_pa = p->y_addr;
	e.c_pa = p->c_addr;
	e.y_lofs = p->y_line_offset ? p->y_line_offset : w;
	e.width = w;
	e.height = h;
	e.rotation = p->rotation_type == 1 || p->rotation_type == 2 ? p->rotation_type : 0;
	e.restart = p->retstart_interval;
	e.bs_pa = p->bs_addr_pa;
	e.bs_size = p->bs_size;
	e.hdr = hdr;
	e.hdr_len = hdr_len;
	e.qy = qwy;
	e.qc = qwc;
	if (!hdr_len || j68_enc_check(&e)) {
		jpg_err("job %u: %ux%u lofs %u rot %u bs %#x+%u refused\n", p->job_id,
			p->encode_width, p->encode_height, p->y_line_offset, p->rotation_type,
			p->bs_addr_pa, p->bs_size);
		goto out;
	}
	if (p->rotation_type > 2)
		jpg_err("rotation %u: not rotated\n", p->rotation_type);
	if (p->bs_addr_va)
		vos_cpu_dcache_sync(p->bs_addr_va, p->bs_size, VOS_DMA_BIDIRECTIONAL);
	reinit_completion(&d->done);
	d->int_sts = 0;
	wr(J68_INTSTS, rd(J68_INTSTS));
	j68_enc_program(&e, &io, ac, dc);
	left = wait_for_completion_timeout(&d->done, msecs_to_jiffies(JPG_TIMEOUT_MS));
	if (!left) {
		d->timeouts++;
		jpg_err("job %u: timeout (INTSTS %#x)\n", p->job_id, rd(J68_INTSTS));
		wr(J68_INTMASK, 0);
		wr(J68_DMA_CTRL, rd(J68_DMA_CTRL) | J68_DMA_RESET);
		goto out;
	}
	if (d->int_sts & J68_INT_ERRORS) {
		jpg_err("job %u: %s%s%s%s\n", p->job_id,
			d->int_sts & J68_INT_FFD7 ? "FFD7 marker " : "",
			d->int_sts & J68_INT_SYSBUF_FULL ? "bitstream buffer full " : "",
			d->int_sts & J68_INT_SYSBUF_EMPTY ? "sys buffer empty " : "",
			d->int_sts & J68_INT_VLDERR ? "VLD error" : "");
		wr(J68_DMA_CTRL, rd(J68_DMA_CTRL) | J68_DMA_RESET);
		goto out;
	}
	j->bs_len = hdr_len + rd(J68_FRAMEINFO3);
	if (p->bs_addr_va)
		vos_cpu_dcache_sync(p->bs_addr_va, j->bs_len, VOS_DMA_FROM_DEVICE);
	r = 0;
out:
	kfree(hdr);
	return r;
}

/* ---- decode ---- */

/*
 * The engine's decode (jpeg_trigger's HW path): baseline 4:2:0 with Y on
 * tables 0 and Cb / Cr on tables 1 (MCUTIR is fixed), a word-aligned
 * JPEG and an output buffer the CPU can translate.  Returns 0 when done,
 * 1 when the picture is not one for the engine, -1 when the engine
 * failed (the software decoder takes over either way).
 */
static struct {
	struct j68_huff h;
	u16 ac[2][J68_DEC_AC_ENTRIES], dc[2][J68_DEC_DC_ENTRIES];
	u32 qy[64], qc[64];
	struct jpg_hdr_info hi;
} dtab;

static u32 io_rd(void *ctx, u32 off)
{
	return readl((u8 __iomem *)ctx + off);
}

static int jpg_hw_decode(KDRV_VDODEC_PARAM *p)
{
	struct jpg_dev *d = jdev;
	struct jpg_hdr_info *hi = &dtab.hi;
	const u8 *in = (const u8 *)(uintptr_t)p->jpeg_hdr_addr;
	struct j68_io io = { .ctx = d->base, .wr = io_wr, .rd = io_rd };
	struct j68_dec dec;
	u32 w, h, bs_pa, y_pa, i;
	unsigned long left;
	int r;

	if (!jpeg_hw_decode || (p->jpeg_hdr_addr & 3))
		return 1;
	if (jpg_parse_header(in, p->bs_size, hi) != JPG_HDR_OK || hi->fmt != JPG_FMT_420 ||
	    hi->ncomp != 3 || hi->comp_q[1] != hi->comp_q[2] ||
	    hi->comp_td[0] || hi->comp_ta[0] || hi->comp_td[1] != 1 || hi->comp_ta[1] != 1 ||
	    hi->comp_td[2] != 1 || hi->comp_ta[2] != 1)
		return 1;
	w = ALIGN16_UP(hi->width);
	h = ALIGN16_UP(hi->height);
	if (w > J68_MAX_DIM || h > J68_MAX_DIM || w * h * 3 / 2 > p->raw_size)
		return 1;
	bs_pa = vos_cpu_get_phy_addr(p->jpeg_hdr_addr);
	y_pa = vos_cpu_get_phy_addr(p->y_addr);
	if (bs_pa == VOS_ADDR_INVALID || y_pa == VOS_ADDR_INVALID)
		return 1;
	memset(&dec, 0, sizeof(dec));
	for (i = 0; i < 2; i++) {
		r = j68_dec_huff(&dtab.h, hi->ac_bits[i], hi->ac_vals[i], 8, dtab.ac[i],
				 J68_DEC_AC_ENTRIES);
		if (r < 0)
			return 1;
		dec.ac_root[i] = r;
		dec.ac_used[i] = dtab.h.next;
		dec.ac[i] = dtab.ac[i];
		r = j68_dec_huff(&dtab.h, hi->dc_bits[i], hi->dc_vals[i], 6, dtab.dc[i],
				 J68_DEC_DC_ENTRIES);
		if (r < 0)
			return 1;
		dec.dc_root[i] = r;
		dec.dc_used[i] = dtab.h.next;
		dec.dc[i] = dtab.dc[i];
	}
	j68_dec_qtable(hi->q[hi->comp_q[0]], dtab.qy);
	j68_dec_qtable(hi->q[hi->comp_q[1]], dtab.qc);
	dec.bs_pa = bs_pa;
	dec.skip = hi->header_len;
	dec.y_pa = y_pa;
	dec.c_pa = y_pa + w * h;
	dec.width = w;
	dec.height = h;
	dec.restart = hi->restart;
	dec.qy = dtab.qy;
	dec.qc = dtab.qc;

	vos_cpu_dcache_sync(p->jpeg_hdr_addr, p->bs_size, VOS_DMA_TO_DEVICE);
	vos_cpu_dcache_sync(p->y_addr, w * h * 3 / 2, VOS_DMA_BIDIRECTIONAL);
	jpg_clk(true);
	reinit_completion(&d->done);
	d->int_sts = 0;
	wr(J68_INTSTS, rd(J68_INTSTS));
	if (j68_dec_program(&dec, &io)) {
		jpg_err("decode: the bitstream buffer never became ready\n");
		r = -1;
		goto out;
	}
	left = wait_for_completion_timeout(&d->done, msecs_to_jiffies(JPG_TIMEOUT_MS));
	if (!left || (d->int_sts & J68_INT_ERRORS) || !(d->int_sts & J68_INT_FRAMEDONE)) {
		jpg_err("decode: engine %s (INTSTS %#x), decoding in software\n",
			left ? "error" : "timeout", d->int_sts);
		if (!left)
			d->timeouts++;
		wr(J68_INTMASK, 0);
		wr(J68_DMA_CTRL, rd(J68_DMA_CTRL) | J68_DMA_RESET);
		r = -1;
		goto out;
	}
	vos_cpu_dcache_sync(p->y_addr, w * h * 3 / 2, VOS_DMA_FROM_DEVICE);
	p->uiWidth = hi->width;
	p->uiHeight = hi->height;
	p->yuv_fmt = 8;
	p->bs_addr = p->jpeg_hdr_addr + hi->header_len;
	d->dec_hw++;
	r = 0;
out:
	jpg_clk(false);
	return r;
}

static int jpg_decode(struct jpg_job *j)
{
	KDRV_VDODEC_PARAM *p = j->dp;
	struct jpg68_dec_out o;
	int r;

	if (!jpg_hw_decode(p))
		return 0;
	r = jpg68_sw_decode((const u8 *)(uintptr_t)p->jpeg_hdr_addr, p->bs_size,
			    (u8 *)(uintptr_t)p->y_addr, p->raw_size, &o);
	if (r) {
		jpg_err("decode of %u bytes failed (%d)\n", p->bs_size, r);
		return -1;
	}
	p->uiWidth = o.width;
	p->uiHeight = o.height;
	p->yuv_fmt = 8;
	p->bs_addr = p->jpeg_hdr_addr + o.header_len;
	vos_cpu_dcache_sync(p->y_addr, o.stride * o.rows * 3 / 2, VOS_DMA_TO_DEVICE);
	return 0;
}

/* ---- the queue ---- */

static void jpg_finish(struct jpg_job *j)
{
	struct jpg_dev *d = jdev;
	KDRV_CALLBACK_FUNC *cb;
	unsigned long flags;
	bool sync = j->sync;		/* the waiter frees a synchronous job */

	spin_lock_irqsave(&d->lock, flags);
	cb = j->type == JOB_ENC ? enc_cb : dec_cb;
	spin_unlock_irqrestore(&d->lock, flags);
	if (j->type == JOB_ENC) {
		KDRV_VDOJPGE_RESULT res = {
			.status = j->status ? KDRV_VDOJPGE_FAIL : KDRV_VDOJPGE_OK,
			.job_id = j->ep.job_id,
			.bs_len = j->status ? 0 : j->bs_len,
		};

		if (j->status)
			d->enc_fail++;
		else
			d->enc_done++;
		if (j->sync) {
			spin_lock_irqsave(&d->lock, flags);
			enc_param.bs_size = res.bs_len;	/* the vendor's synchronous result */
			spin_unlock_irqrestore(&d->lock, flags);
			complete(j->sync);
		} else if (cb && cb->callback) {
			cb->callback(&res, j->user_data);
		}
	} else {
		j->dp->errorcode = j->status ? 0xffff : 0;
		if (j->status)
			d->dec_fail++;
		else
			d->dec_done++;
		if (j->sync)
			complete(j->sync);
		else if (cb && cb->callback)
			cb->callback(j->dp, NULL);
	}
	if (!sync)
		kfree(j);
}

static void jpg_work(struct work_struct *w)
{
	struct jpg_dev *d = jdev;
	unsigned long flags;

	for (;;) {
		struct jpg_job *j;

		spin_lock_irqsave(&d->lock, flags);
		j = list_first_entry_or_null(&d->queue, struct jpg_job, node);
		if (j) {
			list_del(&j->node);
			d->queued--;
		}
		spin_unlock_irqrestore(&d->lock, flags);
		if (!j)
			return;
		util_mark(true);
		if (j->type == JOB_ENC) {
			jpg_clk(true);
			j->status = jpg_encode(j);
			jpg_clk(false);
		} else {
			j->status = jpg_decode(j);
		}
		util_mark(false);
		jpg_finish(j);
	}
}

static int jpg_queue(struct jpg_job *j)
{
	struct jpg_dev *d = jdev;
	unsigned long flags;

	spin_lock_irqsave(&d->lock, flags);
	if (d->queued >= JPG_MAX_QUEUE) {
		spin_unlock_irqrestore(&d->lock, flags);
		return -1;
	}
	list_add_tail(&j->node, &d->queue);
	d->queued++;
	spin_unlock_irqrestore(&d->lock, flags);
	queue_work(d->wq, &d->work);
	return 0;
}

/*
 * a job with no callback: queued like the others, waited for; refused
 * where waiting is not allowed (em's putjob under em_ops_lock with no
 * callback set, e.g. after a caller cleared it), as NA51103's kdrv_jpg
 */
static int jpg_run_sync(struct jpg_job *j)
{
	DECLARE_COMPLETION_ONSTACK(done);

	if (in_interrupt() || irqs_disabled())
		return -1;
	j->sync = &done;
	if (jpg_queue(j))
		return -1;
	wait_for_completion(&done);
	return j->status;
}

/* ---- the kdrv API: encode ---- */

INT32 kdrv_videoenc_jpeg_open(UINT32 chip, UINT32 engine)
{
	if (!jdev || engine != 0) {
		jpg_err("engine %u\n", engine);
		return -1;
	}
	enc_open++;
	return JPG_ENC_ID;
}
EXPORT_SYMBOL(kdrv_videoenc_jpeg_open);

INT32 kdrv_videoenc_jpeg_close(UINT32 id)
{
	if (!id)
		return -1;
	if (JPG_ID_ENGINE(id) != JPG_ENC_ENGINE)
		return 0;
	if (enc_open)
		enc_open--;
	enc_param_set = false;
	return 0;
}
EXPORT_SYMBOL(kdrv_videoenc_jpeg_close);

INT32 kdrv_videoenc_jpeg_set(UINT32 id, KDRV_VDOJPGE_SET_PARAM_ID parm_id, VOID *param)
{
	unsigned long flags;

	if (!jdev)
		return -1;
	switch (parm_id) {
	case VDOJPGE_SET_JPEG_CB_FUN:
		if (!param)
			return -1;
		spin_lock_irqsave(&jdev->lock, flags);
		enc_cb = param;
		spin_unlock_irqrestore(&jdev->lock, flags);
		return 0;
	case VDOJPGE_SET_JPEG_PARAM:
		if (JPG_ID_ENGINE(id) != JPG_ENC_ENGINE)
			return 0;
		if (!param)
			return -1;
		spin_lock_irqsave(&jdev->lock, flags);
		memcpy(&enc_param, param, sizeof(enc_param));
		enc_param_set = true;
		spin_unlock_irqrestore(&jdev->lock, flags);
		return 0;
	default:
		return -1;
	}
}
EXPORT_SYMBOL(kdrv_videoenc_jpeg_set);

INT32 kdrv_videoenc_jpeg_get(UINT32 id, KDRV_VDOJPGE_GET_PARAM_ID parm_id, VOID *param)
{
	return 0;
}
EXPORT_SYMBOL(kdrv_videoenc_jpeg_get);

INT32 kdrv_videoenc_jpeg_trigger(UINT32 id, VOID *p_user_data)
{
	struct jpg_job *j;
	unsigned long flags;
	bool sync;
	int r;

	if (!jdev || JPG_ID_ENGINE(id) != JPG_ENC_ENGINE) {
		jpg_err("id %#x\n", id);
		return -1;
	}
	j = kzalloc(sizeof(*j), GFP_ATOMIC);
	if (!j)
		return -1;
	spin_lock_irqsave(&jdev->lock, flags);
	if (!enc_param_set) {
		spin_unlock_irqrestore(&jdev->lock, flags);
		kfree(j);
		jpg_err("no parameters set\n");
		return -1;
	}
	j->ep = enc_param;
	j->ep.user_data = (UINT32)(uintptr_t)p_user_data;
	sync = !enc_cb || !enc_cb->callback;
	spin_unlock_irqrestore(&jdev->lock, flags);
	j->type = JOB_ENC;
	j->user_data = p_user_data;
	if (sync) {
		r = jpg_run_sync(j);
		kfree(j);
		return r ? -1 : 0;
	}
	if (jpg_queue(j)) {
		kfree(j);
		jpg_err("queue full\n");
		return -1;
	}
	return 0;
}
EXPORT_SYMBOL(kdrv_videoenc_jpeg_trigger);

/* ---- the kdrv API: decode ---- */

INT32 kdrv_videodec_jpeg_open(UINT32 chip, UINT32 engine)
{
	if (!jdev || engine != JPG_DEC_ENGINE) {
		jpg_err("engine %#x\n", engine);
		return -2;
	}
	dec_open++;
	return JPG_DEC_ID;
}
EXPORT_SYMBOL(kdrv_videodec_jpeg_open);

INT32 kdrv_videodec_jpeg_close(UINT32 handle)
{
	if (!handle)
		return 0;
	if (JPG_ID_ENGINE(handle) != JPG_DEC_ENGINE)
		return -2;
	if (dec_open)
		dec_open--;
	return 0;
}
EXPORT_SYMBOL(kdrv_videodec_jpeg_close);

INT32 kdrv_videodec_jpeg_set(UINT32 handle, KDRV_VDODEC_SET_PARAM_ID parm_id, VOID *param)
{
	unsigned long flags;
	void *cb;
	int r;

	if (!jdev)
		return -1;
	/* NULL clears the callback: a caller about to go away (its module
	 * unloading) must not be called; it drains its jobs first */
	spin_lock_irqsave(&jdev->lock, flags);
	cb = dec_cb;
	r = jpg68_dec_set(parm_id, param, &cb);
	dec_cb = cb;
	spin_unlock_irqrestore(&jdev->lock, flags);
	return r;
}
EXPORT_SYMBOL(kdrv_videodec_jpeg_set);

INT32 kdrv_videodec_jpeg_get(UINT32 handle, KDRV_VDODEC_GET_PARAM_ID parm_id, VOID *param)
{
	return 0;
}
EXPORT_SYMBOL(kdrv_videodec_jpeg_get);

INT32 kdrv_videodec_jpeg_trigger(UINT32 handle, VOID *p_param)
{
	KDRV_VDODEC_PARAM *p = p_param;
	struct jpg_job *j;
	unsigned long flags;
	bool sync;
	int r;

	if (!jdev || JPG_ID_ENGINE(handle) != JPG_DEC_ENGINE)
		return -2;
	if (!p || !p->jpeg_hdr_addr || !p->bs_size || !p->y_addr)
		return -1;
	p->errorcode = 0;
	j = kzalloc(sizeof(*j), GFP_ATOMIC);
	if (!j)
		return -1;
	j->type = JOB_DEC;
	j->dp = p;
	spin_lock_irqsave(&jdev->lock, flags);
	sync = !dec_cb || !dec_cb->callback;
	spin_unlock_irqrestore(&jdev->lock, flags);
	if (sync) {
		r = jpg_run_sync(j);
		kfree(j);
		return r ? -1 : 0;
	}
	if (jpg_queue(j)) {
		kfree(j);
		return -1;
	}
	return 0;
}
EXPORT_SYMBOL(kdrv_videodec_jpeg_trigger);

/* ---- /proc/kdrv_jpg ---- */

static int swgating_show(struct seq_file *m, void *v)
{
	seq_printf(m, "SW gating=%d\n", sw_gating);
	return 0;
}

static int util_show(struct seq_file *m, void *v)
{
	seq_printf(m, "HW Utilization Period=%d(sec) Utilization=%u\n", util_period, jdev->util);
	return 0;
}

static int cmd_show(struct seq_file *m, void *v)
{
	struct jpg_dev *d = jdev;

	seq_printf(m, "encode: %u done, %u failed, %u timeouts; decode: %u done (%u by the engine), %u failed\n",
		   d->enc_done, d->enc_fail, d->timeouts, d->dec_done, d->dec_hw, d->dec_fail);
	seq_printf(m, "queued %u, encode users %d, decode users %d\n", d->queued, enc_open,
		   dec_open);
	return 0;
}

static int help_show(struct seq_file *m, void *v)
{
	seq_puts(m, "swgating: 1 gates the engine clock between frames\n");
	seq_puts(m, "utilization: busy % over the period; write the period (s)\n");
	seq_puts(m, "cmd: counters\n");
	return 0;
}

static ssize_t int_write(const char __user *b, size_t n, int *v, int lo, int hi)
{
	char buf[16];
	int x;

	if (n >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, b, n))
		return -EFAULT;
	buf[n] = 0;
	if (kstrtoint(strim(buf), 0, &x) || x < lo || x > hi)
		return -EINVAL;
	*v = x;
	return n;
}

static ssize_t swgating_write(struct file *f, const char __user *b, size_t n, loff_t *o)
{
	return int_write(b, n, &sw_gating, 0, 1);
}

static ssize_t util_write(struct file *f, const char __user *b, size_t n, loff_t *o)
{
	return int_write(b, n, &util_period, 1, 3600);
}

#define JPG_PROC(name, wfn) \
static int name##_open(struct inode *i, struct file *f) \
{ \
	return single_open(f, name##_show, NULL); \
} \
static const struct proc_ops name##_ops = { \
	.proc_open = name##_open, \
	.proc_read = seq_read, \
	.proc_lseek = seq_lseek, \
	.proc_release = single_release, \
	.proc_write = wfn, \
}

JPG_PROC(swgating, swgating_write);
JPG_PROC(util, util_write);
JPG_PROC(cmd, NULL);
JPG_PROC(help, NULL);

static int jpg_proc_init(struct jpg_dev *d)
{
	d->proc = proc_mkdir("kdrv_jpg", NULL);
	if (!d->proc)
		return -ENOMEM;
	if (!proc_create("swgating", 0644, d->proc, &swgating_ops) ||
	    !proc_create("utilization", 0644, d->proc, &util_ops) ||
	    !proc_create("cmd", 0444, d->proc, &cmd_ops) ||
	    !proc_create("help", 0444, d->proc, &help_ops)) {
		proc_remove(d->proc);
		d->proc = NULL;
		return -ENOMEM;
	}
	return 0;
}

/* ---- the device ---- */

/* jpeg_open: bits 2 and 4 of a system control word outside the window */
static void jpg_sys_ctrl(void)
{
	void __iomem *p = ioremap(J68_SYS_CTRL_PA, 4);

	if (!p)
		return;
	writel(readl(p) | J68_SYS_CTRL_BITS, p);
	iounmap(p);
}

static int jpg_probe(struct platform_device *pdev)
{
	struct jpg_dev *d;
	struct resource *res;
	int r;

	if (jdev)
		return -EBUSY;
	d = devm_kzalloc(&pdev->dev, sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;
	d->dev = &pdev->dev;
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	d->base = devm_ioremap_resource(&pdev->dev, res);
	if (IS_ERR(d->base))
		return PTR_ERR(d->base);
	if (resource_size(res) < J68_WIN_SIZE) {
		dev_err(&pdev->dev, "window %pR too small\n", res);
		return -EINVAL;
	}
	d->base_pa = res->start;
	d->irq = platform_get_irq(pdev, 0);
	if (d->irq < 0)
		return d->irq;
	spin_lock_init(&d->lock);
	INIT_LIST_HEAD(&d->queue);
	init_completion(&d->done);
	INIT_WORK(&d->work, jpg_work);
	d->period_start = local_clock();
	/* the vendor: clk_get(dev, "fac00000.jpg"), prepared at probe, enabled per job */
	d->clk = clk_get(&pdev->dev, dev_name(&pdev->dev));
	if (IS_ERR(d->clk)) {
		dev_info(&pdev->dev, "no clock %s, running without\n", dev_name(&pdev->dev));
		d->clk = NULL;
	} else if (clk_prepare(d->clk)) {
		clk_put(d->clk);
		d->clk = NULL;
	}
	d->wq = alloc_ordered_workqueue("kdrv_jpg", WQ_HIGHPRI);
	if (!d->wq) {
		r = -ENOMEM;
		goto err_clk;
	}
	jdev = d;
	r = request_irq(d->irq, jpg_isr, 0, "jpg_INT", d);
	if (r)
		goto err_wq;
	jpg_clk(true);
	jpg_sys_ctrl();
	wr(J68_INTMASK, 0);
	wr(J68_INTSTS, rd(J68_INTSTS));
	jpg_clk(false);
	r = jpg_proc_init(d);
	if (r)
		goto err_irq;
	dev_info(&pdev->dev, "JPEG codec (FTMCP100) at %pa irq %d\n", &d->base_pa, d->irq);
	return 0;
err_irq:
	free_irq(d->irq, d);
err_wq:
	destroy_workqueue(d->wq);
	jdev = NULL;
err_clk:
	if (d->clk) {
		clk_unprepare(d->clk);
		clk_put(d->clk);
	}
	return r;
}

static int jpg_remove(struct platform_device *pdev)
{
	struct jpg_dev *d = jdev;

	if (!d)
		return 0;
	proc_remove(d->proc);
	flush_workqueue(d->wq);
	destroy_workqueue(d->wq);
	wr(J68_INTMASK, 0);
	free_irq(d->irq, d);
	if (d->clk_on)
		clk_disable(d->clk);
	if (d->clk) {
		clk_unprepare(d->clk);
		clk_put(d->clk);
	}
	jdev = NULL;
	return 0;
}

static const struct of_device_id jpg_of_match[] = {
	{ .compatible = "nvt,nvt_jpg" },
	{ }
};
MODULE_DEVICE_TABLE(of, jpg_of_match);

static struct platform_driver jpg_driver = {
	.probe = jpg_probe,
	.remove = jpg_remove,
	.driver = {
		.name = "nvt_jpg",
		.of_match_table = jpg_of_match,
	},
};

static int __init jpg_init(void)
{
	j68_huff_table(jpg_dc_lum_bits, jpg_dc_vals, huf_dc[0], 16, 0);
	j68_huff_table(jpg_dc_chr_bits, jpg_dc_vals, huf_dc[1], 16, 0);
	j68_huff_table(jpg_ac_lum_bits, jpg_ac_lum_vals, huf_ac[0], 256, 1);
	j68_huff_table(jpg_ac_chr_bits, jpg_ac_chr_vals, huf_ac[1], 256, 1);
	return platform_driver_register(&jpg_driver);
}

static void __exit jpg_exit(void)
{
	platform_driver_unregister(&jpg_driver);
}

module_init(jpg_init);
module_exit(jpg_exit);

MODULE_DESCRIPTION("NA51068 JPEG codec (open replacement for kdrv_jpg)");
MODULE_AUTHOR("OpenIPC");
MODULE_LICENSE("GPL");
