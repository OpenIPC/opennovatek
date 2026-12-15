// SPDX-License-Identifier: GPL-2.0
/*
 * open_flcd300-pip: LCD310 #0 as user space sees it.
 *
 * - /dev/hdal_lcd300_0: the HDAL's module parameters (LCD300_IOC_SET_MP_INIT
 *   hands over the mode and the planes' memory), the pixel clock.
 * - /dev/fb0../dev/fb2 (flcd300_fb.c): the planes, with the LCD300_IOC_*
 *   ioctls.
 * - the em display entity "lcd0vg" (flcd300_vg.c): video frames from the
 *   HDAL's graph on plane 0.
 * - the write-back (flcd300_wb.c): the HD picture into memory once a
 *   frame, for LCD210 to show.
 * - the outputs: the HDMI transmitter and the VGA DAC, through lcd_codec
 *   (open_nvt_hdmi20 registers the HDMI codec) and open_flcd300-common.
 *
 * suspend_state=1 (what the load scripts pass): nothing is touched until
 * the HDAL sets the mode, so U-Boot's boot logo stays up, and, as the
 * vendor's module (its platform driver, and so the framebuffers, only come
 * with lcd300_intf_mp_init()), /dev/fb0..2 appear with SET_MP_INIT and go
 * with SET_MP_UNINIT: libhdal's HD_VIDEOOUT_PARAM_DEV_CONFIG refuses
 * ("already") while /dev/fb0 exists. suspend_state=0: the module starts
 * output_type at desk_res with its own memory for the GUI plane (fb1), a
 * plain framebuffer without the HDAL, registered at load.
 */
#include <linux/dma-mapping.h>
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <kflow_common/em.h>
#include <videoout/vg_lcdinfo.h>
#include "flcd300_pip.h"
#include <nvt_abi.h>
#include <nvt_compat.h>

/*
 * The user ABI in both widths: the sizes the vendor's AArch32 (2.1.27)
 * and AArch64 (2.1.31) flcd300-pip copy, from their handlers.
 */
NVT_ABI_SIZE(struct lcd300_mp, 0xd0, 0x110);
NVT_ABI_OFFSET(struct lcd300_mp, plane[0].buf_paddr, 0x1c, 0x20);
NVT_ABI_OFFSET(struct lcd300_mp, plane[0].rle_buf_paddr, 0x24, 0x30);
NVT_ABI_OFFSET(struct lcd300_mp, plane[1].buf_paddr, 0x58, 0x70);
NVT_ABI_OFFSET(struct lcd300_mp, reserved, 0xbc, 0xf8);
NVT_ABI_SIZE(struct lcd300_fhd_wb, 0x20, 0x28);
NVT_ABI_SIZE(struct lcd300_write_back_xm, 0x34, 0x38);
NVT_ABI_SIZE(struct lcd300_wb_job, 0x2c, 0x30);
NVT_ABI_OFFSET(struct lcd300_wb_job, wb_lx, 0x1c, 0x20);
NVT_ABI_SIZE(struct lcd300_wbaddr_ex, 0x40, 0x60);
NVT_ABI_OFFSET(struct lcd300_wbaddr_ex, piece_buffer_sz, 0x30, 0x48);
NVT_ABI_OFFSET(struct lcd300_wbaddr_ex, share_mem_ba, 0x38, 0x50);
NVT_ABI_OFFSET(struct lcd300_wbaddr_ex, share_mem_sz, 0x3c, 0x58);
NVT_ABI_SIZE(struct lcd300_fb_cursor, 72, 104);
NVT_ABI_OFFSET(struct lcd300_fb_cursor, image.data, 44, 56);
NVT_ABI_OFFSET(struct lcd300_fb_cursor, image.cmap.red, 56, 72);
NVT_ABI_VALUE(LCD300_IOC_SET_MP_INIT, 0x40d06723, 0x41106723);
NVT_ABI_VALUE(LCD300_IOC_GET_MP, 0x80d06725, 0x81106725);
NVT_ABI_VALUE(LCD300_IOC_SET_WRITEBACK, 0x40346716, 0x40386716);
NVT_ABI_VALUE(LCD300_IOC_GET_FHD_WB, 0x8020672a, 0x8028672a);
NVT_ABI_VALUE(LCD300_IOC_SET_FHD_WB, 0x4020672b, 0x4028672b);
NVT_ABI_VALUE(LCD300_IOC_SET_WBADDR_EX, 0x40406732, 0x40606732);
NVT_ABI_VALUE(LCD300_IOC_GET_WBADDR_EX, 0x80406733, 0x80606733);
NVT_ABI_VALUE(LCD300_IOC_WB_52, 0x402c6734, 0x40306734);
NVT_ABI_VALUE(LCD300_IOC_WB_53, 0x402c6735, 0x40306735);
NVT_ABI_VALUE(LCD300_IOC_SET_SCALEOUT, 0x4014673d, 0x4014673d);
NVT_ABI_VALUE(LCD300_IOC_GET_DEVICE_CAPABILITY, 0x94086731, 0x94086731);

