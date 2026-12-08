// SPDX-License-Identifier: GPL-2.0
/*
 * open_flcd200-drv: the NA51103 LCD210 display controller (lcd2@f0820000,
 * "nvt,lcd200"), a Faraday FTLCDC210 derivative that feeds the TV encoder
 * (BT.656) or the VGA DAC (parallel RGB). This module owns the registers,
 * the pixel clock and the interrupt; open_flcd200-pip decides what is
 * shown (include/videoout/lcd200_hw.h).
 *
 * /proc/flcd200/register dumps the registers, /proc/flcd200/pattern_gen
 * turns the test pattern on and off; brightness, saturation, hue,
 * sharpness and contrast read and set colour management, as the vendor's.
 *
 * Registers and sequences: docs/videoout-lcd210-tve.md. NA51103's LCD210
 * has no scaler: the desk size is the output size.
 */
#include <linux/clk.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/spinlock.h>
#include <linux/timer.h>
#include <linux/uaccess.h>
#include <videoout/lcd200_hw.h>
#include <videoout/tve100.h>

static unsigned int show_l2_reg_write;
module_param(show_l2_reg_write, uint, 0644);
MODULE_PARM_DESC(show_l2_reg_write, "0:off, 1:on");
static unsigned int single_vout;
module_param(single_vout, uint, 0644);
MODULE_PARM_DESC(single_vout, "0:off, 1:on");

/*
 * The pixel clock is looked up by name, "<physical address>.lcd2" from the
 * controller's resource: 2f0820000.lcd2 in the AArch64 map (the vendor's
 * AArch64 flcd200-common names that), f0820000.lcd2 in AArch32. A sharing
 * chip names its own.
 */

struct lcd200_dev {
	struct device *dev;
	void __iomem *base;
	struct clk *clk;
	char clk_name[24];
	int irq;
	spinlock_t lock;		/* registers, callback */
	int otype;			/* -1: no mode yet */
	bool enabled;
	u32 img_fmt;			/* IMG_FMT shadow */
	void (*vsync_cb)(void *data);
	void *vsync_data;
	u32 cursor_pos;			/* LCD200_CURSOR_POS while it is on */
	unsigned long last_irq;		/* jiffies of the last frame interrupt */
	struct timer_list tick;		/* stands in for the interrupt */
	struct proc_dir_entry *proc_reg, *proc_pat, *proc_cm[5];
};

static struct lcd200_dev *lcd;

static u32 rd(unsigned int ofs)
{
	return readl(lcd->base + ofs);
}

static void wr(unsigned int ofs, u32 v)
{
	if (show_l2_reg_write)
		pr_info("flcd200: [0x%03x] <- 0x%08x\n", ofs, v);
	writel(v, lcd->base + ofs);
}

static void wr_mask(unsigned int ofs, u32 v, u32 mask)
{
	wr(ofs, (rd(ofs) & ~mask) | (v & mask));
}

/* PANEL_PARAM bit 19 set and cleared, as the vendor does after a change */
static void pp_update(void)
{
	u32 pp = rd(LCD200_PANEL_PARAM) & ~LCD200_PP_UPDATE;

	wr(LCD200_PANEL_PARAM, pp | LCD200_PP_UPDATE);
	wr(LCD200_PANEL_PARAM, pp);
}

/*
 * The CVBS DAC on or off: the vendor's flcd200-common
 * platform_pmu_clock_gate() (platform200_cb + 48), which flcd200-pip
 * calls on LCD200_IOC_SET_CHIPSTATE (both chips) and, on NA51068, in
 * pip_post_init() (on) and pip_post_cleanup() (off).
 */
void lcd200_hw_cvbs_dac(int on)
{
	platform_video_dac_config(TVE_DAC_CVBS_PDA, !on);
	platform_video_dac_config(TVE_DAC_CVBS_PDD, !on);
}
EXPORT_SYMBOL(lcd200_hw_cvbs_dac);

int lcd200_hw_present(void)
{
	return lcd ? 0 : -ENODEV;
}
EXPORT_SYMBOL(lcd200_hw_present);

unsigned int lcd200_hw_fps(void)
{
	const struct lcd200_timing *t;

	if (!lcd || !lcd->enabled)
		return 0;
	t = lcd200_timing_of(lcd->otype);
	return t ? t->fps : 0;
}
EXPORT_SYMBOL(lcd200_hw_fps);

