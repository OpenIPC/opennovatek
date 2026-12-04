// SPDX-License-Identifier: GPL-2.0
/*
 * open_flcd300-drv: the LCD310 display controllers of NA51103
 * (lcd3@f0800000 "nvt,lcd300", lcd3@f0810000 "nvt,lcd300_1").
 *
 * Owns the registers: the output mode (timing generator, output scaler,
 * colour conversion), the three planes with their input scalers, the
 * mixer, the write-back (the second output scaler and its DMA), the
 * frame-end interrupt. Register values come from
 * lcd310_logic.h; this file only applies them, under one spinlock per
 * controller, and sets the update bit so the controller takes a
 * consistent set at the next frame.
 *
 * Nothing waits on the hardware: on a board where the block does not run
 * (or in QEMU without it) the calls succeed and the frame counter stays.
 */
#include <linux/clk.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <videoout/lcd310.h>
#include "lcd310_logic.h"

/* the vendor's parameters, accepted */
static int show_ld_reg_write;
module_param(show_ld_reg_write, int, 0644);
MODULE_PARM_DESC(show_ld_reg_write, "0:off, 1:on (log every register write)");
static int single_vout;
module_param(single_vout, int, 0444);
MODULE_PARM_DESC(single_vout, "0:off, 1:on (accepted)");
static int dark_level;
module_param(dark_level, int, 0444);
MODULE_PARM_DESC(dark_level, "0 ~ 255 (accepted)");
static int regv_test;
module_param(regv_test, int, 0444);
MODULE_PARM_DESC(regv_test, "accepted, the vendor's register test mode is not implemented");

struct lcd310 {
	struct device *dev;
	int idx;
	void __iomem *base;
	int irq;
	struct clk *clk;
	spinlock_t lock;
	struct l3_io io;
	int running;
	struct l3_timing t;
	unsigned int desk_w, desk_h;
	struct l3_plane plane[LCD300_PLANES];
	struct l3_wb wb;
	unsigned int frames, irqs;
	void (*vsync_cb)(void *data);
	void *vsync_data;
	/* the IQ files: stored as written, see the README */
	char iq[7][96];
	struct proc_dir_entry *iq_proc[7];
};

/* the clock is named after the device on NA51103; a sharing chip may differ */
/* NA51068's write-back has no format, CbCr or line offset registers */
#ifdef CHIP_NA51068
#define L3_NA51068	1
#else
#define L3_NA51068	0
#endif

#ifndef LCD310_CLK_NAME
#define LCD310_CLK_NAME(pdev)	dev_name(&(pdev)->dev)
#endif

static struct lcd310 *devs[LCD310_MAX_DEV];
static DEFINE_MUTEX(devs_lock);

static void l3_mmio_w(void *ctx, unsigned int off, unsigned int val)
{
	struct lcd310 *l = ctx;

	if (show_ld_reg_write)
		pr_info("lcd310_%d: 0x%03x <- 0x%08x\n", l->idx, off, val);
	writel(val, l->base + off);
}

static unsigned int l3_mmio_r(void *ctx, unsigned int off)
{
	struct lcd310 *l = ctx;

	return readl(l->base + off);
}

struct lcd310 *lcd310_get(int idx)
{
	return idx >= 0 && idx < LCD310_MAX_DEV ? READ_ONCE(devs[idx]) : NULL;
}
EXPORT_SYMBOL(lcd310_get);

int lcd310_set_mode(struct lcd310 *l, const struct l3_timing *t,
		    unsigned int desk_w, unsigned int desk_h)
{
	unsigned long flags;
	int ret, n;

	if (!l || !t || !desk_w || !desk_h || desk_w > 4096 || desk_h > 4096)
		return -EINVAL;
	ret = platform_chg_clk(l->idx, t->pclk_khz);
	if (ret && abs(ret - (int)t->pclk_khz) > (int)t->pclk_khz / 100)
		dev_warn(l->dev, "pixel clock %d kHz for %u kHz\n", ret, t->pclk_khz);

	spin_lock_irqsave(&l->lock, flags);
	ret = l3_write_mode(&l->io, t, desk_w, desk_h);
	if (!ret) {
		l->t = *t;
		l->desk_w = desk_w;
		l->desk_h = desk_h;
		l->running = 1;
	}
	spin_unlock_irqrestore(&l->lock, flags);
	if (ret)
		return ret;
	/* the planes and the write-back again, on the new desktop */
	for (n = 0; n < LCD300_PLANES; n++)
		if (l->plane[n].enable)
			lcd310_set_plane(l, n, &l->plane[n]);
	if (l->wb.enable && lcd310_set_writeback(l, &l->wb)) {
		dev_warn(l->dev, "write-back %ux%u does not fit the desktop: off\n",
			 l->wb.w, l->wb.h);
		l->wb.enable = 0;
	}
	dev_info(l->dev, "%ux%u@%u (%u kHz), desktop %ux%u\n", t->w, t->h, t->fps,
		 t->pclk_khz, desk_w, desk_h);
	return 0;
}
EXPORT_SYMBOL(lcd310_set_mode);

