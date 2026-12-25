// SPDX-License-Identifier: GPL-2.0
/*
 * open_kdrv_venc: driver for the NA51103 H.264 / H.265 encoder
 * ("nvt,venc", 0xF0500000, irq 7), the open replacement for the vendor's
 * hdal/kdrv_videoenc/kdrv_venc.ko.  It implements the kdrv_videoenc_*
 * API (include/kdrv_videoenc/kdrv_videoenc.h) that kflow_videoenc uses,
 * and the rate control hook table nvt_vencrc fills (rc_cb_init).
 *
 * Pictures are queued by kdrv_videoenc_trigger() and coded one at a time
 * by an ordered workqueue: the channel logic (venc_codec.c) writes the
 * parameter sets, slice header, BSDMA list and register image; the image
 * goes to the engine directly or through a one-job link list
 * (h26x_enc_link_list); the interrupt wakes the worker, which reads the
 * report, updates rate control and calls the channel's callback with no
 * lock held.  The register interface is in docs/h26x-enc.md.
 */
#include <linux/seq_file.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/sched/clock.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <kwrap/cpu.h>
#include "venc_drv.h"

/* the vendor's module parameters, with its defaults */
static unsigned int h26x_enc_set_info_pool = 1;
module_param(h26x_enc_set_info_pool, uint, 0444);
MODULE_PARM_DESC(h26x_enc_set_info_pool, "set info pool");
static unsigned int h26x_enc_auto_sleep_sram = 1;
module_param(h26x_enc_auto_sleep_sram, uint, 0444);
MODULE_PARM_DESC(h26x_enc_auto_sleep_sram, "auto sleep sram");
unsigned int h26x_enc_auto_gating_clock = 1;
module_param(h26x_enc_auto_gating_clock, uint, 0644);
MODULE_PARM_DESC(h26x_enc_auto_gating_clock, "auto gating clock");
static unsigned int h26xenc_max_ll_num = 2;
module_param(h26xenc_max_ll_num, uint, 0444);
MODULE_PARM_DESC(h26xenc_max_ll_num, "link list max num");
static unsigned int max_total_cam_ch = 8;
module_param(max_total_cam_ch, uint, 0444);
MODULE_PARM_DESC(max_total_cam_ch, "max act chn");
unsigned int h26x_enc_link_list = 1;
module_param(h26x_enc_link_list, uint, 0644);
MODULE_PARM_DESC(h26x_enc_link_list, "link list enable");
static unsigned int h26x_enc_max_chn = 12;
module_param(h26x_enc_max_chn, uint, 0444);
MODULE_PARM_DESC(h26x_enc_max_chn, "Max channel number");
static unsigned int h26x_enc_max_chip = 1;
module_param(h26x_enc_max_chip, uint, 0444);
MODULE_PARM_DESC(h26x_enc_max_chip, "Max chip number");
unsigned int h26x_enc_max_height = 1088;
module_param(h26x_enc_max_height, uint, 0444);
MODULE_PARM_DESC(h26x_enc_max_height, "Max frame height");
unsigned int h26x_enc_max_width = 1920;
module_param(h26x_enc_max_width, uint, 0444);
MODULE_PARM_DESC(h26x_enc_max_width, "Max frame width");
static unsigned int h26xe_clk;
module_param(h26xe_clk, uint, 0444);
MODULE_PARM_DESC(h26xe_clk, "encoder clock: MHz, or Hz above 100000 (380000000); 0: as set");

int venc_log_level = 2;

/* a picture that takes longer is given up (the engine is reset) */
#define VENC_JOB_TIMEOUT	msecs_to_jiffies(1000)
#define VENC_RESET_TIMEOUT_US	10000

struct venc_engine *venc_eng;
struct venc_chn *venc_chns;
unsigned int venc_max_chn;
static DEFINE_MUTEX(venc_open_lock);

/* rate control: nvt_vencrc fills the table; calls are made under the lock */
DEFINE_SPINLOCK(venc_rc_lock);
rc_cb venc_rc_table;

/* ---- registers ---- */

static inline u32 rd(u32 off)
{
	return readl(venc_eng->base + off);
}

static inline void wr(u32 off, u32 v)
{
	writel(v, venc_eng->base + off);
}

/* 0, or clk_prepare_enable()'s error: no clock handle is not one */
static int hw_clk(bool on)
{
	struct venc_engine *e = venc_eng;
	int ret;

	if (IS_ERR_OR_NULL(e->clk) || e->clk_on == on)
		return 0;
	if (on) {
		ret = clk_prepare_enable(e->clk);
		if (ret) {
			venc_err("clock enable failed\n");
			return ret;
		}
		e->clk_on = true;
	} else {
		clk_disable_unprepare(e->clk);
		e->clk_on = false;
	}
	return 0;
}

static bool int_pending(u32 mask)
{
	unsigned long flags;
	bool r;

	spin_lock_irqsave(&venc_eng->lock, flags);
	r = venc_eng->int_status & mask;
	spin_unlock_irqrestore(&venc_eng->lock, flags);
	return r;
}

/* software reset; true if the engine said it was done */
static bool hw_reset(void)
{
	unsigned long flags;
	unsigned int us;

	spin_lock_irqsave(&venc_eng->lock, flags);
	venc_eng->int_status = 0;
	spin_unlock_irqrestore(&venc_eng->lock, flags);
	wr(VENC_INT, INT_ALL);
	wr(VENC_INT_EN, rd(VENC_INT_EN) | INT_SWRST);
	wr(VENC_CTRL, rd(VENC_CTRL) | CTRL_SWRST);
	/* the interrupt handler may take the flag first */
	for (us = 0; us < VENC_RESET_TIMEOUT_US; us += 10) {
		if ((rd(VENC_INT) & INT_SWRST) || int_pending(INT_SWRST)) {
			wr(VENC_INT, INT_SWRST);
			return true;
		}
		udelay(10);
	}
	return false;
}

/* h26x_open's set-up */
static bool hw_init(void)
{
	bool ok;

	wr(VENC_CTRL, rd(VENC_CTRL) | CTRL_CHKSUM_EN | CTRL_CLK_EN | CTRL_PCLK_EN);
	/* SRAM: 50 cycles, no light sleep, no sleep down */
	wr(VENC_SRAM_CFG, (rd(VENC_SRAM_CFG) & 0x9fff0000) | 50);
	/* link list: 0x10 dummy writes, timeout 5000 */
	wr(VENC_LL_CFG, 0x13881000);
	wr(VENC_LL_ADDR, 0);
	wr(VENC_INT_EN, INT_EN_OPEN);
	ok = hw_reset();
	wr(VENC_INT, INT_ALL);
	return ok;
}

static irqreturn_t venc_isr(int irq, void *data)
{
	struct venc_engine *e = data;
	u32 st = rd(VENC_INT);

	if (!st)
		return IRQ_NONE;
	wr(VENC_INT, st);
	spin_lock(&e->lock);
	e->int_status |= st;
	e->last_int = st;
	spin_unlock(&e->lock);
	wake_up(&e->wait);
	return IRQ_HANDLED;
}


/*
 * Run one picture whose image is in the control block.  Returns the
 * interrupt status, 0 on a time-out.
 */
static u32 hw_run(struct venc_chn *ch)
{
	struct venc_engine *e = venc_eng;
	const u32 *img = (const u32 *)((u8 *)ch->ctl_va + VENC_CTL_IMG);
	u32 done = INT_FINISH | INT_ERR | INT_TIMEOUT | INT_FRAME_TIMEOUT |
		   INT_BSOUT_FULL | INT_FBC_ERR;
	unsigned long flags;
	u32 st, i;

	spin_lock_irqsave(&e->lock, flags);
	e->int_status = 0;
	spin_unlock_irqrestore(&e->lock, flags);

	wr(VENC_INT, INT_ALL);
	wr(VENC_SRAM_CFG, rd(VENC_SRAM_CFG) | SRAM_LOAD);
	if (h26x_enc_link_list) {
		u32 *ll = (u32 *)((u8 *)ch->ctl_va + VENC_CTL_LL);

		venc_ll_build(ll, img, ch->id, ch->ctl_pa + VENC_CTL_REPORT, 0);
		memset((u8 *)ch->ctl_va + VENC_CTL_REPORT, 0,
		       VENC_REPORT_WORDS * 4);
		wmb();
		wr(VENC_INT_EN, INT_EN_JOB);
		wr(VENC_LL_ADDR, ch->ctl_pa + VENC_CTL_LL);
		wr(VENC_LL_CFG, (rd(VENC_LL_CFG) & ~0xffu) | 1);
	} else {
		wr(VENC_LL_ADDR, 0);
		for (i = 0; i < VENC_IMG_WORDS; i++)
			wr(VENC_IMG_START + 4 * i, img[i]);
		wmb();
	}
	wr(VENC_CTRL, rd(VENC_CTRL) | CTRL_BSDMA_EN | CTRL_BSOUT_EN);
	e->busy_since = local_clock();
	wr(VENC_CTRL, rd(VENC_CTRL) | CTRL_START);

	wait_event_timeout(e->wait, int_pending(done), VENC_JOB_TIMEOUT);
	spin_lock_irqsave(&e->lock, flags);
	st = e->int_status;
	spin_unlock_irqrestore(&e->lock, flags);
	e->busy_ns += local_clock() - e->busy_since;
	if (!(st & done)) {
		e->timeouts++;
		return 0;
	}
	return st;
}

/* ---- rate control ---- */

rc_cb *rc_cb_init(void)
{
	return &venc_rc_table;
}
EXPORT_SYMBOL(rc_cb_init);

void rc_cb_release(void)
{
	unsigned long flags;
	unsigned int i;

	spin_lock_irqsave(&venc_rc_lock, flags);
	memset(&venc_rc_table, 0, sizeof(venc_rc_table));
	/* a later table starts each channel again */
	for (i = 0; venc_chns && i < venc_max_chn; i++)
		venc_chns[i].rc.valid = 0;
	spin_unlock_irqrestore(&venc_rc_lock, flags);
}
EXPORT_SYMBOL(rc_cb_release);

H26XEncRC *rc_cb_get_state(unsigned int chn)
{
	if (!venc_chns || chn >= venc_max_chn || !venc_chns[chn].used ||
	    !venc_chns[chn].inited)
		return NULL;
	return &venc_chns[chn].rc;
}
EXPORT_SYMBOL(rc_cb_get_state);

/* (re)start the channel's rate control from ch->rcp; caller holds ch->lock */
static void rc_restart(struct venc_chn *ch)
{
	unsigned long flags;

	spin_lock_irqsave(&venc_rc_lock, flags);
	memset(&ch->rc, 0, sizeof(ch->rc));
	if (venc_rc_table.h26xEnc_RcInit) {
		smp_rmb();
		venc_rc_table.h26xEnc_RcInit(&ch->rc, &ch->rcp);
	}
	spin_unlock_irqrestore(&venc_rc_lock, flags);
}

static u32 rc_prepare(struct venc_chn *ch, u32 type, u32 room)
{
	struct venc_ctx *c = &ch->ctx;
	H26XEncRCPreparePic pp;
	unsigned long flags;
	int qp = -1;

	memset(&pp, 0, sizeof(pp));
	pp.ucPicType = type == VENC_IDR_SLICE ? RC_IDR_SLICE :
		       type == VENC_I_SLICE ? RC_I_SLICE : RC_P_SLICE;
	pp.uiMaxFrameByte = room;
	venc_rc_hint(c, type, &pp.uiLTRFrame, &pp.uiSVCLayer);
	spin_lock_irqsave(&venc_rc_lock, flags);
	if (venc_rc_table.h26xEnc_RcInit) {
		smp_rmb();
		if (!ch->rc.valid)
			venc_rc_table.h26xEnc_RcInit(&ch->rc, &ch->rcp);
		qp = venc_rc_table.h26xEnc_RcPreparePicture(&ch->rc, &pp);
	}
	spin_unlock_irqrestore(&venc_rc_lock, flags);
	/* the target and frame level drive row-level rate control */
	c->rc_pred_bits = qp >= 0 && qp <= 51 ? pp.uiPredSize : 0;
	c->rc_level = pp.uiFrameLevel;
	if (qp < 0 || qp > 51)
		qp = type == VENC_P_SLICE ? ch->fix_p_qp : ch->fix_i_qp;
	return qp;
}

