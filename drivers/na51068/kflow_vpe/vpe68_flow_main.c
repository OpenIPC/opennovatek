// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_vpe (NA51068): the scaler entity of the HDAL video graph, the
 * open replacement of hdal/kflow_videoprocess/vpe/kflow_vpe.ko (1.1.19).
 *
 * It registers with em as TYPE_VPE ("kflow_vpe"), turns each chain of em
 * jobs into one VPE321 job list (vpe68_flow.h; one job per em job) for
 * open_vpe321_drv (kdrv_vpe321_trigger / kdrv_vpe321_get) and serves
 * /dev/kflow_vpe, the scaler / IQ settings Sofia's HDAL sets (VPE_IOC_*,
 * the SDK's ioctl numbers and structures). The module glue follows
 * ../../na51103/kflow_vpe/vpe_flow_main.c (same project); see README.md.
 */
#include <linux/atomic.h>
#include <linux/capability.h>
#include <linux/jiffies.h>
#include <linux/fs.h>
#include <linux/kernel.h>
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
#include <asm/cacheflush.h>
#include <asm/outercache.h>
#define VPE68_NOW()	((unsigned int)jiffies)
#include "vpe68_flow.h"

#define VPE68_VERSION	"1.1.19.000-open"

static int mod_init = 1;
module_param(mod_init, int, 0444);
MODULE_PARM_DESC(mod_init, "module init");
static short max_chip_num = 1, max_eng_num = 1, max_minor_num = 1;
module_param(max_chip_num, short, 0444);
MODULE_PARM_DESC(max_chip_num, "chip number");
module_param(max_eng_num, short, 0444);
MODULE_PARM_DESC(max_eng_num, "engine number");
module_param(max_minor_num, short, 0444);
MODULE_PARM_DESC(max_minor_num, "minor number");
static short max_md_lv_num, max_total_cam_ch, max_proc_num;
module_param(max_md_lv_num, short, 0444);
MODULE_PARM_DESC(max_md_lv_num, "md lv buffer number");
module_param(max_total_cam_ch, short, 0444);
MODULE_PARM_DESC(max_total_cam_ch, "maximum real allocated memory camera channel number");
module_param(max_proc_num, short, 0444);
MODULE_PARM_DESC(max_proc_num, "max proc num");
static int vpe68_dbg;
module_param_named(dbg, vpe68_dbg, int, 0644);
MODULE_PARM_DESC(dbg, "1: log every chain; 2: and every job's geometry");

#define vpe_err(fmt, ...)	pr_err_ratelimited("kflow_vpe: %s: " fmt, __func__, ##__VA_ARGS__)
#define vpe_dbg(fmt, ...) do { \
	if (vpe68_dbg) \
		pr_info("kflow_vpe: " fmt, ##__VA_ARGS__); \
} while (0)

static DEFINE_SPINLOCK(vpe_lock);	/* the settings */
static struct vpe68_ctx vpe_ctx;
static DEFINE_MUTEX(vpe_init_lock);
static bool vpe_inited;
static unsigned int put_cnt, done_cnt, fail_cnt;
static atomic_t vpe_inflight = ATOMIC_INIT(0);
static DECLARE_WAIT_QUEUE_HEAD(vpe_drain_wq);
static struct workqueue_struct *vpe_wq;

/* one em chain in flight: a VPE321 job list and a job per em job */
struct vpe_req {
	struct vpe321_job_list_s list;
	struct work_struct fail_work;		/* failed before vpe321_drv */
	int n;
	struct video_entity_job_t **jobs;
	struct vpe321_config_s *cfg;
};

/* the fds' MD level maps (kflow's own buffers) */
static void vpe_md_free(struct vpe68_fd *fd, unsigned int n)
{
	unsigned int i;

	for (i = 0; fd && i < n; i++) {
		kfree(fd[i].md_lv_va);
		fd[i].md_lv_va = NULL;
	}
}

static int vpe_ctx_alloc(unsigned int chips, unsigned int engines, unsigned int minors)
{
	struct vpe68_fd *fd, *old;
	unsigned long flags;
	unsigned int i, n, old_n;

	if (!chips || !engines || !minors || chips > 16 || engines > 256 || minors > 256)
		return -EINVAL;
	n = chips * engines * minors;
	fd = vzalloc(array_size(n, sizeof(*fd)));
	if (!fd)
		return -ENOMEM;
	for (i = 0; i < n; i++)
		vpe68_fd_init(&fd[i]);
	spin_lock_irqsave(&vpe_lock, flags);
	old = vpe_ctx.fd;
	old_n = vpe_ctx.chips * vpe_ctx.engines * vpe_ctx.minors;
	vpe_ctx.fd = fd;
	vpe_ctx.chips = chips;
	vpe_ctx.engines = engines;
	vpe_ctx.minors = minors;
	spin_unlock_irqrestore(&vpe_lock, flags);
	vpe_md_free(old, old_n);
	vfree(old);
	return 0;
}