void lcd310_stop(struct lcd310 *l)
{
	unsigned long flags;
	int n;

	if (!l)
		return;
	spin_lock_irqsave(&l->lock, flags);
	l3_w(&l->io, L3_INT_EN, 0);
	l3_w(&l->io, L3_INT_CLR, 0xFF);
	l3_set(&l->io, L3_VTC_CTRL, VTC_EN, 0);
	for (n = 0; n < LCD300_PLANES; n++)
		l3_set(&l->io, L3_CH(n) + CH_CTRL, CH_EN, 0);
	l3_set(&l->io, L3_CTRL, 0, L3_UPDATE);
	l->running = 0;
	spin_unlock_irqrestore(&l->lock, flags);
}
EXPORT_SYMBOL(lcd310_stop);

int lcd310_is_running(struct lcd310 *l)
{
	return l && l->running;
}
EXPORT_SYMBOL(lcd310_is_running);

int lcd310_set_plane(struct lcd310 *l, int n, const struct l3_plane *p)
{
	struct l3_plane_regs r;
	struct l3_plane q;
	unsigned long flags;
	int ret;

	if (!l || n < 0 || n >= LCD300_PLANES || !p)
		return -EINVAL;
	q = *p;
	/* a window past the desktop is cut to it */
	if (q.enable && l->desk_w && l->desk_h) {
		if (q.dst_x >= l->desk_w || q.dst_y >= l->desk_h)
			q.enable = 0;
	}
	ret = l3_plane_regs(&q, &r);
	if (ret)
		return ret;
	spin_lock_irqsave(&l->lock, flags);
	l3_write_plane(&l->io, n, &q, &r);
	l3_set(&l->io, L3_CTRL, 0, L3_UPDATE);
	l->plane[n] = *p;
	spin_unlock_irqrestore(&l->lock, flags);
	return 0;
}
EXPORT_SYMBOL(lcd310_set_plane);

int lcd310_flip(struct lcd310 *l, int n, unsigned int pa)
{
	struct l3_plane_regs r;
	unsigned long flags;
	int ret;

	if (!l || n < 0 || n >= LCD300_PLANES || !l->plane[n].enable || (pa & 0xF))
		return -EINVAL;
	spin_lock_irqsave(&l->lock, flags);
	l->plane[n].pa = pa;
	ret = l3_plane_regs(&l->plane[n], &r);
	if (!ret) {
		l3_w(&l->io, L3_CH(n) + CH_ADDR0, r.addr0);
		l3_w(&l->io, L3_CH(n) + CH_ADDR1, r.addr1);
		l3_set(&l->io, L3_CTRL, 0, L3_UPDATE);
	}
	spin_unlock_irqrestore(&l->lock, flags);
	return ret;
}
EXPORT_SYMBOL(lcd310_flip);

int lcd310_set_writeback(struct lcd310 *l, const struct l3_wb *wb)
{
	struct l3_wb_regs r;
	unsigned long flags;
	int ret;

	if (!l || !wb)
		return -EINVAL;
	spin_lock_irqsave(&l->lock, flags);
	/* checked against the current desktop, or kept for the first mode */
	ret = l3_wb_regs(wb, l->desk_w ? l->desk_w : 1920, l->desk_h ? l->desk_h : 1080,
			 L3_NA51068, &r);
	if (!ret) {
		l->wb = *wb;
		if (l->running || !wb->enable) {
			l3_write_wb(&l->io, &r, L3_NA51068);
			l3_set(&l->io, L3_CTRL, 0, L3_UPDATE);
		}
	}
	spin_unlock_irqrestore(&l->lock, flags);
	return ret;
}
EXPORT_SYMBOL(lcd310_set_writeback);

