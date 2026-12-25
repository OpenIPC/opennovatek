// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_di: the HDAL deinterlace flow of NA51068 (vendor
 * kflow_videoprocess/di/kflow_di.ko 1.1.6). It registers the em entity
 * "kflow_di" (TYPE_DI), turns each em job -- an interlaced (or progressive)
 * capture frame in, a deinterlaced frame of the same size out -- into a
 * list of DEI321 jobs (one per 960-pixel stripe) for open_dei321_drv,
 * completes the em jobs when the engine is done, and keeps the per-channel
 * IQ parameters (GMM, TMNR, DIE) that user space sets through /dev/kflow_di,
 * with the engine's per-channel state buffers and, for TMNR, the previous
 * source frames as references (reserved through em).
 *
 * The em glue is NA51103's kflow_dei (../../na51103/kflow_dei/kflow_dei.c,
 * the same family of vendor code); the engine side, the module's names,
 * parameters, /proc files and limits are NA51068's.
 *
 * em calls putjob with its locks held: the chain is only checked there and
 * queued for an ordered work queue, which parses the properties, allocates
 * buffers if needed and hands the job lists to dei321_drv. Its callback
 * (from its interrupt thread or watchdog) sets the job status and, once
 * every job of the chain is done, calls the root job's callback.
 */
#include <linux/atomic.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>
#include "di_logic.h"

#define KFLOW_DI_VERSION	"1.1.6.000"
#define DI_MAX_VG_JOBS		100	/* em jobs queued or with the engine */

static int mod_init = 1;
module_param(mod_init, int, 0444);
MODULE_PARM_DESC(mod_init, "module init");
static short max_h_size = 960;
module_param(max_h_size, short, 0444);
MODULE_PARM_DESC(max_h_size, "maximum h size");
static short max_total_cam_ch;
module_param(max_total_cam_ch, short, 0444);
MODULE_PARM_DESC(max_total_cam_ch, "maximum real allocated memory camera channel number");
static short max_minor_num = 1;
module_param(max_minor_num, short, 0444);
MODULE_PARM_DESC(max_minor_num, "minor number");
static short max_eng_num = 1;
module_param(max_eng_num, short, 0444);
MODULE_PARM_DESC(max_eng_num, "engine number");
static short max_chip_num = 1;
module_param(max_chip_num, short, 0444);
MODULE_PARM_DESC(max_chip_num, "chip number");
static int debug_level = 1;
module_param(debug_level, int, 0644);
MODULE_PARM_DESC(debug_level, "Debug message level");

#define kd_err(fmt, ...)	pr_err("kflow_di: %s: " fmt, __func__, ##__VA_ARGS__)

/* one channel (fd): parameters, state buffers, TMNR references */
struct di_ch {
	struct di_iq iq;
	struct di_ch_bufs bufs;
	void *buf_va;
	dma_addr_t buf_pa;
	size_t buf_size;
	bool buf_failed;
	struct di_refs refs;
	void *ref_handle[2];
	unsigned int ref_key;
	unsigned int inflight;		/* engine jobs not completed */
	bool stopping;			/* em stop: drop the references when idle */
};

struct di_group;

/* one em job */
struct di_req {
	struct di_group *grp;
	struct video_entity_job_t *job;
	unsigned int ch;
	struct dei321_config_s cfg[DI_MAX_STRIPES];
	unsigned int ncfg;		/* stripes built; 0: the job failed before the engine */
	void *release[3];		/* reference handles to free when done */
	int nrelease;
	bool counted;			/* counted in ch->inflight */
};

/* one em chain (the root and its next_job list): one engine list, as the vendor */
struct di_group {
	struct list_head node;
	struct video_entity_job_t *root;
	struct dei321_job_list_s list;	/* every stripe of every job built */
	atomic_t pending;
	int nreq;
	struct di_req req[];
};

static struct {
	bool init;
	unsigned int chips, engs, minors, total;
	struct di_ch **ch;
	unsigned int bufs_used;		/* channels with state buffers */
	spinlock_t lock;		/* ch[], groups, counters */
	struct list_head groups;	/* waiting for the worker */
	struct work_struct work;
	struct workqueue_struct *wq;
	atomic_t vg_jobs;
	unsigned long cnt_put, cnt_done, cnt_fail, cnt_reject;
} g;

