// SPDX-License-Identifier: GPL-2.0
/*
 * open_vpd: display features.
 *
 * Clear window (VPD_CLEAR_WINDOW, as the vendor's usr_clearwin): a still
 * picture (user memory, YUV420 or YUV422) scaled into a rectangle of every
 * frame of the display's input pool (disp<lcd>_in), so that a window no
 * line feeds shows it. Mode 1 paints at once; mode 0 is queued and painted
 * after the next graph apply. VPD_GET_CLEAR_STATE says 2 while a request
 * is queued, 0 while one is being painted, 1 when none is; a request still
 * queued 1 s after the first look at the state is dropped (the vendor's
 * watchdog).
 *
 * As the vendor's (scaler jobs from its clear-window kthread; mode 0 frame
 * by frame as the display takes them), the painting is not done in the
 * caller's ioctl: neither VPD_CLEAR_WINDOW nor the apply waits for it.
 * open_vpd paints with the CPU from a work item, nearest sample, into the
 * pool's first frame, and copies that rectangle into the others; vpd_lock
 * is held only to take the request and the pool's frames. (Painting all
 * 18 1280x1024 frames of an NVR's display pixel by pixel inside the apply
 * held the App's apply ioctl, and every vpd ioctl behind vpd_lock, for
 * about 0.56 s in qemu-bench, three times at start-up; the stock
 * NBD80N36RA-KL-V3 App then came up without its login dialog.) A hybrid
 * pool, a pool not laid out or a display format it does not know is left
 * as is (the request still completes, as the vendor's).
 *
 * Draw lines (VPD_DRAW_LINE): kept per display and returned, not drawn
 * (logged once).
 */
#include <linux/delay.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <linux/workqueue.h>
#include <kwrap/cpu.h>
#include "vpd_int.h"

#define VPD_LCD_LINES	6
#define VPD_MAX_LINES	1024
#define CLRWIN_QUEUE	16			/* mode-0 requests a display keeps */
#define CLRWIN_MAX_PIC	(8u << 20)		/* bytes of one picture */
#define CLRWIN_FRAGS	20

static struct {
	void *lines;
	unsigned int n;
} lcd_lines[VPD_LCD_LINES];
static int warned;

struct clrwin_req {
	vpd_clr_win_t c;
	unsigned char *pic;
	unsigned long queued;			/* jiffies of the first look at it */
	int seen;
};

struct clrwin_list {
	struct clrwin_req q[CLRWIN_QUEUE];
	unsigned int n;
};

/* per display: mode-0 requests waiting for an apply, requests handed to the painter (vpd_lock) */
static struct clrwin_list clrwin[VPD_LCD_LINES], clrwin_todo[VPD_LCD_LINES];

static void clrwin_work_fn(struct work_struct *work);
static DECLARE_WORK(clrwin_work, clrwin_work_fn);

static void warn_once(const char *what)
{
	if (!warned) {
		warned = 1;
		pr_info("vpd: %s accepted; open_vpd does not draw them into display frames\n", what);
	}
}

static void clrwin_remove(struct clrwin_list *l, unsigned int i, int free_pic)
{
	if (free_pic)
		vfree(l->q[i].pic);
	l->n--;
	if (i < l->n)
		memmove(&l->q[i], &l->q[i + 1], (l->n - i) * sizeof(l->q[0]));
}

static void clrwin_drop(unsigned int lcd, unsigned int i)
{
	clrwin_remove(&clrwin[lcd], i, 1);
}

/*
 * The vendor's 1 s watchdog: the first look at a display's state with a
 * request waiting starts the clock; a request still waiting 1 s after is
 * dropped (vpd_lock held).
 */
static void clrwin_expire(unsigned int lcd)
{
	unsigned int i = 0;

	while (i < clrwin[lcd].n) {
		if (!clrwin[lcd].q[i].seen) {
			clrwin[lcd].q[i].seen = 1;
			clrwin[lcd].q[i].queued = jiffies;
			i++;
		} else if (time_after(jiffies, clrwin[lcd].q[i].queued + msecs_to_jiffies(1000))) {
			vpd_dbg("clear window lcd %u: dropped, no apply within 1 s\n", lcd);
			clrwin_drop(lcd, i);
		} else {
			i++;
		}
	}
}

