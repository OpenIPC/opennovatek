// SPDX-License-Identifier: GPL-2.0
/*
 * open_nvt_tve100: the NA51103 TV encoder and video DACs (tve@f0840000,
 * "nvt,tve100"): CVBS out from the LCD210, the VGA DAC fed by the LCD210
 * or either LCD310 output.
 *
 * - Registers its outputs (NTSC, PAL and the VGA modes) with open_lcd_codec;
 *   when a display picks one, setting() points the VGA DAC at it and powers
 *   the DACs, or programs the TV encoder.
 * - Exports platform_video_dac_config() / platform_get_vga_src() /
 *   platform_tve100_config() to the LCD drivers.
 * - /dev/tve100: CVBS and VGA on/off and the VGA source (vendor ioctls).
 * - /proc/tve100/: the DAC module parameters, readable and writable.
 * - CVBS plug detection when hotplug_enable is set and the package has
 *   CVBS (the boards' load script turns it off).
 *
 * Registers: docs/videoout-lcd210-tve.md.
 */
#include <linux/clk.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/spinlock.h>
#include <linux/timer.h>
#include <linux/uaccess.h>
#include <linux/delay.h>
#include <nvt_compat.h>
#include <plat/top.h>
#include <plat/efuse_protected.h>
#include <nvt_efuse.h>
#include <videoout/lcd_codec.h>
#include "tve100_logic.h"

/* whether the package has the CVBS output (a sharing chip may say) */
#ifndef TVE_CVBS_AVAILABLE
#define TVE_CVBS_AVAILABLE() \
	nvt_efuse_available(EFUSE_ABILITY_CVBS_AVL)
#endif

/* ---- module parameters, as the vendor's ---- */

static int vga_dac_skip_ctrl;
module_param(vga_dac_skip_ctrl, int, 0644);
MODULE_PARM_DESC(vga_dac_skip_ctrl, "vga dac skip ctrl");
static int cvbs_en_ioctl;
module_param(cvbs_en_ioctl, int, 0644);
MODULE_PARM_DESC(cvbs_en_ioctl, "cvbs on/off by iotcl");
static int cvbs_in_chk_cnt;
module_param(cvbs_in_chk_cnt, int, 0644);
MODULE_PARM_DESC(cvbs_in_chk_cnt, "cvbs_in_chk cnt");
static int cvbs_out_chk_cnt;
module_param(cvbs_out_chk_cnt, int, 0644);
MODULE_PARM_DESC(cvbs_out_chk_cnt, "cvbs_out_chk cnt");
static int cvbs_comp_in_fixdc = 0x200;
module_param(cvbs_comp_in_fixdc, int, 0644);
MODULE_PARM_DESC(cvbs_comp_in_fixdc, "cvbs_comp_in_fixdc");
static int cvbs_comp_in_ref = 3;
module_param(cvbs_comp_in_ref, int, 0644);
MODULE_PARM_DESC(cvbs_comp_in_ref, "cvbs_comp_in_ref");
static int cvbs_comp_out_ref;
module_param(cvbs_comp_out_ref, int, 0644);
MODULE_PARM_DESC(cvbs_comp_out_ref, "cvbs_comp_out_ref");
static int plug_out_event_th = 10;
module_param(plug_out_event_th, int, 0644);
MODULE_PARM_DESC(plug_out_event_th, "plug_out_event_th");
static int plug_in_event_th = 10;
module_param(plug_in_event_th, int, 0644);
MODULE_PARM_DESC(plug_in_event_th, "plug_in_event_th");
static int cvbs_plug_sts;
module_param(cvbs_plug_sts, int, 0444);
MODULE_PARM_DESC(cvbs_plug_sts, "cvbs_plug_sts");
static int plug_out_event_cnt;
module_param(plug_out_event_cnt, int, 0444);
MODULE_PARM_DESC(plug_out_event_cnt, "plug_out_event_cnt");
static int plug_in_event_cnt;
module_param(plug_in_event_cnt, int, 0444);
MODULE_PARM_DESC(plug_in_event_cnt, "plug_in_event_cnt");
static int hotplug_enable = 1;
module_param(hotplug_enable, int, 0444);
MODULE_PARM_DESC(hotplug_enable, "hotplug enable, 0: disable 1:enable");
static int cvbs_plug_in_detect_time = 200;
module_param(cvbs_plug_in_detect_time, int, 0644);
MODULE_PARM_DESC(cvbs_plug_in_detect_time, "cvbs plug in detect time us");
static int plug_in_event_temp = -1;
module_param(plug_in_event_temp, int, 0644);
MODULE_PARM_DESC(plug_in_event_temp, "plug_in_event_temp");
static int vga_src_sel;
module_param(vga_src_sel, int, 0644);
MODULE_PARM_DESC(vga_src_sel, "0: LCD210, 1: LCD310_0 2: LCD310_1");
static int vga_dac_trim[2];
module_param_array(vga_dac_trim, int, NULL, 0644);
MODULE_PARM_DESC(vga_dac_trim, "vga dac RBG bias trimming");
static int vga_dac_pdd[2];
module_param_array(vga_dac_pdd, int, NULL, 0644);
MODULE_PARM_DESC(vga_dac_pdd, "vga dac RBG digital on/off");
static int vga_dac_pda;
module_param(vga_dac_pda, int, 0644);
MODULE_PARM_DESC(vga_dac_pda, "vga dac analog power on/off");
static int cvbs_dac_trim;
module_param(cvbs_dac_trim, int, 0644);
MODULE_PARM_DESC(cvbs_dac_trim, "cvbs dac bias trimming");
static int cvbs_dac_pdd;
module_param(cvbs_dac_pdd, int, 0644);
MODULE_PARM_DESC(cvbs_dac_pdd, "cvbs dac digital on/off");
static int cvbs_dac_pda;
module_param(cvbs_dac_pda, int, 0644);
MODULE_PARM_DESC(cvbs_dac_pda, "cvbs dac analog power on/off");
static int cvbs_det_en;
module_param(cvbs_det_en, int, 0644);
MODULE_PARM_DESC(cvbs_det_en, "0: disable, 1: FW_DET 2: HW_DET");
static int cvbs_time_intvl = 500;
module_param(cvbs_time_intvl, int, 0644);
MODULE_PARM_DESC(cvbs_time_intvl, "cvbs_time_intvl ms");
static int kdrv_tve_debug_level = 1;
module_param(kdrv_tve_debug_level, int, 0644);
MODULE_PARM_DESC(kdrv_tve_debug_level, "Debug message level");

