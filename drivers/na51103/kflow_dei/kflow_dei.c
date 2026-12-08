// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_dei: the HDAL deinterlace flow (vendor kflow_videoprocess/dei/
 * kflow_dei.ko v2.0.5). It registers the em entity "kflow_dei" (TYPE_DI),
 * turns each em job -- capture fields in, a deinterlaced frame out -- into
 * one engine job per 960-pixel stripe for open_kdrv_dei, completes the em
 * jobs when the engine is done, and keeps the per-channel IQ parameters
 * (GMM, TMNR, DIE) that user space sets through /dev/kflow_dei, with the
 * engine's per-channel state buffers and, for TMNR, the previous source
 * frames as references (reserved through em).
 *
 * em calls putjob with its locks held: the chain is only checked there and
 * queued for an ordered work queue, which parses the properties, allocates
 * buffers if needed and hands the heads to kdrv_dei. kdrv_dei's callback
 * (its IRQ thread or watchdog) sets the job status and, once every job of
 * the chain is done, calls the root job's callback.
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
#include <nvt_abi.h>
#include "dei_flow_logic.h"
#include <nvt_compat.h>

/* the vendor's numbers carry a pointer's size (the 64-bit App issues 0x..08..) */
NVT_ABI_VALUE(DI_IOC_GET_GMM_ENABLE, 0xc0047864, 0xc0087864);
NVT_ABI_VALUE(DI_IOC_SET_DIE_INFO, 0x40047868, 0x40087868);
NVT_ABI_VALUE(DI_IOC_SET_INIT, 0x400478d9, 0x400878d9);
NVT_ABI_VALUE(DI_IOC_GET_HW_SPEC_INFO, 0xc02c78db, 0xc02c78db);

#define KFLOW_DEI_VERSION	"2.0.5.000"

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
static short max_ctl_job_num = 12;
module_param(max_ctl_job_num, short, 0444);
MODULE_PARM_DESC(max_ctl_job_num, "max ctl job num");
static short max_vg_job_num = 100;
module_param(max_vg_job_num, short, 0444);
MODULE_PARM_DESC(max_vg_job_num, "max vg job num");

#define kd_err(fmt, ...)	pr_err("kflow_dei: %s: " fmt, __func__, ##__VA_ARGS__)

/* one channel (fd): parameters, state buffers, TMNR references */
struct dei_ch {
	struct dei_iq iq;
	struct dei_ch_bufs bufs;
	void *buf_va;
	dma_addr_t buf_pa;
	size_t buf_size;
	bool buf_failed;
	struct dei_refs refs;
	void *ref_handle[2];
	unsigned int ref_key;
	unsigned int inflight;		/* engine jobs not completed */
	bool stopping;			/* em stop: drop the references when idle */
};

struct dei_group;

/* one em job */
struct dei_req {
	struct dei_group *grp;
	struct video_entity_job_t *job;
	unsigned int ch;
	struct dei_drv_job_head head;
	struct dei_drv_job jobs[DEI_MAX_STRIPES];
	void *release[3];		/* reference handles to free when done */
	int nrelease;
	bool counted;			/* counted in ch->inflight */
};

/* one em chain (the root and its next_job list) */
struct dei_group {
	struct list_head node;
	struct video_entity_job_t *root;
	atomic_t pending;
	int nreq;
	struct dei_req req[];
};

static struct {
	bool init;
	unsigned int chips, engs, minors, total;
	struct dei_ch **ch;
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
static struct dei_ch *ch_get(unsigned int fd, gfp_t gfp)
{
	unsigned int i;
	struct dei_ch *c;