/*
 * defaults of the colour management block, as the vendor's dev_reset()
 * writes them for every mode (flcd200-drv.ko 0x33ec..0x3490, NA51103 and
 * NA51068 alike): 0x2000, 0x2000, 0x422008, 0x40000, through masked
 * writes; for a TV output at PAL (the res it hands platform_tve100_config()
 * is 3) 0x400 is 0x208d instead
 */
static void lcd200_cm_defaults(int otype)
{
	wr_mask(LCD200_COLOR_MP(0), otype == LCD200_OTYPE_CVBS_PAL ? 0x208d : 0x2000, 0x3fff);
	wr_mask(LCD200_COLOR_MP(1), 0x2000, 0x7fff);
	wr_mask(LCD200_COLOR_MP(2), 0x422008, 0xffffff);
	wr_mask(LCD200_COLOR_MP(3), 0x40000, 0x1f1fff);
}

int lcd200_hw_set_mode(int otype)
{
	const struct lcd200_timing *t = lcd200_timing_of(otype);
	struct lcd200_mode_regs r;
	unsigned long flags;
	u32 pp;

	if (!lcd)
		return -ENODEV;
	if (!t)
		return -EINVAL;
	lcd200_mode_regs(t, &r);
	if (lcd->clk && clk_set_rate(lcd->clk, t->pixclk_khz * 1000UL))
		dev_warn(lcd->dev, "pixel clock %u kHz not set\n", t->pixclk_khz);

	spin_lock_irqsave(&lcd->lock, flags);
	wr(LCD200_FEATURE, rd(LCD200_FEATURE) & ~(LCD200_FEAT_EN | LCD200_FEAT_SCALER));
	if (t->tv) {
		wr(LCD200_CCIR_PARAM, (rd(LCD200_CCIR_PARAM) & 4) | r.ccir_param);
		wr(LCD200_CCIR_RES, r.ccir_res);
		wr(LCD200_CCIR_FIELD, r.field);
		wr(LCD200_CCIR_VBLK01, r.vblk01);
		wr(LCD200_CCIR_VBLK23, r.vblk23);
		wr(LCD200_CCIR_VACT, r.vact);
		wr(LCD200_CCIR_HBLK01, r.hblk01);
		wr(LCD200_CCIR_HBLK2, r.hblk2);
		wr(LCD200_CCIR_HACT, r.hact);
	}
	lcd200_cm_defaults(otype);
	/* the vendor's: [2:0] 16 bits a pixel, bit 7 clear */
	pp = (rd(LCD200_PANEL_PARAM) & ~0x8f7u) | LCD200_PP_BPP16;
	if (!t->tv)
		pp |= 0x800;
	wr(LCD200_PANEL_PARAM, pp);
	wr(LCD200_HTIMING, r.htiming);
	wr(LCD200_VTIMING0, r.vtiming0);
	wr(LCD200_VTIMING1, r.vtiming1);
	wr(LCD200_POLARITY, r.polarity);
	wr(LCD200_HVTIMING_EX, r.hv_ex);
	wr(LCD200_PANEL_PARAM, (rd(LCD200_PANEL_PARAM) & ~0x600u) | (t->tv ? 0x400 : 0x600));
	if (!t->tv) {
		int c, k;

		wr(LCD200_SPANEL_PARAM, r.spanel);
		/* the vendor's gamma tables, on the RGB outputs only */
		for (c = 0; c < 3; c++)
			for (k = 0; k < 256; k += 4)
				wr(LCD200_GAMMA(c) + k, lcd200_gamma_word(lcd200_gamma_default[c], k));
	}
	wr(LCD200_IMG_FMT, lcd->img_fmt);
	wr(LCD200_FEATURE, (rd(LCD200_FEATURE) & ~LCD200_FEAT_CCIR) |
	   (t->tv ? LCD200_FEAT_CCIR : LCD200_FEAT_ON) | LCD200_FEAT_AXI | LCD200_FEAT_EN);
	wr(LCD200_INT_CLEAR, 0xf);
	wr(LCD200_INT_MASK, LCD200_INT_VSTATUS);
	lcd->otype = otype;
	lcd->enabled = true;
	spin_unlock_irqrestore(&lcd->lock, flags);
	return 0;
}
EXPORT_SYMBOL(lcd200_hw_set_mode);

