// SPDX-License-Identifier: GPL-2.0
/*
 * open_dei_motion on NA51068: the DEI321 engine (open_dei321_drv's
 * kdrv_dei321_trigger) as a motion detector on progressive pictures, for
 * an NVR's or DVR's detection gate. The device, its ABI and its use of the
 * engine are NA51103's (../../na51103/dei_motion,
 * include/kdrv_videoprocess/dei_motion_abi.h); the job is a
 * struct dei321_config_s here (dei_motion68_logic.h). docs/dei321.md,
 * "Motion of progressive pictures".
 *
 * Its jobs go through the driver's queue, a list of one job each, so a
 * DVR's capture deinterlacing (kflow_di) and these take turns on the
 * engine; neither touches the other's buffers.
 */
#include <linux/capability.h>
#include <linux/completion.h>
#include <linux/device.h>
#include <linux/dma-mapping.h>
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/ktime.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include "dei_motion68_logic.h"

#define DM_TIMEOUT_MS	2000	/* open_dei321_drv fails a list after 1 s */

struct dm_buf {
	void *va;
	dma_addr_t pa;
	size_t size;
};

struct dm_slot {
	struct dm_buf ref;	/* the reference, read and written in place, where the caller has none */
	struct dm_buf var;
	struct dm_buf mot;
	u64 ref_pa;		/* the reference in use */
	u16 w, h, stride;	/* what the reference holds */
	u8 primed;
};

struct dm_file {
	struct mutex lock;
	struct dm_slot slot[DEI_MOTION_SLOTS];
	struct dm_buf dst;	/* written, never read: the engine wants a destination */
};

struct dm_job {
	struct dei321_job_list_s list;
	struct dei321_config_s cfg;
	struct completion done;
	u64 t_done;
};

static struct device *dm_dev;

static int dm_alloc(struct dm_buf *b, size_t size)
{
	b->va = dma_alloc_coherent(dm_dev, size, &b->pa, GFP_KERNEL | __GFP_NOWARN);
	if (!b->va)
		return -ENOMEM;
	b->size = size;
	memset(b->va, 0, size);
	return 0;
}

static void dm_free(struct dm_buf *b)
{
	if (b->va)
		dma_free_coherent(dm_dev, b->size, b->va, b->pa);
	memset(b, 0, sizeof(*b));
}

static void dm_slot_free(struct dm_slot *s)
{
	dm_free(&s->ref);
	dm_free(&s->var);
	dm_free(&s->mot);
	memset(s, 0, sizeof(*s));
}

/* from the driver's interrupt thread */
static void dm_cb(void *param)
{
	struct dm_job *j = container_of((struct dei321_job_list_s *)param, struct dm_job, list);

	j->t_done = ktime_get_ns();
	complete(&j->done);
}

static long dm_run(struct dm_file *f, struct dei_motion_req *q)
{
	size_t ref_sz = (size_t)q->stride * q->h, dst_sz = (size_t)q->w * q->h;
	struct dm68_bufs b;
	unsigned int r, rows, cols;
	struct dm_slot *s;
	struct dm_job *j;
	u64 t0;
	int ret = 0;

	if (dm68_check(q))
		return -EINVAL;
	s = &f->slot[q->slot];
	/* the module's own reference: another size, or the caller's now */
	if (s->ref.va && (q->ref_pa || s->ref.size < ref_sz || s->stride != q->stride))
		dm_free(&s->ref);
	if ((!s->var.va && (dm_alloc(&s->var, DM68_VAR_SZ) || dm_alloc(&s->mot, DM68_MOT_SZ))) ||
	    (!q->ref_pa && !s->ref.va && dm_alloc(&s->ref, ref_sz))) {
		dm_slot_free(s);
		return -ENOMEM;
	}
	if (!q->dst_pa && f->dst.size < dst_sz) {
		dm_free(&f->dst);
		if (dm_alloc(&f->dst, dst_sz))
			return -ENOMEM;
	}
	b.ref = q->ref_pa ? (u32)q->ref_pa : (u32)s->ref.pa;
	if ((q->flags & DEI_MOTION_RESET) || s->w != q->w || s->h != q->h ||
	    s->stride != q->stride || s->ref_pa != b.ref) {
		memset(s->var.va, 0, DM68_VAR_SZ);
		s->primed = 0;
	}
	s->ref_pa = b.ref;
	s->w = q->w;
	s->h = q->h;
	s->stride = q->stride;

	j = kzalloc(sizeof(*j), GFP_KERNEL);
	if (!j)
		return -ENOMEM;
	init_completion(&j->done);
	b.var = (u32)s->var.pa;
	b.mot = (u32)s->mot.pa;
	b.dst = q->dst_pa ? (u32)q->dst_pa : (u32)f->dst.pa;
	b.primed = s->primed;
	dm68_build(&j->cfg, q, &b);
	VOS_INIT_LIST_HEAD(&j->list.job_list);
	VOS_INIT_LIST_HEAD(&j->list.drv_job_list);
	VOS_INIT_LIST_HEAD(&j->cfg.config_list);
	vos_list_add_tail(&j->cfg.config_list, &j->list.job_list);
	j->list.job_num = 1;
	j->list.callback = dm_cb;
	memset(s->mot.va, 0, DM68_MOT_SZ);
	wmb();
	t0 = ktime_get_ns();
	kdrv_dei321_trigger(0, &j->list);
	if (!wait_for_completion_timeout(&j->done, msecs_to_jiffies(DM_TIMEOUT_MS))) {
		/* the driver fails a list that hangs; its callback still comes */
		wait_for_completion(&j->done);
		ret = -ETIMEDOUT;
	}
	q->status = j->cfg.job_status == STATUS_DONE ? 0 : j->cfg.job_status;
	q->eng_us = (u32)div_u64(j->t_done - t0, 1000);
	kfree(j);
	if (!ret && q->status)
		ret = -EIO;
	if (ret) {
		s->primed = 0;
		return ret;
	}

	q->first = !s->primed;
	s->primed = 1;
	dm68_map_shape(q, &rows, &cols);
	q->rows = rows;
	q->cols = cols;
	q->blocks = 0;
	memset(q->map, 0, sizeof(q->map));
	if (!q->first)
		for (r = 0; r < rows; r++) {
			q->map[r] = READ_ONCE(((u32 *)s->mot.va)[r]) & ((1u << cols) - 1);
			q->blocks += hweight32(q->map[r]);
		}
	return 0;
}

