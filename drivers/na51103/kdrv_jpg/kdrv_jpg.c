// SPDX-License-Identifier: GPL-2.0
/*
 * open_kdrv_jpg: driver for the NA51103 JPEG codec (jpeg@f0320000,
 * "nvt,kdrv_jpg", IRQ 17), the open replacement of the vendor's
 * hdal/kdrv_videojpeg/kdrv_jpg.ko.
 *
 * Encoder: kdrv_videoenc_jpeg_open/close/set/get/trigger, as
 * kflow_videoenc uses them. A channel takes a frame (KDRV_VDOJPGE_PARAM:
 * NV12 4:2:0 or 4:2:2 source, bitstream buffer, quality, restart
 * interval, rotation) and an optional rate control setting; a trigger
 * queues the frame, the driver writes the JPEG header into the bitstream
 * buffer, loads the quantisation and Huffman tables into the engine and
 * starts it right behind the header; the engine appends the scan and EOI.
 * Completion (interrupt, or the timeout) runs on a workqueue, which calls
 * the channel's callback with a KDRV_VDOJPGE_RESULT -- never with the
 * driver's lock or the caller's held.
 *
 * Decoder: kdrv_videodec_jpeg_*; baseline 4:2:0 pictures are decoded by
 * the engine (programmed as the vendor's jpeg_dec_trigger does, docs/
 * jpeg.md), everything else -- and any picture the engine fails on -- by
 * the software decoder that kdrv_jpgdec.ko registers with
 * jpeg_register_func().
 *
 * Header tables and the bit-rate control are ported from the NS02501
 * (NT98533) HDAL SDK's GPL nvt_jpg sources, see jpg_logic.h; the rest is
 * written from the behaviour of the vendor module (docs/jpeg.md).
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
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>
#include <kwrap/cpu.h>
#include <kwrap/error_no.h>
#include <kdrv_videojpeg/kdrv_videoenc_jpeg.h>
#include <kdrv_videojpeg/kdrv_videodec_jpeg.h>
#include "jpg_logic.h"

/* ---- module parameters (names and defaults of the vendor module) ---- */

static int jpeg_debug_level = 2;
module_param(jpeg_debug_level, int, 0644);
MODULE_PARM_DESC(jpeg_debug_level, "Debug message level");
static unsigned int retrigger_cnt;
module_param(retrigger_cnt, uint, 0644);
MODULE_PARM_DESC(retrigger_cnt, "retrigger_cnt if encode/decode fail");
static unsigned int timeout_check_framend_ok;
module_param(timeout_check_framend_ok, uint, 0644);
MODULE_PARM_DESC(timeout_check_framend_ok, "counter of timeout_check_framend ok");
static unsigned int timeout_check_framend = 1;
module_param(timeout_check_framend, uint, 0644);
MODULE_PARM_DESC(timeout_check_framend, "workaround of checking frameend again while timeout.");
static unsigned int timeout_damnit;
module_param(timeout_damnit, uint, 0644);
MODULE_PARM_DESC(timeout_damnit, "damnit if timeout");
static unsigned int jpeg_dec_uv_swap = 1;
module_param(jpeg_dec_uv_swap, uint, 0644);
MODULE_PARM_DESC(jpeg_dec_uv_swap, "decode uv swap");
static unsigned int jpeg_enc_uv_swap = 1;
module_param(jpeg_enc_uv_swap, uint, 0644);
MODULE_PARM_DESC(jpeg_enc_uv_swap, "encode uv swap");
static unsigned int jpeg_dec_max_chn = 16;
module_param(jpeg_dec_max_chn, uint, 0444);
MODULE_PARM_DESC(jpeg_dec_max_chn, "decode max channel");
static unsigned int jpeg_enc_max_chn = 48;
module_param(jpeg_enc_max_chn, uint, 0444);
MODULE_PARM_DESC(jpeg_enc_max_chn, "encode max channel");
static int sim_chip;
module_param(sim_chip, int, 0644);
MODULE_PARM_DESC(sim_chip, "which chip to test.");
static int jpeg_support_ep_bs;
module_param(jpeg_support_ep_bs, int, 0644);
MODULE_PARM_DESC(jpeg_support_ep_bs, "jpeg support bs in EP");
static int gating_en = 1;
module_param(gating_en, int, 0644);
MODULE_PARM_DESC(gating_en, "1 for enable sw auto gating, 0 for always release.");
static int jpg_hal_debug_level = 2;
module_param(jpg_hal_debug_level, int, 0644);
MODULE_PARM_DESC(jpg_hal_debug_level, "jpg debug level");
/*
 * New in the AArch64 vendor build (0.3.57-1), accepted here: its engine
 * decodes 4:2:2 pictures into the work buffer of VDODEC_SET_YUV422_WORKBUF
 * (hw_dec_yuv422 1, its default) or leaves them to software (0); this
 * driver always decodes 4:2:2 in software, so the parameter and the work
 * buffer change nothing. The others are the vendor's statistics and
 * debug stops, kept at 0 here.
 */
static unsigned int hw_dec_yuv422 = 1;
module_param(hw_dec_yuv422, uint, 0644);
MODULE_PARM_DESC(hw_dec_yuv422, "0 for software decode yuv422, 1 for hardware to decode yuv422.");
static unsigned int retrigger_cnt_dec;
module_param(retrigger_cnt_dec, uint, 0644);
MODULE_PARM_DESC(retrigger_cnt_dec, "statistic for retrigger");
static unsigned int retrigger_cnt_enc;
module_param(retrigger_cnt_enc, uint, 0644);
MODULE_PARM_DESC(retrigger_cnt_enc, "statistic for retrigger");
static unsigned int hw_not_idle_cnt;
module_param(hw_not_idle_cnt, uint, 0644);
MODULE_PARM_DESC(hw_not_idle_cnt, "hw not idle statistic");
static int stop_decode_trigger;
module_param(stop_decode_trigger, int, 0644);
MODULE_PARM_DESC(stop_decode_trigger, "1 for stop dec trigger one time only");
static int stop_encode_trigger;
module_param(stop_encode_trigger, int, 0644);
MODULE_PARM_DESC(stop_encode_trigger, "1 for stop enc trigger one time only");
/* not a vendor parameter */
static int jpeg_hw_decode = 1;
module_param(jpeg_hw_decode, int, 0644);
MODULE_PARM_DESC(jpeg_hw_decode, "1: the engine decodes baseline 4:2:0 JPEG, 0: software only");

#define jpg_err(fmt, ...) do { \
	if (jpeg_debug_level >= 1) \
		pr_err("kdrv_jpg: %s: " fmt, __func__, ##__VA_ARGS__); \
} while (0)
#define jpg_wrn(fmt, ...) do { \
	if (jpeg_debug_level >= 2) \
		pr_warn("kdrv_jpg: %s: " fmt, __func__, ##__VA_ARGS__); \
} while (0)
#define jpg_dbg(fmt, ...) do { \
	if (jpeg_debug_level >= 5) \
		pr_info("kdrv_jpg: %s: " fmt, __func__, ##__VA_ARGS__); \
} while (0)

#define JPG_ENC_ENGINE		KDRV_VIDEOENC_ENGINE_JPEG	/* 0x4200 */
#define JPG_DEC_ENGINE		KDRV_VIDEODEC_ENGINE_JPEG	/* 0x3300 */
#define JPG_SRST_POLLS		1000
#define JPG_MAX_QUEUE		256

/* ---- state ---- */

struct jpg_enc_chn {
	bool active;
	bool param_set;
	KDRV_VDOJPGE_PARAM param;
	struct jpg_rc rc;
	u32 quality;			/* last frame */
	u32 put, done, fail;
};

enum { JOB_ENC, JOB_DEC };

struct jpg_job {
	struct list_head node;
	int type;
	u32 id, chn;
	KDRV_VDOJPGE_PARAM ep;
	KDRV_VDOJPGD_PARAM dp;
	void *user_data;
	KDRV_CALLBACK_FUNC *cb;
	struct completion *sync;		/* synchronous caller */
	int *sync_status;
	u32 retries;
	u32 quality, fmt, width, height, hdr_len;
	int status;				/* 0 or -errno */
	KDRV_VDOJPGE_RESULT eres;
	KDRV_VDOJPGD_RESULT dres;
	uintptr_t seg1_va;			/* decode: the wrapped part, 0 none */
	struct jpg_hdr_info hi;			/* decode on the engine: the parsed header */
};

struct jpg_dev {
	struct device *dev;
	void __iomem *base;
	int irq;
	struct clk *clk, *pclk;
	bool clk_on;
	u32 freq_mhz;

	spinlock_t lock;			/* everything below */
	struct list_head queue;
	struct jpg_job *cur;
	u32 seq;				/* of the job in the engine */
	u32 irq_sts;
	u64 busy_ns, busy_since, util_start;
	u32 util_period;			/* seconds */
	u32 util_last;				/* percent */

