// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_osg: the HDAL OSD flow module (vendor kflow_videoosg/
 * kflow_osg.ko). User space sets, per OSG channel (em fd of type 0x41),
 * graphic windows and mask/mosaic windows and the colour tables through
 * /dev/kflow_osg; em then hands it jobs on a picture (in_buf = out_buf,
 * properties src_fmt, src_bg_dim, osg_param_1) and every enabled window of
 * the job's channel is drawn into the picture by the OSG engine
 * (open_kdrv_osg, osg_drv_ctl_put_job). Masks and mosaics go first, then
 * the graphics, each set in window-index order.
 *
 * em calls putjob with a spinlock held, so jobs are queued to an ordered
 * workqueue, which reads the windows, builds the engine jobs and puts them;
 * the engine driver's callback completes the em job (status, callback).
 */
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <linux/wait.h>
#include <linux/workqueue.h>
#include <kwrap/mem.h>
#include <nvt_abi.h>
#include <nvt_compat.h>
#include "osg_flow_logic.h"

#define OSG_VERSION_STR		"3.0.3.000-open"

static int mod_init = 1;
module_param(mod_init, int, 0444);
MODULE_PARM_DESC(mod_init, "module init");
static short workbuf_num = 1;
module_param(workbuf_num, short, 0444);
MODULE_PARM_DESC(workbuf_num, "ioctl working buffer num (mask)");
static unsigned int target_img_fmt;
module_param(target_img_fmt, uint, 0444);
MODULE_PARM_DESC(target_img_fmt, "image format of source image");
#ifndef OSG_DEF_PATTERN_W	/* NA51068's defaults: 720 x 480 */
#define OSG_DEF_PATTERN_W	0
#define OSG_DEF_PATTERN_H	0
#endif
static unsigned int max_pattern_height = OSG_DEF_PATTERN_H;
module_param(max_pattern_height, uint, 0444);
MODULE_PARM_DESC(max_pattern_height, "the maximum height of all setting pattern");
static unsigned int max_pattern_width = OSG_DEF_PATTERN_W;
module_param(max_pattern_width, uint, 0444);
MODULE_PARM_DESC(max_pattern_width, "the maximum width of all setting pattern");
static short max_win = 384;
module_param(max_win, short, 0444);
MODULE_PARM_DESC(max_win, "the maximum window number");
static short max_minor_num = 64;
module_param(max_minor_num, short, 0444);
MODULE_PARM_DESC(max_minor_num, "minor number");
static short max_eng_num = 1;
module_param(max_eng_num, short, 0444);
MODULE_PARM_DESC(max_eng_num, "engine number");
static short max_chip_num = 1;
module_param(max_chip_num, short, 0444);
MODULE_PARM_DESC(max_chip_num, "chip number");
static short max_ctl_job_num = 3;
module_param(max_ctl_job_num, short, 0444);
MODULE_PARM_DESC(max_ctl_job_num, "max ctl job num");
static short max_vg_job_num = 100;
module_param(max_vg_job_num, short, 0444);
MODULE_PARM_DESC(max_vg_job_num, "max vg job num");

static int osg_dbg = 1;		/* /proc/videograph/kflow_osg/dbg_level */

#define flow_err(fmt, ...) do { \
	if (osg_dbg >= 1) \
		pr_err("kflow_osg: %s: " fmt, __func__, ##__VA_ARGS__); \
} while (0)
#define flow_dbg(fmt, ...) do { \
	if (osg_dbg >= 3) \
		pr_info("kflow_osg: %s: " fmt, __func__, ##__VA_ARGS__); \
} while (0)

/* windows of one channel, as last set (in the caller's order) */
struct osg_chan {
	struct osg_window_info_t *graph;
	int n_graph;
	struct osg_mask_mosaic_win_t *mask;
	int n_mask;
};

/* one em job chain from putjob */
struct osg_req {
	struct list_head node;
	struct video_entity_job_t *root;
	atomic_t pending;		/* builder + heads at the engine */
	bool failed;
};

/* the engine jobs of one em job */
struct osg_run {
	struct osg_drv_job_head head;
	struct osg_req *req;
	struct video_entity_job_t *job;
	u32 n;
	struct osg_drv_job_cfg cfg[];
};

static DEFINE_MUTEX(osg_init_lock);	/* init / uninit */
static bool osg_inited;
static u32 osg_chips, osg_engs, osg_minors, osg_total_ch, osg_max_win;

static DEFINE_MUTEX(osg_cfg_lock);	/* windows and tables */
static struct osg_chan *osg_chans;
static struct osg_graph_palette_table_t osg_graph_pal;
static struct osg_graph_colorkey_table_t osg_graph_ckey;
static struct osg_mask_palette_table_t osg_mask_pal;

#ifndef OSG_ROT_ALLOC_ELSEWHERE	/* NA51068: dma_alloc_coherent(), as the vendor */
static struct vos_mem_info_t osg_rot_info;
static VOS_MEM_HDL osg_rot_hdl;

