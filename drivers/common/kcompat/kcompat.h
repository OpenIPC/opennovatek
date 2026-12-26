/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Kernel API compatibility for the open modules.
 *
 * The modules are written against Linux 5.10 (NA51103). NA51068 runs
 * Linux 4.9.118, where some of the interfaces they use do not exist yet or
 * have other signatures. A chip's Kbuild force-includes this header
 * (-include) so the shared sources build unchanged on both; on a kernel that
 * has the interface, each block here is compiled out.
 *
 * Only what the shared sources need is here. Missing kernel headers
 * (linux/build_bug.h, linux/sched/clock.h, ...) are stubbed in
 * kcompat/include/, which is searched after the kernel's own include paths.
 */
#ifndef _OPEN_KCOMPAT_H_
#define _OPEN_KCOMPAT_H_

#include <linux/version.h>

#if LINUX_VERSION_CODE < KERNEL_VERSION(5, 6, 0)
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <linux/mm.h>
#include <linux/timer.h>
#include <linux/uaccess.h>
#include <linux/platform_device.h>
#include <linux/device.h>
#include <linux/sched.h>

/*
 * struct proc_ops (5.6): before it, /proc files take a file_operations.
 * The member names map one to one.
 */
#define proc_ops		file_operations
#define proc_open		open
#define proc_read		read
#define proc_write		write
#define proc_lseek		llseek
#define proc_release		release
#define proc_poll		poll
#define proc_ioctl		unlocked_ioctl
#define proc_compat_ioctl	compat_ioctl
#define proc_mmap		mmap
/*
 * seq_read_iter (5.10): a seq_file /proc entry read through
 * .proc_read_iter is a plain .read = seq_read before it (4.9's
 * kernel_read() reads through .read too).
 */
#define proc_read_iter		read
#define seq_read_iter		seq_read
#endif /* < 5.6 */

#if LINUX_VERSION_CODE < KERNEL_VERSION(5, 8, 0)
/* mmap_lock wrappers (5.8) */
#define mmap_read_lock(mm)	down_read(&(mm)->mmap_sem)
#define mmap_read_unlock(mm)	up_read(&(mm)->mmap_sem)
#define mmap_write_lock(mm)	down_write(&(mm)->mmap_sem)
#define mmap_write_unlock(mm)	up_write(&(mm)->mmap_sem)
#endif

#if LINUX_VERSION_CODE < KERNEL_VERSION(5, 4, 0)
#ifndef fallthrough
#define fallthrough		__attribute__((__fallthrough__))
#endif
#endif

#if LINUX_VERSION_CODE < KERNEL_VERSION(5, 1, 0)
/* static_assert() with an optional message (5.1) */
#ifndef static_assert
#define static_assert(expr, ...)	__kc_static_assert(expr, ##__VA_ARGS__, #expr)
#define __kc_static_assert(expr, msg, ...)	_Static_assert(expr, msg)
#endif

/* devm_platform_ioremap_resource() (5.1) */
static inline void __iomem *
kc_devm_platform_ioremap_resource(struct platform_device *pdev, unsigned int index)
{
	return devm_ioremap_resource(&pdev->dev,
		platform_get_resource(pdev, IORESOURCE_MEM, index));
}
#define devm_platform_ioremap_resource	kc_devm_platform_ioremap_resource
#endif

#if LINUX_VERSION_CODE < KERNEL_VERSION(5, 4, 0)
/* platform_get_irq_optional() (5.4): the plain call minus the error print */
#define platform_get_irq_optional	platform_get_irq
#endif

#if LINUX_VERSION_CODE < KERNEL_VERSION(5, 3, 0)
#include <linux/i2c.h>
/* i2c_new_dummy_device() (5.3) returns an ERR_PTR, i2c_new_dummy() NULL */
static inline struct i2c_client *
kc_i2c_new_dummy_device(struct i2c_adapter *adap, u16 addr)
{
	struct i2c_client *c = i2c_new_dummy(adap, addr);

	return c ? c : ERR_PTR(-ENODEV);
}
#define i2c_new_dummy_device	kc_i2c_new_dummy_device
#endif