	struct workqueue_struct *wq;
	struct work_struct done_work;
	struct delayed_work timeout_work;
	struct work_struct sw_work;
	struct list_head sw_queue;

	u32 cnt_put, cnt_done, cnt_fail, cnt_timeout, cnt_reset;
	u32 cnt_hw_dec, cnt_sw_dec, cnt_hw_fallback;
	struct proc_dir_entry *proc;
};

static struct jpg_dev *jdev;
static DEFINE_SPINLOCK(chn_lock);	/* channel tables, callbacks */
static struct jpg_enc_chn *enc_chn;
static bool *dec_chn;
static KDRV_CALLBACK_FUNC *enc_cb, *dec_cb;
static JPEG_SW_DEC_FUNC *sw_dec;
static u32 timeout_ms = 2000;
static u32 check_dma_idle = 1;
static u32 proc_job_chip;

/* ---- registers ---- */

static u32 jrd(struct jpg_dev *d, u32 off)
{
	return readl(d->base + off);
}

static void jwr(struct jpg_dev *d, u32 off, u32 val)
{
	writel(val, d->base + off);
}

static void jpg_clk(struct jpg_dev *d, bool on)
{
	if (d->clk_on == on)
		return;
	if (on) {
		if (d->pclk)
			clk_enable(d->pclk);
		if (d->clk)
			clk_enable(d->clk);
	} else {
		if (d->clk)
			clk_disable(d->clk);
		if (d->pclk)
			clk_disable(d->pclk);
	}
	d->clk_on = on;
}

/* software reset: CTRL bit 3, self-clearing; lock held */
static int jpg_swreset(struct jpg_dev *d)
{
	int i;

	jwr(d, JPG_CTRL, JPG_CTRL_SRST);
	for (i = 0; i < JPG_SRST_POLLS; i++) {
		if (!(jrd(d, JPG_CTRL) & JPG_CTRL_SRST))
			return 0;
		udelay(1);
	}
	jpg_err("software reset did not finish (CTRL 0x%08x)\n", jrd(d, JPG_CTRL));
	return -ETIMEDOUT;
}

/* after a timeout: abort the DMA, wait for it to go idle, reset; lock held */
static void jpg_hw_reset(struct jpg_dev *d)
{
	int i;

	jwr(d, JPG_INT_EN, 0);
	jwr(d, JPG_CTRL, JPG_CTRL_DMA_ABORT);
	for (i = 0; check_dma_idle && i < 100; i++) {
		if (jrd(d, JPG_CTRL) & JPG_CTRL_DMA_IDLE)
			break;
		udelay(10);
	}
	jpg_swreset(d);
	jwr(d, JPG_INT_STA, 0xffffffff);
	d->cnt_reset++;
}

/* ---- channels and ids ---- */

static bool enc_id_ok(u32 id, u32 *chn)
{
	if (KDRV_DEV_ID_ENGINE(id) != JPG_ENC_ENGINE || KDRV_DEV_ID_CHIP(id) != 0 ||
	    KDRV_DEV_ID_CHANNEL(id) >= jpeg_enc_max_chn || !enc_chn)
		return false;
	*chn = KDRV_DEV_ID_CHANNEL(id);
	return true;
}

/*
 * [va, va + size) is mapped, page by page, onto [pa, pa + size): the
 * second bitstream segment is copied from its whole length.
 */
static bool jpg_va_maps(uintptr_t va, u32 pa, u32 size)
{
	uintptr_t off = 0;

	if (!size || (u64)pa + size > 0x100000000ull || va + size - 1 < va)
		return false;
	for (;;) {
		if (vos_cpu_get_phy_addr(va + off) != pa + off)
			return false;
		off = ((va + off) | (PAGE_SIZE - 1)) + 1 - va;	/* the next page */
		if (off >= size)
			break;
	}
	return vos_cpu_get_phy_addr(va + size - 1) == pa + size - 1;
}

static bool dec_id_ok(u32 id, u32 *chn)
{
	if (KDRV_DEV_ID_ENGINE(id) != JPG_DEC_ENGINE || KDRV_DEV_ID_CHIP(id) != 0 ||
	    KDRV_DEV_ID_CHANNEL(id) >= jpeg_dec_max_chn || !dec_chn)
		return false;
	*chn = KDRV_DEV_ID_CHANNEL(id);
	return true;
}

/* ---- encode ---- */

/* cache maintenance of [va, va + size), widened to whole 64-byte lines */
static void jpg_sync_va(unsigned long va, u32 size, VOS_DMA_DIRECTION dir)
{
	unsigned long start = va & ~63UL, end = (va + size + 63) & ~63UL;

	vos_cpu_dcache_sync((VOS_ADDR)start, (u32)(end - start), dir);
}

static void jpg_sync_bs(unsigned long va, u32 size)
{
	jpg_sync_va(va, size, VOS_DMA_BIDIRECTIONAL);
}

/* write the header and start the engine on an encode job; lock held */
static int jpg_start_enc(struct jpg_dev *d, struct jpg_job *j)
{
	KDRV_VDOJPGE_PARAM *p = &j->ep;
	struct jpg_enc_chn *c = &enc_chn[j->chn];
	struct jpg_write *w;
	struct jpg_hdr_cfg hc;
	struct jpg_enc_job e;
	u8 qy[64], qc[64];
	int i, n;

	j->quality = jpg_rc_quality(&c->rc, p->quality);
	c->quality = j->quality;
	jpg_gen_qtables(j->quality, qy, qc);

	memset(&e, 0, sizeof(e));
	e.width = p->encode_width;
	e.height = p->encode_height;
	e.fmt = p->in_fmt == KDRV_JPEGYUV_FORMAT_420 ? JPG_FMT_420 : JPG_FMT_422;
	e.y_pa = p->y_addr;
	e.c_pa = p->c_addr;
	e.y_lofs = p->y_line_offset;
	e.c_lofs = p->c_line_offset;
	e.restart = p->retstart_interval;
	e.rotate = p->rotation_type & 3;
	e.fmt_trans = p->fmt_trans_en && e.fmt == JPG_FMT_420 && !e.rotate && !jpeg_enc_uv_swap;
	e.uv_swap = jpeg_enc_uv_swap != 0;
	e.qy = qy;
	e.qc = qc;

	memset(&hc, 0, sizeof(hc));
	hc.width = e.rotate == 1 || e.rotate == 2 ? e.height : e.width;
	hc.height = e.rotate == 1 || e.rotate == 2 ? e.width : e.height;
	hc.fmt = e.fmt_trans ? JPG_FMT_422 : e.fmt;
	hc.qy = qy;
	hc.qc = qc;
	hc.restart = e.restart;
	hc.jfif = true;
	hc.align_base = p->bs_addr_pa;
	j->fmt = hc.fmt;
	j->width = hc.width;
	j->height = hc.height;

	if (p->src_cmps_en)
		jpg_wrn("job %u: source compression not supported, encoding as plain\n", p->job_id);
	if (!p->bs_addr_va || !p->bs_addr_pa || p->bs_size < JPG_MIN_BS_SIZE) {
		jpg_err("job %u: bitstream buffer va 0x%lx pa 0x%x size %u\n", p->job_id,
			p->bs_addr_va, p->bs_addr_pa, p->bs_size);
		return -EINVAL;
	}
	j->hdr_len = jpg_write_header((u8 *)(uintptr_t)p->bs_addr_va, p->bs_size, &hc);
	if (!j->hdr_len || j->hdr_len + 256 > p->bs_size) {
		jpg_err("job %u: header (%ux%u fmt %u) does not fit %u bytes\n", p->job_id,
			hc.width, hc.height, hc.fmt, p->bs_size);
		return -EINVAL;
	}
	p->bs_hdr_size = j->hdr_len;
	p->bs_offset = 0;
	e.bs_pa = p->bs_addr_pa + j->hdr_len;
	e.bs_len = p->bs_size - j->hdr_len;
	if (jpg_enc_check(&e)) {
		jpg_err("job %u: bad frame %ux%u fmt %u lofs %u/%u y 0x%x c 0x%x rot %u\n",
			p->job_id, e.width, e.height, p->in_fmt, e.y_lofs, e.c_lofs,
			e.y_pa, e.c_pa, e.rotate);
		return -EINVAL;
	}
	jpg_sync_bs(p->bs_addr_va, p->bs_size);

	w = kmalloc_array(JPG_ENC_MAX_WRITES, sizeof(*w), GFP_ATOMIC);
	if (!w)
		return -ENOMEM;
	if (gating_en)
		jpg_clk(d, true);
	n = jpg_enc_program(&e, w);
	for (i = 0; i < n; i++)
		jwr(d, w[i].off, w[i].val);
	kfree(w);
	if (jpg_swreset(d))
		return -EIO;
	jwr(d, JPG_CTRL, JPG_CTRL_ACT);
	jpg_dbg("job %u: %ux%u q %u header %u, started\n", p->job_id, e.width, e.height,
		j->quality, j->hdr_len);
	return 0;
}