void lcd200_hw_enable(int on)
{
	unsigned long flags;

	if (!lcd)
		return;
	spin_lock_irqsave(&lcd->lock, flags);
	if (on && lcd->otype >= 0)
		wr(LCD200_FEATURE, rd(LCD200_FEATURE) | LCD200_FEAT_AXI | LCD200_FEAT_EN);
	else
		wr(LCD200_FEATURE, rd(LCD200_FEATURE) & ~LCD200_FEAT_EN);
	lcd->enabled = on && lcd->otype >= 0;
	spin_unlock_irqrestore(&lcd->lock, flags);
}
EXPORT_SYMBOL(lcd200_hw_enable);

int lcd200_hw_is_enabled(void)
{
	return lcd && lcd->enabled;
}
EXPORT_SYMBOL(lcd200_hw_is_enabled);

int lcd200_hw_set_plane_addr(int plane, u32 paddr)
{
	if (!lcd)
		return -ENODEV;
	if (plane < 0 || plane >= LCD200_PLANES)
		return -EINVAL;
	wr(LCD200_FB_BASE(plane), paddr);
	return 0;
}
EXPORT_SYMBOL(lcd200_hw_set_plane_addr);

u32 lcd200_hw_get_plane_addr(int plane)
{
	if (!lcd || plane < 0 || plane >= LCD200_PLANES)
		return 0;
	return rd(LCD200_FB_BASE(plane));
}
EXPORT_SYMBOL(lcd200_hw_get_plane_addr);

int lcd200_hw_set_plane_fmt(int plane, int vim)
{
	unsigned long flags;
	u32 w;

	if (!lcd)
		return -ENODEV;
	if (plane < 0 || plane >= LCD200_PLANES)
		return -EINVAL;
	spin_lock_irqsave(&lcd->lock, flags);
	w = lcd200_img_fmt(lcd->img_fmt, plane, vim);
	if (w != ~0u) {
		lcd->img_fmt = w;
		wr(LCD200_IMG_FMT, w);
		if (plane == 0)		/* YUV in on plane 0 */
			wr_mask(LCD200_FEATURE, vim == LCD200_VIM_YUV422 ? LCD200_FEAT_YUV : 0,
				LCD200_FEAT_YUV | LCD200_FEAT_YUV420);
	}
	spin_unlock_irqrestore(&lcd->lock, flags);
	return w == ~0u ? -EINVAL : 0;
}
EXPORT_SYMBOL(lcd200_hw_set_plane_fmt);

void lcd200_hw_set_pip_mode(unsigned int mode)
{
	if (!lcd || mode > 2)
		return;
	/* PIP_En and Blend_En follow the number of sub pictures */
	wr_mask(LCD200_FEATURE, mode << LCD200_FEAT_PIP_SHIFT | mode << LCD200_FEAT_BLEND_SHIFT,
		3u << LCD200_FEAT_PIP_SHIFT | 3u << LCD200_FEAT_BLEND_SHIFT);
	pp_update();
}
EXPORT_SYMBOL(lcd200_hw_set_pip_mode);

void lcd200_hw_set_window(int plane, unsigned int x, unsigned int y, unsigned int w,
			  unsigned int h)
{
	if (!lcd || plane < 1 || plane > 2)
		return;
	/* x and the width in the high half (the vendor's pip_set_window) */
	wr(LCD200_PIP_POS(plane), (x & 0x7ff) << 16 | (y & 0x7ff));
	wr(LCD200_PIP_DIM(plane), (w & 0x7ff) << 16 | (h & 0x7ff));
	/*
	 * the vendor's pip_set_window() then writes sub picture 1's size
	 * again (its bit 27 masked off: the same value) and strobes
	 * PANEL_PARAM bit 19
	 */
	wr(LCD200_PIP_DIM(1), rd(LCD200_PIP_DIM(1)));
	pp_update();
}
EXPORT_SYMBOL(lcd200_hw_set_window);

void lcd200_hw_set_blend(unsigned int high, unsigned int low)
{
	if (lcd)
		wr_mask(LCD200_PIP_BLEND, (high & 0xff) << 8 | (low & 0xff), 0xffff);
}
EXPORT_SYMBOL(lcd200_hw_set_blend);

void lcd200_hw_set_priority(int l0, int l1, int l2)
{
	if (lcd)
		wr_mask(LCD200_PIP_PRI, (l2 & 3) << 4 | (l1 & 3) << 2 | (l0 & 3), 0x3f);
}
EXPORT_SYMBOL(lcd200_hw_set_priority);

