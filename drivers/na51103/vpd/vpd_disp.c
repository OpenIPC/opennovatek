// SPDX-License-Identifier: GPL-2.0
/*
 * open_vpd: display features. The vendor paints a "clear window" picture
 * and draws lines into the display's frames from em preprocess hooks with
 * its own scaler jobs; open_vpd keeps the requests (and returns them, so
 * libhdal's state matches) but does not paint: VPD_CLEAR_WINDOW and
 * VPD_DRAW_LINE succeed without drawing (logged once).
 */
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include "vpd_int.h"

#define VPD_LCD_LINES	6
#define VPD_MAX_LINES	1024

static struct {
	void *lines;
	unsigned int n;
} lcd_lines[VPD_LCD_LINES];
static int warned;

static void warn_once(const char *what)
{
	if (!warned) {
		warned = 1;
		pr_info("vpd: %s accepted; open_vpd does not draw into display frames\n", what);
	}
}

/* in the vendor: wait (up to 1 s) for the display to be ready, then paint */
static long clear_window(void __user *arg)
{
	vpd_clr_win_t c;

	if (copy_from_user(&c, arg, sizeof(c)))
		return -EFAULT;
	if (((c.in_fmt - 0x10) & ~0x10u) != 0) {
		vpd_err("clear window: format %#x not supported\n", c.in_fmt);
		return -EFAULT;
	}
	warn_once("clear window");
	vpd_dbg("clear window lcd %d %dx%d at %d,%d\n", c.lcd_vch, c.out_width, c.out_height,
		c.out_x, c.out_y);
	return 0;
}

static long get_clear_state(void __user *arg)
{
	vpd_get_clr_win_t g;

	if (copy_from_user(&g, arg, sizeof(g)))
		return -5;
	if ((unsigned int)g.lcd_vch > 2)
		return -EFAULT;
	g.clrwin_stat = 1;	/* nothing in progress */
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
	}
}