int lcd310_writeback_addr(struct lcd310 *l, unsigned int pa)
{
	unsigned long flags;

	if (!l || !pa || (pa & 7))
		return -EINVAL;
	spin_lock_irqsave(&l->lock, flags);
	if (!l->wb.enable) {
		spin_unlock_irqrestore(&l->lock, flags);
		return -EINVAL;
	}
	l->wb.pa = pa;
	l3_w(&l->io, L3_WB_ADDR, pa);
	if (!L3_NA51068 && l->wb.fmt == L3_WB_YUV420)
		l3_w(&l->io, L3_WB_CADDR, pa + l->wb.w * l->wb.h);
	l3_set(&l->io, L3_CTRL, 0, L3_UPDATE);
	spin_unlock_irqrestore(&l->lock, flags);
	return 0;
}
EXPORT_SYMBOL(lcd310_writeback_addr);

int lcd310_set_mixer(struct lcd310 *l, const int map[LCD300_PLANES])
{
	unsigned long flags;
	int i;

	if (!l)
		return -EINVAL;
	for (i = 0; i < LCD300_PLANES; i++)
		if (map[i] < 0 || map[i] >= LCD300_PLANES)
			return -EINVAL;
	spin_lock_irqsave(&l->lock, flags);
	l3_w(&l->io, L3_MIXER, l3_mixer(map));
	l3_set(&l->io, L3_CTRL, 0, L3_UPDATE);
	spin_unlock_irqrestore(&l->lock, flags);
	return 0;
}
EXPORT_SYMBOL(lcd310_set_mixer);

int lcd310_set_blend(struct lcd310 *l, const int blend[LCD300_PLANES])
{
	unsigned long flags;
	int i;

	if (!l)
		return -EINVAL;
	spin_lock_irqsave(&l->lock, flags);
	for (i = 0; i < LCD300_PLANES; i++)
		l3_w(&l->io, L3_BLEND(i), clamp(blend[i], 0, 255));
	l3_set(&l->io, L3_CTRL, 0, L3_UPDATE);
	spin_unlock_irqrestore(&l->lock, flags);
	return 0;
}
EXPORT_SYMBOL(lcd310_set_blend);

int lcd310_set_ckey(struct lcd310 *l, int plane, int enable, int r, int g, int b)
{
	unsigned int k0, k1;
	unsigned long flags;

	if (!l || plane < 0 || plane >= LCD300_PLANES)
		return -EINVAL;
	l3_ckey_regs(enable, r, g, b, &k0, &k1);
	spin_lock_irqsave(&l->lock, flags);
	l3_w(&l->io, L3_CKEY(plane), k0);
	l3_w(&l->io, L3_CKEY(plane) + 4, k1);
	l3_set(&l->io, L3_CTRL, 0, L3_UPDATE);
	spin_unlock_irqrestore(&l->lock, flags);
	return 0;
}
EXPORT_SYMBOL(lcd310_set_ckey);

/* palette entry idx (0..255) to rgb565: LCD300_IOC_SET_PALETTE */
int lcd310_set_palette(struct lcd310 *l, int idx, unsigned int rgb565)
{
	unsigned long flags;
	unsigned int off;

	if (!l || idx < 0 || idx >= L3_PALETTE_N)
		return -EINVAL;
	off = L3_PALETTE_OFF(idx);
	spin_lock_irqsave(&l->lock, flags);
	l3_w(&l->io, off, l3_palette_word(l3_mmio_r(l, off), idx, rgb565));
	spin_unlock_irqrestore(&l->lock, flags);
	return 0;
}
EXPORT_SYMBOL(lcd310_set_palette);

int lcd310_set_vsync_cb(struct lcd310 *l, void (*cb)(void *data), void *data)
{
	unsigned long flags;

	if (!l)
		return -EINVAL;
	spin_lock_irqsave(&l->lock, flags);
	l->vsync_cb = cb;
	l->vsync_data = data;
	spin_unlock_irqrestore(&l->lock, flags);
	return 0;
}
EXPORT_SYMBOL(lcd310_set_vsync_cb);

unsigned int lcd310_frame_count(struct lcd310 *l)
{
	return l ? READ_ONCE(l->frames) : 0;
}
EXPORT_SYMBOL(lcd310_frame_count);

void lcd310_get_info(struct lcd310 *l, struct lcd300_sysinfo *info)
{
	memset(info, 0, sizeof(*info));
	if (!l || !l->running)
		return;
	info->fps = l->t.fps;
	info->idim_xres = l->desk_w;
	info->idim_yres = l->desk_h;
	info->odim_xres = l->t.w;
	info->odim_yres = l->t.h;
}
EXPORT_SYMBOL(lcd310_get_info);

