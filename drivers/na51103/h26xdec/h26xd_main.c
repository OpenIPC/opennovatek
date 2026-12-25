// SPDX-License-Identifier: GPL-2.0
/*
 * open_h26xdec: the NA51103 H.264 / H.265 decoder driver (replaces the
 * vendor's hdal/kdrv_videodec/h26xdec.ko), called by kflow_videodec through
 * kdrv_videodec_h26x_*(). Behaviour and registers: docs/h26xdec.md.
 *
 * One hardware engine, one picture at a time: kflow queues a picture with
 * H26XD_SET_INIT and starts it with kdrv_videodec_h26x_trigger(); a single
 * worker takes the started pictures in order, parses the parameter sets and
 * the first slice header, keeps the channel's reference frames, builds the
 * register list, fires it and waits for the job interrupt, then reports
 * through the callbacks set with H26XD_SET_CB_FUNC.
 *
 * H.264: I, P and B frame pictures (Baseline / Main / High; no field
 * pictures or FMO). H.265: Main (8-bit 4:2:0). Jobs are called back when
 * their picture is output, in display order. See the README.
 */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/io.h>
#include <linux/interrupt.h>
#include <linux/clk.h>
#include <linux/dma-mapping.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <linux/workqueue.h>
#include <linux/completion.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <linux/ratelimit.h>
#include <linux/delay.h>
#include <linux/math64.h>
#include <kdrv_videodec/kdrv_videodec.h>
#include <kwrap/cpu.h>
#include <nvt_abi.h>
#include "h264_ps.h"
#include "h264_dpb.h"
#include "h26xd_hw.h"
#include "h265_ps.h"
#include "h265_dpb.h"
#include "h265_hw.h"

#define DRV_NAME		"h26xdec"
#define H26XD_VERSION		"1.1.0"
#define H26XD_MAX_CHN		128
#define H26XD_KBUF_SIZE		0x4000
/*
 * Each channel's bitstream block: the H.264 BSDMA descriptor and the H.265
 * bitstream table, in a coherent area per channel slot, as the vendor's
 * driver keeps them per channel. The hardware does not care; qemu-bench's
 * decoder model tells the streams apart by these addresses, and one shared
 * block made it decode all channels as one stream, replaying every held
 * picture from the last IRAP (about half of the emulated CPUs' time with
 * six cameras).
 */
#define H26XD_CBUF_SIZE		0x480
#define CB_BSDMA		0x000	/* H264D_BSDMA_SIZE */
#define CB_H265_BS		0x240	/* H265_BS_TABLE_SIZE */
#define H26XD_LL_WORDS		256
#define KDRV_BUFTYPE_YUV420_SP	4
#define KDRV_BUFTYPE_YUV420_SCE	5
#define KDRV_BUFTYPE_YUV420_16x2	7

/* ---- module parameters (the vendor's names) ---- */
static int max_total_cam_ch = 32;
module_param(max_total_cam_ch, int, 0444);
MODULE_PARM_DESC(max_total_cam_ch, "active channel number");
/*
 * Slots: max_total_cam_ch channels can be open; up to as many more slots
 * (H26XD_MAX_CHN at most) let a closed channel's slot wait for its
 * teardown while kflow reopens at once (a codec switch with every channel
 * in use).
 */
static int h26xd_slots;
static uint h26xd_max_width = 4096;
module_param(h26xd_max_width, uint, 0444);
MODULE_PARM_DESC(h26xd_max_width, "Max Width");
static uint h26xd_max_height = 4096;
module_param(h26xd_max_height, uint, 0444);
MODULE_PARM_DESC(h26xd_max_height, "Max Height");
/*
 * The H.265 stages' hardware watchdog (AD 0x08c, BIN 0x0e0), as the
 * vendor's H265Dec_SetHwTimeout: hw_timeout_delay core clocks, more for a
 * picture over 1920x1088 and an access unit over 100 KiB. A stage that
 * stalls (a keyframe cut short by its camera, on which the parser never
 * ends) then stops with its timeout status within some 25 ms, instead of
 * the list waiting out hw_run's 500 ms with every channel held up. 0 turns
 * it off (the list's own timeout only). Not offered on a chip with the
 * FIFO flow (NA51068): that one keeps its fixed load and its AD interrupts
 * off, so the settings would do nothing there.
 */
static uint hw_timeout_delay = 3750000;
static uint real_pclk_rate = 150000000;
#if !H26XD_CHIP_H265_FIFO
module_param(hw_timeout_delay, uint, 0644);
MODULE_PARM_DESC(hw_timeout_delay, "H.265 stage watchdog in core clocks (0: none)");
module_param(real_pclk_rate, uint, 0644);
MODULE_PARM_DESC(real_pclk_rate, "core clock rate the watchdog's access-unit allowance is reckoned in");
#endif
static int h26xd_max_buf_num = 0;
module_param(h26xd_max_buf_num, int, 0444);
MODULE_PARM_DESC(h26xd_max_buf_num, "Max Total Buffer Number of KDRV can be used to decoder (unused)");
static uint h264_max_support_sps = H264_MAX_SPS;
module_param(h264_max_support_sps, uint, 0444);
MODULE_PARM_DESC(h264_max_support_sps, "h264 max support SPS");
static uint h264_max_support_pps = H264_MAX_PPS;
module_param(h264_max_support_pps, uint, 0444);
MODULE_PARM_DESC(h264_max_support_pps, "h264 max support PPS");
static uint h265_max_support_vps = 16, h265_max_support_sps = 16, h265_max_support_pps = 64;
static uint h265_max_support_st = 64;
module_param(h265_max_support_vps, uint, 0444);
module_param(h265_max_support_sps, uint, 0444);
module_param(h265_max_support_pps, uint, 0444);
module_param(h265_max_support_st, uint, 0444);
MODULE_PARM_DESC(h265_max_support_vps, "h265 max support VPS (unused)");
static int h26xd_dbglevel;
module_param(h26xd_dbglevel, int, 0644);
MODULE_PARM_DESC(h26xd_dbglevel, "h26xd log message level");
static int h26xd_dbgpos, h26xd_dbg_mode;
module_param(h26xd_dbgpos, int, 0644);
module_param(h26xd_dbg_mode, int, 0644);
static uint h26xd_hw_gate = 1;
module_param(h26xd_hw_gate, uint, 0644);
MODULE_PARM_DESC(h26xd_hw_gate, "1 for enable hw auto gating, 0 for always release (accepted, unused)");
static uint h26xd_fail_damnit;
module_param(h26xd_fail_damnit, uint, 0644);
static uint h26xd_err_count_thd = 10;
module_param(h26xd_err_count_thd, uint, 0644);
MODULE_PARM_DESC(h26xd_err_count_thd, "threshold of message to print hw_timeout or dec_isr_err");
static uint address_check, lose_pic_handle_flags, save_bs_cnt;
/*
 * As the vendor's: H.264 pictures write no co-located MB info (stock apps'
 * output buffers hold the frame alone); 0 writes it after the frame when
 * the flow's mbinfo buffer has the room. B pictures predict from it (both
 * direct modes; without it a temporal direct picture is concealed whole),
 * so a channel that has them gets buffers of the driver's own either way.
 */
static uint disable_mv_wo = 1;
static uint h264_gap_drop_counter, h265_gap_drop_counter, h265_fifo_mode;
static int h264d_print_addr, h264d_auto_sw_reset, callback_wq = 1, h264d_clk, h265d_clk;
static uint dump_bs_msg[4];
static int dump_bs_msg_n;
static char *dump_file_path = "/mnt/sd";
module_param(address_check, uint, 0644);
module_param(disable_mv_wo, uint, 0644);
MODULE_PARM_DESC(disable_mv_wo, "1 (default): H.264 writes co-located MB info only for channels with B pictures; 0: for all, where the output buffer has room");
module_param(lose_pic_handle_flags, uint, 0644);
module_param(save_bs_cnt, uint, 0644);
module_param(h264_gap_drop_counter, uint, 0444);
module_param(h265_gap_drop_counter, uint, 0444);
module_param(h265_fifo_mode, uint, 0444);
module_param(h264d_print_addr, int, 0644);
module_param(h264d_auto_sw_reset, int, 0644);
module_param(callback_wq, int, 0444);
module_param(h264d_clk, int, 0444);
module_param(h265d_clk, int, 0444);
module_param_array(dump_bs_msg, uint, &dump_bs_msg_n, 0644);
module_param(dump_file_path, charp, 0444);
MODULE_PARM_DESC(address_check, "accepted for the vendor scripts; not used");

/* ---- state ---- */
/*
 * A channel slot: free, open, or closed by the caller but not yet torn
 * down (its last pictures, references and tables go in close_work, under
 * the hardware mutex: close may be called in atomic context, from em's
 * putjob).
 */
#define H26XD_CHN_FREE		0
#define H26XD_CHN_OPEN		1
#define H26XD_CHN_CLOSING	2

struct h26xd_chn {
	int used;			/* H26XD_CHN_* */
	u32 handle;
	int codec;			/* KDRV_VDODEC_ENGINE_* */
	/*
	 * The parameter set tables (H.264 ~107 KB, H.265 ~305 KB) are
	 * allocated by the decoding worker before the channel's first
	 * picture, not by open, which runs in atomic context.
	 */
	struct h264_sps *sps;		/* [H264_MAX_SPS] */
	struct h264_pps *pps;		/* [H264_MAX_PPS] */
	struct h264_dpb dpb;		/* the pictures, for both codecs */
	struct h265_sps *hsps;		/* [H265_MAX_SPS] */
	struct h265_pps *hpps;		/* [H265_MAX_PPS] */
	struct h265_state hst;
	u8 seen_b;			/* a B slice was decoded: reorder */
	/* H.264 with B pictures: each picture slot's co-located MB info */
	struct {
		void *va;
		dma_addr_t pa;
		u32 size;
	} col[H264_DPB_SIZE];
	u32 dec_ok, dec_err, dropped;
};

struct h26xd_job {
	struct list_head node;
	struct h26xd_chn *chn;
	KDRV_VDODEC_H26X_DATA *data;
	int started;
};

struct h26xd_dev {
	struct device *dev;
	void __iomem *base;
	int irq;
	struct clk *clk[5];
	u32 *kbuf;			/* tables and the list, coherent */
	dma_addr_t kbuf_pa;
	u8 *cbuf;			/* the channels' bitstream blocks, coherent */
	dma_addr_t cbuf_pa;
	struct completion done;
	u32 int_flags;			/* H.264 INT_FLG of the last job */
	u32 h265_ad, h265_bin;		/* H.265 AD / BIN status of the last job */
	u32 h265_dma_conf;		/* the last BIN dma_conf (the next AD's) */
	u8 h265_slot;			/* list read-back slot, alternating */
	u8 h265_running;		/* the list in flight is H.265's */
	int last_codec;			/* KDRV_VDODEC_ENGINE_* of the last job, 0 none since probe */
	void *h265_work;		/* H26XD_CHIP_H265_FIFO: the work areas */
	dma_addr_t h265_work_pa;
	u32 h265_work_size;
	u8 job_id;
};