#define tve_dbg(fmt, ...) do { \
	if (kdrv_tve_debug_level >= 3) \
		pr_info("tve100: " fmt, ##__VA_ARGS__); \
} while (0)

struct tve_dev {
	struct device *dev;
	void __iomem *base;
	struct clk *clk;
	struct clk *clk_named;		/* clk_get()'s, put on remove */
	int irq;
	spinlock_t lock;		/* register read-modify-writes */
	bool cvbs_avail;		/* the package has the CVBS DAC */
	bool plug_task;
	struct timer_list plug_timer;
	struct proc_dir_entry *proc;
	codec_driver_t codecs[TVE_N_CODECS];
	int n_codecs;
	int proc_users;			/* displays using us (enc_proc_init) */
};

static struct tve_dev *tve;	/* one TVE100 */

static u32 tve_rd(unsigned int ofs)
{
	return readl(tve->base + ofs);
}

static void tve_wr(unsigned int ofs, u32 v)
{
	writel(v, tve->base + ofs);
}

static void tve_set_field(const struct tve_field *f, unsigned int value)
{
	unsigned long flags;

	spin_lock_irqsave(&tve->lock, flags);
	tve_wr(f->ofs, tve_field_set(tve_rd(f->ofs), f, value));
	spin_unlock_irqrestore(&tve->lock, flags);
}

int platform_video_dac_config(int item, int value)
{
	if (!tve)
		return -ENODEV;
	if (item < 0 || item >= TVE_DAC_ITEMS)
		return -EINVAL;
	tve_set_field(&tve_dac_fields[item], value);
	return 0;
}
EXPORT_SYMBOL(platform_video_dac_config);

int platform_get_vga_src(void)
{
	if (!tve)
		return -ENODEV;
	return tve_field_get(tve_rd(TVE_DAC_TOP_CTRL), &tve_dac_fields[TVE_DAC_VGA_SRC]);
}
EXPORT_SYMBOL(platform_get_vga_src);

