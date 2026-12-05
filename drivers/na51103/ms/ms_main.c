// SPDX-License-Identifier: GPL-2.0
/*
 * open_ms: memory service of the HDAL flow modules (vendor ms.ko, v2.58).
 *
 *	/dev/ms				buffer-pool ioctls (ms_pool.c)
 *	/proc/videograph/ms/dbglevel	log level
 *	/proc/videograph/ms/ver		version
 *	/proc/videograph/ms/cache	object caches
 *	/proc/videograph/ms/fixed/, varlen/	one file per pool (ms_pool.c)
 *	/proc/videograph/ms/fixed_pool_count, pool_max_used_sz, free_map,
 *	/proc/videograph/user_buf_info	(ms_pool.c)
 *
 * Object caches: ms_cache.c keeps the lists; here each cache gets a
 * spinlock (objects are taken and returned from interrupt context) and
 * caches that run low are extended from a work item, as the vendor does
 * from a timer.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <comm/log.h>
#include <kflow_common/ms.h>
#include "ms_cache.h"
#include <nvt_compat.h>
#include "ms_int.h"

#define MS_VERSION	"v2.58"

static int max_channels = 16;
module_param(max_channels, int, 0444);
MODULE_PARM_DESC(max_channels, "max channels");
static int max_pools;
module_param(max_pools, int, 0444);
MODULE_PARM_DESC(max_pools, "max_pools (informational)");
static int cache_run_cnt_alarm;
module_param(cache_run_cnt_alarm, int, 0644);
MODULE_PARM_DESC(cache_run_cnt_alarm, "ms cache run count alarm");

int ms_dbg_level;

struct ms_kcache {
	struct msc_cache c;
	spinlock_t lock;
	struct list_head node;
};

static LIST_HEAD(caches);
static DEFINE_SPINLOCK(caches_lock);
static atomic_t zalloc_count = ATOMIC_INIT(0);
static atomic_t zfree_count = ATOMIC_INIT(0);

#define ms_err(fmt, ...) do { \
	pr_err("ms: " fmt, ##__VA_ARGS__); \
	printm("MS", fmt, ##__VA_ARGS__); \
} while (0)

static struct ms_kcache *kcache(void *p)
{
	struct ms_kcache *k = p;

	if (!k || !msc_valid(&k->c)) {
		ms_err("invalid ms_cache_data(%p)\n", p);
		return NULL;
	}
	return k;
}

/* ---- background extension ---- */

static void extend_work_fn(struct work_struct *w)
{
	struct ms_kcache *k;
	unsigned long flags;

	spin_lock_irqsave(&caches_lock, flags);
	list_for_each_entry(k, &caches, node) {
		int i, n, done = 0;

		spin_lock(&k->lock);
		n = k->c.extend_pending ? k->c.extend : 0;
		k->c.extend_pending = 0;
		spin_unlock(&k->lock);
		/* the list may not change under us: caches_lock is held, so allocate atomically */
		for (i = 0; i < n; i++) {
			struct msc_item *it = msc_new_item(&k->c, 1);

			if (!it)
				break;
			spin_lock(&k->lock);
			msc_add_ready(&k->c, it);
			spin_unlock(&k->lock);
			done++;
		}
		if (n && ms_dbg_level > 0)
			printm("MS", "cache %s extended by %d (all %d)\n", k->c.name, done, k->c.all);
	}
	spin_unlock_irqrestore(&caches_lock, flags);
}
static DECLARE_WORK(extend_work, extend_work_fn);

/* ---- exported cache API ---- */

void *ms_cache_create(int size, int reserve_count, int can_extend, char *name)
{
	struct ms_kcache *k = kzalloc(sizeof(*k), GFP_KERNEL);
	unsigned long flags;

	if (!k)
		return NULL;
	if (msc_init(&k->c, size, reserve_count, can_extend, name) < 0) {
		ms_err("ms_cache_create(%s) failed: size %d reserve %d\n",
		       name ? name : "Unknown", size, reserve_count);
		kfree(k);
		return NULL;
	}
	spin_lock_init(&k->lock);
	spin_lock_irqsave(&caches_lock, flags);
	list_add_tail(&k->node, &caches);
	spin_unlock_irqrestore(&caches_lock, flags);
	return k;
}
EXPORT_SYMBOL(ms_cache_create);