static struct h26xd_dev *hd;
static struct h26xd_chn chns[H26XD_MAX_CHN];
static DEFINE_SPINLOCK(h26xd_lock);
static LIST_HEAD(queued);		/* set, not yet triggered */
static LIST_HEAD(ready);		/* triggered */
static KDRV_VDODEC_H26X_CB_OPS cb_ops;
/* H.265 work (CABAC/bin) buffer from user space (VDODEC_IOCTL_SET_H265D_CABAC_BUF) */
static KDRV_VDODEC_H265_CABAC_BUF cabac;
static struct workqueue_struct *h26xd_wq;
static struct work_struct h26xd_work;
static struct work_struct h26xd_close_work;
static DEFINE_MUTEX(h26xd_hw_mutex);
static bool close_pending;		/* a closed channel to tear down, under h26xd_lock */
static struct proc_dir_entry *proc_dir;
static u32 stat_jobs, stat_fail, stat_timeout, stat_hw_err;
/* One limit for a list timeout's two lines (hw_run's register state, the
 * H.265 picture after it), so that neither is printed without the other. */
static DEFINE_RATELIMIT_STATE(tmo_rs, DEFAULT_RATELIMIT_INTERVAL, DEFAULT_RATELIMIT_BURST);
static bool tmo_logged;
static u64 busy_ns;

#define dbg(lvl, fmt, ...) do { if (h26xd_dbglevel >= (lvl)) pr_info(DRV_NAME ": " fmt, ##__VA_ARGS__); } while (0)

static inline u32 rd(u32 off) { return readl(hd->base + off); }
static inline void wr(u32 off, u32 v) { writel(v, hd->base + off); }

static struct h26xd_chn *chn_of(u32 handle)
{
	u32 slot = handle & 0xff, engine = (handle & 0xffffff) >> 8;
	struct h26xd_chn *c;

	if (engine != KDRV_VDODEC_ENGINE_H264 && engine != KDRV_VDODEC_ENGINE_H265)
		return NULL;
	if (slot >= H26XD_MAX_CHN || (int)slot >= h26xd_slots)
		return NULL;
	c = &chns[slot];
	return c->used == H26XD_CHN_OPEN && c->handle == handle ? c : NULL;
}

/* ---- exported interface ---- */

/*
 * Any context: kflow_videodec opens channels from em's putjob (em's lock
 * held, interrupts off, often in em's callback tasklet). Nothing here
 * sleeps or allocates; the tables come with the first picture.
 */
int kdrv_videodec_h26x_open(unsigned int chip, unsigned int engine)
{
	struct h26xd_chn *c = NULL;
	unsigned long flags;
	int i, open = 0;

	if (engine != KDRV_VDODEC_ENGINE_H264 && engine != KDRV_VDODEC_ENGINE_H265)
		return -2;
	if (chip != 0)
		return -1;
	spin_lock_irqsave(&h26xd_lock, flags);
	for (i = 0; i < h26xd_slots; i++)
		open += chns[i].used == H26XD_CHN_OPEN;
	for (i = 0; i < h26xd_slots && open < max_total_cam_ch; i++) {
		if (chns[i].used == H26XD_CHN_FREE) {
			c = &chns[i];
			memset(c, 0, sizeof(*c));
			c->used = H26XD_CHN_OPEN;
			c->codec = engine;
			c->handle = chip << 24 | engine << 8 | i;
			h264_dpb_init(&c->dpb);
			h265_state_init(&c->hst);
			break;
		}
	}
	spin_unlock_irqrestore(&h26xd_lock, flags);
	if (!c) {
		pr_err(DRV_NAME ": no free channel (max_total_cam_ch %d)\n", max_total_cam_ch);
		return -1;
	}
	dbg(1, "open %s -> 0x%x\n", engine == KDRV_VDODEC_ENGINE_H264 ? "H.264" : "H.265", c->handle);
	return c->handle;
}
EXPORT_SYMBOL(kdrv_videodec_h26x_open);

static void release_refs(struct h26xd_chn *c, const int *rel, int n)
{
	int i;

	for (i = 0; i < n; i++) {
		struct h264_pic *p = &c->dpb.pic[rel[i]];

		if (cb_ops.free_buf)
			cb_ops.free_buf(p->y, c->handle, p->frame_id);
	}
}

/* move the pictures the DPB outputs now (POC order) to done, for their callbacks */
static void dpb_output(struct h26xd_chn *c, u32 max_pending, struct list_head *done)
{
	int out[H264_DPB_SIZE], i, n = h264_dpb_bump(&c->dpb, max_pending, out);

	for (i = 0; i < n; i++) {
		struct h26xd_job *j = c->dpb.pic[out[i]].owner;

		c->dpb.pic[out[i]].owner = NULL;
		if (j)
			list_add_tail(&j->node, done);
	}
}

static void run_callbacks(struct list_head *done)
{
	struct h26xd_job *j, *t;

	list_for_each_entry_safe(j, t, done, node) {
		list_del(&j->node);
		if (cb_ops.callback)
			cb_ops.callback(&j->data->result);
		kfree(j);
	}
}

/*
 * The worker's callbacks (process context): with bottom halves off, so
 * that the tasklet em completes the decoder's jobs in (and the scheduling
 * it starts) runs here when they are turned back on, instead of waking
 * ksoftirqd for each picture. The vendor's driver calls back from its
 * tasklet and interrupt handler, where that is so anyway.
 */
static void run_callbacks_bh(struct list_head *done)
{
	if (list_empty(done))
		return;
	local_bh_disable();
	run_callbacks(done);
	local_bh_enable();
}

static void chn_free_col(struct h26xd_chn *c, int slot)
{
	if (c->col[slot].va)
		dma_free_coherent(hd->dev, c->col[slot].size, c->col[slot].va, c->col[slot].pa);
	c->col[slot].va = NULL;
	c->col[slot].size = 0;
}

/*
 * The MB info buffer of a picture slot that is free (no reference uses
 * it), at least size bytes; 0 without memory: such a picture is decoded,
 * B pictures that predict from its motion are not right.
 */
static u32 chn_get_col(struct h26xd_chn *c, int slot, u32 size)
{
	if (c->col[slot].size < size) {
		chn_free_col(c, slot);
		size = PAGE_ALIGN(size);
		c->col[slot].va = dma_alloc_coherent(hd->dev, size, &c->col[slot].pa,
						     GFP_KERNEL | __GFP_NOWARN);
		if (!c->col[slot].va) {
			pr_warn_ratelimited(DRV_NAME ": 0x%x: no memory for a B picture's references (%u bytes)\n",
					    c->handle, size);
			return 0;
		}
		c->col[slot].size = size;
	}
	return (u32)c->col[slot].pa;
}

static void chn_free_tables(struct h26xd_chn *c)
{
	int i;

	for (i = 0; i < H264_DPB_SIZE; i++)
		chn_free_col(c, i);
	vfree(c->sps);
	vfree(c->pps);
	vfree(c->hsps);
	vfree(c->hpps);
	c->sps = NULL;
	c->pps = NULL;
	c->hsps = NULL;
	c->hpps = NULL;
}

/* the worker, hardware mutex held: the channel's tables before its first picture */
static int chn_get_tables(struct h26xd_chn *c)
{
	if (c->codec == KDRV_VDODEC_ENGINE_H264) {
		if (!c->sps)
			c->sps = vzalloc(sizeof(*c->sps) * H264_MAX_SPS);
		if (!c->pps)
			c->pps = vzalloc(sizeof(*c->pps) * H264_MAX_PPS);
		return c->sps && c->pps ? 0 : -ENOMEM;
	}
	if (!c->hsps)
		c->hsps = vzalloc(sizeof(*c->hsps) * H265_MAX_SPS);
	if (!c->hpps)
		c->hpps = vzalloc(sizeof(*c->hpps) * H265_MAX_PPS);
	return c->hsps && c->hpps ? 0 : -ENOMEM;
}

/*
 * The closed channels' teardown in process context, hardware mutex held
 * (not while a picture of theirs decodes): decoded pictures still waiting
 * go out, the references are released, the tables freed, and the slot is
 * free again. Run by close_work, and by the decoding worker between two
 * pictures, so that other channels' pictures do not hold a closed
 * channel's buffers back.
 */
static void close_pending_locked(void)
{
	unsigned long flags;
	bool any;
	int i;

	spin_lock_irqsave(&h26xd_lock, flags);
	any = close_pending;
	close_pending = false;
	spin_unlock_irqrestore(&h26xd_lock, flags);
	if (!any)
		return;
	for (i = 0; i < H26XD_MAX_CHN; i++) {
		struct h26xd_chn *c = &chns[i];
		int rel[H264_DPB_SIZE], n;
		LIST_HEAD(out);

		if (READ_ONCE(c->used) != H26XD_CHN_CLOSING)
			continue;
		dpb_output(c, 0, &out);
		run_callbacks_bh(&out);
		n = h264_dpb_flush(&c->dpb, rel);
		release_refs(c, rel, n);
		chn_free_tables(c);
		dbg(1, "close 0x%x done\n", c->handle);
		spin_lock_irqsave(&h26xd_lock, flags);
		c->used = H26XD_CHN_FREE;
		spin_unlock_irqrestore(&h26xd_lock, flags);
	}
}

static void h26xd_close_worker(struct work_struct *w)
{
	mutex_lock(&h26xd_hw_mutex);
	close_pending_locked();
	mutex_unlock(&h26xd_hw_mutex);
}

/*
 * Any context (kflow_videodec closes from em's putjob on a codec change
 * and from em's stop): the handle is dead at once and its queued pictures
 * fail now; the rest is close_work's.
 */
int kdrv_videodec_h26x_close(unsigned int handle)
{
	struct h26xd_chn *c;
	struct h26xd_job *j, *t;
	unsigned long flags;
	LIST_HEAD(drop);

	if (!handle)
		return 0;
	spin_lock_irqsave(&h26xd_lock, flags);
	c = chn_of(handle);
	if (!c) {
		spin_unlock_irqrestore(&h26xd_lock, flags);
		return -2;
	}
	c->used = H26XD_CHN_CLOSING;
	close_pending = true;
	list_for_each_entry_safe(j, t, &queued, node)
		if (j->chn == c)
			list_move_tail(&j->node, &drop);
	list_for_each_entry_safe(j, t, &ready, node)
		if (j->chn == c)
			list_move_tail(&j->node, &drop);
	spin_unlock_irqrestore(&h26xd_lock, flags);

	list_for_each_entry(j, &drop, node) {
		j->data->result.status = -1;
		j->data->result.frame_id = j->data->param.frame_id;
		j->data->result.fd = j->data->param.fd;
	}
	run_callbacks(&drop);
	queue_work(h26xd_wq, &h26xd_close_work);
	dbg(1, "close 0x%x\n", handle);
	return 0;
}
EXPORT_SYMBOL(kdrv_videodec_h26x_close);

