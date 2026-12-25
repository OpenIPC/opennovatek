// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_gfx: /dev/kflow_gfx, the HDAL's door to the 2D engines
 * (hd_gfx_scale on the SSCA; hd_gfx_copy, draw_rect, draw_line and rotate
 * on the AGE). Each ioctl carries job_num jobs: they are checked and
 * turned into one job (a head and job_num configurations from ms caches)
 * for open_kdrv_ssca or open_kdrv_age, queued there, and the ioctl waits
 * up to 3 s for the job's callback. ioctls and structures:
 * include/kflow_gfx/gfx_ioctl.h, docs/gfx2d.md.
 */
#include <linux/capability.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/sched.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include <comm/log.h>
#include <kflow_common/ms.h>
#include <nvt_abi.h>
#include <nvt_compat.h>
#include "gfx_logic.h"

/*
 * The user ABI in both widths: the vendor's AArch32 (v1.10) and AArch64
 * (v1.13) gfx_flow_ioctl copy sizes and the element sizes of its
 * gfx_transfer_* functions.
 */
NVT_ABI_SIZE(struct gfx_ssca_ioc, 12, 24);
NVT_ABI_SIZE(struct gfx_age_ioc, 20, 40);
NVT_ABI_SIZE(struct gfx_syscaps, 28, 28);
NVT_ABI_SIZE(struct gfx_ssca_img, 0x1c, 0x28);
NVT_ABI_SIZE(struct gfx_age_src1, 0x34, 0x48);
NVT_ABI_SIZE(struct gfx_age_src2, 0x6c, 0x80);
NVT_ABI_OFFSET(struct gfx_age_src2, data, 0x28, 0x38);
NVT_ABI_SIZE(struct gfx_age_blend, 0x2c, 0x2c);
NVT_ABI_SIZE(struct gfx_age_dst, 0x28, 0x38);
NVT_ABI_OFFSET(struct gfx_age_dst, type, 0x1c, 0x28);
NVT_ABI_VALUE(IOCTL_GFX_SCA, 0xC00C4701, 0xC0184701);
NVT_ABI_VALUE(IOCTL_GFX_AGE_COPY, 0xC0144702, 0xC0284702);
NVT_ABI_VALUE(IOCTL_GFX_AGE_ROTATE, 0xC0144705, 0xC0284705);
NVT_ABI_VALUE(IOCTL_GFX_GET_SYSCAPS, 0xC01C4706, 0xC01C4706);

#define GFX_VERSION		"v1.10"
#define GFX_WAIT		(3 * HZ)	/* the vendor's 3000 ms */
#define GFX_HEAD_ABANDONED	0x0001		/* head->flags: the ioctl gave up waiting */
#define GFX_CB_PENDING		1
#define GFX_CB_OK		2
#define GFX_CB_FAIL		(-1)

enum { LOG_NONE, LOG_FLOW, LOG_DETAIL, TO_CONSOLE };
static int gfx_log_level;