void ms_cache_config(void *p_cache, int threshold_percent, int extend_percent)
{
	struct ms_kcache *k = kcache(p_cache);
	unsigned long flags;

	if (!k)
		return;
	spin_lock_irqsave(&k->lock, flags);
	if (msc_config(&k->c, threshold_percent, extend_percent) < 0)
		pr_err("ms: invalid argument for ms_cache_config. name(%s) val(%d,%d)\n",
		       k->c.name, threshold_percent, extend_percent);
	spin_unlock_irqrestore(&k->lock, flags);
}
EXPORT_SYMBOL(ms_cache_config);

int ms_cache_destroy(void *p_cache)
{
	struct ms_kcache *k = kcache(p_cache);
	unsigned long flags;
	int busy;

	if (!k)
		return 0;
	spin_lock_irqsave(&caches_lock, flags);
	list_del(&k->node);
	spin_unlock_irqrestore(&caches_lock, flags);
	flush_work(&extend_work);
	busy = msc_release(&k->c);
	if (busy > 0)
		pr_warn("ms: cache %s destroyed with %d objects in use\n", k->c.name, busy);
	kfree(k);
	return 0;
}
EXPORT_SYMBOL(ms_cache_destroy);

void *ms_cache_alloc(void *p_cache, int size)
{
	struct ms_kcache *k = kcache(p_cache);
	unsigned long flags;
	bool extend;
	void *p;

	if (!k)
		return NULL;
	spin_lock_irqsave(&k->lock, flags);
	p = msc_alloc(&k->c, size);
	extend = k->c.extend_pending;
	if (p && cache_run_cnt_alarm > 0 && k->c.running > cache_run_cnt_alarm)
		pr_warn("ms: need check item counts!: %s size(%d) reserve(%d), all_count(%d) = ready(%d) + running(%d)\n",
			k->c.name, k->c.size, k->c.reserve, k->c.all, k->c.ready, k->c.running);
	spin_unlock_irqrestore(&k->lock, flags);
	if (extend)
		schedule_work(&extend_work);
	if (!p) {
		if (size != k->c.size)
			ms_err("ms_cache_alloc(%s) fail! need_size(%d) != element_size(%d)\n",
			       k->c.name, size, k->c.size);
		else
			ms_err("can't extend ms_cache_mem. name(%s) size(%d) reserved(%d) max(%d)\n",
			       k->c.name, k->c.size, k->c.reserve, k->c.max_running);
	}
	return p;
}
EXPORT_SYMBOL(ms_cache_alloc);

int ms_cache_free(void *p_cache, void *buffer)
{
	struct ms_kcache *k = kcache(p_cache);
	unsigned long flags;
	int ret;

	if (!k)
		return 0;
	spin_lock_irqsave(&k->lock, flags);
	ret = msc_free(&k->c, buffer);
	spin_unlock_irqrestore(&k->lock, flags);
	if (ret < 0) {
		ms_err("invalid ms_cache_item(%p,%s)\n", buffer, k->c.name);
		return 0;
	}
	return 1;
}
EXPORT_SYMBOL(ms_cache_free);

/*
 * Lookup and creation happen under the cache lock, so two callers asking
 * for the same absent key share one object. The constructor runs after
 * the lock is dropped (it may sleep), as in the vendor module: a second
 * caller of the same key may get the object while it is being constructed.
 */