/* a buffer the engine can address: all of it below 4 GiB (addresses are longs) */
static bool buf_pa32(const KDRV_VDODEC_BUFFER_INFO *b)
{
	return b->size >= 0 && nvt_pa32_ok(b->addr_pa, (u32)b->size);
}

static int set_initial(u32 handle, KDRV_VDODEC_H26X_DATA *data)
{
	const KDRV_VDODEC_H26X_PARAM *p;
	struct h26xd_job *j;
	struct h26xd_chn *c;
	unsigned long flags;

	if (!data || !cb_ops.callback)
		return -1;
	p = &data->param;
	if (!buf_pa32(&p->in_bs_buffer) || !buf_pa32(&p->in_bs_buffer2) ||
	    !buf_pa32(&p->out_frame_buffer) || !buf_pa32(&p->mbinfo_buffer) ||
	    !buf_pa32(&p->sub_out_frame_buffer)) {
		pr_err_ratelimited(DRV_NAME ": set init: job %u: a buffer above 4 GiB\n", p->frame_id);
		return -1;
	}
	j = kzalloc(sizeof(*j), GFP_ATOMIC);
	if (!j)
		return -1;
	j->data = data;
	spin_lock_irqsave(&h26xd_lock, flags);
	c = chn_of(handle);
	if (!c || (data->param.codec_type == KDRV_VDODEC_CODEC_H264) !=
		  (c->codec == KDRV_VDODEC_ENGINE_H264)) {
		spin_unlock_irqrestore(&h26xd_lock, flags);
		kfree(j);
		pr_err_ratelimited(DRV_NAME ": set init: bad handle 0x%x or codec %u\n",
				   handle, data->param.codec_type);
		return -1;
	}
	j->chn = c;
	data->job_idx = data->param.frame_id;
	list_add_tail(&j->node, &queued);
	spin_unlock_irqrestore(&h26xd_lock, flags);
	return 0;
}

int kdrv_videodec_h26x_trigger(unsigned int handle, void *p_param)
{
	struct h26xd_job *j, *found = NULL;
	struct h26xd_chn *c;
	unsigned long flags;

	spin_lock_irqsave(&h26xd_lock, flags);
	c = chn_of(handle);
	if (c) {
		list_for_each_entry(j, &queued, node) {
			if (j->chn == c && (!p_param || j->data == p_param)) {
				found = j;
				break;
			}
		}
		if (found)
			list_move_tail(&found->node, &ready);
	}
	spin_unlock_irqrestore(&h26xd_lock, flags);
	if (!found) {
		pr_err_ratelimited(DRV_NAME ": trigger 0x%x: no picture set\n", handle);
		return c ? -1 : -2;
	}
	queue_work(h26xd_wq, &h26xd_work);
	return 0;
}
EXPORT_SYMBOL(kdrv_videodec_h26x_trigger);

int kdrv_videodec_h26x_set(unsigned int handle, KDRV_VDODEC_H26X_PARAM_ID id, void *param)
{
	switch (id) {
	case H26XD_SET_INIT:
		return set_initial(handle, param);
	case H26XD_SET_CB_FUNC:
		if (!param)
			return -1;
		cb_ops = *(KDRV_VDODEC_H26X_CB_OPS *)param;
		return 0;
	case H265D_SET_CABAC_BUF: {
		const KDRV_VDODEC_H265_CABAC_BUF *cb = param;

		if (!cb)
			return -1;
		/* a range in the 32-bit address space (user space passes it through ioctl) */
		if (!buf_pa32(&cb->cabac_buffer)) {
			pr_err(DRV_NAME ": CABAC buffer 0x%lx+%d out of range\n",
			       cb->cabac_buffer.addr_pa, cb->cabac_buffer.size);
			return -1;
		}
		mutex_lock(&h26xd_hw_mutex);
		cabac = *cb;
		mutex_unlock(&h26xd_hw_mutex);
		return 0;
	}
	case H265D_RELEASE_CABAC_BUF:
		mutex_lock(&h26xd_hw_mutex);
		memset(&cabac, 0, sizeof(cabac));
		mutex_unlock(&h26xd_hw_mutex);
		return 0;
	case H26XD_SET_FLUSH:
		/* process context: the pictures triggered and the channels closed so far are done */
		flush_workqueue(h26xd_wq);
		return 0;
	default:
		pr_err(DRV_NAME ": set 0x%x: unknown id %d\n", handle, id);
		return -1;
	}
}
EXPORT_SYMBOL(kdrv_videodec_h26x_set);

int kdrv_videodec_h26x_get(unsigned int handle, KDRV_VDODEC_H26X_PARAM_ID id, void *param)
{
	if (!param)
		return -1;
	if (id == H26XD_GET_CHIP_INFO) {
		u8 *p = param;

		p[0] = 1;			/* chips */
		p[1] = 1;			/* engines */
		p[2] = min(max_total_cam_ch, H26XD_MAX_CHN);
		return 0;
	}
	if (id == H265D_GET_CABAC_BUF_SIZE) {
		/* {size out, width, height}: the vendor's sizing, for kflow */
		u32 *p = param, w = p[1], h = p[2];

		if ((u64)w * h > (u64)h26xd_max_width * h26xd_max_height) {
			p[0] = 0;
			return -1;
		}
		p[0] = ((2 * (((h >> 4) * 0xa0 + 0x43) & ~0x3fu) + 0x7f) & ~0x7fu) +
		       ((w * h * 9 / 20 + 0x7f) & ~0x7fu);
		return 0;
	}
	pr_err(DRV_NAME ": get 0x%x: unknown id %d\n", handle, id);
	return -1;
}
EXPORT_SYMBOL(kdrv_videodec_h26x_get);

/* ---- hardware ---- */

static irqreturn_t h26xd_isr(int irq, void *arg)
{
	u32 sts = rd(H26XD_JOB_INT_STS), ad, bin;

	if (H26XD_CHIP_H264_IRQ_FLG && !hd->h265_running && (rd(H264D_INT_FLG) & 0x1f))
		sts |= 1;	/* the chip raises it from the core's flags */
	if (sts & 1) {
		/* H.264 job */
		wr(H26XD_JOB_INT_ACK, 1);
		hd->int_flags = rd(H264D_INT_FLG);
		wr(H264D_INT_FLG, hd->int_flags);
		complete(&hd->done);
		return IRQ_HANDLED;
	}
	/* H.265: the stages' status bits, written back to take them */
	ad = rd(H265_AD_BASE) & H265_STS_MASK;
	bin = rd(H265_BIN_BASE) & H265_STS_MASK;
	if (!ad && !bin)
		return IRQ_NONE;
	wr(H265_AD_BASE, ad);
	wr(H265_BIN_BASE, bin);
	hd->h265_ad |= ad;
	hd->h265_bin |= bin;
	/* the parser's watchdog: BIN never runs, the picture is lost now */
	if (bin || (ad & H265_STS_TIMEOUT)) {
		wr(H265_AD_BASE + 0xdc, 0);
		wr(H265_BIN_BASE + 0xdc, 0);
		complete(&hd->done);
	}
	return IRQ_HANDLED;
}

static void hw_reset_ll(void)
{
	int i;

	wr(H26XD_LL_CTRL, 1);
	for (i = 0; H26XD_CHIP_LL_RESET_POLL && i < 256 && !(rd(H26XD_LL_STS) & 0x80000000); i++)
		udelay(1);
	wr(H26XD_LL_CTRL, 0);
}

/* wait (up to 256 us) for bits of a register to clear */
static void hw_poll_clear(u32 off, u32 bits)
{
	int i;

	for (i = 0; i < 256 && (rd(off) & bits); i++)
		udelay(1);
}

/* the bus wraps' and the H.264 BIN stage's resets (NA51068's imvq_init) */
static void __maybe_unused hw_reset_wraps(void)
{
	wr(0x0004, rd(0x0004) | 0x10001);
	hw_poll_clear(0x0004, 1);
	hw_poll_clear(0x0004, 0x10000);
	wr(H264D_BIN_CTRL, rd(H264D_BIN_CTRL) | 1);
	hw_poll_clear(H264D_BIN_CTRL, 1);
	wr(0x0004, rd(0x0004) | 0x10);
	hw_poll_clear(0x0004, 0x10);
	wr(0x0004, rd(0x0004) | 0x100);
	hw_poll_clear(0x0004, 0x100);
	wr(H264D_BIN_CTRL, rd(H264D_BIN_CTRL) | 2);
}

/*
 * Before the first H.265 picture after an H.264 one (or the first since
 * probe, which may follow another instance's H.264): take the engine from
 * the H.264 side as the vendor does. The H.264 list leaves 0x1800 = 2 (the
 * codec select on H.264) and its BIN stage started (0x1814 = 2), and the
 * NA51103 H.265 list writes neither; with them so, every H.265 picture's
 * BIN stage stalls (AD done, BIN watchdog) until a reboot. The vendor's
 * IMVQ_VDEC_CheckH264Enable resets the H.264 side when 0x1800 is not 0,
 * VPU_AcquireHW(1) clears 0x1800 bit 1 and VPU_ResetHW(1) re-enables the
 * bus wraps. Only on a codec change: pictures of one codec pay nothing.
 */
static void hw_h264_off(void)
{
	wr(H264D_BIN_CTRL, rd(H264D_BIN_CTRL) & ~2u);
	wr(H264D_CTRL, rd(H264D_CTRL) | 1);
	hw_poll_clear(H264D_CTRL, 1);
	wr(H264D_BIN_CTRL, 1);
	hw_poll_clear(H264D_BIN_CTRL, 1);
	wr(H26XD_AUX_MODE, rd(H26XD_AUX_MODE) & ~2u);
	wr(0x0004, rd(0x0004) | H26XD_CHIP_WRAP_ENABLE);
}

static void hw_codec_switch(int codec)
{
	if (codec == hd->last_codec)
		return;
	if (H26XD_CHIP_H265_TAKES_ENGINE && codec != KDRV_VDODEC_ENGINE_H264)
		hw_h264_off();
	hd->last_codec = codec;
}