#define gfx_log(lvl, fmt, ...) do { \
	if (gfx_log_level >= (lvl)) \
		printm("GF", fmt, ##__VA_ARGS__); \
	if (gfx_log_level >= TO_CONSOLE) \
		pr_info("kflow_gfx: " fmt, ##__VA_ARGS__); \
} while (0)
#define gfx_err(fmt, ...) do { \
	printm("GF", fmt, ##__VA_ARGS__); \
	pr_err("kflow_gfx: " fmt, ##__VA_ARGS__); \
} while (0)

/* one engine's side: its jobs in flight, the caches they come from */
struct gfx_info {
	const char *name;
	spinlock_t lock;
	struct list_head jobs;
	wait_queue_head_t wq;
	void *head_cache, *cfg_cache;
	int cfg_size;
	unsigned int job_cnt, job_id;
	void (*free_cfgs)(struct gfx_info *info, struct gfx2d_job_head *head);
	int (*put_job)(struct gfx2d_job_head *head);
	bool (*all_done)(struct gfx2d_job_head *head);
};

static DEFINE_MUTEX(gfx_mutex);

static void ssca_free_cfgs(struct gfx_info *info, struct gfx2d_job_head *head)
{
	struct ssca_job_cfg *c, *t;

	list_for_each_entry_safe(c, t, &head->cfg_list, list) {
		list_del(&c->list);
		ms_cache_free(info->cfg_cache, c);
	}
}

static void age_free_cfgs(struct gfx_info *info, struct gfx2d_job_head *head)
{
	struct age_job_cfg *c, *t;

	list_for_each_entry_safe(c, t, &head->cfg_list, list) {
		list_del(&c->list);
		ms_cache_free(info->cfg_cache, c);
	}
}

static bool ssca_all_done(struct gfx2d_job_head *head)
{
	struct ssca_job_cfg *c;

	list_for_each_entry(c, &head->cfg_list, list)
		if (c->status != GFX2D_STS_DONE)
			return false;
	return true;
}

static bool age_all_done(struct gfx2d_job_head *head)
{
	struct age_job_cfg *c;

	list_for_each_entry(c, &head->cfg_list, list)
		if (c->status != GFX2D_STS_DONE)
			return false;
	return true;
}

static struct gfx_info gfx_ssca = {
	.name = "ssca", .cfg_size = sizeof(struct ssca_job_cfg),
	.free_cfgs = ssca_free_cfgs, .put_job = ssca_drv_ctl_put_job, .all_done = ssca_all_done,
};
static struct gfx_info gfx_age = {
	.name = "age", .cfg_size = sizeof(struct age_job_cfg),
	.free_cfgs = age_free_cfgs, .put_job = age_drv_ctl_put_job, .all_done = age_all_done,
};

static void gfx_free_job(struct gfx_info *info, struct gfx2d_job_head *head)
{
	info->free_cfgs(info, head);
	ms_cache_free(info->head_cache, head);
}

/* the drivers' callback (their worker; synchronously when put_job fails) */
static void gfx_done_cb(struct gfx_info *info, struct gfx2d_job_head *head)
{
	int sts = info->all_done(head) ? GFX_CB_OK : GFX_CB_FAIL;
	unsigned long flags;
	bool abandoned;

	spin_lock_irqsave(&info->lock, flags);
	list_del_init(&head->node);
	if (info->job_cnt)
		info->job_cnt--;
	abandoned = head->flags & GFX_HEAD_ABANDONED;
	if (!abandoned)
		WRITE_ONCE(head->cb_sts, sts);
	spin_unlock_irqrestore(&info->lock, flags);
	gfx_log(LOG_DETAIL, "%s job(%u) cb_sts %d queued %u\n", info->name, head->job_id, sts,
		info->job_cnt);
	if (abandoned)
		gfx_free_job(info, head);
	wake_up_all(&info->wq);
}

static void ssca_flow_ctl_done_cb(struct gfx2d_job_head *head)
{
	gfx_done_cb(&gfx_ssca, head);
}

static void age_flow_ctl_done_cb(struct gfx2d_job_head *head)
{
	gfx_done_cb(&gfx_age, head);
}

static struct gfx2d_job_head *gfx_new_head(struct gfx_info *info, unsigned int n,
					   gfx2d_job_cb cb)
{
	struct gfx2d_job_head *head = ms_cache_alloc(info->head_cache, sizeof(*head));

	if (!head) {
		gfx_err("job head alloc fail\n");
		return NULL;
	}
	memset(head, 0, sizeof(*head));
	head->job_num = n;
	head->callback = cb;
	INIT_LIST_HEAD(&head->cfg_list);
	INIT_LIST_HEAD(&head->node);
	return head;
}

static void *gfx_new_cfg(struct gfx_info *info, struct gfx2d_job_head *head)
{
	void *c = ms_cache_alloc(info->cfg_cache, info->cfg_size);

	if (!c)
		gfx_err("job cfg alloc fail\n");
	return c;
}

/* queue the job, wait for it; frees it unless the driver still has it */
static int gfx_run_job(struct gfx_info *info, struct gfx2d_job_head *head)
{
	unsigned long flags;
	int ret;

	spin_lock_irqsave(&info->lock, flags);
	head->job_id = ++info->job_id;
	head->cb_sts = GFX_CB_PENDING;
	list_add_tail(&head->node, &info->jobs);
	info->job_cnt++;
	spin_unlock_irqrestore(&info->lock, flags);
	gfx_log(LOG_FLOW, "%s:putjob id=%u\n", info->name, head->job_id);

	ret = info->put_job(head);
	if (ret != GFX2D_PUT_JOB_OK) {
		/* the driver has called the callback already */
		gfx_err("%s_drv_ctl_put_job fail\n", info->name);
		gfx_free_job(info, head);
		return -4;
	}
	wait_event_timeout(info->wq, READ_ONCE(head->cb_sts) != GFX_CB_PENDING, GFX_WAIT);
	spin_lock_irqsave(&info->lock, flags);
	if (head->cb_sts == GFX_CB_PENDING) {
		/* the callback frees it when it comes */
		head->flags |= GFX_HEAD_ABANDONED;
		spin_unlock_irqrestore(&info->lock, flags);
		gfx_err("wait callback timeout %dms jid(%u) put_job_cnt(%u)\n", 3000, head->job_id,
			info->job_cnt);
		return -4;
	}
	spin_unlock_irqrestore(&info->lock, flags);
	ret = head->cb_sts == GFX_CB_OK ? 0 : -4;
	if (ret)
		gfx_err("%s:job callback fail\n", info->name);
	gfx_free_job(info, head);
	return ret;
}

/* copy job_num elements of size from user space; NULL on failure (*err set) */
static void *gfx_copy_array(uintptr_t uptr, u32 n, size_t size, int *err)
{
	void *k;

	if (!uptr) {
		*err = -2;
		return NULL;
	}
	k = kmalloc_array(n, size, GFP_KERNEL);
	if (!k) {
		*err = -5;
		return NULL;
	}
	if (copy_from_user(k, (const void __user *)uptr, n * size)) {
		gfx_err("copy_from_user fail\n");
		kfree(k);
		*err = -2;
		return NULL;
	}
	return k;
}

/*
 * A 32-bit caller's array (AArch32 layout, size32 bytes an entry): copied
 * and converted entry by entry into native ones (conv). Errors as above.
 */
static void *gfx_copy_array32(uintptr_t uptr, u32 n, size_t size32, size_t size,
			      void (*conv)(void *d, const void *s), int *err)
{
	void *k32, *k;
	u32 i;

	k32 = gfx_copy_array(uptr, n, size32, err);
	if (!k32)
		return NULL;
	k = kmalloc_array(n, size, GFP_KERNEL);
	if (!k) {
		kfree(k32);
		*err = -5;
		return NULL;
	}
	for (i = 0; i < n; i++)
		conv(k + i * size, k32 + i * size32);
	kfree(k32);
	return k;
}

static void conv_ssca_img(void *d, const void *s) { gfx_ssca_img_from32(d, s); }
static void conv_age_src1(void *d, const void *s) { gfx_age_src1_from32(d, s); }
static void conv_age_src2(void *d, const void *s) { gfx_age_src2_from32(d, s); }
static void conv_age_blend(void *d, const void *s) { memcpy(d, s, sizeof(struct gfx_age_blend)); }
static void conv_age_dst(void *d, const void *s) { gfx_age_dst_from32(d, s); }

/* a 32-bit caller's pointer (only such callers have them: CONFIG_COMPAT) */
#if NVT_HAVE_COMPAT
#define GFX_UPTR32(x)	((uintptr_t)compat_ptr(x))
#else
#define GFX_UPTR32(x)	((uintptr_t)(x))
#endif

/* an array of the caller's layout: native, or AArch32 (c32) converted */
#define GFX_COPY(uptr, n, c32, type, type32, conv, err) \
	((c32) ? gfx_copy_array32(uptr, n, sizeof(type32), sizeof(type), conv, err) \
	       : gfx_copy_array(uptr, n, sizeof(type), err))

/*
 * The jobs read and write physical addresses of the caller's choosing (as
 * the vendor's: libhdal passes its buffers' addresses): CAP_SYS_RAWIO, as
 * for /dev/mem. libhdal's users run as root.
 */
static int gfx_may_dma(void)
{
	if (capable(CAP_SYS_RAWIO))
		return 1;
	gfx_err("graphics jobs need CAP_SYS_RAWIO (physical addresses)\n");
	return 0;
}

/* uarg: the caller's argument; c32: a 32-bit caller (AArch32 layouts) */
static int ioctl_ssca_do_scaling(void __user *uarg, bool c32)
{
	struct gfx_ssca_ioc ioc;
	struct gfx_ssca_ioc32 ioc32;
	struct gfx_ssca_img *in = NULL, *out = NULL;
	struct gfx2d_job_head *head = NULL;
	struct ssca_job_cfg *c;
	int ret = 0, r;
	u32 i;

	if (!gfx_may_dma())
		return -EPERM;
	if (c32) {
		if (copy_from_user(&ioc32, uarg, sizeof(ioc32)))
			return -14;
		ioc.job_num = ioc32.job_num;
		ioc.p_in = GFX_UPTR32(ioc32.p_in);
		ioc.p_out = GFX_UPTR32(ioc32.p_out);
	} else if (copy_from_user(&ioc, uarg, sizeof(ioc))) {
		return -14;
	}
	if (!ioc.job_num || ioc.job_num > GFX_MAX_JOB_NUM) {
		gfx_err("check job_num=%u > max_nu=%d fail\n", ioc.job_num, GFX_MAX_JOB_NUM);
		return -4;
	}
	in = GFX_COPY(ioc.p_in, ioc.job_num, c32, struct gfx_ssca_img, struct gfx_ssca_img32,
		      conv_ssca_img, &ret);
	if (in)
		out = GFX_COPY(ioc.p_out, ioc.job_num, c32, struct gfx_ssca_img,
			       struct gfx_ssca_img32, conv_ssca_img, &ret);
	if (!out)
		goto out;
	head = gfx_new_head(&gfx_ssca, ioc.job_num, ssca_flow_ctl_done_cb);
	if (!head) {
		ret = -4;
		goto out;
	}
	for (i = 0; i < ioc.job_num; i++) {
		c = gfx_new_cfg(&gfx_ssca, head);
		if (!c) {
			ret = -4;
			goto free_job;
		}
		r = gfx_ssca_cfg(c, &in[i], &out[i]);
		list_add_tail(&c->list, &head->cfg_list);
		if (r) {
			gfx_err("gfx_transfer_ssca_in/out_params fail (job %u)\n", i);
			ret = -2;
			goto free_job;
		}
		gfx_log(LOG_DETAIL, "ssca in(%#x %#x) %ux%u lofs %u fmt %u -> out(%#x %#x) %ux%u lofs %u fmt %u\n",
			c->in.addr[0], c->in.addr[1], c->in.width, c->in.height, c->in.lofs,
			c->in.fmt, c->out.addr[0], c->out.addr[1], c->out.width, c->out.height,
			c->out.lofs, c->out.fmt);
	}
	ret = gfx_run_job(&gfx_ssca, head);
	goto out;
free_job:
	gfx_free_job(&gfx_ssca, head);
out:
	kfree(in);
	kfree(out);
	return ret;
}

/* cmd: the native command; uarg, c32 as for SSCA */
static int ioctl_age_do(unsigned int cmd, void __user *uarg, bool c32)
{
	struct gfx_age_ioc32 ioc32;
	unsigned int parts = gfx_age_parts(cmd);
	struct gfx_age_src1 *s1 = NULL;
	struct gfx_age_src2 *s2 = NULL;
	struct gfx_age_blend *bl = NULL;
	struct gfx_age_dst *dst = NULL;
	struct gfx2d_job_head *head = NULL;
	struct gfx_age_ioc ioc;
	struct age_job_cfg *c;
	int ret = 0, r;
	u32 i;

	if (!gfx_may_dma())
		return -EPERM;
	if (c32) {
		if (copy_from_user(&ioc32, uarg, sizeof(ioc32)))
			return -14;
		ioc.job_num = ioc32.job_num;
		ioc.p_src1 = GFX_UPTR32(ioc32.p_src1);
		ioc.p_src2 = GFX_UPTR32(ioc32.p_src2);
		ioc.p_blend = GFX_UPTR32(ioc32.p_blend);
		ioc.p_dst = GFX_UPTR32(ioc32.p_dst);
	} else if (copy_from_user(&ioc, uarg, sizeof(ioc))) {
		return -14;
	}
	if (!ioc.job_num || ioc.job_num > GFX_MAX_JOB_NUM) {
		gfx_err("check job_num=%u > max_nu=%d fail\n", ioc.job_num, GFX_MAX_JOB_NUM);
		return -4;
	}
	if ((parts & 1) && !(s1 = GFX_COPY(ioc.p_src1, ioc.job_num, c32, struct gfx_age_src1,
					   struct gfx_age_src1_32, conv_age_src1, &ret)))
		goto out;
	if ((parts & 2) && !(s2 = GFX_COPY(ioc.p_src2, ioc.job_num, c32, struct gfx_age_src2,
					   struct gfx_age_src2_32, conv_age_src2, &ret)))
		goto out;
	if ((parts & 4) && !(bl = GFX_COPY(ioc.p_blend, ioc.job_num, c32, struct gfx_age_blend,
					   struct gfx_age_blend, conv_age_blend, &ret)))
		goto out;
	if (!(dst = GFX_COPY(ioc.p_dst, ioc.job_num, c32, struct gfx_age_dst,
			     struct gfx_age_dst32, conv_age_dst, &ret)))
		goto out;
	head = gfx_new_head(&gfx_age, ioc.job_num, age_flow_ctl_done_cb);
	if (!head) {
		ret = -4;
		goto out;
	}
	for (i = 0; i < ioc.job_num; i++) {
		c = gfx_new_cfg(&gfx_age, head);
		if (!c) {
			ret = -4;
			goto free_job;
		}
		memset(c, 0, sizeof(*c));
		list_add_tail(&c->list, &head->cfg_list);
		r = 0;
		if (s1)
			r = gfx_age_src1(&c->src1, &s1[i]);
		if (!r && s2)
			r = gfx_age_src2(&c->src2, &s2[i]);
		if (!r && bl)
			r = gfx_age_blend(&c->blend, &bl[i]);
		if (!r)
			r = gfx_age_dst(&c->dst, &dst[i]);
		if (r) {
			gfx_err("gfx_transfer_age_params fail (job %u: %d)\n", i, r);
			ret = -2;
			goto free_job;
		}
		gfx_log(LOG_DETAIL, "age src1 %u(%#x %ux%u fmt %#x op %u mode %u) src2 %u/%u(%#x %ux%u) dst(%#x fmt %#x)\n",
			c->src1.en, c->src1.addr[0], c->src1.width, c->src1.height, c->src1.fmt,
			c->src1.op, c->src1.mode, c->src2.en, c->src2.pat_en, c->src2.addr[0],
			c->src2.width, c->src2.height, c->dst.addr[0], c->dst.fmt);
	}
	ret = gfx_run_job(&gfx_age, head);
	goto out;
free_job:
	gfx_free_job(&gfx_age, head);
out:
	kfree(s1);
	kfree(s2);
	kfree(bl);
	kfree(dst);
	return ret;
}

static const struct gfx_syscaps gfx_caps = { 16, 4, 4, 4096, 4096, 2, 2 };

static long gfx_flow_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	long ret;

	mutex_lock(&gfx_mutex);
	switch (cmd) {
	case IOCTL_GFX_SCA:
		ret = ioctl_ssca_do_scaling((void __user *)arg, false);
		break;
	case IOCTL_GFX_AGE_COPY:
	case IOCTL_GFX_AGE_DRAW_RECT:
	case IOCTL_GFX_AGE_DRAW_LINE:
	case IOCTL_GFX_AGE_ROTATE:
		ret = ioctl_age_do(cmd, (void __user *)arg, false);
		break;
	case IOCTL_GFX_GET_SYSCAPS:
		ret = copy_to_user((void __user *)arg, &gfx_caps, sizeof(gfx_caps)) ? -14 : 0;
		if (ret)
			gfx_err("IOCTL_GFX_GET_SYSCAPS copy_to_user error\n");
		break;
	default:
		gfx_err("gfx_flow_ioctl not support cmd 0x%x\n", cmd);
		ret = -14;
		break;
	}
	mutex_unlock(&gfx_mutex);
	return ret;
}

#if NVT_HAVE_COMPAT
/*
 * A 32-bit caller: the AArch32 numbers; the argument's array pointers and
 * the entries' physical addresses are 32 bits, the arrays are converted
 * entry by entry (gfx_*_from32); SYSCAPS is laid out alike.
 */
NVT_COMPAT_SIZE(struct gfx_ssca_ioc32, 12);
NVT_COMPAT_SIZE(struct gfx_age_ioc32, 20);
NVT_COMPAT_SIZE(struct gfx_ssca_img32, 0x1c);
NVT_COMPAT_SIZE(struct gfx_age_src1_32, 0x34);
NVT_COMPAT_SIZE(struct gfx_age_src2_32, 0x6c);
NVT_COMPAT_SIZE(struct gfx_age_dst32, 0x28);

static long gfx_flow_compat_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	void __user *uarg = compat_ptr(arg);
	long ret;

	switch (cmd) {
	case IOCTL_GFX_SCA32:
		mutex_lock(&gfx_mutex);
		ret = ioctl_ssca_do_scaling(uarg, true);
		mutex_unlock(&gfx_mutex);
		return ret;
	case IOCTL_GFX_AGE_COPY32:
	case IOCTL_GFX_AGE_DRAW_RECT32:
	case IOCTL_GFX_AGE_DRAW_LINE32:
	case IOCTL_GFX_AGE_ROTATE32:
		/* the native command of the same number */
		cmd = _IOWR(GFX_IOC_MAGIC, _IOC_NR(cmd), struct gfx_age_ioc);
		mutex_lock(&gfx_mutex);
		ret = ioctl_age_do(cmd, uarg, true);
		mutex_unlock(&gfx_mutex);
		return ret;
	case IOCTL_GFX_GET_SYSCAPS:
		return gfx_flow_ioctl(file, cmd, (unsigned long)uarg);
	}
	gfx_err("gfx_flow_ioctl not support cmd 0x%x\n", cmd);
	return -14;
}
#endif