struct clrwin_frames {
	unsigned int fmt, fw, fh, size;
	int n;
	unsigned char *va[CLRWIN_FRAGS];
};

/* the display's frames to paint: its format and size, every frame of its input pool (vpd_lock held) */
static int clrwin_frames(unsigned int lcd, struct clrwin_frames *f)
{
	const vpd_lcd_sys_info_t *li = vpd_lcd_info(lcd);
	fragment_t frag[CLRWIN_FRAGS];
	void *pool = NULL;
	unsigned int ddr;
	int n = CLRWIN_FRAGS, i;

	f->n = 0;
	if (!li)
		return -1;
	f->fw = li->fb0_win.width;
	f->fh = li->fb0_win.height;
	f->fmt = li->lcd_fmt ? li->lcd_fmt : VPD_CLRWIN_YUV422;
	f->size = vpd_clrwin_size(f->fmt, f->fw, f->fh);
	if (!f->size) {
		vpd_dbg("clear window lcd %u: display format %#x not painted\n", lcd, f->fmt);
		return -1;
	}
	if (vpd_pool_hybrid_id(VPD_DISP0_IN_POOL + lcd))
		return -1;
	for (ddr = 0; ddr < VPD_MAX_DDR_NUM && !pool; ddr++)
		pool = vpd_pool_handle(VPD_DISP0_IN_POOL + lcd, ddr);
	if (!pool || gs_get_pool_fragment_entry(pool, frag, &n) < 0 || n <= 0)
		return -1;
	/* frames must not overlap: the pool's blocks hold the display's frame size */
	for (i = 1; i < n; i++)
		if (frag[i].start_pa - frag[i - 1].start_pa < f->size) {
			vpd_err("clear window lcd %u: pool blocks of %u bytes for %ux%u frames\n", lcd,
				frag[i].start_pa - frag[i - 1].start_pa, f->fw, f->fh);
			return -1;
		}
	for (i = 0; i < n; i++)
		if (frag[i].start_va)
			f->va[f->n++] = (unsigned char *)(unsigned long)frag[i].start_va;
	return 0;
}

/* one request into every frame: painted into the first, its rectangle copied into the others */
static void clrwin_paint(const struct clrwin_req *r, const struct clrwin_frames *f)
{
	const vpd_clr_win_t *c = &r->c;
	int i;

	for (i = 0; i < f->n; i++) {
		if (!i)
			vpd_clrwin_paint(f->va[0], f->fmt, f->fw, f->fh, r->pic, c->in_fmt, c->in_width,
					 c->in_height, c->out_x, c->out_y, c->out_width, c->out_height);
		else
			vpd_clrwin_copy(f->va[i], f->va[0], f->fmt, f->fw, f->fh, c->out_x, c->out_y,
					c->out_width, c->out_height);
		vos_cpu_dcache_sync((VOS_ADDR)f->va[i], f->size, VOS_DMA_TO_DEVICE);
		cond_resched();
	}
}

/*
 * The painter: the requests handed to it, display by display in order. A
 * request stays listed while it is painted (the state says 0, busy) and
 * keeps its picture; the frames are taken under vpd_lock, painted without.
 */
static void clrwin_work_fn(struct work_struct *work)
{
	struct clrwin_frames f;
	struct clrwin_req r;
	unsigned int lcd;
	int ok;

	for (;;) {
		mutex_lock(&vpd_lock);
		for (lcd = 0; lcd < VPD_LCD_LINES && !clrwin_todo[lcd].n; lcd++)
			;
		if (lcd == VPD_LCD_LINES) {
			mutex_unlock(&vpd_lock);
			return;
		}
		r = clrwin_todo[lcd].q[0];
		ok = !clrwin_frames(lcd, &f);
		mutex_unlock(&vpd_lock);
		if (ok)
			clrwin_paint(&r, &f);
		mutex_lock(&vpd_lock);
		clrwin_remove(&clrwin_todo[lcd], 0, 1);
		mutex_unlock(&vpd_lock);
	}
}