static void rc_update(struct venc_chn *ch, u32 type, u32 bytes, u32 qp,
		      u32 motion, KDRV_VDOENC_RESULT *res)
{
	H26XEncRCUpdatePic up;
	unsigned long flags;

	memset(&up, 0, sizeof(up));
	up.ucPicType = type == VENC_IDR_SLICE ? RC_IDR_SLICE :
		       type == VENC_I_SLICE ? RC_I_SLICE : RC_P_SLICE;
	up.uiFrameSize = bytes;
	up.uiAvgQP = qp;
	up.uiMotionRatio = motion;
	up.uiUpdate = 1;
	spin_lock_irqsave(&venc_rc_lock, flags);
	if (venc_rc_table.h26xEnc_RcInit && ch->rc.valid) {
		smp_rmb();
		venc_rc_table.h26xEnc_RcUpdatePicture(&ch->rc, &up);
		res->evbr_still_state = up.bEVBRStillFlag;
	}
	spin_unlock_irqrestore(&venc_rc_lock, flags);
}

/* ---- the worker ---- */

static void job_fail(struct venc_chn *ch, KDRV_VDOENC_FRAME *f)
{
	memset(&f->result, 0, sizeof(f->result));
	f->result.status = KDRV_VDOENC_FAIL;
	f->result.job_id = f->frame_id;
	f->result.vps_offset = f->result.sps_offset = -1;
	f->result.pps_offset = f->result.bs_offset = -1;
}

static int chn_retake(struct venc_chn *ch);

/* code one picture; fills f->result.  Caller holds ch->lock. */
static void job_code(struct venc_chn *ch, KDRV_VDOENC_FRAME *f)
{
	KDRV_VDOENC_PARAM *p = &f->param;
	KDRV_VDOENC_RESULT *res = &f->result;
	struct venc_ctx *c = &ch->ctx;
	struct venc_picinfo pi;
	struct venc_result vr;
	struct venc_io io;
	u32 type, qp, st;
	const u32 *rpt;
	static u32 rpt_regs[VENC_REPORT_WORDS];
	unsigned int i;

	job_fail(ch, f);
	if (!ch->inited) {
		venc_err("channel %u not set up\n", ch->id);
		return;
	}
	if (chn_retake(ch)) {
		if (printk_ratelimit())
			venc_err("channel %u: no reference pool buffer of %u bytes to code in\n",
				 ch->id, ch->pool_need);
		return;
	}
	memset(&io, 0, sizeof(io));
	io.src_y = p->y_addr;
	io.src_c = p->c_addr;
	io.src_y_lofs = p->y_line_offset;
	io.src_c_lofs = p->c_line_offset;
	io.src_cmpr = !!p->src_cmps_en;
	io.bs = p->bs_addr_pa;
	io.bs_size = p->bs_size;
	io.ctl_pa = ch->ctl_pa;
	io.ctl_va = ch->ctl_va;

	type = venc_next_type(c);
	qp = rc_prepare(ch, type, p->bs_size);
	if (venc_prepare(c, &io, type, qp, &pi)) {
		venc_err("channel %u: headers do not fit\n", ch->id);
		venc_done(c, type, 0);
		return;
	}
	wmb();
	st = hw_run(ch);
	if (!(st & INT_FINISH) || (st & (INT_ERR | INT_BSOUT_FULL))) {
		venc_eng->jobs_failed++;
		ch->errors++;
		venc_err("channel %u picture %u: %s (int 0x%08x)\n", ch->id,
			 c->pic_cnt, !st ? "time-out" :
			 (st & INT_BSOUT_FULL) ? "bitstream buffer full" : "error",
			 st);
		if (!hw_reset())
			venc_err("engine reset timed out\n");
		hw_init();
		venc_done(c, type, 0);
		return;
	}
	if (h26x_enc_link_list) {
		rpt = (const u32 *)((u8 *)ch->ctl_va + VENC_CTL_REPORT);
	} else {
		for (i = 0; i < VENC_REPORT_WORDS; i++)
			rpt_regs[i] = rd(VENC_REPORT + 4 * i);
		rpt = rpt_regs;
	}
	rmb();
	venc_report(c, rpt, pi.qp, &vr);
	venc_report_update(c, rpt, type);
	if (!vr.bs_len || vr.bs_len > p->bs_size) {
		venc_err("channel %u: bitstream length %u (buffer %u)\n",
			 ch->id, vr.bs_len, p->bs_size);
		venc_eng->jobs_failed++;
		ch->errors++;
		venc_done(c, type, 0);
		return;
	}
	venc_eng->jobs_done++;

	res->status = KDRV_VDOENC_OK;
	/* h26xenc_sync_job: key P pictures, and the layer counted from the top */
	res->slice_type = type != VENC_P_SLICE ? KDRV_VODENC_I_SLICE :
			  pi.kp ? KDRV_VODENC_KP_SLICE : KDRV_VODENC_P_SLICE;
	res->svc_layer = type != VENC_P_SLICE || pi.kp ? c->cfg.svc :
			 c->cfg.svc - pi.svc_label;
	res->bs_len = vr.bs_len;
	if (pi.seq_len) {
		res->vps_offset = pi.vps_len ? 0 : -1;
		res->sps_offset = pi.vps_len;
		res->pps_offset = pi.vps_len + pi.sps_len;
		res->bs_offset = pi.seq_len;
	} else {
		res->bs_offset = 0;
	}
	if (c->cfg.codec == VENC_CODEC_H264) {
		res->inter_mb_cnt = vr.inter;
		res->skip_mb_cnt = vr.skip;
		res->intra4_mb_cnt = vr.intra4;
		res->intra8_mb_cnt = vr.intra8;
		res->intra16_mb_cnt = vr.intra16;
	} else {
		res->intra32_cu_num = vr.intra32;
		res->intra16_cu_num = vr.intra16;
		res->intra8_cu_num = vr.intra8;
		res->inter64_cu_num = vr.cu64;
		res->inter32_cu_num = vr.cu32;
		res->inter16_cu_num = vr.cu16;
		res->skip_cu_num = vr.skip;
		res->merge_cu_num = vr.merge;
	}
	res->frame_qp = vr.avg_qp;
	res->motion_ratio = vr.motion_ratio;
	p->base_qp = pi.qp;
	p->frm_type = type == VENC_IDR_SLICE ? 3 : type == VENC_I_SLICE ? 2 : 0;
	rc_update(ch, type, vr.bs_len, vr.avg_qp, vr.motion_ratio, res);
	venc_done(c, type, 1);
	p->nxt_frm_type = venc_next_type(c) == VENC_IDR_SLICE ? 3 : 0;

	ch->frames++;
	ch->bytes += vr.bs_len;
	ch->last_qp = vr.avg_qp;
	ch->last_type = type;
	ch->last_len = vr.bs_len;
}

static bool chn_drop_pool(struct venc_chn *ch);

/*
 * A stop asked for (stop_pending): the channel's next picture is an IDR and
 * its reference pool buffers go back to the pool (h26xenc_stop). Caller
 * holds ch->lock; done once, by the first of stop_work and the worker.
 */
static void chn_apply_stop(struct venc_chn *ch)
{
	if (!xchg(&ch->stop_pending, 0))
		return;
	ch->ctx.force_idr = 1;
	chn_drop_pool(ch);
	venc_dbg("channel %u: stop\n", ch->id);
}

/*
 * Every stop asked for so far, done. wait: process context, no channel
 * lock held (waits for a channel's picture); else a channel whose lock is
 * taken is left for later.
 */
static void venc_apply_stops(bool wait)
{
	unsigned int i;

	for (i = 0; i < venc_max_chn; i++) {
		struct venc_chn *ch = &venc_chns[i];

		if (!READ_ONCE(ch->stop_pending))
			continue;
		if (wait)
			mutex_lock(&ch->lock);
		else if (!mutex_trylock(&ch->lock))
			continue;
		chn_apply_stop(ch);
		mutex_unlock(&ch->lock);
	}
}

static void venc_stop_work(struct work_struct *w)
{
	venc_apply_stops(true);
}

static void venc_work(struct work_struct *w)
{
	struct venc_engine *e = venc_eng;
	struct venc_job *job;
	struct venc_chn *ch;
	KDRV_VDOENC_CALLBACK_FUNC cb;
	unsigned long flags;

	for (;;) {
		spin_lock_irqsave(&e->lock, flags);
		job = list_first_entry_or_null(&e->queue, struct venc_job, node);
		if (job) {
			list_del(&job->node);
			e->queue_len--;
			e->busy = true;
		} else {
			e->busy = false;
		}
		spin_unlock_irqrestore(&e->lock, flags);
		if (!job)
			break;

		/*
		 * stop_work waits behind this loop (the queue is ordered):
		 * other channels' stops are done between pictures too
		 */
		venc_apply_stops(false);
		ch = &venc_chns[job->chn];
		mutex_lock(&ch->lock);
		chn_apply_stop(ch);	/* a stop asked before this picture */
		/* a clock that did not start again: the picture fails, not times out */
		if (ch->closing || (h26x_enc_auto_gating_clock && hw_clk(true)))
			job_fail(ch, job->frame);
		else
			job_code(ch, job->frame);
		cb = ch->cb;
		mutex_unlock(&ch->lock);
		spin_lock_irqsave(&e->lock, flags);
		ch->queued--;
		spin_unlock_irqrestore(&e->lock, flags);
		if (cb.callback)
			cb.callback(job->frame, &job->frame->result);
		kfree(job);
	}
}

/* ---- kdrv API ---- */

static struct venc_chn *chn_get(UINT32 id)
{
	if (!venc_eng || !venc_chns || id >= venc_max_chn || !venc_chns[id].used)
		return NULL;
	return &venc_chns[id];
}

INT32 kdrv_videoenc_open(UINT32 chip, UINT32 engine)
{
	unsigned int i;

	if (!venc_eng) {
		venc_err("no encoder\n");
		return -1;
	}
	if (chip >= h26x_enc_max_chip) {
		venc_err("chip %u\n", chip);
		return -1;
	}
	mutex_lock(&venc_open_lock);
	for (i = 0; i < venc_max_chn; i++) {
		struct venc_chn *ch = &venc_chns[i];

		if (ch->used)
			continue;
		mutex_lock(&ch->lock);
		ch->used = true;
		ch->inited = false;
		ch->closing = false;
		WRITE_ONCE(ch->stop_pending, 0);
		memset(&ch->cb, 0, sizeof(ch->cb));
		venc_overlay_defaults(&ch->ov);
		memset(ch->osg_win, 0, sizeof(ch->osg_win));
		memset(ch->mask_win, 0, sizeof(ch->mask_win));
		memcpy(&ch->osg_rgb, ch->ov.rgb2yuv, sizeof(ch->osg_rgb));
		memcpy(ch->mask_pal.pal_y, ch->ov.pal_y, 8);
		memcpy(ch->mask_pal.pal_cb, ch->ov.pal_cb, 8);
		memcpy(ch->mask_pal.pal_cr, ch->ov.pal_cr, 8);
		ch->mosaic.mosaic_blk_w = ch->mosaic.mosaic_blk_h = 16;
		ch->rowrc_given = ch->aq_given = false;
		ch->roi_given = ch->qpmap_given = false;
		memset(&ch->roi_set, 0, sizeof(ch->roi_set));
		memset(&ch->qpmap_set, 0, sizeof(ch->qpmap_set));
		memset(&ch->slice_set, 0, sizeof(ch->slice_set));
		memset(&ch->gdr_set, 0, sizeof(ch->gdr_set));
		memset(&ch->tmnr, 0, sizeof(ch->tmnr));
		venc_tmnr_defaults(&ch->tmnr);
		ch->frames = ch->errors = 0;
		ch->bytes = 0;
		mutex_unlock(&ch->lock);
		mutex_unlock(&venc_open_lock);
		venc_dbg("chip %u engine 0x%x: channel %u\n", chip, engine, i);
		return i;
	}
	mutex_unlock(&venc_open_lock);
	venc_err("no free channel (%u)\n", venc_max_chn);
	return -1;
}
EXPORT_SYMBOL(kdrv_videoenc_open);