	if (!g.init || !fd_in_range(fd))
		return NULL;
	i = fd_to_ch(fd);
	if (g.ch[i])
		return g.ch[i];
	c = kzalloc(sizeof(*c), gfp);
	if (!c)
		return NULL;
	dei_iq_default(&c->iq);
	g.ch[i] = c;
	return c;
}

/* engine state buffers for a channel, max_total_cam_ch channels at most; worker */
static void ch_alloc_bufs(struct dei_ch *c)
{
	unsigned int stripes = dei_stripes(max_h_size > 0 ? max_h_size : DEI_STRIPE_W);
	size_t per = DEI_VAR_BUF_SIZE + DEI_MOTION_BUF_SIZE + DEI_PMMB_BUF_SIZE +
		     DEI_GMM_BUF_SIZE;
	unsigned long flags;
	dma_addr_t pa;
	void *va;

	if (c->buf_va || c->buf_failed)
		return;
	stripes = clamp(stripes, 1u, (unsigned int)DEI_MAX_STRIPES);
	spin_lock_irqsave(&g.lock, flags);
	if (g.bufs_used >= (unsigned int)max(max_total_cam_ch, (short)0)) {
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
	c->bufs.var = pa + DEI_GMM_BUF_SIZE * stripes;
	c->bufs.motion = c->bufs.var + DEI_VAR_BUF_SIZE * stripes;
	c->bufs.pmmb = c->bufs.motion + DEI_MOTION_BUF_SIZE * stripes;
	spin_unlock_irqrestore(&g.lock, flags);
}

/* take the channel's reference handles (at most 2) for freeing; lock held */
static int refs_take(struct dei_ch *c, void **out)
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

static void group_free(struct dei_group *grp)
{
	atomic_sub(grp->nreq, &g.vg_jobs);
	kfree(grp);
}

static void req_done(struct dei_req *req, int ok)
{
	struct dei_group *grp = req->grp;
	struct video_entity_job_t *root = grp->root;
	struct dei_ch *c;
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

static void dei_head_cb(struct dei_drv_job_head *head)
{
	req_done(head->priv, head->status == DEI_DRV_STS_DONE);
}

/* ---- the worker: em job -> engine jobs ---- */

static int req_build(struct dei_req *req)
{
	struct video_entity_job_t *job = req->job;
	struct dei_job_bufs b = { 0 };
	struct dei_vg_param p;
	struct dei_refs refs;
	struct dei_ch_bufs cb;
	struct dei_iq iq;
	struct dei_ch *c;
	unsigned long flags;
	unsigned int i, n, key;
	void *h = NULL;
	int ret, tmnr;

	ret = dei_parse_props(&job->in_prop, &p);
	if (!ret)
		ret = dei_check_param(&p);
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
		const char *why = dei_bufs_check(&p, &b, job->in_buf.buf[0].size, dsz);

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
	tmnr = dei_tmnr_on(READ_ONCE(c->iq.tmnr_en), p.func);
	if (tmnr || READ_ONCE(c->iq.gmm_en) || READ_ONCE(c->iq.die.pmmb_en))
		ch_alloc_bufs(c);

	spin_lock_irqsave(&g.lock, flags);
	iq = c->iq;
	cb = c->bufs;
	key = p.src.w | (p.src.h << 14) | ((unsigned int)dei_src_type(p.src_fmt, p.interlace) << 28);
	if (!tmnr || key != c->ref_key)	/* TMNR off or a new picture size */
		req->nrelease += refs_take(c, req->release + req->nrelease);
	c->ref_key = key;
	refs = c->refs;
	c->inflight++;
	req->counted = true;
	spin_unlock_irqrestore(&g.lock, flags);

	n = dei_stripes(p.src.w);
	for (i = 0; i < n; i++)
		dei_build_cfg(&req->jobs[i].cfg, &p, &b, &iq, &cb, &refs, i);

	/* this source becomes the next job's reference (em_putjob jobs only) */
	if (tmnr && cb.var && (job->internal_flags & FLAGS_PUTJOB)) {
		h = video_reserve_buffer(job, 0);
		spin_lock_irqsave(&g.lock, flags);
		if (h) {
			if (c->ref_handle[1] && req->nrelease < ARRAY_SIZE(req->release))
				req->release[req->nrelease++] = c->ref_handle[1];
			c->ref_handle[1] = c->ref_handle[0];
			c->refs.addr[1][0] = c->refs.addr[0][0];
			c->refs.addr[1][1] = c->refs.addr[0][1];
			c->ref_handle[0] = h;
			c->refs.addr[0][0] = req->jobs[0].cfg.src.addr[0];
			c->refs.addr[0][1] = req->jobs[0].cfg.src.addr[1];
			c->refs.cnt = c->refs.cnt < 2 ? c->refs.cnt + 1 : 2;
		}
		spin_unlock_irqrestore(&g.lock, flags);
	}

	req->head.chip = EM_FD_CHIP(job->fd);
	req->head.eng = EM_FD_ENGINE(job->fd);
	req->head.job_num = n;
	INIT_LIST_HEAD(&req->head.job_list);
	for (i = 0; i < n; i++) {
		req->jobs[i].priv = req;
		list_add_tail(&req->jobs[i].list, &req->head.job_list);
	}
	req->head.callback = dei_head_cb;
	req->head.priv = req;
	return 0;
}

static void dei_work(struct work_struct *w)
{
	struct dei_group *grp;
	unsigned long flags;
	int i;

	for (;;) {
		spin_lock_irqsave(&g.lock, flags);
		grp = list_first_entry_or_null(&g.groups, struct dei_group, node);
		if (grp)
			list_del(&grp->node);
		spin_unlock_irqrestore(&g.lock, flags);
		if (!grp)
			return;
		for (i = 0; i < grp->nreq; i++) {
			struct dei_req *req = &grp->req[i];

			if (req_build(req)) {
				req_done(req, 0);
				continue;
			}
			/* on refusal kdrv_dei has called dei_head_cb already */
			dei_drv_ctl_put_job(&req->head);
		}
	}
}

/* ---- em entity ---- */

static int dei_putjob(void *param)
{
	struct video_entity_job_t *root = param, *j;
	struct dei_group *grp;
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
	if (atomic_add_return(n, &g.vg_jobs) > max(max_vg_job_num, (short)1)) {
		atomic_sub(n, &g.vg_jobs);
		kd_err("too many jobs queued (max_vg_job_num %d)\n", max_vg_job_num);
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
static int dei_stop(unsigned int fd)
{
	struct dei_ch *c;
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

static struct video_entity_ops_t dei_ops = {
	.putjob = dei_putjob,
	.stop = dei_stop,
};

static struct video_entity_t dei_entity;

/* ---- module init / uninit (also DI_IOC_SET_INIT / DI_IOC_SET_UNINIT) ---- */

int dei_module_init(di_die_init_info_t *info)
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
	n = dei_drv_eng_get_chip_num();
	if (max_chip_num > n) {
		kd_err("max_chip_num %d > %d chips, using %d\n", max_chip_num, n, n);
		max_chip_num = n;
	}
	n = dei_drv_eng_get_eng_num();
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
	memset(&dei_entity, 0, sizeof(dei_entity));	/* em wants it zeroed */
	dei_entity.type = TYPE_DI;
	strscpy(dei_entity.name, "kflow_dei", sizeof(dei_entity.name));
	dei_entity.ops = &dei_ops;
	dei_entity.chips = g.chips;
	dei_entity.engines = g.engs;
	dei_entity.minors = g.minors;
	g.init = true;
	ret = video_entity_register(&dei_entity);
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
EXPORT_SYMBOL(dei_module_init);

int dei_module_uninit(void)
{
	unsigned long flags;
	unsigned int i;

	mutex_lock(&init_lock);
	if (!g.init)
		goto out;
	video_entity_deregister(&dei_entity);
	flush_workqueue(g.wq);
	/* wait for the engine's callbacks (kdrv_dei fails a list after 1 s) */
	for (i = 0; i < 300 && atomic_read(&g.vg_jobs); i++)
		msleep(10);
	if (atomic_read(&g.vg_jobs))
		kd_err("%d jobs still with the engine\n", atomic_read(&g.vg_jobs));
	spin_lock_irqsave(&g.lock, flags);
	g.init = false;
	spin_unlock_irqrestore(&g.lock, flags);
	for (i = 0; i < g.total; i++) {
		struct dei_ch *c = g.ch[i];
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
EXPORT_SYMBOL(dei_module_uninit);

/* ---- parameters (ioctls; dei_module_set/get take kernel pointers) ---- */

static int dei_get(unsigned int cmd, void *arg)
{
	struct dei_ch *c;
	unsigned long flags;
	int ret = 0;

	if (cmd == DI_IOC_GET_HW_SPEC_INFO) {
		dei_hw_info(arg);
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

static int dei_set(unsigned int cmd, void *arg)
{
	struct dei_ch *c;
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

int dei_module_set(unsigned int cmd, unsigned long arg)
{
	if (cmd == DI_IOC_SET_INIT)
		return dei_module_init((di_die_init_info_t *)arg);
	if (cmd == DI_IOC_SET_UNINIT)
		return dei_module_uninit();
	if (!(cmd & 0x40000000) || !arg) {
		kd_err("not a set command 0x%x\n", cmd);
		return -1;
	}
	/* as the vendor: an unknown command fails, a setter's own error does not */
	return dei_set(cmd, (void *)arg) == -ENOTTY ? -1 : 0;
}
EXPORT_SYMBOL(dei_module_set);

int dei_module_get(unsigned int cmd, unsigned long arg)
{
	if (!(cmd & 0x80000000) || !arg) {
		kd_err("not a get command 0x%x\n", cmd);
		return -1;
	}
	if (cmd == DI_IOC_GET_HW_SPEC_INFO) {
		dei_hw_info((di_hw_info_t *)arg);
		return 1;
	}
	return dei_get(cmd, (void *)arg) == -ENOTTY ? -1 : 0;
}
EXPORT_SYMBOL(dei_module_get);

/* ---- /dev/kflow_dei ---- */

static long dei_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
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
		return dei_module_init(&u.init) < 0 ? -EINVAL : 0;
	case DI_IOC_SET_UNINIT:
		return dei_module_uninit();
	case DI_IOC_GET_HW_SPEC_INFO:
		if (copy_from_user(&u.hw, up, sizeof(u.hw)))
			return -EINVAL;
		dei_hw_info(&u.hw);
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
		ret = dei_get(cmd, &u);
		if (ret)
			return -EINVAL;
		return copy_to_user(up, &u, sz) ? -EFAULT : 0;
	}
	return dei_set(cmd, &u) ? -EINVAL : 0;
}

#if NVT_HAVE_COMPAT
/*
 * AArch32 callers: the 'x' numbers encode a 4-byte pointer there, 8 here;
 * the structures behind them are laid out alike (SET_UNINIT and
 * GET_HW_SPEC_INFO are the same numbers in both widths).
 */
static long dei_compat_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	if (_IOC_TYPE(cmd) == DI_IOC_MAGIC && _IOC_SIZE(cmd) == sizeof(compat_uptr_t))
		cmd = (cmd & ~(_IOC_SIZEMASK << _IOC_SIZESHIFT)) |
		      (sizeof(void *) << _IOC_SIZESHIFT);
	return dei_ioctl(f, cmd, (unsigned long)compat_ptr(arg));
}
static_assert(DI_IOC_SET_INIT == 0x400878d9);
#endif

static const struct file_operations dei_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = dei_ioctl,
	NVT_COMPAT_IOCTL(dei_compat_ioctl)
};

static struct miscdevice dei_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "kflow_dei",
	.fops = &dei_fops,
};

/* ---- /proc/kflow_dei/{info,version} ---- */

static int dei_info_show(struct seq_file *m, void *v)
{
	unsigned long flags;
	unsigned int i;

	spin_lock_irqsave(&g.lock, flags);
	seq_printf(m, "kflow_dei %s init %d chip %u eng %u minor %u max_h_size %d max_total_cam_ch %d\n",
		   KFLOW_DEI_VERSION, g.init, g.chips, g.engs, g.minors, max_h_size,
		   max_total_cam_ch);
	seq_printf(m, "jobs: put %lu done %lu fail %lu rejected %lu queued %d\n", g.cnt_put,
		   g.cnt_done, g.cnt_fail, g.cnt_reject, atomic_read(&g.vg_jobs));
	if (g.init) {
		seq_puts(m, " ch gmm tmnr dif bufs refs inflight\n");
		for (i = 0; i < g.total; i++) {
			struct dei_ch *c = g.ch[i];

			if (c)
				seq_printf(m, "%3u %3d %4d %3d %4s %4u %8u\n", i, c->iq.gmm_en,
					   c->iq.tmnr_en, c->iq.dif_en, c->buf_va ? "yes" : "no",
					   c->refs.cnt, c->inflight);
		}
	}
	spin_unlock_irqrestore(&g.lock, flags);
	return 0;
}

static int dei_version_show(struct seq_file *m, void *v)
{
	seq_printf(m, "kflow_dei %s (open)\n", KFLOW_DEI_VERSION);
	return 0;
}

static int dei_proc_open(struct inode *inode, struct file *file)
{
	return single_open(file, PDE_DATA(inode), NULL);
}

static const struct proc_ops dei_proc_ops = {
	.proc_open = dei_proc_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int __init kflow_dei_init(void)
{
	struct platform_device_info pi = {
		.name = "kflow_dei",
		.id = PLATFORM_DEVID_NONE,
		.dma_mask = DMA_BIT_MASK(32),
	};
	int ret;

	pr_info("kflow_dei %s (open)\n", KFLOW_DEI_VERSION);
	spin_lock_init(&g.lock);
	INIT_LIST_HEAD(&g.groups);
	INIT_WORK(&g.work, dei_work);
	g.wq = alloc_ordered_workqueue("kflow_dei", WQ_HIGHPRI);
	if (!g.wq)
		return -ENOMEM;
	dma_pdev = platform_device_register_full(&pi);
	if (IS_ERR(dma_pdev)) {
		ret = PTR_ERR(dma_pdev);
		goto err_wq;
	}
	ret = misc_register(&dei_misc);
	if (ret)
		goto err_pdev;
	proc_root = proc_mkdir("kflow_dei", NULL);
	if (proc_root) {
		proc_create_data("info", 0444, proc_root, &dei_proc_ops, dei_info_show);
		proc_create_data("version", 0444, proc_root, &dei_proc_ops, dei_version_show);
	}
	if (mod_init) {
		ret = dei_module_init(NULL);
		if (ret < 0) {
			kd_err("dei_module_init failed\n");
			goto err_misc;
		}
	}
	return 0;

err_misc:
	proc_remove(proc_root);
	misc_deregister(&dei_misc);
err_pdev:
	platform_device_unregister(dma_pdev);
err_wq:
	destroy_workqueue(g.wq);
	return ret < 0 ? ret : -EINVAL;
}

static void __exit kflow_dei_exit(void)
{
	proc_remove(proc_root);
	misc_deregister(&dei_misc);
	dei_module_uninit();
	destroy_workqueue(g.wq);
	platform_device_unregister(dma_pdev);
}

module_init(kflow_dei_init);
module_exit(kflow_dei_exit);

MODULE_DESCRIPTION("NA51103 deinterlace flow (open kflow_dei)");
MODULE_AUTHOR("OpenIPC");
MODULE_LICENSE("GPL");
MODULE_VERSION(KFLOW_DEI_VERSION);