static long dm_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct dm_file *f = file->private_data;
	struct dei_motion_req q;
	u32 slot;
	long ret;

	switch (cmd) {
	case DEI_MOTION_IOC_RUN:
		/* the engine reads and writes the physical addresses it is given */
		if (!capable(CAP_SYS_RAWIO))
			return -EPERM;
		if (copy_from_user(&q, (void __user *)arg, sizeof(q)))
			return -EFAULT;
		mutex_lock(&f->lock);
		ret = dm_run(f, &q);
		mutex_unlock(&f->lock);
		if (ret && ret != -EIO && ret != -ETIMEDOUT)
			return ret;
		/* a job that ran: its status and time too when it failed */
		if (copy_to_user((void __user *)arg, &q, sizeof(q)))
			return -EFAULT;
		return ret;
	case DEI_MOTION_IOC_FORGET:
		if (get_user(slot, (u32 __user *)arg))
			return -EFAULT;
		if (slot >= DEI_MOTION_SLOTS)
			return -EINVAL;
		mutex_lock(&f->lock);
		dm_slot_free(&f->slot[slot]);
		mutex_unlock(&f->lock);
		return 0;
	}
	return -ENOTTY;
}

static int dm_open(struct inode *inode, struct file *file)
{
	struct dm_file *f = kzalloc(sizeof(*f), GFP_KERNEL);

	if (!f)
		return -ENOMEM;
	mutex_init(&f->lock);
	file->private_data = f;
	return 0;
}

static int dm_release(struct inode *inode, struct file *file)
{
	struct dm_file *f = file->private_data;
	int i;

	for (i = 0; i < DEI_MOTION_SLOTS; i++)
		dm_slot_free(&f->slot[i]);
	dm_free(&f->dst);
	kfree(f);
	return 0;
}

static const struct file_operations dm_fops = {
	.owner = THIS_MODULE,
	.open = dm_open,
	.release = dm_release,
	.unlocked_ioctl = dm_ioctl,
};

static struct miscdevice dm_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "dei_motion",
	.fops = &dm_fops,
	.mode = 0600,
};

static int __init dm_init(void)
{
	struct device_node *np;
	struct platform_device *pdev;
	int ret;

	/* the engine's device, for the DMA buffers; open_dei321_drv bound to it */
	np = of_find_compatible_node(NULL, NULL, "nvt,dei321");
	pdev = np ? of_find_device_by_node(np) : NULL;
	of_node_put(np);
	if (!pdev || !pdev->dev.driver) {
		if (pdev)
			put_device(&pdev->dev);
		pr_err("dei_motion: no DEI321 engine (open_dei321_drv)\n");
		return -ENODEV;
	}
	dm_dev = &pdev->dev;
	ret = misc_register(&dm_misc);
	if (ret) {
		put_device(dm_dev);
		return ret;
	}
	pr_info("dei_motion: /dev/dei_motion on %s\n", dev_name(dm_dev));
	return 0;
}

static void __exit dm_exit(void)
{
	misc_deregister(&dm_misc);
	put_device(dm_dev);
}

module_init(dm_init);
module_exit(dm_exit);
MODULE_DESCRIPTION("DEI321 engine as a motion detector on progressive pictures");
MODULE_LICENSE("GPL");