static DEFINE_MUTEX(init_lock);
static struct platform_device *dma_pdev;	/* a device to allocate DMA memory with */
static struct proc_dir_entry *proc_root;

static unsigned int fd_to_ch(unsigned int fd)
{
	return (EM_FD_CHIP(fd) * g.engs + EM_FD_ENGINE(fd)) * g.minors + EM_FD_MINOR(fd);
}

/* chip, engine and minor in range (the vendor's ioctls ignore the type byte) */
static bool fd_in_range(unsigned int fd)
{
	return EM_FD_CHIP(fd) < g.chips && EM_FD_ENGINE(fd) < g.engs &&
	       EM_FD_MINOR(fd) < g.minors;
}

static bool fd_valid(unsigned int fd)
{
	return EM_FD_TYPE(fd) == TYPE_DI && fd_in_range(fd);
}

/* the channel's state, created with default parameters; lock held */
static struct di_ch *ch_get(unsigned int fd, gfp_t gfp)
{
	unsigned int i;
	struct di_ch *c;

	if (!g.init || !fd_in_range(fd))
		return NULL;
	i = fd_to_ch(fd);
	if (g.ch[i])
		return g.ch[i];
	c = kzalloc(sizeof(*c), gfp);
	if (!c)
		return NULL;
	di_iq_default(&c->iq);
	g.ch[i] = c;
	return c;
}

/* engine state buffers for a channel, max_total_cam_ch channels at most; worker */
static void ch_alloc_bufs(struct di_ch *c)
{
	unsigned int stripes = di_stripes(max_h_size > 0 ? max_h_size : DI_STRIPE_W);
	size_t per = DI_VAR_BUF_SIZE + DI_MOTION_BUF_SIZE + DI_PMMB_BUF_SIZE +
		     DI_GMM_BUF_SIZE;
	unsigned long flags;
	dma_addr_t pa;
	void *va;

	if (c->buf_va || c->buf_failed)
		return;
	stripes = clamp(stripes, 1u, (unsigned int)DI_MAX_STRIPES);
	spin_lock_irqsave(&g.lock, flags);
	/* max_total_cam_ch 0: every channel (the vendor's "act ch") */
	if (max_total_cam_ch > 0 && g.bufs_used >= (unsigned int)max_total_cam_ch) {
		spin_unlock_irqrestore(&g.lock, flags);
		c->buf_failed = true;
		kd_err("max_total_cam_ch (%d) channels have buffers: no TMNR/GMM/PMMB here\n",
		       max_total_cam_ch);
		return;
	}
	g.bufs_used++;
	spin_unlock_irqrestore(&g.lock, flags);

	va = dma_alloc_coherent(&dma_pdev->dev, per * stripes, &pa, GFP_KERNEL);
	if (!va) {
		spin_lock_irqsave(&g.lock, flags);
		g.bufs_used--;
		spin_unlock_irqrestore(&g.lock, flags);
		c->buf_failed = true;
		kd_err("no memory for the state buffers (%zu bytes)\n", per * stripes);
		return;
	}
	memset(va, 0, per * stripes);
	spin_lock_irqsave(&g.lock, flags);
	c->buf_va = va;
	c->buf_pa = pa;
	c->buf_size = per * stripes;
	c->bufs.stripes = stripes;
	c->bufs.gmm = pa;
	c->bufs.var = pa + DI_GMM_BUF_SIZE * stripes;
	c->bufs.motion = c->bufs.var + DI_VAR_BUF_SIZE * stripes;
	c->bufs.pmmb = c->bufs.motion + DI_MOTION_BUF_SIZE * stripes;
	spin_unlock_irqrestore(&g.lock, flags);
}

/* take the channel's reference handles (at most 2) for freeing; lock held */
static int refs_take(struct di_ch *c, void **out)
{
	int i, n = 0;

	for (i = 0; i < 2; i++) {
		if (c->ref_handle[i])
			out[n++] = c->ref_handle[i];
		c->ref_handle[i] = NULL;
	}
	c->refs.cnt = 0;
	return n;
}

static void handles_free(void **h, int n)
{
	while (n-- > 0)
		video_free_buffer(h[n]);
}

/* ---- completion ---- */

static void group_free(struct di_group *grp)
{
	atomic_sub(grp->nreq, &g.vg_jobs);
	kfree(grp);
}