void lcd200_hw_set_ckey(int enable, unsigned int rgb888)
{
	if (lcd)
		wr(LCD200_COLOR_KEY, (rgb888 & 0xffffff) | (enable ? 1u << 24 : 0));
}
EXPORT_SYMBOL(lcd200_hw_set_ckey);

void lcd200_hw_set_palette(int index, unsigned int rgb565)
{
	unsigned int ofs;

	if (!lcd || index < 0 || index > 255)
		return;
	ofs = LCD200_PALETTE + (index / 2) * 4;
	wr(ofs, lcd200_palette_word(rd(ofs), index, rgb565));
}
EXPORT_SYMBOL(lcd200_hw_set_palette);

void lcd200_hw_set_iq(const lcd200_drv_iq_t *iq)
{
	if (!lcd)
		return;
	/* the vendor's pip_set_iq(): saturation stays as it is */
	wr_mask(LCD200_COLOR_MP(0), lcd200_cm0(iq->brightness, 0), LCD200_CM0_BRIGHT_MASK);
	wr_mask(LCD200_COLOR_MP(2), lcd200_cm2(iq->sharpness.k0, iq->sharpness.k1,
					       iq->sharpness.threshold0, iq->sharpness.threshold1),
		LCD200_CM2_MASK);
	wr_mask(LCD200_COLOR_MP(3), lcd200_cm3(iq->contrast.contrast), LCD200_CM3_MASK);
	wr_mask(LCD200_COLOR_MP(1), lcd200_cm1(iq->hue.cos_val, iq->hue.sin_val), LCD200_CM1_MASK);
}
EXPORT_SYMBOL(lcd200_hw_set_iq);

/* FEATURE changes in BT.656 are taken with PANEL_PARAM bit 19's pulse */
static void tv_update(void)
{
	if (rd(LCD200_FEATURE) & LCD200_FEAT_CCIR)
		pp_update();
}

void lcd200_hw_cursor_pos(int x, int y)
{
	unsigned long flags;

	if (!lcd)
		return;
	spin_lock_irqsave(&lcd->lock, flags);
	lcd->cursor_pos = lcd200_cursor_pos(x, y, 1);
	wr(LCD200_CURSOR_POS, lcd->cursor_pos);
	tv_update();
	spin_unlock_irqrestore(&lcd->lock, flags);
}
EXPORT_SYMBOL(lcd200_hw_cursor_pos);

void lcd200_hw_cursor_color(int k, unsigned int ycbcr)
{
	if (lcd && k >= 1 && k <= 3)
		wr(LCD200_CURSOR_COL(k), ycbcr & 0xffffff);
}
EXPORT_SYMBOL(lcd200_hw_cursor_color);

void lcd200_hw_cursor_image(const unsigned int words[64])
{
	unsigned long flags;
	int i;

	if (!lcd)
		return;
	spin_lock_irqsave(&lcd->lock, flags);
	for (i = 0; i < 64; i++)
		wr(LCD200_CURSOR_DATA + 4 * i, words[i]);
	lcd->cursor_pos |= LCD200_CURSOR_32 | LCD200_CURSOR_POS_ON;
	wr(LCD200_CURSOR_POS, lcd->cursor_pos);
	spin_unlock_irqrestore(&lcd->lock, flags);
}
EXPORT_SYMBOL(lcd200_hw_cursor_image);

void lcd200_hw_cursor_enable(int on)
{
	unsigned long flags;

	if (!lcd)
		return;
	spin_lock_irqsave(&lcd->lock, flags);
	wr_mask(LCD200_FEATURE, on ? LCD200_FEAT_CURSOR : 0, LCD200_FEAT_CURSOR);
	tv_update();
	spin_unlock_irqrestore(&lcd->lock, flags);
}
EXPORT_SYMBOL(lcd200_hw_cursor_enable);

void lcd200_hw_set_vsync_cb(void (*cb)(void *data), void *data)
{
	unsigned long flags;

	if (!lcd)
		return;
	spin_lock_irqsave(&lcd->lock, flags);
	lcd->vsync_cb = cb;
	lcd->vsync_data = data;
	spin_unlock_irqrestore(&lcd->lock, flags);
}
EXPORT_SYMBOL(lcd200_hw_set_vsync_cb);