/* the rotation work buffer: its physical address, or 0 */
static u32 osg_rot_alloc(u32 size)
{
	vos_mem_init_info(&osg_rot_info, VOS_MEM_TYPE_NONCACHE, size, NULL);
	osg_rot_hdl = vos_mem_alloc_contiguous(&osg_rot_info);
	return osg_rot_hdl ? (u32)osg_rot_info.paddr : 0;
}

static void osg_rot_free(void)
{
	if (osg_rot_hdl) {
		vos_mem_release_contiguous(osg_rot_hdl);
		osg_rot_hdl = NULL;
	}
}
#endif
static struct osg_rot_buf osg_rot;	/* one engine's (the boards have one) */

static DEFINE_SPINLOCK(osg_q_lock);
static LIST_HEAD(osg_q);
static struct workqueue_struct *osg_wq;
static struct work_struct osg_work;
static atomic_t osg_outstanding = ATOMIC_INIT(0);
static DECLARE_WAIT_QUEUE_HEAD(osg_idle_wq);

static struct video_entity_t osg_entity;
static struct video_entity_ops_t osg_entity_ops;

/* counters for /proc */
static atomic_t cnt_put, cnt_done, cnt_fail, cnt_stop, cnt_cfg;

/* ---- job flow ---- */

static void osg_req_put(struct osg_req *r)
{
	struct video_entity_job_t *root = r->root;

	if (!atomic_dec_and_test(&r->pending))
		return;
	if (r->failed) {
		root->status = JOB_STATUS_FAIL;
		atomic_inc(&cnt_fail);
	} else {
		atomic_inc(&cnt_done);
	}
	if (root->callback)
		root->callback(root);
	kfree(r);
	if (atomic_dec_and_test(&osg_outstanding))
		wake_up(&osg_idle_wq);
}

static void osg_run_done(struct osg_drv_job_head *head)
{
	struct osg_run *run = container_of(head, struct osg_run, head);
	u32 i;
	int ok = 1;

	for (i = 0; i < run->n; i++)
		if (run->cfg[i].sts != OSG_DRV_STS_DONE)
			ok = 0;
	run->job->status = ok ? JOB_STATUS_FINISH : JOB_STATUS_FAIL;
	if (!ok)
		run->req->failed = true;
	osg_req_put(run->req);
	kfree(run);
}

/* engine jobs for one em job; returns the number put (0: nothing to draw), < 0 error */
#ifndef OSG_DRAW_DESCENDING	/* NA51068 draws the highest window index first */
#define OSG_DRAW_DESCENDING	0
#endif

/* the k-th window index to draw */
static inline u32 osg_draw_idx(u32 k)
{
	return OSG_DRAW_DESCENDING ? osg_max_win - 1 - k : k;
}

static int osg_job_build(struct osg_req *r, struct video_entity_job_t *job)
{
	const struct osg_window_info_t **gw = NULL;
	const struct osg_mask_mosaic_win_t **mw = NULL;
	struct osg_target t;
	struct osg_chan *ch;
	struct osg_run *run = NULL;
	const char *why;
	u32 n = 0, i, k;
	int c, ret = 0;

	why = osg_parse_job(&job->in_prop, &job->in_buf.buf[0], &t);
	if (why) {
		flow_err("fd 0x%x job %u: %s\n", job->fd, job->id, why);
		return -1;
	}
	c = osg_fd_ch(job->fd, osg_chips, osg_engs, osg_minors);
	if (c < 0) {
		flow_err("fd 0x%x: not an OSG channel\n", job->fd);
		return -1;
	}
	gw = kcalloc(osg_max_win, sizeof(*gw), GFP_KERNEL);
	mw = kcalloc(osg_max_win, sizeof(*mw), GFP_KERNEL);
	if (!gw || !mw) {
		ret = -1;
		goto out;
	}
	mutex_lock(&osg_cfg_lock);
	ch = &osg_chans[c];
	/* by index: a later entry of the same index replaces an earlier one */
	for (i = 0; i < ch->n_mask; i++)
		if (ch->mask[i].enable == 1 && ch->mask[i].mask_idx < osg_max_win)
			mw[ch->mask[i].mask_idx] = &ch->mask[i];
	for (i = 0; i < ch->n_graph; i++)
		if (ch->graph[i].enable == 1 && ch->graph[i].osg_idx < osg_max_win)
			gw[ch->graph[i].osg_idx] = &ch->graph[i];
	run = kzalloc(struct_size(run, cfg, ch->n_mask + ch->n_graph), GFP_KERNEL);
	if (!run) {
		mutex_unlock(&osg_cfg_lock);
		ret = -1;
		goto out;
	}
	for (k = 0; k < osg_max_win; k++) {
		i = osg_draw_idx(k);
		if (!mw[i])
			continue;
		if (osg_mask_cfg(mw[i], &t, &osg_mask_pal, &run->cfg[n]))
			flow_err("fd 0x%x mask %u: does not fit the %ux%u picture\n",
				 job->fd, i, t.w, t.h);
		else
			n++;
	}
	for (k = 0; k < osg_max_win; k++) {
		i = osg_draw_idx(k);
		if (!gw[i])
			continue;
		if (osg_graph_cfg(gw[i], &t, &osg_graph_pal, &osg_graph_ckey, &osg_rot,
				  &run->cfg[n]))
			flow_err("fd 0x%x window %u: does not fit the %ux%u picture%s\n",
				 job->fd, i, t.w, t.h,
				 t.rot && !osg_rot.pa ? " (no rotation buffer)" : "");
		else
			n++;
	}
	mutex_unlock(&osg_cfg_lock);
	if (!n)
		goto out;	/* nothing to draw */

	INIT_LIST_HEAD(&run->head.job_list_root);
	for (i = 0; i < n; i++)
		list_add_tail(&run->cfg[i].list, &run->head.job_list_root);
	run->n = n;
	run->req = r;
	run->job = job;
	run->head.chip = EM_FD_CHIP(job->fd);
	run->head.eng = EM_FD_ENGINE(job->fd);
	run->head.num = n;
	run->head.id = job->id;
	run->head.callback = osg_run_done;
	atomic_add(n, &cnt_cfg);
	atomic_inc(&r->pending);
	if (osg_drv_ctl_put_job(&run->head) != OSG_DRV_STS_OK) {
		atomic_dec(&r->pending);
		flow_err("fd 0x%x job %u: the engine refused it\n", job->fd, job->id);
		ret = -1;
		goto out;
	}
	run = NULL;
	ret = n;
out:
	kfree(run);
	kfree(mw);
	kfree(gw);
	return ret;
}