static void req_done(struct di_req *req, int ok)
{
	struct di_group *grp = req->grp;
	struct video_entity_job_t *root = grp->root;
	struct di_ch *c;
	unsigned long flags;
	void *drop[2];
	int ndrop = 0;

	req->job->status = ok ? JOB_STATUS_FINISH : JOB_STATUS_FAIL;
	handles_free(req->release, req->nrelease);
	req->nrelease = 0;

	spin_lock_irqsave(&g.lock, flags);
	if (ok)
		g.cnt_done++;
	else
		g.cnt_fail++;
	c = g.init && req->counted ? g.ch[req->ch] : NULL;
	if (c && c->inflight && !--c->inflight && c->stopping) {
		ndrop = refs_take(c, drop);
		c->stopping = false;
	}
	spin_unlock_irqrestore(&g.lock, flags);
	handles_free(drop, ndrop);

	if (atomic_dec_and_test(&grp->pending)) {
		if (root->callback)
			root->callback(root);
		group_free(grp);
	}
}

/*
 * The chain's engine list is over: each job that went to the engine is
 * done when all its stripes are. The last req_done() frees the group: the
 * built jobs are the only ones still pending here.
 */
static void di_list_cb(void *param)
{
	struct di_group *grp = container_of(param, struct di_group, list);
	int i, last = -1, ok;
	unsigned int k;

	for (i = 0; i < grp->nreq; i++)
		if (grp->req[i].ncfg)
			last = i;
	for (i = 0; i <= last; i++) {
		struct di_req *req = &grp->req[i];

		if (!req->ncfg)
			continue;
		ok = 1;
		for (k = 0; k < req->ncfg; k++)
			if (req->cfg[k].job_status != STATUS_DONE)
				ok = 0;
		req_done(req, ok);	/* i == last: grp is gone */
	}
}

/* ---- the worker: em job -> engine jobs ---- */

static int req_build(struct di_req *req)
{
	struct video_entity_job_t *job = req->job;
	struct di_job_bufs b = { 0 };
	struct di_vg_param p;
	struct di_refs refs;
	struct di_ch_bufs cb;
	struct di_iq iq;
	struct di_ch *c;
	unsigned long flags;
	unsigned int i, n, key;
	void *h = NULL;
	int ret, tmnr;

	ret = di_parse_props(&job->in_prop, &p);
	if (!ret)
		ret = di_check_param(&p, max_h_size > 0 ? max_h_size : 0);
	if (ret) {
		kd_err("fd 0x%x job %u: bad properties (%d)\n", job->fd, job->id, ret);
		return ret;
	}
	b.src_pa = job->in_buf.buf[0].addr_pa;
	for (i = 0; i < 2; i++)
		if (job->out_buf.count > i && job->out_buf.buf[i].size)
			b.dst_pa[i] = job->out_buf.buf[i].addr_pa;
	if (!b.src_pa || (!b.dst_pa[0] && !b.dst_pa[1])) {
		kd_err("fd 0x%x job %u: no buffer\n", job->fd, job->id);
		return -EINVAL;
	}
	{
		unsigned int dsz[2] = { job->out_buf.buf[0].size, job->out_buf.buf[1].size };
		const char *why = di_bufs_check(&p, &b, job->in_buf.buf[0].size, dsz);

		if (why) {
			kd_err("fd 0x%x job %u: %s (src %ux%u 0x%x+%u, dst %ux%u)\n", job->fd,
			       job->id, why, p.src.bg_w, p.src.bg_h, b.src_pa,
			       job->in_buf.buf[0].size, p.dst.bg_w, p.dst.bg_h);
			return -EINVAL;
		}
	}

	spin_lock_irqsave(&g.lock, flags);
	c = ch_get(job->fd, GFP_ATOMIC);
	spin_unlock_irqrestore(&g.lock, flags);
	if (!c)
		return -ENOMEM;
	tmnr = di_tmnr_on(READ_ONCE(c->iq.tmnr_en), p.func);
	if (tmnr || READ_ONCE(c->iq.gmm_en) || READ_ONCE(c->iq.die.pmmb_en))
		ch_alloc_bufs(c);

	spin_lock_irqsave(&g.lock, flags);
	iq = c->iq;
	cb = c->bufs;
	key = p.src.w | (p.src.h << 14) | ((unsigned int)di_src_type(p.src_fmt, p.interlace) << 28);
	if (!tmnr || key != c->ref_key)	/* TMNR off or a new picture size */
		req->nrelease += refs_take(c, req->release + req->nrelease);
	c->ref_key = key;
	refs = c->refs;
	c->inflight++;
	req->counted = true;
	spin_unlock_irqrestore(&g.lock, flags);

	n = di_stripes(p.src.w);
	for (i = 0; i < n; i++)
		di_build_cfg(&req->cfg[i], &p, &b, &iq, &cb, &refs, i);

	/*
	 * The reference buffer (the vendor's tmnr_lock_refer_buffer, as its
	 * lists show it): the first TMNR source of a picture size is reserved
	 * and from then on holds the TMNR result (em_putjob jobs only).
	 */
	if (tmnr && cb.var && (job->internal_flags & FLAGS_PUTJOB)) {
		h = refs.cnt ? NULL : video_reserve_buffer(job, 0);
		spin_lock_irqsave(&g.lock, flags);
		if (h && !c->refs.cnt) {
			c->ref_handle[0] = h;
			c->refs.addr[0][0] = req->cfg[0].dma_param.top_src_addr;
			c->refs.addr[0][1] = req->cfg[0].dma_param.bot_src_addr;
			c->refs.cnt = 1;
			h = NULL;
		} else if (c->refs.cnt == 1 && refs.cnt == 1) {
			c->refs.cnt = 2;	/* this job writes the result there */
		}
		spin_unlock_irqrestore(&g.lock, flags);
		if (h)
			video_free_buffer(h);
	}

	req->ncfg = n;
	if (debug_level > 2)
		pr_info("kflow_di: fd 0x%x job %u: %u stripe(s), tmnr %d refs %u\n", job->fd,
			job->id, n, tmnr, refs.cnt);
	return 0;
}

