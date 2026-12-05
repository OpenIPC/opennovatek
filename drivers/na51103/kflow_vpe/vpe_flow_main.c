// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_vpe: the scaler entity of the HDAL video graph (em
 * TYPE_VPE, "kflow_vpe") and /dev/kflow_vpe (VPE_IOC_*).
 *
 * em hands it job chains (gs, or usr_proc's usr_trigger_vpe); each job's
 * properties (src_fmt, src_xy, src_dim, src_bg_dim, dst_*, vpe_feat,
 * flip_rot, yuv_range, sub_yuv...) and buffers become one open_kdrv_vpe
 * job, the chain one kdrv job group. When kdrv calls back, every job gets
 * its status and the root job's em callback runs. The per-fd settings of
 * /dev/kflow_vpe (sharpen, MRNR, UV swap, YUV range, palette, scaler
 * filters) go into the jobs; see README.md for what the hardware does
 * with them.
 */
#include <linux/atomic.h>
#include <linux/fs.h>
#include <linux/wait.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <linux/workqueue.h>
#include <nvt_abi.h>
#include <nvt_compat.h>
#include "vpe_flow_ctl.h"

/*
 * The user ABI: the sizes the vendor's handlers copy (kflow_vpe.ko of the
 * AArch32 boards, and of the NBD80N36RA-KL-V3 in AArch64) and the command
 * numbers, which encode a pointer.
 */
NVT_ABI_SIZE(fd_tmnr_param_t, 320, 320);
NVT_ABI_SIZE(fd_mrnr_param_t, 100, 100);
NVT_ABI_SIZE(fd_sharpen_param_t, 32, 32);
NVT_ABI_SIZE(sca_info_set_t, 0x94, 0x94);
NVT_ABI_SIZE(vpe_hw_info_t, 0x30, 0x30);
NVT_ABI_SIZE(mask_param_t, 20, 20);
NVT_ABI_SIZE(mask_win_t, 48, 48);
NVT_ABI_SIZE(mask_mosaic_block_t, 12, 12);
NVT_ABI_SIZE(fd_tmnr_map_idx_t, 12, 12);
NVT_ABI_SIZE(pat_img_info_t, 24, 32);
NVT_ABI_OFFSET(pat_img_info_t, buf_addr, 12, 16);
NVT_ABI_OFFSET(pat_img_info_t, width, 20, 28);
NVT_ABI_SIZE(pat_img_sel_info_t, 28, 28);
NVT_ABI_SIZE(fd_tmnr_buf_info_t, 16, 24);
NVT_ABI_OFFSET(fd_tmnr_buf_info_t, pbuf_size, 12, 16);
NVT_ABI_SIZE(fd_sca_buf_info_t, 16, 24);
NVT_ABI_OFFSET(fd_sca_buf_info_t, pbuf_size, 12, 16);
NVT_ABI_SIZE(init_info_t, 24, 24);
NVT_ABI_VALUE(VPE_IOC_GET_HW_SPEC_INFO, 0xc03076db, 0xc03076db);
NVT_ABI_VALUE(VPE_IOC_SET_INIT_PARAM, 0x400476d9, 0x400876d9);
NVT_ABI_VALUE(VPE_IOC_GET_TMNR_MTN_BUF, 0xc004767e, 0xc008767e);
NVT_ABI_VALUE(VPE_IOC_SET_PATTERN_IMAGE, 0x400476cf, 0x400876cf);

#define VPE_FLOW_VERSION	"1.0.11.000-open"

static short max_vg_job_num = 100;
module_param(max_vg_job_num, short, 0444);
MODULE_PARM_DESC(max_vg_job_num, "max vg job num");
static short max_sub_job_grp_num = 2;
module_param(max_sub_job_grp_num, short, 0444);
MODULE_PARM_DESC(max_sub_job_grp_num, "max sub job grp num");
static short max_ctl_job_num = 12;
module_param(max_ctl_job_num, short, 0444);
MODULE_PARM_DESC(max_ctl_job_num, "max ctl job num");
static short max_chip_num = 1;
module_param(max_chip_num, short, 0444);
MODULE_PARM_DESC(max_chip_num, "chip number");
static short max_eng_num = 1;
module_param(max_eng_num, short, 0444);
MODULE_PARM_DESC(max_eng_num, "engine number");
static short max_minor_num = 1;
module_param(max_minor_num, short, 0444);
MODULE_PARM_DESC(max_minor_num, "minor number");
static short sw_bal_mode;
module_param(sw_bal_mode, short, 0444);
MODULE_PARM_DESC(sw_bal_mode, "sw_bal_mode");
static short max_total_cam_ch;
module_param(max_total_cam_ch, short, 0444);
MODULE_PARM_DESC(max_total_cam_ch, "maximum real allocated memory camera channel number");
static int mod_init = 1;
module_param(mod_init, int, 0444);
MODULE_PARM_DESC(mod_init, "module init");
/* NBD's load script passes it (an older module's); accepted and unused */
static short max_md_lv_num;
module_param(max_md_lv_num, short, 0444);
MODULE_PARM_DESC(max_md_lv_num, "accepted, unused (no motion detection)");

static int vpe_flow_dbg;
module_param_named(dbg, vpe_flow_dbg, int, 0644);
MODULE_PARM_DESC(dbg, "1: log every chain, 2: and each job's buffers and geometry");

#define vpe_err(fmt, ...)	pr_err("kflow_vpe: %s: " fmt, __func__, ##__VA_ARGS__)
#define vpe_dbg(fmt, ...) do { \
	if (vpe_flow_dbg) \
		pr_info("kflow_vpe: %s: " fmt, __func__, ##__VA_ARGS__); \
} while (0)

static DEFINE_SPINLOCK(vpe_ctx_lock);	/* the settings */
static struct vpe_flow_ctx vpe_ctx;
static bool vpe_inited;
static DEFINE_MUTEX(vpe_init_lock);

static unsigned int put_cnt, done_cnt, fail_cnt;
static atomic_t vpe_inflight = ATOMIC_INIT(0);	/* chains not yet completed */
static DECLARE_WAIT_QUEUE_HEAD(vpe_drain_wq);

/* one em job chain in flight */
struct vpe_req {
	struct vpe_drv_job_head head;
	struct work_struct fail_work;		/* failed before reaching kdrv */
	int n;
	struct video_entity_job_t **jobs;
	struct vpe_drv_job_cfg *cfg;
	void **free_h;		/* TMNR references to release when done */
};

static struct workqueue_struct *vpe_wq;

/* ---- settings ---- */

static int vpe_ctx_alloc(unsigned int chips, unsigned int engines, unsigned int minors)
{
	struct vpe_fd_state *fd, *old;
	unsigned long flags;
	unsigned int i, n;

	if (!chips || !engines || !minors || chips > 16 || engines > EM_MAX_ENGINES ||
	    minors > EM_MAX_MINORS)
		return -EINVAL;
	n = chips * engines * minors;
	fd = vzalloc(array_size(n, sizeof(*fd)));
	if (!fd)
		return -ENOMEM;
	for (i = 0; i < n; i++)
		vpe_fd_state_init(&fd[i]);
	spin_lock_irqsave(&vpe_ctx_lock, flags);
	old = vpe_ctx.fd;
	vpe_ctx.fd = fd;
	n = vpe_ctx.chips * vpe_ctx.engines * vpe_ctx.minors;
	vpe_ctx.chips = chips;
	vpe_ctx.engines = engines;
	vpe_ctx.minors = minors;
	spin_unlock_irqrestore(&vpe_ctx_lock, flags);
	for (i = 0; old && i < n; i++)
		if (old[i].ref_handle)
			video_free_buffer(old[i].ref_handle);
	vfree(old);
	return 0;
}

/* ---- em entity ---- */

static void vpe_req_free(struct vpe_req *r)
{
	kfree(r);
}

static void vpe_req_complete(struct vpe_req *r, bool all_fail)
{
	struct video_entity_job_t *root = r->jobs[0];
	int i;

	for (i = 0; i < r->n; i++)
		if (r->free_h[i])
			video_free_buffer(r->free_h[i]);
	for (i = 0; i < r->n; i++) {
		bool ok = !all_fail && r->cfg[i].sts == VPE_DRV_STS_DONE;

		r->jobs[i]->status = ok ? JOB_STATUS_FINISH : JOB_STATUS_FAIL;
		if (ok)
			done_cnt++;
		else
			fail_cnt++;
	}
	vpe_dbg("chain %p fd %#x: %d jobs %s\n", root, root->fd, r->n,
		all_fail ? "failed" : "done");
	vpe_req_free(r);
	if (root->callback)
		root->callback(root);
	if (atomic_dec_and_test(&vpe_inflight))
		wake_up(&vpe_drain_wq);
	module_put(THIS_MODULE);
}

static void vpe_drv_done(struct vpe_drv_job_head *head)
{
	vpe_req_complete(container_of(head, struct vpe_req, head), false);
}

static void vpe_fail_work(struct work_struct *w)
{
	vpe_req_complete(container_of(w, struct vpe_req, fail_work), true);
}

/*
 * A TMNR job: the motion buffer must fit its columns; its source becomes
 * the fd's next reference (kept with an em buffer reservation, the
 * previous one released when this job is done).
 */
static void vpe_tmnr_job(struct video_entity_job_t *j, struct vpe_drv_job_cfg *c, void **free_h)
{
	struct vpe_fd_state *st;
	unsigned long flags;
	void *h;
	int cols;

	c->tmnr.en = 0;
	cols = vpe_drv_ctl_chk_col(c);
	if (cols < 0)
		return;		/* kdrv refuses the job anyway */
	if (c->tmnr.mtn_size < vpe_tmnr_mtn_size(c->in.crop.h, cols)) {
		pr_warn_ratelimited("kflow_vpe: fd %#x: tmnr motion buffer %u < %u, tmnr off\n",
				    j->fd, c->tmnr.mtn_size, vpe_tmnr_mtn_size(c->in.crop.h, cols));
		return;
	}
	c->tmnr.en = 1;
	h = video_reserve_buffer(j, 0);
	spin_lock_irqsave(&vpe_ctx_lock, flags);
	st = vpe_ctx_fd(&vpe_ctx, j->fd);
	if (st && !h) {
		/*
		 * The source could not be kept: it is no reference for the next
		 * job (which filters without one). The current reference, which
		 * this job reads, goes when the job is done.
		 */
		*free_h = st->ref_handle;
		st->ref_handle = NULL;
		st->ref_pa = 0;
	} else if (st) {
		*free_h = st->ref_handle;
		st->ref_handle = h;
		st->ref_pa = c->in.y_addr;
		st->ref_ddr = c->in.ddr_id;
		st->ref_bg_w = c->in.bg.w;
		st->ref_bg_h = c->in.bg.h;
		st->ref_fmt = c->in.fmt;
	} else {
		*free_h = h;
	}
	spin_unlock_irqrestore(&vpe_ctx_lock, flags);
}

/* forget an fd's TMNR reference (TMNR off or released) */
static void vpe_tmnr_drop_ref(int fd)
{
	struct vpe_fd_state *st;
	unsigned long flags;
	void *h = NULL;

	spin_lock_irqsave(&vpe_ctx_lock, flags);
	st = vpe_ctx_fd(&vpe_ctx, fd);
	if (st) {
		h = st->ref_handle;
		st->ref_handle = NULL;
		st->ref_pa = 0;
	}
	spin_unlock_irqrestore(&vpe_ctx_lock, flags);
	if (h)
		video_free_buffer(h);
}

static int vpe_putjob(void *data)
{
	struct video_entity_job_t *root = data, *j;
	struct vpe_flow_job fj;
	struct vpe_req *r;
	unsigned long flags;
	char msg[96];
	int n = 0, i, ret = 0;

	for (j = root; j; j = j->next_job)
		n++;
	r = kzalloc(sizeof(*r) + n * (sizeof(*r->jobs) + sizeof(*r->cfg) + sizeof(void *)),
		    GFP_ATOMIC);
	if (!r)
		return -1;	/* em logs it; nothing to complete with */
	r->cfg = (struct vpe_drv_job_cfg *)(r + 1);
	r->jobs = (struct video_entity_job_t **)(r->cfg + n);
	r->free_h = (void **)(r->jobs + n);
	r->n = n;
	INIT_WORK(&r->fail_work, vpe_fail_work);
	put_cnt += n;
	/* the callback is this module's code: rmmod waits until it has run */
	__module_get(THIS_MODULE);
	atomic_inc(&vpe_inflight);

	i = 0;
	for (j = root; j; j = j->next_job, i++) {
		const struct video_buf_t *in1 = j->in_buf.buf[1].addr_pa ? &j->in_buf.buf[1] : NULL;
		struct vpe_fd_state *st;

		r->jobs[i] = j;
		if (ret)
			continue;
		if (EM_FD_TYPE(j->fd) != TYPE_VPE) {
			vpe_err("fd %#x: not a vpe fd\n", j->fd);
			ret = -1;
			continue;
		}
		if (vpe_flow_parse(j->in_prop.p, j->in_prop.max_p_num, &fj, msg, sizeof(msg))) {
			vpe_err("fd %#x job %u: %s\n", j->fd, j->id, msg);
			ret = -1;
			continue;
		}
		spin_lock_irqsave(&vpe_ctx_lock, flags);
		st = vpe_ctx_fd(&vpe_ctx, j->fd);
		ret = vpe_flow_build(&fj, &j->in_buf.buf[0], in1, &j->out_buf.buf[0], st,
				     &vpe_ctx.g, &r->cfg[i], msg, sizeof(msg));
		spin_unlock_irqrestore(&vpe_ctx_lock, flags);
		if (ret) {
			vpe_err("fd %#x job %u: %s\n", j->fd, j->id, msg);
			continue;
		}
		r->cfg[i].priv = j;
		if (vpe_flow_dbg >= 2) {
			const struct vpe_drv_job_cfg *c = &r->cfg[i];
			const struct vpe_drv_out_info *o = &c->out[0];

			pr_info("kflow_vpe: job fd %#x id %u: in %#x+%u fmt %d bg %ux%u crop %u,%u %ux%u -> out %#x+%u fmt %d bg %ux%u win %u,%u %ux%u rlt %u,%u %ux%u\n",
				j->fd, j->id, c->in.y_addr, j->in_buf.buf[0].size, c->in.fmt,
				c->in.bg.w, c->in.bg.h, c->in.crop.x, c->in.crop.y, c->in.crop.w,
				c->in.crop.h, o->y_addr, j->out_buf.buf[0].size, o->fmt, o->bg.w,
				o->bg.h, o->win.x, o->win.y, o->win.w, o->win.h, o->rlt.x, o->rlt.y,
				o->rlt.w, o->rlt.h);
		}
		if (r->cfg[i].tmnr.en)
			vpe_tmnr_job(j, &r->cfg[i], &r->free_h[i]);
	}
	if (!ret) {
		r->head.chip = 0;
		r->head.eng = 0;
		r->head.id = root->id;
		r->head.num = n;
		r->head.job = r->cfg;
		r->head.callback = vpe_drv_done;
		r->head.priv = r;
		vpe_drv_ctl_log(KFLOW_VPE, 0, n, 0, root->fd, root->id);
		switch (vpe_drv_ctl_put_job(&r->head)) {
		case VPE_DRV_STS_OK:
			return 0;
		case VPE_DRV_STS_QFULL:
			vpe_err("fd %#x: kdrv_vpe queue full, job dropped\n", root->fd);
			break;
		default:
			vpe_err("fd %#x: kdrv_vpe refused the jobs\n", root->fd);
			break;
		}
	}
	/* complete as failed, outside em's putjob lock */
	queue_work(vpe_wq, &r->fail_work);
	return 0;
}

static int vpe_stop(unsigned int fd)
{
	/* jobs already handed to kdrv_vpe complete on their own */
	vpe_dbg("fd %#x\n", fd);
	return 0;
}

static struct video_entity_ops_t vpe_entity_ops = {
	.putjob = vpe_putjob,
	.stop = vpe_stop,
};

static struct video_entity_t vpe_entity = {
	.type = TYPE_VPE,
	.name = "kflow_vpe",
	.ops = &vpe_entity_ops,
};

static bool vpe_entity_registered;

/* ---- module init / uninit (exported, and VPE_IOC_SET_INIT_PARAM) ---- */

int vpe_module_init(struct init_info *info)
{
	unsigned int chips = max_chip_num, engines = max_eng_num, minors = max_minor_num;
	int ret;

	if (info) {
		chips = info->chip_num;
		engines = info->eng_num;
		minors = info->minor_num;
	}
	mutex_lock(&vpe_init_lock);
	if (vpe_inited) {
		pr_info("kflow_vpe: already initialised\n");
		mutex_unlock(&vpe_init_lock);
		return 0;
	}
	ret = vpe_ctx_alloc(chips, engines, minors);
	if (ret) {
		vpe_err("bad sizes chip %u eng %u minor %u\n", chips, engines, minors);
		goto out;
	}
	memset(&vpe_entity, 0, sizeof(vpe_entity));
	vpe_entity.type = TYPE_VPE;
	strscpy(vpe_entity.name, "kflow_vpe", sizeof(vpe_entity.name));
	vpe_entity.chips = chips;
	vpe_entity.engines = engines;
	vpe_entity.minors = minors;
	vpe_entity.ops = &vpe_entity_ops;
	ret = video_entity_register(&vpe_entity);
	if (ret < 0) {
		vpe_err("video_entity_register: %d\n", ret);
		ret = -EINVAL;
		goto out;
	}
	vpe_entity_registered = true;
	vpe_inited = true;
	ret = 0;
out:
	mutex_unlock(&vpe_init_lock);
	return ret;
}
EXPORT_SYMBOL(vpe_module_init);

int vpe_module_uninit(void)
{
	mutex_lock(&vpe_init_lock);
	if (vpe_entity_registered) {
		video_entity_deregister(&vpe_entity);
		vpe_entity_registered = false;
	}
	vpe_inited = false;
	mutex_unlock(&vpe_init_lock);
	return 0;
}
EXPORT_SYMBOL(vpe_module_uninit);

/* commands on kernel memory (the vendor's exports; no module imports them) */
static int vpe_ctl_locked(unsigned int cmd, void *arg)
{
	unsigned long flags;
	int ret;

	spin_lock_irqsave(&vpe_ctx_lock, flags);
	ret = vpe_flow_ctl(&vpe_ctx, cmd, arg);
	spin_unlock_irqrestore(&vpe_ctx_lock, flags);
	return ret;
}

int vpe_module_get(unsigned int cmd, unsigned long arg)
{
	if (!arg || !VPE_IOC_IS_GET(cmd))
		return -1;
	return vpe_ctl_locked(cmd, (void *)arg) ? -1 : 0;
}
EXPORT_SYMBOL(vpe_module_get);

int vpe_module_set(unsigned int cmd, unsigned long arg)
{
	if (!arg || !VPE_IOC_IS_SET(cmd))
		return -1;
	if (vpe_ctl_locked(cmd, (void *)arg))
		return -1;
	if (cmd == VPE_IOC_SET_TMNR_REL_FD ||
	    (cmd == VPE_IOC_SET_TMNR_ENABLE && !((fd_en_info_t *)arg)->enable))
		vpe_tmnr_drop_ref(*(int *)arg);
	return 0;
}
EXPORT_SYMBOL(vpe_module_set);

/* ---- /dev/kflow_vpe ---- */

union vpe_ioc_buf {
	fd_tmnr_param_t tmnr;
	sca_info_set_t sca;
	fd_mrnr_param_t mrnr;
	vpe_hw_info_t hw;
	init_info_t init;
	u32 w[96];
};

/* a command (native number) on its structure already in the kernel */
static long vpe_ioc_do(unsigned int cmd, union vpe_ioc_buf *buf)
{
	long ret;

	if (cmd == VPE_IOC_SET_INIT_PARAM)
		return vpe_module_init(&buf->init) ? -EINVAL : 0;
	ret = vpe_ctl_locked(cmd, buf);
	if (!ret && (cmd == VPE_IOC_SET_TMNR_REL_FD ||
		     (cmd == VPE_IOC_SET_TMNR_ENABLE && !((fd_en_info_t *)buf)->enable)))
		vpe_tmnr_drop_ref(*(int *)buf);
	if (ret)
		vpe_dbg("cmd %#x (nr %u): %ld\n", cmd, VPE_IOC_NR(cmd), ret);
	return ret;
}

static long vpe_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	union vpe_ioc_buf *buf;
	unsigned int nr = VPE_IOC_NR(cmd), size;
	void __user *uarg = (void __user *)arg;
	long ret;

	if (VPE_IOC_TYPE(cmd) != VPE_IOC_MAGIC)
		return -EINVAL;
	if (cmd == VPE_IOC_SET_UNINIT)
		return vpe_module_uninit();
	size = vpe_ioc_size(nr);
	if (!size) {
		vpe_dbg("cmd %#x: not supported\n", cmd);
		return -EINVAL;
	}
	buf = kzalloc(sizeof(*buf), GFP_KERNEL);
	if (!buf)
		return -ENOMEM;
	if (copy_from_user(buf, uarg, size)) {
		ret = -EFAULT;
		goto out;
	}
	ret = vpe_ioc_do(cmd, buf);
	if (!ret && VPE_IOC_IS_GET(cmd) && copy_to_user(uarg, buf, size))
		ret = -EFAULT;
out:
	kfree(buf);
	return ret;
}

