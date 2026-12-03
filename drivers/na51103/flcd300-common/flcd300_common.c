// SPDX-License-Identifier: GPL-2.0
/*
 * open_flcd300-common: what the LCD310 drivers share. The timing, format
 * and register logic is lcd310_logic.h (header only); this module holds
 * the pixel clocks and the /proc/flcd300 directories the other two fill.
 * (The VGA DAC is open_nvt_tve100's: open_flcd300-pip reaches it through
 * lcd_codec, as the HDMI transmitter.)
 */
#include <linux/clk.h>
#include <linux/err.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <videoout/lcd310.h>
#include "lcd310_logic.h"

/* the vendor's parameters; the load scripts pass vga_dac_bootlogo=1 */
static int vga_dac_bootlogo;
module_param(vga_dac_bootlogo, int, 0444);
MODULE_PARM_DESC(vga_dac_bootlogo, "LCD310 vga dac keep for bootlogo => 0: not keep, 1: keep");
static int user_clksrc = 255;
module_param(user_clksrc, int, 0444);
MODULE_PARM_DESC(user_clksrc, "LCD310 clock source (accepted; the clock driver picks the PLL)");
static int user_clksrc_lite = 255;
module_param(user_clksrc_lite, int, 0444);
MODULE_PARM_DESC(user_clksrc_lite, "LCD310 lite clock source (accepted, as user_clksrc)");
static int ext_pinctrl_dts;
module_param(ext_pinctrl_dts, int, 0444);
MODULE_PARM_DESC(ext_pinctrl_dts, "accepted: the external RGB/BT1120 pins are not driven");
static int ext_pinmux;
module_param(ext_pinmux, int, 0444);
MODULE_PARM_DESC(ext_pinmux, "accepted: the external RGB/BT1120 pins are not driven");
static int debug_print, debug_dmesg;
module_param(debug_print, int, 0644);
MODULE_PARM_DESC(debug_print, "print the LCD drivers' register writes");
module_param(debug_dmesg, int, 0644);
MODULE_PARM_DESC(debug_dmesg, "accepted (the vendor's trace switch)");

static const char *const clk_name[LCD310_MAX_DEV] = { "f0800000.lcd3", "f0810000.lcd3" };
static struct proc_dir_entry *proc_root[LCD310_MAX_DEV];

struct proc_dir_entry *flcd300_proc_root(int idx)
{
	return idx >= 0 && idx < LCD310_MAX_DEV ? proc_root[idx] : NULL;
}
EXPORT_SYMBOL(flcd300_proc_root);

int platform_chg_clk(int idx, int khz)
{
	struct clk *c, *parent;
	unsigned long rate;

	if (idx < 0 || idx >= LCD310_MAX_DEV || khz <= 0)
		return 0;
	c = clk_get(NULL, clk_name[idx]);
	if (IS_ERR(c)) {
		pr_err("flcd300: no clock %s\n", clk_name[idx]);
		return 0;
	}
	/* the PLL behind the mux first, as the vendor, then the divider */
	parent = clk_get_parent(c);
	if (parent && clk_set_rate(parent, khz * 1000UL))
		pr_debug("flcd300: %s parent stays at %lu Hz\n", clk_name[idx],
			 clk_get_rate(parent));
	if (clk_set_rate(c, khz * 1000UL))
		pr_warn("flcd300: %s cannot run at %d kHz\n", clk_name[idx], khz);
	rate = clk_get_rate(c);
	clk_put(c);
	return rate / 1000;
}
EXPORT_SYMBOL(platform_chg_clk);

int platform_get_clk(int idx)
{
	struct clk *c;
	unsigned long rate;

	if (idx < 0 || idx >= LCD310_MAX_DEV)
		return 0;
	c = clk_get(NULL, clk_name[idx]);
	if (IS_ERR(c))
		return 0;
	rate = clk_get_rate(c);
	clk_put(c);
	return rate / 1000;
}
EXPORT_SYMBOL(platform_get_clk);

static int summary_show(struct seq_file *m, void *v)
{
	int i;

	seq_puts(m, "LCD310 (open_flcd300)\n");
	for (i = 0; i < LCD310_MAX_DEV; i++)
		seq_printf(m, "  lcd310_%d: pixel clock %d kHz\n", i, platform_get_clk(i));
	seq_printf(m, "  vga_dac_bootlogo %d\n", vga_dac_bootlogo);
	return 0;
}

static int summary_open(struct inode *inode, struct file *file)
{
	return single_open(file, summary_show, NULL);
}

static const struct proc_ops summary_ops = {
	.proc_open	= summary_open,
	.proc_read	= seq_read,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

static int __init flcd300_common_init(void)
{
	proc_root[0] = proc_mkdir("flcd300", NULL);
	proc_root[1] = proc_mkdir("flcd300_1", NULL);
	if (!proc_root[0] || !proc_root[1]) {
		proc_remove(proc_root[0]);
		proc_remove(proc_root[1]);
		return -ENOMEM;
	}
	proc_create("summary", 0444, proc_root[0], &summary_ops);
	return 0;
}

static void __exit flcd300_common_exit(void)
{
	proc_remove(proc_root[1]);
	proc_remove(proc_root[0]);
}

module_init(flcd300_common_init);
module_exit(flcd300_common_exit);
MODULE_DESCRIPTION("NA51103 LCD310 shared parts (open flcd300-common)");
MODULE_LICENSE("GPL");