int suspend_state = 1;
module_param(suspend_state, int, 0444);
MODULE_PARM_DESC(suspend_state, "0 for go, 1 for hdal configured already.");
static int gui_ddr;
module_param(gui_ddr, int, 0444);
MODULE_PARM_DESC(gui_ddr, "gui ddr_id (one DDR on NA51103: accepted)");
static int desk_res = LCD300_INDIM_1920x1080;
module_param(desk_res, int, 0444);
MODULE_PARM_DESC(desk_res, "desk resolution, enum lcd300_indim (suspend_state=0)");
static int output_type = LCD300_OTYPE_HDMI_1920x1080x60;
module_param(output_type, int, 0444);
MODULE_PARM_DESC(output_type, "output, enum lcd300_otype (suspend_state=0)");
static int gui_bpp = 16;
module_param(gui_bpp, int, 0444);
MODULE_PARM_DESC(gui_bpp, "GUI plane (fb1) bits per pixel, 16 (ARGB1555) or 32 (suspend_state=0)");
static int fb1_pan_display = 1;
module_param(fb1_pan_display, int, 0444);
MODULE_PARM_DESC(fb1_pan_display, "linux fb_pan_display for fb1 only");
static int not_clean_screen;
module_param(not_clean_screen, int, 0444);
MODULE_PARM_DESC(not_clean_screen, "not to clean screen");
static int lcdc_freeze;
module_param(lcdc_freeze, int, 0644);
MODULE_PARM_DESC(lcdc_freeze, "1 for freezing lcdc: plane updates are held");

struct pip pip0;
static struct device *pip_dev;		/* the hdal misc device, for dma_alloc */
static struct proc_dir_entry *pip_proc;

/* ---- the outputs ---- */

static video_out_res_t vout_res(const struct l3_timing *t)
{
	static const struct { unsigned short w, h; video_out_res_t r; } m[] = {
		{ 720, 480, VOUT_RES_720x480 }, { 720, 576, VOUT_RES_720x576 },
		{ 640, 480, VOUT_RES_640x480 }, { 800, 600, VOUT_RES_800x600 },
		{ 1024, 768, VOUT_RES_1024x768 }, { 1280, 720, VOUT_RES_1280x720 },
		{ 1280, 1024, VOUT_RES_1280x1024 }, { 1600, 1200, VOUT_RES_1600x1200 },
		{ 1680, 1050, VOUT_RES_1680x1050 }, { 1920, 1080, VOUT_RES_1920x1080 },
		{ 3840, 2160, VOUT_RES_3840x2160 }, { 2560, 1440, VOUT_RES_2560x1440 },
	};
	int i;

	for (i = 0; i < ARRAY_SIZE(m); i++)
		if (m[i].w == t->w && m[i].h == t->h)
			return m[i].r;
	return 0;
}

static videoout_fps_t vout_fps(unsigned int fps)
{
	switch (fps) {
	case 25: return VOUT_FPS_25;
	case 30: return VOUT_FPS_30;
	case 50: return VOUT_FPS_50;
	default: return VOUT_FPS_60;
	}
}