static const struct file_operations gfx_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = gfx_flow_ioctl,
	NVT_COMPAT_IOCTL(gfx_flow_compat_ioctl)
};

static struct miscdevice gfx_misc_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = GFX_DEV_NAME,
	.fops = &gfx_fops,
};

/* ---- /proc/videograph/kflow_gfx ---- */

static struct proc_dir_entry *gfx_proc;

static int gfx_level_show(struct seq_file *m, void *v)
{
	seq_printf(m, "gfx_log_level %d\n", gfx_log_level);
	seq_printf(m, "%d:LOG_NONE %d:LOG_FLOW %d:LOG_DETAIL %d:TO_CONSOLE\n", LOG_NONE, LOG_FLOW,
		   LOG_DETAIL, TO_CONSOLE);
	return 0;
}

static int gfx_level_open(struct inode *inode, struct file *file)
{
	return single_open(file, gfx_level_show, NULL);
}

static ssize_t gfx_level_write(struct file *file, const char __user *ubuf, size_t count,
			       loff_t *ppos)
{
	int v;

	if (kstrtoint_from_user(ubuf, count, 0, &v) || v < LOG_NONE || v > TO_CONSOLE) {
		pr_err("kflow_gfx: Chekc gfx_log_level fail\n");
		return -EINVAL;
	}
	gfx_log_level = v;
	pr_info("Set gfx debug level(%d).\n", v);
	return count;
}