/* ---- em entity ---- */

static void vpe_req_complete(struct vpe_req *r, bool all_fail)
{
	struct video_entity_job_t *root = r->jobs[0];
	bool ok = !all_fail;
	unsigned long flags;
	int i;

	/* MD: each job's status and windows, for MD_STS_INFO / MD_EVT_INFO */
	spin_lock_irqsave(&vpe_lock, flags);
	for (i = 0; i < r->n && !all_fail; i++)
		vpe68_md_done(vpe68_ctx_fd(&vpe_ctx, r->jobs[i]->fd), &r->cfg[i]);
	spin_unlock_irqrestore(&vpe_lock, flags);
	/* the vendor finishes a chain as a whole: one failed job fails it */
	for (i = 0; i < r->n && ok; i++)
		ok = r->cfg[i].job_status == STATUS_DONE;
	for (i = 0; i < r->n; i++) {
		r->jobs[i]->status = ok ? JOB_STATUS_FINISH : JOB_STATUS_FAIL;
		if (ok)
			done_cnt++;
		else
			fail_cnt++;
	}
	vpe_dbg("chain %p fd %#x: %d jobs %s\n", root, root->fd, r->n, ok ? "done" : "failed");
	kfree(r);
	if (root->callback)
		root->callback(root);
	if (atomic_dec_and_test(&vpe_inflight))
		wake_up(&vpe_drain_wq);
	module_put(THIS_MODULE);
}

static void vpe_drv_done(void *param)
{
	struct vpe321_job_list_s *l = param;

	vpe_req_complete(container_of(l, struct vpe_req, list), false);
}

static void vpe_fail_work(struct work_struct *w)
{
	vpe_req_complete(container_of(w, struct vpe_req, fail_work), true);
}

static int vpe_putjob(void *data)
{
	struct video_entity_job_t *root = data, *j;
	struct col_info_get_s *q;
	struct vpe68_job fj;
	struct vpe_req *r;
	unsigned long flags;
	char msg[112];
	int n = 0, i, ret = 0;

	for (j = root; j; j = j->next_job)
		n++;
	r = kzalloc(sizeof(*r) + n * (sizeof(*r->jobs) + sizeof(*r->cfg)) + sizeof(*q),
		    GFP_ATOMIC);
	if (!r)
		return -1;
	r->cfg = (struct vpe321_config_s *)(r + 1);
	r->jobs = (struct video_entity_job_t **)(r->cfg + n);
	q = (struct col_info_get_s *)(r->jobs + n);
	r->n = n;
	INIT_WORK(&r->fail_work, vpe_fail_work);
	VOS_INIT_LIST_HEAD(&r->list.job_list);
	r->list.callback = vpe_drv_done;
	r->list.job_num = n;
	put_cnt += n;
	/* the callback is this module's code: rmmod waits until it has run */
	__module_get(THIS_MODULE);
	atomic_inc(&vpe_inflight);

	i = 0;
	for (j = root; j; j = j->next_job, i++) {
		r->jobs[i] = j;
		if (ret)
			continue;
		if (EM_FD_TYPE(j->fd) != TYPE_VPE) {
			vpe_err("fd %#x: not a vpe fd\n", j->fd);
			ret = -1;
			continue;
		}
		if (vpe68_parse(j->in_prop.p, j->in_prop.max_p_num, &fj, msg, sizeof(msg))) {
			vpe_err("fd %#x job %u: %s\n", j->fd, j->id, msg);
			ret = -1;
			continue;
		}
		if (vpe68_dbg > 1)
			pr_info("kflow_vpe: fd %#x job %u in %#x %ux%u (%u,%u %ux%u) out %#x %ux%u (%u,%u %ux%u) 2nd (%u,%u %ux%u) hole (%u,%u %ux%u)\n",
				j->fd, j->id, j->in_buf.buf[0].addr_pa, fj.src_bg_w, fj.src_bg_h,
				fj.src_x, fj.src_y, fj.src_w, fj.src_h, j->out_buf.buf[0].addr_pa,
				fj.dst_bg_w, fj.dst_bg_h, fj.dst_x, fj.dst_y, fj.dst_w, fj.dst_h,
				fj.dst2_x, fj.dst2_y, fj.dst2_w, fj.dst2_h, fj.hole_x, fj.hole_y,
				fj.hole_w, fj.hole_h);
		spin_lock_irqsave(&vpe_lock, flags);
		ret = vpe68_build(&fj, &j->in_buf.buf[0], &j->out_buf.buf[0],
				  vpe68_ctx_fd(&vpe_ctx, j->fd), &vpe_ctx.g, kdrv_vpe321_get, q,
				  &r->cfg[i], msg, sizeof(msg));
		spin_unlock_irqrestore(&vpe_lock, flags);
		if (ret) {
			vpe_err("fd %#x job %u: %s\n", j->fd, j->id, msg);
			continue;
		}
		vos_list_add_tail(&r->cfg[i].config_list, &r->list.job_list);
	}
	if (!ret) {
		/* the level maps kflow wrote, to memory before the engine reads them */
		for (i = 0; i < n; i++)
			if (r->cfg[i].func_mode & FUNC_MD_EN) {
				struct vpe68_fd *f = vpe68_ctx_fd(&vpe_ctx, r->jobs[i]->fd);
				unsigned int len = VPE68_MD_COLS * 32 * r->cfg[i].md_param.md_win_y_num;

				if (f && f->md_lv_va) {
					__cpuc_flush_dcache_area(f->md_lv_va, len);
					outer_clean_range(f->md_lv_pa, f->md_lv_pa + len);
				}
			}
		vpe_dbg("chain %p fd %#x: %d jobs\n", root, root->fd, n);
		if (!kdrv_vpe321_trigger(0, &r->list))
			return 0;
		vpe_err("fd %#x: vpe321_drv refused the list\n", root->fd);
	}
	/* the built jobs' sources are not TMNR references */
	spin_lock_irqsave(&vpe_lock, flags);
	for (i = 0; i < n; i++)
		vpe68_unref(vpe68_ctx_fd(&vpe_ctx, r->jobs[i]->fd), &r->cfg[i]);
	spin_unlock_irqrestore(&vpe_lock, flags);
	/* complete as failed, outside em's putjob lock */
	queue_work(vpe_wq, &r->fail_work);
	return 0;
}