int platform_tve100_config(int lcd_idx, int res, int mode)
{
	struct tve_tv_regs r;

	if (!tve)
		return -ENODEV;
	if (tve_tv_config(res, mode, &r))
		return -EINVAL;
	tve_wr(TVE_FORMAT_CTRL, r.format);
	tve_wr(TVE_INPUT_CTRL, r.input);
	tve_wr(TVE_OUTPUT_CTRL, r.output);
	tve_wr(TVE_PD_CTRL, r.pd);
	if (!hotplug_enable) {
		/* no detection: leave the DAC out of its test (detect) mode */
		const struct tve_field test = { TVE_TEST_CTRL, 0, 2 };

		tve_set_field(&test, 0);
	}
	return 0;
}
EXPORT_SYMBOL(platform_tve100_config);

static void tve_vga_power(int down)
{
	platform_video_dac_config(TVE_DAC_VGA_PDA, down);
	platform_video_dac_config(TVE_DAC_VGA_PDD_R, down);
	platform_video_dac_config(TVE_DAC_VGA_PDD_G, down);
	platform_video_dac_config(TVE_DAC_VGA_PDD_B, down);
}

/* ---- CVBS plug detection ---- */

/*
 * The vendor's nvt_tve100.ko sequence (plug_in_init(), tve100_handle_irq(),
 * its plug task), both chips: while unplugged, each tick powers the CVBS
 * DAC for 100 us around arming the firmware's plug-in check (fw_op_en) and
 * its interrupt; the interrupt powers the DAC down again and counts an
 * event. plug_in_event_th events make a plug-in: the DAC stays on, the
 * hardware's plug-out watch (hw_op_en) and its interrupt are armed, and
 * plug_out_event_th of those make a plug-out.
 */
#define TVE_DET_OP_SEL	(1u << 0)
#define TVE_DET_FW_OP	(1u << 1)
#define TVE_DET_HW_OP	(1u << 2)
#define TVE_DET_CLR	(3u << 4)

static void tve_cvbs_dac(int on)
{
	platform_video_dac_config(TVE_DAC_CVBS_PDA, !on);
	platform_video_dac_config(TVE_DAC_CVBS_PDD, !on);
}

static void tve_plug_in_init(void)
{
	const struct tve_field test = { TVE_TEST_CTRL, 0, 2 };
	const struct tve_field fixdc = { TVE_DAC_VAL, 0, 10 };
	const struct tve_field ref = { TVE_DAC_PD_CTRL, 12, 2 };

	plug_in_event_cnt = 0;
	plug_out_event_cnt = 0;
	tve_wr(TVE_AUTO_DET_EN, tve_rd(TVE_AUTO_DET_EN) & ~7u);
	tve_wr(TVE_DAC_COMP_INV, tve_rd(TVE_DAC_COMP_INV) | 1);
	tve_wr(TVE_AUTO_DET_EN, tve_rd(TVE_AUTO_DET_EN) | TVE_DET_CLR);
	tve_set_field(&test, 2);
	tve_set_field(&fixdc, cvbs_comp_in_fixdc);
	tve_set_field(&ref, cvbs_comp_in_ref);
}

static irqreturn_t tve_isr(int irq, void *data)
{
	u32 sts = tve_rd(TVE_DET_INTSTS) & 0xff;
	u32 en = tve_rd(TVE_DET_INTEN);

	if (!(sts & en & 3))
		return IRQ_NONE;
	if (sts & en & 1) {		/* plug in seen: counted while the DAC was on */
		tve_wr(TVE_DET_INTEN, tve_rd(TVE_DET_INTEN) & ~1u);
		tve_wr(TVE_AUTO_DET_EN, tve_rd(TVE_AUTO_DET_EN) | 0x10);
		if (!(tve_rd(TVE_DAC_PD_CTRL) & 3)) {
			tve_wr(TVE_DAC_PD_CTRL, tve_rd(TVE_DAC_PD_CTRL) | 3);
			plug_in_event_cnt++;
		}
	}
	if (sts & en & 2) {		/* plug out seen */
		tve_wr(TVE_DET_INTEN, tve_rd(TVE_DET_INTEN) & ~2u);
		tve_wr(TVE_AUTO_DET_EN, tve_rd(TVE_AUTO_DET_EN) | TVE_DET_CLR);
		plug_out_event_cnt++;
	}
	return IRQ_HANDLED;
}