/* the frame is done (or failed): fill the result; lock held */
static void jpg_finish_enc(struct jpg_dev *d, struct jpg_job *j, int status)
{
	struct jpg_enc_chn *c = &enc_chn[j->chn];
	u32 rho[7], len = 0, i;

	if (!status) {
		len = j->hdr_len + jrd(d, JPG_BS_CODECLEN);
		if (len > j->ep.bs_size)
			status = -EOVERFLOW;
	}
	jpg_sync_bs(j->ep.bs_addr_va, j->ep.bs_size);
	if (!status) {
		for (i = 0; i < 7; i++)
			rho[i] = jrd(d, JPG_RHO_FIRST + 4 * i);
		jpg_rc_update(&c->rc, len, j->width, j->height, j->fmt, rho);
	}
	j->status = status;
	j->eres.status = status ? KDRV_VDOJPGE_FAIL : KDRV_VDOJPGE_OK;
	j->eres.job_id = j->ep.job_id;
	j->eres.bs_len = status ? 0 : len;
	j->eres.reserved = 0;
	j->eres.bs_offset = 0;
	if (status)
		c->fail++;
	else
		c->done++;
}

/* ---- decode on the engine ---- */

/* program the tables and the picture, start the engine; lock held */
static int jpg_start_dec(struct jpg_dev *d, struct jpg_job *j)
{
	KDRV_VDOJPGD_PARAM *p = &j->dp;
	struct jpg_dec_job dj;
	struct jpg_write *w;
	int i, n;

	memset(&dj, 0, sizeof(dj));
	dj.h = &j->hi;
	dj.bs_pa = p->bs_addr[0];
	dj.bs_size = p->bs_size[0];
	dj.y_pa = p->y_addr;
	dj.c_pa = p->c_addr;
	dj.uv_swap = jpeg_dec_uv_swap != 0;
	if (jpg_dec_check(&dj))
		return -EINVAL;
	w = kmalloc_array(JPG_DEC_MAX_WRITES, sizeof(*w), GFP_ATOMIC);
	if (!w)
		return -ENOMEM;
	jpg_sync_bs(p->bs_addr_va, p->bs_size[0]);
	jpg_sync_va(p->y_addr_va, (u32)jpg_dec_out_size(&j->hi), VOS_DMA_BIDIRECTIONAL);
	if (gating_en)
		jpg_clk(d, true);
	n = jpg_dec_program(&dj, w);
	for (i = 0; i < n; i++)
		jwr(d, w[i].off, w[i].val);
	kfree(w);
	if (jpg_swreset(d))
		return -EIO;
	jwr(d, JPG_CTRL, JPG_CTRL_ACT);
	jpg_dbg("dec job %u: %ux%u on the engine\n", p->job_id, j->hi.width, j->hi.height);
	return 0;
}

/* the engine decoded the picture; lock held */
static void jpg_finish_dec(struct jpg_dev *d, struct jpg_job *j)
{
	KDRV_VDOJPGD_PARAM *p = &j->dp;

	jpg_sync_va(p->y_addr_va, (u32)jpg_dec_out_size(&j->hi), VOS_DMA_FROM_DEVICE);
	j->status = 0;
	j->dres.status = 0;
	j->dres.job_id = p->job_id;
	j->dres.width = j->hi.width;
	j->dres.height = j->hi.height;
	j->dres.bg_width = (j->hi.width + 63) & ~63u;
	j->dres.bg_height = (j->hi.height + 15) & ~15u;
	j->dres.dst_fmt = 4;
	d->cnt_done++;
	d->cnt_hw_dec++;
}

/* a picture the engine did not take: the software decoder's; lock held */
static void jpg_dec_to_sw(struct jpg_dev *d, struct jpg_job *j)
{
	d->cnt_hw_fallback++;
	list_add_tail(&j->node, &d->sw_queue);
	queue_work(d->wq, &d->sw_work);
}

/* ---- the queue ---- */

static void jpg_util_busy(struct jpg_dev *d, bool busy)
{
	u64 now = ktime_get_ns();

	if (busy) {
		d->busy_since = now;
	} else if (d->busy_since) {
		d->busy_ns += now - d->busy_since;
		d->busy_since = 0;
	}
	if (now - d->util_start >= (u64)d->util_period * NSEC_PER_SEC) {
		d->util_last = (u32)div64_u64(d->busy_ns * 100, now - d->util_start);
		d->util_start = now;
		d->busy_ns = 0;
	}
}

/* start queued jobs until one runs; finished ones go to 'done'; lock held */
static void jpg_kick(struct jpg_dev *d, struct list_head *done)
{
	struct jpg_job *j;
	int r;

	while (!d->cur && !list_empty(&d->queue)) {
		j = list_first_entry(&d->queue, struct jpg_job, node);
		list_del(&j->node);
		if (j->type == JOB_DEC) {
			r = jpg_start_dec(d, j);
			if (r) {
				jpg_dbg("dec job %u: engine refused (%d), software\n", j->dp.job_id, r);
				jpg_dec_to_sw(d, j);
				continue;
			}
		} else {
			r = jpg_start_enc(d, j);
		}
		if (r) {
			d->cnt_fail++;
			jpg_finish_enc(d, j, r);
			list_add_tail(&j->node, done);
			continue;
		}
		d->cur = j;
		d->seq++;
		d->irq_sts = 0;
		jpg_util_busy(d, true);
		mod_delayed_work(d->wq, &d->timeout_work, msecs_to_jiffies(timeout_ms));
	}
	if (!d->cur && gating_en)
		jpg_clk(d, false);
}

static void jpg_complete(struct jpg_job *j)
{
	if (j->sync) {
		*j->sync_status = j->status;
		complete(j->sync);
		return;		/* the waiter owns the job */
	}
	if (j->cb && j->cb->callback) {
		if (j->type == JOB_ENC)
			j->cb->callback(&j->eres, j->user_data);
		else
			j->cb->callback(&j->dres, j->user_data);
	}
	kfree(j);
}

static void jpg_complete_list(struct list_head *done)
{
	struct jpg_job *j, *t;

	list_for_each_entry_safe(j, t, done, node) {
		list_del(&j->node);
		jpg_complete(j);
	}
}

/* the engine is done with the current job (sts: interrupt status, 0: timeout) */
static void jpg_engine_done(struct jpg_dev *d, u32 sts, struct list_head *done)
{
	struct jpg_job *j = d->cur;
	int status;

	if (!j)
		return;
	if (sts & JPG_INT_FRAME_END)
		status = 0;
	else if (sts & JPG_INT_BS_FULL)
		status = -ENOSPC;
	else if (sts)
		status = -EIO;
	else
		status = -ETIMEDOUT;
	d->cur = NULL;
	jpg_util_busy(d, false);
	if (j->type == JOB_DEC) {
		if (status) {
			/* the engine's error (or its timeout): the software decoder retries */
			jpg_hw_reset(d);
			jpg_dbg("dec job %u: engine %s (int 0x%x), software\n", j->dp.job_id,
				status == -ETIMEDOUT ? "timeout" : "error", sts);
			jpg_dec_to_sw(d, j);
		} else {
			jpg_finish_dec(d, j);
			list_add_tail(&j->node, done);
		}
		jpg_kick(d, done);
		return;
	}
	if (status) {
		jpg_hw_reset(d);
		if (j->retries < retrigger_cnt && status != -ENOSPC) {
			j->retries++;
			list_add(&j->node, &d->queue);
			jpg_kick(d, done);
			return;
		}
		d->cnt_fail++;
		jpg_err("job %u: %s (int 0x%x)\n", j->ep.job_id,
			status == -ETIMEDOUT ? "timeout" : status == -ENOSPC ?
			"bitstream buffer full" : "error", sts);
	} else {
		d->cnt_done++;
	}
	jpg_finish_enc(d, j, status);
	list_add_tail(&j->node, done);
	jpg_kick(d, done);
}

static irqreturn_t jpg_isr(int irq, void *data)
{
	struct jpg_dev *d = data;
	u32 sts;

	spin_lock(&d->lock);
	sts = jrd(d, JPG_INT_STA) & jrd(d, JPG_INT_EN);
	if (!sts) {
		spin_unlock(&d->lock);
		return IRQ_NONE;
	}
	jwr(d, JPG_INT_EN, 0);
	jwr(d, JPG_INT_STA, sts);
	d->irq_sts |= sts;
	spin_unlock(&d->lock);
	queue_work(d->wq, &d->done_work);
	return IRQ_HANDLED;
}