static irqreturn_t lcd310_irq(int irq, void *data)
{
	struct lcd310 *l = data;
	u32 sts;

	sts = readl(l->base + L3_INT_STS) & readl(l->base + L3_INT_EN);
	if (!sts)
		return IRQ_NONE;
	writel(sts, l->base + L3_INT_CLR);
	l->irqs++;
	if (!(sts & L3_INT_FRAME))
		return IRQ_HANDLED;
	l->frames++;
	return IRQ_WAKE_THREAD;
}

static irqreturn_t lcd310_irq_thread(int irq, void *data)
{
	struct lcd310 *l = data;
	void (*cb)(void *data);
	void *cb_data;
	unsigned long flags;

	spin_lock_irqsave(&l->lock, flags);
	cb = l->vsync_cb;
	cb_data = l->vsync_data;
	spin_unlock_irqrestore(&l->lock, flags);
	if (cb)
		cb(cb_data);
	return IRQ_HANDLED;
}

/* ---- /proc/flcd300{,_1}: the controller's state and the IQ files ---- */

static const char *const iq_name[7] = {
	"brightness", "contrast", "hue", "hue_sat", "sharpness", "ce", "ygamma"
};

static int iq_show(struct seq_file *m, void *v)
{
	char *val = m->private;

	seq_printf(m, "%s\n", val[0] ? val : "0");
	return 0;
}

static int iq_open(struct inode *inode, struct file *file)
{
	return single_open(file, iq_show, PDE_DATA(inode));
}

static ssize_t iq_write(struct file *file, const char __user *buf, size_t len, loff_t *pos)
{
	char *val = PDE_DATA(file_inode(file));
	char tmp[96];
	size_t n = min(len, sizeof(tmp) - 1);

	if (copy_from_user(tmp, buf, n))
		return -EFAULT;
	tmp[n] = 0;
	strim(tmp);
	strscpy(val, tmp, 96);
	return len;
}

