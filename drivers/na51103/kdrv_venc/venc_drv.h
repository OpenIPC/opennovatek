/* SPDX-License-Identifier: GPL-2.0 */
/* open_kdrv_venc internals shared by venc_drv.c and venc_proc.c */
#ifndef _VENC_DRV_H_
#define _VENC_DRV_H_

#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/wait.h>
#include <linux/workqueue.h>
#include <kdrv_videoenc/kdrv_videoenc.h>
#include <nvt_vencrc/h26xenc_rc.h>
#include "venc_codec.h"

extern int venc_log_level;
extern unsigned int h26x_enc_link_list, h26x_enc_auto_gating_clock;
extern unsigned int h26x_enc_max_width, h26x_enc_max_height;

#define venc_err(fmt, ...) do { \
	if (venc_log_level >= 1) \
		pr_err("venc: %s: " fmt, __func__, ##__VA_ARGS__); \
} while (0)
#define venc_wrn(fmt, ...) do { \
	if (venc_log_level >= 2) \
		pr_warn("venc: %s: " fmt, __func__, ##__VA_ARGS__); \
} while (0)
#define venc_dbg(fmt, ...) do { \
	if (venc_log_level >= 5) \
		pr_info("venc: %s: " fmt, __func__, ##__VA_ARGS__); \
} while (0)

struct venc_chn {
	u32 id;
	bool used, inited, closing;
	u8 pool_n;			/* frame-buffer blocks in reference pool buffers */
	u8 pool_id[VENC_FB_MAX];
	bool pool_tmnr;			/* the TMNR buffer is one, chip 0's tmnr_id */
	u8 tmnr_id;
	/*
	 * Pool buffers given back (VDOENC_SET_STOP, or taken for another
	 * channel): the frame buffers (pool_need bytes each) and the TMNR
	 * buffer are taken again before the next picture, an IDR.
	 */
	bool pool_lost;
	u32 pool_need;
	/*
	 * VDOENC_SET_STOP asked (from em's stop, atomic): done under lock by
	 * the engine's stop_work, or by the worker before the channel's next
	 * picture, whichever comes first
	 */
	int stop_pending;
	struct mutex lock;		/* set/get/init against the worker */
	KDRV_VDOENC_CALLBACK_FUNC cb;
	KDRV_VDOENC_INIT init;
	KDRV_VDOENC_RATE_CONTROL rc_set;
	struct venc_ctx ctx;
	/* OSG and mask: kept across set-ups, as given for the GETs */
	struct venc_overlay ov;
	KDRV_VDOENC_OSG_WIN osg_win[VENC_OSG_WINS];
	KDRV_VDOENC_OSG_RGB osg_rgb;
	KDRV_VDOENC_MASK_WIN mask_win[VENC_MASK_WINS];
	KDRV_VDOENC_MASK_PALETTE mask_pal;
	KDRV_VDOENC_MASK_MOSAIC mosaic;
	KDRV_VDOENC_ROW_RC rowrc_set;
	KDRV_VDOENC_AQ aq_set;
	KDRV_VDOENC_ROI roi_set;
	KDRV_VDOENC_USR_QP qpmap_set;
	KDRV_VDOENC_SLICE_SPLIT slice_set;
	KDRV_VDOENC_GDR gdr_set;
	bool rowrc_given, aq_given, roi_given, qpmap_given;	/* kept across set-ups once given */
	/* TMNR: parameters kept across set-ups, its buffer (driver memory) */
	struct venc_tmnr tmnr;
	void *tmnr_va;
	dma_addr_t tmnr_pa;
	size_t tmnr_size;
	/* control block: headers, BSDMA, image, link list, report */
	void *ctl_va;
	dma_addr_t ctl_pa;
	/*
	 * Working memory: one allocation of ours (own_work), the caller's
	 * buffer (the frame-buffer blocks) or reference pool buffers (one a
	 * block, as the vendor's references); then the rest of it in ext.
	 */
	void *work_va;
	dma_addr_t work_pa;
	size_t work_size;
	bool own_work;
	void *ext_va;
	dma_addr_t ext_pa;
	size_t ext_size;
	/* rate control, under venc_rc_lock */
	H26XEncRC rc;
	H26XEncRCParam rcp;
	u32 fix_i_qp, fix_p_qp;
	/* statistics */
	u32 queued, frames, errors, last_qp, last_type, last_len;
	u64 bytes;
};

struct venc_job {
	struct list_head node;
	u32 chn;
	KDRV_VDOENC_FRAME *frame;
};

struct venc_engine {
	struct device *dev;
	void __iomem *base;
	phys_addr_t base_pa;
	int irq;
	struct clk *clk;
	bool clk_on;
	spinlock_t lock;		/* the queue, int_status */
	struct list_head queue;
	unsigned int queue_len;
	struct workqueue_struct *wq;
	struct work_struct work;
	struct work_struct stop_work;	/* the channels' pending stops */
	wait_queue_head_t wait;
	u32 int_status;
	bool busy, err;
	u32 jobs_done, jobs_failed, timeouts;
	u64 busy_ns, busy_since;
	u32 last_int;
};

extern struct venc_engine *venc_eng;
extern struct venc_chn *venc_chns;
extern unsigned int venc_max_chn;
extern spinlock_t venc_rc_lock;
extern rc_cb venc_rc_table;
extern KDRV_VDOENC_INFO_BUF_INFO venc_info_buf;
extern unsigned int venc_ref_buf_num;
struct seq_file;
void venc_ref_pool_show(struct seq_file *m);

int venc_proc_init(void);
void venc_proc_exit(void);

#endif