static void jpg_done_work(struct work_struct *w)
{
	struct jpg_dev *d = container_of(w, struct jpg_dev, done_work);
	unsigned long flags;
	LIST_HEAD(done);
	u32 sts;

	spin_lock_irqsave(&d->lock, flags);
	sts = d->irq_sts;
	d->irq_sts = 0;
	if (sts && d->cur) {
		cancel_delayed_work(&d->timeout_work);
		jpg_engine_done(d, sts, &done);
	}
	spin_unlock_irqrestore(&d->lock, flags);
	jpg_complete_list(&done);
}

static void jpg_timeout_work(struct work_struct *w)
{
	struct jpg_dev *d = container_of(to_delayed_work(w), struct jpg_dev, timeout_work);
	unsigned long flags;
	LIST_HEAD(done);
	u32 sts;

	spin_lock_irqsave(&d->lock, flags);
	if (d->cur) {
		/* the vendor's workaround: a frame end without its interrupt */
		sts = jrd(d, JPG_INT_STA);
		if (timeout_check_framend && (sts & JPG_INT_FRAME_END)) {
			timeout_check_framend_ok++;
			jwr(d, JPG_INT_STA, sts);
			jpg_engine_done(d, sts | d->irq_sts, &done);
		} else {
			d->cnt_timeout++;
			jpg_engine_done(d, 0, &done);
		}
		d->irq_sts = 0;
	}
	spin_unlock_irqrestore(&d->lock, flags);
	jpg_complete_list(&done);
}

/* queue a job; 0, or -errno and the job is the caller's */
static int jpg_queue(struct jpg_job *j)
{
	struct jpg_dev *d = jdev;
	struct jpg_job *t;
	unsigned long flags;
	LIST_HEAD(done);
	int n = 0;

	if (!d)
		return -ENODEV;
	spin_lock_irqsave(&d->lock, flags);
	list_for_each_entry(t, &d->queue, node)
		n++;
	if (n >= JPG_MAX_QUEUE) {
		spin_unlock_irqrestore(&d->lock, flags);
		return -EBUSY;
	}
	d->cnt_put++;
	list_add_tail(&j->node, &d->queue);
	jpg_kick(d, &done);
	spin_unlock_irqrestore(&d->lock, flags);
	jpg_complete_list(&done);
	return 0;
}

/* ---- encoder API ---- */

INT32 kdrv_videoenc_jpeg_open(UINT32 chip, UINT32 engine)
{
	unsigned long flags;
	u32 i;

	if (chip != 0 || !enc_chn)
		return -1;
	spin_lock_irqsave(&chn_lock, flags);
	for (i = 0; i < jpeg_enc_max_chn; i++) {
		if (!enc_chn[i].active) {
			memset(&enc_chn[i], 0, sizeof(enc_chn[i]));
			enc_chn[i].active = true;
			spin_unlock_irqrestore(&chn_lock, flags);
			return KDRV_DEV_ID(chip, JPG_ENC_ENGINE, i);
		}
	}
	spin_unlock_irqrestore(&chn_lock, flags);
	jpg_err("chip:%u, eng:%u, no free encode channel, increase jpeg_enc_max_chn (%u)\n",
		chip, engine, jpeg_enc_max_chn);
	return -1;
}
EXPORT_SYMBOL(kdrv_videoenc_jpeg_open);

INT32 kdrv_videoenc_jpeg_close(UINT32 id)
{
	unsigned long flags;
	u32 chn;

	if (!enc_id_ok(id, &chn)) {
		jpg_err("id 0x%x is not jpeg encode\n", id);
		return -1;
	}
	spin_lock_irqsave(&chn_lock, flags);
	enc_chn[chn].active = false;
	spin_unlock_irqrestore(&chn_lock, flags);
	return 0;
}
EXPORT_SYMBOL(kdrv_videoenc_jpeg_close);

INT32 kdrv_videoenc_jpeg_set(UINT32 id, KDRV_VDOJPGE_SET_PARAM_ID parm_id, VOID *param)
{
	const KDRV_VDOJPGE_RC *rc;
	struct jpg_enc_chn *c;
	unsigned long flags;
	u32 chn;

	if (parm_id == VDOJPGE_SET_JPEG_CB_FUN) {	/* global, as the vendor's */
		spin_lock_irqsave(&chn_lock, flags);
		enc_cb = param;
		spin_unlock_irqrestore(&chn_lock, flags);
		return 0;
	}
	if (!enc_id_ok(id, &chn)) {
		jpg_err("id 0x%x is not jpeg encode\n", id);
		return -1;
	}
	c = &enc_chn[chn];
	switch (parm_id) {
	case VDOJPGE_SET_JPEG_PARAM:
		if (!param)
			return -1;
		spin_lock_irqsave(&chn_lock, flags);
		c->param = *(KDRV_VDOJPGE_PARAM *)param;
		c->param_set = true;
		spin_unlock_irqrestore(&chn_lock, flags);
		return 0;
	case VDOJPGE_SET_JPEG_RC:
		rc = param;
		if (!rc)
			return -1;
		if (jdev)
			spin_lock_irqsave(&jdev->lock, flags);
		jpg_rc_set(&c->rc, rc->enable, rc->base_qp, rc->vbr_mode, rc->min_quality,
			   rc->max_quality, rc->bitrate, rc->frame_rate_base, rc->frame_rate_incr);
		if (jdev)
			spin_unlock_irqrestore(&jdev->lock, flags);
		jpg_dbg("chn %u rc: enable %u vbr %u qp %u (%u..%u) %u bps %u/%u\n", chn,
			rc->enable, rc->vbr_mode, rc->base_qp, rc->min_quality, rc->max_quality,
			rc->bitrate, rc->frame_rate_base, rc->frame_rate_incr);
		return 0;
	case VDOJPGE_SET_JPEG_FREQ:
		return param && !jpeg_set_config(JPEG_CONFIG_ID_FREQ, *(UINT32 *)param) ? 0 : -1;
	case VDOJPGE_SET_JPEG_INFO:
		return 0;		/* the frame parameters carry it all */
	default:
		jpg_err("[ENC][0x%x] set fail, unsupported param_id 0x%x\n", id, parm_id);
		return -1;
	}
}
EXPORT_SYMBOL(kdrv_videoenc_jpeg_set);

INT32 kdrv_videoenc_jpeg_get(UINT32 id, KDRV_VDOJPGE_GET_PARAM_ID parm_id, VOID *param)
{
	KDRV_VDOJPGE_CHIP_INFO *ci;
	KDRV_VDOJPGE_RC *rc;
	struct jpg_enc_chn *c;
	u32 chn, *cnt;

	if (!param)
		return -1;
	if (parm_id == VDOJPGE_GET_CHIP_INFO) {
		ci = param;
		ci->chip = jdev ? 1 : 0;
		ci->engine = 1;
		ci->chan = (UINT8)jpeg_enc_max_chn;
		return 0;
	}
	if (parm_id == VDOJPGE_GET_JPEG_FREQ) {
		*(UINT32 *)param = jpeg_get_config(JPEG_CONFIG_ID_FREQ);
		return 0;
	}
	if (!enc_id_ok(id, &chn)) {
		jpg_err("id 0x%x is not jpeg encode\n", id);
		return -1;
	}
	c = &enc_chn[chn];
	switch (parm_id) {
	case VDOJPGE_GET_JPEG_RC:
		rc = param;
		rc->enable = c->rc.enable;
		rc->base_qp = c->rc.base_qp;
		rc->vbr_mode = c->rc.vbr_mode;
		rc->min_quality = c->rc.min_q;
		rc->max_quality = c->rc.max_q;
		rc->bitrate = c->rc.bitrate;
		rc->frame_rate_base = c->rc.fr_base;
		rc->frame_rate_incr = c->rc.fr_incr;
		return 0;
	case VDOJPGE_GET_COUNTER:
		cnt = param;
		cnt[0] = c->put;
		cnt[1] = c->done;
		cnt[2] = c->fail;
		cnt[3] = jdev ? jdev->cnt_timeout : 0;
		return 0;
	default:
		jpg_err("[ENC][0x%x] get fail, unsupported param_id 0x%x\n", id, parm_id);
		return -1;
	}
}
EXPORT_SYMBOL(kdrv_videoenc_jpeg_get);

/*
 * Encode the frame set with VDOJPGE_SET_JPEG_PARAM. With a callback set
 * (VDOJPGE_SET_JPEG_CB_FUN) it returns 0 once queued and the callback
 * gets (KDRV_VDOJPGE_RESULT *, p_user_data) from the driver's workqueue;
 * without one it waits (process context only) and returns 0 or -1.
 */