static void fill_info(videoout_dev_info_t *i, video_out_type_t type, const struct l3_timing *t)
{
	memset(i, 0, sizeof(*i));
	i->video_out_type = type;
	i->video_out_res = vout_res(t);
	i->video_out_source = VOUT_SOURCE_LCD310_0;
	i->video_out_mode = VOUT_MODE_RGB888;
	i->video_out_fps = vout_fps(t->fps);
	i->pixclock = t->pclk_khz * 1000UL;
	i->width = t->w;
	i->height = t->h;
	i->fps = t->fps;
	i->vic = t->vic;
	i->aspect = t->aspect;
}

/* one output through lcd_codec: on (with this timing) or off */
static void pip_codec(codec_setup_t *setup, videoout_dev_info_t *info, int *on, int id,
		      video_out_type_t type, const struct l3_timing *t)
{
	if (id >= 0) {
		fill_info(info, type, t);
		setup->device.output_type = id;
		setup->device.tunnel_data = info;
		*on = !codec_pip_new_device(0, setup, LCDC_300);
	} else if (*on) {
		codec_pip_remove_device(0, setup, LCDC_300);
		*on = 0;
	}
}

/*
 * hand the mode to the encoders behind LCD310 #0: the HDMI transmitter
 * and the VGA DAC show the same picture
 */
static void pip_outputs(struct pip *p, const struct l3_timing *t, enum l3_out out)
{
	int hdmi_id, vga_id;

	l3_codec_ids(t, &hdmi_id, &vga_id);
	/*
	 * The TVE's VGA codec only takes LCD310 as the DAC's source and powers
	 * the DAC (tve100's setting); the timing is LCD310's. The vendor's has
	 * one a size, at 60 Hz: a timing of that size at another refresh
	 * (1920x1080 at 50, 30, 25 Hz; 1280x720 at 50) goes out on it, else
	 * the DAC stayed off at those.
	 */
	if (vga_id < 0 && t->fps != 60) {
		struct l3_timing t60 = *t;
		int unused;

		t60.fps = 60;
		l3_codec_ids(&t60, &unused, &vga_id);
	}
	if (!(p->dispdev & HDMI_LCD300_RGB0) || out == L3_OUT_BT1120)
		hdmi_id = -1;
	/* the DAC is specified to 200 MHz */
	if (!(p->dispdev & VGA_LCD300_RGB0) || !p->vgadac || t->pclk_khz >= 200000 ||
	    out == L3_OUT_BT1120)
		vga_id = -1;
	pip_codec(&p->hdmi_setup, &p->hdmi_info, &p->hdmi_on, hdmi_id, VOUT_TYPE_HDMI, t);
	pip_codec(&p->vga_setup, &p->vga_info, &p->vga_on, vga_id, VOUT_TYPE_VGA, t);
}

/* ---- the mode ---- */

int pip_set_mode(struct pip *p, int indim, int otype)
{
	const struct l3_timing *t;
	unsigned int dw, dh;
	enum l3_out out;
	int n, ret;

	if (!p->lcd)
		return -ENODEV;
	t = l3_otype_timing(otype, &out);
	if (!t)
		return -EINVAL;
	if (!l3_indim_size(indim, &dw, &dh))
		return -EINVAL;
	ret = lcd310_set_mode(p->lcd, t, dw, dh);
	if (ret)
		return ret;
	p->indim = indim;
	p->otype = otype;
	pip_outputs(p, t, out);
	for (n = 0; n < LCD300_PLANES; n++) {
		pip_plane_apply(p, n);
		pip_fb_update(p, n);
	}
	return 0;
}

void pip_stop(struct pip *p)
{
	if (p->hdmi_on)
		codec_pip_remove_device(0, &p->hdmi_setup, LCDC_300);
	p->hdmi_on = 0;
	if (p->vga_on)
		codec_pip_remove_device(0, &p->vga_setup, LCDC_300);
	p->vga_on = 0;
	if (p->lcd && p->otype >= 0)
		lcd310_stop(p->lcd);
	p->otype = -1;
}