static int ref_pool_grab(struct venc_chn *ch, u32 need, u8 *id, u32 *pa, u32 *size);
static void ref_pool_drop(struct venc_chn *ch, u8 id);
static int ref_pool_take(struct venc_chn *ch, u32 need, u32 n);
static void ref_pool_put(struct venc_chn *ch);

static void tmnr_free(struct venc_chn *ch)
{
	if (ch->pool_tmnr)
		ref_pool_drop(ch, ch->tmnr_id);
	else if (ch->tmnr_va)
		dma_free_coherent(venc_eng->dev, ch->tmnr_size, ch->tmnr_va,
				  ch->tmnr_pa);
	ch->pool_tmnr = false;
	ch->tmnr_va = NULL;
	ch->tmnr_pa = 0;
	ch->tmnr_size = 0;
	ch->tmnr.mot = ch->tmnr.y = ch->tmnr.c = 0;
}

/*
 * The TMNR buffer for the channel's set-up (h26xenc_start_job allocates it
 * when TMNR is on and frees it when off), sized as the vendor's for the
 * current reference compression (h26xEnc_queryTmnrPaBufSize(codec, w, h,
 * ref_cmpr, gray); on by default) -- libhdal's pool has buffers of that
 * size: sized uncompressed, a 1080p channel's needs a main stream's
 * frame-buffer slot. Turning compression off later reallocates it.
 * Caller holds ch->lock.
 */
static int tmnr_buffer(struct venc_chn *ch)
{
	const struct venc_cfg *c = &ch->ctx.cfg;
	size_t need;

	if (!ch->inited || !ch->tmnr.enable) {
		tmnr_free(ch);
		return 0;
	}
	need = venc_tmnr_size(c->codec, c->width, c->height, ch->tmnr.ref_cmpr,
			      c->gray);
	if (ch->tmnr_pa && ch->tmnr_size != need)
		tmnr_free(ch);
	if (!ch->tmnr_pa) {
		u32 pa, size;

		/*
		 * As the vendor's (allocate_buffer_from_mem_pool for TMNR):
		 * from libhdal's reference pool first, HDAL memory outside
		 * Linux, cleared through a mapping; 36 channels' TMNR buffers
		 * do not fit the NVRs' coherent DMA memory.
		 */
		if (!ref_pool_grab(ch, need, &ch->tmnr_id, &pa, &size)) {
			void *va = memremap(pa, need, MEMREMAP_WC);

			if (va) {
				memset(va, 0, need);
				memunmap(va);
			}
			ch->pool_tmnr = true;
			ch->tmnr_pa = pa;
			ch->tmnr_size = need;
		}
	}
	if (!ch->tmnr_pa) {
		ch->tmnr_va = dma_alloc_coherent(venc_eng->dev, need, &ch->tmnr_pa,
						 GFP_KERNEL | __GFP_NORETRY | __GFP_NOWARN);
		if (!ch->tmnr_va) {
			ch->tmnr_pa = 0;
			venc_err("channel %u: no memory for TMNR (%zu bytes), TMNR off\n",
				 ch->id, need);
			ch->tmnr.enable = 0;
			return -1;
		}
		memset(ch->tmnr_va, 0, need);
		ch->tmnr_size = need;
	}
	venc_tmnr_place(&ch->tmnr, c->codec, c->width, c->height, c->gray,
			ch->tmnr_pa);
	return 0;
}

/* h26xenc_set_tmnr_param: KDRV_VODENC_TMNR_PARAM into the vendor's block */
static void tmnr_from_kdrv(struct venc_tmnr *t, const KDRV_VODENC_TMNR_PARAM *k)
{
	unsigned int i;

	t->luma_dn = k->luma_dn_en;
	t->chroma_dn = k->chroma_dn_en;
	t->fcs_en = k->tmnr_fcs_en;
	t->y3d = k->nr_str_y_3d;
	t->y2d = k->nr_str_y_2d;
	t->c3d = k->nr_str_c_3d;
	t->c2d = k->nr_str_c_2d;
	t->blur = k->blur_str_y;
	t->cw2d = k->center_wzero_y_2d_en;
	t->cw3d = k->center_wzero_y_3d_en;
	t->small_vib = k->small_vibrat_supp_y_en;
	t->avoid_y = k->avoid_residue_th_y;
	t->avoid_c = k->avoid_residue_th_c;
	t->y_k1 = k->motion_level_th_y_k1;
	t->y_k2 = k->motion_level_th_y_k2;
	t->y_th2_k1 = k->motion_level_th2_y_k1;
	t->y_th2_k2 = k->motion_level_th2_y_k2;
	t->c_k1 = k->motion_level_th_c_k1;
	t->c_k2 = k->motion_level_th_c_k2;
	for (i = 0; i < 8; i++) {
		t->y_base[i] = k->y_base[i];
		t->y_coefa[i] = k->y_coefa[i];
		t->y_coefb[i] = k->y_coefb[i];
		t->y_std[i] = k->y_std[i];
		t->cb_mean[i] = k->cb_mean[i];
		t->cb_std[i] = k->cb_std[i];
		t->cr_mean[i] = k->cr_mean[i];
		t->cr_std[i] = k->cr_std[i];
	}
	for (i = 0; i < 4; i++) {
		t->lut_y_3d1[i] = k->lut_y_3d_1_th[i];
		t->lut_y_3d2[i] = k->lut_y_3d_2_th[i];
		t->lut_y_2d[i] = k->lut_y_2d_th[i];
		t->lut_c_3d[i] = k->lut_c_3d_th[i];
		t->lut_c_2d[i] = k->lut_c_2d_th[i];
	}
	t->fcs_str = k->tmnr_fcs_str;
	t->fcs_th = k->tmnr_fcs_th;
	t->ref_cmpr = k->ref_cmpr_en;
	if (t->ref_cmpr)	/* h26xEnc_setTmnrCfg */
		t->cmpr16 = t->cmpr17 = 1;
	t->err_comp = k->err_compensate;
	t->dith_en = k->dithering_enable;
	t->dith_y = k->dithering_bit_y;
	t->dith_cb = k->dithering_bit_cb;
	t->dith_cr = k->dithering_bit_cr;
}

/* h26xenc_get_tmnr_param */
static void tmnr_to_kdrv(const struct venc_tmnr *t, KDRV_VODENC_TMNR_PARAM *k)
{
	unsigned int i;

	memset(k, 0, sizeof(*k));
	k->luma_dn_en = t->luma_dn;
	k->chroma_dn_en = t->chroma_dn;
	k->tmnr_fcs_en = t->fcs_en;
	k->nr_str_y_3d = t->y3d;
	k->nr_str_y_2d = t->y2d;
	k->nr_str_c_3d = t->c3d;
	k->nr_str_c_2d = t->c2d;
	k->blur_str_y = t->blur;
	k->center_wzero_y_2d_en = t->cw2d;
	k->center_wzero_y_3d_en = t->cw3d;
	k->small_vibrat_supp_y_en = t->small_vib;
	k->avoid_residue_th_y = t->avoid_y;
	k->avoid_residue_th_c = t->avoid_c;
	k->motion_level_th_y_k1 = t->y_k1;
	k->motion_level_th_y_k2 = t->y_k2;
	k->motion_level_th2_y_k1 = t->y_th2_k1;
	k->motion_level_th2_y_k2 = t->y_th2_k2;
	k->motion_level_th_c_k1 = t->c_k1;
	k->motion_level_th_c_k2 = t->c_k2;
	for (i = 0; i < 8; i++) {
		k->y_base[i] = t->y_base[i];
		k->y_coefa[i] = t->y_coefa[i];
		k->y_coefb[i] = t->y_coefb[i];
		k->y_std[i] = t->y_std[i];
		k->cb_mean[i] = t->cb_mean[i];
		k->cb_std[i] = t->cb_std[i];
		k->cr_mean[i] = t->cr_mean[i];
		k->cr_std[i] = t->cr_std[i];
	}
	for (i = 0; i < 4; i++) {
		k->lut_y_3d_1_th[i] = t->lut_y_3d1[i];
		k->lut_y_3d_2_th[i] = t->lut_y_3d2[i];
		k->lut_y_2d_th[i] = t->lut_y_2d[i];
		k->lut_c_3d_th[i] = t->lut_c_3d[i];
		k->lut_c_2d_th[i] = t->lut_c_2d[i];
	}
	k->tmnr_fcs_str = t->fcs_str;
	k->tmnr_fcs_th = t->fcs_th;
	k->ref_cmpr_en = t->ref_cmpr;
	k->err_compensate = t->err_comp;
	k->dithering_enable = t->dith_en;
	k->dithering_bit_y = t->dith_y;
	k->dithering_bit_cb = t->dith_cb;
	k->dithering_bit_cr = t->dith_cr;
}

static void chn_free_mem(struct venc_chn *ch)
{
	tmnr_free(ch);
	if (ch->own_work && ch->work_va)
		dma_free_coherent(venc_eng->dev, ch->work_size, ch->work_va,
				  ch->work_pa);
	if (ch->ext_va)
		dma_free_coherent(venc_eng->dev, ch->ext_size, ch->ext_va,
				  ch->ext_pa);
	ch->ext_va = NULL;
	ref_pool_put(ch);
	ch->work_va = NULL;
	ch->own_work = false;
	if (ch->ctl_va)
		dma_free_coherent(venc_eng->dev, VENC_CTL_SIZE, ch->ctl_va,
				  ch->ctl_pa);
	ch->ctl_va = NULL;
	ch->pool_lost = false;
}

/*
 * Give the channel's reference pool buffers back (h26xenc_release_all_
 * reference_buffer: at VDOENC_SET_STOP, and when allocate_buffer_from_mem_pool
 * forces an idle channel to): they are taken again before its next
 * picture (chn_retake), which is an IDR. Caller holds ch->lock.
 */
static bool chn_drop_pool(struct venc_chn *ch)
{
	bool had = ch->pool_n || ch->pool_tmnr;

	if (ch->pool_n) {
		ref_pool_put(ch);
		ch->pool_lost = true;
	}
	if (ch->pool_tmnr)
		tmnr_free(ch);		/* tmnr_buffer() takes it again */
	if (had)
		ch->ctx.force_idr = 1;
	return had;
}

/* the frame buffers and TMNR buffer chn_drop_pool gave back. Caller holds ch->lock. */
static int chn_retake(struct venc_chn *ch)
{
	if (ch->pool_lost) {
		if (ref_pool_take(ch, ch->pool_need, ch->ctx.lay.nfb))
			return -1;
		ch->pool_lost = false;
		ch->ctx.force_idr = 1;
		venc_dbg("channel %u: frame buffers taken again\n", ch->id);
	}
	if (ch->tmnr.enable && !ch->tmnr_pa)
		tmnr_buffer(ch);
	return 0;
}