static void di_work(struct work_struct *w)
{
	struct di_group *grp;
	unsigned long flags;
	unsigned int n;
	int i;

	for (;;) {
		spin_lock_irqsave(&g.lock, flags);
		grp = list_first_entry_or_null(&g.groups, struct di_group, node);
		if (grp)
			list_del(&grp->node);
		spin_unlock_irqrestore(&g.lock, flags);
		if (!grp)
			return;
		VOS_INIT_LIST_HEAD(&grp->list.job_list);
		VOS_INIT_LIST_HEAD(&grp->list.drv_job_list);
		grp->list.callback = di_list_cb;
		grp->list.job_num = 0;
		for (i = 0; i < grp->nreq; i++) {
			struct di_req *req = &grp->req[i];
			unsigned int k;

			if (req_build(req)) {
				req->ncfg = 0;
				continue;
			}
			for (k = 0; k < req->ncfg; k++)
				vos_list_add_tail(&req->cfg[k].config_list, &grp->list.job_list);
			grp->list.job_num += req->ncfg;
		}
		/* the failed ones first: the built ones keep the group alive */
		for (i = 0, n = grp->list.job_num; i < grp->nreq; i++)
			if (!grp->req[i].ncfg)
				req_done(&grp->req[i], 0);	/* frees grp if none was built */
		if (n)
			kdrv_dei321_trigger(0, &grp->list);
	}
}

/* ---- em entity ---- */

static int di_putjob(void *param)
{
	struct video_entity_job_t *root = param, *j;
	struct di_group *grp;
	unsigned long flags;
	int n = 0, i;

	for (j = root; j; j = j->next_job) {
		if (!j->entity || !fd_valid(j->fd)) {
			kd_err("bad job fd 0x%x\n", j ? j->fd : 0);
			goto reject;
		}
		n++;
	}
	if (!n || !g.init)
		goto reject;
	if (atomic_add_return(n, &g.vg_jobs) > DI_MAX_VG_JOBS) {
		atomic_sub(n, &g.vg_jobs);
		kd_err("too many jobs queued (%d)\n", DI_MAX_VG_JOBS);
		goto reject;
	}
	grp = kzalloc(struct_size(grp, req, n), GFP_ATOMIC);
	if (!grp) {
		atomic_sub(n, &g.vg_jobs);
		goto reject;
	}
	grp->root = root;
	grp->nreq = n;
	atomic_set(&grp->pending, n);
	for (i = 0, j = root; j; j = j->next_job, i++) {
		grp->req[i].grp = grp;
		grp->req[i].job = j;
		grp->req[i].ch = fd_to_ch(j->fd);
		j->status = JOB_STATUS_ONGOING;
	}
	spin_lock_irqsave(&g.lock, flags);
	list_add_tail(&grp->node, &g.groups);
	g.cnt_put += n;
	spin_unlock_irqrestore(&g.lock, flags);
	queue_work(g.wq, &g.work);
	return 0;

reject:
	spin_lock_irqsave(&g.lock, flags);
	g.cnt_reject++;
	spin_unlock_irqrestore(&g.lock, flags);
	return -1;
}