/* plane n from its settings; plane 0 is the video entity's while it plays */
int pip_plane_apply(struct pip *p, int n)
{
	struct pip_plane *pl = &p->plane[n];
	struct l3_plane hw;
	unsigned int bpp, dw, dh;
	u64 ext;
	int fmt;

	if (!p->lcd || p->otype < 0 || lcdc_freeze || (n == 0 && p->vg_active))
		return 0;
	memset(&hw, 0, sizeof(hw));
	fmt = l3_infmt(pl->infmt, &bpp);
	if (fmt < 0)
		return fmt;
	l3_indim_size(p->indim, &dw, &dh);
	hw.enable = pl->state && pl->pa && pl->src_w && pl->src_h;
	/* the scanout (from the pan offset on) stays inside the plane's buffer */
	ext = ((u64)pl->yoffset + pl->src_h) * pl->src_w * bpp / 8;
	if (hw.enable && (ext > pl->len || !nvt_pa32_ok(pl->pa, ext))) {
		pr_err_ratelimited("flcd300: plane %d: %ux%u (y offset %u) past its buffer 0x%lx+%u: off\n",
				   n, pl->src_w, pl->src_h, pl->yoffset, pl->pa, pl->len);
		hw.enable = 0;
	}
	hw.fmt = fmt;
	hw.bpp = bpp;
	hw.bg_w = pl->src_w;
	hw.bg_h = pl->src_h;
	hw.w = pl->src_w;
	hw.h = pl->src_h;
	hw.pa = (u32)(pl->pa + pl->yoffset * (pl->src_w * bpp / 8));	/* below 4 GiB: checked */
	hw.dst_x = pl->dst_x;
	hw.dst_y = pl->dst_y;
	hw.dst_w = pl->dst_w ? pl->dst_w : (n == 2 ? pl->src_w : dw);
	hw.dst_h = pl->dst_h ? pl->dst_h : (n == 2 ? pl->src_h : dh);
	if (hw.dst_x + hw.dst_w > dw)
		hw.dst_w = dw - min(hw.dst_x, dw);
	if (hw.dst_y + hw.dst_h > dh)
		hw.dst_h = dh - min(hw.dst_y, dh);
	if (!hw.dst_w || !hw.dst_h)
		hw.enable = 0;
	hw.alpha0 = pl->alpha.alpha0_value;
	hw.alpha1 = pl->alpha.alpha1_value;
	hw.global_alpha = p->blend[n];
	return lcd310_set_plane(p->lcd, n, &hw);
}

/* ---- module parameters from the HDAL ---- */

int pip_mp_init(struct pip *p, const struct lcd300_mp *mp)
{
	unsigned int dw, dh;
	enum l3_out out;
	int n, ret;

	/* the mode first: a refused one leaves the planes (and their memory) alone */
	if (!p->lcd)
		return -ENODEV;
	if (!l3_otype_timing(mp->otype, &out) || !l3_indim_size(mp->indim, &dw, &dh)) {
		pr_err("flcd300: mp_init: indim %d otype %d: %d\n", mp->indim, mp->otype, -EINVAL);
		return -EINVAL;
	}
	for (n = 0; n < LCD300_PLANES; n++) {
		struct pip_plane *pl = &p->plane[n];

		if (pl->own) {
			dma_free_coherent(pip_dev, pl->len, pl->va, pl->pa);
			pl->own = 0;
			pl->va = NULL;
		}
		pl->pa = mp->plane[n].buf_paddr;
		pl->len = mp->plane[n].buf_len;
		pl->src_w = mp->plane[n].src_width ? mp->plane[n].src_width : mp->plane[n].max_w;
		pl->src_h = mp->plane[n].src_height ? mp->plane[n].src_height : mp->plane[n].max_h;
		pl->yoffset = 0;
		if (n && mp->plane[n].max_bpp)
			pl->infmt = mp->plane[n].max_bpp >= 32 ? LCD300_INFMT_ARGB8888
							       : LCD300_INFMT_ARGB1555;
	}
	p->mp = *mp;
	ret = pip_set_mode(p, mp->indim, mp->otype);
	if (ret) {
		pr_err("flcd300: mp_init: indim %d otype %d: %d\n", mp->indim, mp->otype, ret);
		/* the planes changed: the framebuffers follow (no mapping of freed memory) */
		for (n = 0; n < LCD300_PLANES; n++)
			pip_fb_update(p, n);
		return ret;
	}
	p->mp_init_done = 1;
	return 0;
}