static void osg_req_process(struct osg_req *r)
{
	struct video_entity_job_t *j;

	for (j = r->root; j; j = j->next_job) {
		int n = osg_job_build(r, j);

		if (n < 0) {
			j->status = JOB_STATUS_FAIL;
			r->failed = true;
		} else if (n == 0) {
			j->status = JOB_STATUS_FINISH;
		}
		/* n > 0: osg_run_done() sets it */
	}
	osg_req_put(r);		/* the builder's reference */
}

static void osg_work_fn(struct work_struct *w)
{
	struct osg_req *r;
	unsigned long flags;

	for (;;) {
		spin_lock_irqsave(&osg_q_lock, flags);
		r = list_first_entry_or_null(&osg_q, struct osg_req, node);
		if (r)
			list_del(&r->node);
		spin_unlock_irqrestore(&osg_q_lock, flags);
		if (!r)
			break;
		osg_req_process(r);
	}
}

/* em: called with em's spinlock held */
static int osg_putjob(void *p)
{
	struct video_entity_job_t *job = p;
	struct osg_req *r;
	unsigned long flags;

	if (!job)
		return -1;
	if (osg_fd_ch(job->fd, osg_chips, osg_engs, osg_minors) < 0) {
		flow_err("fd 0x%x: not an OSG channel\n", job->fd);
		return -1;
	}
	r = kzalloc(sizeof(*r), GFP_ATOMIC);
	if (!r)
		return -1;
	r->root = job;
	atomic_set(&r->pending, 1);
	atomic_inc(&osg_outstanding);
	atomic_inc(&cnt_put);
	spin_lock_irqsave(&osg_q_lock, flags);
	list_add_tail(&r->node, &osg_q);
	spin_unlock_irqrestore(&osg_q_lock, flags);
	queue_work(osg_wq, &osg_work);
	return 0;
}

/* em: drop the fd's jobs that did not reach the engine yet */
static int osg_stop(unsigned int fd)
{
	struct osg_req *r, *t;
	unsigned long flags;
	LIST_HEAD(stopped);

	spin_lock_irqsave(&osg_q_lock, flags);
	list_for_each_entry_safe(r, t, &osg_q, node)
		if ((unsigned int)r->root->fd == fd)
			list_move_tail(&r->node, &stopped);
	spin_unlock_irqrestore(&osg_q_lock, flags);
	list_for_each_entry_safe(r, t, &stopped, node) {
		struct video_entity_job_t *j;

		list_del(&r->node);
		for (j = r->root; j; j = j->next_job)
			j->status = JOB_STATUS_FAIL;
		r->failed = true;
		atomic_inc(&cnt_stop);
		osg_req_put(r);
	}
	return 0;
}

/* ---- settings (kernel pointers) ---- */

static int osg_ch_of(unsigned int fd)
{
	int c = osg_fd_ch(fd, osg_chips, osg_engs, osg_minors);

	if (c < 0)
		flow_err("fd 0x%x: not an OSG channel\n", fd);
	return c;
}

static int osg_set_windows(const struct multi_osg_window_info_t *info)
{
	struct osg_window_info_t *copy, *old;
	const char *why;
	int c, i;

	if (!osg_inited || !info || !info->osg_window_info || info->num_osg_window <= 0 ||
	    info->num_osg_window > osg_max_win)
		return -1;
	c = osg_ch_of(info->fd);
	if (c < 0)
		return -1;
	for (i = 0; i < info->num_osg_window; i++) {
		why = osg_graph_win_check(&info->osg_window_info[i], osg_max_win);
		if (why) {
			flow_err("fd 0x%x window[%d]: %s\n", info->fd, i, why);
			return -1;
		}
	}
	copy = kmemdup(info->osg_window_info, info->num_osg_window * sizeof(*copy), GFP_KERNEL);
	if (!copy)
		return -1;
	mutex_lock(&osg_cfg_lock);
	old = osg_chans[c].graph;
	osg_chans[c].graph = copy;
	osg_chans[c].n_graph = info->num_osg_window;
	mutex_unlock(&osg_cfg_lock);
	kfree(old);
	return 0;
}