void *ms_cache_alloc_with_key(void *p_cache, unsigned long long key, int *access_cnt,
			      void (*fn_constructor)(void *user_buffer), int size)
{
	struct ms_kcache *k = kcache(p_cache);
	struct msc_item *it;
	unsigned long flags;
	bool extend, created = false;
	void *p;

	if (!k)
		return NULL;
	spin_lock_irqsave(&k->lock, flags);
	p = msc_find_key(&k->c, key);
	if (p) {
		it = msc_item_of(p);
		it->access_count++;
	} else {
		p = msc_alloc_keyed(&k->c, size, key);
		created = p != NULL;
	}
	if (p && access_cnt)
		*access_cnt = msc_item_of(p)->access_count;
	extend = k->c.extend_pending;
	spin_unlock_irqrestore(&k->lock, flags);
	if (extend)
		schedule_work(&extend_work);
	if (!p) {
		ms_err("ms_cache_alloc_with_key(%s) failed: size %d (element %d)\n", k->c.name,
		       size, k->c.size);
		return NULL;
	}
	if (created && fn_constructor)
		fn_constructor(p);
	return p;
}
EXPORT_SYMBOL(ms_cache_alloc_with_key);

int ms_cache_free_with_key(void *p_cache, void *buffer,
			   void (*fn_destructor)(void *user_buffer))
{
	struct ms_kcache *k = kcache(p_cache);
	struct msc_item *it;
	unsigned long flags;
	int left;

	if (!k || !buffer)
		return 0;
	it = msc_item_of(buffer);
	spin_lock_irqsave(&k->lock, flags);
	/* only a keyed object of this cache: another cache's object is not touched */
	if (it->magic != MSC_ITEM_MAGIC || it->cache != &k->c || !it->in_use || !it->keyed) {
		spin_unlock_irqrestore(&k->lock, flags);
		ms_err("ms_cache_free_with_key: %p is not a keyed object of %s\n", buffer,
		       k->c.name);
		return 0;
	}
	left = --it->access_count;
	spin_unlock_irqrestore(&k->lock, flags);
	if (left > 0)
		return 0;
	if (fn_destructor)
		fn_destructor(buffer);
	return ms_cache_free(p_cache, buffer);
}
EXPORT_SYMBOL(ms_cache_free_with_key);

void *ms_zalloc(unsigned int size)
{
	void *p = kzalloc(size, GFP_ATOMIC);

	if (!p) {
		ms_err("ms_zalloc fail. size(%u)\n", size);
		return NULL;
	}
	atomic_inc(&zalloc_count);
	return p;
}
EXPORT_SYMBOL(ms_zalloc);

void ms_free(void *p_buf)
{
	if (!p_buf)
		return;
	atomic_inc(&zfree_count);
	kfree(p_buf);
}
EXPORT_SYMBOL(ms_free);

/* the vendor's table, also printed on a dump request */
static void cache_table(struct seq_file *m)
{
	struct ms_kcache *k;
	unsigned long flags;

	seq_puts(m, "[MS Cache Data]\n");
	seq_puts(m, "name                size reserve     all   ready running     max\n");
	seq_puts(m, "----------------------------------------------------------------\n");
	spin_lock_irqsave(&caches_lock, flags);
	list_for_each_entry(k, &caches, node)
		seq_printf(m, "%s\t %7d %7d %7d %7d %7d %7d\n", k->c.name, k->c.size,
			   k->c.reserve, k->c.all, k->c.ready, k->c.running, k->c.max_running);
	spin_unlock_irqrestore(&caches_lock, flags);
	seq_puts(m, "----------------------------------------------------------------\n");
	seq_printf(m, "ms_zalloc: alloc(%d) free(%d)\n", atomic_read(&zalloc_count),
		   atomic_read(&zfree_count));
}

int ms_print_memory_status(char *buf)
{
	struct ms_kcache *k;
	unsigned long flags;
	int n = 0;

	spin_lock_irqsave(&caches_lock, flags);
	list_for_each_entry(k, &caches, node) {
		if (buf)
			n += scnprintf(buf + n, PAGE_SIZE - n, "%s %d %d %d %d %d\n", k->c.name,
				       k->c.size, k->c.all, k->c.ready, k->c.running,
				       k->c.max_running);
		else
			printk(KERN_INFO "%s\t %7d %7d %7d %7d %7d %7d\n", k->c.name, k->c.size,
			       k->c.reserve, k->c.all, k->c.ready, k->c.running, k->c.max_running);
	}
	spin_unlock_irqrestore(&caches_lock, flags);
	return n;
}
EXPORT_SYMBOL(ms_print_memory_status);