void pip_mp_uninit(struct pip *p)
{
	int n;

	pip_wb_off(p);
	pip_stop(p);
	for (n = 0; n < LCD300_PLANES; n++) {
		if (!p->plane[n].own) {
			p->plane[n].pa = 0;
			p->plane[n].len = 0;
		}
		pip_fb_update(p, n);
	}
	p->mp_init_done = 0;
}

/* the modes the HDMI monitor takes, as LCD300 output types */
int pip_get_edid(struct pip *p, struct lcd300_edid *e)
{
	static struct edid_info info;	/* 5 KiB; under p->lock */
	int i, o, n = 0;

	memset(e, 0, sizeof(*e));
	if (pip_get_device_capability(&info))
		return 0;
	for (o = LCD300_OTYPE_HDMI_720x480x60; o < LCD300_OTYPE_MAX && n < LCD300_EDID_TABLE_MAX; o++) {
		enum l3_out out;
		const struct l3_timing *t = l3_otype_timing(o, &out);

		if (!t || out != L3_OUT_HDMI)
			continue;
		for (i = 0; i < MAX_EDID_NU && info.is_valid[i]; i++)
			if (info.w[i] == t->w && info.h[i] == t->h &&
			    info.refresh_rate[i] == t->fps && info.is_progress[i]) {
				e->otype[n++] = o;
				break;
			}
	}
	e->valid_num = n;
	return 0;
}

/* /dev/hdmi20's table, through open_nvt_hdmi20 when it is there */
int pip_get_device_capability(struct edid_info *info)
{
	int (*get)(struct edid_info *info);
	int ret;

	memset(info, 0, sizeof(*info));
	get = symbol_get(nvt_hdmitx_get_edid_info);
	if (!get)
		return -ENODEV;
	ret = get(info);
	symbol_put(nvt_hdmitx_get_edid_info);
	return ret;
}

/* ---- /dev/hdal_lcd300_0 ---- */

/* LCD300_IOC_SET_MP_INIT with the argument copied in */
static long hdal_mp_init(struct pip *p, const struct lcd300_mp *mp)
{
	int ret;

	mutex_lock(&p->lock);
	p->mp_init_done = 0;
	ret = pip_mp_init(p, mp);
	mutex_unlock(&p->lock);
	if (ret)
		return -EFAULT;		/* the vendor's error for any failure */
	suspend_state = 1;
	/* outside p->lock: registering may call set_par */
	ret = pip_fb_init(p);
	if (ret)
		pr_warn("flcd300-pip: framebuffers: %d\n", ret);
	return 0;
}

static long hdal_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct pip *p = &pip0;
	void __user *up = (void __user *)arg;
	struct lcd300_mp *mp;
	int v, ret = 0;

	switch (cmd) {
	case LCD300_IOC_SET_MP_INIT:
		mp = kmalloc(sizeof(*mp), GFP_KERNEL);
		if (!mp)
			return -ENOMEM;
		if (copy_from_user(mp, up, sizeof(*mp))) {
			kfree(mp);
			return -EFAULT;
		}
		ret = hdal_mp_init(p, mp);
		kfree(mp);
		return ret;
	case LCD300_IOC_SET_MP_UNINIT:
		mutex_lock(&p->lock);
		pip_mp_uninit(p);
		mutex_unlock(&p->lock);
		pip_fb_exit(p);
		suspend_state = 0;
		return 0;
	case LCD300_IOC_GET_MP:
		return copy_to_user(up, &p->mp, sizeof(p->mp)) ? -EFAULT : 0;
	case LCD300_IOC_GET_MP_INIT_DONE:
		return put_user(p->mp_init_done, (int __user *)up);
	case LCD300_IOC_SET_CLK:
		if (get_user(v, (int __user *)up))
			return -EFAULT;
		v = platform_chg_clk(0, v);
		return put_user(v, (int __user *)up);
	case LCD300_IOC_GET_CLK:
		return put_user(platform_get_clk(0), (int __user *)up);
	default:
		return 0;	/* the vendor ignores unknown commands */
	}
}

#if NVT_HAVE_COMPAT
/*
 * A 32-bit caller: struct lcd300_mp is 208 bytes there (32-bit buffer
 * addresses), converted both ways; the other commands take ints.
 */