/* drop the channel's references once its jobs are through (the vendor's flush) */
static int di_stop(unsigned int fd)
{
	struct di_ch *c;
	unsigned long flags;
	void *drop[2];
	int ndrop = 0;

	if (!g.init || !fd_valid(fd))
		return -1;
	spin_lock_irqsave(&g.lock, flags);
	c = g.ch[fd_to_ch(fd)];
	if (c) {
		if (c->inflight)
			c->stopping = true;
		else
			ndrop = refs_take(c, drop);
	}
	spin_unlock_irqrestore(&g.lock, flags);
	handles_free(drop, ndrop);
	return 0;
}

static struct video_entity_ops_t di_ops = {
	.putjob = di_putjob,
	.stop = di_stop,
};

static struct video_entity_t di_entity;

/* ---- module init / uninit (also DI_IOC_SET_INIT / DI_IOC_SET_UNINIT) ---- */

int di_module_init(di_die_init_info_t *info)
{
	int ret = 0, n;

	mutex_lock(&init_lock);
	if (g.init)
		goto out;
	if (info && info->st_size != sizeof(*info)) {
		kd_err("st_size %u, expected %zu\n", info->st_size, sizeof(*info));
		ret = -1;
		goto out;
	}
	if (info) {
		max_chip_num = info->chip_num;
		max_eng_num = info->eng_num;
		max_minor_num = info->minor_num;
		max_total_cam_ch = info->act_ch_num;
	}
	n = 1;		/* one DEI321 */
	if (max_chip_num > n) {
		kd_err("max_chip_num %d > %d chips, using %d\n", max_chip_num, n, n);
		max_chip_num = n;
	}
	if (max_eng_num > n) {
		kd_err("max_eng_num %d > %d engines, using %d\n", max_eng_num, n, n);
		max_eng_num = n;
	}
	if (max_chip_num <= 0 || max_eng_num <= 0 || max_minor_num <= 0 ||
	    max_minor_num > EM_MAX_MINORS) {
		kd_err("no channels (chip %d eng %d minor %d)\n", max_chip_num, max_eng_num,
		       max_minor_num);
		ret = -1;
		goto out;
	}
	g.chips = max_chip_num;
	g.engs = max_eng_num;
	g.minors = max_minor_num;
	g.total = g.chips * g.engs * g.minors;
	g.ch = kcalloc(g.total, sizeof(*g.ch), GFP_KERNEL);
	if (!g.ch) {
		ret = -ENOMEM;
		goto out;
	}
	g.bufs_used = 0;
	memset(&di_entity, 0, sizeof(di_entity));	/* em wants it zeroed */
	di_entity.type = TYPE_DI;
	strscpy(di_entity.name, "kflow_di", sizeof(di_entity.name));
	di_entity.ops = &di_ops;
	di_entity.chips = g.chips;
	di_entity.engines = g.engs;
	di_entity.minors = g.minors;
	g.init = true;
	ret = video_entity_register(&di_entity);
	if (ret < 0) {
		kd_err("video_entity_register: %d\n", ret);
		g.init = false;
		kfree(g.ch);
		g.ch = NULL;
		ret = -EINVAL;
	}
out:
	mutex_unlock(&init_lock);
	return ret;
}
EXPORT_SYMBOL(di_module_init);

int di_module_uninit(void)
{
	unsigned long flags;
	unsigned int i;

	mutex_lock(&init_lock);
	if (!g.init)
		goto out;
	video_entity_deregister(&di_entity);
	flush_workqueue(g.wq);
	/* wait for the engine's callbacks (dei321_drv fails a list after 1 s) */
	for (i = 0; i < 300 && atomic_read(&g.vg_jobs); i++)
		msleep(10);
	if (atomic_read(&g.vg_jobs))
		kd_err("%d jobs still with the engine\n", atomic_read(&g.vg_jobs));
	spin_lock_irqsave(&g.lock, flags);
	g.init = false;
	spin_unlock_irqrestore(&g.lock, flags);
	for (i = 0; i < g.total; i++) {
		struct di_ch *c = g.ch[i];
		void *drop[2];

		if (!c)
			continue;
		handles_free(drop, refs_take(c, drop));
		if (c->buf_va)
			dma_free_coherent(&dma_pdev->dev, c->buf_size, c->buf_va, c->buf_pa);
		kfree(c);
	}
	kfree(g.ch);
	g.ch = NULL;
out:
	mutex_unlock(&init_lock);
	return 0;
}
EXPORT_SYMBOL(di_module_uninit);

