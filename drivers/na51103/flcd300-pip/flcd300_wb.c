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
 * Register values: l3_wb_regs() (lcd310_logic.h), applied by
 * open_flcd300-drv's lcd310_set_writeback().
 */
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/seq_file.h>
#include <linux/string.h>
#include "flcd300_pip.h"

/* the ring's shared memory, LCD310's half: { magic, write index } */
static void wb_ring_unmap(struct pip *p)
{
	if (p->wb_shm)
		memunmap(p->wb_shm);
	p->wb_shm = NULL;
	memset(&p->wbx, 0, sizeof(p->wbx));
}

/* one buffer (or the ring's first), or off */
static int wb_apply(struct pip *p, const struct l3_wb *wb)
{
	int ret;

	if (!p->lcd)
		return -ENODEV;
	ret = lcd310_set_writeback(p->lcd, wb);
	if (!ret)
		p->wb = *wb;
	return ret;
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

	if (wb.enable && (x->fmt < 0 || x->fmt > 1 || x->wb_lx < 0 || x->wb_ty < 0 ||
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
		if (!x->wb_ba[i] || (x->wb_ba[i] & 7))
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
	shm = p->wb_shm;
	if (shm && p->wb.enable && READ_ONCE(shm[0]) == L3_WB_MAGIC &&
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

	if (p->wb.enable)
		wb_apply(p, &wb);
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
	}
	return -ENOTTY;
}

void pip_wb_proc(struct pip *p, struct seq_file *m)
{
	if (!p->wb.enable) {
		seq_puts(m, "write-back: off\n");
		return;
	}
	seq_printf(m, "write-back: %s %ux%u at %u,%u in a %ux%u buffer at 0x%08x",
		   p->wb.fmt == L3_WB_YUV420 ? "4:2:0" : "4:2:2",
		   p->wb.w - (p->wb.lx & ~1u) - (p->wb.rx & ~1u), p->wb.h - p->wb.ty - p->wb.by,
		   p->wb.lx, p->wb.ty, p->wb.w, p->wb.h, p->wb.pa);
	if (p->wb_shm)
		seq_printf(m, ", ring of %u (shared 0x%08x), %u frames",
			   p->wbx.num_of_piece, p->wbx.share_mem_ba, p->wb_frames);
	seq_puts(m, "\n");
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

unsigned int flcd300_wb_frames(int chip)
{
	return chip ? 0 : READ_ONCE(pip0.wb_frames);
}
EXPORT_SYMBOL(flcd300_wb_frames);