INT32 kdrv_videoenc_close(UINT32 id)
{
	struct venc_chn *ch = chn_get(id);
	struct venc_job *job, *tmp;
	unsigned long flags;
	LIST_HEAD(gone);

	if (!ch)
		return -1;
	venc_dbg("channel %u: close\n", id);
	/*
	 * closing is set (and inited cleared) under the queue lock too:
	 * kdrv_videoenc_trigger() checks them and queues under it, so every
	 * picture it accepted is in the queue before the drain below.
	 */
	mutex_lock(&ch->lock);
	spin_lock_irqsave(&venc_eng->lock, flags);
	ch->closing = true;
	spin_unlock_irqrestore(&venc_eng->lock, flags);
	mutex_unlock(&ch->lock);
	if (current_work() != &venc_eng->work) {
		/*
		 * The worker fails the channel's queued pictures (callbacks
		 * from the workqueue, as always) and finishes the one in the
		 * engine; wait for it.
		 */
		queue_work(venc_eng->wq, &venc_eng->work);
		flush_work(&venc_eng->work);
	} else {
		/* closed from a callback: we are the worker */
		spin_lock_irqsave(&venc_eng->lock, flags);
		list_for_each_entry_safe(job, tmp, &venc_eng->queue, node) {
			if (job->chn == id) {
				list_move_tail(&job->node, &gone);
				venc_eng->queue_len--;
				ch->queued--;
			}
		}
		spin_unlock_irqrestore(&venc_eng->lock, flags);
		list_for_each_entry_safe(job, tmp, &gone, node) {
			job_fail(ch, job->frame);
			if (ch->cb.callback)
				ch->cb.callback(job->frame, &job->frame->result);
			kfree(job);
		}
	}
	mutex_lock(&ch->lock);
	WRITE_ONCE(ch->stop_pending, 0);	/* what it would drop goes now */
	chn_free_mem(ch);
	spin_lock_irqsave(&venc_eng->lock, flags);
	ch->inited = false;
	spin_unlock_irqrestore(&venc_eng->lock, flags);
	ch->used = false;
	mutex_unlock(&ch->lock);
	return 0;
}
EXPORT_SYMBOL(kdrv_videoenc_close);

INT32 kdrv_videoenc_trigger(UINT32 id, void *param)
{
	struct venc_chn *ch = chn_get(id);
	KDRV_VDOENC_FRAME *f = param;
	struct venc_job *job;
	unsigned long flags;

	if (!ch || !f)
		return -1;
	if (!ch->inited || ch->closing) {
		venc_err("channel %u not set up\n", id);
		return -1;
	}
	if (!f->param.y_addr || !f->param.c_addr || !f->param.bs_addr_pa ||
	    !f->param.bs_size ||
	    venc_src_check(&ch->ctx.cfg, f->param.y_line_offset,
			   f->param.c_line_offset, f->param.src_cmps_en)) {
		venc_err("channel %u: bad frame (y 0x%x c 0x%x lofs %u/%u%s bs 0x%x+%u)\n",
			 id, f->param.y_addr, f->param.c_addr,
			 f->param.y_line_offset, f->param.c_line_offset,
			 f->param.src_cmps_en ? " SCE" : "",
			 f->param.bs_addr_pa, f->param.bs_size);
		return -1;
	}
	if (f->param.src_d2d_en || f->param.src_out_en) {
		venc_err("channel %u: direct or output source not supported\n", id);
		return -1;
	}
	job = kmalloc(sizeof(*job), GFP_ATOMIC);
	if (!job)
		return -1;
	job->chn = id;
	job->frame = f;
	spin_lock_irqsave(&venc_eng->lock, flags);
	if (!ch->inited || ch->closing) {
		/* closed meanwhile: kdrv_videoenc_close() may have drained the queue already */
		spin_unlock_irqrestore(&venc_eng->lock, flags);
		kfree(job);
		venc_err("channel %u: closed\n", id);
		return -1;
	}
	ch->queued++;
	list_add_tail(&job->node, &venc_eng->queue);
	venc_eng->queue_len++;
	spin_unlock_irqrestore(&venc_eng->lock, flags);
	queue_work(venc_eng->wq, &venc_eng->work);
	return 0;
}
EXPORT_SYMBOL(kdrv_videoenc_trigger);

static u32 profile_idc(KDRV_H26XENC_PROFILE p)
{
	return p == KDRV_VDOENC_PROFILE_BASELINE ? 66 :
	       p == KDRV_VDOENC_PROFILE_MAIN ? 77 : 100;
}

static void rcp_common(struct venc_chn *ch, u32 mode)
{
	H26XEncRCParam *r = &ch->rcp;
	const struct venc_cfg *c = &ch->ctx.cfg;

	memset(r, 0, sizeof(*r));
	r->uiEncId = ch->id;
	r->uiCodecType = c->codec == VENC_CODEC_H264 ? H26X_RC_CODEC_H264 :
			 H26X_RC_CODEC_H265;
	r->uiRCMode = mode;
	r->uiPicSize = c->width * c->height;
	r->uiFrameRateIncr = 1000;
}

/* the rate control from a KDRV_VDOENC_RATE_CONTROL; caller holds ch->lock */
static int rc_from_set(struct venc_chn *ch, const KDRV_VDOENC_RATE_CONTROL *s)
{
	H26XEncRCParam *r = &ch->rcp;

	switch (s->rc_mode) {
	case VDOENC_RC_MODE_CBR:
	case VDOENC_RC_MODE_VBR: {
		const KDRV_VDOENC_CBR *b = &s->rc_param.cbr;

		rcp_common(ch, s->rc_mode == VDOENC_RC_MODE_CBR ? H26X_RC_CBR :
			   H26X_RC_VBR);
		r->uiBitRate = b->byte_rate * 8;
		r->uiFrameRateBase = b->frame_rate;
		r->uiGOP = b->gop;
		r->uiStaticTime = b->static_time;
		r->uiInitIQp = b->init_i_qp;
		r->uiMinIQp = b->min_i_qp;
		r->uiMaxIQp = b->max_i_qp;
		r->uiInitPQp = b->init_p_qp;
		r->uiMinPQp = b->min_p_qp;
		r->uiMaxPQp = b->max_p_qp;
		r->iIPWeight = b->ip_weight;
		if (s->rc_mode == VDOENC_RC_MODE_VBR) {
			const KDRV_VDOENC_VBR *v = &s->rc_param.vbr;

			r->uiChangePos = v->change_pos;
			r->uiKeyPPeriod = v->key_p_period;
			r->iKPWeight = v->kp_weight;
			r->iP2Weight = v->p2_weight;
			r->iP3Weight = v->p3_weight;
			r->iLTWeight = v->lt_weight;
			r->iMotionAQStrength = v->motion_aq_st;
			r->uiMaxFrameSize = v->max_frame_size;
		} else {
			r->uiKeyPPeriod = b->key_p_period;
			r->iKPWeight = b->kp_weight;
			r->iP2Weight = b->p2_weight;
			r->iP3Weight = b->p3_weight;
			r->iLTWeight = b->lt_weight;
			r->iMotionAQStrength = b->motion_aq_st;
			r->uiMaxFrameSize = b->max_frame_size;
		}
		ch->fix_i_qp = b->init_i_qp;
		ch->fix_p_qp = b->init_p_qp;
		break;
	}
	case VDOENC_RC_MODE_EVBR: {
		const KDRV_VDOENC_EVBR *b = &s->rc_param.evbr;

		rcp_common(ch, H26X_RC_EVBR);
		r->uiBitRate = b->byte_rate * 8;
		r->uiFrameRateBase = b->frame_rate;
		r->uiGOP = b->gop;
		r->uiStaticTime = b->static_time;
		r->uiKeyPPeriod = b->key_p_period;
		r->uiInitIQp = b->init_i_qp;
		r->uiMinIQp = b->min_i_qp;
		r->uiMaxIQp = b->max_i_qp;
		r->uiInitPQp = b->init_p_qp;
		r->uiMinPQp = b->min_p_qp;
		r->uiMaxPQp = b->max_p_qp;
		r->iIPWeight = b->ip_weight;
		r->iKPWeight = b->kp_weight;
		r->iMotionAQStrength = b->motion_aq_st;
		r->uiStillFrameCnd = b->still_frm_cnd;
		r->uiMotionRatioThd = b->motion_ratio_thd;
		r->uiIPsnrCnd = b->i_psnr_cnd;
		r->uiPPsnrCnd = b->p_psnr_cnd;
		r->uiKeyPPsnrCnd = b->kp_psnr_cnd;
		r->iP2Weight = b->p2_weight;
		r->iP3Weight = b->p3_weight;
		r->iLTWeight = b->lt_weight;
		r->uiMaxFrameSize = b->max_frame_size;
		ch->fix_i_qp = b->init_i_qp;
		ch->fix_p_qp = b->init_p_qp;
		break;
	}
	case VDOENC_RC_MODE_FIX_QP: {
		const KDRV_VDOENC_FIXQP *b = &s->rc_param.fixqp;

		if (b->fix_i_qp > 51 || b->fix_p_qp > 51)
			return -1;
		rcp_common(ch, H26X_RC_FixQp);
		r->uiFrameRateBase = b->frame_rate;
		r->uiGOP = ch->ctx.cfg.gop;
		r->uiFixIQp = r->uiInitIQp = r->uiMinIQp = r->uiMaxIQp = b->fix_i_qp;
		r->uiFixPQp = r->uiInitPQp = r->uiMinPQp = r->uiMaxPQp = b->fix_p_qp;
		ch->fix_i_qp = b->fix_i_qp;
		ch->fix_p_qp = b->fix_p_qp;
		break;
	}
	default:
		return -1;
	}
	if (!r->uiFrameRateBase)
		r->uiFrameRateBase = 30000;
	if (!r->uiGOP)
		r->uiGOP = ch->ctx.cfg.gop;
	ch->rc_set = *s;
	return 0;
}

/* h26xenc_set_row_rc_param: the given fields, clamped; the rest stay */
static void rowrc_apply(struct venc_chn *ch)
{
	const KDRV_VDOENC_ROW_RC *k = &ch->rowrc_set;
	struct venc_rowrc *r = &ch->ctx.rrc;

	venc_rowrc_vendor(r);
	r->enable = !!k->enable;
	r->qp_range[0] = min_t(u32, k->i_qp_range, 15);
	r->qp_step[0] = min_t(u32, k->i_qp_step, 15);
	r->qp_range[1] = min_t(u32, k->p_qp_range, 15);
	r->qp_step[1] = min_t(u32, k->p_qp_step, 15);
	r->min_qp[0] = min_t(u32, k->min_i_qp, 51);
	r->max_qp[0] = min_t(u32, k->max_i_qp, 51);
	r->min_qp[1] = min_t(u32, k->min_p_qp, 51);
	r->max_qp[1] = min_t(u32, k->max_p_qp, 51);
}

/* h26xenc_set_aq_param: strengths 1..8, delta QP 0..15 / -15..0, depth <= 2 */
static void aq_apply(struct venc_chn *ch)
{
	const KDRV_VDOENC_AQ *k = &ch->aq_set;
	struct venc_aq *a = &ch->ctx.aq;
	unsigned int i;

	a->enable = !!k->enable;
	a->i_str = clamp_t(u32, k->i_str, 1, 8);
	a->p_str = clamp_t(u32, k->p_str, 1, 8);
	/* gEncAQ32Sync64: the 32x32 strengths follow */
	a->i_str32 = a->i_str;
	a->p_str32 = a->p_str;
	a->max_dqp = clamp_t(s32, k->max_delta_qp, 0, 15);
	a->min_dqp = clamp_t(s32, k->min_delta_qp, -15, 0);
	a->depth = min_t(u32, k->depth, 2);
	for (i = 0; i < 30; i++)
		a->th[i] = k->thd_table[i];
}

/* windows outside the picture are left out (logged) */
static int roi_apply(struct venc_chn *ch)
{
	unsigned int i;
	int ret = 0;

	for (i = 0; i < VENC_ROI_WINS; i++) {
		const KDRV_VDOENC_ROI_WIN *w = &ch->roi_set.st_roi[i];

		if (venc_roi_set(&ch->ctx, i, w->enable, w->coord_X, w->coord_Y,
				 w->width, w->height, w->qp, w->qp_mode)) {
			venc_err("channel %u: ROI %u (%u,%u %ux%u qp %d) does not fit\n",
				 ch->id, i, w->coord_X, w->coord_Y, w->width,
				 w->height, w->qp);
			ret = -1;
		}
	}
	return ret;
}

/* the map's address is physical, as the vendor programs it */
static int qpmap_apply(struct venc_chn *ch)
{
	const KDRV_VDOENC_USR_QP *q = &ch->qpmap_set;
	u32 addr = (u32)(uintptr_t)q->qp_map_addr;

	if (q->enable && !addr) {
		venc_err("channel %u: QP map without a buffer\n", ch->id);
		ch->ctx.qpmap.enable = 0;
		return -1;
	}
	ch->ctx.qpmap.enable = !!q->enable;
	ch->ctx.qpmap.addr = addr;
	ch->ctx.qpmap.lofs = q->qp_map_loft;
	return 0;
}