NVT_COMPAT_SIZE(struct lcd300_mp32, 0xd0);
NVT_COMPAT_OFFSET(struct lcd300_mp32, plane[1].buf_paddr, 0x58);
NVT_COMPAT_OFFSET(struct lcd300_mp32, reserved, 0xbc);

static void mp_from32(struct lcd300_mp *m, const struct lcd300_mp32 *c)
{
	int i, j;

	memset(m, 0, sizeof(*m));
	m->indim = c->indim;
	m->otype = c->otype;
	for (i = 0; i < LCD300_PLANES; i++) {
		m->plane[i].max_w = c->plane[i].max_w;
		m->plane[i].max_h = c->plane[i].max_h;
		m->plane[i].max_bpp = c->plane[i].max_bpp;
		m->plane[i].gui_rld_enable = c->plane[i].gui_rld_enable;
		m->plane[i].gui_pan_display = c->plane[i].gui_pan_display;
		m->plane[i].buf_paddr = c->plane[i].buf_paddr;
		m->plane[i].buf_len = c->plane[i].buf_len;
		m->plane[i].rle_buf_paddr = c->plane[i].rle_buf_paddr;
		m->plane[i].rle_buf_len = c->plane[i].rle_buf_len;
		m->plane[i].rle_buf_ratio = c->plane[i].rle_buf_ratio;
		m->plane[i].src_width = c->plane[i].src_width;
		m->plane[i].src_height = c->plane[i].src_height;
		for (j = 0; j < 3; j++)
			m->plane[i].reserved[j] = c->plane[i].reserved[j];
	}
	for (j = 0; j < 5; j++)
		m->reserved[j] = c->reserved[j];
}

static void mp_to32(struct lcd300_mp32 *c, const struct lcd300_mp *m)
{
	int i, j;

	memset(c, 0, sizeof(*c));
	c->indim = m->indim;
	c->otype = m->otype;
	for (i = 0; i < LCD300_PLANES; i++) {
		c->plane[i].max_w = m->plane[i].max_w;
		c->plane[i].max_h = m->plane[i].max_h;
		c->plane[i].max_bpp = m->plane[i].max_bpp;
		c->plane[i].gui_rld_enable = m->plane[i].gui_rld_enable;
		c->plane[i].gui_pan_display = m->plane[i].gui_pan_display;
		c->plane[i].buf_paddr = m->plane[i].buf_paddr;	/* a 32-bit caller's own */
		c->plane[i].buf_len = m->plane[i].buf_len;
		c->plane[i].rle_buf_paddr = m->plane[i].rle_buf_paddr;
		c->plane[i].rle_buf_len = m->plane[i].rle_buf_len;
		c->plane[i].rle_buf_ratio = m->plane[i].rle_buf_ratio;
		c->plane[i].src_width = m->plane[i].src_width;
		c->plane[i].src_height = m->plane[i].src_height;
		for (j = 0; j < 3; j++)
			c->plane[i].reserved[j] = m->plane[i].reserved[j];
	}
	for (j = 0; j < 5; j++)
		c->reserved[j] = m->reserved[j];
}

static long hdal_compat_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct pip *p = &pip0;
	void __user *up = compat_ptr(arg);
	struct lcd300_mp32 *c;
	struct lcd300_mp *mp;
	long ret;

	switch (cmd) {
	case LCD300_IOC_SET_MP_INIT32:
	case LCD300_IOC_GET_MP32:
		c = kmalloc(sizeof(*c), GFP_KERNEL);
		mp = kmalloc(sizeof(*mp), GFP_KERNEL);
		if (!c || !mp) {
			ret = -ENOMEM;
		} else if (cmd == LCD300_IOC_GET_MP32) {
			mutex_lock(&p->lock);
			mp_to32(c, &p->mp);
			mutex_unlock(&p->lock);
			ret = copy_to_user(up, c, sizeof(*c)) ? -EFAULT : 0;
		} else if (copy_from_user(c, up, sizeof(*c))) {
			ret = -EFAULT;
		} else {
			mp_from32(mp, c);
			ret = hdal_mp_init(p, mp);
		}
		kfree(mp);
		kfree(c);
		return ret;
	}
	/* UNINIT, INIT_DONE, the clock: ints */
	return hdal_ioctl(file, cmd, (unsigned long)up);
}
#endif