/* plugged in: the DAC on, the plug-out watch armed (the vendor's order) */
static void tve_plugged(void)
{
	const struct tve_field test = { TVE_TEST_CTRL, 0, 2 };
	const struct tve_field ref = { TVE_DAC_PD_CTRL, 12, 2 };

	plug_in_event_cnt = 0;
	plug_out_event_cnt = 0;
	tve_wr(TVE_DET_INTEN, tve_rd(TVE_DET_INTEN) & ~3u);
	tve_wr(TVE_AUTO_DET_EN, (tve_rd(TVE_AUTO_DET_EN) & ~7u) | TVE_DET_OP_SEL);
	tve_set_field(&test, 0);
	tve_set_field(&ref, cvbs_comp_out_ref);
	tve_cvbs_dac(1);
	tve_wr(TVE_AUTO_DET_EN, tve_rd(TVE_AUTO_DET_EN) | TVE_DET_CLR);
	tve_wr(TVE_DET_INTEN, 2);
	tve_wr(TVE_AUTO_DET_EN, tve_rd(TVE_AUTO_DET_EN) | TVE_DET_HW_OP);
}

static void tve_plug_timer(struct timer_list *t)
{
	unsigned long flags;
	int now;

	if (!cvbs_plug_sts) {
		/* arm the plug-in check with the DAC on for a moment */
		local_irq_save(flags);
		tve_wr(TVE_DET_INTEN, tve_rd(TVE_DET_INTEN) & ~3u);
		tve_cvbs_dac(1);
		local_irq_restore(flags);
		udelay(100);
		tve_wr(TVE_AUTO_DET_EN, tve_rd(TVE_AUTO_DET_EN) | TVE_DET_FW_OP);
		tve_wr(TVE_AUTO_DET_EN, tve_rd(TVE_AUTO_DET_EN) | TVE_DET_CLR);
		tve_wr(TVE_DET_INTEN, (tve_rd(TVE_DET_INTEN) & ~2u) | 1);
		udelay(100);
		tve_wr(TVE_DAC_PD_CTRL, tve_rd(TVE_DAC_PD_CTRL) | 3);
	} else {
		tve_wr(TVE_DET_INTEN, (tve_rd(TVE_DET_INTEN) & ~1u) | 2);
	}
	now = tve_plug_state(cvbs_plug_sts, plug_in_event_cnt, plug_out_event_cnt,
			     plug_in_event_th, plug_out_event_th);
	if (now != cvbs_plug_sts) {
		pr_info("tve100: CVBS DETECT PLUG %s\n", now ? "IN" : "OUT");
		cvbs_plug_sts = now;
		if (now)
			tve_plugged();
		else
			tve_plug_in_init();
	}
	mod_timer(&tve->plug_timer, jiffies + msecs_to_jiffies(max(cvbs_time_intvl, 10)));
}

static void tve_start_plug_task(void)
{
	if (tve->plug_task || !hotplug_enable || !tve->cvbs_avail || tve->irq <= 0)
		return;
	if (!cvbs_plug_sts)
		tve_plug_in_init();
	timer_setup(&tve->plug_timer, tve_plug_timer, 0);
	mod_timer(&tve->plug_timer, jiffies + msecs_to_jiffies(max(cvbs_time_intvl, 10)));
	tve->plug_task = true;
}

static void tve_stop_plug_task(void)
{
	if (tve->plug_task)
		del_timer_sync(&tve->plug_timer);
	tve->plug_task = false;
}

/* ---- lcd_codec: the display tells us what it shows ---- */