INT32 kdrv_videoenc_jpeg_trigger(UINT32 id, VOID *p_user_data)
{
	DECLARE_COMPLETION_ONSTACK(done);
	struct jpg_job *j;
	unsigned long flags;
	int status = 0, r;
	bool sync = false;
	u32 chn;

	if (!enc_id_ok(id, &chn)) {
		jpg_err("id 0x%x is not jpeg encode\n", id);
		return -1;
	}
	j = kzalloc(sizeof(*j), GFP_ATOMIC);
	if (!j)
		return -1;
	j->type = JOB_ENC;
	j->id = id;
	j->chn = chn;
	j->user_data = p_user_data;
	spin_lock_irqsave(&chn_lock, flags);
	if (!enc_chn[chn].active || !enc_chn[chn].param_set) {
		spin_unlock_irqrestore(&chn_lock, flags);
		jpg_err("chn %u: %s\n", chn, enc_chn[chn].active ? "no parameters set" : "not open");
		kfree(j);
		return -1;
	}
	j->ep = enc_chn[chn].param;
	j->cb = enc_cb;
	enc_chn[chn].put++;
	spin_unlock_irqrestore(&chn_lock, flags);
	if (!j->cb || !j->cb->callback) {
		if (in_interrupt() || irqs_disabled()) {
			jpg_err("chn %u: no callback set and called in atomic context\n", chn);
			kfree(j);
			return -1;
		}
		j->cb = NULL;
		j->sync = &done;
		j->sync_status = &status;
		sync = true;
	}
	r = jpg_queue(j);
	if (r) {
		jpg_err("chn %u: cannot queue (%d)\n", chn, r);
		kfree(j);
		return -1;
	}
	if (!sync)
		return 0;	/* j may be gone already */
	if (!wait_for_completion_timeout(&done, msecs_to_jiffies(timeout_ms * 3 + 1000))) {
		/* cannot happen: the timeout work completes every job */
		jpg_err("chn %u: no completion\n", chn);
		return -1;
	}
	kfree(j);
	return status ? -1 : 0;
}
EXPORT_SYMBOL(kdrv_videoenc_jpeg_trigger);

/* ---- decoder API (the engine, or software through kdrv_jpgdec) ---- */

int jpeg_register_func(JPEG_SW_DEC_FUNC *func)
{
	unsigned long flags;

	spin_lock_irqsave(&chn_lock, flags);
	sw_dec = func;
	spin_unlock_irqrestore(&chn_lock, flags);
	return 0;
}
EXPORT_SYMBOL(jpeg_register_func);

void jpeg_deregister_func(void)
{
	unsigned long flags;

	/* wait for a decode in progress: sw_work runs it */
	if (jdev)
		flush_work(&jdev->sw_work);
	spin_lock_irqsave(&chn_lock, flags);
	sw_dec = NULL;
	spin_unlock_irqrestore(&chn_lock, flags);
}
EXPORT_SYMBOL(jpeg_deregister_func);

INT32 kdrv_videodec_jpeg_open(UINT32 chip, UINT32 engine)
{
	unsigned long flags;
	u32 i;

	if (chip != 0 || !dec_chn)
		return -1;
	spin_lock_irqsave(&chn_lock, flags);
	for (i = 0; i < jpeg_dec_max_chn; i++) {
		if (!dec_chn[i]) {
			dec_chn[i] = true;
			spin_unlock_irqrestore(&chn_lock, flags);
			return KDRV_DEV_ID(chip, JPG_DEC_ENGINE, i);
		}
	}
	spin_unlock_irqrestore(&chn_lock, flags);
	jpg_err("no free decode channel, increase jpeg_dec_max_chn (%u)\n", jpeg_dec_max_chn);
	return -1;
}
EXPORT_SYMBOL(kdrv_videodec_jpeg_open);

INT32 kdrv_videodec_jpeg_close(UINT32 handle)
{
	unsigned long flags;
	u32 chn;

	if (!dec_id_ok(handle, &chn)) {
		jpg_err("id 0x%x is not jpeg decode\n", handle);
		return -1;
	}
	spin_lock_irqsave(&chn_lock, flags);
	dec_chn[chn] = false;
	spin_unlock_irqrestore(&chn_lock, flags);
	return 0;
}
EXPORT_SYMBOL(kdrv_videodec_jpeg_close);

/* the 4:2:2 work buffer user space hands over (kept for /proc; see hw_dec_yuv422) */
static unsigned long wkbuf_pa;
static u32 wkbuf_size;

static INT32 jpg_workbuf(UINT32 handle, u32 id, const KDRV_VDOJPGD_WORKBUF *b)
{
	unsigned long flags;
	int r = 0;

	if (!b || b->chip || b->engine) {
		jpg_err("[DEC][0x%x] work buffer: chip %u engine %u\n", handle, b ? b->chip : 0,
			b ? b->engine : 0);
		return -1;
	}
	spin_lock_irqsave(&chn_lock, flags);
	if (id == VDODEC_SET_YUV422_WORKBUF) {
		if (!b->addr_pa || !b->size) {
			r = -1;
		} else {
			wkbuf_pa = b->addr_pa;
			wkbuf_size = b->size;
		}
	} else if (!b->addr_pa || b->addr_pa != wkbuf_pa) {
		r = -1;
	} else {
		wkbuf_pa = 0;
		wkbuf_size = 0;
	}
	spin_unlock_irqrestore(&chn_lock, flags);
	if (r)
		jpg_err("[DEC][0x%x] %s work buffer pa 0x%lx size %u refused\n", handle,
			id == VDODEC_SET_YUV422_WORKBUF ? "set" : "release", b->addr_pa, b->size);
	else
		jpg_dbg("yuv422 work buffer %s: pa 0x%lx size %u\n",
			id == VDODEC_SET_YUV422_WORKBUF ? "set" : "released", b->addr_pa, b->size);
	return r;
}

INT32 kdrv_videodec_jpeg_set(UINT32 handle, KDRV_VDODEC_SET_PARAM_ID parm_id, VOID *param)
{
	unsigned long flags;

	if (parm_id == VDODEC_SET_CB_FUNC) {
		spin_lock_irqsave(&chn_lock, flags);
		dec_cb = param;
		spin_unlock_irqrestore(&chn_lock, flags);
		return 0;
	}
	if ((u32)parm_id == VDODEC_SET_YUV422_WORKBUF || (u32)parm_id == VDODEC_RELEASE_YUV422_WORKBUF)
		return jpg_workbuf(handle, (u32)parm_id, param);
	jpg_err("[DEC][0x%x] set fail, parm_id %d\n", handle, parm_id);
	return -1;
}
EXPORT_SYMBOL(kdrv_videodec_jpeg_set);

INT32 kdrv_videodec_jpeg_get(UINT32 handle, KDRV_VDODEC_GET_PARAM_ID parm_id, VOID *param)
{
	struct jpg_hdr_info h;
	KDRV_VDOJPGD_SHIFT *s;
	KDRV_VDOJPGE_CHIP_INFO *ci;

	if (!param)
		return -1;
	switch ((u32)parm_id) {
	case VDODEC_GET_JPEG_CHIP_INFO:
		ci = param;
		ci->chip = jdev ? 1 : 0;
		ci->engine = 1;
		ci->chan = (UINT8)jpeg_dec_max_chn;
		return 0;
	case VDODEC_GET_JPEG_SHIFT_OFFSET:
		s = param;
		if (!s->bs_addr_va || !s->bs_size ||
		    jpg_parse_header((const u8 *)(uintptr_t)s->bs_addr_va, s->bs_size, &h))
			return -1;
		s->offset = (4 - ((h.header_len + s->bs_addr_pa) & 3)) & 3;
		return 0;
	default:
		jpg_err("[DEC][0x%x] get fail, parm_id %d\n", handle, parm_id);
		return -1;
	}
}
EXPORT_SYMBOL(kdrv_videodec_jpeg_get);

/* how much of a wrapped bitstream is joined to parse its header */
#define JPG_HDR_PREFIX		(16 * 1024)