static void lcd200_frame(void)
{
	void (*cb)(void *data);
	void *data;

	spin_lock(&lcd->lock);
	cb = lcd->vsync_cb;
	data = lcd->vsync_data;
	spin_unlock(&lcd->lock);
	if (cb)
		cb(data);
}

static irqreturn_t lcd200_isr(int irq, void *dev)
{
	u32 sts = rd(LCD200_INT_STATUS);

	if (!(sts & 0xf))
		return IRQ_NONE;
	wr(LCD200_INT_CLEAR, sts & 0xf);
	if (sts & LCD200_INT_VSTATUS) {
		lcd->last_irq = jiffies;
		/* the vendor's handler rewrites the cursor's place each frame */
		if (rd(LCD200_FEATURE) & LCD200_FEAT_CURSOR) {
			spin_lock(&lcd->lock);
			wr(LCD200_CURSOR_POS, lcd->cursor_pos);
			tv_update();
			spin_unlock(&lcd->lock);
		}
		lcd200_frame();
	}
	return IRQ_HANDLED;
}

/* every frame period: a frame done of our own when the interrupt stays away */
static void lcd200_tick(struct timer_list *t)
{
	unsigned int fps = lcd200_hw_fps() ?: 30;
	unsigned long period = max(1UL, (unsigned long)HZ / fps);
	unsigned long flags;

	if (time_after(jiffies, lcd->last_irq + 2 * period)) {
		local_irq_save(flags);
		lcd200_frame();
		local_irq_restore(flags);
	}
	mod_timer(&lcd->tick, jiffies + period);
}

/* ---- /proc/flcd200/{register,pattern_gen} ---- */

static int reg_show(struct seq_file *m, void *v)
{
	static const struct { unsigned int from, to; const char *what; } blk[] = {
		{ 0x000, 0x054, "LCD Global Parameters" },
		{ 0x100, 0x13c, "LCD timing and polarity parameters" },
		{ 0x200, 0x230, "LCD output format parameters" },
		{ 0x300, 0x328, "LCD image parameters" },
		{ 0x400, 0x410, "LCD image color management" },
	};
	unsigned int i, o;

	for (i = 0; i < ARRAY_SIZE(blk); i++) {
		seq_printf(m, "%s\n", blk[i].what);
		for (o = blk[i].from; o < blk[i].to; o += 4)
			seq_printf(m, "offset[%3x] = 0x%08x\n", o, rd(o));
	}
	return 0;
}

static int reg_open(struct inode *inode, struct file *file)
{
	return single_open(file, reg_show, NULL);
}

