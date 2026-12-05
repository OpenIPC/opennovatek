// SPDX-License-Identifier: GPL-2.0
/*
 * open_flcd300-pip: the write-back. LCD310 writes the HD picture (the
 * desktop through its second output scaler, or the screen) into memory
 * once a frame; the vendor shows that on LCD210, the CVBS output, as a
 * copy of the HD one.
 *
 * - LCD300_IOC_SET_FHD_WB (the AHB80N04R-MH-V3 App, at start): one buffer,
 *   YUV 4:2:2, the picture at (wb_lx, wb_ty) of a wb_width x wb_height
 *   buffer.
 * - LCD300_IOC_SET_WRITEBACK: XM's 52-byte setting (4:2:2 or 4:2:0); on
 *   NA51068 the SDK's 16-byte one (the whole desktop into width x height).
 * - LCD300_IOC_SET_WBADDR_EX: a ring of 3..5 buffers and a shared memory
 *   LCD210 reads them by (lcd310_logic.h, L3_WB_MAGIC): at each frame end
 *   the next buffer goes to the write-back, its index into the shared
 *   memory, as the vendor's lcd_vg_push_new_wbidx().
 *
 * - XM's write-back jobs (the vendor's wb_add_one() / set_wb_action() /
 *   lcdvg_get_wb_doqueue_addr()): LCD300_IOC_WB_52 queues a buffer; at the
 *   next frame end the write-back goes to it, at the one after it is
 *   finished; LCD300_IOC_WB_53 takes the oldest finished one, waiting up
 *   to a second (-ENOENT then, the vendor's -2). LCD300_IOC_WB_56 copies
 *   out the vendor's constant { 80, 80, 80, 0 }. The vendor leaves the
 *   write-back on the last job's buffer, still writing it while the
 *   caller reads it; here the setting from before the jobs comes back
 *   once no job is left.
 *
 * Register values: l3_wb_regs() (lcd310_logic.h), applied by
 * open_flcd300-drv's lcd310_set_writeback().
 */
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/sched.h>
#include <linux/seq_file.h>
#include <linux/string.h>
#include "flcd300_pip.h"

#ifdef CHIP_NA51068
#define WB_NA51068	1
#else
#define WB_NA51068	0
#endif

/* the ring's shared memory, LCD310's half: { magic, write index } */
static void wb_ring_unmap(struct pip *p)
{
	if (p->wb_shm)
		memunmap(p->wb_shm);
	p->wb_shm = NULL;
	memset(&p->wbx, 0, sizeof(p->wbx));
}

/* one buffer (or the ring's first), or off; while jobs run, after them */
static int wb_apply(struct pip *p, const struct l3_wb *wb)
{
	struct lcd300_sysinfo info;
	struct l3_wb_regs r;
	int ret;

	if (!p->lcd)
		return -ENODEV;
	if (p->wbj_owns) {
		lcd310_get_info(p->lcd, &info);
		ret = l3_wb_regs(wb, info.idim_xres ? : 1920, info.idim_yres ? : 1080,
				 WB_NA51068, &r);
		if (!ret)
			p->wb_saved = *wb;
		return ret;
	}
	ret = lcd310_set_writeback(p->lcd, wb);
	if (!ret)
		p->wb = *wb;
	return ret;
}

/* ---- XM's write-back jobs ---- */

static struct l3_wb wbj_setting(const struct lcd300_wb_job *j)
{
	struct l3_wb wb = {
		.enable = 1, .fmt = j->fmt == 1 ? L3_WB_YUV420 : L3_WB_YUV422,
		.lx = j->wb_lx, .ty = j->wb_ty, .rx = j->wb_rx, .by = j->wb_by,
		.w = j->width, .h = j->height, .pa = j->paddr,
	};

	return wb;
}

/* LCD300_IOC_WB_52: checked against the desktop now, written later */
static int wbj_put(struct pip *p, const struct lcd300_wb_job *j)
{
	struct lcd300_sysinfo info;
	struct l3_wb_regs r;
	struct l3_wb wb;
	unsigned long flags;
	int ret = 0;

	if (!j->valid)
		return 0;		/* as the vendor: nothing queued */
	if (!p->lcd)
		return -ENODEV;
	wb = wbj_setting(j);
	lcd310_get_info(p->lcd, &info);
	if (j->fmt < 0 || j->fmt > 1 || j->wb_lx < 0 || j->wb_ty < 0 || j->wb_rx < 0 ||
	    j->paddr > U32_MAX ||
	    j->wb_by < 0 || j->width <= 0 || j->height <= 0 ||
	    l3_wb_regs(&wb, info.idim_xres ? : 1920, info.idim_yres ? : 1080, WB_NA51068, &r))
		return -EINVAL;
	spin_lock_irqsave(&p->wbj_lock, flags);
	if (p->wbj_qn == PIP_WBJ_MAX) {
		ret = -EBUSY;
	} else {
		p->wbj_q[(p->wbj_qh + p->wbj_qn) % PIP_WBJ_MAX] = *j;
		p->wbj_qn++;
		p->wbj_queued++;
	}
	spin_unlock_irqrestore(&p->wbj_lock, flags);
	return ret;
}