static const struct proc_ops gfx_level_ops = {
	.proc_open = gfx_level_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_write = gfx_level_write,
	.proc_release = single_release,
};

static int gfx_ver_show(struct seq_file *m, void *v)
{
	seq_printf(m, "GF Version: %s (open)\n", GFX_VERSION);
	return 0;
}

static int gfx_ver_open(struct inode *inode, struct file *file)
{
	return single_open(file, gfx_ver_show, NULL);
}

static const struct proc_ops gfx_ver_ops = {
	.proc_open = gfx_ver_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int gfx_proc_init(void)
{
	gfx_proc = proc_mkdir("videograph/kflow_gfx", NULL);
	if (!gfx_proc) {
		pr_err("kflow_gfx: create videograph/kflow_gfx proc failed.\n");
		return -ENOMEM;
	}
	if (!proc_create("dbglevel", 0644, gfx_proc, &gfx_level_ops) ||
	    !proc_create("ver", 0444, gfx_proc, &gfx_ver_ops)) {
		proc_remove(gfx_proc);
		return -ENOMEM;
	}
	return 0;
}

static void gfx_info_init(struct gfx_info *info)
{
	spin_lock_init(&info->lock);
	INIT_LIST_HEAD(&info->jobs);
	init_waitqueue_head(&info->wq);
}

static void gfx_caches_destroy(void)
{
	void **caches[] = { &gfx_ssca.head_cache, &gfx_ssca.cfg_cache, &gfx_age.head_cache,
			    &gfx_age.cfg_cache };
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(caches); i++) {
		if (*caches[i])
			ms_cache_destroy(*caches[i]);
		*caches[i] = NULL;
	}
}