static void jpg_sw_work(struct work_struct *w)
{
	struct jpg_dev *d = container_of(w, struct jpg_dev, sw_work);
	JPEG_SW_DEC_FUNC *f;
	unsigned long flags;
	struct jpg_job *j;
	JpgSWDec sd;
	u8 *joined;
	int r;

	for (;;) {
		spin_lock_irqsave(&d->lock, flags);
		j = list_first_entry_or_null(&d->sw_queue, struct jpg_job, node);
		if (j)
			list_del(&j->node);
		spin_unlock_irqrestore(&d->lock, flags);
		if (!j)
			return;
		spin_lock_irqsave(&chn_lock, flags);
		f = sw_dec;
		spin_unlock_irqrestore(&chn_lock, flags);
		memset(&sd, 0, sizeof(sd));
		sd.uv_swap = jpeg_dec_uv_swap;
		sd.jpeg_hdr_addr = (unsigned char *)(uintptr_t)j->dp.bs_addr_va;
		sd.bs_size = j->dp.bs_size[0];
		joined = NULL;
		if (j->seg1_va) {
			/* a bitstream that wraps the ring buffer: decode a joined copy */
			u32 total = j->dp.bs_size[0] + j->dp.bs_size[1];

			joined = vmalloc(total);
			if (joined)
				jpg_bs_join(joined, total,
					    (const u8 *)(uintptr_t)j->dp.bs_addr_va, j->dp.bs_size[0],
					    (const u8 *)j->seg1_va, j->dp.bs_size[1], 0);
			else
				f = NULL;	/* fails the picture */
			sd.jpeg_hdr_addr = joined;
			sd.bs_size = total;
		}
		sd.yuv_addr_va = (unsigned char *)(uintptr_t)j->dp.y_addr_va;
		sd.raw_size = j->dp.raw_size;
		r = f && f->jpg_sw_dec ? f->jpg_sw_dec(&sd) : -1;
		vfree(joined);
		if (!r && sd.error_type)
			r = -1;
		if (!r)
			jpg_sync_va(j->dp.y_addr_va, j->dp.raw_size, VOS_DMA_TO_DEVICE);
		j->status = r ? -EIO : 0;
		j->dres.status = r ? KDRV_VDOJPGE_FAIL : 0;
		j->dres.job_id = j->dp.job_id;
		j->dres.width = sd.img_width;
		j->dres.height = sd.img_height;
		j->dres.bg_width = sd.bg_width;
		j->dres.bg_height = sd.bg_height;
		j->dres.dst_fmt = 4;
		spin_lock_irqsave(&d->lock, flags);
		if (r) {
			d->cnt_fail++;
		} else {
			d->cnt_done++;
			d->cnt_sw_dec++;
		}
		spin_unlock_irqrestore(&d->lock, flags);
		jpg_complete(j);
	}
}

/*
 * Decode one JPEG (KDRV_VDOJPGD_PARAM) into y_addr: YUV420 semi-planar,
 * line offset ALIGN64(width), CbCr at c_addr (CrCb with jpeg_dec_uv_swap).
 * Baseline 4:2:0 with Cb and Cr on the same tables, in one segment whose
 * scan starts word aligned, goes to the engine; the rest, and what the
 * engine fails on, to the software decoder. With a callback set it
 * returns once queued; otherwise it waits (process context).
 */
INT32 kdrv_videodec_jpeg_trigger(UINT32 handle, VOID *p_param, VOID *p_user_data)
{
	DECLARE_COMPLETION_ONSTACK(done);
	KDRV_VDOJPGD_PARAM *p = p_param;
	struct jpg_dev *d = jdev;
	struct jpg_hdr_info h;
	unsigned long flags;
	struct jpg_job *j;
	int status = 0;
	bool sync = false, hw;
	uintptr_t seg1_va;
	u64 need;
	u32 chn, r;

	if (!dec_id_ok(handle, &chn) || !p || !d) {
		jpg_err("id 0x%x is not jpeg decode\n", handle);
		return -1;
	}
	if (!p->bs_addr_va || !p->bs_size[0] || !p->y_addr) {
		jpg_err("job %u: no bitstream or output\n", p->job_id);
		return -1;
	}
	seg1_va = 0;
	if (p->bs_addr[1] && p->bs_size[1]) {
		/*
		 * The JPEG wraps the ring buffer: segment 1 is its start, in the
		 * same mapping as segment 0. Parse the header from a joined prefix
		 * (it may itself be split); the decode joins the whole picture.
		 */
		u32 n;
		u8 *pre;

		seg1_va = jpg_seg1_va(p->bs_addr_va, p->bs_addr[0], p->bs_size[0], p->bs_addr[1],
				      p->bs_size[1]);
		if (!seg1_va || !jpg_va_maps(seg1_va, p->bs_addr[1], p->bs_size[1])) {
			jpg_err("job %u: second bitstream segment 0x%x+0x%x is not in segment 0's mapping\n",
				p->job_id, p->bs_addr[1], p->bs_size[1]);
			return -1;
		}
		pre = kmalloc(JPG_HDR_PREFIX, GFP_ATOMIC);
		if (!pre)
			return -1;
		n = jpg_bs_join(pre, JPG_HDR_PREFIX, (const u8 *)(uintptr_t)p->bs_addr_va,
				p->bs_size[0], (const u8 *)seg1_va, p->bs_size[1], JPG_HDR_PREFIX);
		r = n ? jpg_parse_header(pre, n, &h) : 1;
		kfree(pre);
	} else {
		r = jpg_parse_header((const u8 *)(uintptr_t)p->bs_addr_va, p->bs_size[0], &h);
	}
	if (r) {
		jpg_err("job %u: header error 0x%x\n", p->job_id, r);
		return -1;
	}
	p->width = h.width;
	p->height = h.height;
	p->yuv_fmt = h.fmt == JPG_FMT_420 ? 4 : 1;
	/* the whole output in the buffer, and in the 32-bit address space */
	need = jpg_dec_out_size(&h);
	if (!p->y_addr_va || need > p->raw_size || p->y_addr + need > 0x100000000ull) {
		jpg_err("job %u: output pa 0x%x va 0x%lx, %u bytes for %ux%u (needs %llu)\n",
			p->job_id, p->y_addr, p->y_addr_va, p->raw_size, h.width, h.height, need);
		return -1;
	}
	p->c_addr = p->y_addr + ((h.width + 63) & ~63u) * ((h.height + 15) & ~15u);
	hw = jpeg_hw_decode && !seg1_va && !jpg_dec_hw_refuses(&h) &&
	     !((p->bs_addr[0] + h.header_len) & 3);
	spin_lock_irqsave(&chn_lock, flags);
	if (!hw && !sw_dec) {
		spin_unlock_irqrestore(&chn_lock, flags);
		jpg_err("job %u: %ux%u fmt %u: not one for the engine, and no software decoder "
			"registered (kdrv_jpgdec)\n", p->job_id, h.width, h.height, h.fmt);
		return -1;
	}
	spin_unlock_irqrestore(&chn_lock, flags);
	j = kzalloc(sizeof(*j), GFP_ATOMIC);
	if (!j)
		return -1;
	j->type = JOB_DEC;
	j->id = handle;
	j->chn = chn;
	j->dp = *p;
	j->seg1_va = seg1_va;
	j->hi = h;
	j->user_data = p_user_data;
	spin_lock_irqsave(&chn_lock, flags);
	j->cb = dec_cb;
	spin_unlock_irqrestore(&chn_lock, flags);
	if (!j->cb || !j->cb->callback) {
		if (in_interrupt() || irqs_disabled()) {
			kfree(j);
			return -1;
		}
		j->cb = NULL;
		j->sync = &done;
		j->sync_status = &status;
		sync = true;
	}
	if (hw) {
		r = jpg_queue(j);
		if (r) {
			jpg_err("job %u: cannot queue (%d)\n", p->job_id, r);
			kfree(j);
			return -1;
		}
	} else {
		spin_lock_irqsave(&d->lock, flags);
		d->cnt_put++;
		list_add_tail(&j->node, &d->sw_queue);
		spin_unlock_irqrestore(&d->lock, flags);
		queue_work(d->wq, &d->sw_work);
	}
	if (!sync)
		return 0;
	wait_for_completion(&done);	/* the decoder itself bounds this */
	kfree(j);
	return status ? -1 : 0;
}
EXPORT_SYMBOL(kdrv_videodec_jpeg_trigger);

/* ---- engine-level exports ---- */

static bool io_ok(unsigned long io_addr)
{
	return jdev && io_addr == (unsigned long)(uintptr_t)jdev->base;
}

INT32 jpeg_open(UINT32 chip, UINT32 engine, unsigned long io_addr)
{
	return chip == 0 && engine == 0 && io_ok(io_addr) ? 0 : E_SYS;
}
EXPORT_SYMBOL(jpeg_open);

INT32 jpeg_close(UINT32 chip, UINT32 engine, unsigned long io_addr)
{
	return chip == 0 && engine == 0 && io_ok(io_addr) ? 0 : E_SYS;
}
EXPORT_SYMBOL(jpeg_close);

UINT32 jpeg_get_bssize(unsigned long io_addr)
{
	if (!io_ok(io_addr))
		return 0;
	if (jrd(jdev, JPG_CTRL) & JPG_CTRL_ACT)
		return jrd(jdev, JPG_BS_CURADR) - jrd(jdev, JPG_BS_STADR);
	return jrd(jdev, JPG_BS_CODECLEN);
}
EXPORT_SYMBOL(jpeg_get_bssize);

void jpeg_get_brcinfo(UINT32 *p_rho, unsigned long io_addr)
{
	int i;

	for (i = 0; i < 7 && p_rho; i++)
		p_rho[i] = io_ok(io_addr) ? jrd(jdev, JPG_RHO_FIRST + 4 * i) : 0;
}
EXPORT_SYMBOL(jpeg_get_brcinfo);