static const struct proc_ops iq_ops = {
	.proc_open	= iq_open,
	.proc_read	= seq_read,
	.proc_write	= iq_write,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

static int state_show(struct seq_file *m, void *v)
{
	struct lcd310 *l = m->private;
	int n;

	seq_printf(m, "lcd310_%d: %s, %u frames, %u interrupts\n", l->idx,
		   l->running ? "running" : "stopped", l->frames, l->irqs);
	if (l->running)
		seq_printf(m, "  output %ux%u@%u %u kHz (VIC %u), desktop %ux%u\n", l->t.w, l->t.h,
			   l->t.fps, l->t.pclk_khz, l->t.vic, l->desk_w, l->desk_h);
	for (n = 0; n < LCD300_PLANES; n++) {
		const struct l3_plane *p = &l->plane[n];

		seq_printf(m, "  plane %d: %s fmt %d %ux%u+%u+%u of %ux%u at 0x%08x -> %ux%u+%u+%u\n",
			   n, p->enable ? "on " : "off", p->fmt, p->w, p->h, p->x, p->y,
			   p->bg_w, p->bg_h, p->pa, p->dst_w, p->dst_h, p->dst_x, p->dst_y);
	}
	if (l->wb.enable)
		seq_printf(m, "  write-back: %s %s %ux%u, picture at %u,%u (right %u, bottom %u), 0x%08x\n",
			   l->wb.from_vtc ? "screen" : "desktop",
			   l->wb.fmt == L3_WB_YUV420 ? "4:2:0" : "4:2:2", l->wb.w, l->wb.h,
			   l->wb.lx, l->wb.ty, l->wb.rx, l->wb.by, l->wb.pa);
	else
		seq_puts(m, "  write-back: off\n");
	return 0;
}

static int state_open(struct inode *inode, struct file *file)
{
	return single_open(file, state_show, PDE_DATA(inode));
}

static const struct proc_ops state_ops = {
	.proc_open	= state_open,
	.proc_read	= seq_read,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

static void lcd310_proc_init(struct lcd310 *l)
{
	struct proc_dir_entry *root = flcd300_proc_root(l->idx);
	int i;

	if (!root)
		return;
	proc_create_data("lcdc_state", 0444, root, &state_ops, l);
	for (i = 0; i < ARRAY_SIZE(iq_name); i++)
		l->iq_proc[i] = proc_create_data(iq_name[i], 0644, root, &iq_ops, l->iq[i]);
}

static void lcd310_proc_remove(struct lcd310 *l)
{
	struct proc_dir_entry *root = flcd300_proc_root(l->idx);
	int i;

	if (!root)
		return;
	remove_proc_entry("lcdc_state", root);
	for (i = 0; i < ARRAY_SIZE(iq_name); i++)
		if (l->iq_proc[i])
			remove_proc_entry(iq_name[i], root);
}

static int lcd310_probe(struct platform_device *pdev)
{
	struct lcd310 *l;
	struct resource *res;
	unsigned int i;
	int idx, ret;

	idx = of_device_is_compatible(pdev->dev.of_node, "nvt,lcd300_1") ? 1 : 0;
	l = devm_kzalloc(&pdev->dev, sizeof(*l), GFP_KERNEL);
	if (!l)
		return -ENOMEM;
	l->dev = &pdev->dev;
	l->idx = idx;
	spin_lock_init(&l->lock);
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	l->base = devm_ioremap_resource(&pdev->dev, res);
	if (IS_ERR(l->base))
		return PTR_ERR(l->base);
	l->io.ctx = l;
	l->io.w = l3_mmio_w;
	l->io.r = l3_mmio_r;

	/* the clock driver releases the reset and ungates the block */
	l->clk = clk_get(NULL, LCD310_CLK_NAME(pdev));
	if (IS_ERR(l->clk)) {
		dev_warn(&pdev->dev, "no clock, running on what the loader left\n");
		l->clk = NULL;
	} else if (clk_prepare_enable(l->clk)) {
		dev_warn(&pdev->dev, "clock does not start\n");
		clk_put(l->clk);
		l->clk = NULL;
	}

	l->irq = platform_get_irq(pdev, 0);
	if (l->irq > 0) {
		ret = devm_request_threaded_irq(&pdev->dev, l->irq, lcd310_irq, lcd310_irq_thread,
						0, dev_name(&pdev->dev), l);
		if (ret) {
			dev_warn(&pdev->dev, "IRQ %d: %d, no frame events\n", l->irq, ret);
			l->irq = 0;
		}
	}
	/* a display U-Boot started (the boot logo) stays as it is */
	l->running = !!(readl(l->base + L3_VTC_CTRL) & VTC_EN);
	/* the palette's first eight entries as the vendor's reset leaves them */
	for (i = 0; i < ARRAY_SIZE(l3_palette_default); i++)
		lcd310_set_palette(l, i, l3_palette_default[i]);
	platform_set_drvdata(pdev, l);
	lcd310_proc_init(l);
	mutex_lock(&devs_lock);
	WRITE_ONCE(devs[idx], l);
	mutex_unlock(&devs_lock);
	dev_info(&pdev->dev, "LCD310 #%d, IRQ %d%s\n", idx, l->irq,
		 l->running ? ", output running" : "");
	return 0;
}

static int lcd310_remove(struct platform_device *pdev)
{
	struct lcd310 *l = platform_get_drvdata(pdev);

	mutex_lock(&devs_lock);
	WRITE_ONCE(devs[l->idx], NULL);
	mutex_unlock(&devs_lock);
	lcd310_proc_remove(l);
	/* the interrupt off before devm frees the handler; the picture stays */
	writel(0, l->base + L3_INT_EN);
	writel(0xFF, l->base + L3_INT_CLR);
	if (l->irq > 0)
		devm_free_irq(&pdev->dev, l->irq, l);
	if (l->clk) {
		/* a running output keeps its clock (the boot logo, the console) */
		if (!l->running)
			clk_disable_unprepare(l->clk);
		clk_put(l->clk);
	}
	return 0;
}

static const struct of_device_id lcd310_of_match[] = {
	{ .compatible = "nvt,lcd300" },
	{ .compatible = "nvt,lcd300_1" },
	{ }
};
MODULE_DEVICE_TABLE(of, lcd310_of_match);

static struct platform_driver lcd310_driver = {
	.probe	= lcd310_probe,
	.remove	= lcd310_remove,
	.driver	= {
		.name = "flcd300_drv",
		.of_match_table = lcd310_of_match,
	},
};
module_platform_driver(lcd310_driver);

MODULE_DESCRIPTION("NA51103 LCD310 display controller (open flcd300-drv)");
MODULE_LICENSE("GPL");
