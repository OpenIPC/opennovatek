// SPDX-License-Identifier: GPL-2.0
/*
 * open_flcd300-common: what the LCD310 drivers share. The timing, format
 * and register logic is lcd310_logic.h (header only); this module holds
 * the pixel clocks, the /proc/flcd300 directories the other two fill and
 * /proc/flcd300_cmn/vg_info (the displays' summary open_vpd reads).
 * (The VGA DAC is open_nvt_tve100's: open_flcd300-pip reaches it through
 * lcd_codec, as the HDMI transmitter.)
 */
#include <linux/clk.h>
#include <linux/err.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <videoout/lcd310.h>
#include <videoout/vg_lcdinfo.h>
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

/*
 * The pixel clocks are looked up by name, "<physical address>.lcd3": the
 * controllers' addresses come from the device tree ("nvt,lcd300",
 * "nvt,lcd300_1"), so the AArch64 map's 2f0800000.lcd3 (the vendor's
 * AArch64 flcd300-common names that) and AArch32's f0800000.lcd3 both
 * follow. A chip sharing this file names its clocks itself.
 */
#ifdef LCD310_CLK_NAMES
static const char *clk_name[LCD310_MAX_DEV] = LCD310_CLK_NAMES;
#define LCD310_CLK_FROM_DT	0
#else
static const char *clk_name[LCD310_MAX_DEV] = { "f0800000.lcd3", "f0810000.lcd3" };
#define LCD310_CLK_FROM_DT	1
#endif

static void lcd310_clk_names(void)
{
	static const char *const compat[LCD310_MAX_DEV] = { "nvt,lcd300", "nvt,lcd300_1" };
	static char buf[LCD310_MAX_DEV][24];
	struct device_node *np;
	struct resource r;
	int i;

	if (!LCD310_CLK_FROM_DT)
		return;
	for (i = 0; i < LCD310_MAX_DEV; i++) {
		np = of_find_compatible_node(NULL, NULL, compat[i]);
		if (np && !of_address_to_resource(np, 0, &r)) {
			snprintf(buf[i], sizeof(buf[i]), "%llx.lcd3", (unsigned long long)r.start);
			clk_name[i] = buf[i];
		}
		of_node_put(np);
	}
}
static struct proc_dir_entry *proc_root[LCD310_MAX_DEV], *proc_cmn;
static DEFINE_MUTEX(lcdinfo_lock);
static vg_lcdinfo_cb lcdinfo_cb[VG_LCDINFO_MAX];

int flcd300_register_lcdinfo(int idx, vg_lcdinfo_cb cb)
{
	if (idx < 0 || idx >= VG_LCDINFO_MAX)
		return -EINVAL;
	mutex_lock(&lcdinfo_lock);
	lcdinfo_cb[idx] = cb;
	mutex_unlock(&lcdinfo_lock);
	return 0;
}
EXPORT_SYMBOL(flcd300_register_lcdinfo);

static int vg_info_show(struct seq_file *m, void *v)
{
	struct vg_lcdinfo info;
	int i;

	seq_puts(m, VG_LCDINFO_HEADER);
	mutex_lock(&lcdinfo_lock);
	for (i = 0; i < VG_LCDINFO_MAX; i++) {
		memset(&info, 0, sizeof(info));
		if (lcdinfo_cb[i] && !lcdinfo_cb[i](i, &info))
			seq_printf(m, VG_LCDINFO_FMT, VG_LCDINFO_ARGS(&info));
	}
	mutex_unlock(&lcdinfo_lock);
	return 0;
}

static int vg_info_open(struct inode *inode, struct file *file)
{
	return single_open(file, vg_info_show, NULL);
}

/* read_iter: open_vpd reads it with kernel_read() */
static const struct proc_ops vg_info_ops = {
	.proc_open	= vg_info_open,
	.proc_read_iter	= seq_read_iter,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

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
		seq_printf(m, "  lcd310_%d: pixel clock %d kHz (%s)\n", i, platform_get_clk(i),
			   clk_name[i]);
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
	lcd310_clk_names();
	proc_root[0] = proc_mkdir("flcd300", NULL);
	proc_root[1] = proc_mkdir("flcd300_1", NULL);
	if (!proc_root[0] || !proc_root[1]) {
		proc_remove(proc_root[0]);
		proc_remove(proc_root[1]);
		return -ENOMEM;
	}
	proc_create("summary", 0444, proc_root[0], &summary_ops);
	proc_cmn = proc_mkdir("flcd300_cmn", NULL);
	if (proc_cmn)
		proc_create("vg_info", 0444, proc_cmn, &vg_info_ops);
	return 0;
}

static void __exit flcd300_common_exit(void)
{
	proc_remove(proc_cmn);
	proc_remove(proc_root[1]);
	proc_remove(proc_root[0]);
}

module_init(flcd300_common_init);
module_exit(flcd300_common_exit);
MODULE_DESCRIPTION("NA51103 LCD310 shared parts (open flcd300-common)");
MODULE_LICENSE("GPL");
