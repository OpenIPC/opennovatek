// SPDX-License-Identifier: GPL-2.0
/*
 * open_em: entity manager of the HDAL flow modules (vendor em.ko v3.15).
 *
 *	/dev/em					property name queries, va -> pa
 *	/proc/videograph/em/dbglevel		log level 0..3
 *	/proc/videograph/em/entity		registered entities; "type 0|1" sets realtime
 *	/proc/videograph/em/user_process	pre/postprocess switches and queued hooks
 *	/proc/videograph/em/buffer_alloc	reserved buffers
 *	/proc/videograph/event			notifications per fd
 *
 * Load after open_kwrap, open_nvt_drv_sys, open_log and open_ms.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/slab.h>
#include <kwrap/cpu.h>
#include <kflow_common/ms.h>
#include <nvt_compat.h>
#include "em_int.h"

static int max_channels = 16;
module_param(max_channels, int, 0444);
MODULE_PARM_DESC(max_channels, "max channels");
static unsigned int max_vch;
module_param(max_vch, uint, 0444);
MODULE_PARM_DESC(max_vch, "max_vch");
static unsigned int latency_debug;
module_param(latency_debug, uint, 0644);
MODULE_PARM_DESC(latency_debug, "latency_debug");

unsigned int em_log_level;
struct em_caches em_cache;

/* ---- the layouts other modules see (32-bit ARM) ---- */

#define CHECK_OFF(type, field, off) \
	static_assert(offsetof(type, field) == (off), #type "." #field)
#if BITS_PER_LONG == 32
static_assert(sizeof(struct video_property_t) == 8, "video_property_t");
static_assert(sizeof(struct video_buf_t) == 0x34, "video_buf_t");
static_assert(sizeof(struct video_bufinfo_t) == 0xdc, "video_bufinfo_t");
static_assert(sizeof(struct video_entity_job_t) == 0x2d0, "video_entity_job_t");
static_assert(sizeof(struct video_entity_t) == 0x450, "video_entity_t");
static_assert(sizeof(struct video_entity_ops_t) == 40, "video_entity_ops_t");
static_assert(sizeof(struct video_user_param_t) == 32, "video_user_param_t");
static_assert(sizeof(struct video_user_work_t) == 0x898, "video_user_work_t");
static_assert(sizeof(struct em_param_name) == 84, "em_param_name");
CHECK_OFF(struct video_buf_t, addr_pa, 0x0c);
CHECK_OFF(struct video_buf_t, size, 0x20);
CHECK_OFF(struct video_buf_t, behavior_bitmap, 0x28);
CHECK_OFF(struct video_bufinfo_t, buf, 0x0c);
CHECK_OFF(struct video_entity_job_t, callback, 0x1c);
CHECK_OFF(struct video_entity_job_t, root_time, 0x28);
CHECK_OFF(struct video_entity_job_t, next_job, 0x30);
CHECK_OFF(struct video_entity_job_t, in_prop, 0x34);
CHECK_OFF(struct video_entity_job_t, out_prop, 0x3c);
CHECK_OFF(struct video_entity_job_t, in_buf, 0x44);
CHECK_OFF(struct video_entity_job_t, out_buf, 0x120);
CHECK_OFF(struct video_entity_job_t, out_buf.buf[0].addr_pa, 0x138);
CHECK_OFF(struct video_entity_job_t, em_user_priv, 0x1fc);
CHECK_OFF(struct video_entity_job_t, container, 0x200);
CHECK_OFF(struct video_entity_job_t, putjob_list, 0x208);
CHECK_OFF(struct video_entity_job_t, internal_flags, 0x218);
CHECK_OFF(struct video_entity_job_t, flow_log_idx, 0x29c);
CHECK_OFF(struct video_entity_t, chips, 0x24);
CHECK_OFF(struct video_entity_t, ops, 0x30);
CHECK_OFF(struct video_entity_t, func, 0x434);
CHECK_OFF(struct video_entity_t, entity_list, 0x438);
CHECK_OFF(struct video_entity_t, realtime, 0x444);
CHECK_OFF(struct video_entity_ops_t, register_clock, 0x14);
CHECK_OFF(struct video_user_work_t, in_param, 0x60);
CHECK_OFF(struct video_user_work_t, first_job, 0x860);
CHECK_OFF(struct video_user_work_t, em_cb_func, 0x870);
CHECK_OFF(struct video_user_work_t, extra_in_data, 0x890);
CHECK_OFF(struct em_param_name, type, 64);
#endif
static_assert(sizeof(struct em_list) == sizeof(struct list_head), "em_list");
static_assert(sizeof(void *) == sizeof(struct rb_root), "root_node");

/* ---- caches (named as the vendor's) ---- */

static void caches_destroy(void)
{
	void **c = (void **)&em_cache;
	int i;

	for (i = 0; i < sizeof(em_cache) / sizeof(void *); i++)
		if (c[i])
			ms_cache_destroy(c[i]);
	memset(&em_cache, 0, sizeof(em_cache));
}

static int caches_create(void)
{
	int n = max_channels > 0 ? max_channels : 16;

	em_cache.container = ms_cache_create(sizeof(struct em_container), n * 4, 1, "EM_container");
	em_cache.param = ms_cache_create(EM_PARAM_BYTES, 24, 1, "EM_param");
	em_cache.job = ms_cache_create(sizeof(struct video_entity_job_t), 32, 1, "EM_usr_job");
	em_cache.process = ms_cache_create(sizeof(struct em_process), 32, 1, "EM_process");
	em_cache.out_prop = ms_cache_create(EM_PROP_BYTES, 32, 1, "EM_usr_out_prop");
	em_cache.in_prop = ms_cache_create(EM_IN_PROP_BYTES, 32, 1, "EM_usr_in_prop");
	em_cache.buf_prop = ms_cache_create(EM_PROP_BYTES, 32, 1, "EM_buf_prop");
	em_cache.buf_handle = ms_cache_create(sizeof(struct em_buf_handle), 64, 1,
					      "EM_reserve_buf");
	if (!em_cache.container || !em_cache.param || !em_cache.job || !em_cache.process ||
	    !em_cache.out_prop || !em_cache.in_prop || !em_cache.buf_prop || !em_cache.buf_handle) {
		caches_destroy();
		return -ENOMEM;
	}
	return 0;
}

/* ---- /proc ---- */

static struct proc_dir_entry *proc_dir;

#define SEQ_FOPS(name, show_fn, write_fn) \
static int name##_open(struct inode *inode, struct file *file) \
{ \
	return single_open(file, show_fn, NULL); \
} \
static const struct proc_ops name##_fops = { \
	.proc_open = name##_open, \
	.proc_read = seq_read, \
	.proc_write = write_fn, \
	.proc_lseek = seq_lseek, \
	.proc_release = single_release, \
}