/* LCD300_IOC_WB_53: the oldest finished job, waiting up to a second */
int pip_wb_job_get(struct pip *p, struct lcd300_wb_job *j)
{
	unsigned long flags;
	long t;

	t = wait_event_interruptible_timeout(p->wbj_wait, READ_ONCE(p->wbj_dn), HZ);
	if (t < 0)
		return t;
	spin_lock_irqsave(&p->wbj_lock, flags);
	if (!p->wbj_dn) {
		spin_unlock_irqrestore(&p->wbj_lock, flags);
		return -ENOENT;		/* the vendor's "timeout!!!", -2 */
	}
	memset(j, 0, sizeof(*j));
	j->width = p->wbj_done[p->wbj_dh].width;
	j->height = p->wbj_done[p->wbj_dh].height;
	j->paddr = p->wbj_done[p->wbj_dh].paddr;
	p->wbj_dh = (p->wbj_dh + 1) % PIP_WBJ_MAX;
	p->wbj_dn--;
	spin_unlock_irqrestore(&p->wbj_lock, flags);
	return 0;
}

/*
 * frame end: the job written during the frame that ended is finished, the
 * next queued one gets the write-back (the vendor's pip_handle_irq()
 * order); with none left, the setting from before the jobs
 */
static void wbj_vsync(struct pip *p)
{
	struct lcd300_wb_job next;
	struct l3_wb wb;
	unsigned long flags;
	int have = 0, wake = 0;

	spin_lock_irqsave(&p->wbj_lock, flags);
	if (p->wbj_busy) {
		if (p->wbj_dn == PIP_WBJ_MAX) {		/* nobody takes them: the oldest goes */
			p->wbj_dh = (p->wbj_dh + 1) % PIP_WBJ_MAX;
			p->wbj_dn--;
			p->wbj_dropped++;
		}
		p->wbj_done[(p->wbj_dh + p->wbj_dn) % PIP_WBJ_MAX] = p->wbj_cur;
		p->wbj_dn++;
		p->wbj_finished++;
		p->wbj_busy = 0;
		wake = 1;
	}
	if (p->wbj_qn) {
		next = p->wbj_q[p->wbj_qh];
		p->wbj_qh = (p->wbj_qh + 1) % PIP_WBJ_MAX;
		p->wbj_qn--;
		have = 1;
	}
	spin_unlock_irqrestore(&p->wbj_lock, flags);
	if (wake)
		wake_up_interruptible(&p->wbj_wait);

	if (have) {
		if (!p->wbj_owns) {
			p->wb_saved = p->wb;
			p->wbj_owns = 1;
		}
		wb = wbj_setting(&next);
		if (!lcd310_set_writeback(p->lcd, &wb)) {
			spin_lock_irqsave(&p->wbj_lock, flags);
			p->wbj_cur = next;
			p->wbj_busy = 1;
			spin_unlock_irqrestore(&p->wbj_lock, flags);
		}
	} else if (p->wbj_owns && !p->wbj_busy) {
		p->wbj_owns = 0;
		if (lcd310_set_writeback(p->lcd, &p->wb_saved))
			p->wb_saved.enable = 0;
		p->wb = p->wb_saved;
	}
}

void pip_wb_init(struct pip *p)
{
	spin_lock_init(&p->wbj_lock);
	init_waitqueue_head(&p->wbj_wait);
}

int pip_wb_set(struct pip *p, const struct lcd300_write_back_xm *x)
{
	struct l3_wb wb = {
		.enable = x->enable == 1,
		.fmt = x->fmt == 1 ? L3_WB_YUV420 : L3_WB_YUV422,
		.lx = x->wb_lx, .ty = x->wb_ty, .rx = x->wb_rx, .by = x->wb_by,
		.w = x->wb_width, .h = x->wb_height, .pa = x->wb_paddr,
	};
	int ret;

	if (wb.enable && (x->fmt < 0 || x->fmt > 1 || x->wb_paddr > U32_MAX ||
			  x->wb_lx < 0 || x->wb_ty < 0 ||
			  x->wb_rx < 0 || x->wb_by < 0 || x->wb_width <= 0 ||
			  x->wb_height <= 0))
		return -EINVAL;		/* the compressed (SCE) format is not written */
	ret = wb_apply(p, &wb);
	if (ret)
		return ret;
	wb_ring_unmap(p);
	p->wb_xm = *x;
	return 0;
}