/* run one list; 0 when it ran to its end and the picture is done */
static int hw_run(u32 ll_pa)
{
	unsigned long left;
	u64 t0 = ktime_get_ns();

	reinit_completion(&hd->done);
	hd->int_flags = 0;
	hd->h265_ad = hd->h265_bin = 0;
	if (H26XD_CHIP_LL_CFG)
		wr(H26XD_LL_CFG, rd(H26XD_LL_CFG) | 0xff00);
	wr(H26XD_LL_ADDR, ll_pa);
	wmb();
	wr(H26XD_LL_CTRL, 2);
	left = wait_for_completion_timeout(&hd->done, msecs_to_jiffies(500));
	busy_ns += ktime_get_ns() - t0;
	if (!left) {
		stat_timeout++;
		/* the stages' state as the list left them, before the reset */
		tmo_logged = __ratelimit(&tmo_rs);
		if (tmo_logged)
			pr_err(DRV_NAME ": hardware timeout (list end 0x%08x, flags 0x%x; H.265 AD 0x%08x "
			       "BIN 0x%08x err 0x%x bins %u)\n",
			       rd(H26XD_LL_LAST_VAL), rd(H264D_INT_FLG), rd(H265_AD_BASE),
			       rd(H265_BIN_BASE), rd(H265_AD_ERR), rd(H265_AD_BIN_LEN));
		wr(H264D_CTRL, 1);
		hw_reset_ll();
		return -ETIMEDOUT;
	}
	if (rd(H26XD_LL_LAST_VAL) != H26XD_LL_END) {
		/* an H.265 stage's watchdog is reported by h265_decode, with its picture */
		if (!(hd->h265_ad & H265_STS_TIMEOUT))
			pr_err_ratelimited(DRV_NAME ": list stopped at 0x%08x 0x%08x\n",
					   rd(H26XD_LL_LAST_CMD), rd(H26XD_LL_LAST_VAL));
		hw_reset_ll();
		return -EIO;
	}
	return 0;
}

/* layout of the coherent buffer */
#define KB_LL		0x0000
#define KB_QMAT		0x0800
#define KB_RPIC_DPB	0x0900
#define KB_RPIC_LIST	0x0b00
#define KB_H265_SCALING	0x1240
#define KB_H265_RPIC	0x1640
#define KB_H265_MCINFO	0x1740
#define KB_H265_RLIST	0x1880
#define KB_H265_LL	0x2000		/* to 0x4000: 2048 words */
#define H265_LL_WORDS	2048
#define KB_PA(off)	((u32)hd->kbuf_pa + (off))
#define KB_VA(off)	((void *)((u8 *)hd->kbuf + (off)))
#define CB_OFF(c, off)	((u32)((c) - chns) * H26XD_CBUF_SIZE + (off))
#define CB_PA(c, off)	((u32)hd->cbuf_pa + CB_OFF(c, off))
#define CB_VA(c, off)	((void *)(hd->cbuf + CB_OFF(c, off)))

/* ---- H.264 picture ---- */

/* pictures that may wait for output (C.4.5.3's dpb fullness, simplified) */
static u32 reorder_limit(const struct h26xd_chn *c, const struct h264_sps *sps)
{
	if (sps->bitstream_restriction)
		return sps->max_num_reorder_frames;
	if (sps->profile_idc == 66 || !c->seen_b)
		return 0;
	return sps->max_num_ref_frames ? sps->max_num_ref_frames : 1;
}

/*
 * The reduced copy compressed (SCE) or plain: compressed when kflow asks
 * for it packed (sub_out_pack), as the vendor's H264Dec_SetExWrite and
 * H265Dec_SetRecBufferAddr do, on a chip that has the compressed copy;
 * the result's [15:8] buffer type says which to kflow_vpe.
 */
static int sub_compressed(const KDRV_VDODEC_H26X_PARAM *p)
{
	return H26XD_CHIP_SUB_SCE && p->sub_out_pack;
}

static u32 sub_type(int sce)
{
	return sce ? KDRV_BUFTYPE_YUV420_SCE : KDRV_BUFTYPE_YUV420_SP;
}