static int chn_init(struct venc_chn *ch, const KDRV_VDOENC_INIT *in)
{
	struct venc_cfg cfg;
	struct venc_ctx *c = &ch->ctx;
	KDRV_VDOENC_RATE_CONTROL rc;
	u32 need, i;
	int ret;

	if (in->bTileEn) {
		venc_err("channel %u: tiles are not supported\n", ch->id);
		return -1;
	}
	if (in->width > h26x_enc_max_width || in->height > h26x_enc_max_height) {
		venc_err("channel %u: %ux%u over h26x_enc_max_width/height %ux%u\n",
			 ch->id, in->width, in->height, h26x_enc_max_width,
			 h26x_enc_max_height);
		return -1;
	}
	if (in->bFBCEn || in->uiRecCompressEn)
		venc_wrn("channel %u: reconstruction compression not supported, coding without\n",
			 ch->id);

	memset(&cfg, 0, sizeof(cfg));
	cfg.codec = in->codec_type == VDOENC_TYPE_H265 ? VENC_CODEC_H265 :
		    VENC_CODEC_H264;
	cfg.width = in->width;
	cfg.height = in->height;
	/* h26x*enc_set_feature: rotation over 3 off; 1 and 2 code the source transposed */
	cfg.rotate = in->rotate;
	if (cfg.rotate > 3) {
		venc_wrn("channel %u: rotation %u out of range, off\n", ch->id, cfg.rotate);
		cfg.rotate = 0;
	}
	if (cfg.rotate == 1 || cfg.rotate == 2) {
		cfg.width = in->height;
		cfg.height = in->width;
	}
	cfg.gop = in->gop > 4096 ? 30 : in->gop;	/* as the vendor */
	cfg.profile_idc = profile_idc(in->e_profile);
	cfg.level_idc = in->level_idc;
	cfg.cabac = in->e_entropy == KDRV_VDOENC_CABAC;
	cfg.init_i_qp = in->init_i_qp;
	cfg.init_p_qp = in->init_p_qp;
	cfg.min_i_qp = in->min_i_qp;
	cfg.max_i_qp = in->max_i_qp ? in->max_i_qp : 51;
	cfg.min_p_qp = in->min_p_qp;
	cfg.max_p_qp = in->max_p_qp ? in->max_p_qp : 51;
	cfg.cb_qp_ofs = clamp_t(s32, in->chrm_qp_idx, -12, 12);
	cfg.cr_qp_ofs = clamp_t(s32, in->sec_chrm_qp_idx, -12, 12);
	/* h264/h265enc_set_feature: H.264 takes 0 or 1, offsets -12..12 */
	cfg.disable_db = in->disable_db;
	if (cfg.codec == VENC_CODEC_H264 && cfg.disable_db >= 2)
		cfg.disable_db = 0;
	cfg.db_alpha = clamp_t(s32, in->db_alpha, -12, 12);
	cfg.db_beta = clamp_t(s32, in->db_beta, -12, 12);
	cfg.sao_en = in->sao_en;
	cfg.sao_luma = in->sao_luma_flag;
	cfg.sao_chroma = in->sao_chroma_flag;
	cfg.fast_search = !!in->fast_search;
	cfg.gray = !!in->gray_en;
	cfg.hw_padding = !!in->hw_padding_en;
	cfg.frame_rate = in->frame_rate;
	cfg.vui_en = !!in->bVUIEn;
	cfg.sar_w = in->sar_width;
	cfg.sar_h = in->sar_height;
	cfg.video_format = in->video_format;
	cfg.full_range = !!in->color_range;
	cfg.colour_primaries = in->colour_primaries;
	cfg.transfer = in->transfer_characteristics;
	cfg.matrix = in->matrix_coef;
	cfg.timing_en = in->time_present_flag;
	/* h264/h265enc_set_feature's checks */
	cfg.svc = in->e_svc;
	if (cfg.svc > 2) {
		venc_wrn("channel %u: svc layer %u too large, SVC off\n", ch->id, cfg.svc);
		cfg.svc = 0;
	}
	cfg.ltr_interval = in->ltr_interval;
	cfg.ltr_pre_ref = !!in->ltr_pre_ref;
	if ((in->ltr_pre_ref == 1 && cfg.ltr_interval == 1) ||
	    (cfg.ltr_interval && cfg.ltr_interval >= cfg.gop)) {
		venc_wrn("channel %u: long-term interval %u out of range (%u..%u), off\n",
			 ch->id, cfg.ltr_interval, in->ltr_pre_ref ? 2 : 1,
			 cfg.gop ? cfg.gop - 1 : 0);
		cfg.ltr_interval = 0;
	}
	if (!cfg.ltr_interval)
		cfg.ltr_pre_ref = 0;
	cfg.multi_layer = !!in->multi_layer;
	ret = venc_ctx_init(c, &cfg);
	if (!ret && cfg.ltr_pre_ref && !c->cfg.ltr_pre_ref)
		venc_wrn("channel %u: ltr_pre_ref needs an interval over %u with svc %u, referring to the IDR\n",
			 ch->id, 1u << cfg.svc, cfg.svc);
	if (ret) {
		venc_err("channel %u: bad set-up (%d): codec %u %ux%u qp %u-%u/%u-%u\n",
			 ch->id, ret, cfg.codec, cfg.width, cfg.height,
			 cfg.min_i_qp, cfg.max_i_qp, cfg.min_p_qp, cfg.max_p_qp);
		return -1;
	}

	/* memory */
	chn_free_mem(ch);
	ch->ctl_va = dma_alloc_coherent(venc_eng->dev, VENC_CTL_SIZE,
					&ch->ctl_pa, GFP_KERNEL);
	if (!ch->ctl_va)
		goto nomem;
	memset(ch->ctl_va, 0, VENC_CTL_SIZE);
	/*
	 * The frame-buffer blocks: in the caller's buffer, else -- as the
	 * vendor's references -- a reference pool buffer each of the
	 * vendor's size for one, else one allocation of ours with the rest.
	 */
	need = c->lay.nfb * c->lay.fb_stride;
	ch->pool_need = max_t(u32, c->lay.fb_size,
			      venc_ref_size(cfg.codec, cfg.width, cfg.height));
	c->split = false;
	if (in->buf_addr) {
		VOS_ADDR pa;

		if (in->buf_size < need) {
			venc_err("channel %u: buffer %u bytes, %u needed\n",
				 ch->id, in->buf_size, need);
			chn_free_mem(ch);
			return -1;
		}
		/* the vendor's buf_addr is a kernel virtual address */
		pa = vos_cpu_get_phy_addr(in->buf_addr);
		if (pa == VOS_ADDR_INVALID) {
			venc_wrn("channel %u: 0x%08lx is not a mapped address, taking it as physical\n",
				 ch->id, (unsigned long)in->buf_addr);
			pa = in->buf_addr;
		}
		ch->work_pa = pa;
		ch->work_va = NULL;
		ch->work_size = in->buf_size;
		ch->own_work = false;
		c->split = true;
		for (i = 0; i < c->lay.nfb; i++)
			c->fb_pa[i] = pa + i * c->lay.fb_stride;
	} else if (!ref_pool_take(ch, ch->pool_need, c->lay.nfb)) {
		ch->work_va = NULL;
		ch->own_work = false;
		c->split = true;
	} else {
		ch->work_size = c->lay.total;
		/*
		 * Megabytes of contiguous memory: on the NVRs' small Linux
		 * memory this fails, and libhdal retries the set-up with every
		 * picture, so do not make the page allocator compact and
		 * reclaim for it each time.
		 */
		ch->work_va = dma_alloc_coherent(venc_eng->dev, c->lay.total,
						 &ch->work_pa, GFP_KERNEL |
						 __GFP_NORETRY | __GFP_NOWARN);
		if (!ch->work_va)
			goto nomem;
		ch->own_work = true;
	}
	if (c->split) {
		/* the rest: the channel's own (the vendor's comes from its info pool) */
		ch->ext_size = c->lay.ext_size;
		ch->ext_va = dma_alloc_coherent(venc_eng->dev, ch->ext_size,
						&ch->ext_pa, GFP_KERNEL);
		if (!ch->ext_va)
			goto nomem;
		c->ext_pa = ch->ext_pa;
	}
	c->work_pa = ch->work_pa;
	c->ov = &ch->ov;
	c->tmnr = &ch->tmnr;
	if (ch->rowrc_given)
		rowrc_apply(ch);
	if (ch->aq_given)
		aq_apply(ch);
	if (ch->roi_given)
		roi_apply(ch);
	if (ch->qpmap_given)
		qpmap_apply(ch);
	c->slice_rows = ch->slice_set.enable ? ch->slice_set.slice_row_num : 0;
	venc_gdr_set(c, ch->gdr_set.enable, ch->gdr_set.period, ch->gdr_set.number);
	ch->init = *in;

	/* rate control: CBR at the given rate, fixed QP without one */
	memset(&rc, 0, sizeof(rc));
	if (in->byte_rate) {
		rc.rc_mode = VDOENC_RC_MODE_CBR;
		rc.rc_param.cbr.enable = 1;
		rc.rc_param.cbr.static_time = in->static_time;
		rc.rc_param.cbr.byte_rate = in->byte_rate;
		rc.rc_param.cbr.frame_rate = in->frame_rate;
		rc.rc_param.cbr.gop = in->gop;
		rc.rc_param.cbr.init_i_qp = in->init_i_qp;
		rc.rc_param.cbr.min_i_qp = cfg.min_i_qp;
		rc.rc_param.cbr.max_i_qp = cfg.max_i_qp;
		rc.rc_param.cbr.init_p_qp = in->init_p_qp;
		rc.rc_param.cbr.min_p_qp = cfg.min_p_qp;
		rc.rc_param.cbr.max_p_qp = cfg.max_p_qp;
		rc.rc_param.cbr.ip_weight = in->ip_weight;
	} else {
		rc.rc_mode = VDOENC_RC_MODE_FIX_QP;
		rc.rc_param.fixqp.enable = 1;
		rc.rc_param.fixqp.fix_i_qp = in->init_i_qp;
		rc.rc_param.fixqp.fix_p_qp = in->init_p_qp;
		rc.rc_param.fixqp.frame_rate = in->frame_rate;
	}
	if (rc_from_set(ch, &rc)) {
		chn_free_mem(ch);
		return -1;
	}
	rc_restart(ch);
	ch->inited = true;
	/* a new set-up starts TMNR again (its first frame) */
	ch->tmnr.cnt = 0;
	tmnr_buffer(ch);
	venc_dbg("channel %u: %s %ux%u gop %u svc %u ltr %u/%u, %u bytes of memory\n",
		 ch->id, cfg.codec == VENC_CODEC_H264 ? "H.264" : "H.265", cfg.width,
		 cfg.height, cfg.gop, cfg.svc, cfg.ltr_interval, cfg.ltr_pre_ref, need);
	return 0;
nomem:
	/* libhdal retries the set-up at once: keep the log readable */
	if (printk_ratelimit())
		venc_err("channel %u: out of DMA memory (%u bytes; no free reference pool buffer that large)\n",
			 ch->id, need);
	chn_free_mem(ch);
	return -1;
}