static const struct file_operations hdal_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= hdal_ioctl,
	NVT_COMPAT_IOCTL(hdal_compat_ioctl)
};

static struct miscdevice hdal_misc = {
	.minor	= MISC_DYNAMIC_MINOR,
	.name	= "hdal_lcd300_0",
	.fops	= &hdal_fops,
};

/* ---- /proc/flcd300/pip ---- */

static int pip_proc_show(struct seq_file *m, void *v)
{
	struct pip *p = &pip0;
	int n;

	mutex_lock(&p->lock);
	seq_printf(m, "indim %d otype %d dispdev 0x%x hdmi %d vga %d mp_init_done %d suspend_state %d\n",
		   p->indim, p->otype, p->dispdev, p->hdmi_on, p->vga_on, p->mp_init_done,
		   suspend_state);
	for (n = 0; n < LCD300_PLANES; n++) {
		const struct pip_plane *pl = &p->plane[n];

		seq_printf(m, "fb%d: state %d infmt %d %ux%u mem 0x%08lx+0x%x%s layer %d blend %d\n",
			   n, pl->state, pl->infmt, pl->src_w, pl->src_h, pl->pa, pl->len,
			   pl->own ? " (own)" : "", p->layer[n], p->blend[n]);
	}
	pip_wb_proc(p, m);
	mutex_unlock(&p->lock);
	pip_vg_proc(m);
	return 0;
}

static int pip_proc_open(struct inode *inode, struct file *file)
{
	return single_open(file, pip_proc_show, NULL);
}