static int h264_decode(struct h26xd_chn *c, struct h26xd_job *j, struct list_head *done)
{
	KDRV_VDODEC_H26X_DATA *d = j->data;
	KDRV_VDODEC_H26X_PARAM *p = &d->param;
	KDRV_VDODEC_H26X_CB_DATA *r = &d->result;
	const u8 *bs = (const u8 *)(uintptr_t)p->in_bs_buffer.addr_va;
	u32 len = p->bs_size, pos = 0, len1 = len, len2 = 0;
	u8 *joined = NULL;
	struct h264_slice *sh;
	const struct h264_sps *sps;
	const struct h264_pps *pps;
	struct h264_nal nal;
	struct h264d_pic_cfg cfg = { 0 };
	/* not on the stack (1 KB frames on 32-bit): one picture at a time, hardware mutex held */
	static struct h264d_ref refs[H264D_RPIC_ENTRIES];
	static int map[H264_DPB_SIZE], list[32], list1[32], listp[32];
	int rel[H264_DPB_SIZE], have_slice = 0, nref = 0, nlist, n0, n1, cur, i, nrel, ret, mmco5 = 0;
	u32 concealed;
	u32 w, h, cw, ch, bg_w, bg_h;
	s32 top, bottom;
	struct h26xd_ll ll;
	int sub_sce = sub_compressed(p);

	if (!bs || !len || !p->in_bs_buffer.addr_pa) {
		pr_err_ratelimited(DRV_NAME ": job %u: no bitstream\n", p->frame_id);
		return -EINVAL;
	}
	if (len > (u32)p->in_bs_buffer.size) {
		/* wrapped ring buffer: the rest is in the second piece; parse a joined copy */
		len1 = p->in_bs_buffer.size;
		len2 = len - len1;
		if (!p->in_bs_buffer2.addr_pa || !p->in_bs_buffer2.addr_va ||
		    len2 > (u32)p->in_bs_buffer2.size) {
			pr_err_ratelimited(DRV_NAME ": job %u: bitstream %u longer than its buffer %d\n",
					   p->frame_id, len, p->in_bs_buffer.size);
			return -EINVAL;
		}
		joined = vmalloc(len);
		if (!joined)
			return -ENOMEM;
		memcpy(joined, bs, len1);
		memcpy(joined + len1, (const u8 *)(uintptr_t)p->in_bs_buffer2.addr_va, len2);
		vos_cpu_dcache_sync((VOS_ADDR)(uintptr_t)p->in_bs_buffer2.addr_va, ALIGN(len2, 64),
				    VOS_DMA_TO_DEVICE_NON_ALIGN);
		bs = joined;
	}
	sh = kzalloc(sizeof(*sh), GFP_KERNEL);
	if (!sh) {
		vfree(joined);
		return -ENOMEM;
	}
	while (h26x_next_nal(bs, len, &pos, &nal)) {
		const u8 *pl = bs + nal.start + 1;
		u32 pll = nal.end - nal.start - 1;

		if (nal.type == H264_NAL_SPS) {
			struct h264_sps *t = kmalloc(sizeof(*t), GFP_KERNEL);

			if (t && !h264_parse_sps(t, pl, pll) && t->id < h264_max_support_sps)
				c->sps[t->id] = *t;
			else
				pr_err_ratelimited(DRV_NAME ": job %u: bad SPS\n", p->frame_id);
			kfree(t);
		} else if (nal.type == H264_NAL_PPS) {
			struct h264_pps *t = kmalloc(sizeof(*t), GFP_KERNEL);

			if (t && !h264_parse_pps(t, c->sps, pl, pll) && t->id < h264_max_support_pps)
				c->pps[t->id] = *t;
			else
				pr_err_ratelimited(DRV_NAME ": job %u: bad PPS\n", p->frame_id);
			kfree(t);
		} else if ((nal.type == H264_NAL_SLICE || nal.type == H264_NAL_IDR) && !have_slice) {
			if (h264_parse_slice(sh, &nal, c->sps, c->pps, pl, pll)) {
				pr_err_ratelimited(DRV_NAME ": job %u: bad slice header\n", p->frame_id);
				ret = -EINVAL;
				goto out;
			}
			have_slice = 1;
		}
	}
	ret = -EINVAL;
	if (!have_slice) {
		/* parameter sets only: nothing to output */
		r->status = -1;
		dbg(1, "job %u: no picture\n", p->frame_id);
		goto out;
	}
	pps = &c->pps[sh->pps_id];
	sps = &c->sps[pps->sps_id];
	if (sh->field_pic || sps->chroma_format_idc != 1 ||
	    sps->bit_depth_luma || sps->bit_depth_chroma || (!sh->first_mb_zero)) {
		pr_err_ratelimited(DRV_NAME ": job %u: unsupported picture (field, not 8-bit 4:2:0, or no first slice)\n",
				   p->frame_id);
		goto out;
	}
	if (sh->nal_type != H264_NAL_IDR && !c->dpb.started) {
		dbg(1, "job %u: waiting for an IDR\n", p->frame_id);
		goto out;
	}
	h264_sps_size(sps, &w, &h, &cw, &ch);
	bg_w = p->hdal_rec_bg_dim >> 16;
	bg_h = p->hdal_rec_bg_dim & 0xffff;
	if (cw > h26xd_max_width || ch > h26xd_max_height || cw > bg_w || ch > bg_h ||
	    (u64)(u32)p->out_frame_buffer.size < (u64)bg_w * bg_h * 3 / 2 || !p->out_frame_buffer.addr_pa) {
		pr_err_ratelimited(DRV_NAME ": job %u: %ux%u does not fit (buffer %ux%u, %d bytes, max %ux%u)\n",
				   p->frame_id, cw, ch, bg_w, bg_h, p->out_frame_buffer.size,
				   h26xd_max_width, h26xd_max_height);
		goto out;
	}

	h264_dpb_poc(&c->dpb, sps, sh, &top, &bottom);
	for (i = 0; i < sh->n_mmco; i++)
		if (sh->mmco[i].op == 5)
			mmco5 = 1;
	if (sh->nal_type == H264_NAL_IDR || mmco5)
		dpb_output(c, 0, done);	/* everything before an IDR / MMCO 5 first */
	if (sh->nal_type == H264_NAL_IDR) {
		nrel = h264_dpb_flush(&c->dpb, rel);
		release_refs(c, rel, nrel);
	}
	if (sh->slice_type == H264_SLICE_B)
		c->seen_b = 1;
	/* the references, as the hardware's table */
	for (i = 0; i < H264_DPB_SIZE; i++) {
		struct h264_pic *pic = &c->dpb.pic[i];

		map[i] = 0;
		if (!pic->used || pic->ref == H264_REF_NONE || nref == ARRAY_SIZE(refs))
			continue;
		map[i] = nref;
		refs[nref].top_poc = pic->top_poc;
		refs[nref].bottom_poc = pic->bottom_poc;
		refs[nref].y = pic->y;
		refs[nref].uv = pic->uv;
		refs[nref].col = pic->col;
		refs[nref].long_term = pic->ref == H264_REF_LONG;
		refs[nref].frame_num = refs[nref].long_term ? pic->long_term_frame_idx : pic->frame_num;
		nref++;
	}
	cur = h264_dpb_free_slot(&c->dpb);
	if (cur < 0) {
		/* full of pictures waiting for output: let them go */
		dpb_output(c, 0, done);
		cur = h264_dpb_free_slot(&c->dpb);
		if (cur < 0)
			goto out;
	}
	memset(&c->dpb.pic[cur], 0, sizeof(c->dpb.pic[cur]));
	c->dpb.pic[cur].y = p->out_frame_buffer.addr_pa;
	c->dpb.pic[cur].uv = p->out_frame_buffer.addr_pa + bg_w * bg_h;
	c->dpb.pic[cur].col = h264d_col_addr(sps, !disable_mv_wo, p->mbinfo_buffer.addr_pa,
					     (u32)p->mbinfo_buffer.size);
	if (!c->dpb.pic[cur].col &&
	    (c->seen_b || (sps->bitstream_restriction && sps->max_num_reorder_frames)))
		c->dpb.pic[cur].col = chn_get_col(c, cur, (u32)h264d_col_size(sps));
	c->dpb.pic[cur].top_poc = top;
	c->dpb.pic[cur].bottom_poc = bottom;
	c->dpb.pic[cur].poc = min(top, bottom);
	c->dpb.pic[cur].frame_id = p->frame_id;
	/* a P or B slice that names a picture we do not have: nothing to predict from */
	if ((sh->slice_type == H264_SLICE_P || sh->slice_type == H264_SLICE_SP ||
	     sh->slice_type == H264_SLICE_B) &&
	    h264_dpb_lists(&c->dpb, sh, min(top, bottom), list, &n0, list1, &n1)) {
		pr_err_ratelimited(DRV_NAME ": job %u: missing reference\n", p->frame_id);
		goto out;
	}
	/* the initial lists: the hardware applies each slice's modifications */
	nlist = h264_dpb_init_lists(&c->dpb, sh, min(top, bottom), list, list1, listp);
	for (i = 0; i < nlist; i++) {
		list[i] = map[list[i]];
		list1[i] = map[list1[i]];
		listp[i] = map[listp[i]];
	}
	cfg.bin_list = h264d_build_rpic_list(KB_VA(KB_RPIC_LIST), refs, list, list1, listp, nlist);
	if (!nref) {
		/* no reference: the table holds the picture itself, an address that is valid */
		refs[0].top_poc = top;
		refs[0].bottom_poc = bottom;
		refs[0].y = c->dpb.pic[cur].y;
		refs[0].uv = c->dpb.pic[cur].uv;
		refs[0].col = c->dpb.pic[cur].col;
		refs[0].long_term = 0;
		refs[0].frame_num = sh->frame_num;
		nref = 1;
	}

	h264_build_qmat(sps, pps, KB_VA(KB_QMAT));
	h264d_build_rpic_dpb(KB_VA(KB_RPIC_DPB), refs, nref);
	cfg.dec_max_len = h264d_build_bsdma2(CB_VA(c, CB_BSDMA), p->in_bs_buffer.addr_pa, len1,
					     p->in_bs_buffer2.addr_pa, len2);
	if (!cfg.dec_max_len)
		goto out;
	cfg.pic_size = h264d_pic_size(sps);
	cfg.seq_cfg = h264d_seq_cfg(sps);
	cfg.pic_cfg_i = h264d_pic_cfg_i(pps);
	cfg.pic_cfg_ii = h264d_pic_cfg_ii(pps);
	cfg.top_poc = top;
	cfg.bottom_poc = bottom;
	cfg.line_offset = bg_w | bg_w << 16;
	cfg.qmat_pa = KB_PA(KB_QMAT);
	cfg.rpic_dpb_pa = KB_PA(KB_RPIC_DPB);
	cfg.rpic_list_pa = KB_PA(KB_RPIC_LIST);
	cfg.bsdma_pa = CB_PA(c, CB_BSDMA);
	cfg.y = c->dpb.pic[cur].y;
	cfg.uv = c->dpb.pic[cur].uv;
	cfg.col = c->dpb.pic[cur].col;
	if (p->sub_yuv_ratio && p->sub_out_frame_buffer.addr_pa && cw > p->yuv_width_thrd) {
		u32 code, stride, sh_h;
		struct h26xd_sub sub;

		if (h264d_sub_layout(p->sub_yuv_ratio, 0, sps->pic_width_in_mbs + 1,
				     sps->pic_height_in_map_units + 1, &code, &stride, &sh_h) &&
		    h26xd_sub_cfg(H264D_SUB_CTRL_WORD(code), stride, sh_h, sub_sce,
				  p->sub_out_frame_buffer.addr_pa,
				  (u32)p->sub_out_frame_buffer.size, &sub)) {
			cfg.sub_ctrl = sub.ctrl;
			cfg.sub_y = sub.y;
			cfg.sub_uv = sub.uv;
			cfg.sub_stride = sub.stride;
			r->sub_bg_dim.w = sub.bg_w;
			r->sub_bg_dim.h = sub.bg_h;
		}
	}
	vos_cpu_dcache_sync((VOS_ADDR)(uintptr_t)p->in_bs_buffer.addr_va, ALIGN(len1, 64),
			    VOS_DMA_TO_DEVICE_NON_ALIGN);

	h26xd_ll_init(&ll, KB_VA(KB_LL), KB_PA(KB_LL), H26XD_LL_WORDS, hd->job_id);
	hd->job_id = (hd->job_id + 1) % 0xfe;
	h264d_build_ll(&ll, &cfg);
	if (ll.overflow)
		goto out;
	wmb();
	ret = hw_run(ll.pa);
	if (ret)
		goto out;
	if (!(hd->int_flags & H264D_INT_DONE) || (hd->int_flags & H264D_INT_TIMEOUT)) {
		stat_hw_err++;
		pr_err_ratelimited(DRV_NAME ": job %u: decode failed, flags 0x%x err 0x%x\n",
				   p->frame_id, hd->int_flags, rd(H264D_ERR_STATUS));
		ret = -EIO;
		goto out;
	}
	/* INT_FLG's error bit does not come up for every concealed picture: ask for the count */
	concealed = rd(H264D_CONCEALED_MB) & 0xffff;
	if (concealed || (hd->int_flags & H264D_INT_ERROR)) {
		stat_hw_err++;
		dbg(1, "job %u: concealed %u MBs (err 0x%x)\n", p->frame_id, concealed,
		    rd(H264D_ERR_STATUS));
	}

	c->dpb.pic[cur].output_pending = 1;
	c->dpb.pic[cur].owner = j;
	nrel = h264_dpb_mark(&c->dpb, sps, sh, cur, rel);
	if (c->dpb.pic[cur].ref != H264_REF_NONE && cb_ops.reserve_buf)
		cb_ops.reserve_buf(c->dpb.pic[cur].y, c->handle, p->frame_id);
	release_refs(c, rel, nrel);

	r->out_dim.w = w;
	r->out_dim.h = h;
	r->out_bg_dim.w = bg_w;
	r->out_bg_dim.h = bg_h;
	r->dst_fmt = KDRV_BUFTYPE_YUV420_SP | (cfg.sub_ctrl ? sub_type(sub_sce) << 8 : 0);
	r->poc = min(top, bottom);
	r->yuv_range = sps->full_range;
	r->sub_yuv_ratio = cfg.sub_ctrl ? p->sub_yuv_ratio : 0;
	r->frame_interlace = 0;
	r->status = 0;
	/* the job now belongs to the DPB: called back when its picture is output */
	dpb_output(c, reorder_limit(c, sps), done);
	ret = 0;
out:
	kfree(sh);
	vfree(joined);
	return ret;
}


/* ---- H.265 picture ---- */

/* The stages' watchdog value for a w x h picture of `len` bytes (0: none). */
static u32 h265_wd_load(u32 w, u32 h, u32 len)
{
	u64 area = (u64)ALIGN(w, 64) * ALIGN(h, 64), v = hw_timeout_delay;

	if (!v)
		return 0;
	if (area > 0x1fdfff)
		v *= div_u64(area, 0x1fe000);
	if (len > 0x18fff)
		v += (u64)(len / 0x19000) * (real_pclk_rate / 200);
	/* a large setting saturates (the FIFO flow's fixed load) rather than wrap */
	return v > 0x7fffffff ? 0x7fffffff : (u32)v;
}

/*
 * The FIFO flow's buffers (H26XD_CHIP_H265_FIFO): the AD -> BIN command
 * area and the three work areas in the driver's own buffer, all 32-byte
 * aligned; the CABAC buffer from user space only for pictures with tiles.
 */
static int h265_fifo_buffers(struct h265_pic_cfg *cfg, const struct h265_sps *sps,
			     const struct h265_pps *pps, u32 frame_id)
{
	u32 mbs = (ALIGN(sps->width, 64) >> 4) * (ALIGN(sps->height, 64) >> 4);
	u32 x = (ALIGN(sps->height, 64) >> 4) * 80 + 4, end;

	cfg->cmd_pa = ALIGN((u32)hd->h265_work_pa, 32);
	cfg->mbs_pa = ALIGN(cfg->cmd_pa + x, 32);
	cfg->mbs4_pa = ALIGN(cfg->mbs_pa + mbs * 4, 32);
	cfg->qp_pa = ALIGN(cfg->mbs4_pa + mbs / 4, 32);
	end = cfg->qp_pa + mbs * 4;
	if (!hd->h265_work || end > (u32)hd->h265_work_pa + hd->h265_work_size) {
		pr_err_ratelimited(DRV_NAME ": job %u: %ux%u: no H.265 work buffer that large (h26xd_max_width/height)\n",
				   frame_id, sps->width, sps->height);
		return -1;
	}
	cfg->wd_load = 0x7fffffff;
	cfg->bin_pa = 0;
	cfg->bin_size = 0xffffffff;
	if (pps->tiles_enabled) {
		/* the bin data in the CABAC buffer, below 4 GiB (64-bit sums) */
		u64 start = cabac.cabac_buffer.addr_pa;
		u64 bend = start + (u32)cabac.cabac_buffer.size, bin = ALIGN(start, 128);

		if (!start || !nvt_pa32_ok(start, (u32)cabac.cabac_buffer.size) ||
		    bin + 0x1000 > bend) {
			pr_err_ratelimited(DRV_NAME ": job %u: a picture with tiles needs the H.265 CABAC buffer\n",
					   frame_id);
			return -1;
		}
		cfg->bin_pa = (u32)bin;
		cfg->bin_size = (u32)(bend - bin);
	}
	return 0;
}

/* its size for the largest picture the parameters allow */
static u32 h265_fifo_work_size(void)
{
	u32 w = min(h26xd_max_width, 8192u), h = min(h26xd_max_height, 8192u);
	u32 mbs = (ALIGN(w, 64) >> 4) * (ALIGN(h, 64) >> 4);

	return (ALIGN(h, 64) >> 4) * 80 + 4 + mbs * 4 + mbs / 4 + mbs * 4 + 4 * 32;
}