int pip_wb_set_ring(struct pip *p, const struct lcd300_wbaddr_ex *x)
{
	struct l3_wb wb = { 0 };
	unsigned int i;
	u32 *shm;
	int ret;

	if (!x->enable) {
		ret = wb_apply(p, &wb);
		wb_ring_unmap(p);
		return ret;
	}
	/* the vendor's checks */
	if (x->num_of_piece < 3 || x->num_of_piece > L3_WB_PIECES || !x->share_mem_ba ||
	    (x->share_mem_ba & 0x3F) || !x->share_mem_sz || (x->share_mem_sz & 0x7F) ||
	    x->wb_lx < 0 || x->wb_ty < 0 || x->wb_rx < 0 || x->wb_by < 0 ||
	    x->wb_width <= 0 || x->wb_height <= 0)
		return -EINVAL;
	for (i = 0; i < x->num_of_piece; i++)
		if (!x->wb_ba[i] || (x->wb_ba[i] & 7) || x->wb_ba[i] > U32_MAX)
			return -EINVAL;
	wb.enable = 1;
	wb.fmt = L3_WB_YUV422;
	wb.lx = x->wb_lx;
	wb.ty = x->wb_ty;
	wb.rx = x->wb_rx;
	wb.by = x->wb_by;
	wb.w = x->wb_width;
	wb.h = x->wb_height;
	wb.pa = x->wb_ba[0];
	shm = memremap(x->share_mem_ba, x->share_mem_sz, MEMREMAP_WB);
	if (!shm)
		return -ENOMEM;
	ret = wb_apply(p, &wb);
	if (ret) {
		memunmap(shm);
		return ret;
	}
	wb_ring_unmap(p);
	/* our half: the magic, written from buffer 0 on (the reader's is its own) */
	memset(shm, 0, x->share_mem_sz / 2);
	shm[1] = 0;
	shm[0] = L3_WB_MAGIC;
	p->wb_shm = shm;
	p->wbx = *x;
	p->wb_frames = 0;
	memset(&p->wb_xm, 0, sizeof(p->wb_xm));
	return 0;
}

/* frame end (the IRQ thread): the ring's next buffer, once LCD210 reads it */
void pip_wb_vsync(struct pip *p)
{
	u32 *shm, idx;

	mutex_lock(&p->lock);
	if (p->lcd)
		wbj_vsync(p);
	shm = p->wb_shm;
	if (shm && p->wb.enable && !p->wbj_owns && READ_ONCE(shm[0]) == L3_WB_MAGIC &&
	    READ_ONCE(shm[p->wbx.share_mem_sz / 8]) == L3_WB_MAGIC) {
		idx = READ_ONCE(shm[1]);
		if (!lcd310_writeback_addr(p->lcd, p->wbx.wb_ba[idx % p->wbx.num_of_piece])) {
			WRITE_ONCE(shm[1], idx + 1);
			p->wb_frames++;
		}
	}
	mutex_unlock(&p->lock);
}

void pip_wb_off(struct pip *p)
{
	struct l3_wb wb = { 0 };
	unsigned long flags;

	/* the jobs go (finished ones are no longer taken) */
	spin_lock_irqsave(&p->wbj_lock, flags);
	p->wbj_qn = p->wbj_dn = 0;
	p->wbj_busy = 0;
	spin_unlock_irqrestore(&p->wbj_lock, flags);
	p->wbj_owns = 0;
	if (p->wb.enable && p->lcd && !lcd310_set_writeback(p->lcd, &wb))
		p->wb = wb;
	wb_ring_unmap(p);
	memset(&p->wb_xm, 0, sizeof(p->wb_xm));
	memset(&p->fhd_wb, 0, sizeof(p->fhd_wb));
}