static const struct proc_ops pip_proc_ops = {
	.proc_open	= pip_proc_open,
	.proc_read	= seq_read,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

/*
 * The line of /proc/flcd300_cmn/vg_info (open_vpd's lcd_info[]), as the
 * vendor's lcdvg_summary_callback(): once the HDAL set the mode (or the
 * module started its own).
 */
static int pip_lcdinfo(int idx, struct vg_lcdinfo *i)
{
	struct pip *p = &pip0;
	const struct l3_timing *t = NULL;
	unsigned int w, h;
	int ret = -ENODEV;

	if (idx)
		return -ENODEV;
	mutex_lock(&p->lock);
	if ((p->mp_init_done || p->plane[1].own) && p->otype >= 0)
		t = l3_otype_timing(p->otype, NULL);
	if (t && l3_indim_size(p->indim, &w, &h)) {
		i->lcd_id = 0;
		i->type = TYPE_DISPLAY0;
		i->fps = t->fps;
		i->fb0_w = p->plane[0].dst_w ? : w;
		i->fb0_h = p->plane[0].dst_h ? : h;
		i->desk_id = p->indim;
		snprintf(i->desk_name, sizeof(i->desk_name), "%ux%u", w, h);
		i->desk_w = w;
		i->desk_h = h;
		i->out_id = p->otype;
		snprintf(i->out_name, sizeof(i->out_name), "%ux%u@%u", t->w, t->h, t->fps);
		i->out_w = t->w;
		i->out_h = t->h;
		i->fb_addr = p->plane[0].pa;
		i->lcd_fmt = p->plane[0].infmt;
		ret = 0;
	}
	mutex_unlock(&p->lock);
	return ret;
}

/* suspend_state=0: start without the HDAL, with our own GUI memory */
static int pip_go(struct pip *p)
{
	struct pip_plane *pl = &p->plane[1];
	unsigned int w, h;
	dma_addr_t pa;

	if (!l3_indim_size(desk_res, &w, &h) || !l3_otype_timing(output_type, NULL)) {
		pr_err("flcd300: desk_res %d / output_type %d unknown\n", desk_res, output_type);
		return -EINVAL;
	}
	pl->infmt = gui_bpp == 32 ? LCD300_INFMT_ARGB8888 : LCD300_INFMT_ARGB1555;
	pl->src_w = w;
	pl->src_h = h;
	/* two screens for panning if there is room, else one */
	pl->len = PAGE_ALIGN(w * h * (gui_bpp == 32 ? 4 : 2) * (fb1_pan_display ? 2 : 1));
	pl->va = dma_alloc_coherent(pip_dev, pl->len, &pa, GFP_KERNEL | __GFP_NOWARN);
	if (!pl->va && fb1_pan_display) {
		pl->len = PAGE_ALIGN(w * h * (gui_bpp == 32 ? 4 : 2));
		pl->va = dma_alloc_coherent(pip_dev, pl->len, &pa, GFP_KERNEL | __GFP_NOWARN);
	}
	if (!pl->va) {
		pr_err("flcd300: no %u contiguous bytes for the GUI plane (CMA?)\n", pl->len);
		pl->len = 0;
		return -ENOMEM;
	}
	pl->pa = pa;
	pl->own = 1;
	if (!not_clean_screen)
		memset(pl->va, 0, pl->len);
	return pip_set_mode(p, desk_res, output_type);
}

static int __init pip_init(void)
{
	struct pip *p = &pip0;
	int n, ret;

	mutex_init(&p->lock);
	pip_wb_init(p);
	p->lcd = lcd310_get(0);
	if (!p->lcd)
		pr_warn("flcd300-pip: no LCD310 #0 (open_flcd300-drv bound to nothing)\n");
	p->indim = -1;
	p->otype = -1;
	p->dispdev = HDMI_LCD300_RGB0 | VGA_LCD300_RGB0;
	p->vgadac = 1;
	for (n = 0; n < LCD300_PLANES; n++) {
		p->layer[n] = n;
		p->blend[n] = 255;
		p->plane[n].state = n != 2;	/* video and GUI on, cursor off */
		p->plane[n].infmt = n ? LCD300_INFMT_ARGB1555 : LCD300_INFMT_YUV420;
		p->plane[n].alpha.alpha0_value = 0;
		p->plane[n].alpha.alpha1_value = 255;
	}
	if (p->lcd) {
		lcd310_set_mixer(p->lcd, p->layer);
	}

	ret = misc_register(&hdal_misc);
	if (ret)
		return ret;
	pip_dev = hdal_misc.this_device;
	pip_dev->coherent_dma_mask = DMA_BIT_MASK(32);
	pip_dev->dma_mask = &pip_dev->coherent_dma_mask;

	if (!suspend_state) {
		ret = pip_fb_init(p);
		if (ret)
			goto err_misc;
	}
	ret = pip_vg_init(p);
	if (ret)
		goto err_fb;
	if (flcd300_proc_root(0))
		pip_proc = proc_create("pip", 0444, flcd300_proc_root(0), &pip_proc_ops);
	flcd300_register_lcdinfo(0, pip_lcdinfo);

	if (!suspend_state && p->lcd) {
		mutex_lock(&p->lock);
		ret = pip_go(p);
		mutex_unlock(&p->lock);
		if (ret)
			pr_warn("flcd300-pip: start without HDAL failed: %d\n", ret);
	}
	pr_info("flcd300-pip: LCD310 #0 %s, suspend_state %d\n",
		p->lcd ? "ready" : "missing", suspend_state);
	return 0;

err_fb:
	pip_fb_exit(p);
err_misc:
	misc_deregister(&hdal_misc);
	return ret;
}

static void __exit pip_exit(void)
{
	struct pip *p = &pip0;
	int n;

	flcd300_register_lcdinfo(0, NULL);
	proc_remove(pip_proc);
	pip_vg_exit(p);
	mutex_lock(&p->lock);
	pip_wb_off(p);
	if (p->hdmi_on)
		codec_pip_remove_device(0, &p->hdmi_setup, LCDC_300);
	if (p->vga_on)
		codec_pip_remove_device(0, &p->vga_setup, LCDC_300);
	p->hdmi_on = p->vga_on = 0;
	/* the picture stays (its memory is the HDAL's) unless it was ours */
	if (p->lcd && p->plane[1].own)
		pip_stop(p);
	mutex_unlock(&p->lock);
	pip_fb_exit(p);
	for (n = 0; n < LCD300_PLANES; n++)
		if (p->plane[n].own)
			dma_free_coherent(pip_dev, p->plane[n].len, p->plane[n].va, p->plane[n].pa);
	misc_deregister(&hdal_misc);
}

module_init(pip_init);
module_exit(pip_exit);
MODULE_DESCRIPTION("NA51103 LCD310 HDAL interface, framebuffers, display entity (open flcd300-pip)");
MODULE_LICENSE("GPL");