static void h265_hw_reset(void)
{
	int i, st;

	for (st = 0; st < 2; st++) {
		u32 base = st ? H265_BIN_BASE : H265_AD_BASE;

		wr(base, rd(base) | 1);
		for (i = 0; i < 256 && (rd(base) & 1); i++)
			udelay(1);
	}
	for (i = 0; i < 256 && (rd(H26XD_CORE_BUSY) & 3); i++)
		udelay(1);
	wr(H265_AD_BASE, rd(H265_AD_BASE) & H265_STS_MASK);
	wr(H265_BIN_BASE, rd(H265_BIN_BASE) & H265_STS_MASK);
	wr(H26XD_CORE_CTRL, rd(H26XD_CORE_CTRL) & ~0x300000u);
}

static int h265_decode(struct h26xd_chn *c, struct h26xd_job *j, struct list_head *done)
{
	KDRV_VDODEC_H26X_DATA *d = j->data;
	KDRV_VDODEC_H26X_PARAM *p = &d->param;
	KDRV_VDODEC_H26X_CB_DATA *r = &d->result;
	const u8 *bs = (const u8 *)(uintptr_t)p->in_bs_buffer.addr_va;
	u32 len = p->bs_size, pos = 0, len1 = len, len2 = 0, slice_off = 0;
	u8 *joined = NULL;
	struct h265_slice *sh = NULL;
	const struct h265_sps *sps;
	const struct h265_pps *pps;
	/* static: one worker decodes, and 32-bit kernels warn at 1 KiB frames */
	static struct h265_pic_cfg cfg;
	static struct h265_ref refs[16];
	static struct h265_rps rps;
	static DEFINE_RATELIMIT_STATE(wd_rs, DEFAULT_RATELIMIT_INTERVAL, DEFAULT_RATELIMIT_BURST);
	struct h264_nal nal;
	int map[H264_DPB_SIZE], temp0[16], temp1[16], rel[H264_DPB_SIZE];
	int have = 0, nref = 0, cur, i, nrel, ret = -EINVAL, norasl, k, wd;
	u32 w, h, bg_w, bg_h, x, cache, slice_pa;
	struct h26xd_ll ll;
	s32 poc;
	int sub_sce = sub_compressed(p);

	memset(&cfg, 0, sizeof(cfg));
	if (!bs || !len || !p->in_bs_buffer.addr_pa) {
		pr_err_ratelimited(DRV_NAME ": job %u: no bitstream\n", p->frame_id);
		return -EINVAL;
	}
	if (len > (u32)p->in_bs_buffer.size) {
		len1 = p->in_bs_buffer.size;
		len2 = len - len1;
		if (!p->in_bs_buffer2.addr_pa || !p->in_bs_buffer2.addr_va ||
		    len2 > (u32)p->in_bs_buffer2.size)
			return -EINVAL;
		joined = vmalloc(len);
		if (!joined)
			return -ENOMEM;
		memcpy(joined, bs, len1);
		memcpy(joined + len1, (const u8 *)(uintptr_t)p->in_bs_buffer2.addr_va, len2);
		vos_cpu_dcache_sync((VOS_ADDR)(uintptr_t)p->in_bs_buffer2.addr_va, ALIGN(len2, 64),
				    VOS_DMA_TO_DEVICE_NON_ALIGN);
		bs = joined;
	}
	sh = kzalloc(sizeof(*sh), GFP_KERNEL);
	if (!sh)
		goto out;
	while (h26x_next_nal(bs, len, &pos, &nal)) {
		const u8 *hdr = bs + nal.start;
		const u8 *pl = hdr + 2;
		u32 pll = nal.end - nal.start - 2;
		int t = h265_nal_type(hdr);

		if (nal.end - nal.start < 3)
			continue;
		if (t == H265_NAL_SPS) {
			struct h265_sps *tmp = kmalloc(sizeof(*tmp), GFP_KERNEL);

			if (tmp && !h265_parse_sps(tmp, pl, pll) && tmp->id < h265_max_support_sps)
				c->hsps[tmp->id] = *tmp;
			else
				pr_err_ratelimited(DRV_NAME ": job %u: bad H.265 SPS\n", p->frame_id);
			kfree(tmp);
		} else if (t == H265_NAL_PPS) {
			struct h265_pps *tmp = kmalloc(sizeof(*tmp), GFP_KERNEL);

			if (tmp && !h265_parse_pps(tmp, c->hsps, pl, pll) && tmp->id < h265_max_support_pps)
				c->hpps[tmp->id] = *tmp;
			else
				pr_err_ratelimited(DRV_NAME ": job %u: bad H.265 PPS\n", p->frame_id);
			kfree(tmp);
		} else if (t == H265_NAL_EOS) {
			c->hst.first_pic = 1;
		} else if (t < 32 && !have) {
			if (h265_parse_slice(sh, t, h265_nal_tid(hdr), c->hsps, c->hpps, pl, pll) ||
			    !sh->first_slice) {
				pr_err_ratelimited(DRV_NAME ": job %u: bad slice header\n", p->frame_id);
				goto out;
			}
			slice_off = (nal.start - 3) & ~3u;
			have = 1;
		}
	}
	if (!have) {
		dbg(1, "job %u: no picture\n", p->frame_id);
		goto out;
	}
	pps = &c->hpps[sh->pps_id];
	sps = &c->hsps[pps->sps_id];
	if (sps->chroma_format_idc != 1 || sps->bit_depth_luma || sps->bit_depth_chroma) {
		pr_err_ratelimited(DRV_NAME ": job %u: not 8-bit 4:2:0 (Main)\n", p->frame_id);
		goto out;
	}
	norasl = h265_is_irap(sh->nal_type) &&
		 (h265_is_idr(sh->nal_type) || sh->nal_type <= H265_NAL_BLA_N_LP || c->hst.first_pic);
	if (!h265_is_irap(sh->nal_type) && c->hst.first_pic) {
		dbg(1, "job %u: waiting for an IRAP picture\n", p->frame_id);
		goto out;
	}
	if (h265_is_rasl(sh->nal_type) && c->hst.skip_rasl) {
		dbg(1, "job %u: RASL picture of the first CRA, not decodable\n", p->frame_id);
		goto out;
	}
	h265_sps_size(sps, &w, &h);
	bg_w = p->hdal_rec_bg_dim >> 16;
	bg_h = p->hdal_rec_bg_dim & 0xffff;
	if (sps->width > h26xd_max_width || sps->height > h26xd_max_height ||
	    ALIGN(sps->width, 64) > bg_w || ALIGN(sps->height, 64) > bg_h ||
	    (u64)(u32)p->out_frame_buffer.size < (u64)bg_w * bg_h * 3 / 2 || !p->out_frame_buffer.addr_pa) {
		pr_err_ratelimited(DRV_NAME ": job %u: %ux%u does not fit (buffer %ux%u)\n",
				   p->frame_id, sps->width, sps->height, bg_w, bg_h);
		goto out;
	}
	if (pps->tiles_enabled && (pps->num_tile_columns >= H26XD_CHIP_H265_TILE_COLS ||
				   pps->num_tile_rows >= H26XD_CHIP_H265_TILE_ROWS)) {
		pr_err_ratelimited(DRV_NAME ": job %u: %ux%u tiles, more than the hardware takes\n",
				   p->frame_id, pps->num_tile_columns + 1, pps->num_tile_rows + 1);
		goto out;
	}
	if (H26XD_CHIP_H265_FIFO) {
		if (h265_fifo_buffers(&cfg, sps, pps, p->frame_id))
			goto out;
	} else {
		/*
		 * The CABAC buffer: the AD -> BIN command area, then the bin data,
		 * all inside the buffer (64-bit sums: nothing wraps).
		 */
		u64 start = cabac.cabac_buffer.addr_pa;
		u64 end = start + (u32)cabac.cabac_buffer.size;
		u64 cmd, bin;

		x = (ALIGN(sps->height, 64) >> 4) * 160 + 4;
		cmd = ALIGN(start, 64);
		bin = ALIGN(cmd + x, 128);
		if (!start || !nvt_pa32_ok(start, (u32)cabac.cabac_buffer.size) ||
		    bin + x + 0x1000 > end) {
			pr_err_ratelimited(DRV_NAME ": job %u: no (or too small) H.265 CABAC buffer\n",
					   p->frame_id);
			goto out;
		}
		cfg.cmd_pa = (u32)cmd;
		cfg.bin_pa = (u32)bin;
		cfg.bin_size = (u32)(end - bin - x);
		cfg.wd_load = h265_wd_load(sps->width, sps->height, len);
	}

	poc = h265_poc(&c->hst, sps, sh);
	if (norasl)
		dpb_output(c, 0, done);	/* everything before the IRAP first */
	ret = h265_apply_rps(&c->dpb, sps, sh, poc, &rps, rel, &nrel);
	release_refs(c, rel, nrel);
	if (ret) {
		pr_err_ratelimited(DRV_NAME ": job %u: reference picture missing\n", p->frame_id);
		ret = -EINVAL;
		goto out;
	}
	ret = -EINVAL;
	dpb_output(c, sps->max_num_reorder, done);	/* C.5.2.2 */
	cur = h264_dpb_free_slot(&c->dpb);
	if (cur < 0) {
		dpb_output(c, 0, done);
		cur = h264_dpb_free_slot(&c->dpb);
		if (cur < 0)
			goto out;
	}
	/* the references in the table's order */
	cfg.best = -1;
	for (i = 0; i < H264_DPB_SIZE; i++) {
		struct h264_pic *pic = &c->dpb.pic[i];

		map[i] = -1;
		if (!pic->used || pic->ref == H264_REF_NONE || nref == 16)
			continue;
		map[i] = nref;
		refs[nref].poc = pic->poc;
		refs[nref].mv = pic->col;
		refs[nref].y = pic->y;
		refs[nref].uv = pic->uv;
		refs[nref].stride = 2 * bg_w;
		refs[nref].long_term = pic->ref == H264_REF_LONG;
		if (cfg.best < 0 || abs(pic->poc - poc) < abs(refs[cfg.best].poc - poc))
			cfg.best = nref;
		nref++;
	}
	k = 0;
	for (i = 0; i < rps.n_before; i++)
		temp0[k++] = map[rps.st_before[i]];
	for (i = 0; i < rps.n_after; i++)
		temp0[k++] = map[rps.st_after[i]];
	for (i = 0; i < rps.n_lt; i++)
		temp0[k++] = map[rps.lt_curr[i]];
	cfg.n_temp = k;
	k = 0;
	for (i = 0; i < rps.n_after; i++)
		temp1[k++] = map[rps.st_after[i]];
	for (i = 0; i < rps.n_before; i++)
		temp1[k++] = map[rps.st_before[i]];
	for (i = 0; i < rps.n_lt; i++)
		temp1[k++] = map[rps.lt_curr[i]];
	if (sh->slice_type != H265_SLICE_I && !cfg.n_temp)
		goto out;

	memset(&c->dpb.pic[cur], 0, sizeof(c->dpb.pic[cur]));
	c->dpb.pic[cur].y = p->out_frame_buffer.addr_pa;
	c->dpb.pic[cur].uv = p->out_frame_buffer.addr_pa + bg_w * bg_h;
	c->dpb.pic[cur].col = p->mbinfo_buffer.addr_pa;
	c->dpb.pic[cur].poc = c->dpb.pic[cur].top_poc = c->dpb.pic[cur].bottom_poc = poc;
	c->dpb.pic[cur].frame_id = p->frame_id;

	cfg.sps = sps;
	cfg.pps = pps;
	cfg.sh = sh;
	cfg.poc = poc;
	cfg.y = c->dpb.pic[cur].y;
	cfg.uv = c->dpb.pic[cur].uv;
	cfg.mv = c->dpb.pic[cur].col;
	cfg.stride = 2 * bg_w;	/* 16x2 tiles: a line is two picture rows */
	cfg.bs_table_pa = CB_PA(c, CB_H265_BS);
	cfg.scaling_pa = sps->scaling_list_enabled ? KB_PA(KB_H265_SCALING) : 0;
	cfg.rpic_pa = KB_PA(KB_H265_RPIC);
	cfg.mcinfo_pa = KB_PA(KB_H265_MCINFO);
	cfg.rlist_pa = KB_PA(KB_H265_RLIST);
	cfg.au_size = len;
	cfg.ad_dma_conf = H26XD_CHIP_H265_FIFO ? 0 : hd->h265_dma_conf & ~(1u << 19);
	cfg.refs = refs;
	cfg.n_refs = nref;
	cfg.temp0 = temp0;
	cfg.temp1 = sh->slice_type == H265_SLICE_B ? temp1 : NULL;
	if (p->sub_yuv_ratio && p->sub_out_frame_buffer.addr_pa && sps->width > p->yuv_width_thrd) {
		u32 word, fmt, shh, stride;
		struct h26xd_sub sub;

		if (h265d_sub_layout(p->sub_yuv_ratio, sps->width, sps->height, 1u << sps->log2_ctb,
				     &word, &fmt, &stride, &shh) &&
		    h26xd_sub_cfg(word, stride, shh, sub_sce, p->sub_out_frame_buffer.addr_pa,
				  (u32)p->sub_out_frame_buffer.size, &sub)) {
			cfg.out_fmt = fmt;
			cfg.sub_word = sub.ctrl;
			cfg.sub_y = sub.y;
			cfg.sub_uv = sub.uv;
			cfg.sub_stride = sub.stride;
			r->sub_bg_dim.w = sub.bg_w;
			r->sub_bg_dim.h = sub.bg_h;
		}
	}
	/* the FIFO flow's table covers the access unit from its start */
	if (H26XD_CHIP_H265_FIFO)
		slice_off = 0;
	slice_pa = p->in_bs_buffer.addr_pa + (slice_off < len1 ? slice_off : 0);
	if (len2 && slice_off >= len1)
		slice_pa = p->in_bs_buffer2.addr_pa + (slice_off - len1);
	if (len2 && slice_off < len1)
		h265_build_bs_table(CB_VA(c, CB_H265_BS), slice_pa, len1 - slice_off,
				    p->in_bs_buffer2.addr_pa, len2);
	else
		h265_build_bs_table(CB_VA(c, CB_H265_BS), slice_pa, len, 0, 0);
	if (sps->scaling_list_enabled)
		h265_build_scaling(KB_VA(KB_H265_SCALING), sps, pps);
	cache = h265_build_rpic(KB_VA(KB_H265_RPIC), KB_VA(KB_H265_MCINFO), KB_VA(KB_H265_RLIST), &cfg);
	vos_cpu_dcache_sync((VOS_ADDR)(uintptr_t)p->in_bs_buffer.addr_va, ALIGN(len1, 64),
			    VOS_DMA_TO_DEVICE_NON_ALIGN);

	h26xd_ll_init(&ll, KB_VA(KB_H265_LL), KB_PA(KB_H265_LL), H265_LL_WORDS, hd->job_id);
	hd->job_id = (hd->job_id + 1) % 0xfe;
	h265_build_ll(&ll, &cfg, cache, hd->h265_slot);
	hd->h265_slot ^= 1;
	if (ll.overflow)
		goto out;
	wmb();
	hd->h265_running = 1;
	ret = hw_run(ll.pa);
	hd->h265_running = 0;
	/* the parser's watchdog ended the list: a hardware error of the picture */
	wd = ret && (hd->h265_ad & H265_STS_TIMEOUT);
	if (wd)
		stat_hw_err++;
	if ((ret == -ETIMEDOUT && tmo_logged) || (wd && __ratelimit(&wd_rs)))
		/* which picture the core stopped on: what to look for in its stream */
		pr_err(DRV_NAME ": job %u (channel 0x%x): H.265 %s (AD 0x%x BIN 0x%x): %ux%u NAL %u "
		       "slice %u, %u bytes (%u + %u, slice at %u)%s\n",
		       p->frame_id, c->handle, wd ? "stage watchdog" : "list timeout", hd->h265_ad,
		       hd->h265_bin, sps->width, sps->height, sh->nal_type, sh->slice_type, len, len1,
		       len2, slice_off, pps->tiles_enabled ? ", tiles" : "");
	if (!ret && (!(hd->h265_bin & H265_STS_DONE) || (hd->h265_ad & ~H265_STS_DONE) ||
		     (hd->h265_bin & ~H265_STS_DONE) || rd(H265_AD_ERR))) {
		stat_hw_err++;
		pr_err_ratelimited(DRV_NAME ": job %u: H.265 decode failed, AD 0x%x BIN 0x%x err 0x%x\n",
				   p->frame_id, hd->h265_ad, hd->h265_bin, rd(H265_AD_ERR));
		ret = -EIO;
	}
	hd->h265_dma_conf = h265_dma_conf_bin(sps, pps);
	h265_hw_reset();
	if (ret)
		goto out;

	/* every decoded picture is a short-term reference until an RPS drops it */
	c->dpb.pic[cur].used = 1;
	c->dpb.pic[cur].ref = H264_REF_SHORT;
	c->dpb.pic[cur].output_pending = sh->pic_output;
	c->dpb.pic[cur].owner = sh->pic_output ? j : NULL;
	if (cb_ops.reserve_buf)
		cb_ops.reserve_buf(c->dpb.pic[cur].y, c->handle, p->frame_id);

	r->out_dim.w = w;
	r->out_dim.h = h;
	r->out_bg_dim.w = bg_w;
	r->out_bg_dim.h = bg_h;
	r->dst_fmt = KDRV_BUFTYPE_YUV420_16x2 | (cfg.sub_word ? sub_type(sub_sce) << 8 : 0);
	r->poc = poc;
	r->yuv_range = sps->full_range;
	r->sub_yuv_ratio = cfg.sub_word ? p->sub_yuv_ratio : 0;
	r->frame_interlace = 0;
	r->status = 0;
	if (!sh->pic_output) {
		ret = -ENODATA;		/* decoded, not to be shown: the job fails */
		goto out;
	}
	dpb_output(c, sps->max_num_reorder, done);
	ret = 0;
out:
	kfree(sh);
	vfree(joined);
	return ret;
}

