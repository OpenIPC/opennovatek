// SPDX-License-Identifier: GPL-2.0
/*
 * open_flcd300-drv: the LCD310 display controllers of NA51103
 * (lcd3@f0800000 "nvt,lcd300", lcd3@f0810000 "nvt,lcd300_1").
 *
 * Owns the registers: the output mode (timing generator, output scaler,
 * colour conversion), the three planes with their input scalers, the
 * mixer, the write-back (the second output scaler and its DMA), the
 * frame-end interrupt, the colour blocks of planes 0 and 1 (YUV adjust,
 * Y gamma, contrast enhancement, sharpness) and the hardware cursor.
 * Register values come from lcd310_logic.h; this file only applies them,
 * under one spinlock per controller, and sets the update bit so the
 * controller takes a consistent set at the next frame.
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
static int dark_level = 64;
module_param(dark_level, int, 0444);
MODULE_PARM_DESC(dark_level, "0 ~ 255: plane 1's Y offset is 0x100 less it (the vendor's 64)");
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
	unsigned int plane_set;		/* bit n: plane n's registers hold plane[n] in full */
	struct l3_wb wb;
	unsigned int frames, irqs;
	void (*vsync_cb)(void *data);
	void *vsync_data;
	/* the colour blocks of planes 0 and 1 */
	struct l3_iq iq[L3_IQ_PLANES];
	struct proc_dir_entry *iq_proc[7];
	/* the high-priority DDR request levels (lcd310_logic.h) */
	struct l3_ddr_req ddr_req;
	struct proc_dir_entry *ddr_req_proc;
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

/*
 * What the vendor's dev_construct() puts in at the first update besides
 * the planes: the sharpness filter tables and the cursor's colours
 */
static const unsigned int l3_cursor_color_default[15] = {
	0x0a927b, 0x3ee964, 0x48cd6b, 0x36ad74, 0x2afa60, 0xf48080, 0xe48080, 0xd48080,
	0xae8080, 0x728080, 0x448080, 0x1b8080, 0x058080, 0x008080, 0x008080,
};

static void lcd310_write_iq_defaults(struct lcd310 *l)
{
	unsigned int o;
	int i;

	for (o = L3_GSP; o < L3_SHARP_EN; o += 4)
		l3_w(&l->io, o, 0);
	for (i = 0; i < ARRAY_SIZE(l3_gsp_default); i++)
		l3_w(&l->io, l3_gsp_default[i].off, l3_gsp_default[i].val);
	for (i = 0; i < ARRAY_SIZE(l3_cursor_color_default); i++)
		l3_w(&l->io, L3_CURSOR_COLOR(i), l3_cursor_color_default[i]);
}

/* plane n's colour blocks from l->iq[n]; the caller holds the lock, sets L3_UPDATE */
static void lcd310_write_iq(struct lcd310 *l, int n)
{
	const struct l3_iq *q = &l->iq[n];
	const struct l3_plane *p = &l->plane[n];
	unsigned int r[16], idx[5], w, h;
	int i;

	l3_yuvadj_regs(q, r);
	for (i = 0; i < 5; i++)
		l3_w(&l->io, L3_YUVADJ(n) + 4 * i, r[i]);
	l3_gamma_regs(q, idx, r);
	for (i = 0; i < 5; i++)
		l3_w(&l->io, L3_GM_IDX(n) + 4 * i, idx[i]);
	for (i = 0; i < 16; i++)
		l3_w(&l->io, L3_GM_LUT(n) + 4 * i, r[i]);
	l3_set(&l->io, L3_GM_EN, 1u << n, q->gamma_enable ? 1u << n : 0);
	/* contrast enhancement's blocks follow the plane's size */
	w = p->enable && p->w ? p->w : l->desk_w ?: 1920;
	h = p->enable && p->h ? p->h : l->desk_h ?: 1080;
	l3_ce_regs(q, w, h, r);
	for (i = 0; i < 5; i++)
		l3_w(&l->io, L3_CE(n) + 4 * i, r[i]);
	l3_sharp_regs(q, r);
	for (i = 0; i < 6; i++)
		l3_w(&l->io, L3_SHARP(n) + 4 * i, r[i]);
	l3_set(&l->io, L3_SHARP_EN, 1u << n, q->sharp_enable ? 1u << n : 0);
}