static int vpe_stop(unsigned int fd)
{
	/* jobs already handed to vpe321_drv complete on their own */
	vpe_dbg("stop fd %#x\n", fd);
	return 0;
}

static struct video_entity_ops_t vpe_entity_ops = {
	.putjob = vpe_putjob,
	.stop = vpe_stop,
};

static struct video_entity_t vpe_entity;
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

static int vpe_ctl_locked(unsigned int cmd, void *arg)
{
	unsigned long flags;
	void *lv = NULL;
	int ret;

	/* MD on: the fd gets its level map (kflow's, as the vendor's pool) */
	if (VPE68_IOC_NR(cmd) == 210 && VPE68_IOC_IS_SET(cmd) &&
	    ((fd_en_info_t *)arg)->enable)
		lv = kzalloc(VPE68_MD_LV_BYTES, GFP_KERNEL);
	spin_lock_irqsave(&vpe_lock, flags);
	ret = vpe68_ctl(&vpe_ctx, cmd, arg);
	if (lv && !ret) {
		struct vpe68_fd *f = vpe68_ctx_fd(&vpe_ctx, ((fd_en_info_t *)arg)->fd);

		if (f && !f->md_lv_va) {
			f->md_lv_va = lv;
			f->md_lv_pa = virt_to_phys(lv);
			lv = NULL;
		}
	}
	spin_unlock_irqrestore(&vpe_lock, flags);
	kfree(lv);
	return ret;
}

/* commands on kernel memory (the vendor's exports; no module imports them) */
int vpe_module_get(unsigned int cmd, unsigned long arg)
{
	if (!arg || !VPE68_IOC_IS_GET(cmd))
		return -1;
	return vpe_ctl_locked(cmd, (void *)arg) < 0 ? -1 : 0;
}
EXPORT_SYMBOL(vpe_module_get);

int vpe_module_set(unsigned int cmd, unsigned long arg)
{
	if (!arg || !VPE68_IOC_IS_SET(cmd))
		return -1;
	return vpe_ctl_locked(cmd, (void *)arg) ? -1 : 0;
}
EXPORT_SYMBOL(vpe_module_set);

/* ---- /dev/kflow_vpe ---- */