static int osg_get_windows(struct multi_osg_window_info_t *info)
{
	int c, n;

	if (!osg_inited || !info || !info->osg_window_info || info->num_osg_window <= 0 ||
	    info->num_osg_window > osg_max_win)
		return -1;
	c = osg_ch_of(info->fd);
	if (c < 0)
		return -1;
	memset(info->osg_window_info, 0, info->num_osg_window * sizeof(*info->osg_window_info));
	mutex_lock(&osg_cfg_lock);
	n = min(info->num_osg_window, osg_chans[c].n_graph);
	if (n > 0)
		memcpy(info->osg_window_info, osg_chans[c].graph,
		       n * sizeof(*info->osg_window_info));
	mutex_unlock(&osg_cfg_lock);
	return 0;
}

static int osg_set_masks(const struct multi_osg_mask_mosaic_win_info_t *info)
{
	struct osg_mask_mosaic_win_t *copy, *old;
	const char *why;
	int c, i;

	if (!osg_inited || !info || !info->st_mask_mosaic_win || info->num_osg_mask_mosaic <= 0 ||
	    info->num_osg_mask_mosaic > osg_max_win)
		return -1;
	c = osg_ch_of(info->fd);
	if (c < 0)
		return -1;
	for (i = 0; i < info->num_osg_mask_mosaic; i++) {
		why = osg_mask_win_check(&info->st_mask_mosaic_win[i], osg_max_win);
		if (why) {
			flow_err("fd 0x%x mask[%d]: %s\n", info->fd, i, why);
			return -1;
		}
	}
	copy = kmemdup(info->st_mask_mosaic_win, info->num_osg_mask_mosaic * sizeof(*copy),
		       GFP_KERNEL);
	if (!copy)
		return -1;
	mutex_lock(&osg_cfg_lock);
	old = osg_chans[c].mask;
	osg_chans[c].mask = copy;
	osg_chans[c].n_mask = info->num_osg_mask_mosaic;
	mutex_unlock(&osg_cfg_lock);
	kfree(old);
	return 0;
}

static int osg_get_masks(struct multi_osg_mask_mosaic_win_info_t *info)
{
	int c, n;

	if (!osg_inited || !info || !info->st_mask_mosaic_win || info->num_osg_mask_mosaic <= 0 ||
	    info->num_osg_mask_mosaic > osg_max_win)
		return -1;
	c = osg_ch_of(info->fd);
	if (c < 0)
		return -1;
	memset(info->st_mask_mosaic_win, 0,
	       info->num_osg_mask_mosaic * sizeof(*info->st_mask_mosaic_win));
	mutex_lock(&osg_cfg_lock);
	n = min(info->num_osg_mask_mosaic, osg_chans[c].n_mask);
	if (n > 0)
		memcpy(info->st_mask_mosaic_win, osg_chans[c].mask,
		       n * sizeof(*info->st_mask_mosaic_win));
	mutex_unlock(&osg_cfg_lock);
	return 0;
}

static int osg_table(void *tbl, void *arg, bool set)
{
	if (!osg_inited || !arg)
		return -1;
	mutex_lock(&osg_cfg_lock);
	if (set)
		memcpy(tbl, arg, 256);
	else
		memcpy(arg, tbl, 256);
	mutex_unlock(&osg_cfg_lock);
	return 0;
}

static int osg_flow_set(unsigned int cmd, void *arg)
{
	switch (cmd) {
	case IOCTL_OSG_SET_MULTI_WINDOW:
		return osg_set_windows(arg);
	case IOCTL_OSG_SET_MULTI_MASK:
		return osg_set_masks(arg);
	case IOCTL_OSG_SET_GRAPH_PALETTE_TABLE:
		return osg_table(&osg_graph_pal, arg, true);
	case IOCTL_OSG_SET_GRAPH_COLORKEY_TABLE:
		return osg_table(&osg_graph_ckey, arg, true);
	case IOCTL_OSG_SET_MASK_PALETTE_TABLE:
		return osg_table(&osg_mask_pal, arg, true);
	}
	flow_err("unknown command 0x%08x\n", cmd);
	return -1;
}