#if LINUX_VERSION_CODE < KERNEL_VERSION(4, 20, 0)
#include <linux/clk.h>
/* devm_clk_get_optional() (4.20): NULL when the clock is not there */
static inline struct clk *kc_devm_clk_get_optional(struct device *dev, const char *id)
{
	struct clk *c = devm_clk_get(dev, id);

	return (IS_ERR(c) && PTR_ERR(c) == -ENOENT) ? NULL : c;
}
#define devm_clk_get_optional	kc_devm_clk_get_optional
#endif

#if LINUX_VERSION_CODE < KERNEL_VERSION(4, 18, 0)
/*
 * linux/overflow.h (4.18): the sizes saturate at SIZE_MAX so that an
 * allocation with an overflowing count fails.
 */
static inline size_t kc_array_size(size_t a, size_t b)
{
	return (b && a > SIZE_MAX / b) ? SIZE_MAX : a * b;
}
static inline size_t kc_array3_size(size_t a, size_t b, size_t c)
{
	return kc_array_size(kc_array_size(a, b), c);
}
static inline size_t kc_struct_size(size_t base, size_t elem, size_t n)
{
	size_t s = kc_array_size(elem, n);

	return (s > SIZE_MAX - base) ? SIZE_MAX : base + s;
}
#define array_size(a, b)	kc_array_size(a, b)
#define array3_size(a, b, c)	kc_array3_size(a, b, c)
#define struct_size(p, member, n) \
	kc_struct_size(sizeof(*(p)), sizeof(*(p)->member), n)
#endif

#if LINUX_VERSION_CODE < KERNEL_VERSION(4, 17, 0)
/*
 * proc_create_single() (4.17): a seq_file with one show() and no private
 * data. Here the show function travels as the entry's data; m->private is
 * NULL, as it is with the real one.
 */
static int kc_single_open(struct inode *inode, struct file *file)
{
	return single_open(file, PDE_DATA(inode), NULL);
}
static const struct file_operations kc_single_fops __maybe_unused = {
	.owner = THIS_MODULE,
	.open = kc_single_open,
	.read = seq_read,
	.llseek = seq_lseek,
	.release = single_release,
};
static inline struct proc_dir_entry *
kc_proc_create_single(const char *name, umode_t mode, struct proc_dir_entry *parent,
		      int (*show)(struct seq_file *, void *))
{
	return proc_create_data(name, mode, parent, &kc_single_fops, show);
}
#define proc_create_single	kc_proc_create_single
#endif

#if LINUX_VERSION_CODE < KERNEL_VERSION(4, 15, 0)
/* timer_setup() / from_timer() (4.15) */
typedef void (*kc_timer_fn)(unsigned long);
#define timer_setup(timer, callback, flags) \
	__setup_timer((timer), (kc_timer_fn)(callback), (unsigned long)(timer), (flags))
#define from_timer(var, t, field)	container_of(t, typeof(*var), field)
#endif

#if LINUX_VERSION_CODE < KERNEL_VERSION(4, 20, 0)
#include <uapi/linux/sched/types.h>
/*
 * sched_setattr_nocheck() (4.16, and 4.19 does not export it to modules):
 * for a plain policy and priority, which is all the callers set,
 * sched_setscheduler_nocheck() does the same.
 */
static inline int kc_sched_setattr_nocheck(struct task_struct *p, const struct sched_attr *attr)
{
	struct sched_param sp = { .sched_priority = attr->sched_priority };

	return sched_setscheduler_nocheck(p, attr->sched_policy, &sp);
}
#define sched_setattr_nocheck	kc_sched_setattr_nocheck
#endif