int lcd310_get_iq(struct lcd310 *l, int plane, struct l3_iq *q)
{
	unsigned long flags;

	if (!l || plane < 0 || plane >= L3_IQ_PLANES || !q)
		return -EINVAL;
	spin_lock_irqsave(&l->lock, flags);
	*q = l->iq[plane];
	spin_unlock_irqrestore(&l->lock, flags);
	return 0;
}
EXPORT_SYMBOL(lcd310_get_iq);

int lcd310_set_iq(struct lcd310 *l, int plane, const struct l3_iq *q)
{
	unsigned long flags;

	if (!l || plane < 0 || plane >= L3_IQ_PLANES || !q || l3_iq_check(q))
		return -EINVAL;
	spin_lock_irqsave(&l->lock, flags);
	l->iq[plane] = *q;
	if (l->running) {
		lcd310_write_iq(l, plane);
		l3_set(&l->io, L3_CTRL, 0, L3_UPDATE);
	}
	spin_unlock_irqrestore(&l->lock, flags);
	return 0;
}
EXPORT_SYMBOL(lcd310_set_iq);

int lcd310_cursor_pos(struct lcd310 *l, int enable, int x, int y)
{
	unsigned long flags;

	if (!l)
		return -EINVAL;
	spin_lock_irqsave(&l->lock, flags);
	if (enable < 0)
		enable = !!(l3_mmio_r(l, L3_CURSOR) & L3_CURSOR_EN);
	l3_w(&l->io, L3_CURSOR, l3_cursor_pos(enable, x, y));
	spin_unlock_irqrestore(&l->lock, flags);
	return 0;
}
EXPORT_SYMBOL(lcd310_cursor_pos);

int lcd310_cursor_enable(struct lcd310 *l, int enable)
{
	unsigned long flags;

	if (!l)
		return -EINVAL;
	spin_lock_irqsave(&l->lock, flags);
	l3_set(&l->io, L3_CURSOR, L3_CURSOR_EN, enable ? L3_CURSOR_EN : 0);
	spin_unlock_irqrestore(&l->lock, flags);
	return 0;
}
EXPORT_SYMBOL(lcd310_cursor_enable);

int lcd310_cursor_colors(struct lcd310 *l, int first, int n, const unsigned int *ycbcr)
{
	unsigned long flags;
	int i;

	if (!l || first < 0 || n < 0 || first + n > 15)
		return -EINVAL;
	spin_lock_irqsave(&l->lock, flags);
	for (i = 0; i < n; i++)
		l3_w(&l->io, L3_CURSOR_COLOR(first + i), ycbcr[i] & 0xffffff);
	spin_unlock_irqrestore(&l->lock, flags);
	return 0;
}
EXPORT_SYMBOL(lcd310_cursor_colors);

int lcd310_cursor_image(struct lcd310 *l, const unsigned int font[512])
{
	unsigned long flags;
	int i;

	if (!l || !font)
		return -EINVAL;
	spin_lock_irqsave(&l->lock, flags);
	for (i = 0; i < 512; i++)
		l3_w(&l->io, L3_CURSOR_FONT + 4 * i, font[i]);
	spin_unlock_irqrestore(&l->lock, flags);
	return 0;
}
EXPORT_SYMBOL(lcd310_cursor_image);

static int set_plane_locked(struct lcd310 *l, int n, const struct l3_plane *p);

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
	ret = l3_write_mode(&l->io, t, desk_w, desk_h, l->plane);
	if (!ret) {
		l->t = *t;
		l->desk_w = desk_w;
		l->desk_h = desk_h;
		l->running = 1;
		l->plane_set = 0;
		lcd310_write_iq_defaults(l);
		for (n = 0; n < L3_IQ_PLANES; n++)
			lcd310_write_iq(l, n);
		l3_write_ddr_req(&l->io, &l->ddr_req);
		l3_set(&l->io, L3_CTRL, 0, L3_UPDATE);
	}
	spin_unlock_irqrestore(&l->lock, flags);
	if (ret)
		return ret;
	/*
	 * the planes and the write-back again, on the new desktop; each saved
	 * request read and programmed under one hold of the lock, so a plane
	 * the video graph stops meanwhile is either off before it is read or
	 * switched off after it is written, never put back
	 */
	for (n = 0; n < LCD300_PLANES; n++) {
		struct l3_plane p;

		spin_lock_irqsave(&l->lock, flags);
		p = l->plane[n];
		if (p.enable)
			set_plane_locked(l, n, &p);
		spin_unlock_irqrestore(&l->lock, flags);
	}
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
	l->plane_set = 0;
	spin_unlock_irqrestore(&l->lock, flags);
}
EXPORT_SYMBOL(lcd310_stop);