static void tve_codec_setting(void *tunnel_data)
{
	const videoout_dev_info_t *info = tunnel_data;
	int src;

	if (!info || !tve)
		return;
	tve_dbg("setting: type %d res %d source %d\n", info->video_out_type,
		info->video_out_res, info->video_out_source);

	if (info->video_out_type == VOUT_TYPE_TV) {
		if (platform_tve100_config(0, info->video_out_res, 2))
			pr_warn("tve100: TV res %d not supported\n", info->video_out_res);
		if (tve->cvbs_avail)
			platform_video_dac_config(TVE_DAC_CVBS_B14, 0);
#ifdef TVE_CVBS_DAC_ON_SETTING
		/* NA51068's vdac_setting(): LCD210's TV output powers the CVBS DAC */
		if (info->video_out_source <= 1) {
			platform_video_dac_config(TVE_DAC_CVBS_PDA, 0);
			platform_video_dac_config(TVE_DAC_CVBS_PDD, 0);
			return;
		}
#endif
		/* the CVBS DAC follows plug detection, or else the ioctl */
		if (tve->cvbs_avail && !cvbs_en_ioctl && hotplug_enable && cvbs_plug_sts) {
			platform_video_dac_config(TVE_DAC_CVBS_PDA, 0);
			platform_video_dac_config(TVE_DAC_CVBS_PDD, 0);
		}
		return;
	}

	src = tve_vga_src_of(info->video_out_source);
	if (src >= 0)
		platform_video_dac_config(TVE_DAC_VGA_SRC, src);
	if (tve->cvbs_avail)
		platform_video_dac_config(TVE_DAC_CVBS_B14, 0);
	/*
	 * vga_dac_skip_ctrl: the boot logo already has the VGA DAC on; the
	 * first setting leaves it alone (no flicker), later ones power it.
	 */
	if (vga_dac_skip_ctrl) {
		vga_dac_skip_ctrl = 0;
		return;
	}
	tve_vga_power(0);
}

static int tve_codec_proc_init(void)
{
	if (tve->proc_users++ == 0)
		tve_start_plug_task();
	return 0;
}

static void tve_codec_proc_remove(void)
{
	if (tve->proc_users > 0 && --tve->proc_users == 0)
		tve_stop_plug_task();
}

static void tve_codec_remove(void *private)
{
}

static int tve_register_codecs(void)
{
	unsigned int i;

	for (i = 0; i < TVE_N_CODECS; i++) {
		codec_driver_t *c = &tve->codecs[i];

		if (!tve_codecs[i].vga && !tve->cvbs_avail)
			continue;	/* no CVBS on this package: no TV codecs */
		memset(c, 0, sizeof(*c));
		c->codec_id = tve_codecs[i].id;
		strscpy(c->name, tve_codecs[i].name, sizeof(c->name));
		c->setting = tve_codec_setting;
		c->enc_proc_init = tve_codec_proc_init;
		c->enc_proc_remove = tve_codec_proc_remove;
		c->remove = tve_codec_remove;
		if (codec_driver_register(c) < 0) {
			pr_err("tve100: register %u to pip fail!\n", c->codec_id);
			c->codec_id = (unsigned int)-1;
			continue;
		}
		tve->n_codecs++;
	}
	return tve->n_codecs ? 0 : -EIO;
}

static void tve_deregister_codecs(void)
{
	unsigned int i;

	for (i = 0; i < TVE_N_CODECS; i++)
		if (tve->codecs[i].name[0] && tve->codecs[i].codec_id != (unsigned int)-1)
			codec_driver_deregister(&tve->codecs[i]);
}

/* ---- /dev/tve100 ---- */

static long tve_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct tve_dev_ioct io;
	PIN_GROUP_CONFIG pin = { PIN_FUNC_MISC, 0 };
	int ret;

	if (_IOC_TYPE(cmd) != TV_DEV_IOC_MAGIC)
		return -ENOIOCTLCMD;
	if (cmd != TV_DEV_SET_EN && cmd != VGA_DEV_SET_EN && cmd != VGA_DEV_SET_SRC)
		return 0;	/* the vendor accepts any other 't' command */
	if (copy_from_user(&io, (void __user *)arg, sizeof(io)))
		return -EFAULT;

	switch (cmd) {
	case TV_DEV_SET_EN:
		if (io.data == 1 || io.data == 0) {
			platform_video_dac_config(TVE_DAC_CVBS_PDA, !io.data);
			platform_video_dac_config(TVE_DAC_CVBS_PDD, !io.data);
		}
		return 0;
	case VGA_DEV_SET_SRC:
		return platform_video_dac_config(TVE_DAC_VGA_SRC, io.data) ? -EINVAL : 0;
	}

	/* VGA_DEV_SET_EN: the DACs and the VGA_HS pin */
	if (io.data != 0 && io.data != 1)
		return 0;
	ret = nvt_pinmux_capture(&pin, 1);
	if (ret) {
		pr_err("tve100: get pinmux fail %d\n", ret);
		return -EFAULT;
	}
	if (io.data) {
		tve_vga_power(0);
		pin.config |= PIN_MISC_CFG_VGA_HS;
		ret = nvt_pinmux_update(&pin, 1);
	} else {
		pin.config &= ~PIN_MISC_CFG_VGA_HS;
		ret = nvt_pinmux_update(&pin, 1);
		if (!ret) {
			msleep(16);	/* a frame without sync before the DACs go */
			tve_vga_power(1);
		}
	}
	if (ret) {
		pr_err("tve100: set pinmux fail %d\n", ret);
		return -EFAULT;
	}
	return 0;
}