static int set_osg_win(struct venc_chn *ch, const KDRV_VDOENC_OSG_WIN *k)
{
	struct venc_osg_win w;

	if (k->st_grap.line_offset & 3) {
		venc_err("channel %u: OSG %u line offset %u not a multiple of 4\n",
			 ch->id, k->win_idx, k->st_grap.line_offset);
		return -1;
	}
	memset(&w, 0, sizeof(w));
	w.enable = !!k->enable;
	w.type = k->st_grap.type;
	w.width = k->st_grap.width;
	w.height = k->st_grap.height;
	w.lofs_words = k->st_grap.line_offset >> 2;
	w.addr = k->st_grap.addr;
	w.mode = k->st_disp.mode;
	w.x = k->st_disp.str_x;
	w.y = k->st_disp.str_y;
	w.bg_alpha = k->st_disp.bg_alpha;
	w.fg_alpha = k->st_disp.fg_alpha;
	w.mask_type = k->st_disp.mask_type;
	w.mask_bd = k->st_disp.mask_bd_size;
	w.mask_y0 = k->st_disp.mask_y[0];
	w.mask_y1 = k->st_disp.mask_y[1];
	w.mask_cb = k->st_disp.mask_cb;
	w.mask_cr = k->st_disp.mask_cr;
	w.qp = k->qp_value;
	w.key_en = !!k->st_key.enable;
	w.key_alpha_en = !!k->st_key.alpha_en;
	w.key_a = k->st_key.alpha;
	w.key_r = k->st_key.red;
	w.key_g = k->st_key.green;
	w.key_b = k->st_key.blue;
	if (venc_osg_set(&ch->ov, k->win_idx, &w)) {
		venc_err("channel %u: OSG %u: type %u (0, 2..6), mode %u, address 0x%x\n",
			 ch->id, k->win_idx, w.type, w.mode, w.addr);
		return -1;
	}
	ch->osg_win[k->win_idx] = *k;
	return 0;
}

static void once(const char *what)
{
	venc_wrn("%s is not supported\n", what);
}

/* VDOENC_SET_INFO_BUF: the vendor's info buffer pool, per chip; kept, not used */
KDRV_VDOENC_INFO_BUF_INFO venc_info_buf;

/*
 * VDOENC_SET_REF_BUF / SET_RELEASE_REF_BUF / GET_REF_BUF: the vendor's
 * per-chip reference pool, which libhdal's hd_common_mem_init() fills
 * through /dev/videoenc (kflow_videoenc passes id 0, the chip, not a
 * channel), by buf_id; channels set up without their own buf_addr take
 * their working memory from it (ref_pool_take).
 */
/*
 * buf_id 0..255: h26xenc_insert_buffer_to_mem_pool() refuses only > 255
 * (NA51068 h26xenc.ko, NA51103 kdrv_venc.ko). The AHB80N16T-LM-V2's
 * libhdal (Nov 2021) numbers its 16th buffer 64; with a 64-entry pool
 * hd_common_mem_init() failed there and the HDAL never came up.
 */
#define VENC_REF_BUF_MAX	256
#define VENC_REF_CHIPS		4	/* per chip_id; h26x_enc_max_chip is 1 on these boards */
static KDRV_VDOENC_REF_BUF_INFO venc_ref_buf[VENC_REF_CHIPS][VENC_REF_BUF_MAX];
/* the channel using a buffer as its working memory (ref_pool_take), id + 1 */
static u8 venc_ref_owner[VENC_REF_CHIPS][VENC_REF_BUF_MAX];
/* what its user took it for (the vendor's entry +28) */
static u32 venc_ref_need[VENC_REF_CHIPS][VENC_REF_BUF_MAX];
/* venc_pool_pick/victims' view of chip 0's pool, under venc_ref_lock */
static struct venc_pool_ent venc_pool_view[VENC_REF_BUF_MAX];
unsigned int venc_ref_buf_num;
static DEFINE_SPINLOCK(venc_ref_lock);

static int ref_chip_ok(UINT32 chip)
{
	return chip < h26x_enc_max_chip && chip < VENC_REF_CHIPS;
}

static int ref_buf_set(KDRV_VDOENC_SET_PARAM_ID pid, KDRV_VDOENC_REF_BUF_INFO *b)
{
	KDRV_VDOENC_REF_BUF_INFO *e;
	unsigned long flags;
	int busy = 0, c, i;

	/*
	 * A buffer a channel works in (ref_pool_take) stays in the pool, as
	 * it is, until the channel closes: releasing or replacing it would
	 * let another channel take the same memory. Refused (-1). Stopped
	 * channels have given theirs back (h26xenc_stop at once): a stop
	 * still pending is done first (ioctl, process context).
	 */
	venc_apply_stops(true);
	if (pid == VDOENC_SET_RELEASE_REF_BUF && !b) {
		spin_lock_irqsave(&venc_ref_lock, flags);
		for (c = 0; c < VENC_REF_CHIPS; c++)
			for (i = 0; i < VENC_REF_BUF_MAX; i++) {
				if (venc_ref_owner[c][i]) {
					busy++;
				} else if (venc_ref_buf[c][i].size) {
					memset(&venc_ref_buf[c][i], 0, sizeof(venc_ref_buf[c][i]));
					venc_ref_buf_num--;
				}
			}
		spin_unlock_irqrestore(&venc_ref_lock, flags);
		if (busy)
			venc_wrn("reference pool: %d buffer(s) in use by channels, kept\n", busy);
		return busy ? -1 : 0;
	}
	if (!b || b->buf_id >= VENC_REF_BUF_MAX || !ref_chip_ok(b->chip_id))
		return -1;
	if (pid == VDOENC_SET_REF_BUF && (!b->addr_pa || !b->size))
		return -1;
	spin_lock_irqsave(&venc_ref_lock, flags);
	e = &venc_ref_buf[b->chip_id][b->buf_id];
	if (venc_ref_owner[b->chip_id][b->buf_id] &&
	    (pid != VDOENC_SET_REF_BUF || e->addr_pa != b->addr_pa || e->size != b->size)) {
		busy = 1;
	} else if (pid == VDOENC_SET_REF_BUF) {
		if (!e->size)
			venc_ref_buf_num++;
		*e = *b;
	} else if (e->size) {
		memset(e, 0, sizeof(*e));
		venc_ref_buf_num--;
	}
	spin_unlock_irqrestore(&venc_ref_lock, flags);
	if (busy) {
		venc_wrn("chip %u reference buffer %u is in use by a channel\n",
			 b->chip_id, b->buf_id);
		return -1;
	}
	if (pid == VDOENC_SET_REF_BUF)
		venc_dbg("chip %u reference buffer %u: 0x%lx+%u\n",
			 b->chip_id, b->buf_id, b->addr_pa, b->size);
	return 0;
}

/* chip 0's pool as venc_pool_pick/victims see it. Caller holds venc_ref_lock. */
static void ref_pool_view(void)
{
	int i;

	for (i = 0; i < VENC_REF_BUF_MAX; i++) {
		venc_pool_view[i].size = venc_ref_buf[0][i].size;
		venc_pool_view[i].need = venc_ref_need[0][i];
		venc_pool_view[i].owner = venc_ref_owner[0][i];
	}
}

/*
 * The vendor's channels take their frame buffers from this pool
 * (allocate_buffer_from_mem_pool, kdrv_venc.ko) and give them back at
 * close; libhdal sizes the pool for the channels the App will open: a
 * frame buffer and a TMNR buffer each, of the vendor's sizes. The vendor
 * takes the first free buffer, in list order, large enough, when a
 * channel's first job starts (h26xenc_start_job). Ours are taken at
 * SET_INIT and when TMNR is set up, in another order, so a first fit
 * here put the AHB80N16T-LM-V2 Sofia's sub streams and TMNR buffers in
 * its main streams' slots (11 of its 16 main channels failed). The
 * smallest free buffer that fits lands each where libhdal meant it,
 * whatever the order, as the sizes are the vendor's (frame buffers:
 * venc_ref_size; TMNR: compressed as configured, tmnr_buffer). Else the
 * channel allocates its own. Its TMNR buffer the same way.
 */
static int ref_pool_grab_free(struct venc_chn *ch, u32 need, u8 *id, u32 *pa, u32 *size)
{
	unsigned long flags;
	int best;

	spin_lock_irqsave(&venc_ref_lock, flags);
	ref_pool_view();
	best = venc_pool_pick(venc_pool_view, VENC_REF_BUF_MAX, need);
	if (best >= 0) {
		venc_ref_owner[0][best] = ch->id + 1;
		venc_ref_need[0][best] = need;
		*id = best;
		*pa = venc_ref_buf[0][best].addr_pa;
		*size = venc_ref_buf[0][best].size;
	}
	spin_unlock_irqrestore(&venc_ref_lock, flags);
	if (best >= 0)
		venc_dbg("channel %u: reference pool buffer %d (0x%x+%u) for %u bytes\n",
			 ch->id, best, *pa, *size, need);
	return best < 0 ? -1 : 0;
}

/*
 * As allocate_buffer_from_mem_pool: when no free buffer fits, a channel
 * holding one that does, larger than it took it for, gives its buffers
 * back if it is idle (h26xenc_force_release_buffer; it takes smaller ones
 * before its next picture). libhdal sizes the pool for the App's final
 * set-up, but the App first opens its channels in another (all eight
 * 704x480 H.264), and those that keep running hold buffers of the
 * 1080p main streams' sizes when the mains are set up again: without
 * this, two mains never got a frame buffer. Caller holds ch->lock.
 */
static int ref_pool_grab(struct venc_chn *ch, u32 need, u8 *id, u32 *pa, u32 *size)
{
	u8 users[16];
	unsigned long flags;
	int n, k;

	if (!ref_pool_grab_free(ch, need, id, pa, size))
		return 0;
	spin_lock_irqsave(&venc_ref_lock, flags);
	ref_pool_view();
	n = venc_pool_victims(venc_pool_view, VENC_REF_BUF_MAX, need, ch->id + 1,
			      users, ARRAY_SIZE(users));
	spin_unlock_irqrestore(&venc_ref_lock, flags);
	for (k = 0; k < n; k++) {
		struct venc_chn *v = &venc_chns[users[k] - 1];
		bool gave;

		/* a channel coding a picture keeps its buffers (the vendor's too) */
		if (!mutex_trylock(&v->lock))
			continue;
		gave = chn_drop_pool(v);
		mutex_unlock(&v->lock);
		if (!gave)
			continue;
		venc_dbg("channel %u: its reference pool buffers taken back for channel %u (%u bytes)\n",
			 v->id, ch->id, need);
		if (!ref_pool_grab_free(ch, need, id, pa, size))
			return 0;
	}
	venc_dbg("channel %u: no free reference pool buffer of %u bytes, allocating\n",
		 ch->id, need);
	return -1;
}

static void ref_pool_drop(struct venc_chn *ch, u8 id)
{
	unsigned long flags;

	spin_lock_irqsave(&venc_ref_lock, flags);
	if (venc_ref_owner[0][id] == ch->id + 1)
		venc_ref_owner[0][id] = 0;
	spin_unlock_irqrestore(&venc_ref_lock, flags);
	venc_dbg("channel %u: reference pool buffer %u back\n", ch->id, id);
}

/* n frame-buffer blocks, a reference pool buffer of need bytes each, or none */
static int ref_pool_take(struct venc_chn *ch, u32 need, u32 n)
{
	u32 pa, size, i;

	for (i = 0; i < n; i++) {
		if (ref_pool_grab(ch, need, &ch->pool_id[i], &pa, &size)) {
			ref_pool_put(ch);
			return -1;
		}
		ch->pool_n = i + 1;
		ch->ctx.fb_pa[i] = pa;
	}
	return 0;
}

void venc_ref_pool_show(struct seq_file *m)
{
	unsigned long flags;
	int i;

	spin_lock_irqsave(&venc_ref_lock, flags);
	for (i = 0; i < VENC_REF_BUF_MAX; i++)
		if (venc_ref_buf[0][i].size && venc_ref_owner[0][i])
			seq_printf(m, "  buffer %d: 0x%08lx %u bytes, in use by channel %u for %u\n",
				   i, venc_ref_buf[0][i].addr_pa, venc_ref_buf[0][i].size,
				   venc_ref_owner[0][i] - 1, venc_ref_need[0][i]);
		else if (venc_ref_buf[0][i].size)
			seq_printf(m, "  buffer %d: 0x%08lx %u bytes, free\n", i,
				   venc_ref_buf[0][i].addr_pa, venc_ref_buf[0][i].size);
	spin_unlock_irqrestore(&venc_ref_lock, flags);
}

static void ref_pool_put(struct venc_chn *ch)
{
	while (ch->pool_n)
		ref_pool_drop(ch, ch->pool_id[--ch->pool_n]);
}