int lcd310_is_running(struct lcd310 *l)
{
	return l && l->running;
}
EXPORT_SYMBOL(lcd310_is_running);

/* a and b show the same window of a buffer of the same kind, perhaps at another address */
static bool same_but_pa(const struct l3_plane *a, const struct l3_plane *b)
{
	return a->enable == b->enable && a->fmt == b->fmt && a->bpp == b->bpp &&
	       a->bg_w == b->bg_w && a->bg_h == b->bg_h && a->x == b->x && a->y == b->y &&
	       a->w == b->w && a->h == b->h && a->dst_x == b->dst_x && a->dst_y == b->dst_y &&
	       a->dst_w == b->dst_w && a->dst_h == b->dst_h && a->alpha0 == b->alpha0 &&
	       a->alpha1 == b->alpha1 && a->global_alpha == b->global_alpha;
}

/*
 * A plane's whole register set, or, when only the buffer moved (a new
 * picture in the same window: every display frame of the video graph),
 * its two addresses, as the vendor's driver writes per frame: the rest
 * (scaler, CSC, colour blocks) stays as last written. Under l->lock: the
 * request, the desktop, the channel and the line-buffer split are one
 * state (the mode change's replay holds it from reading the saved request
 * on, so a plane stopped meanwhile is never put back).
 */
static int set_plane_locked(struct lcd310 *l, int n, const struct l3_plane *p)
{
	struct l3_plane_regs r;
	struct l3_plane q = *p;
	int ret;

	/* a window past the desktop is off (and has no line buffer) */
	q.enable = l3_plane_shown(&q, l->desk_w, l->desk_h);
	ret = l3_plane_regs(&q, &r);
	if (ret)
		return ret;
	if (q.enable && l->running && (l->plane_set & (1u << n)) &&
	    same_but_pa(p, &l->plane[n])) {
		l3_w(&l->io, L3_CH(n) + CH_ADDR0, r.addr0);
		l3_w(&l->io, L3_CH(n) + CH_ADDR1, r.addr1);
		l->plane[n].pa = p->pa;
		l3_set(&l->io, L3_CTRL, 0, L3_UPDATE);
		return 0;
	}
	l3_write_plane(&l->io, n, &q, &r);
	/* the vendor's dark level: plane 1's Y offset lowered */
	if (n == 1 && q.enable)
		l3_set(&l->io, L3_CH_CSC(1) + 0x08, 0xffff, (0x100 - clamp(dark_level, 0, 255)) & 0xffff);
	l->plane[n] = *p;
	l3_write_preload(&l->io, l->plane, l->desk_w, l->desk_h);
	if (n < L3_IQ_PLANES && l->running)
		lcd310_write_iq(l, n);		/* contrast enhancement follows the size */
	if (l->running && q.enable)
		l->plane_set |= 1u << n;
	else
		l->plane_set &= ~(1u << n);
	l3_set(&l->io, L3_CTRL, 0, L3_UPDATE);
	return 0;
}