#if LINUX_VERSION_CODE < KERNEL_VERSION(4, 11, 0)
/* vfs_getattr() grew a request mask and flags with statx (4.11) */
#ifndef STATX_BASIC_STATS
#define STATX_BASIC_STATS	0x7ffU
#endif
#ifndef AT_STATX_SYNC_AS_STAT
#define AT_STATX_SYNC_AS_STAT	0
#endif
static inline int kc_vfs_getattr(const struct path *path, struct kstat *st)
{
	return vfs_getattr((struct path *)path, st);
}
#define vfs_getattr(path, st, mask, flags)	kc_vfs_getattr(path, st)
#endif

#if LINUX_VERSION_CODE < KERNEL_VERSION(4, 14, 0)
/* sched_show_task() is not exported to modules before 4.14 */
#define sched_show_task(p)	show_stack(p, NULL)

/* kernel_read() / kernel_write() take a loff_t * since 4.14 */
static inline ssize_t kc_kernel_read(struct file *f, void *buf, size_t count, loff_t *pos)
{
	mm_segment_t old = get_fs();
	ssize_t r;

	set_fs(KERNEL_DS);
	r = vfs_read(f, (char __user *)buf, count, pos);
	set_fs(old);
	return r;
}
#define kernel_read(f, buf, count, pos)		kc_kernel_read(f, buf, count, pos)
#define kernel_write(f, buf, count, pos)	__kernel_write(f, buf, count, pos)
#endif

#if LINUX_VERSION_CODE < KERNEL_VERSION(4, 19, 0)
#include <linux/bitmap.h>
#include <linux/slab.h>
/* bitmap_zalloc() / bitmap_free() (4.19) */
static inline unsigned long *kc_bitmap_zalloc(unsigned int nbits, gfp_t flags)
{
	return kcalloc(BITS_TO_LONGS(nbits), sizeof(unsigned long), flags);
}
#define bitmap_zalloc(nbits, flags)	kc_bitmap_zalloc(nbits, flags)
#define bitmap_free(map)		kfree(map)
#endif

#if LINUX_VERSION_CODE < KERNEL_VERSION(4, 12, 0)
/* kvmalloc() (4.12): vmalloc for whatever kmalloc cannot give */
static inline void *kc_kvmalloc(size_t size, gfp_t flags)
{
	void *p = NULL;

	if (size <= PAGE_SIZE << PAGE_ALLOC_COSTLY_ORDER)
		p = kmalloc(size, flags | __GFP_NOWARN);
	if (!p && (flags & GFP_KERNEL) == GFP_KERNEL)
		p = __vmalloc(size, flags | __GFP_HIGHMEM, PAGE_KERNEL);
	return p;
}
#define kvmalloc(size, flags)	kc_kvmalloc(size, flags)
#define kvzalloc(size, flags)	kc_kvmalloc(size, (flags) | __GFP_ZERO)
#define kvmalloc_array(n, size, flags) \
	kc_kvmalloc(kc_array_size(n, size), flags)
#define kvcalloc(n, size, flags) \
	kc_kvmalloc(kc_array_size(n, size), (flags) | __GFP_ZERO)
#endif

#if LINUX_VERSION_CODE < KERNEL_VERSION(5, 9, 0)
#include <linux/interrupt.h>
/* tasklet_setup() / from_tasklet() (5.9): the callback gets the tasklet */
#ifndef from_tasklet
typedef void (*kc_tasklet_fn)(unsigned long);
#define tasklet_setup(t, callback) \
	tasklet_init((t), (kc_tasklet_fn)(callback), (unsigned long)(t))
#define from_tasklet(var, t, field)	container_of(t, typeof(*var), field)
#endif
#endif

#if LINUX_VERSION_CODE < KERNEL_VERSION(4, 16, 0)
/* __poll_t (4.16): poll methods return an unsigned int mask before it */
#include <linux/poll.h>
#include <uapi/linux/eventpoll.h>
typedef unsigned int __poll_t;
#endif

#endif /* _OPEN_KCOMPAT_H_ */