INT32 jpeg_set_config(UINT32 cfg_id, UINT32 value)
{
	switch (cfg_id) {
	case JPEG_CONFIG_ID_CHECK_DMA_IDLE:
		check_dma_idle = value == 1;
		return 0;
	case JPEG_CONFIG_ID_FREQ:
		/* 320 MHz, anything else 240 MHz (the vendor's rounding) */
		/* recorded only: the clock framework's rate is left alone */
		if (jdev)
			jdev->freq_mhz = value == 320 ? 320 : 240;
		return 0;
	default:
		jpg_err("not supported id (%u)\n", cfg_id);
		return E_NOSPT;
	}
}
EXPORT_SYMBOL(jpeg_set_config);

UINT32 jpeg_get_config(UINT32 cfg_id)
{
	switch (cfg_id) {
	case JPEG_CONFIG_ID_CHECK_DMA_IDLE:
		return check_dma_idle;
	case JPEG_CONFIG_ID_FREQ:
		return jdev ? jdev->freq_mhz : 0;
	case JPEG_CONFIG_ID_IOADDR:
		/* a pointer: answerable in 32 bits only in AArch32 */
		return jdev && sizeof(void *) == sizeof(UINT32) ? (UINT32)(uintptr_t)jdev->base : 0;
	default:
		return 0;
	}
}
EXPORT_SYMBOL(jpeg_get_config);

/* ---- /proc/kdrv_jpeg ---- */

static int proc_help_show(struct seq_file *m, void *v)
{
	seq_puts(m, "/proc/kdrv_jpeg (open_kdrv_jpg)\n"
		 "  dbglevel     r/w  jpeg_debug_level (0..5)\n"
		 "  job          r/w  queued jobs and counters; echo [chip] (99: all)\n"
		 "  rc           r    rate control state of the open encode channels\n"
		 "  timeout      r/w  engine timeout, ms\n"
		 "  utilization  r/w  engine busy %; echo [period in s]\n"
		 "  gating_en    r/w  1: clock off while idle\n"
		 "  sim          r/w  vendor self-test patterns (not supported)\n");
	return 0;
}

static ssize_t proc_get_uint(const char __user *buf, size_t len, u32 *val)
{
	char s[24];

	if (!len || len >= sizeof(s))
		return -EINVAL;
	if (copy_from_user(s, buf, len))
		return -EFAULT;
	s[len] = 0;
	if (kstrtou32(strim(s), 0, val))
		return -EINVAL;
	return len;
}

static int proc_level_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%d\n", jpeg_debug_level);
	return 0;
}

static ssize_t proc_level_write(struct file *f, const char __user *buf, size_t len, loff_t *off)
{
	u32 v;
	ssize_t r = proc_get_uint(buf, len, &v);

	if (r > 0)
		jpeg_debug_level = v;
	return r;
}

static int proc_timeout_show(struct seq_file *m, void *v)
{
	seq_printf(m, "timeout %u ms (timeouts %u, frame end found at timeout %u)\n"
		   "usage: echo [ms] > /proc/kdrv_jpeg/timeout\n",
		   timeout_ms, jdev ? jdev->cnt_timeout : 0, timeout_check_framend_ok);
	return 0;
}

static ssize_t proc_timeout_write(struct file *f, const char __user *buf, size_t len, loff_t *off)
{
	u32 v;
	ssize_t r = proc_get_uint(buf, len, &v);

	if (r > 0) {
		if (v < 10 || v > 60000)
			return -EINVAL;
		timeout_ms = v;
	}
	return r;
}

static int proc_gating_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%d\n", gating_en);
	return 0;
}

static ssize_t proc_gating_write(struct file *f, const char __user *buf, size_t len, loff_t *off)
{
	unsigned long flags;
	u32 v;
	ssize_t r = proc_get_uint(buf, len, &v);

	if (r > 0) {
		gating_en = !!v;
		if (jdev) {
			spin_lock_irqsave(&jdev->lock, flags);
			jpg_clk(jdev, !gating_en || jdev->cur);
			spin_unlock_irqrestore(&jdev->lock, flags);
		}
	}
	return r;
}

static int proc_util_show(struct seq_file *m, void *v)
{
	if (jdev)
		seq_printf(m, "chip%d/eng%d: HW Utilization Period=%d(sec) Utilization=%d\n",
			   0, 0, jdev->util_period, jdev->util_last);
	return 0;
}

static ssize_t proc_util_write(struct file *f, const char __user *buf, size_t len, loff_t *off)
{
	u32 v;
	ssize_t r = proc_get_uint(buf, len, &v);

	if (r > 0 && jdev) {
		if (!v || v > 3600)
			return -EINVAL;
		jdev->util_period = v;
	}
	return r;
}

static int proc_job_show(struct seq_file *m, void *v)
{
	struct jpg_dev *d = jdev;
	unsigned long flags;
	struct jpg_job *j;

	if (!d)
		return 0;
	spin_lock_irqsave(&d->lock, flags);
	seq_printf(m, "chip %u: put %u done %u fail %u timeout %u reset %u\n", proc_job_chip,
		   d->cnt_put, d->cnt_done, d->cnt_fail, d->cnt_timeout, d->cnt_reset);
	seq_printf(m, "decode: engine %u software %u engine->software %u\n", d->cnt_hw_dec,
		   d->cnt_sw_dec, d->cnt_hw_fallback);
	if (wkbuf_size)
		seq_printf(m, "yuv422 work buffer: pa 0x%lx size %u (unused: 4:2:2 decodes in software)\n",
			   wkbuf_pa, wkbuf_size);
	seq_puts(m, "state  type chn job_id   size\n");
	if (d->cur && d->cur->type == JOB_DEC)
		seq_printf(m, "run    dec  %3u %8u %ux%u\n", d->cur->chn, d->cur->dp.job_id,
			   d->cur->hi.width, d->cur->hi.height);
	else if (d->cur)
		seq_printf(m, "run    enc  %3u %8u %ux%u q%u\n", d->cur->chn, d->cur->ep.job_id,
			   d->cur->ep.encode_width, d->cur->ep.encode_height, d->cur->quality);
	list_for_each_entry(j, &d->queue, node)
		if (j->type == JOB_DEC)
			seq_printf(m, "queued dec  %3u %8u %ux%u\n", j->chn, j->dp.job_id,
				   j->hi.width, j->hi.height);
		else
			seq_printf(m, "queued enc  %3u %8u %ux%u\n", j->chn, j->ep.job_id,
				   j->ep.encode_width, j->ep.encode_height);
	list_for_each_entry(j, &d->sw_queue, node)
		seq_printf(m, "queued dec  %3u %8u\n", j->chn, j->dp.job_id);
	spin_unlock_irqrestore(&d->lock, flags);
	seq_puts(m, "usage: echo [chip] > /proc/kdrv_jpeg/job ([chip] = 99: means dump all job)\n");
	return 0;
}

static ssize_t proc_job_write(struct file *f, const char __user *buf, size_t len, loff_t *off)
{
	u32 v;
	ssize_t r = proc_get_uint(buf, len, &v);

	if (r > 0)
		proc_job_chip = v == 99 ? 0 : v;
	return r;
}

static int proc_rc_show(struct seq_file *m, void *v)
{
	unsigned long flags;
	struct jpg_rc *rc;
	u32 i;

	if (!enc_chn || !jdev)
		return 0;
	seq_puts(m, "chn en vbr  qp  min max   bitrate  fps     q  state target  last  byterate\n");
	spin_lock_irqsave(&jdev->lock, flags);
	for (i = 0; i < jpeg_enc_max_chn; i++) {
		if (!enc_chn[i].active)
			continue;
		rc = &enc_chn[i].rc;
		seq_printf(m, "%3u %2u %3u %3u %4u %3u %9u %3u/%-3u %3u  %-5s %6u %6u %9u\n",
			   i, rc->enable, rc->vbr_mode, rc->base_qp, rc->min_q, rc->max_q,
			   rc->bitrate, rc->fr_base, rc->fr_incr, enc_chn[i].quality,
			   !rc->enable ? "fix" : rc->vbr_mode && !rc->vbr_cbr ? "vbr" : "cbr",
			   rc->target, rc->last_size, rc->byterate);
	}
	spin_unlock_irqrestore(&jdev->lock, flags);
	return 0;
}

static int proc_sim_show(struct seq_file *m, void *v)
{
	seq_puts(m, "ENC: echo 0 [pat type] [rot] [osg] [restart] > /proc/kdrv_jpeg/sim\n"
		 "DEC: echo 1 [pat type] > /proc/kdrv_jpeg/sim\n"
		 "(the vendor's file-based self-test; not supported by open_kdrv_jpg)\n");
	return 0;
}

static ssize_t proc_sim_write(struct file *f, const char __user *buf, size_t len, loff_t *off)
{
	return -EOPNOTSUPP;
}

#define JPG_PROC_FOPS(name, show, write) \
static int name##_open(struct inode *i, struct file *f) \
{ \
	return single_open(f, show, NULL); \
} \
static const struct proc_ops name##_ops = { \
	.proc_open = name##_open, \
	.proc_read = seq_read, \
	.proc_lseek = seq_lseek, \
	.proc_release = single_release, \
	.proc_write = write, \
}