static void h26xd_worker(struct work_struct *w)
{
	for (;;) {
		struct h26xd_job *j;
		KDRV_VDODEC_H26X_DATA *d;
		unsigned long flags;
		int ret = -ENODEV;
		LIST_HEAD(done);

		mutex_lock(&h26xd_hw_mutex);
		close_pending_locked();
		spin_lock_irqsave(&h26xd_lock, flags);
		j = list_first_entry_or_null(&ready, struct h26xd_job, node);
		if (j)
			list_del(&j->node);
		spin_unlock_irqrestore(&h26xd_lock, flags);
		if (!j) {
			mutex_unlock(&h26xd_hw_mutex);
			return;
		}
		d = j->data;
		memset(&d->result, 0, sizeof(d->result));
		d->result.frame_id = d->param.frame_id;
		d->result.fd = d->param.fd;
		d->result.status = -1;
		stat_jobs++;
		if (!hd) {
			pr_err_ratelimited(DRV_NAME ": no decoder hardware (no nvt,h26xdec node)\n");
		} else if (chn_get_tables(j->chn)) {
			pr_err_ratelimited(DRV_NAME ": 0x%x: no memory for the parameter set tables\n",
					   j->chn->handle);
			ret = -ENOMEM;
		} else {
			hw_codec_switch(j->chn->codec);
			if (j->chn->codec == KDRV_VDODEC_ENGINE_H264)
				ret = h264_decode(j->chn, j, &done);
			else
				ret = h265_decode(j->chn, j, &done);
		}
		if (ret) {
			d->result.status = -1;
			j->chn->dec_err++;
			stat_fail++;
			if (h26xd_fail_damnit)
				pr_err(DRV_NAME ": job %u failed (%d)\n", d->param.frame_id, ret);
		} else {
			j->chn->dec_ok++;
		}
		if (ret)
			list_add(&j->node, &done);	/* a failed job goes back first */
		mutex_unlock(&h26xd_hw_mutex);
		run_callbacks_bh(&done);
	}
}

/* ---- /proc/videograph/h26xd ---- */

static int proc_param_show(struct seq_file *m, void *v)
{
	seq_printf(m, "h26xd_max_width   %u\nh26xd_max_height  %u\nmax_total_cam_ch  %d\n"
		   "h264_max_support_sps %u\nh264_max_support_pps %u\nh26xd_dbglevel    %d\n",
		   h26xd_max_width, h26xd_max_height, max_total_cam_ch,
		   h264_max_support_sps, h264_max_support_pps, h26xd_dbglevel);
	return 0;
}

static int proc_counter_show(struct seq_file *m, void *v)
{
	int i;

	seq_printf(m, "jobs %u failed %u timeouts %u hw_errors %u\n",
		   stat_jobs, stat_fail, stat_timeout, stat_hw_err);
	seq_puts(m, "chn handle     codec  ok       err\n");
	for (i = 0; i < H26XD_MAX_CHN; i++)
		if (chns[i].used)
			seq_printf(m, "%-3d 0x%08x %s %-8u %u\n", i, chns[i].handle,
				   chns[i].codec == KDRV_VDODEC_ENGINE_H264 ? "H.264" : "H.265",
				   chns[i].dec_ok, chns[i].dec_err);
	return 0;
}

static int proc_util_show(struct seq_file *m, void *v)
{
	seq_printf(m, "engine 0 busy %llu ms in total\n", div_u64(busy_ns, 1000000));
	return 0;
}