static int osg_flow_get(unsigned int cmd, void *arg)
{
	const char *why;

	switch (cmd) {
	case IOCTL_OSG_GET_MULTI_WINDOW:
		return osg_get_windows(arg);
	case IOCTL_OSG_GET_MULTI_MASK:
		return osg_get_masks(arg);
	case IOCTL_OSG_GET_GRAPH_PALETTE_TABLE:
		return osg_table(&osg_graph_pal, arg, false);
	case IOCTL_OSG_GET_GRAPH_COLORKEY_TABLE:
		return osg_table(&osg_graph_ckey, arg, false);
	case IOCTL_OSG_GET_MASK_PALETTE_TABLE:
		return osg_table(&osg_mask_pal, arg, false);
	case IOCTL_OSG_GET_HW_SPEC_INFO:
		if (!arg)
			return -1;
		why = osg_hwspec_info(arg);
		if (why) {
			flow_err("hw spec: %s\n", why);
			return ((KFLOW_OSG_HW_SPEC_INFO *)arg)->op > OSG_OP_MOSAIC ?
			       OSG_E_IN_PARAM : OSG_E_HW_LIMIT;
		}
		return 0;
	case IOCTL_OSG_GET_HW_SPEC_ROT:
		if (!arg)
			return -1;
		osg_hwspec_rot(arg);
		return 0;
	}
	flow_err("unknown command 0x%08x\n", cmd);
	return -1;
}

/* ---- init / uninit ---- */

static void osg_free_state(void)
{
	u32 i;

	if (osg_chans) {
		for (i = 0; i < osg_total_ch; i++) {
			kfree(osg_chans[i].graph);
			kfree(osg_chans[i].mask);
		}
		vfree(osg_chans);
		osg_chans = NULL;
	}
	osg_rot_free();
	memset(&osg_rot, 0, sizeof(osg_rot));
}

int osg_module_init(void *param)
{
	struct osg_init_param_t *p = param;
	struct osg_drv_hw_info hw = { 0 };
	u32 rot_size;
	int ret = -1;

	mutex_lock(&osg_init_lock);
	if (osg_inited) {
		ret = 0;
		goto out;
	}
	if (p && p->parameter_size != sizeof(*p)) {
		flow_err("parameter size %d, expected %zu\n", p->parameter_size, sizeof(*p));
		goto out;
	}
	osg_chips = (u16)(p ? p->chip : max_chip_num);
	osg_engs = (u16)(p ? p->eng : max_eng_num);
	osg_minors = (u16)(p ? p->minor : max_minor_num);
	if (!kdrv_osg_get(0, OSG_KDRV_PARAM_HW_INFO, &hw)) {
		if (hw.chip_num && osg_chips > hw.chip_num)
			osg_chips = hw.chip_num;
		if (hw.eng_num && osg_engs > hw.eng_num)
			osg_engs = hw.eng_num;
	}
	osg_max_win = max_win > 0 ? max_win : 0;
	if (!osg_chips || !osg_engs || !osg_minors || !osg_max_win ||
	    osg_chips * osg_engs * osg_minors > EM_MAX_CHANNELS) {
		flow_err("bad sizes: chips %u engines %u minors %u max_win %u\n",
			 osg_chips, osg_engs, osg_minors, osg_max_win);
		goto out;
	}
	osg_total_ch = osg_chips * osg_engs * osg_minors;
	osg_chans = vzalloc(osg_total_ch * sizeof(*osg_chans));
	if (!osg_chans)
		goto out;

	/* rotation work buffer for the largest pattern (none if a dimension is 0) */
	rot_size = 0;
	if (max_pattern_width && max_pattern_height)
		rot_size = osg_drv_uti_cal_rot_buf_size(target_img_fmt <= OSG_SRC_4BIT_PALETTE ?
							target_img_fmt : OSG_SRC_ARGB8888,
							max_pattern_width, max_pattern_height);
	if (rot_size) {
		osg_rot.pa = osg_rot_alloc(rot_size);
		if (osg_rot.pa) {
			osg_rot.size = rot_size;
		} else {
			flow_err("no %u bytes for the rotation buffer\n", rot_size);
		}
	}

	memset(&osg_entity, 0, sizeof(osg_entity));
	osg_entity.type = TYPE_OSG;
	strscpy(osg_entity.name, "kflow_osg", sizeof(osg_entity.name));
	osg_entity.chips = osg_chips;
	osg_entity.engines = osg_engs;
	osg_entity.minors = osg_minors;
	osg_entity_ops.putjob = osg_putjob;
	osg_entity_ops.stop = osg_stop;
	osg_entity.ops = &osg_entity_ops;
	if (video_entity_register(&osg_entity)) {
		flow_err("register entity fail\n");
		osg_free_state();
		goto out;
	}
	osg_inited = true;
	ret = 0;
	pr_info("kflow_osg: %u channel(s), max_win %u, rotation buffer %u bytes\n",
		osg_total_ch, osg_max_win, osg_rot.size);
out:
	mutex_unlock(&osg_init_lock);
	return ret;
}
#ifndef OSG_INIT_SET_ELSEWHERE	/* NA51068 exports its own (other init ABI) */
EXPORT_SYMBOL(osg_module_init);
#endif

int osg_module_uninit(void)
{
	mutex_lock(&osg_init_lock);
	if (!osg_inited) {
		mutex_unlock(&osg_init_lock);
		return 0;
	}
	osg_inited = false;
	video_entity_deregister(&osg_entity);
	flush_workqueue(osg_wq);
	if (!wait_event_timeout(osg_idle_wq, !atomic_read(&osg_outstanding), 5 * HZ))
		flow_err("%d job(s) still at the engine\n", atomic_read(&osg_outstanding));
	mutex_lock(&osg_cfg_lock);
	osg_free_state();
	mutex_unlock(&osg_cfg_lock);
	mutex_unlock(&osg_init_lock);
	return 0;
}
EXPORT_SYMBOL(osg_module_uninit);