static const struct file_operations tve_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= tve_ioctl,
	/* laid out alike in both widths */
	NVT_COMPAT_PTR_IOCTL
};

static struct miscdevice tve_misc = {
	.minor	= MISC_DYNAMIC_MINOR,
	.name	= "tve100",
	.fops	= &tve_fops,
};

/* ---- /proc/tve100 ---- */

struct tve_proc_item {
	const char *name;
	const char *desc;
	int *param;
	int item;
};

static const struct tve_proc_item tve_proc_items[] = {
	{ "cvbs_det_en", "cvbs autodet enable", &cvbs_det_en, TVE_DAC_CVBS_DET },
	{ "cvbs_dac_pda", "cvbs dac analog power on/off", &cvbs_dac_pda, TVE_DAC_CVBS_PDA },
	{ "cvbs_dac_pdd", "cvbs dac digital power on/off", &cvbs_dac_pdd, TVE_DAC_CVBS_PDD },
	{ "cvbs_dac_trim", "cvbs dac bias trimming", &cvbs_dac_trim, TVE_DAC_CVBS_TRIM },
	{ "vga_dac_pda", "vga dac analog power on/off", &vga_dac_pda, TVE_DAC_VGA_PDA },
	{ "vga_src_sel", "vga source 0: LCD210, 1: LCD310_0 2: LCD310_1", &vga_src_sel,
	  TVE_DAC_VGA_SRC },
};

static int tve_proc_show(struct seq_file *m, void *v)
{
	const struct tve_proc_item *it = m->private;

	seq_printf(m, "%s: 0x%x\n", it->desc, *it->param);
	return 0;
}

static int tve_proc_open(struct inode *inode, struct file *file)
{
	return single_open(file, tve_proc_show, PDE_DATA(inode));
}

static ssize_t tve_proc_write(struct file *file, const char __user *buf, size_t count,
			      loff_t *ppos)
{
	const struct tve_proc_item *it = PDE_DATA(file_inode(file));
	char s[16];
	int val;

	if (count >= sizeof(s))
		return -EINVAL;
	if (copy_from_user(s, buf, count))
		return -EFAULT;
	s[count] = 0;
	if (kstrtoint(strim(s), 0, &val))
		return -EINVAL;
	*it->param = val;
	platform_video_dac_config(it->item, val);
	return count;
}

static const struct proc_ops tve_proc_ops = {
	.proc_open	= tve_proc_open,
	.proc_read	= seq_read,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
	.proc_write	= tve_proc_write,
};

static int tve_proc_init(void)
{
	unsigned int i;

	tve->proc = proc_mkdir("tve100", NULL);
	if (!tve->proc)
		return -ENOMEM;
	for (i = 0; i < ARRAY_SIZE(tve_proc_items); i++)
		if (!proc_create_data(tve_proc_items[i].name, 0644, tve->proc, &tve_proc_ops,
				      (void *)&tve_proc_items[i]))
			pr_warn("tve100: cannot create %s\n", tve_proc_items[i].name);
	return 0;
}

/* ---- probe ---- */

static void tve_trim_from_efuse(void)
{
	UINT16 data = 0;
	int ok = nvt_efuse_read_param(EFUSE_CVBS_VGA_TRIM_DATA, &data) == 0;
	int t;

	t = tve_efuse_cvbs_trim(data, ok);
	if (ok && t < 0)
		pr_warn("tve100: CVBS: efuse trim value over range 0x%x\n", data & 0x7f);
	platform_video_dac_config(TVE_DAC_CVBS_TRIM, t < 0 ? TVE_CVBS_TRIM_DEF : t);

	t = tve_efuse_vga_trim(data, ok);
	if (ok && t < 0)
		pr_warn("tve100: VGA: efuse trim value over range 0x%x\n", (data >> 7) & 0x7f);
	if (t < 0)
		t = TVE_VGA_TRIM_DEF;
	platform_video_dac_config(TVE_DAC_VGA_TRIM_R, t);
	platform_video_dac_config(TVE_DAC_VGA_TRIM_G, t);
	platform_video_dac_config(TVE_DAC_VGA_TRIM_B, t);
}