static int __init kflow_gfx_init(void)
{
	int ret;

	pr_info("gfx flow %s (open)\n", GFX_VERSION);
	gfx_info_init(&gfx_ssca);
	gfx_info_init(&gfx_age);
	gfx_ssca.head_cache = ms_cache_create(sizeof(struct gfx2d_job_head), 4, 1,
					      "SSCA_flow_job_head");
	gfx_ssca.cfg_cache = ms_cache_create(sizeof(struct ssca_job_cfg), 8, 1,
					     "SSCA_flow_job_cfg");
	gfx_age.head_cache = ms_cache_create(sizeof(struct gfx2d_job_head), 4, 1,
					     "AGE_flow_job_head");
	gfx_age.cfg_cache = ms_cache_create(sizeof(struct age_job_cfg), 8, 1, "AGE_flow_job_cfg");
	if (!gfx_ssca.head_cache || !gfx_ssca.cfg_cache || !gfx_age.head_cache ||
	    !gfx_age.cfg_cache) {
		ret = -ENOMEM;
		goto err;
	}
	ret = misc_register(&gfx_misc_dev);
	if (ret) {
		pr_err("kflow_gfx: register misc device fail!\n");
		goto err;
	}
	ret = gfx_proc_init();
	if (ret) {
		misc_deregister(&gfx_misc_dev);
		goto err;
	}
	return 0;
err:
	gfx_caches_destroy();
	return ret;
}

static void __exit kflow_gfx_exit(void)
{
	misc_deregister(&gfx_misc_dev);
	proc_remove(gfx_proc);
	/* jobs a timed-out ioctl left to the drivers call back here: wait for them */
	wait_event(gfx_ssca.wq, list_empty_careful(&gfx_ssca.jobs));
	wait_event(gfx_age.wq, list_empty_careful(&gfx_age.jobs));
	gfx_caches_destroy();
	pr_info("kflow_gfx_exit\n");
}

module_init(kflow_gfx_init);
module_exit(kflow_gfx_exit);

MODULE_DESCRIPTION("NA51103 2D graphics flow, /dev/kflow_gfx (open kflow_gfx)");
MODULE_AUTHOR("OpenIPC");
MODULE_LICENSE("GPL");
MODULE_VERSION(GFX_VERSION);