static int dbg_show(struct seq_file *m, void *v)
{
	seq_printf(m, "log_level = %u (0: errors, 1: flow, 2: detail, 3: all)\n", em_log_level);
	return 0;
}

static ssize_t dbg_write(struct file *f, const char __user *ubuf, size_t len, loff_t *off)
{
	unsigned int v;
	int ret = kstrtouint_from_user(ubuf, len, 0, &v);

	if (ret)
		return ret;
	em_log_level = v;
	return len;
}
SEQ_FOPS(dbg, dbg_show, dbg_write);

static int entity_show(struct seq_file *m, void *v)
{
	struct video_entity_t *e;
	struct list_head *l;
	unsigned long flags;
	int i = 0;

	seq_puts(m, "idx type         chips engines minors realtime name\n");
	seq_puts(m, "------------------------------------------\n");
	spin_lock_irqsave(&em_entity_lock, flags);
	for_each_entity(e, l) {
		char t[24];

		snprintf(t, sizeof(t), "%s(0x%x)", em_type_name(e->type), e->type);
		seq_printf(m, "%2d  %-15s %2d    %2d    %3d    %d       %s\n", i++, t, e->chips,
			   e->engines, e->minors, e->realtime == REALTIME_TASKLET, e->name);
	}
	spin_unlock_irqrestore(&em_entity_lock, flags);
	seq_puts(m, "Realtime Usage: echo [type id] [0/1] > /proc/videograph/em/entity\n");
	return 0;
}

static ssize_t entity_write(struct file *f, const char __user *ubuf, size_t len, loff_t *off)
{
	struct video_entity_t *e;
	struct list_head *l;
	unsigned long flags;
	unsigned int type, rt;
	char buf[32];

	if (len >= sizeof(buf) || copy_from_user(buf, ubuf, len))
		return -EINVAL;
	buf[len] = 0;
	if (sscanf(buf, "%i %u", &type, &rt) != 2)
		return -EINVAL;
	spin_lock_irqsave(&em_entity_lock, flags);
	for_each_entity(e, l)
		if (e->type == type)
			e->realtime = rt ? REALTIME_TASKLET : REALTIME_KTHREAD;
	spin_unlock_irqrestore(&em_entity_lock, flags);
	return len;
}
SEQ_FOPS(entity, entity_show, entity_write);