/* the write-back ioctls of /dev/fbN; a is the copied-in argument */
long pip_wb_ioctl(struct pip *p, unsigned int cmd, void *a)
{
	struct lcd300_write_back_xm x;
	int ret;

	switch (cmd) {
	case LCD300_IOC_GET_FHD_WB:
		memcpy(a, &p->fhd_wb, sizeof(p->fhd_wb));
		return 0;
	case LCD300_IOC_SET_FHD_WB: {
		const struct lcd300_fhd_wb *f = a;

		memset(&x, 0, sizeof(x));
		x.enable = !!f->enable;
		x.wb_lx = f->wb_lx;
		x.wb_ty = f->wb_ty;
		x.wb_rx = f->wb_rx;
		x.wb_by = f->wb_by;
		x.wb_width = f->wb_width;
		x.wb_height = f->wb_height;
		x.wb_paddr = f->wb_ba;
		/* as the vendor: an FHD write-back needs its memory */
		if (x.enable && !x.wb_paddr)
			return -EFAULT;
		ret = pip_wb_set(p, &x);
		if (!ret)
			p->fhd_wb = *f;
		return ret ? -EFAULT : 0;
	}
	case LCD300_IOC_SET_WRITEBACK:
		memcpy(&x, a, sizeof(x));
		if (x.enable == 1 && !x.wb_paddr)
			return -EINVAL;
		return pip_wb_set(p, &x);
	case LCD300_IOC_SET_WRITEBACK16: {
		const struct lcd300_write_back *w = a;

		memset(&x, 0, sizeof(x));
		x.enable = w->state == 1;
		x.wb_width = w->width;
		x.wb_height = w->height;
		x.wb_paddr = w->paddr;
		if (x.enable && !x.wb_paddr)
			return -EINVAL;
		return pip_wb_set(p, &x);
	}
	case LCD300_IOC_SET_WBADDR_EX:
		return pip_wb_set_ring(p, a);
	case LCD300_IOC_GET_WBADDR_EX:
		memcpy(a, &p->wbx, sizeof(p->wbx));
		return 0;
	case LCD300_IOC_WB_52:
		return wbj_put(p, a);
	case LCD300_IOC_WB_56: {
		static const int v[4] = { 80, 80, 80, 0 };	/* the vendor's rodata */

		memcpy(a, v, sizeof(v));
		return 0;
	}
	}
	return -ENOTTY;
}

static void pip_wbj_proc(struct pip *p, struct seq_file *m);

void pip_wb_proc(struct pip *p, struct seq_file *m)
{
	pip_wbj_proc(p, m);
	if (!p->wb.enable) {
		seq_puts(m, "write-back: off\n");
		return;
	}
	seq_printf(m, "write-back: %s %ux%u at %u,%u in a %ux%u buffer at 0x%08x",
		   p->wb.fmt == L3_WB_YUV420 ? "4:2:0" : "4:2:2",
		   p->wb.w - (p->wb.lx & ~1u) - (p->wb.rx & ~1u), p->wb.h - p->wb.ty - p->wb.by,
		   p->wb.lx, p->wb.ty, p->wb.w, p->wb.h, p->wb.pa);
	if (p->wb_shm)
		seq_printf(m, ", ring of %u (shared 0x%08lx), %u frames",
			   p->wbx.num_of_piece, p->wbx.share_mem_ba, p->wb_frames);
	seq_puts(m, "\n");
}

static void pip_wbj_proc(struct pip *p, struct seq_file *m)
{
	seq_printf(m, "write-back jobs: queued %u finished %u dropped %u, waiting %u done %u%s\n",
		   p->wbj_queued, p->wbj_finished, p->wbj_dropped, p->wbj_qn, p->wbj_dn,
		   p->wbj_busy ? ", one being written" : "");
}

/* ---- for kernel users ---- */

int flcd300_set_writeback(int chip, const struct lcd300_write_back_xm *wb)
{
	struct pip *p = &pip0;
	int ret;

	if (chip || !wb)
		return -EINVAL;
	mutex_lock(&p->lock);
	ret = pip_wb_set(p, wb);
	mutex_unlock(&p->lock);
	return ret;
}
EXPORT_SYMBOL(flcd300_set_writeback);

int flcd300_set_wbaddr_ex(int chip, const struct lcd300_wbaddr_ex *wb)
{
	struct pip *p = &pip0;
	int ret;

	if (chip || !wb)
		return -EINVAL;
	mutex_lock(&p->lock);
	ret = pip_wb_set_ring(p, wb);
	mutex_unlock(&p->lock);
	return ret;
}
EXPORT_SYMBOL(flcd300_set_wbaddr_ex);

int flcd300_wb_ioctl(int chip, unsigned int cmd, void *arg)
{
	struct pip *p = &pip0;
	int ret;

	if (chip || !arg)
		return -EINVAL;
	if (cmd == LCD300_IOC_WB_53)
		return pip_wb_job_get(p, arg);	/* waits: not under the lock */
	mutex_lock(&p->lock);
	ret = pip_wb_ioctl(p, cmd, arg);
	mutex_unlock(&p->lock);
	return ret;
}
EXPORT_SYMBOL(flcd300_wb_ioctl);

unsigned int flcd300_wb_frames(int chip)
{
	return chip ? 0 : READ_ONCE(pip0.wb_frames);
}
EXPORT_SYMBOL(flcd300_wb_frames);