/* hands a request to the painter (vpd_lock held); 0, or -EPERM when the painter's list is full */
static int clrwin_hand(unsigned int lcd, const struct clrwin_req *r)
{
	if (clrwin_todo[lcd].n == CLRWIN_QUEUE)
		return -EPERM;
	clrwin_todo[lcd].q[clrwin_todo[lcd].n++] = *r;
	queue_work(system_unbound_wq, &clrwin_work);
	return 0;
}

/* after a graph apply: the queued requests go to the painter (vpd_lock held) */
void vpd_disp_applied(void)
{
	unsigned int lcd;

	for (lcd = 0; lcd < VPD_LCD_LINES; lcd++)
		while (clrwin[lcd].n) {
			if (clrwin_hand(lcd, &clrwin[lcd].q[0]) < 0) {
				vpd_err("clear window lcd %u: painter busy, request dropped\n", lcd);
				clrwin_drop(lcd, 0);
				continue;
			}
			clrwin_remove(&clrwin[lcd], 0, 0);	/* the picture went with it */
		}
}

static long clear_window(void __user *arg)
{
	struct clrwin_req r;
	const vpd_lcd_sys_info_t *li;
	unsigned int size, lcd, waited;

	if (copy_from_user(&r.c, arg, sizeof(r.c)))
		return -EFAULT;
	if (r.c.in_fmt != VPD_CLRWIN_YUV420 && r.c.in_fmt != VPD_CLRWIN_YUV422) {
		vpd_err("clear window: format %#x not supported\n", r.c.in_fmt);
		return -EFAULT;
	}
	lcd = r.c.lcd_vch;
	if (lcd >= VPD_LCD_LINES)
		return -EFAULT;
	/* as the vendor: even sizes and places */
	r.c.in_width &= ~1;
	r.c.in_height &= ~1;
	r.c.out_x &= ~1;
	r.c.out_y &= ~1;
	r.c.out_width &= ~1;
	r.c.out_height &= ~1;
	li = vpd_lcd_info(lcd);
	if (!li || r.c.in_width <= 0 || r.c.in_height <= 0 ||
	    r.c.out_x + r.c.out_width > (int)li->fb0_win.width ||
	    r.c.out_y + r.c.out_height > (int)li->fb0_win.height) {
		vpd_err("clear window lcd %u: %dx%d at %d,%d not in the display\n", lcd, r.c.out_width,
			r.c.out_height, r.c.out_x, r.c.out_y);
		return -EPERM;
	}
	size = vpd_clrwin_size(r.c.in_fmt, r.c.in_width, r.c.in_height);
	if (size > CLRWIN_MAX_PIC)
		return -EPERM;
	r.pic = vmalloc(size);
	if (!r.pic)
		return -EPERM;
	if (copy_from_user(r.pic, (void __user *)(unsigned long)r.c.in_buf, size)) {
		vfree(r.pic);
		return -EFAULT;
	}
	r.queued = 0;
	r.seen = 0;
	mutex_lock(&vpd_lock);
	if (r.c.mode == 1) {
		/* at once, once no request of this display waits for an apply (up to 1 s, 10 ms looks) */
		for (waited = 0; clrwin[lcd].n && waited < 1000; waited += 10) {
			clrwin_expire(lcd);
			if (!clrwin[lcd].n)
				break;
			mutex_unlock(&vpd_lock);
			msleep(10);
			mutex_lock(&vpd_lock);
		}
		if (clrwin[lcd].n) {
			mutex_unlock(&vpd_lock);
			vfree(r.pic);
			vpd_err("clear window lcd %u: waiting for clear_win\n", lcd);
			return -EPERM;
		}
		if (clrwin_hand(lcd, &r) < 0) {
			mutex_unlock(&vpd_lock);
			vfree(r.pic);
			return -EPERM;
		}
		mutex_unlock(&vpd_lock);
		return 0;
	}
	if (clrwin[lcd].n == CLRWIN_QUEUE) {
		mutex_unlock(&vpd_lock);
		vfree(r.pic);
		return -EPERM;
	}
	clrwin[lcd].q[clrwin[lcd].n++] = r;
	mutex_unlock(&vpd_lock);
	return 0;
}