/* ---- parameters (ioctls; di_module_set/get take kernel pointers) ---- */

static int di_get(unsigned int cmd, void *arg)
{
	struct di_ch *c;
	unsigned long flags;
	int ret = 0;

	if (cmd == DI_IOC_GET_HW_SPEC_INFO) {
		di_hw_info(arg);
		return 0;
	}
	spin_lock_irqsave(&g.lock, flags);
	c = ch_get(*(int32_t *)arg, GFP_ATOMIC);
	if (!c) {
		ret = -EINVAL;
	} else if (cmd == DI_IOC_GET_GMM_ENABLE) {
		((fd_di_en_info_t *)arg)->enable = c->iq.gmm_en;
	} else if (cmd == DI_IOC_GET_GMM_INFO) {
		((fd_di_gmm_param_t *)arg)->param = c->iq.gmm;
	} else if (cmd == DI_IOC_GET_TMNR_ENABLE) {
		((fd_di_en_info_t *)arg)->enable = c->iq.tmnr_en;
	} else if (cmd == DI_IOC_GET_TMNR_INFO) {
		((fd_di_tmnr_param_t *)arg)->param = c->iq.tmnr;
	} else if (cmd == DI_IOC_GET_DIE_INFO) {
		((fd_di_die_param_t *)arg)->param = c->iq.die;
	} else {
		ret = -ENOTTY;
	}
	spin_unlock_irqrestore(&g.lock, flags);
	return ret;
}

static int di_set(unsigned int cmd, void *arg)
{
	struct di_ch *c;
	unsigned long flags;
	int ret = 0;

	spin_lock_irqsave(&g.lock, flags);
	c = ch_get(*(int32_t *)arg, GFP_ATOMIC);
	if (!c) {
		ret = -EINVAL;
	} else if (cmd == DI_IOC_SET_GMM_ENABLE) {
		c->iq.gmm_en = ((fd_di_en_info_t *)arg)->enable;
	} else if (cmd == DI_IOC_SET_GMM_INFO) {
		c->iq.gmm = ((fd_di_gmm_param_t *)arg)->param;
	} else if (cmd == DI_IOC_SET_TMNR_ENABLE) {
		c->iq.tmnr_en = ((fd_di_en_info_t *)arg)->enable;
	} else if (cmd == DI_IOC_SET_TMNR_INFO) {
		c->iq.tmnr = ((fd_di_tmnr_param_t *)arg)->param;
	} else if (cmd == DI_IOC_SET_DIE_INFO) {
		c->iq.die = ((fd_di_die_param_t *)arg)->param;
	} else {
		ret = -ENOTTY;
	}
	spin_unlock_irqrestore(&g.lock, flags);
	return ret;
}

int di_module_set(unsigned int cmd, unsigned long arg)
{
	if (cmd == DI_IOC_SET_INIT)
		return di_module_init((di_die_init_info_t *)arg);
	if (cmd == DI_IOC_SET_UNINIT)
		return di_module_uninit();
	if (!(cmd & 0x40000000) || !arg) {
		kd_err("not a set command 0x%x\n", cmd);
		return -1;
	}
	/* as the vendor: an unknown command fails, a setter's own error does not */
	return di_set(cmd, (void *)arg) == -ENOTTY ? -1 : 0;
}
EXPORT_SYMBOL(di_module_set);

int di_module_get(unsigned int cmd, unsigned long arg)
{
	if (!(cmd & 0x80000000) || !arg) {
		kd_err("not a get command 0x%x\n", cmd);
		return -1;
	}
	if (cmd == DI_IOC_GET_HW_SPEC_INFO) {
		di_hw_info((di_hw_info_t *)arg);
		return 1;
	}
	return di_get(cmd, (void *)arg) == -ENOTTY ? -1 : 0;
}
EXPORT_SYMBOL(di_module_get);