static void containers_show(struct seq_file *m, bool notify)
{
	struct video_entity_t *e;
	struct list_head *l;
	unsigned long flags;

	spin_lock_irqsave(&em_entity_lock, flags);
	for_each_entity(e, l) {
		struct rb_node *n;

		spin_lock(&em_container_lock);
		for (n = rb_first(entity_root(e)); n; n = rb_next(n)) {
			struct em_container *c = rb_entry(n, struct em_container, node);
			int i;

			if (notify) {
				seq_printf(m, "%s_%u_%u_%u fd 0x%08x:", e->name, EM_FD_CHIP(c->fd),
					   EM_FD_ENGINE(c->fd), EM_FD_MINOR(c->fd), c->fd);
				for (i = 0; i < VG_NOTIFY_TYPE_COUNT; i++)
					seq_printf(m, " %u", c->notify[i].total);
				seq_puts(m, "\n");
			} else {
				struct em_process *p;
				int pre = 0, post = 0;

				spin_lock(&em_process_lock);
				list_for_each_entry(p, &c->pre_list, list)
					pre++;
				list_for_each_entry(p, &c->post_list, list)
					post++;
				spin_unlock(&em_process_lock);
				if (pre || post)
					seq_printf(m, "fd 0x%08x pre %d post %d\n", c->fd, pre, post);
			}
		}
		spin_unlock(&em_container_lock);
	}
	spin_unlock_irqrestore(&em_entity_lock, flags);
}

static int event_show(struct seq_file *m, void *v)
{
	int i;

	seq_puts(m, "notify counts (no_new_job hw_delayed frame_drop signal_loss signal_present framerate_change hw_config_change tamper_alarm tamper_release au_underrun au_overrun)\n");
	seq_puts(m, "total:");
	for (i = 0; i < VG_NOTIFY_TYPE_COUNT; i++)
		seq_printf(m, " %u", em_notify_counts[i]);
	seq_puts(m, "\n");
	containers_show(m, true);
	return 0;
}
SEQ_FOPS(event, event_show, NULL);

static int user_process_show(struct seq_file *m, void *v)
{
	seq_printf(m, "preprocess %d postprocess %d\n", em_preprocess_enabled,
		   em_postprocess_enabled);
	containers_show(m, false);
	seq_puts(m, "Usage: echo [preprocess 0/1] [postprocess 0/1] > /proc/videograph/em/user_process\n");
	return 0;
}

static ssize_t user_process_write(struct file *f, const char __user *ubuf, size_t len,
				  loff_t *off)
{
	int pre, post;
	char buf[32];

	if (len >= sizeof(buf) || copy_from_user(buf, ubuf, len))
		return -EINVAL;
	buf[len] = 0;
	if (sscanf(buf, "%d %d", &pre, &post) != 2)
		return -EINVAL;
	em_preprocess_enabled = !!pre;
	em_postprocess_enabled = !!post;
	return len;
}
SEQ_FOPS(user_process, user_process_show, user_process_write);

static int buffer_alloc_show(struct seq_file *m, void *v)
{
	struct em_buf_handle *h;
	unsigned long flags;

	seq_puts(m, "jid      FD         Dir  Alloc  PA\n");
	spin_lock_irqsave(&em_buf_lock, flags);
	list_for_each_entry(h, &em_buf_handles, list)
		seq_printf(m, "%-8u %-#10x %-4s %-5s  %#x\n", h->jid, h->fd, h->dir ? "out" : "in",
			   h->in_use ? "yes" : "fail", h->pa);
	spin_unlock_irqrestore(&em_buf_lock, flags);
	return 0;
}
SEQ_FOPS(buffer_alloc, buffer_alloc_show, NULL);

int em_proc_init(void)
{
	/* "videograph" belongs to open_log */
	proc_dir = proc_mkdir("videograph/em", NULL);
	if (!proc_dir) {
		pr_err("em: Error to create driver proc, please insert log.ko first.\n");
		return -ENOENT;
	}
	if (!proc_create("dbglevel", 0644, proc_dir, &dbg_fops) ||
	    !proc_create("entity", 0644, proc_dir, &entity_fops) ||
	    !proc_create("user_process", 0644, proc_dir, &user_process_fops) ||
	    !proc_create("buffer_alloc", 0444, proc_dir, &buffer_alloc_fops) ||
	    !proc_create("videograph/event", 0444, NULL, &event_fops)) {
		em_proc_exit();
		return -ENOMEM;
	}
	return 0;
}