int lcd310_set_plane(struct lcd310 *l, int n, const struct l3_plane *p)
{
	unsigned long flags;
	int ret;

	if (!l || n < 0 || n >= LCD300_PLANES || !p)
		return -EINVAL;
	spin_lock_irqsave(&l->lock, flags);
	ret = set_plane_locked(l, n, p);
	spin_unlock_irqrestore(&l->lock, flags);
	return ret;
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

/*
 * The vendor's IQ files, its formats: what each plane has, and
 *   brightness  <plane 0~1> <brightness -127~127>
 *   contrast    <plane 0~1> <contrast_ratio 0~255> [contrast_mode 0~2]
 *   hue         <plane 0~1> <state 0/1> <h0> .. <h5>   (-45~45 degrees)
 *   hue_sat     <plane 0~1> <state 0/1> <s0> .. <s5>   (0~255, 128 unchanged)
 *   sharpness   <plane 0~1> <state 0/1> <hpf0_5x5_gain> <hpf1_5x5_gain>
 *   ce          <plane 0~1> <ce_state 0/1> <strength 0~1023>
 *   ygamma      <plane 0~1> <state 0/1> <0: index[16] | 1: points 0..15 | 2: points 16..31>
 * written at once (the vendor queued them for its tasklet). Numbers are
 * separated by blanks or commas: the NBD80N32RA-KL-V3 / NBD80N36RA-KL-V3
 * Apps write their Y gamma curve as "0 1 1 55,99,...,2059" and
 * "0 1 2 2355,...,4095", which the vendor driver takes.
 */
enum { IQ_BRIGHT, IQ_CONTRAST, IQ_HUE, IQ_HUESAT, IQ_SHARP, IQ_CE, IQ_YGAMMA };
static const char *const iq_name[7] = {
	"brightness", "contrast", "hue", "hue_sat", "sharpness", "ce", "ygamma"
};

struct iq_file {
	struct lcd310 *l;
	int which;
};
static struct iq_file iq_files[LCD310_MAX_DEV][7];

static void iq_show_list(struct seq_file *m, const char *what, const unsigned int *v, int n)
{
	int i;

	seq_printf(m, "     %s:", what);
	for (i = 0; i < n; i++)
		seq_printf(m, " %d%s", (int)v[i], i + 1 < n ? "," : "");
	seq_puts(m, "\n");
}

static int iq_show(struct seq_file *m, void *v)
{
	struct iq_file *f = m->private;
	struct l3_iq q[L3_IQ_PLANES];
	int p;

	for (p = 0; p < L3_IQ_PLANES; p++)
		lcd310_get_iq(f->l, p, &q[p]);
	seq_printf(m, "active_idx: %d \n", f->l->idx);
	for (p = 0; p < L3_IQ_PLANES; p++) {
		switch (f->which) {
		case IQ_BRIGHT:
			seq_printf(m, "Plane%d, current brightness value is %d. \n", p,
				   q[p].brightness);
			break;
		case IQ_CONTRAST:
			seq_printf(m, "Plane%d, current ratio is %u, consrast mode is %u. \n", p,
				   q[p].contrast, q[p].contrast_mode);
			break;
		case IQ_HUE:
			seq_printf(m, "Plane%d Hue/Saturation state: %u \n", p, q[p].hue_sat_enable);
			iq_show_list(m, "Hue Rotation 0~6", (const unsigned int *)q[p].hue, 6);
			break;
		case IQ_HUESAT:
			seq_printf(m, "Plane%d Hue/Saturation state: %u \n", p, q[p].hue_sat_enable);
			iq_show_list(m, "Hue_Saturation 0~6", q[p].sat, 6);
			break;
		case IQ_SHARP:
			seq_printf(m, "ch%d sharpness enabled: %d \n", p, q[p].sharp_enable);
			seq_printf(m, "ch%d hpf0_5x5_gain: %u \n", p, q[p].hpf0_gain);
			seq_printf(m, "ch%d hpf1_5x5_gain: %u \n", p, q[p].hpf1_gain);
			break;
		case IQ_CE:
			seq_printf(m, "Plane: %d \n  ce state: %d \n  ce strength: %u \n", p,
				   q[p].ce_enable, q[p].ce_strength);
			break;
		case IQ_YGAMMA:
			seq_printf(m, "Plane: %d \n  y-gamma state: %d \n", p, q[p].gamma_enable);
			iq_show_list(m, "Index Table (split << 8 | index)", q[p].gamma_index, 16);
			iq_show_list(m, "Value Table", q[p].gamma, 32);
			break;
		}
	}
	switch (f->which) {
	case IQ_BRIGHT:
		seq_puts(m, "\necho <plane 0~1> <brightness -127~127> > brightness \n");
		break;
	case IQ_CONTRAST:
		seq_puts(m, "\necho <plane 0~1> <contrast_ratio 0~255> <contrast_mode 0~2> > contrast\n");
		break;
	case IQ_HUE:
		seq_puts(m, "\necho <plane 0~1> <state 0/1> <hue0 .. hue5 -45~45> > hue\n");
		break;
	case IQ_HUESAT:
		seq_puts(m, "Hue staturation: Unit Gain = 128, range (0 ~ 255)/128 (1.992) \n");
		seq_puts(m, "echo <plane 0~1> <state 0/1> <sat0 .. sat5 0~255> > hue_sat\n");
		break;
	case IQ_SHARP:
		seq_puts(m, "\necho <plane 0~1> <state 0/1> <hpf0_5x5_gain> <hpf1_5x5_gain> > sharpness\n");
		break;
	case IQ_CE:
		seq_puts(m, "\necho <plane 0~1> <ce_state 0/1> <strength 0~1023> > ce \n");
		break;
	case IQ_YGAMMA:
		seq_puts(m, "\necho <plane 0~1> <state 0/1> <0: index[16] | 1: value 0~15 | 2: value 16~31> <values> > ygamma\n");
		break;
	}
	return 0;
}

static int iq_open(struct inode *inode, struct file *file)
{
	return single_open(file, iq_show, PDE_DATA(inode));
}

static ssize_t iq_write(struct file *file, const char __user *buf, size_t len, loff_t *pos)
{
	struct iq_file *f = PDE_DATA(file_inode(file));
	int v[20], n = 0, plane, i, ret;
	struct l3_iq q;
	char tmp[256], *s = tmp, *tok;

	if (len >= sizeof(tmp) || copy_from_user(tmp, buf, len))
		return -EINVAL;
	tmp[len] = 0;
	while ((tok = strsep(&s, " \t\n,")) && n < ARRAY_SIZE(v)) {
		if (!*tok)
			continue;
		if (kstrtoint(tok, 0, &v[n++]))
			return -EINVAL;
	}
	if (n < 2)
		return -EINVAL;
	plane = v[0];
	if (lcd310_get_iq(f->l, plane, &q))
		return -EINVAL;
	switch (f->which) {
	case IQ_BRIGHT:
		q.brightness = v[1];
		break;
	case IQ_CONTRAST:
		q.contrast = v[1];
		if (n > 2)
			q.contrast_mode = v[2];
		break;
	case IQ_HUE:
	case IQ_HUESAT:
		if (n < 8)
			return -EINVAL;
		q.hue_sat_enable = !!v[1];
		for (i = 0; i < 6; i++) {
			if (f->which == IQ_HUE)
				q.hue[i] = v[2 + i];
			else
				q.sat[i] = v[2 + i];
		}
		break;
	case IQ_SHARP:
		if (n < 4)
			return -EINVAL;
		q.sharp_enable = !!v[1];
		q.hpf0_gain = v[2];
		q.hpf1_gain = v[3];
		break;
	case IQ_CE:
		if (n < 3)
			return -EINVAL;
		q.ce_enable = !!v[1];
		q.ce_strength = v[2];
		break;
	case IQ_YGAMMA:
		if (n < 3 || v[2] < 0 || v[2] > 2)
			return -EINVAL;
		q.gamma_enable = !!v[1];
		for (i = 0; i < 16 && 3 + i < n; i++) {
			if (v[2] == 0)
				q.gamma_index[i] = v[3 + i];
			else
				q.gamma[(v[2] - 1) * 16 + i] = v[3 + i];
		}
		break;
	}
	ret = lcd310_set_iq(f->l, plane, &q);
	return ret ? ret : len;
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

/*
 * ddr_req, as the vendor's (NA51068 flcd300-pip):
 *   echo <enable 0/1> <plane 0~2> <y_hth> <y_lth> <cbr_hth> <cbr_lth> > ddr_req
 * levels 0..1023 line-buffer entries, each high level at least its low
 * one; the enable is the controller's, for every plane. Trailing numbers
 * left out keep their values. Read: the levels, and the controller's
 * high-priority request counter and its maximum.
 */
static int ddr_req_show(struct seq_file *m, void *v)
{
	struct lcd310 *l = m->private;
	struct l3_ddr_req q;
	unsigned long flags;
	unsigned int cnt, max;
	int i;

	spin_lock_irqsave(&l->lock, flags);
	q = l->ddr_req;
	cnt = l3_mmio_r(l, L3_DDR_REQ_CNT);
	max = l3_mmio_r(l, L3_DDR_REQ_MAX);
	spin_unlock_irqrestore(&l->lock, flags);
	seq_printf(m, "DDR request enable: %d \n", q.enable);
	for (i = 0; i < LCD300_PLANES; i++) {
		seq_printf(m, "  Ch%d Y DDR High Level Threshold:%u \n", i, q.level[i][0]);
		seq_printf(m, "  Ch%d Y DDR Low Level Threshold:%u \n", i, q.level[i][1]);
		seq_printf(m, "  Ch%d Cbr DDR High Level Threshold:%u \n", i, q.level[i][2]);
		seq_printf(m, "  Ch%d Cbr DDR Low Level Threshold:%u \n", i, q.level[i][3]);
	}
	seq_printf(m, "High Priority request counter:%u \n", cnt);
	seq_printf(m, "High Priority request maximum counter:%u \n", max);
	seq_puts(m, "echo <enable 0/1> <plane 0~2> <y_ddr_hth 0~1023> <y_ddr_lth 0~1023> <cbr_ddr_hth 0~1023> <cbr_ddr_lth 0~1023> > ddr_req \n");
	return 0;
}

static int ddr_req_open(struct inode *inode, struct file *file)
{
	return single_open(file, ddr_req_show, PDE_DATA(inode));
}

static ssize_t ddr_req_write(struct file *file, const char __user *buf, size_t len, loff_t *pos)
{
	struct lcd310 *l = PDE_DATA(file_inode(file));
	struct l3_ddr_req q;
	unsigned long flags;
	int v[6], n = 0, i;
	char tmp[96], *s = tmp, *tok;

	if (!len || len >= sizeof(tmp) || copy_from_user(tmp, buf, len))
		return -EINVAL;
	tmp[len] = 0;
	while ((tok = strsep(&s, " \t\n")) && n < ARRAY_SIZE(v)) {
		if (!*tok)
			continue;
		if (kstrtoint(tok, 0, &v[n++]))
			return -EINVAL;
	}
	if (n < 2 || v[0] < 0 || v[0] > 1 || v[1] < 0 || v[1] >= LCD300_PLANES)
		return -EINVAL;
	for (i = 2; i < n; i++)
		if (v[i] < 0)
			return -EINVAL;
	spin_lock_irqsave(&l->lock, flags);
	q = l->ddr_req;
	q.enable = v[0];
	for (i = 2; i < n; i++)
		q.level[v[1]][i - 2] = v[i];
	if (l3_ddr_req_check(&q)) {
		spin_unlock_irqrestore(&l->lock, flags);
		return -EINVAL;
	}
	l->ddr_req = q;
	l3_write_ddr_req(&l->io, &q);
	spin_unlock_irqrestore(&l->lock, flags);
	return len;
}

static const struct proc_ops ddr_req_ops = {
	.proc_open	= ddr_req_open,
	.proc_read	= seq_read,
	.proc_write	= ddr_req_write,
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
	for (i = 0; i < ARRAY_SIZE(iq_name); i++) {
		iq_files[l->idx][i].l = l;
		iq_files[l->idx][i].which = i;
		l->iq_proc[i] = proc_create_data(iq_name[i], 0644, root, &iq_ops,
						 &iq_files[l->idx][i]);
	}
	l->ddr_req_proc = proc_create_data("ddr_req", 0644, root, &ddr_req_ops, l);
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
	if (l->ddr_req_proc)
		remove_proc_entry("ddr_req", root);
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
	for (i = 0; i < L3_IQ_PLANES; i++)
		l3_iq_default(&l->iq[i]);
	l3_ddr_req_default(&l->ddr_req);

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
	/* the DDR request levels now, as the vendor's dev_construct() (a running boot logo too) */
	l3_write_ddr_req(&l->io, &l->ddr_req);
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