/* ---- /dev/kflow_di ---- */

static long di_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	union {
		di_die_init_info_t init;
		fd_di_en_info_t en;
		fd_di_gmm_param_t gmm;
		fd_di_tmnr_param_t tmnr;
		fd_di_die_param_t die;
		di_hw_info_t hw;
	} u;
	void __user *up = (void __user *)arg;
	size_t sz;
	int ret;

	switch (cmd) {
	case DI_IOC_SET_INIT:
		if (copy_from_user(&u.init, up, sizeof(u.init)))
			return -EFAULT;
		return di_module_init(&u.init) < 0 ? -EINVAL : 0;
	case DI_IOC_SET_UNINIT:
		return di_module_uninit();
	case DI_IOC_GET_HW_SPEC_INFO:
		if (copy_from_user(&u.hw, up, sizeof(u.hw)))
			return -EINVAL;
		di_hw_info(&u.hw);
		return copy_to_user(up, &u.hw, sizeof(u.hw)) ? -EINVAL : 0;
	case DI_IOC_GET_GMM_ENABLE:
	case DI_IOC_SET_GMM_ENABLE:
	case DI_IOC_GET_TMNR_ENABLE:
	case DI_IOC_SET_TMNR_ENABLE:
		sz = sizeof(u.en);
		break;
	case DI_IOC_GET_GMM_INFO:
	case DI_IOC_SET_GMM_INFO:
		sz = sizeof(u.gmm);
		break;
	case DI_IOC_GET_TMNR_INFO:
	case DI_IOC_SET_TMNR_INFO:
		sz = sizeof(u.tmnr);
		break;
	case DI_IOC_GET_DIE_INFO:
	case DI_IOC_SET_DIE_INFO:
		sz = sizeof(u.die);
		break;
	default:
		kd_err("unknown ioctl 0x%x\n", cmd);
		return -EINVAL;
	}
	if (copy_from_user(&u, up, sz))
		return -EFAULT;
	if (_IOC_DIR(cmd) & _IOC_READ) {
		ret = di_get(cmd, &u);
		if (ret)
			return -EINVAL;
		return copy_to_user(up, &u, sz) ? -EFAULT : 0;
	}
	return di_set(cmd, &u) ? -EINVAL : 0;
}

static const struct file_operations di_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = di_ioctl,
	.compat_ioctl = di_ioctl,
};

static struct miscdevice di_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "kflow_di",
	.fops = &di_fops,
};

/* ---- /proc/videograph/di: ver, dump_info, hw_info, dbg_level ---- */

static int di_info_show(struct seq_file *m, void *v)
{
	unsigned long flags;
	unsigned int i;

	spin_lock_irqsave(&g.lock, flags);
	seq_printf(m, "kflow_di %s init %d chip %u eng %u minor %u max_h_size %d max_total_cam_ch %d\n",
		   KFLOW_DI_VERSION, g.init, g.chips, g.engs, g.minors, max_h_size,
		   max_total_cam_ch);
	seq_printf(m, "jobs: put %lu done %lu fail %lu rejected %lu queued %d\n", g.cnt_put,
		   g.cnt_done, g.cnt_fail, g.cnt_reject, atomic_read(&g.vg_jobs));
	if (g.init) {
		seq_puts(m, " ch gmm tmnr dif bufs refs inflight\n");
		for (i = 0; i < g.total; i++) {
			struct di_ch *c = g.ch[i];

			if (c)
				seq_printf(m, "%3u %3d %4d %3d %4s %4u %8u\n", i, c->iq.gmm_en,
					   c->iq.tmnr_en, c->iq.dif_en, c->buf_va ? "yes" : "no",
					   c->refs.cnt, c->inflight);
		}
	}
	spin_unlock_irqrestore(&g.lock, flags);
	return 0;
}

static int di_version_show(struct seq_file *m, void *v)
{
	seq_printf(m, "kflow_di %s (open)\n", KFLOW_DI_VERSION);
	return 0;
}

