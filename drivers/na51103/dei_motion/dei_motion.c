// SPDX-License-Identifier: GPL-2.0
/*
 * open_dei_motion: the DEI engine (open_kdrv_dei, dei_drv_ctl_put_job) as a
 * motion detector on progressive pictures, for an NVR's detection gate:
 * the recorder looks at a camera with the neural network only when
 * something in the picture moved. ABI:
 * include/kdrv_videoprocess/dei_motion_abi.h; how the engine is used:
 * docs/dei.md, "Motion of progressive pictures".
 *
 * The engine takes 4:2:2 only. A luma plane is handed to it as a packed
 * 4:2:2 frame of w / 2 pixels a line (its Y the odd bytes, its chroma the
 * even ones: luma all the same), interleaved, its window the whole frame's
 * height. TMNR compares the picture with the slot's reference and writes
 * the result back over it (rlt_w, the reference read and written in
 * place, one buffer a stream): next time the reference is this picture as
 * the engine denoised it, and the motion map (DMA 7) says which blocks of
 * 32 lines by 100 / 128 engine pixels (200 / 256 luma pixels) moved,
 * beyond the variance it learned for each block (DMA 6).
 *
 * Measured on the NT98332 at 640x384: 0.65-0.75 ms of engine time; the
 * maps of a reference read in place, a pair of them in turn and the
 * previous raw picture were the same on 40-picture sequences of 7
 * cameras. Without a destination channel the engine writes no map, so a
 * destination it writes and nobody reads is kept per open file.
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
#include <kdrv_videoprocess/kdrv_dei.h>
#include <kdrv_videoprocess/dei_motion_abi.h>

#define DM_VAR_SZ	0x1000	/* TMNR variance (DMA 6): what the vendor's kflow allocates */
#define DM_MOT_SZ	0x200	/* TMNR motion map (DMA 7) */
#define DM_TIMEOUT_MS	2000	/* open_kdrv_dei fails a list after 1 s */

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
	struct dei_drv_job_head head;
	struct dei_drv_job job;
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

/* The nine block thresholds, as the vendor's kflow computes them (from its
 * buffer, the window there; here the window's): first column 100 pixels,
 * then 128; 32-line rows */
static void dm_motion_th(unsigned short th[9], unsigned int mult, unsigned int bg_w, unsigned int bg_h)
{
	int i, r = ((int)bg_w - 100) % 128;
	unsigned int rw = r > 0 ? (unsigned int)r : 128;
	unsigned int rh = (bg_h & 0x1f) ? (bg_h & 0x1f) : 32;

	th[0] = mult * 100 * 32 / 100;
	th[1] = mult * 128 * 32 / 100;
	th[2] = rw * mult * 32 / 100;
	th[3] = th[0];
	th[4] = th[1];
	th[5] = th[2];
	th[6] = rh * mult * 100 / 100;
	th[7] = rh * mult * 128 / 100;
	th[8] = rh * rw * mult / 100;
	/* all but the first two fields are 12 bits: a larger factor stays at their top */
	for (i = 2; i < 9; i++)
		th[i] = min_t(unsigned short, th[i], 0xfff);
}

static void dm_build(struct dei_drv_job_cfg *c, const struct dei_motion_req *q, struct dm_slot *s,
		     struct dm_file *f)
{
	unsigned int bw = q->stride / 2, w = q->w / 2, h = q->h, off = bw * 2;
	struct dei_drv_tmnr *t = &c->tmnr;
	struct dei_drv_di *d = &c->di;

	memset(c, 0, sizeof(*c));
	c->src.fmt = DEI_DRV_SRC_YUV422_INTER;
	c->src.addr[0] = (u32)q->luma_pa;
	c->src.addr[1] = (u32)q->luma_pa + off;
	c->src.bg_w = bw;
	c->src.bg_h = h;	/* the frame's height: a field's processes the top half only */
	c->src.w = w;
	c->src.h = h;

	c->dst.fmt = DEI_DRV_DST_YUV422;
	c->dst.addr[0] = q->dst_pa ? (u32)q->dst_pa : (u32)f->dst.pa;
	c->dst.bg_w = w;
	c->dst.bg_h = h;
	c->dst.w = w;
	c->dst.h = h;
	c->ch_en[0] = 1;

	/* the reference in place; a slot's first picture is compared with itself */
	c->ref_r = c->src;
	c->ref_r.fmt = DEI_DRV_REF_YUV422_INTER;
	c->ref_w = c->ref_r;
	c->ref_w.addr[0] = (u32)s->ref_pa;
	c->ref_w.addr[1] = (u32)s->ref_pa + off;
	if (s->primed) {
		c->ref_r.addr[0] = c->ref_w.addr[0];
		c->ref_r.addr[1] = c->ref_w.addr[1];
	}

	t->en = 1;
	t->learn_en = 1;
	t->rlt_w = 1;
	t->var_addr = (u32)s->var.pa;
	t->motion_addr = (u32)s->mot.pa;
	t->y_var = q->y_var ? q->y_var : 8;
	t->cb_var = 12;
	t->cr_var = 12;
	t->k = 3;
	t->auto_recover = 1;
	t->rapid_recover = 1;
	t->trade_thres = 64;
	t->suppress_strength = 24;
	t->nf = 5;
	t->var_offset = 2;
	t->td_gmm_motion_th = 8;
	t->motion_var = 8;
	t->fcs_th = 16;
	t->fcs_weight = 8;
	/* the window's width: a padded buffer's would size the last column wrong */
	dm_motion_th(t->motion_th, q->mult ? q->mult : 1, w, h);
	t->dpr_motion_th = 64;
	t->dpr_cnt_th = 1;