#if NVT_HAVE_COMPAT
/*
 * AArch32 callers: their 'v' numbers encode a 4-byte pointer (the native
 * ones 8: the size field is all that differs; HW_SPEC_INFO encodes its
 * 48-byte structure and SET_UNINIT nothing, in both widths). Three
 * structures hold a 32-bit buffer address there and are converted; the
 * others are laid out alike.
 */
struct vpe_buf_info32 {			/* fd_tmnr_buf_info_t, fd_sca_buf_info_t */
	s32 fd;
	u32 ddr_id;
	u32 pbuf_addr;
	u32 pbuf_size;
};
struct vpe_pat_img_info32 {		/* pat_img_info_t */
	u32 index;
	u32 type;
	u32 ddr_id;
	u32 buf_addr;
	u32 buf_size;
	u16 width;
	u16 height;
};
NVT_COMPAT_SIZE(struct vpe_buf_info32, 16);
NVT_COMPAT_SIZE(struct vpe_pat_img_info32, 24);
NVT_COMPAT_OFFSET(struct vpe_pat_img_info32, width, 20);

static long vpe_compat_ioctl(struct file *file, unsigned int cmd32, unsigned long arg)
{
	void __user *uarg = compat_ptr(arg);
	unsigned int cmd = cmd32, nr = VPE_IOC_NR(cmd32), size;
	union vpe_ioc_buf *buf;
	union {
		struct vpe_buf_info32 b;
		struct vpe_pat_img_info32 p;
	} u32buf;
	long ret;

	if (VPE_IOC_TYPE(cmd32) != VPE_IOC_MAGIC)
		return -EINVAL;
	if (_IOC_SIZE(cmd32) == sizeof(compat_uptr_t))
		cmd = (cmd32 & ~(_IOC_SIZEMASK << _IOC_SIZESHIFT)) |
		      (sizeof(VPE_IOC_ARG) << _IOC_SIZESHIFT);
	if (nr != 126 && nr != 180 && nr != 207)
		return vpe_ioctl(file, cmd, (unsigned long)uarg);
	size = nr == 207 ? sizeof(u32buf.p) : sizeof(u32buf.b);
	if (copy_from_user(&u32buf, uarg, size))
		return -EFAULT;
	buf = kzalloc(sizeof(*buf), GFP_KERNEL);
	if (!buf)
		return -ENOMEM;
	if (nr == 207) {
		pat_img_info_t *p = (void *)buf;

		p->index = u32buf.p.index;
		p->type = u32buf.p.type;
		p->ddr_id = u32buf.p.ddr_id;
		p->buf_addr = u32buf.p.buf_addr;
		p->buf_size = u32buf.p.buf_size;
		p->width = u32buf.p.width;
		p->height = u32buf.p.height;
	} else {
		/* fd_tmnr_buf_info_t and fd_sca_buf_info_t: the same fields */
		fd_tmnr_buf_info_t *b = (void *)buf;

		BUILD_BUG_ON(sizeof(fd_tmnr_buf_info_t) != sizeof(fd_sca_buf_info_t));
		BUILD_BUG_ON(offsetof(fd_tmnr_buf_info_t, pbuf_addr) !=
			     offsetof(fd_sca_buf_info_t, pbuf_addr));
		b->fd = u32buf.b.fd;
		b->ddr_id = u32buf.b.ddr_id;
		b->pbuf_addr = u32buf.b.pbuf_addr;
		b->pbuf_size = u32buf.b.pbuf_size;
	}
	ret = vpe_ioc_do(cmd, buf);
	if (!ret && VPE_IOC_IS_GET(cmd)) {
		if (nr == 207) {
			const pat_img_info_t *p = (void *)buf;

			u32buf.p.index = p->index;
			u32buf.p.type = p->type;
			u32buf.p.ddr_id = p->ddr_id;
			u32buf.p.buf_addr = (u32)p->buf_addr;
			u32buf.p.buf_size = p->buf_size;
			u32buf.p.width = p->width;
			u32buf.p.height = p->height;
		} else {
			const fd_tmnr_buf_info_t *b = (void *)buf;

			u32buf.b.fd = b->fd;
			u32buf.b.ddr_id = b->ddr_id;
			u32buf.b.pbuf_addr = (u32)b->pbuf_addr;
			u32buf.b.pbuf_size = b->pbuf_size;
		}
		if (copy_to_user(uarg, &u32buf, size))
			ret = -EFAULT;
	}
	kfree(buf);
	return ret;
}
#endif

