// SPDX-License-Identifier: GPL-2.0
/*
 * open_vpd: display features.
 *
 * Clear window (VPD_CLEAR_WINDOW, as the vendor's usr_clearwin): a still
 * picture (user memory, YUV420 or YUV422) scaled into a rectangle of every
 * frame of the display's input pool (disp<lcd>_in), so that a window no
 * line feeds shows it. Mode 1 paints at once; mode 0 is queued and painted
 * at the next graph apply. VPD_GET_CLEAR_STATE says 2 while a request is
 * queued, 1 when none is; a request still queued 1 s after the first look
 * at the state is dropped (the vendor's watchdog). Unlike the vendor (scaler jobs
 * from a kthread, mode 0 frame by frame as the display takes them) open_vpd
 * paints with the CPU, nearest sample, in the ioctl or the apply; a hybrid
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

static struct {
	struct clrwin_req q[CLRWIN_QUEUE];
	unsigned int n;
} clrwin[VPD_LCD_LINES];

static void warn_once(const char *what)
{
	if (!warned) {
		warned = 1;
		pr_info("vpd: %s accepted; open_vpd does not draw them into display frames\n", what);
	}
}

static void clrwin_drop(unsigned int lcd, unsigned int i)
{
	vfree(clrwin[lcd].q[i].pic);
	clrwin[lcd].n--;
	if (i < clrwin[lcd].n)
		memmove(&clrwin[lcd].q[i], &clrwin[lcd].q[i + 1], (clrwin[lcd].n - i) * sizeof(clrwin[lcd].q[0]));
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

/* paints one request into every frame of the display's input pool (vpd_lock held) */
static void clrwin_paint(const struct clrwin_req *r)
{
	unsigned int lcd = r->c.lcd_vch, ddr, fmt, fw, fh, size;
	const vpd_lcd_sys_info_t *li = vpd_lcd_info(lcd);
	fragment_t frag[CLRWIN_FRAGS];
	void *pool = NULL;
	int n = CLRWIN_FRAGS, i;

	if (!li)
		return;
	fw = li->fb0_win.width;
	fh = li->fb0_win.height;
	fmt = li->lcd_fmt ? li->lcd_fmt : VPD_CLRWIN_YUV422;
	size = vpd_clrwin_size(fmt, fw, fh);
	if (!size) {
		vpd_dbg("clear window lcd %u: display format %#x not painted\n", lcd, fmt);
		return;
	}
	if (vpd_pool_hybrid_id(VPD_DISP0_IN_POOL + lcd))
		return;
	for (ddr = 0; ddr < VPD_MAX_DDR_NUM && !pool; ddr++)
		pool = vpd_pool_handle(VPD_DISP0_IN_POOL + lcd, ddr);
	if (!pool || gs_get_pool_fragment_entry(pool, frag, &n) < 0 || n <= 0)
		return;
	/* frames must not overlap: the pool's blocks hold the display's frame size */
	for (i = 1; i < n; i++)
		if (frag[i].start_pa - frag[i - 1].start_pa < size) {
			vpd_err("clear window lcd %u: pool blocks of %u bytes for %ux%u frames\n", lcd,
				frag[i].start_pa - frag[i - 1].start_pa, fw, fh);
			return;
		}
	for (i = 0; i < n; i++) {
		unsigned char *f = (unsigned char *)(unsigned long)frag[i].start_va;

		if (!f)
			continue;
		vpd_clrwin_paint(f, fmt, fw, fh, r->pic, r->c.in_fmt, r->c.in_width, r->c.in_height,
				 r->c.out_x, r->c.out_y, r->c.out_width, r->c.out_height);
		vos_cpu_dcache_sync((VOS_ADDR)f, size, VOS_DMA_TO_DEVICE);
	}
}

/* after a graph apply: the queued requests are painted, of displays whose pool is laid out */
void vpd_disp_applied(void)
{
	unsigned int lcd;

	for (lcd = 0; lcd < VPD_LCD_LINES; lcd++)
		while (clrwin[lcd].n) {
			clrwin_paint(&clrwin[lcd].q[0]);
			clrwin_drop(lcd, 0);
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
		clrwin_paint(&r);
		mutex_unlock(&vpd_lock);
		vfree(r.pic);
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
	g.clrwin_stat = clrwin[g.lcd_vch].n ? 2 : 1;	/* 2: waiting for an apply, 1: ready */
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

	for (i = 0; i < VPD_LCD_LINES; i++) {
		kfree(lcd_lines[i].lines);
		lcd_lines[i].lines = NULL;
		while (clrwin[i].n)
			clrwin_drop(i, 0);
	}
}