/* ---- /proc/videograph/ms ---- */

static struct proc_dir_entry *proc_dir;

static int cache_show(struct seq_file *m, void *v)
{
	cache_table(m);
	return 0;
}

static int cache_open(struct inode *inode, struct file *file)
{
	return single_open(file, cache_show, NULL);
}

static const struct proc_ops cache_fops = {
	.proc_open = cache_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int ver_show(struct seq_file *m, void *v)
{
	seq_printf(m, "MS version: %s (open_ms)\n", MS_VERSION);
	return 0;
}

static int ver_open(struct inode *inode, struct file *file)
{
	return single_open(file, ver_show, NULL);
}

static const struct proc_ops ver_fops = {
	.proc_open = ver_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int dbg_show(struct seq_file *m, void *v)
{
	seq_printf(m, "dbglevel = %d (0: error, 1: warning, 2: info, 3: flow)\n", ms_dbg_level);
	return 0;
}

static int dbg_open(struct inode *inode, struct file *file)
{
	return single_open(file, dbg_show, NULL);
}

static ssize_t dbg_write(struct file *file, const char __user *ubuf, size_t len, loff_t *off)
{
	int v, ret = kstrtoint_from_user(ubuf, len, 0, &v);

	if (ret)
		return ret;
	ms_dbg_level = v;
	return len;
}

static const struct proc_ops dbg_fops = {
	.proc_open = dbg_open,
	.proc_read = seq_read,
	.proc_write = dbg_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int proc_init(void)
{
	struct proc_dir_entry *fixed, *varlen;

	/* "videograph" belongs to open_log */
	proc_dir = proc_mkdir("videograph/ms", NULL);
	if (!proc_dir) {
		pr_err("ms: create videograph/ms proc failed (load open_log first)\n");
		return -ENOENT;
	}
	if (!proc_create("dbglevel", 0644, proc_dir, &dbg_fops) ||
	    !proc_create("ver", 0444, proc_dir, &ver_fops) ||
	    !proc_create("cache", 0444, proc_dir, &cache_fops))
		goto fail;
	fixed = proc_mkdir("fixed", proc_dir);
	varlen = proc_mkdir("varlen", proc_dir);
	if (!fixed || !varlen || ms_pool_init(proc_dir, fixed, varlen))
		goto fail;
	return 0;
fail:
	remove_proc_subtree("videograph/ms", NULL);
	return -ENOMEM;
}

/* ---- /dev/ms ---- */

static long ms_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	return ms_pool_ioctl(cmd, arg);
}

#if NVT_HAVE_COMPAT
static long ms_compat_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	return ms_pool_compat_ioctl(cmd, arg);
}
#endif

static const struct file_operations ms_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = ms_ioctl,
	NVT_COMPAT_IOCTL(ms_compat_ioctl)
};

static struct miscdevice ms_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "ms",
	.fops = &ms_fops,
};

static int __init ms_init(void)
{
	int ret = proc_init();

	if (ret)
		return ret;
	ret = misc_register(&ms_dev);
	if (ret) {
		ms_pool_exit();
		remove_proc_subtree("videograph/ms", NULL);
		return ret;
	}
	pr_info("open_ms %s (max_channels %d)\n", MS_VERSION, max_channels);
	return 0;
}

static void __exit ms_exit(void)
{
	struct ms_kcache *k, *n;

	misc_deregister(&ms_dev);
	ms_pool_exit();
	remove_proc_subtree("videograph/ms", NULL);
	cancel_work_sync(&extend_work);
	/* users destroy their caches before unloading; anything left is freed here */
	list_for_each_entry_safe(k, n, &caches, node) {
		pr_warn("ms: cache %s not destroyed by its user\n", k->c.name);
		list_del(&k->node);
		msc_release(&k->c);
		kfree(k);
	}
}

module_init(ms_init);
module_exit(ms_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Open replacement of the NA51103 HDAL ms.ko (memory service)");
MODULE_VERSION(MS_VERSION);