int osg_module_set(unsigned int cmd, unsigned long arg)
{
	if (cmd == IOCTL_OSG_INIT)
		return osg_module_init((void *)arg);
	if (cmd == IOCTL_OSG_UNINIT)
		return osg_module_uninit();
	if ((int)cmd >= 0) {
		flow_err("command 0x%08x\n", cmd);
		return -1;
	}
	return osg_flow_set(cmd, (void *)arg);
}
#ifndef OSG_INIT_SET_ELSEWHERE
EXPORT_SYMBOL(osg_module_set);
#endif

int osg_module_get(unsigned int cmd, unsigned long arg)
{
	if ((int)cmd >= 0) {
		flow_err("command 0x%08x\n", cmd);
		return -1;
	}
	return osg_flow_get(cmd, (void *)arg);
}
EXPORT_SYMBOL(osg_module_get);

/* ---- /dev/kflow_osg ---- */

/*
 * SET/GET multi window / mask with the list header read: num entries at
 * uentries (the caller's), fd for messages. c32: a 32-bit caller, whose
 * graphic windows are struct osg_window_info32_t (mask windows are alike).
 */
static long osg_ioctl_entries(bool set, bool mask, bool c32, unsigned int fd, int num,
			      void __user *uentries)
{
	struct multi_osg_window_info_t gi = { .fd = fd, .num_osg_window = num };
	struct multi_osg_mask_mosaic_win_info_t mi = { .fd = fd, .num_osg_mask_mosaic = num };
	size_t esz = mask ? sizeof(struct osg_mask_mosaic_win_t) :
			    sizeof(struct osg_window_info_t);
	size_t usz = mask || !c32 ? esz : sizeof(struct osg_window_info32_t);
	struct osg_window_info32_t *w32 = NULL;
	void *entries;
	int i, ret;

	if (num <= 0 || num > osg_max_win || !uentries) {
		flow_err("fd 0x%x: %d windows (max_win %u)\n", fd, num, osg_max_win);
		return -EFAULT;
	}
	entries = kcalloc(num, esz, GFP_KERNEL);
	if (!entries)
		return -ENOMEM;
	if (usz != esz) {
		w32 = kcalloc(num, usz, GFP_KERNEL);
		if (!w32) {
			ret = -ENOMEM;
			goto out;
		}
	}
	if (set) {
		if (copy_from_user(w32 ? (void *)w32 : entries, uentries, num * usz)) {
			ret = -EFAULT;
			goto out;
		}
		for (i = 0; w32 && i < num; i++)
			osg_window_from32((struct osg_window_info_t *)entries + i, &w32[i]);
	}
	if (mask)
		mi.st_mask_mosaic_win = entries;
	else
		gi.osg_window_info = entries;
	if (set)
		ret = mask ? osg_set_masks(&mi) : osg_set_windows(&gi);
	else
		ret = mask ? osg_get_masks(&mi) : osg_get_windows(&gi);
	if (ret < 0) {
		ret = -EFAULT;
	} else if (!set) {
		for (i = 0; w32 && i < num; i++)
			osg_window_to32(&w32[i], (struct osg_window_info_t *)entries + i);
		if (copy_to_user(uentries, w32 ? (void *)w32 : entries, num * usz))
			ret = -EFAULT;
	}
out:
	kfree(w32);
	kfree(entries);
	return ret;
}

static long osg_ioctl_windows(unsigned int cmd, void __user *uarg, bool mask)
{
	struct multi_osg_window_info_t gi;
	struct multi_osg_mask_mosaic_win_info_t mi;
	bool set = _IOC_NR(cmd) < 100;

	if (mask) {
		if (copy_from_user(&mi, uarg, sizeof(mi)))
			return -EFAULT;
		return osg_ioctl_entries(set, true, false, mi.fd, mi.num_osg_mask_mosaic,
					 (void __user *)mi.st_mask_mosaic_win);
	}
	if (copy_from_user(&gi, uarg, sizeof(gi)))
		return -EFAULT;
	return osg_ioctl_entries(set, false, false, gi.fd, gi.num_osg_window,
				 (void __user *)gi.osg_window_info);
}

static long osg_ioctl_buf(unsigned int cmd, void __user *uarg, bool set)
{
	u8 buf[256];
	size_t sz = _IOC_SIZE(cmd);
	int ret;

	if (sz > sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, uarg, sz))
		return -EFAULT;
	ret = set ? osg_flow_set(cmd, buf) : osg_flow_get(cmd, buf);
	if (ret < 0)
		return -EFAULT;
	if (!set && copy_to_user(uarg, buf, sz))
		return -EFAULT;
	return 0;
}