static const struct file_operations vpe_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = vpe_ioctl,
	NVT_COMPAT_IOCTL(vpe_compat_ioctl)
};

static struct miscdevice vpe_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "kflow_vpe",
	.fops = &vpe_fops,
};

/* ---- /proc/kflow_vpe ---- */

static struct proc_dir_entry *vpe_proc;

static int vpe_ver_show(struct seq_file *m, void *v)
{
	seq_printf(m, "kflow_vpe version %s\n", VPE_FLOW_VERSION);
	return 0;
}

static int vpe_ver_open(struct inode *inode, struct file *file)
{
	return single_open(file, vpe_ver_show, NULL);
}

static const struct proc_ops vpe_ver_ops = {
	.proc_open = vpe_ver_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int vpe_info_show(struct seq_file *m, void *v)
{
	unsigned long flags;
	unsigned int i, n;

	seq_printf(m, "chip %u eng %u minor %u inited %d jobs put %u done %u fail %u\n",
		   vpe_ctx.chips, vpe_ctx.engines, vpe_ctx.minors, vpe_inited, put_cnt,
		   done_cnt, fail_cnt);
	seq_puts(m, "palette:");
	spin_lock_irqsave(&vpe_ctx_lock, flags);
	for (i = 0; i < VPE_DRV_PALETTE_MAX; i++)
		seq_printf(m, " %02x%02x%02x", vpe_ctx.g.palette[i].pal_config_y,
			   vpe_ctx.g.palette[i].pal_config_cb, vpe_ctx.g.palette[i].pal_config_cr);
	seq_puts(m, "\nfd         shp mrnr tmnr pipe range uvswap masks pattern tmnr_ref\n");
	n = vpe_ctx.chips * vpe_ctx.engines * vpe_ctx.minors;
	for (i = 0; vpe_ctx.fd && i < n; i++) {
		struct vpe_fd_state *s = &vpe_ctx.fd[i];
		unsigned int minor = i % vpe_ctx.minors;
		unsigned int eng = (i / vpe_ctx.minors) % vpe_ctx.engines;
		unsigned int chip = i / (vpe_ctx.minors * vpe_ctx.engines);
		unsigned int k, masks = 0;

		if (!s->used)
			continue;

		for (k = 0; k < VPE_MASK_NUM; k++)
			masks |= (s->mask_win[k].enable ? 1u : 0u) << k;
		seq_printf(m, "%#010x %3u %4u %4u %4u %5d %6d %#5x %7d %#010x\n",
			   EM_FD(TYPE_VPE, chip, eng, minor), s->shp_en, s->mrnr_en, s->tmnr_en,
			   s->pipe_mode, s->yuv_range, s->uv_swap, masks,
			   s->pat_sel.index == VPE_PATTERN_SEL_DISABLE ? -1 : (int)s->pat_sel.index,
			   s->ref_pa);
	}
	spin_unlock_irqrestore(&vpe_ctx_lock, flags);
	return 0;
}

static int vpe_info_open(struct inode *inode, struct file *file)
{
	return single_open(file, vpe_info_show, NULL);
}

static const struct proc_ops vpe_info_ops = {
	.proc_open = vpe_info_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

/* ---- module ---- */

static int __init vpe_flow_init(void)
{
	int ret;

	pr_info("kflow_vpe version %s\n", VPE_FLOW_VERSION);
	vpe_flow_global_init(&vpe_ctx.g);
	vpe_ctx.stab = vpe_drv_sca_get_src_align_tab(&vpe_ctx.sn);
	vpe_ctx.dtab = vpe_drv_sca_get_dst_align_tab(&vpe_ctx.dn);
	vpe_wq = alloc_workqueue("kflow_vpe", WQ_UNBOUND, 1);
	if (!vpe_wq)
		return -ENOMEM;
	ret = misc_register(&vpe_misc);
	if (ret)
		goto err_wq;
	if (mod_init) {
		ret = vpe_module_init(NULL);
		if (ret)
			goto err_misc;
	}
	vpe_proc = proc_mkdir("kflow_vpe", NULL);
	if (vpe_proc) {
		proc_create("ver", 0444, vpe_proc, &vpe_ver_ops);
		proc_create("dump_info", 0444, vpe_proc, &vpe_info_ops);
	}
	return 0;

err_misc:
	misc_deregister(&vpe_misc);
err_wq:
	destroy_workqueue(vpe_wq);
	return ret;
}

static void __exit vpe_flow_exit(void)
{
	if (vpe_proc)
		proc_remove(vpe_proc);
	vpe_module_uninit();
	misc_deregister(&vpe_misc);
	/*
	 * no chain is in kdrv_vpe: each holds a module reference (rmmod
	 * refuses until they are back); the last may still be returning
	 */
	wait_event(vpe_drain_wq, !atomic_read(&vpe_inflight));
	destroy_workqueue(vpe_wq);	/* runs pending failure completions */
	if (vpe_ctx.fd) {
		unsigned int i, n = vpe_ctx.chips * vpe_ctx.engines * vpe_ctx.minors;

		for (i = 0; i < n; i++)
			if (vpe_ctx.fd[i].ref_handle)
				video_free_buffer(vpe_ctx.fd[i].ref_handle);
	}
	vfree(vpe_ctx.fd);
	vpe_ctx.fd = NULL;
}

module_init(vpe_flow_init);
module_exit(vpe_flow_exit);

MODULE_AUTHOR("OpenIPC");
MODULE_DESCRIPTION("NA51103 VPE flow (em scaler entity, /dev/kflow_vpe), open replacement of kflow_vpe.ko");
MODULE_LICENSE("GPL");
MODULE_VERSION(VPE_FLOW_VERSION);