static int tve_probe(struct platform_device *pdev)
{
	struct resource *res;
	struct tve_dev *t;
	int ret;

	if (tve)
		return -EBUSY;
	t = devm_kzalloc(&pdev->dev, sizeof(*t), GFP_KERNEL);
	if (!t)
		return -ENOMEM;
	t->dev = &pdev->dev;
	spin_lock_init(&t->lock);
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res)
		return -ENODEV;
	t->base = devm_ioremap(&pdev->dev, res->start, resource_size(res));
	if (!t->base)
		return -ENOMEM;
	t->clk = devm_clk_get_optional(&pdev->dev, NULL);
	if (IS_ERR(t->clk))
		t->clk = NULL;
	/*
	 * NA51068's device tree names no clock for tve100@0; its clock is the
	 * one named after the device ("fad00000.tve100"), as nvt_hdmi20's. Left
	 * off, every register reads 0 and ignores writes: no VGA source, no
	 * CVBS (an AHB8008R-LME-NVT: enable_cnt 0 in clk_summary).
	 */
	if (!t->clk) {
		t->clk_named = clk_get(NULL, dev_name(&pdev->dev));
		if (IS_ERR(t->clk_named))
			t->clk_named = NULL;
		t->clk = t->clk_named;
	}
	ret = clk_prepare_enable(t->clk);
	if (ret) {
		if (t->clk_named)
			clk_put(t->clk_named);
		return ret;
	}
	/* before the interrupt: tve_isr() reaches the block through tve */
	tve = t;
	t->irq = platform_get_irq_optional(pdev, 0);
	if (t->irq > 0) {
		ret = devm_request_irq(&pdev->dev, t->irq, tve_isr, 0, "TVE_INT", t);
		if (ret) {
			dev_warn(&pdev->dev, "no IRQ %d (%d): no CVBS detection\n", t->irq, ret);
			t->irq = 0;
		}
	}

	tve_trim_from_efuse();
	t->cvbs_avail = TVE_CVBS_AVAILABLE();
	if (t->cvbs_avail)
		platform_video_dac_config(TVE_DAC_CVBS_B14, 0);
	else
		dev_info(&pdev->dev, "CVBS not supported by this package\n");

	ret = tve_register_codecs();
	if (ret)
		goto err;
	ret = misc_register(&tve_misc);
	if (ret) {
		pr_err("tve100: cannot register tve100 miscdev (err=%d)\n", ret);
		goto err_codec;
	}
	tve_proc_init();
	platform_set_drvdata(pdev, t);
	dev_info(&pdev->dev, "TVE100 at %pa, CVBS %s, VGA from %d\n", &res->start,
		 t->cvbs_avail ? "yes" : "no", platform_get_vga_src());
	return 0;

err_codec:
	tve_deregister_codecs();
err:
	if (t->irq > 0)
		devm_free_irq(&pdev->dev, t->irq, t);
	tve = NULL;
	clk_disable_unprepare(t->clk);
	if (t->clk_named)
		clk_put(t->clk_named);
	return ret;
}

static int tve_remove(struct platform_device *pdev)
{
	struct tve_dev *t = platform_get_drvdata(pdev);

	tve_stop_plug_task();
	proc_remove(t->proc);
	misc_deregister(&tve_misc);
	tve_deregister_codecs();
	if (t->irq > 0)
		devm_free_irq(&pdev->dev, t->irq, t);
	tve = NULL;
	clk_disable_unprepare(t->clk);
	if (t->clk_named)
		clk_put(t->clk_named);
	return 0;
}

static const struct of_device_id tve_of_match[] = {
	{ .compatible = "nvt,tve100" },
	{ }
};
MODULE_DEVICE_TABLE(of, tve_of_match);

static struct platform_driver tve_driver = {
	.probe	= tve_probe,
	.remove	= tve_remove,
	.driver	= {
		.name		= "tve100",
		.of_match_table	= tve_of_match,
	},
};
module_platform_driver(tve_driver);

MODULE_DESCRIPTION("NA51103 TV encoder and video DACs (open nvt_tve100)");
MODULE_LICENSE("GPL");
MODULE_VERSION("1.01.04");