static long osg_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	void __user *uarg = (void __user *)arg;
	struct osg_init_param_t ip;

	switch (cmd) {
	case IOCTL_OSG_INIT:
		if (copy_from_user(&ip, uarg, sizeof(ip)))
			return -EFAULT;
		return osg_module_init(&ip);
	case IOCTL_OSG_UNINIT:
		return osg_module_uninit();
	}
	if (!osg_inited)
		return -EFAULT;
	switch (cmd) {
	case IOCTL_OSG_SET_MULTI_WINDOW:
	case IOCTL_OSG_GET_MULTI_WINDOW:
		return osg_ioctl_windows(cmd, uarg, false);
	case IOCTL_OSG_SET_MULTI_MASK:
	case IOCTL_OSG_GET_MULTI_MASK:
		return osg_ioctl_windows(cmd, uarg, true);
	case IOCTL_OSG_SET_GRAPH_PALETTE_TABLE:
	case IOCTL_OSG_SET_GRAPH_COLORKEY_TABLE:
	case IOCTL_OSG_SET_MASK_PALETTE_TABLE:
		return osg_ioctl_buf(cmd, uarg, true);
	case IOCTL_OSG_GET_GRAPH_PALETTE_TABLE:
	case IOCTL_OSG_GET_GRAPH_COLORKEY_TABLE:
	case IOCTL_OSG_GET_MASK_PALETTE_TABLE:
	case IOCTL_OSG_GET_HW_SPEC_INFO:
	case IOCTL_OSG_GET_HW_SPEC_ROT:
		return osg_ioctl_buf(cmd, uarg, false);
	}
	flow_err("unknown ioctl 0x%08x\n", cmd);
	return -EINVAL;
}

#ifndef OSG_IOCTL_ENTRY		/* NA51068: its init command in front */
#define OSG_IOCTL_ENTRY osg_ioctl
#endif
#if NVT_HAVE_COMPAT
/*
 * A 32-bit caller: the window list headers (12 bytes, a 32-bit pointer)
 * and the graphic windows (56 bytes, a 32-bit address) are converted;
 * init's argument points to the same 16 bytes; the rest is laid out alike.
 */
NVT_COMPAT_SIZE(struct osg_window_info32_t, 56);
NVT_COMPAT_OFFSET(struct osg_window_info32_t, st_grap.pa_addr, 20);
NVT_COMPAT_OFFSET(struct osg_window_info32_t, colorkey.pal_sel, 52);
NVT_COMPAT_SIZE(struct multi_osg_window_info32_t, 12);
NVT_COMPAT_SIZE(struct multi_osg_mask_mosaic_win_info32_t, 12);

static long osg_compat_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	void __user *uarg = compat_ptr(arg);
	struct multi_osg_window_info32_t gi;
	struct multi_osg_mask_mosaic_win_info32_t mi;

	switch (cmd) {
	case IOCTL_OSG_INIT32:
		cmd = IOCTL_OSG_INIT;	/* the same 16-byte parameters */
		break;
	case IOCTL_OSG_SET_MULTI_WINDOW32:
	case IOCTL_OSG_GET_MULTI_WINDOW32:
		if (!osg_inited)
			return -EFAULT;
		if (copy_from_user(&gi, uarg, sizeof(gi)))
			return -EFAULT;
		return osg_ioctl_entries(_IOC_NR(cmd) < 100, false, true, gi.fd,
					 gi.num_osg_window, compat_ptr(gi.osg_window_info));
	case IOCTL_OSG_SET_MULTI_MASK32:
	case IOCTL_OSG_GET_MULTI_MASK32:
		if (!osg_inited)
			return -EFAULT;
		if (copy_from_user(&mi, uarg, sizeof(mi)))
			return -EFAULT;
		return osg_ioctl_entries(_IOC_NR(cmd) < 100, true, true, mi.fd,
					 mi.num_osg_mask_mosaic, compat_ptr(mi.st_mask_mosaic_win));
	}
	return OSG_IOCTL_ENTRY(f, cmd, (unsigned long)uarg);
}
#endif

static const struct file_operations osg_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = OSG_IOCTL_ENTRY,
	NVT_COMPAT_IOCTL(osg_compat_ioctl)
};

static struct miscdevice osg_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = OSG_DEV_NAME,
	.fops = &osg_fops,
};

/* ---- /proc/videograph/kflow_osg ---- */

static struct proc_dir_entry *osg_proc_dir;

static int osg_version_show(struct seq_file *m, void *v)
{
	seq_printf(m, "kflow_osg version %s\n", OSG_VERSION_STR);
	return 0;
}

static int osg_info_show(struct seq_file *m, void *v)
{
	u32 i;

	mutex_lock(&osg_cfg_lock);
	seq_printf(m, "init %d chips %u engines %u minors %u max_win %u rotation buffer %u\n",
		   osg_inited, osg_chips, osg_engs, osg_minors, osg_max_win, osg_rot.size);
	seq_printf(m, "jobs put %d done %d failed %d stopped %d, engine jobs %d, at engine %d\n",
		   atomic_read(&cnt_put), atomic_read(&cnt_done), atomic_read(&cnt_fail),
		   atomic_read(&cnt_stop), atomic_read(&cnt_cfg), atomic_read(&osg_outstanding));
	for (i = 0; osg_chans && i < osg_total_ch; i++)
		if (osg_chans[i].n_graph || osg_chans[i].n_mask)
			seq_printf(m, "ch %u: %d window(s), %d mask(s)\n", i,
				   osg_chans[i].n_graph, osg_chans[i].n_mask);
	mutex_unlock(&osg_cfg_lock);
	return 0;
}