void em_proc_exit(void)
{
	remove_proc_entry("videograph/event", NULL);
	remove_proc_subtree("videograph/em", NULL);
}

/* ---- /dev/em ---- */

/*
 * c: a 32-bit caller on the AArch64 kernel. Only VA_TO_PA differs: its
 * address is a long (the aarch64 em.ko copies 8 bytes), 32 bits for an
 * AArch32 caller; the name structures are alike.
 */
static long em_do_ioctl(unsigned int cmd, void __user *uarg, bool c)
{
	switch (cmd) {
	case EM_IOCTL_VA_TO_PA: {
		unsigned long a;

		if (c) {
			u32 a32;

			if (copy_from_user(&a32, uarg, sizeof(a32)))
				return -EFAULT;
			a32 = vos_cpu_get_phy_addr(a32);
			return copy_to_user(uarg, &a32, sizeof(a32)) ? -EFAULT : 0;
		}
		if (copy_from_user(&a, uarg, sizeof(a)))
			return -EFAULT;
		a = vos_cpu_get_phy_addr(a);
		return copy_to_user(uarg, &a, sizeof(a)) ? -EFAULT : 0;
	}
	case EM_IOCTL_QUERY_ID_SET: {
		struct em_param_name *set;
		size_t sz = sizeof(*set) * EM_QUERY_SET_LEN;
		int i, ret = 0;

		set = kmalloc(sz, GFP_KERNEL);
		if (!set)
			return -ENOMEM;
		if (copy_from_user(set, uarg, sz)) {
			kfree(set);
			return -EFAULT;
		}
		for (i = 0; i < EM_QUERY_SET_LEN && set[i].name[0]; i++) {
			set[i].name[EM_QUERY_NAME_LEN - 1] = 0;
			set[i].id = em_prop_id(set[i].name);
		}
		if (copy_to_user(uarg, set, sz))
			ret = -EFAULT;
		kfree(set);
		return ret;
	}
	case EM_IOCTL_QUERY_STR: {
		struct em_param_name q;

		if (copy_from_user(&q, uarg, sizeof(q)))
			return -EFAULT;
		if (em_prop_name(q.id, q.name) < 0)
			return -EFAULT;
		return copy_to_user(uarg, &q, sizeof(q)) ? -EFAULT : 0;
	}
	case EM_IOCTL_TEST_CASES:
		em_err("the em self test (ioctl 0x%x) is not implemented by open_em\n", cmd);
		return -ENOTTY;
	default:
		return 0;	/* as the vendor */
	}
}

static long em_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	return em_do_ioctl(cmd, (void __user *)arg, false);
}

#if NVT_HAVE_COMPAT
static long em_compat_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	return em_do_ioctl(cmd, compat_ptr(arg), true);
}
#endif

static const struct file_operations em_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = em_ioctl,
	NVT_COMPAT_IOCTL(em_compat_ioctl)
};

static struct miscdevice em_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "em",
	.fops = &em_fops,
};

static int __init em_init(void)
{
	int ret;

	ret = caches_create();
	if (ret)
		return ret;
	em_entity_init();
	ret = em_job_init();
	if (ret)
		goto err_caches;
	ret = em_proc_init();
	if (ret)
		goto err_job;
	ret = misc_register(&em_dev);
	if (ret)
		goto err_proc;
	pr_info("open_em %s (max_channels %d)\n", EM_VERSION, max_channels);
	return 0;
err_proc:
	em_proc_exit();
err_job:
	em_job_exit();
err_caches:
	caches_destroy();
	return ret;
}

static void __exit em_exit(void)
{
	struct video_entity_t *e;
	struct list_head *l;
	unsigned long flags;

	misc_deregister(&em_dev);
	em_proc_exit();
	em_job_exit();
	/* entities hold a reference on em, so none can be left; be safe anyway */
	spin_lock_irqsave(&em_entity_lock, flags);
	for_each_entity(e, l)
		pr_warn("em: entity %s still registered at unload\n", e->name);
	spin_unlock_irqrestore(&em_entity_lock, flags);
	em_buf_handles_free();
	em_entity_exit();
	caches_destroy();
}

module_init(em_init);
module_exit(em_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Open replacement of the NA51103 HDAL em.ko (entity manager)");
MODULE_VERSION(EM_VERSION);