static const struct proc_ops reg_ops = {
	.proc_open	= reg_open,
	.proc_read	= seq_read,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

static int pat_show(struct seq_file *m, void *v)
{
	seq_puts(m, "0: disabled, 1: enabled\n");
	seq_printf(m, "Pattern Generation %s.\n",
		   rd(LCD200_FEATURE) & LCD200_FEAT_PATGEN ? "enabled" : "disabled");
	return 0;
}

static int pat_open(struct inode *inode, struct file *file)
{
	return single_open(file, pat_show, NULL);
}

static ssize_t pat_write(struct file *file, const char __user *buf, size_t n, loff_t *ppos)
{
	char s[8];
	int v;

	if (n >= sizeof(s) || copy_from_user(s, buf, n))
		return -EINVAL;
	s[n] = 0;
	if (kstrtoint(strim(s), 0, &v))
		return -EINVAL;
	wr_mask(LCD200_FEATURE, v ? LCD200_FEAT_PATGEN : 0, LCD200_FEAT_PATGEN);
	return n;
}

static const struct proc_ops pat_ops = {
	.proc_open	= pat_open,
	.proc_read	= seq_read,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
	.proc_write	= pat_write,
};

/*
 * The vendor's colour files: what they print and take (flcd200-drv.ko
 * brightness_show() .. contrast_proc_write()); a write goes straight to
 * the register, through the vendor's mask.
 */
enum { CM_BRIGHT, CM_SAT, CM_HUE, CM_SHARP, CM_CONTRAST };
static const char *const cm_name[] = {
	"brightness", "saturation", "hue", "sharpness", "contrast",
};

static int cm_show(struct seq_file *m, void *v)
{
	u32 r;

	switch ((long)m->private) {
	case CM_BRIGHT:
		seq_puts(m, "The brightness range is -127 ~ +127. \n");
		seq_printf(m, "Current brightness value is %d. \n",
			   lcd200_cm_brightness(rd(LCD200_COLOR_MP(0))));
		break;
	case CM_SAT:
		seq_puts(m, "The saturation range is 0 ~ 63. \n");
		seq_printf(m, "Current saturation value is %u. \n",
			   lcd200_cm_saturation(rd(LCD200_COLOR_MP(0))));
		break;
	case CM_HUE:
		r = rd(LCD200_COLOR_MP(1));
		seq_puts(m, "Valid range for both HueCosValue and HueSinValue is -32 ~ +32. \n");
		seq_printf(m, "Current HueCosValue = %d, HueSinValue = %d \n", lcd200_cm_cos(r),
			   lcd200_cm_sin(r));
		break;
	case CM_SHARP:
		r = rd(LCD200_COLOR_MP(2));
		seq_puts(m, "Range for K0 and K1 is 0 - 15, range for threshold0 and threshold1 is 0 - 255 \n");
		seq_puts(m, "K0   K1   Threshold0   Threshold1 \n");
		seq_printf(m, "%-2u   %-2u   %-10u   %-10u \n", (r >> 16) & 0xf, (r >> 20) & 0xf,
			   r & 0xff, (r >> 8) & 0xff);
		break;
	case CM_CONTRAST:
		seq_puts(m, "The contrast slope range is 1 ~ 31. \n");
		seq_printf(m, "Current contrast slope is %u. \n", (rd(LCD200_COLOR_MP(3)) >> 16) & 0x1f);
		break;
	}
	return 0;
}

static int cm_open(struct inode *inode, struct file *file)
{
	return single_open(file, cm_show, PDE_DATA(inode));
}

static ssize_t cm_write(struct file *file, const char __user *buf, size_t n, loff_t *ppos)
{
	long which = (long)((struct seq_file *)file->private_data)->private;
	unsigned long flags;
	int a, b, c, d;
	char s[64];

	if (n >= sizeof(s) || copy_from_user(s, buf, n))
		return -EINVAL;
	s[n] = 0;
	switch (which) {
	case CM_BRIGHT:
		if (sscanf(s, "%d", &a) != 1 || a < -127 || a > 127)
			return -EINVAL;
		break;
	case CM_SAT:
		if (sscanf(s, "%d", &a) != 1 || a < 0 || a > 63)
			return -EINVAL;
		break;
	case CM_HUE:
		if (sscanf(s, "%d %d", &a, &b) != 2 || abs(a) > 32 || abs(b) > 32)
			return -EINVAL;
		break;
	case CM_SHARP:
		if (sscanf(s, "%d %d %d %d", &a, &b, &c, &d) != 4 || a < 0 || a > 15 || b < 0 ||
		    b > 15 || c < 0 || c > 255 || d < 0 || d > 255)
			return -EINVAL;
		break;
	default:
		if (sscanf(s, "%d", &a) != 1 || a < 1 || a > 31)
			return -EINVAL;
		break;
	}
	spin_lock_irqsave(&lcd->lock, flags);
	switch (which) {
	case CM_BRIGHT:
		wr_mask(LCD200_COLOR_MP(0), lcd200_cm0(a, 0), LCD200_CM0_BRIGHT_MASK);
		break;
	case CM_SAT:
		wr_mask(LCD200_COLOR_MP(0), lcd200_cm0(0, a), LCD200_CM0_SAT_MASK);
		break;
	case CM_HUE:
		wr_mask(LCD200_COLOR_MP(1), lcd200_cm1(a, b), LCD200_CM1_MASK);
		break;
	case CM_SHARP:
		wr_mask(LCD200_COLOR_MP(2), lcd200_cm2(a, b, c, d), LCD200_CM2_MASK);
		break;
	default:
		wr_mask(LCD200_COLOR_MP(3), lcd200_cm3(a), LCD200_CM3_MASK);
		break;
	}
	spin_unlock_irqrestore(&lcd->lock, flags);
	return n;
}

static const struct proc_ops cm_ops = {
	.proc_open	= cm_open,
	.proc_read	= seq_read,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
	.proc_write	= cm_write,
};

/* ---- platform driver ---- */

static int lcd200_probe(struct platform_device *pdev)
{
	struct lcd200_dev *l;
	struct resource *res;
	int ret;

	if (lcd)
		return -EBUSY;
	l = devm_kzalloc(&pdev->dev, sizeof(*l), GFP_KERNEL);
	if (!l)
		return -ENOMEM;
	l->dev = &pdev->dev;
	l->otype = -1;
	spin_lock_init(&l->lock);
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res)
		return -ENODEV;
	l->base = devm_ioremap(&pdev->dev, res->start, resource_size(res));
	if (!l->base)
		return -ENOMEM;
#ifdef LCD200_CLK_NAME
	strscpy(l->clk_name, LCD200_CLK_NAME, sizeof(l->clk_name));
#else
	snprintf(l->clk_name, sizeof(l->clk_name), "%llx.lcd2", (unsigned long long)res->start);
#endif
	l->clk = clk_get(NULL, l->clk_name);
	if (IS_ERR(l->clk)) {
		dev_warn(&pdev->dev, "no clock %s\n", l->clk_name);
		l->clk = NULL;
	} else if (clk_prepare_enable(l->clk)) {
		clk_put(l->clk);
		l->clk = NULL;
	}
	lcd = l;
	/* whatever the boot loader left: off, interrupts masked */
	wr(LCD200_INT_MASK, 0);
	wr(LCD200_INT_CLEAR, 0xf);
	/* the vendor's load-time priorities and second colour key */
	wr(LCD200_PIP_PRI, LCD200_PIP_PRI_LOAD);
	wr(LCD200_COLOR_KEY2, 1u << 24);
	l->img_fmt = rd(LCD200_IMG_FMT);

	l->irq = platform_get_irq_optional(pdev, 0);
	if (l->irq > 0) {
		ret = devm_request_irq(&pdev->dev, l->irq, lcd200_isr, 0, "flcd200", l);
		if (ret) {
			dev_warn(&pdev->dev, "IRQ %d: %d\n", l->irq, ret);
			l->irq = 0;
		}
	}
	l->last_irq = jiffies;
	timer_setup(&l->tick, lcd200_tick, 0);
	mod_timer(&l->tick, jiffies + HZ / 30 + 1);
	platform_set_drvdata(pdev, l);
	dev_info(&pdev->dev, "LCD210 at %pa, irq %d\n", &res->start, l->irq);
	return 0;
}