static int proc_job_show(struct seq_file *m, void *v)
{
	struct h26xd_job *j;
	unsigned long flags;

	spin_lock_irqsave(&h26xd_lock, flags);
	list_for_each_entry(j, &queued, node)
		seq_printf(m, "queued  0x%08x job %u\n", j->chn->handle, j->data->param.frame_id);
	list_for_each_entry(j, &ready, node)
		seq_printf(m, "started 0x%08x job %u\n", j->chn->handle, j->data->param.frame_id);
	spin_unlock_irqrestore(&h26xd_lock, flags);
	return 0;
}

static int proc_level_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%d\n", h26xd_dbglevel);
	return 0;
}

static ssize_t proc_level_write(struct file *f, const char __user *ubuf, size_t n, loff_t *off)
{
	char buf[16];
	int v;

	if (n >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, n))
		return -EFAULT;
	buf[n] = 0;
	if (kstrtoint(strim(buf), 0, &v))
		return -EINVAL;
	h26xd_dbglevel = v;
	return n;
}

#define H26XD_PROC_RO(name)						\
static int name##_open(struct inode *i, struct file *f)			\
{ return single_open(f, name##_show, NULL); }				\
static const struct proc_ops name##_ops = {				\
	.proc_open = name##_open, .proc_read = seq_read,		\
	.proc_lseek = seq_lseek, .proc_release = single_release,	\
}
H26XD_PROC_RO(proc_param);
H26XD_PROC_RO(proc_counter);
H26XD_PROC_RO(proc_util);
H26XD_PROC_RO(proc_job);

static int proc_level_open(struct inode *i, struct file *f)
{
	return single_open(f, proc_level_show, NULL);
}

static const struct proc_ops proc_level_ops = {
	.proc_open = proc_level_open, .proc_read = seq_read, .proc_write = proc_level_write,
	.proc_lseek = seq_lseek, .proc_release = single_release,
};

static void h26xd_proc_init(void)
{
	proc_dir = proc_mkdir("videograph/h26xd", NULL);
	if (!proc_dir) {
		pr_warn(DRV_NAME ": no /proc/videograph (open_log not loaded): no proc files\n");
		return;
	}
	proc_create("param", 0444, proc_dir, &proc_param_ops);
	proc_create("mod_param", 0444, proc_dir, &proc_param_ops);
	proc_create("counter", 0444, proc_dir, &proc_counter_ops);
	proc_create("utilization", 0444, proc_dir, &proc_util_ops);
	proc_create("job", 0444, proc_dir, &proc_job_ops);
	proc_create(H26XD_CHIP_PROC_LEVEL, 0644, proc_dir, &proc_level_ops);
}

/* ---- platform driver ---- */

static const char * const clk_names[5] = H26XD_CHIP_CLOCKS;

static int h26xd_probe(struct platform_device *pdev)
{
	struct h26xd_dev *d;
	struct resource *res;
	int i, ret;

	if (hd)
		return -EBUSY;
	d = devm_kzalloc(&pdev->dev, sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;
	d->dev = &pdev->dev;
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	d->base = devm_ioremap_resource(&pdev->dev, res);
	if (IS_ERR(d->base))
		return PTR_ERR(d->base);
	for (i = 0; i < 5; i++) {
		d->clk[i] = devm_clk_get_optional(&pdev->dev, clk_names[i]);
		if (IS_ERR(d->clk[i]))
			d->clk[i] = NULL;
		if (d->clk[i] && clk_prepare_enable(d->clk[i]))
			d->clk[i] = NULL;
	}
	BUILD_BUG_ON(CB_BSDMA + H264D_BSDMA_SIZE > CB_H265_BS);
	BUILD_BUG_ON(CB_H265_BS + H265_BS_TABLE_SIZE > H26XD_CBUF_SIZE);
	init_completion(&d->done);
	d->kbuf = dma_alloc_coherent(&pdev->dev, H26XD_KBUF_SIZE, &d->kbuf_pa, GFP_KERNEL);
	if (!d->kbuf) {
		ret = -ENOMEM;
		goto err_clk;
	}
	d->cbuf = dma_alloc_coherent(&pdev->dev, h26xd_slots * H26XD_CBUF_SIZE, &d->cbuf_pa,
				     GFP_KERNEL);
	if (!d->cbuf) {
		ret = -ENOMEM;
		goto err_buf;
	}
	d->irq = platform_get_irq(pdev, 0);
	if (d->irq < 0) {
		ret = d->irq;
		goto err_cbuf;
	}
	if (H26XD_CHIP_H265_FIFO) {
		/* without it H.265 pictures fail, H.264 still decodes */
		d->h265_work_size = PAGE_ALIGN(h265_fifo_work_size());
		d->h265_work = dma_alloc_coherent(&pdev->dev, d->h265_work_size, &d->h265_work_pa,
						  GFP_KERNEL);
		if (!d->h265_work)
			dev_warn(&pdev->dev, "no %u-byte H.265 work buffer: H.265 off\n",
				 d->h265_work_size);
	}
	hd = d;
	/* idle: lists reset, job interrupt acknowledged, H.264 flags clear */
	hw_reset_ll();
	/* common block (vendor setup): HEVC wrap enables, interrupt mask */
	wr(0x0080, rd(0x0080) | 0x300000);
	wr(0x186c, rd(0x186c) | 2);
	if (H26XD_CHIP_HW_GATE_BITS) {
		wr(0x1868, (rd(0x1868) & ~4u) | (h26xd_hw_gate ? 4 : 0));
		wr(0x0110, (rd(0x0110) & ~4u) | (h26xd_hw_gate ? 4 : 0));
	}
	if (H26XD_CHIP_WRAP_RESET)
		hw_reset_wraps();
	wr(0x0004, rd(0x0004) | H26XD_CHIP_WRAP_ENABLE);
	if (H26XD_CHIP_BIN_CFG_INIT)
		wr(H264D_BIN_CFG, H26XD_CHIP_BIN_CFG_INIT);
	if (H26XD_CHIP_H265_FIFO) {
		/* the bus wraps' AXI ids and options, once (NA51103's lists write them) */
		wr(0x0008, 0x01010101);
		wr(0x000c, 0x01010101);
		wr(0x0010, 0x3302f);
		wr(0x0014, 0x3302f);
		wr(0x0018, 0x3302f);
	}
	wr(H26XD_CORE_INT_MASK, 0x7);
	wr(H26XD_JOB_INT_ACK, 1);
	wr(H264D_INT_FLG, 0xff);
	ret = request_irq(d->irq, h26xd_isr, 0, DRV_NAME, d);
	if (ret) {
		hd = NULL;
		goto err_work;
	}
	platform_set_drvdata(pdev, d);
	dev_info(&pdev->dev, "H.264 core version 0x%x, irq %d\n", rd(H264D_VERSION) & 0xffff, d->irq);
	return 0;
err_work:
	if (d->h265_work)
		dma_free_coherent(&pdev->dev, d->h265_work_size, d->h265_work, d->h265_work_pa);
err_cbuf:
	dma_free_coherent(&pdev->dev, h26xd_slots * H26XD_CBUF_SIZE, d->cbuf, d->cbuf_pa);
err_buf:
	dma_free_coherent(&pdev->dev, H26XD_KBUF_SIZE, d->kbuf, d->kbuf_pa);
err_clk:
	for (i = 0; i < 5; i++)
		if (d->clk[i])
			clk_disable_unprepare(d->clk[i]);
	return ret;
}

static int h26xd_remove(struct platform_device *pdev)
{
	struct h26xd_dev *d = platform_get_drvdata(pdev);
	int i, k;

	mutex_lock(&h26xd_hw_mutex);
	free_irq(d->irq, d);
	for (i = 0; i < H26XD_MAX_CHN; i++)
		for (k = 0; k < H264_DPB_SIZE; k++)
			chn_free_col(&chns[i], k);
	hd = NULL;
	mutex_unlock(&h26xd_hw_mutex);
	if (d->h265_work)
		dma_free_coherent(&pdev->dev, d->h265_work_size, d->h265_work, d->h265_work_pa);
	dma_free_coherent(&pdev->dev, h26xd_slots * H26XD_CBUF_SIZE, d->cbuf, d->cbuf_pa);
	dma_free_coherent(&pdev->dev, H26XD_KBUF_SIZE, d->kbuf, d->kbuf_pa);
	for (i = 0; i < 5; i++)
		if (d->clk[i])
			clk_disable_unprepare(d->clk[i]);
	return 0;
}

static const struct of_device_id h26xd_of_match[] = {
	{ .compatible = "nvt,h26xdec" },
	{ }
};
MODULE_DEVICE_TABLE(of, h26xd_of_match);

static struct platform_driver h26xd_driver = {
	.probe = h26xd_probe,
	.remove = h26xd_remove,
	.driver = {
		.name = DRV_NAME,
		.of_match_table = h26xd_of_match,
	},
};

static int __init h26xd_init(void)
{
	int ret;

	if (max_total_cam_ch < 1 || max_total_cam_ch > H26XD_MAX_CHN) {
		pr_err(DRV_NAME ": max_total_cam_ch %d out of 1..%d\n", max_total_cam_ch, H26XD_MAX_CHN);
		return -EINVAL;
	}
	h26xd_slots = min(2 * max_total_cam_ch, H26XD_MAX_CHN);
	if (h264_max_support_sps > H264_MAX_SPS)
		h264_max_support_sps = H264_MAX_SPS;
	if (h264_max_support_pps > H264_MAX_PPS)
		h264_max_support_pps = H264_MAX_PPS;
	h26xd_wq = alloc_ordered_workqueue("h26xd", WQ_HIGHPRI);
	if (!h26xd_wq)
		return -ENOMEM;
	INIT_WORK(&h26xd_work, h26xd_worker);
	INIT_WORK(&h26xd_close_work, h26xd_close_worker);
	ret = platform_driver_register(&h26xd_driver);
	if (ret) {
		destroy_workqueue(h26xd_wq);
		return ret;
	}
	h26xd_proc_init();
	pr_info(DRV_NAME ": open_h26xdec %s (H.264, H.265 Main), %d channels, max %ux%u\n",
		H26XD_VERSION, max_total_cam_ch, h26xd_max_width, h26xd_max_height);
	return 0;
}

static void __exit h26xd_exit(void)
{
	int i;

	for (i = 0; i < H26XD_MAX_CHN; i++)
		if (chns[i].used == H26XD_CHN_OPEN)
			kdrv_videodec_h26x_close(chns[i].handle);
	flush_workqueue(h26xd_wq);	/* the worker, then close_work (ordered) */
	destroy_workqueue(h26xd_wq);
	if (proc_dir)
		proc_remove(proc_dir);
	platform_driver_unregister(&h26xd_driver);
}

module_init(h26xd_init);
module_exit(h26xd_exit);
MODULE_DESCRIPTION("NA51103 H.264/H.265 decoder (open replacement of h26xdec.ko)");
MODULE_AUTHOR("OpenIPC");
MODULE_LICENSE("GPL");