static int osg_dbg_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%d\n", osg_dbg);
	return 0;
}

static int osg_dbg_open(struct inode *inode, struct file *file)
{
	return single_open(file, osg_dbg_show, NULL);
}

static ssize_t osg_dbg_write(struct file *file, const char __user *ubuf, size_t count,
			     loff_t *ppos)
{
	int v, ret = kstrtoint_from_user(ubuf, count, 0, &v);

	if (ret)
		return ret;
	osg_dbg = v;
	return count;
}

static const struct proc_ops osg_dbg_ops = {
	.proc_open = osg_dbg_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_write = osg_dbg_write,
	.proc_release = single_release,
};

static void osg_proc_init(void)
{
	/* under /proc/videograph (open_log) when it is there */
	osg_proc_dir = proc_mkdir("videograph/kflow_osg", NULL);
	if (!osg_proc_dir)
		osg_proc_dir = proc_mkdir("kflow_osg", NULL);
	if (!osg_proc_dir)
		return;
	proc_create_single("version", 0444, osg_proc_dir, osg_version_show);
	proc_create_single("dump_info", 0444, osg_proc_dir, osg_info_show);
	proc_create("dbg_level", 0644, osg_proc_dir, &osg_dbg_ops);
}

/*
 * layout of the ABI structures (include/kflow_videoosg/osg_ioctl.h), the
 * vendor's AArch32 (3.0.3) / AArch64 (3.0.5) kflow_osg's
 */
NVT_ABI_SIZE(struct osg_window_info_t, 56, 72);
NVT_ABI_OFFSET(struct osg_window_info_t, st_grap.width, 12, 12);
NVT_ABI_OFFSET(struct osg_window_info_t, st_grap.pa_addr, 20, 24);
NVT_ABI_OFFSET(struct osg_window_info_t, st_disp.align_type, 40, 52);
NVT_ABI_OFFSET(struct osg_window_info_t, colorkey.enable, 44, 56);
NVT_ABI_OFFSET(struct osg_window_info_t, colorkey.pal_sel, 52, 64);
NVT_ABI_SIZE(struct osg_mask_mosaic_win_t, 56, 56);
NVT_ABI_OFFSET(struct osg_mask_mosaic_win_t, align_type, 40, 40);
NVT_ABI_OFFSET(struct osg_mask_mosaic_win_t, mosaic_blk_sz, 51, 51);
NVT_ABI_SIZE(struct multi_osg_window_info_t, 12, 16);
NVT_ABI_SIZE(struct multi_osg_mask_mosaic_win_info_t, 12, 16);
NVT_ABI_SIZE(KFLOW_OSG_HW_SPEC_INFO, 60, 60);
NVT_ABI_SIZE(KFLOW_OSG_HW_SPEC_ROT, 12, 12);
NVT_ABI_SIZE(struct osg_graph_palette_table_t, 256, 256);
NVT_ABI_SIZE(struct osg_init_param_t, 16, 16);
NVT_ABI_VALUE(IOCTL_OSG_SET_MULTI_WINDOW, 0xc00c4b02, 0xc0104b02);
NVT_ABI_VALUE(IOCTL_OSG_GET_MULTI_MASK, 0xc00c4b67, 0xc0104b67);
NVT_ABI_VALUE(IOCTL_OSG_GET_HW_SPEC_INFO, 0xc03c4bc9, 0xc03c4bc9);
NVT_ABI_VALUE(IOCTL_OSG_SET_MASK_PALETTE_TABLE, 0xc1004b06, 0xc1004b06);
NVT_ABI_VALUE(IOCTL_OSG_INIT, 0x40044bcb, 0x40084bcb);
NVT_ABI_VALUE(IOCTL_OSG_UNINIT, 0x4bcc, 0x4bcc);

static int __init osg_init(void)
{
	int ret;

	osg_wq = alloc_ordered_workqueue("kflow_osg", WQ_HIGHPRI);
	if (!osg_wq)
		return -ENOMEM;
	INIT_WORK(&osg_work, osg_work_fn);
	ret = misc_register(&osg_misc);
	if (ret)
		goto err_wq;
	if (mod_init) {
		ret = osg_module_init(NULL);
		if (ret) {
			ret = -EINVAL;
			goto err_misc;
		}
	}
	osg_proc_init();
	return 0;

err_misc:
	misc_deregister(&osg_misc);
err_wq:
	destroy_workqueue(osg_wq);
	return ret;
}

static void __exit osg_exit(void)
{
	proc_remove(osg_proc_dir);
	misc_deregister(&osg_misc);
	osg_module_uninit();
	destroy_workqueue(osg_wq);
}

module_init(osg_init);
module_exit(osg_exit);

MODULE_DESCRIPTION("HDAL OSD flow (open kflow_osg)");
MODULE_AUTHOR("OpenIPC");
MODULE_LICENSE("GPL");
MODULE_VERSION(OSG_VERSION_STR);