static long get_clear_state(void __user *arg)
{
	vpd_get_clr_win_t g;

	if (copy_from_user(&g, arg, sizeof(g)))
		return -5;
	if ((unsigned int)g.lcd_vch > 2)
		return -EFAULT;
	mutex_lock(&vpd_lock);
	clrwin_expire(g.lcd_vch);
	/* 2: waiting for an apply, 0: being painted (as the vendor's while its jobs run), 1: ready */
	g.clrwin_stat = clrwin[g.lcd_vch].n ? 2 : clrwin_todo[g.lcd_vch].n ? 0 : 1;
	mutex_unlock(&vpd_lock);
	return copy_to_user(arg, &g, sizeof(g)) ? -5 : 0;
}

static long draw_lines(void __user *arg)
{
	vpd_draw_lines_t d;
	void *p = NULL;

	if (copy_from_user(&d, arg, sizeof(d)))
		return -5;
	if (d.lcd_id >= VPD_LCD_LINES || d.line_nu > VPD_MAX_LINES)
		return -EFAULT;
	if (d.line_nu) {
		p = kmalloc(d.line_nu * VPD_LINE_PARAM_SIZE, GFP_KERNEL);
		if (!p)
			return -5;
		if (copy_from_user(p, (void __user *)(unsigned long)d.lines,
				   d.line_nu * VPD_LINE_PARAM_SIZE)) {
			kfree(p);
			return -5;
		}
		warn_once("draw lines");
	}
	mutex_lock(&vpd_lock);
	kfree(lcd_lines[d.lcd_id].lines);
	lcd_lines[d.lcd_id].lines = p;
	lcd_lines[d.lcd_id].n = d.line_nu;
	mutex_unlock(&vpd_lock);
	return 0;
}

/* the stored lines (as many as fit) and their count */
static long get_draw_lines(void __user *arg)
{
	vpd_draw_lines_t d;
	unsigned int n;
	long ret = 0;

	if (copy_from_user(&d, arg, sizeof(d)))
		return -5;
	if (d.lcd_id >= VPD_LCD_LINES)
		return -EFAULT;
	mutex_lock(&vpd_lock);
	n = lcd_lines[d.lcd_id].n;
	if (d.line_nu && n && copy_to_user((void __user *)(unsigned long)d.lines,
					   lcd_lines[d.lcd_id].lines,
					   min(n, d.line_nu) * VPD_LINE_PARAM_SIZE))
		ret = -5;
	mutex_unlock(&vpd_lock);
	if (!ret && put_user(n, &((vpd_draw_lines_t __user *)arg)->line_nu))
		ret = -5;
	return ret;
}

long vpd_ioctl_disp(unsigned int cmd, void __user *arg)
{
	switch (cmd) {
	case VPD_CLEAR_WINDOW:		return clear_window(arg);
	case VPD_GET_CLEAR_STATE:	return get_clear_state(arg);
	case VPD_DRAW_LINE:		return draw_lines(arg);
	case VPD_GET_DRAW_LINE:		return get_draw_lines(arg);
	}
	return -ENOTTY;
}

void vpd_disp_exit(void)
{
	int i;

	cancel_work_sync(&clrwin_work);
	for (i = 0; i < VPD_LCD_LINES; i++) {
		kfree(lcd_lines[i].lines);
		lcd_lines[i].lines = NULL;
		while (clrwin[i].n)
			clrwin_drop(i, 0);
		while (clrwin_todo[i].n)
			clrwin_remove(&clrwin_todo[i], 0, 1);
	}
}