static int lcd200_remove(struct platform_device *pdev)
{
	struct lcd200_dev *l = platform_get_drvdata(pdev);

	del_timer_sync(&l->tick);
	wr(LCD200_INT_MASK, 0);
	if (l->irq > 0)
		devm_free_irq(&pdev->dev, l->irq, l);
	lcd = NULL;
	if (l->clk) {
		clk_disable_unprepare(l->clk);
		clk_put(l->clk);
	}
	return 0;
}

static const struct of_device_id lcd200_of_match[] = {
	{ .compatible = "nvt,lcd200" },
	{ }
};
MODULE_DEVICE_TABLE(of, lcd200_of_match);

static struct platform_driver lcd200_driver = {
	.probe	= lcd200_probe,
	.remove	= lcd200_remove,
	.driver	= {
		.name		= "flcd200",
		.of_match_table	= lcd200_of_match,
	},
};

static int __init lcd200_init(void)
{
	struct proc_dir_entry *root = flcd200_proc_root();
	int ret = platform_driver_register(&lcd200_driver);
	long i;

	if (ret)
		return ret;
	if (root && lcd) {
		lcd->proc_reg = proc_create("register", 0444, root, &reg_ops);
		lcd->proc_pat = proc_create("pattern_gen", 0644, root, &pat_ops);
		for (i = 0; i < ARRAY_SIZE(cm_name); i++)
			lcd->proc_cm[i] = proc_create_data(cm_name[i], 0644, root, &cm_ops,
							   (void *)i);
	}
	return 0;
}

static void __exit lcd200_exit(void)
{
	if (lcd) {
		int i;

		proc_remove(lcd->proc_reg);
		proc_remove(lcd->proc_pat);
		for (i = 0; i < ARRAY_SIZE(lcd->proc_cm); i++)
			proc_remove(lcd->proc_cm[i]);
	}
	platform_driver_unregister(&lcd200_driver);
}

module_init(lcd200_init);
module_exit(lcd200_exit);
MODULE_DESCRIPTION("NA51103 LCD210 display controller (open flcd200-drv)");
MODULE_LICENSE("GPL");
MODULE_VERSION("0.1.4");