static int ref_buf_get(KDRV_VDOENC_REF_BUF_INFO *b)
{
	unsigned long flags;
	int ret = -1;

	if (b->buf_id >= VENC_REF_BUF_MAX || !ref_chip_ok(b->chip_id))
		return -1;
	spin_lock_irqsave(&venc_ref_lock, flags);
	if (venc_ref_buf[b->chip_id][b->buf_id].size) {
		*b = venc_ref_buf[b->chip_id][b->buf_id];
		ret = 0;
	}
	spin_unlock_irqrestore(&venc_ref_lock, flags);
	return ret;
}

INT32 kdrv_videoenc_set(UINT32 id, KDRV_VDOENC_SET_PARAM_ID pid, VOID *param)
{
	struct venc_chn *ch;
	KDRV_VDOENC_RATE_CONTROL rc;
	int ret = 0;

	if (pid == VDOENC_SET_INFO_BUF) {
		if (!param || id >= h26x_enc_max_chip)
			return -1;
		venc_info_buf = *(KDRV_VDOENC_INFO_BUF_INFO *)param;
		venc_dbg("info buffer 0x%lx+%u (not needed: channels have their own)\n",
			 venc_info_buf.addr_pa, venc_info_buf.size);
		return 0;
	}
	if (pid == VDOENC_SET_REF_BUF || pid == VDOENC_SET_RELEASE_REF_BUF)
		return ref_buf_set(pid, param);
	ch = chn_get(id);
	if (!ch)
		return -1;
	if (pid == VDOENC_SET_STOP) {
		/*
		 * kflow_videoenc stops from em's stop, under em's ops spinlock
		 * with interrupts off: ch->lock (held by the worker for a whole
		 * picture) cannot be waited for here. The stop is done by
		 * stop_work, or by the worker before the channel's next picture.
		 */
		WRITE_ONCE(ch->stop_pending, 1);
		queue_work(venc_eng->wq, &venc_eng->stop_work);
		return 0;
	}
	if (!param && pid != VDOENC_SET_RESET_IFRAME && pid != VDOENC_SET_STOP &&
	    pid != VDOENC_SET_RESET && pid != VDOENC_SET_RELEASE_REF_BUF)
		return -1;
	mutex_lock(&ch->lock);
	switch (pid) {
	case VDOENC_SET_CB_FUN:
		ch->cb = *(KDRV_VDOENC_CALLBACK_FUNC *)param;
		break;
	case VDOENC_SET_INIT:
		if (ch->queued) {
			venc_err("channel %u: set-up with pictures queued\n", id);
			ret = -1;
			break;
		}
		chn_apply_stop(ch);	/* a stop before: not of the buffers set up now */
		ret = chn_init(ch, param);
		break;
	case VDOENC_SET_CBR:
	case VDOENC_SET_VBR:
	case VDOENC_SET_EVBR:
	case VDOENC_SET_FIXQP:
		if (!ch->inited) {
			ret = -1;
			break;
		}
		memset(&rc, 0, sizeof(rc));
		rc.rc_mode = pid == VDOENC_SET_CBR ? VDOENC_RC_MODE_CBR :
			     pid == VDOENC_SET_VBR ? VDOENC_RC_MODE_VBR :
			     pid == VDOENC_SET_EVBR ? VDOENC_RC_MODE_EVBR :
			     VDOENC_RC_MODE_FIX_QP;
		memcpy(&rc.rc_param, param,
		       pid == VDOENC_SET_CBR ? sizeof(KDRV_VDOENC_CBR) :
		       pid == VDOENC_SET_VBR ? sizeof(KDRV_VDOENC_VBR) :
		       pid == VDOENC_SET_EVBR ? sizeof(KDRV_VDOENC_EVBR) :
		       sizeof(KDRV_VDOENC_FIXQP));
		ret = rc_from_set(ch, &rc);
		if (!ret) {
			/* a new GOP length takes effect at once */
			if (ch->rcp.uiGOP)
				ch->ctx.cfg.gop = ch->rcp.uiGOP;
			rc_restart(ch);
		}
		break;
	case VDOENC_SET_RESET_IFRAME:
		ch->ctx.force_idr = 1;
		break;
	case VDOENC_SET_RESET:
		/* nothing is kept between pictures but the reference */
		ch->ctx.force_idr = 1;
		venc_dbg("channel %u: reset\n", id);
		break;
	case VDOENC_SET_DUMPINFO:
		break;
	case VDOENC_SET_ROWRC:
		ch->rowrc_set = *(KDRV_VDOENC_ROW_RC *)param;
		ch->rowrc_given = true;
		if (ch->inited)
			rowrc_apply(ch);
		break;
	case VDOENC_SET_QPMAP:
		ch->qpmap_set = *(KDRV_VDOENC_USR_QP *)param;
		ch->qpmap_given = true;
		if (ch->inited)
			ret = qpmap_apply(ch);
		break;
	case VDOENC_SET_AQ:
		ch->aq_set = *(KDRV_VDOENC_AQ *)param;
		ch->aq_given = true;
		if (ch->inited)
			aq_apply(ch);
		break;
	case VDOENC_SET_ROI:
		ch->roi_set = *(KDRV_VDOENC_ROI *)param;
		ch->roi_given = true;
		if (ch->inited)
			ret = roi_apply(ch);
		break;
	case VDOENC_SET_SMART_ROI:
		once("smart ROI");
		ret = -1;
		break;
	case VDOENC_SET_SLICESPLIT: {
		KDRV_VDOENC_SLICE_SPLIT *k = param;

		if (k->enable && !k->slice_row_num) {
			ret = -1;
			break;
		}
		ch->slice_set = *k;
		ch->ctx.slice_rows = k->enable ? k->slice_row_num : 0;
		break;
	}
	case VDOENC_SET_GDR: {
		KDRV_VDOENC_GDR *k = param;

		if (k->enable && (!k->number || k->number > 0xffff || k->period > 0xffff)) {
			venc_err("channel %u: GDR period %u number %u\n", id,
				 k->period, k->number);
			ret = -1;
			break;
		}
		ch->gdr_set = *k;
		venc_gdr_set(&ch->ctx, k->enable, k->period, k->number);
		break;
	}
	case VDOENC_SET_OSG_RGB:
		ch->osg_rgb = *(KDRV_VDOENC_OSG_RGB *)param;
		venc_osg_rgb_set(&ch->ov, &ch->osg_rgb.rgb2yuv[0][0]);
		break;
	case VDOENC_SET_OSG_PAL:
		/* the vendor: "h26xenc not support SET OSG PAL", returns 0 */
		once("OSG palette");
		break;
	case VDOENC_SET_OSG_WIN:
		ret = set_osg_win(ch, param);
		break;
	case VDOENC_SET_MASK_MOSAIC: {
		KDRV_VDOENC_MASK_MOSAIC *m = param;

		ret = venc_mosaic_set(&ch->ov, m->mosaic_blk_w, m->mosaic_blk_h);
		if (ret)
			venc_err("channel %u: mosaic block %ux%u (8, 16, 32 or 64, square)\n",
				 id, m->mosaic_blk_w, m->mosaic_blk_h);
		else
			ch->mosaic = *m;
		break;
	}
	case VDOENC_SET_MASK_PAL: {
		KDRV_VDOENC_MASK_PALETTE *m = param;

		ch->mask_pal = *m;
		venc_mask_pal_set(&ch->ov, m->pal_y, m->pal_cb, m->pal_cr);
		break;
	}
	case VDOENC_SET_MASK_WIN: {
		KDRV_VDOENC_MASK_WIN *m = param;
		u32 pt[8], i;

		for (i = 0; i < 4; i++) {
			pt[2 * i] = m->st_pos[i].pos_x;
			pt[2 * i + 1] = m->st_pos[i].pos_y;
		}
		ret = venc_mask_set(&ch->ov, m->mask_idx, m->enable, m->mosaic_en,
				    m->line_hit_opt, m->alpha, m->pal_sel, pt);
		if (ret)
			venc_err("channel %u: mask %u (line hit %u, palette %u)\n",
				 id, m->mask_idx, m->line_hit_opt, m->pal_sel);
		else
			ch->mask_win[m->mask_idx] = *m;
		break;
	}
	case VDOENC_SET_TMNR_EN:
		if (!VENC_HAS_TMNR) {
			once("TMNR");
			ret = -1;
			break;
		}
		/* h26xenc_set_tmnr_enable: applied at the next picture */
		ch->tmnr.enable = !!*(UINT32 *)param;
		ch->tmnr.given = 1;
		ch->tmnr.cnt = 0;
		venc_dbg("channel %u: TMNR %s\n", id, ch->tmnr.enable ? "on" : "off");
		ret = tmnr_buffer(ch);
		break;
	case VDOENC_SET_TMNR_PARAM:
		if (!VENC_HAS_TMNR) {
			once("TMNR");
			ret = -1;
			break;
		}
		tmnr_from_kdrv(&ch->tmnr, param);
		ch->tmnr.given = 1;
		ch->tmnr.cnt = 0;
		venc_dbg("channel %u: TMNR parameters, reference compression %u\n",
			 id, ch->tmnr.ref_cmpr);
		ret = tmnr_buffer(ch);
		break;
	case VDOENC_SET_3DNR:
	case VDOENC_SET_3DNRCB:
		once("3DNR");
		ret = -1;
		break;
	default:
		venc_wrn("channel %u: parameter %d not supported\n", id, pid);
		ret = -1;
		break;
	}
	mutex_unlock(&ch->lock);
	return ret;
}
EXPORT_SYMBOL(kdrv_videoenc_set);