JPG_PROC_FOPS(nvt_jpg_proc_help, proc_help_show, NULL);
JPG_PROC_FOPS(nvt_jpg_proc_sim, proc_sim_show, proc_sim_write);
JPG_PROC_FOPS(nvt_jpg_proc_level, proc_level_show, proc_level_write);
JPG_PROC_FOPS(nvt_jpg_proc_util, proc_util_show, proc_util_write);
JPG_PROC_FOPS(nvt_jpg_proc_job, proc_job_show, proc_job_write);
JPG_PROC_FOPS(nvt_jpg_proc_timeout, proc_timeout_show, proc_timeout_write);
JPG_PROC_FOPS(nvt_jpg_proc_gating, proc_gating_show, proc_gating_write);
JPG_PROC_FOPS(nvt_jpg_proc_rc, proc_rc_show, NULL);

static int jpg_proc_init(struct jpg_dev *d)
{
	static const struct {
		const char *name;
		const struct proc_ops *ops;
	} files[] = {
		{ "help", &nvt_jpg_proc_help_ops },
		{ "sim", &nvt_jpg_proc_sim_ops },
		{ "dbglevel", &nvt_jpg_proc_level_ops },
		{ "utilization", &nvt_jpg_proc_util_ops },
		{ "job", &nvt_jpg_proc_job_ops },
		{ "timeout", &nvt_jpg_proc_timeout_ops },
		{ "gating_en", &nvt_jpg_proc_gating_ops },
		{ "rc", &nvt_jpg_proc_rc_ops },
	};
	unsigned int i;

	d->proc = proc_mkdir("kdrv_jpeg", NULL);
	if (!d->proc)
		return -ENOMEM;
	for (i = 0; i < ARRAY_SIZE(files); i++) {
		if (!proc_create(files[i].name, 0644, d->proc, files[i].ops)) {
			proc_remove(d->proc);
			d->proc = NULL;
			return -ENOMEM;
		}
	}
	return 0;
}

/* ---- platform driver ---- */

static struct clk *jpg_get_clk(struct device *dev, const char *name)
{
	struct clk *c = devm_clk_get(dev, name);

	if (IS_ERR(c)) {
		dev_warn(dev, "no clock \"%s\" (%ld), running without it\n", name, PTR_ERR(c));
		return NULL;
	}
	if (clk_prepare(c)) {
		dev_warn(dev, "cannot prepare clock \"%s\"\n", name);
		return NULL;
	}
	return c;
}

static int nvt_jpg_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct resource *res;
	struct jpg_dev *d;
	u32 chip = 0;
	int r;

	if (jdev)
		return -EBUSY;
	of_property_read_u32(dev->of_node, "device-id", &chip);
	if (chip) {
		dev_err(dev, "device-id %u: only chip 0 is supported\n", chip);
		return -EINVAL;
	}
	d = devm_kzalloc(dev, sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;
	d->dev = dev;
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	d->base = devm_ioremap_resource(dev, res);
	if (IS_ERR(d->base))
		return PTR_ERR(d->base);
	d->irq = platform_get_irq(pdev, 0);
	if (d->irq < 0)
		return d->irq;
	spin_lock_init(&d->lock);
	INIT_LIST_HEAD(&d->queue);
	INIT_LIST_HEAD(&d->sw_queue);
	INIT_WORK(&d->done_work, jpg_done_work);
	INIT_DELAYED_WORK(&d->timeout_work, jpg_timeout_work);
	INIT_WORK(&d->sw_work, jpg_sw_work);
	d->util_period = 1;
	d->util_start = ktime_get_ns();
	d->freq_mhz = 240;
	d->wq = alloc_ordered_workqueue("kdrv_jpg", WQ_HIGHPRI);
	if (!d->wq)
		return -ENOMEM;

	/* clocks: the engine's ("f0320000.jpeg", parent fix480m) and the APB one */
	d->clk = jpg_get_clk(dev, dev_name(dev));
	d->pclk = jpg_get_clk(dev, "jpeg_pclk");
	if (d->clk) {
		struct clk *src = clk_get(NULL, "fix480m");

		if (!IS_ERR(src)) {
			if (clk_set_parent(d->clk, src))
				dev_warn(dev, "cannot set the clock source to fix480m\n");
			clk_put(src);
		}
	}
	jpg_clk(d, true);
	jwr(d, JPG_INT_EN, 0);
	jwr(d, JPG_INT_STA, 0xffffffff);
	r = jpg_swreset(d);
	if (r)
		dev_warn(dev, "engine does not come out of reset\n");

	r = devm_request_irq(dev, d->irq, jpg_isr, 0, "kdrv_jpg", d);
	if (r)
		goto err;
	r = jpg_proc_init(d);
	if (r) {
		dev_err(dev, "failed in creating proc.\n");
		goto err;
	}
	if (gating_en)
		jpg_clk(d, false);
	platform_set_drvdata(pdev, d);
	jdev = d;
	dev_info(dev, "chip_id:0, 1 engine, version 0x%08x, irq %d, %u enc / %u dec channels\n",
		 jrd(d, JPG_VERSION), d->irq, jpeg_enc_max_chn, jpeg_dec_max_chn);
	return 0;
err:
	jpg_clk(d, false);
	destroy_workqueue(d->wq);
	if (d->clk)
		clk_unprepare(d->clk);
	if (d->pclk)
		clk_unprepare(d->pclk);
	return r;
}

static int nvt_jpg_remove(struct platform_device *pdev)
{
	struct jpg_dev *d = platform_get_drvdata(pdev);
	unsigned long flags;
	LIST_HEAD(done);
	struct jpg_job *j, *t;

	proc_remove(d->proc);
	/* fail what is still queued, stop the engine */
	spin_lock_irqsave(&d->lock, flags);
	jdev = NULL;
	if (d->cur) {
		jpg_hw_reset(d);
		jpg_finish_enc(d, d->cur, -ECANCELED);
		list_add_tail(&d->cur->node, &done);
		d->cur = NULL;
	}
	list_for_each_entry_safe(j, t, &d->queue, node) {
		list_del(&j->node);
		jpg_finish_enc(d, j, -ECANCELED);
		list_add_tail(&j->node, &done);
	}
	jwr(d, JPG_INT_EN, 0);
	spin_unlock_irqrestore(&d->lock, flags);
	devm_free_irq(&pdev->dev, d->irq, d);
	cancel_delayed_work_sync(&d->timeout_work);
	cancel_work_sync(&d->done_work);
	flush_work(&d->sw_work);
	jpg_complete_list(&done);
	destroy_workqueue(d->wq);
	jpg_clk(d, false);
	if (d->clk)
		clk_unprepare(d->clk);
	if (d->pclk)
		clk_unprepare(d->pclk);
	return 0;
}

static const struct of_device_id nvt_jpg_of_match[] = {
	{ .compatible = "nvt,kdrv_jpg" },
	{ }
};
MODULE_DEVICE_TABLE(of, nvt_jpg_of_match);

static struct platform_driver nvt_jpg_driver = {
	.probe = nvt_jpg_probe,
	.remove = nvt_jpg_remove,
	.driver = {
		.name = "kdrv_jpg",
		.of_match_table = nvt_jpg_of_match,
	},
};

static int __init nvt_jpg_module_init(void)
{
	int r;

	if (!jpeg_enc_max_chn || jpeg_enc_max_chn > 255 ||
	    !jpeg_dec_max_chn || jpeg_dec_max_chn > 255) {
		pr_err("kdrv_jpg: jpeg_enc_max_chn / jpeg_dec_max_chn must be 1..255\n");
		return -EINVAL;
	}
	enc_chn = kcalloc(jpeg_enc_max_chn, sizeof(*enc_chn), GFP_KERNEL);
	dec_chn = kcalloc(jpeg_dec_max_chn, sizeof(*dec_chn), GFP_KERNEL);
	if (!enc_chn || !dec_chn) {
		r = -ENOMEM;
		goto err;
	}
	r = platform_driver_register(&nvt_jpg_driver);
	if (r)
		goto err;
	pr_info("JPEG kdrv version: open_kdrv_jpg (vendor 0.3.47.1 interface)\n");
	return 0;
err:
	kfree(enc_chn);
	kfree(dec_chn);
	enc_chn = NULL;
	dec_chn = NULL;
	return r;
}

static void __exit nvt_jpg_module_exit(void)
{
	platform_driver_unregister(&nvt_jpg_driver);
	kfree(enc_chn);
	kfree(dec_chn);
	enc_chn = NULL;
	dec_chn = NULL;
}

module_init(nvt_jpg_module_init);
module_exit(nvt_jpg_module_exit);

MODULE_AUTHOR("OpenIPC");
MODULE_DESCRIPTION("jpg driver (open replacement of kdrv_jpg.ko for NA51103)");
MODULE_LICENSE("GPL");