	/* the deinterlacer's own, as the board test ran it (its output unread) */
	d->spdi_en = 1;
	d->top_motion_en = 1;
	d->bot_motion_en = 1;
	d->auto_th_en = 1;
	d->strong_md_en = 1;
	d->mmb_en = 1;
	d->smb_en = 1;
	d->emb_en = 1;
	d->lmb_en = 1;
	d->corner_detect_en = 1;
	d->strong_edge = 40;
	d->strong_md_th = 40;
	d->md_th = 10;
	d->line_admit = 4;
	d->lmb_th = 6;
	d->mmb_th = 16;
	d->smb_th = 4;
	d->emb_th = 8;
	d->ela_h_th = 60;
	d->ela_l_th = 20;
	d->mmb_scene_change_en = 1;
	d->mmb_scene_change_th = 1080;
}

static void dm_cb(struct dei_drv_job_head *h)
{
	struct dm_job *j = container_of(h, struct dm_job, head);

	j->t_done = ktime_get_ns();
	complete(&j->done);
}

/* a buffer of `size` bytes at `pa` ends past 4 GiB (no wrap: size < 4 GiB) */
static bool dm_past_4g(u64 pa, u64 size)
{
	return pa > 0x100000000ull - size;
}

static int dm_check(const struct dei_motion_req *q)
{
	u64 ref_sz = (u64)q->stride * q->h, dst_sz = (u64)q->w * q->h;

	/* the engine's buffer width (stride / 2) is a 13-bit field */
	if (q->slot >= DEI_MOTION_SLOTS || !q->luma_pa || (q->luma_pa & 7) ||
	    q->w < 64 || q->w > 1920 || (q->w & 31) || q->h < 64 || q->h > 1088 || (q->h & 31) ||
	    q->stride < q->w || (q->stride & 7) || q->stride / 2 > 0x1fff ||
	    dm_past_4g(q->luma_pa, ref_sz) ||
	    (q->ref_pa & 7) || dm_past_4g(q->ref_pa, ref_sz) ||
	    (q->dst_pa & 7) || dm_past_4g(q->dst_pa, dst_sz))
		return -EINVAL;
	return 0;
}

static long dm_run(struct dm_file *f, struct dei_motion_req *q)
{
	size_t ref_sz = (size_t)q->stride * q->h, dst_sz = (size_t)q->w * q->h;
	unsigned int ew = q->w / 2, r, rows, cols;
	struct dm_slot *s;
	struct dm_job *j;
	u64 t0, ref;
	int ret;

	ret = dm_check(q);
	if (ret)
		return ret;
	s = &f->slot[q->slot];
	/* the module's own reference: another size, or the caller's now */
	if (s->ref.va && (q->ref_pa || s->ref.size < ref_sz || s->stride != q->stride))
		dm_free(&s->ref);
	if ((!s->var.va && (dm_alloc(&s->var, DM_VAR_SZ) || dm_alloc(&s->mot, DM_MOT_SZ))) ||
	    (!q->ref_pa && !s->ref.va && dm_alloc(&s->ref, ref_sz))) {
		dm_slot_free(s);
		return -ENOMEM;
	}
	if (!q->dst_pa && f->dst.size < dst_sz) {
		dm_free(&f->dst);
		if (dm_alloc(&f->dst, dst_sz))
			return -ENOMEM;
	}
	ref = q->ref_pa ? q->ref_pa : s->ref.pa;
	if ((q->flags & DEI_MOTION_RESET) || s->w != q->w || s->h != q->h ||
	    s->stride != q->stride || s->ref_pa != ref) {
		memset(s->var.va, 0, DM_VAR_SZ);
		s->primed = 0;
	}
	s->ref_pa = ref;
	s->w = q->w;
	s->h = q->h;
	s->stride = q->stride;

	j = kzalloc(sizeof(*j), GFP_KERNEL);
	if (!j)
		return -ENOMEM;
	init_completion(&j->done);
	INIT_LIST_HEAD(&j->head.job_list);
	dm_build(&j->job.cfg, q, s, f);
	memset(s->mot.va, 0, DM_MOT_SZ);
	list_add_tail(&j->job.list, &j->head.job_list);
	j->head.job_num = 1;
	j->head.eng = 0;
	j->head.callback = dm_cb;
	t0 = ktime_get_ns();
	dei_drv_ctl_put_job(&j->head);
	if (!wait_for_completion_timeout(&j->done, msecs_to_jiffies(DM_TIMEOUT_MS))) {
		/* the driver fails a list that hangs; its callback still comes */
		wait_for_completion(&j->done);
		ret = -ETIMEDOUT;
	}
	q->status = j->job.status == DEI_DRV_STS_DONE ? 0 : j->job.status;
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
	rows = DIV_ROUND_UP(q->h, 32);
	cols = 1 + (ew > 100 ? DIV_ROUND_UP(ew - 100, 128) : 0);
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
	.compat_ioctl = compat_ptr_ioctl,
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

	if (dei_drv_eng_get_eng_num() < 1) {
		pr_err("dei_motion: no DEI engine\n");
		return -ENODEV;
	}
	/* engine 0's device ("nvt,dei"), for the DMA buffers; its name
	 * follows the address map (2f0610000.dei in AArch64, f0610000.dei in AArch32) */
	np = of_find_compatible_node(NULL, NULL, "nvt,dei");
	pdev = np ? of_find_device_by_node(np) : NULL;
	of_node_put(np);
	if (!pdev) {
		pr_err("dei_motion: no nvt,dei device\n");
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
MODULE_DESCRIPTION("DEI engine as a motion detector on progressive pictures");
MODULE_LICENSE("GPL");