INT32 kdrv_videoenc_get(UINT32 id, KDRV_VDOENC_GET_PARAM_ID pid, VOID *param)
{
	struct venc_chn *ch;
	int ret = 0;

	if (!param)
		return -1;
	/* channel-less queries */
	switch (pid) {
	case VDOENC_GET_REF_BUF:
		return ref_buf_get(param);
	case VDOENC_GET_MEM_SIZE: {
		KDRV_VDOENC_MEM_INFO *m = param;

		if (!m->width || !m->height)
			return -1;
		m->size = venc_mem_size(m->width, m->height, m->svc_layer,
					m->ltr_interval, m->tile_mode_en);
		return 0;
	}
	case VDOENC_GET_TMNR_MEM_SIZE: {
		/* h26xenc_get_tmnr_mem_size: the larger of the codecs */
		KDRV_VDOENC_TMNR_MEM_INFO *m = param;
		u32 a, b;

		if (!m->width || !m->height)
			return -1;
		a = venc_tmnr_size(VENC_CODEC_H264, m->width, m->height,
				   !!m->tmnr_ycc_enable, 0);
		b = venc_tmnr_size(VENC_CODEC_H265, m->width, m->height,
				   !!m->tmnr_ycc_enable, 0);
		m->size = max(a, b);
		return 0;
	}
	case VDOENC_GET_MODULE_INFO: {
		KDRV_VDOENC_MODULE_INFO *m = param;

		m->max_width = h26x_enc_max_width;
		m->max_height = h26x_enc_max_height;
		m->max_chip = h26x_enc_max_chip;
		m->max_chn_id = venc_max_chn;
		m->max_act_chn = venc_max_chn;
		return 0;
	}
	case VDOENC_GET_SPEC_INFO: {
		KDRV_VDOENC_HW_SPEC_INFO *s = param;

		memset(s, 0, sizeof(*s));
		s->h264.min_dim.w = s->h265.min_dim.w = 64;
		s->h264.min_dim.h = s->h265.min_dim.h = 64;
		s->h264.max_dim.w = s->h265.max_dim.w = h26x_enc_max_width;
		s->h264.max_dim.h = s->h265.max_dim.h = h26x_enc_max_height;
		s->h264.align.w = s->h265.align.w = 8;
		s->h264.align.h = s->h265.align.h = 2;
		s->h264.support_pixfmt[0] = s->h265.support_pixfmt[0] =
			KDRV_BUFTYPE_YUV420_SP;
		return 0;
	}
	default:
		break;
	}
	ch = chn_get(id);
	if (!ch)
		return -1;
	mutex_lock(&ch->lock);
	if (!ch->inited) {
		mutex_unlock(&ch->lock);
		return -1;
	}
	switch (pid) {
	case VDOENC_GET_DESC: {
		KDRV_VDOENC_DESC *d = param;

		d->addr = (uintptr_t)ch->ctx.seq_hdr;
		d->size = ch->ctx.seq_len;
		break;
	}
	case VDOENC_GET_ISIFRAME:
		*(UINT32 *)param = venc_next_type(&ch->ctx) != VENC_P_SLICE;
		break;
	case VDOENC_GET_GOPNUM:
		*(UINT32 *)param = ch->ctx.cfg.gop;
		break;
	case VDOENC_GET_RC:
		*(KDRV_VDOENC_RATE_CONTROL *)param = ch->rc_set;
		break;
	case VDOENC_GET_CBR:
		if (ch->rc_set.rc_mode != VDOENC_RC_MODE_CBR)
			memset(param, 0, sizeof(KDRV_VDOENC_CBR));
		else
			*(KDRV_VDOENC_CBR *)param = ch->rc_set.rc_param.cbr;
		break;
	case VDOENC_GET_VBR:
		if (ch->rc_set.rc_mode != VDOENC_RC_MODE_VBR)
			memset(param, 0, sizeof(KDRV_VDOENC_VBR));
		else
			*(KDRV_VDOENC_VBR *)param = ch->rc_set.rc_param.vbr;
		break;
	case VDOENC_GET_EVBR:
		if (ch->rc_set.rc_mode != VDOENC_RC_MODE_EVBR)
			memset(param, 0, sizeof(KDRV_VDOENC_EVBR));
		else
			*(KDRV_VDOENC_EVBR *)param = ch->rc_set.rc_param.evbr;
		break;
	case VDOENC_GET_FIXQP:
		if (ch->rc_set.rc_mode != VDOENC_RC_MODE_FIX_QP)
			memset(param, 0, sizeof(KDRV_VDOENC_FIXQP));
		else
			*(KDRV_VDOENC_FIXQP *)param = ch->rc_set.rc_param.fixqp;
		break;
	case VDOENC_GET_ROWRC: {
		KDRV_VDOENC_ROW_RC *k = param;
		const struct venc_rowrc *r = &ch->ctx.rrc;

		memset(k, 0, sizeof(*k));
		k->enable = r->enable;
		k->i_qp_range = r->qp_range[0];
		k->i_qp_step = r->qp_step[0];
		k->p_qp_range = r->qp_range[1];
		k->p_qp_step = r->qp_step[1];
		k->min_i_qp = r->min_qp[0];
		k->max_i_qp = r->max_qp[0];
		k->min_p_qp = r->min_qp[1];
		k->max_p_qp = r->max_qp[1];
		break;
	}
	case VDOENC_GET_AQ: {
		KDRV_VDOENC_AQ *k = param;
		const struct venc_aq *a = &ch->ctx.aq;
		unsigned int i;

		memset(k, 0, sizeof(*k));
		k->enable = a->enable;
		k->i_str = a->i_str;
		k->p_str = a->p_str;
		k->max_delta_qp = a->max_dqp;
		k->min_delta_qp = a->min_dqp;
		k->depth = a->depth;
		for (i = 0; i < 30; i++)
			k->thd_table[i] = a->th[i];
		break;
	}
	case VDOENC_GET_TMNR_EN:
		*(UINT32 *)param = ch->tmnr.enable;
		break;
	case VDOENC_GET_TMNR_PARAM:
		tmnr_to_kdrv(&ch->tmnr, param);
		break;
	case VDOENC_GET_SLICESPLIT:
		*(KDRV_VDOENC_SLICE_SPLIT *)param = ch->slice_set;
		break;
	case VDOENC_GET_GDR:
		*(KDRV_VDOENC_GDR *)param = ch->gdr_set;
		break;
	case VDOENC_GET_ROI:
		*(KDRV_VDOENC_ROI *)param = ch->roi_set;
		break;
	case VDOENC_GET_QPMAP:
		*(KDRV_VDOENC_USR_QP *)param = ch->qpmap_set;
		break;
	case VDOENC_GET_OSG_RGB:
		*(KDRV_VDOENC_OSG_RGB *)param = ch->osg_rgb;
		break;
	case VDOENC_GET_OSG_WIN: {
		KDRV_VDOENC_OSG_WIN *w = param;

		u32 idx = w->win_idx;

		if (idx >= VENC_OSG_WINS) {
			ret = -1;
		} else {
			*w = ch->osg_win[idx];
			w->win_idx = idx;
		}
		break;
	}
	case VDOENC_GET_MASK_MOSAIC:
		*(KDRV_VDOENC_MASK_MOSAIC *)param = ch->mosaic;
		break;
	case VDOENC_GET_MASK_PAL:
		*(KDRV_VDOENC_MASK_PALETTE *)param = ch->mask_pal;
		break;
	case VDOENC_GET_MASK_WIN: {
		KDRV_VDOENC_MASK_WIN *w = param;
		u32 idx = w->mask_idx;

		if (idx >= VENC_MASK_WINS) {
			ret = -1;
		} else {
			*w = ch->mask_win[idx];
			w->mask_idx = idx;
		}
		break;
	}
	default:
		venc_dbg("channel %u: parameter %d not supported\n", id, pid);
		ret = -1;
		break;
	}
	mutex_unlock(&ch->lock);
	return ret;
}
EXPORT_SYMBOL(kdrv_videoenc_get);

/* ---- platform driver ---- */

static int venc_probe(struct platform_device *pdev)
{
	struct venc_engine *e;
	struct resource *res;
	void __iomem *wrp;
	char name[32];
	u32 devid = 0;
	unsigned int i;
	int ret;

	if (venc_eng) {
		dev_err(&pdev->dev, "one engine only\n");
		return -EBUSY;
	}
	of_property_read_u32(pdev->dev.of_node, "device-id", &devid);
	if (devid) {
		dev_err(&pdev->dev, "device-id %u\n", devid);
		return -EINVAL;
	}
	e = devm_kzalloc(&pdev->dev, sizeof(*e), GFP_KERNEL);
	if (!e)
		return -ENOMEM;
	e->dev = &pdev->dev;
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	e->base = devm_ioremap_resource(&pdev->dev, res);
	if (IS_ERR(e->base))
		return PTR_ERR(e->base);
	wrp = e->base;
	e->base += VENC_REG_OFS;
	e->base_pa = res->start;
	e->irq = platform_get_irq(pdev, 0);
	if (e->irq < 0)
		return e->irq;
	ret = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;
	spin_lock_init(&e->lock);
	INIT_LIST_HEAD(&e->queue);
	init_waitqueue_head(&e->wait);
	INIT_WORK(&e->work, venc_work);
	INIT_WORK(&e->stop_work, venc_stop_work);

	/* the vendor's clock: "<base>.venc"; h26xe_clk in MHz, or in Hz as the
	 * boards' load scripts give it (380000000) */
	snprintf(name, sizeof(name), "%08lx.venc", (unsigned long)res->start);
#ifdef VENC_CHIP_CLOCKS
	VENC_CHIP_CLOCKS(e, name);	/* the chip's own clocks */
#endif
	e->clk = clk_get(&pdev->dev, name);
	if (IS_ERR(e->clk))
		e->clk = clk_get(NULL, name);
	if (IS_ERR(e->clk)) {
		dev_info(&pdev->dev, "no clock %s, running without\n", name);
		e->clk = NULL;
	} else if (h26xe_clk) {
		unsigned long hz = h26xe_clk > 100000 ? h26xe_clk : (unsigned long)h26xe_clk * 1000000;

		if (clk_set_rate(e->clk, hz))
			dev_warn(&pdev->dev, "h26xe_clk %lu Hz not set\n", hz);
	}
	venc_eng = e;
	/*
	 * h26x_init_wrapper()'s values once the clock runs: the clock is off
	 * at boot on NA51103 (its node has no do_enable), and written before
	 * it the wrapper kept nothing, the codec stayed disabled (its window
	 * read 0, version included) and no job ever ended on silicon. So a
	 * clock that does not start fails the probe.
	 */
	ret = hw_clk(true);
	if (ret)
		goto err;
#ifdef VENC_CHIP_INIT
	VENC_CHIP_INIT(wrp);	/* the chip's wrapper around the codec */
#else
	writel(0x1000, wrp + VENC_WRP_CODEC_EN);
	writel(0x1f, wrp + VENC_WRP_1_CFG);
	writel(0x1000, wrp + VENC_WRP_1_CACHE);
#endif

	venc_max_chn = max_total_cam_ch ? max_total_cam_ch : h26x_enc_max_chn;
	venc_chns = kcalloc(venc_max_chn, sizeof(*venc_chns), GFP_KERNEL);
	if (!venc_chns) {
		ret = -ENOMEM;
		goto err;
	}
	for (i = 0; i < venc_max_chn; i++) {
		venc_chns[i].id = i;
		mutex_init(&venc_chns[i].lock);
	}
	e->wq = alloc_ordered_workqueue("venc", WQ_HIGHPRI);
	if (!e->wq) {
		ret = -ENOMEM;
		goto err;
	}
	ret = request_irq(e->irq, venc_isr, 0, "venc", e);
	if (ret)
		goto err;
	if (!hw_init())
		dev_warn(&pdev->dev, "engine reset not acknowledged\n");
	dev_info(&pdev->dev, "H.26x encoder at 0x%08lx irq %d, version 0x%08x, clock %lu Hz, %u channels, %s mode\n",
		 (unsigned long)res->start, e->irq, rd(VENC_VERSION), e->clk ? clk_get_rate(e->clk) : 0,
		 venc_max_chn, h26x_enc_link_list ? "link-list" : "direct");
	return 0;
err:
	if (e->wq)
		destroy_workqueue(e->wq);
	kfree(venc_chns);
	venc_chns = NULL;
	hw_clk(false);
	if (e->clk)
		clk_put(e->clk);
#ifdef VENC_CHIP_CLOCKS_PUT
	VENC_CHIP_CLOCKS_PUT();
#endif
	venc_eng = NULL;
	return ret;
}

static int venc_remove(struct platform_device *pdev)
{
	struct venc_engine *e = venc_eng;
	unsigned int i;

	if (!e)
		return 0;
	for (i = 0; i < venc_max_chn; i++)
		if (venc_chns[i].used)
			kdrv_videoenc_close(i);
	flush_workqueue(e->wq);
	destroy_workqueue(e->wq);
	wr(VENC_INT_EN, 0);
	free_irq(e->irq, e);
	hw_clk(false);
	if (e->clk)
		clk_put(e->clk);
#ifdef VENC_CHIP_CLOCKS_PUT
	VENC_CHIP_CLOCKS_PUT();
#endif
	kfree(venc_chns);
	venc_chns = NULL;
	venc_eng = NULL;
	return 0;
}

static const struct of_device_id venc_of_match[] = {
	{ .compatible = VENC_OF_COMPAT },
	{ }
};
MODULE_DEVICE_TABLE(of, venc_of_match);

static struct platform_driver venc_driver = {
	.probe = venc_probe,
	.remove = venc_remove,
	.driver = {
		.name = VENC_DRV_NAME,
		.of_match_table = venc_of_match,
	},
};

static int __init venc_init(void)
{
	int ret;

	ret = platform_driver_register(&venc_driver);
	if (ret)
		return ret;
	ret = venc_proc_init();
	if (ret)
		platform_driver_unregister(&venc_driver);
	return ret;
}

static void __exit venc_exit(void)
{
	venc_proc_exit();
	platform_driver_unregister(&venc_driver);
}

module_init(venc_init);
module_exit(venc_exit);

#ifndef VENC_MOD_DESC
#define VENC_MOD_DESC "NA51103 H.264/H.265 encoder (open replacement for kdrv_venc)"
#endif
MODULE_DESCRIPTION(VENC_MOD_DESC);
MODULE_AUTHOR("OpenIPC");
MODULE_LICENSE("GPL");