static long vpe_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	unsigned int nr = VPE68_IOC_NR(cmd), size;
	void __user *uarg = (void __user *)arg;
	void *buf;
	long ret;

	if (VPE68_IOC_TYPE(cmd) != VPE_IOC_MAGIC)
		return -EINVAL;
	if (nr == 218)
		return vpe_module_uninit();
	size = vpe68_ioc_size(nr);
	if (!size)
		return -EINVAL;
	buf = kzalloc(size, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;
	if (copy_from_user(buf, uarg, size)) {
		ret = -EFAULT;
		goto out;
	}
	if (nr == 217) {
		ret = vpe_module_init(buf) ? -EINVAL : 0;
		goto out;
	}
	if (VPE68_IOC_IS_SET(cmd) && vpe68_ioc_phys(nr, buf) && !capable(CAP_SYS_RAWIO)) {
		vpe_err("cmd %#x: physical addresses need CAP_SYS_RAWIO\n", cmd);
		ret = -EPERM;
		goto out;
	}
	ret = vpe_ctl_locked(cmd, buf);
	if (ret >= 0 && VPE68_IOC_IS_GET(cmd) && copy_to_user(uarg, buf, size))
		ret = -EFAULT;
	if (ret)
		vpe_dbg("cmd %#x (nr %u): %ld\n", cmd, nr, ret);
out:
	kfree(buf);
	return ret;
}

static const struct file_operations vpe_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = vpe_ioctl,
	.compat_ioctl = vpe_ioctl,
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
	seq_printf(m, "kflow_vpe Version: %s\n", VPE68_VERSION);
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

	seq_printf(m, "chip %u engine %u minor %u, jobs put %u done %u failed %u, in flight %d\n",
		   vpe_ctx.chips, vpe_ctx.engines, vpe_ctx.minors, put_cnt, done_cnt, fail_cnt,
		   atomic_read(&vpe_inflight));
	spin_lock_irqsave(&vpe_lock, flags);
	for (i = 0; i < VPE68_PALETTE; i++)
		seq_printf(m, "palette %u: Y %u Cb %u Cr %u\n", i, vpe_ctx.g.palette[i].pal_config_y,
			   vpe_ctx.g.palette[i].pal_config_cb, vpe_ctx.g.palette[i].pal_config_cr);
	n = vpe_ctx.chips * vpe_ctx.engines * vpe_ctx.minors;
	for (i = 0; vpe_ctx.fd && i < n; i++) {
		const struct vpe68_fd *f = &vpe_ctx.fd[i];

		if (!f->used)
			continue;
		seq_printf(m, "fd %u: shp %u edge %u mrnr %u tmnr %u md %u range %d pattern %d\n",
			   i, f->shp_en, f->es.edge_smooth_en, f->mrnr_en, f->tmnr_en, f->md_en,
			   f->yuv_range, (int)f->pat_sel.index);
	}
	spin_unlock_irqrestore(&vpe_lock, flags);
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

static int __init vpe68_init(void)
{
	int ret;

	vpe68_global_init(&vpe_ctx.g);
	vpe_wq = alloc_workqueue("kflow_vpe", WQ_UNBOUND, 0);
	if (!vpe_wq)
		return -ENOMEM;
	if (mod_init) {
		ret = vpe_module_init(NULL);
		if (ret)
			goto err_wq;
	}
	ret = misc_register(&vpe_misc);
	if (ret)
		goto err_init;
	vpe_proc = proc_mkdir("kflow_vpe", NULL);
	if (vpe_proc) {
		proc_create("ver", 0444, vpe_proc, &vpe_ver_ops);
		proc_create("dump_info", 0444, vpe_proc, &vpe_info_ops);
	}
	pr_info("kflow_vpe Version: %s\n", VPE68_VERSION);
	return 0;
err_init:
	vpe_module_uninit();
err_wq:
	destroy_workqueue(vpe_wq);
	vpe_md_free(vpe_ctx.fd, vpe_ctx.chips * vpe_ctx.engines * vpe_ctx.minors);
	vfree(vpe_ctx.fd);
	return ret;
}

static void __exit vpe68_exit(void)
{
	proc_remove(vpe_proc);
	misc_deregister(&vpe_misc);
	vpe_module_uninit();
	/*
	 * no chain is in vpe321_drv: each holds a module reference (rmmod
	 * refuses until they are back); the last may still be returning
	 */
	wait_event(vpe_drain_wq, !atomic_read(&vpe_inflight));
	destroy_workqueue(vpe_wq);
	vpe_md_free(vpe_ctx.fd, vpe_ctx.chips * vpe_ctx.engines * vpe_ctx.minors);
	vfree(vpe_ctx.fd);
}

module_init(vpe68_init);
module_exit(vpe68_exit);
MODULE_AUTHOR("OpenIPC");
MODULE_DESCRIPTION("NA51068 VPE flow (em entity, /dev/kflow_vpe), open replacement of kflow_vpe.ko");
MODULE_LICENSE("GPL");
MODULE_VERSION(VPE68_VERSION);