/* the limits of each destination type, as DI_IOC_GET_HW_SPEC_INFO gives them */
static int di_hwinfo_show(struct seq_file *m, void *v)
{
	static const unsigned int fmt[] = { 0x20, 0x21, 0x22, 0x10, 0x11, 0x12 };
	di_hw_info_t h;
	unsigned int i;

	seq_puts(m, " dst  src min..max align(bg_w bg_h x y w h)  dst min..max align\n");
	for (i = 0; i < ARRAY_SIZE(fmt); i++) {
		memset(&h, 0, sizeof(h));
		h.feature = DI_FEATURE_INTER;
		h.src_fmt = 0x20;
		h.dst_fmt = fmt[i];
		di_hw_info(&h);
		seq_printf(m, "0x%02x  %ux%u..%ux%u %u %u %u %u %u %u  %ux%u..%ux%u %u %u %u %u %u %u\n",
			   fmt[i], h.src.min_w, h.src.min_h, h.src.max_w, h.src.max_h, h.src.bg_w,
			   h.src.bg_h, h.src.x, h.src.y, h.src.w, h.src.h, h.dst.min_w, h.dst.min_h,
			   h.dst.max_w, h.dst.max_h, h.dst.bg_w, h.dst.bg_h, h.dst.x, h.dst.y,
			   h.dst.w, h.dst.h);
	}
	return 0;
}

static int di_dbg_show(struct seq_file *m, void *v)
{
	seq_printf(m, "debug_level = %d (0~8; 3: a line per job)\n", debug_level);
	return 0;
}

static ssize_t di_dbg_write(struct file *f, const char __user *buf, size_t len, loff_t *off)
{
	char s[16] = "";
	int v;

	if (copy_from_user(s, buf, min(len, sizeof(s) - 1)))
		return -EFAULT;
	if (kstrtoint(strim(s), 0, &v))
		return -EINVAL;
	debug_level = v;
	return len;
}

static int di_proc_open(struct inode *inode, struct file *file)
{
	return single_open(file, PDE_DATA(inode), NULL);
}

static const struct proc_ops di_proc_ops = {
	.proc_open = di_proc_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops di_dbg_ops = {
	.proc_open = di_proc_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
	.proc_write = di_dbg_write,
};

static int __init kflow_di_init(void)
{
	struct platform_device_info pi = {
		.name = "kflow_di",
		.id = PLATFORM_DEVID_NONE,
		.dma_mask = DMA_BIT_MASK(32),
	};
	int ret;

	pr_info("kflow_di Version: %s (open)\n", KFLOW_DI_VERSION);
	spin_lock_init(&g.lock);
	INIT_LIST_HEAD(&g.groups);
	INIT_WORK(&g.work, di_work);
	g.wq = alloc_ordered_workqueue("kflow_di", WQ_HIGHPRI);
	if (!g.wq)
		return -ENOMEM;
	dma_pdev = platform_device_register_full(&pi);
	if (IS_ERR(dma_pdev)) {
		ret = PTR_ERR(dma_pdev);
		goto err_wq;
	}
	ret = misc_register(&di_misc);
	if (ret)
		goto err_pdev;
	/* under open_log's /proc/videograph, as the vendor's */
	proc_root = proc_mkdir("videograph/di", NULL);
	if (proc_root) {
		proc_create_data("dump_info", 0444, proc_root, &di_proc_ops, di_info_show);
		proc_create_data("ver", 0444, proc_root, &di_proc_ops, di_version_show);
		proc_create_data("hw_info", 0444, proc_root, &di_proc_ops, di_hwinfo_show);
		proc_create_data("dbg_level", 0644, proc_root, &di_dbg_ops, di_dbg_show);
	} else {
		kd_err("no /proc/videograph/di (open_log not loaded?)\n");
	}
	if (mod_init) {
		ret = di_module_init(NULL);
		if (ret < 0) {
			kd_err("di_module_init failed\n");
			goto err_misc;
		}
	}
	return 0;

err_misc:
	proc_remove(proc_root);
	misc_deregister(&di_misc);
err_pdev:
	platform_device_unregister(dma_pdev);
err_wq:
	destroy_workqueue(g.wq);
	return ret < 0 ? ret : -EINVAL;
}

static void __exit kflow_di_exit(void)
{
	proc_remove(proc_root);
	misc_deregister(&di_misc);
	di_module_uninit();
	destroy_workqueue(g.wq);
	platform_device_unregister(dma_pdev);
}

module_init(kflow_di_init);
module_exit(kflow_di_exit);

MODULE_DESCRIPTION("NA51068 deinterlace flow (open kflow_di)");
MODULE_AUTHOR("OpenIPC");
MODULE_LICENSE("GPL");
MODULE_VERSION(KFLOW_DI_VERSION);
