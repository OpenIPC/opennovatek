// SPDX-License-Identifier: GPL-2.0
/*
 * open_flcd300-pip: /dev/fb0../dev/fb2, the three planes of LCD310 #0, and
 * the LCD300_IOC_* ioctls on them. The memory is the HDAL's (handed over by
 * LCD300_IOC_SET_MP_INIT) or, with suspend_state=0, the module's own.
 *
 * Needs CONFIG_FB in the kernel; without it there are no /dev/fbN and the
 * planes are still driven through /dev/hdal_lcd300_0 and the em entity.
 */
#include <linux/fb.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <nvt_compat.h>
#include "flcd300_pip.h"

/* ---- the ioctls (used without CONFIG_FB too: nothing calls them then) ---- */

static int bits_infmt(int infmt)
{
	unsigned int bpp = 0;

	return l3_infmt(infmt, &bpp) < 0 ? 0 : bpp;
}

/*
 * LCD300_IOC_SET_IOCURSOR: the hardware cursor, as the vendor's dev_ioctl()
 * cursor case (NA51103 FUN_00011190, NA51068 FUN_0001ce10): FB_CUR_SETPOS
 * places it (the image's top left, no hot spot; NA51068 scales the place
 * by the output scaler's ratio), FB_CUR_SETCMAP sets up to 15 colours
 * from the map's start, FB_CUR_SETIMAGE / SETSHAPE load a 64x64 4-bit
 * image and its mask; enable shows or hides it each time.
 */
#define FB_CUR_SETIMAGE_	0x01
#define FB_CUR_SETPOS_		0x02
#define FB_CUR_SETCMAP_		0x08
#define FB_CUR_SETSHAPE_	0x10

/* c: copied in (the pointers in it are the caller's) */
static int pip_hw_cursor(struct pip *p, const struct lcd300_fb_cursor *cp)
{
	const struct lcd300_fb_cursor c = *cp;
	unsigned int col[15];
	struct lcd310 *l = p->lcd;
	int ret = 0, i;

	if (!l)
		return -ENODEV;
	if (c.set & FB_CUR_SETCMAP_) {
		unsigned int n = min(c.image.cmap.len, 15u);
		u16 r, g, b;

		for (i = 0; i < n; i++) {
			if (get_user(r, (u16 __user *)c.image.cmap.red + i) ||
			    get_user(g, (u16 __user *)c.image.cmap.green + i) ||
			    get_user(b, (u16 __user *)c.image.cmap.blue + i))
				return -EFAULT;
			col[i] = l3_cursor_color(r, g, b);
		}
		ret = lcd310_cursor_colors(l, 0, n, col);
	}
	if (!ret && (c.set & (FB_CUR_SETIMAGE_ | FB_CUR_SETSHAPE_))) {
		unsigned char *img, *mask;
		unsigned int *font;

		if (c.image.width != L3_CURSOR_SIZE || c.image.height != L3_CURSOR_SIZE ||
		    c.image.depth != 4) {
			pr_err("Hardware cursor only supports width:%d, height:%d, depth:%d!\n",
			       L3_CURSOR_SIZE, L3_CURSOR_SIZE, 4);
			return -EINVAL;
		}
		img = kmalloc(3 * 2048, GFP_KERNEL);
		if (!img)
			return -ENOMEM;
		mask = img + 2048;
		font = (unsigned int *)(img + 4096);
		if (copy_from_user(img, (void __user *)c.image.data, 2048) ||
		    (c.mask && copy_from_user(mask, (void __user *)c.mask, 2048)))
			ret = -EFAULT;
		if (!ret) {
			l3_cursor_font(img, c.mask ? mask : NULL, font);
			ret = lcd310_cursor_image(l, font);
		}
		kfree(img);
	}
	if (!ret && (c.set & FB_CUR_SETPOS_)) {
		int x = c.image.dx, y = c.image.dy;
#ifdef CHIP_NA51068
		struct lcd300_sysinfo info;

		lcd310_get_info(l, &info);
		if (info.idim_xres && info.idim_yres) {
			x = x * (int)info.odim_xres / (int)info.idim_xres;
			y = y * (int)info.odim_yres / (int)info.idim_yres;
		}
#endif
		ret = lcd310_cursor_pos(l, c.enable, x, y);
	}
	if (!ret)
		ret = lcd310_cursor_enable(l, c.enable);
	return ret;
}

/* the HDAL's IQ (plane 0, as the vendor's pip_set_iq()) to and from l3_iq */
static void iq_from_hdal(struct l3_iq *q, const struct lcd300_iq *iq)
{
	int i;

	q->brightness = iq->brightness;
	q->ce_enable = !!iq->ce.state;
	q->ce_strength = iq->ce.strength;
	q->sharp_enable = !!iq->sharpness.state;
	q->hpf0_gain = iq->sharpness.hpf0_5x5_gain;
	q->hpf1_gain = iq->sharpness.hpf1_5x5_gain;
	q->contrast = iq->contrast.contrast;
	q->contrast_mode = iq->contrast.contrast_mode;
	q->hue_sat_enable = !!iq->hue_sat.hue_sat_enable;
	for (i = 0; i < 6; i++) {
		q->sat[i] = iq->hue_sat.saturation[i];
		q->hue[i] = iq->hue_sat.hue[i];
	}
}

static void iq_to_hdal(struct lcd300_iq *iq, const struct l3_iq *q)
{
	int i;

	memset(iq, 0, sizeof(*iq));
	iq->brightness = q->brightness;
	iq->ce.state = q->ce_enable;
	iq->ce.strength = q->ce_strength;
	iq->sharpness.state = q->sharp_enable;
	iq->sharpness.hpf0_5x5_gain = q->hpf0_gain;
	iq->sharpness.hpf1_5x5_gain = q->hpf1_gain;
	iq->contrast.contrast = q->contrast;
	iq->contrast.contrast_mode = q->contrast_mode;
	iq->hue_sat.hue_sat_enable = q->hue_sat_enable;
	for (i = 0; i < 6; i++) {
		iq->hue_sat.saturation[i] = q->sat[i];
		iq->hue_sat.hue[i] = q->hue[i];
	}
}

/* an ioctl's argument, copied in (and out) */
union pip_ioc_arg {
		struct lcd300_edid edid;
		struct lcd300_indim_otype io;
		struct lcd300_ckey ckey;
		struct lcd300_alpha_argb1555 alpha;
		struct lcd300_plane_state ps;
		struct lcd300_layer_mapping lm;
		struct lcd300_blending bl;
		struct lcd300_palette pal;
		struct lcd300_sysinfo info;
		struct lcd300_chan_scale cs;
		struct lcd300_iq iq;
		struct lcd300_hue_sat hs;
		struct lcd300_ygamma yg;
		struct lcd300_fhd_wb wb;
		struct lcd300_write_back_xm wbxm;
		struct lcd300_write_back wb16;
		struct lcd300_wbaddr_ex wbx;
		struct lcd300_wb_job job;
		struct lcd300_scaleout so;
		struct lcd300_fb_cursor cur;
		int wb56[4];
		unsigned long ul;
		unsigned int u;
		int i;
};

/*
 * The commands' native core: a holds the copied-in argument and gets what
 * is copied out; up is the caller's pointer (for the commands that copy
 * more themselves). The compat layer converts around it.
 */
static long pip_ioctl_core(struct pip *p, int n, unsigned int cmd, union pip_ioc_arg *ap,
			   void __user *up)
{
	struct pip_plane *pl = &p->plane[n];
	struct edid_info *cap;
	struct l3_iq q;
	long ret = 0;
	int i;

	mutex_lock(&p->lock);
	switch (cmd) {
	case LCD300_IOC_GET_EDID:
		pip_get_edid(p, &ap->edid);
		break;
	case LCD300_IOC_SET_EDID:
		break;			/* the vendor's table override: not kept */
	case LCD300_IOC_GET_FBPADDR:
		ap->ul = pl->pa;		/* copied out by the callers */
		break;
	case LCD300_IOC_GET_INDIM_OTYPE:
		ap->io.indim = p->indim;
		ap->io.otype = p->otype;
		break;
	case LCD300_IOC_SET_INDIM_OTYPE:
		ret = pip_set_mode(p, ap->io.indim, ap->io.otype);
		break;
	case LCD300_IOC_SET_IOCURSOR:
		ret = pip_hw_cursor(p, &ap->cur);	/* copied in by the callers */
		break;
	case LCD300_IOC_RLE_FORCE_REFRESH:
	case LCD300_IOC_RLE_SET_INTVAL:
		break;			/* no RLE compression: the GUI is read as is */
	case LCD300_IOC_RLE_GET_INTVAL:
		ap->u = 0;
		break;
	case LCD300_IOC_SET_COLOR_KEY:
		if (ap->ckey.fb_idx < 0 || ap->ckey.fb_idx >= LCD300_PLANES) {
			ret = -EINVAL;
			break;
		}
		p->plane[ap->ckey.fb_idx].ckey = ap->ckey;
		if (p->lcd)
			ret = lcd310_set_ckey(p->lcd, ap->ckey.fb_idx, ap->ckey.enable, ap->ckey.ckey_r,
					      ap->ckey.ckey_g, ap->ckey.ckey_b);
		break;
	case LCD300_IOC_GET_INFMT:
		ap->u = pl->infmt;
		break;
	case LCD300_IOC_SET_INFMT:
		if (!bits_infmt(ap->u)) {
			ret = -EINVAL;
			break;
		}
		pl->infmt = ap->u;
		ret = pip_plane_apply(p, n);
		pip_fb_update(p, n);
		break;
	case LCD300_IOC_GET_ALPHA_ARGB1555:
		ap->alpha = pl->alpha;
		break;
	case LCD300_IOC_SET_ALPHA_ARGB1555:
		pl->alpha = ap->alpha;
		ret = pip_plane_apply(p, n);
		break;
	case LCD300_IOC_GET_PLANE_STATE:
		for (i = 0; i < LCD300_PLANES; i++)
			ap->ps.plane_state[i] = p->plane[i].state;
		break;
	case LCD300_IOC_SET_PLANE_STATE:
		for (i = 0; i < LCD300_PLANES; i++) {
			p->plane[i].state = !!ap->ps.plane_state[i];
			pip_plane_apply(p, i);
		}
		break;
	case LCD300_IOC_GET_LAYER_MAPPING:
		memcpy(ap->lm.layerid, p->layer, sizeof(p->layer));
		break;
	case LCD300_IOC_SET_LAYER_MAPPING:
		ret = p->lcd ? lcd310_set_mixer(p->lcd, ap->lm.layerid) : -ENODEV;
		if (!ret)
			memcpy(p->layer, ap->lm.layerid, sizeof(p->layer));
		break;
	case LCD300_IOC_GET_BLENDING:
		memcpy(ap->bl.blend, p->blend, sizeof(p->blend));
		break;
	case LCD300_IOC_SET_BLENDING:
		for (i = 0; i < LCD300_PLANES; i++)
			p->blend[i] = clamp(ap->bl.blend[i], 0, 255);
		ret = p->lcd ? lcd310_set_blend(p->lcd, p->blend) : -ENODEV;
		break;
	case LCD300_IOC_SET_PALETTE:	/* shared by the planes in 1/2/4/8-bit formats */
		ret = p->lcd ? lcd310_set_palette(p->lcd, ap->pal.index, ap->pal.rgb565) : -ENODEV;
		break;
	case LCD300_IOC_GET_INFO:
		lcd310_get_info(p->lcd, &ap->info);
		break;
	case LCD300_IOC_SET_DISPDEV:
		p->dispdev = ap->u;
		if (p->otype >= 0)
			ret = pip_set_mode(p, p->indim, p->otype);
		break;
	case LCD300_IOC_GET_CHSCALE:
		i = ap->cs.plane_idx;
		if (i < 0 || i >= LCD300_PLANES) {
			ret = -EINVAL;
			break;
		}
		ap->cs.src_width = p->plane[i].src_w;
		ap->cs.src_height = p->plane[i].src_h;
		ap->cs.dst_width = p->plane[i].dst_w;
		ap->cs.dst_height = p->plane[i].dst_h;
		if (!ap->cs.dst_width || !ap->cs.dst_height) {
			/*
			 * no SET_CHSCALE: the size pip_plane_apply() shows it at
			 * (the desk; the cursor plane its own), not 0x0 (the
			 * vendor's says the plane's size)
			 */
			unsigned int dw = 0, dh = 0;

			if (i == 2 || !l3_indim_size(p->indim, &dw, &dh) || !dw || !dh) {
				dw = p->plane[i].src_w;
				dh = p->plane[i].src_h;
			}
			ap->cs.dst_width = p->plane[i].dst_w ? p->plane[i].dst_w : dw;
			ap->cs.dst_height = p->plane[i].dst_h ? p->plane[i].dst_h : dh;
		}
		ap->cs.desk_x = p->plane[i].dst_x;
		ap->cs.desk_y = p->plane[i].dst_y;
		break;
	case LCD300_IOC_SET_CHSCALE:
		i = ap->cs.plane_idx;
		if (i < 0 || i >= LCD300_PLANES) {
			ret = -EINVAL;
			break;
		}
		p->plane[i].src_w = ap->cs.src_width;
		p->plane[i].src_h = ap->cs.src_height;
		p->plane[i].dst_w = ap->cs.dst_width;
		p->plane[i].dst_h = ap->cs.dst_height;
		p->plane[i].dst_x = ap->cs.desk_x;
		p->plane[i].dst_y = ap->cs.desk_y;
		ret = pip_plane_apply(p, i);
		pip_fb_update(p, i);
		break;
	case LCD300_IOC_GET_IQ:
		ret = lcd310_get_iq(p->lcd, 0, &q);
		iq_to_hdal(&ap->iq, &q);
		break;
	case LCD300_IOC_SET_IQ:
		ret = lcd310_get_iq(p->lcd, 0, &q);
		if (!ret) {
			iq_from_hdal(&q, &ap->iq);
			ret = lcd310_set_iq(p->lcd, 0, &q);
		}
		break;
	case LCD300_IOC_GET_HUESAT:
		ret = lcd310_get_iq(p->lcd, 0, &q);
		ap->hs.hue_sat_enable = q.hue_sat_enable;
		for (i = 0; i < 6; i++)
			ap->hs.hue_sat[i] = q.sat[i];
		break;
	case LCD300_IOC_SET_HUESAT:
		ret = lcd310_get_iq(p->lcd, 0, &q);
		if (!ret) {
			q.hue_sat_enable = !!ap->hs.hue_sat_enable;
			for (i = 0; i < 6; i++)
				q.sat[i] = ap->hs.hue_sat[i];
			ret = lcd310_set_iq(p->lcd, 0, &q);
		}
		break;
	case LCD300_IOC_GET_YGAMMA:
		ret = lcd310_get_iq(p->lcd, 0, &q);
		ap->yg.gamma_state = q.gamma_enable;
		memcpy(ap->yg.index, q.gamma_index, sizeof(ap->yg.index));
		memcpy(ap->yg.y_gm, q.gamma, sizeof(ap->yg.y_gm));
		break;
	case LCD300_IOC_SET_YGAMMA:
		ret = lcd310_get_iq(p->lcd, 0, &q);
		if (!ret) {
			q.gamma_enable = !!ap->yg.gamma_state;
			memcpy(q.gamma_index, ap->yg.index, sizeof(q.gamma_index));
			memcpy(q.gamma, ap->yg.y_gm, sizeof(q.gamma));
			ret = lcd310_set_iq(p->lcd, 0, &q);
		}
		break;
	case LCD300_IOC_SET_VGADAC_STATE:
		p->vgadac = !!ap->i;
		if (p->otype >= 0)
			ret = pip_set_mode(p, p->indim, p->otype);
		break;
	case LCD300_IOC_GET_DEVICE_CAPABILITY:
		mutex_unlock(&p->lock);
		cap = kmalloc(sizeof(*cap), GFP_KERNEL);
		if (!cap)
			return -ENOMEM;
		pip_get_device_capability(cap);
		ret = copy_to_user(up, cap, sizeof(*cap)) ? -EFAULT : 0;
		kfree(cap);
		return ret;
	case LCD300_IOC_GET_FHD_WB:
	case LCD300_IOC_SET_FHD_WB:
	case LCD300_IOC_SET_WRITEBACK:
	case LCD300_IOC_SET_WRITEBACK16:
	case LCD300_IOC_SET_WBADDR_EX:
	case LCD300_IOC_GET_WBADDR_EX:
	case LCD300_IOC_WB_52:
		ret = pip_wb_ioctl(p, cmd, ap);	/* flcd300_wb.c */
		break;
	case LCD300_IOC_SET_SCALEOUT:
		/* accepted for this LCD, not applied: the output scaler shows the whole desktop */
		if (ap->so.lcd_idx == 0)
			p->scaleout = ap->so;
		break;
	case LCD300_IOC_WB_56:
		ret = pip_wb_ioctl(p, cmd, ap);	/* copied out by the callers */
		break;
	default:
		ret = -ENOTTY;
	}
	mutex_unlock(&p->lock);
	return ret;
}

long pip_ioctl(struct pip *p, int n, unsigned int cmd, unsigned long arg)
{
	void __user *up = (void __user *)arg;
	union pip_ioc_arg a;
	long ret;

	if (_IOC_TYPE(cmd) != LCD300_IOC_MAGIC)
		return -ENOTTY;
	switch (cmd) {
	case LCD300_IOC_WB_53:
		/* a finished write-back job, out through an _IOW number (the vendor's) */
		ret = pip_wb_job_get(p, &a.job);
		if (!ret && copy_to_user(up, &a.job, sizeof(a.job)))
			ret = -EFAULT;
		return ret;
	case LCD300_IOC_SET_IOCURSOR:
		/* the argument: a struct fb_cursor, despite the command's int size */
		if (copy_from_user(&a.cur, up, sizeof(a.cur)))
			return -EFAULT;
		return pip_ioctl_core(p, n, cmd, &a, up);
	}
	/* SET_ALPHA_ARGB1555 is an _IOR number that brings its argument (the vendor's) */
	if (((_IOC_DIR(cmd) & _IOC_WRITE) || cmd == LCD300_IOC_SET_ALPHA_ARGB1555) &&
	    _IOC_SIZE(cmd) <= sizeof(a) && copy_from_user(&a, up, _IOC_SIZE(cmd)))
		return -EFAULT;
	ret = pip_ioctl_core(p, n, cmd, &a, up);
	if (ret)
		return ret;
	switch (cmd) {
	case LCD300_IOC_GET_FBPADDR:
		/* the vendor's copies an unsigned long, whatever the number says */
		return put_user(a.ul, (unsigned long __user *)up);
	case LCD300_IOC_WB_56:
		/* the vendor copies out through an _IOW number */
		return copy_to_user(up, a.wb56, sizeof(a.wb56)) ? -EFAULT : 0;
	}
	if ((_IOC_DIR(cmd) & _IOC_READ) && _IOC_SIZE(cmd) <= sizeof(a) &&
	    copy_to_user(up, &a, _IOC_SIZE(cmd)))
		return -EFAULT;
	return 0;
}

#if NVT_HAVE_COMPAT
/*
 * A 32-bit caller (AArch32 user space on the AArch64 kernel): the AArch32
 * numbers and layouts. The write-back structures and the cursor carry
 * addresses / pointers and are converted; GET_FBPADDR copies 4 bytes, as
 * the AArch32 vendor module; everything else is laid out alike and goes
 * to pip_ioctl() as it is.
 */
NVT_COMPAT_SIZE(struct lcd300_fhd_wb32, 32);
NVT_COMPAT_SIZE(struct lcd300_write_back_xm32, 52);
NVT_COMPAT_SIZE(struct lcd300_wb_job32, 44);
NVT_COMPAT_SIZE(struct lcd300_wbaddr_ex32, 64);
NVT_COMPAT_SIZE(struct lcd300_fb_cursor32, 72);
NVT_COMPAT_OFFSET(struct lcd300_fb_cursor32, image.data, 44);
NVT_COMPAT_OFFSET(struct lcd300_fb_cursor32, image.cmap.red, 56);

static void wb_job_from32(struct lcd300_wb_job *j, const struct lcd300_wb_job32 *c)
{
	j->width = c->width;
	j->height = c->height;
	j->ctrl3 = c->ctrl3;
	j->reserved = c->reserved;
	j->fmt = c->fmt;
	j->valid = c->valid;
	j->paddr = c->paddr;
	j->wb_lx = c->wb_lx;
	j->wb_ty = c->wb_ty;
	j->wb_rx = c->wb_rx;
	j->wb_by = c->wb_by;
}

static void wb_job_to32(struct lcd300_wb_job32 *c, const struct lcd300_wb_job *j)
{
	c->width = j->width;
	c->height = j->height;
	c->ctrl3 = j->ctrl3;
	c->reserved = j->reserved;
	c->fmt = j->fmt;
	c->valid = j->valid;
	c->paddr = j->paddr;		/* below 4 GiB: the write-back takes no more */
	c->wb_lx = j->wb_lx;
	c->wb_ty = j->wb_ty;
	c->wb_rx = j->wb_rx;
	c->wb_by = j->wb_by;
}

static void wbx_from32(struct lcd300_wbaddr_ex *x, const struct lcd300_wbaddr_ex32 *c)
{
	int i;

	x->enable = c->enable;
	x->wb_lx = c->wb_lx;
	x->wb_ty = c->wb_ty;
	x->wb_rx = c->wb_rx;
	x->wb_by = c->wb_by;
	x->wb_width = c->wb_width;
	x->wb_height = c->wb_height;
	for (i = 0; i < 5; i++)
		x->wb_ba[i] = c->wb_ba[i];
	x->piece_buffer_sz = c->piece_buffer_sz;
	x->num_of_piece = c->num_of_piece;
	x->share_mem_ba = c->share_mem_ba;
	x->share_mem_sz = c->share_mem_sz;
}

static void wbx_to32(struct lcd300_wbaddr_ex32 *c, const struct lcd300_wbaddr_ex *x)
{
	int i;

	c->enable = x->enable;
	c->wb_lx = x->wb_lx;
	c->wb_ty = x->wb_ty;
	c->wb_rx = x->wb_rx;
	c->wb_by = x->wb_by;
	c->wb_width = x->wb_width;
	c->wb_height = x->wb_height;
	for (i = 0; i < 5; i++)
		c->wb_ba[i] = x->wb_ba[i];
	c->piece_buffer_sz = x->piece_buffer_sz;
	c->num_of_piece = x->num_of_piece;
	c->share_mem_ba = x->share_mem_ba;
	c->share_mem_sz = x->share_mem_sz;
}

long pip_compat_ioctl(struct pip *p, int n, unsigned int cmd, unsigned long arg)
{
	void __user *up = compat_ptr(arg);
	union {
		struct lcd300_fhd_wb32 fhd;
		struct lcd300_write_back_xm32 xm;
		struct lcd300_wb_job32 job;
		struct lcd300_wbaddr_ex32 wbx;
		struct lcd300_fb_cursor32 cur;
	} c;
	union pip_ioc_arg a;
	long ret;

	memset(&a, 0, sizeof(a));
	switch (cmd) {
	case LCD300_IOC_GET_FBPADDR:
		ret = pip_ioctl_core(p, n, cmd, &a, up);
		if (!ret && a.ul > U32_MAX)
			ret = -EOVERFLOW;
		return ret ? ret : put_user((u32)a.ul, (u32 __user *)up);
	case LCD300_IOC_SET_IOCURSOR:
		if (copy_from_user(&c.cur, up, sizeof(c.cur)))
			return -EFAULT;
		a.cur.set = c.cur.set;
		a.cur.enable = c.cur.enable;
		a.cur.rop = c.cur.rop;
		a.cur.mask = (unsigned long)compat_ptr(c.cur.mask);
		a.cur.hot_x = c.cur.hot_x;
		a.cur.hot_y = c.cur.hot_y;
		a.cur.image.dx = c.cur.image.dx;
		a.cur.image.dy = c.cur.image.dy;
		a.cur.image.width = c.cur.image.width;
		a.cur.image.height = c.cur.image.height;
		a.cur.image.fg_color = c.cur.image.fg_color;
		a.cur.image.bg_color = c.cur.image.bg_color;
		a.cur.image.depth = c.cur.image.depth;
		a.cur.image.data = (unsigned long)compat_ptr(c.cur.image.data);
		a.cur.image.cmap.start = c.cur.image.cmap.start;
		a.cur.image.cmap.len = c.cur.image.cmap.len;
		a.cur.image.cmap.red = (unsigned long)compat_ptr(c.cur.image.cmap.red);
		a.cur.image.cmap.green = (unsigned long)compat_ptr(c.cur.image.cmap.green);
		a.cur.image.cmap.blue = (unsigned long)compat_ptr(c.cur.image.cmap.blue);
		a.cur.image.cmap.transp = (unsigned long)compat_ptr(c.cur.image.cmap.transp);
		return pip_ioctl_core(p, n, cmd, &a, up);
	case LCD300_IOC_SET_FHD_WB32:
		if (copy_from_user(&c.fhd, up, sizeof(c.fhd)))
			return -EFAULT;
		a.wb.enable = c.fhd.enable;
		a.wb.wb_lx = c.fhd.wb_lx;
		a.wb.wb_ty = c.fhd.wb_ty;
		a.wb.wb_rx = c.fhd.wb_rx;
		a.wb.wb_by = c.fhd.wb_by;
		a.wb.wb_width = c.fhd.wb_width;
		a.wb.wb_height = c.fhd.wb_height;
		a.wb.wb_ba = c.fhd.wb_ba;
		return pip_ioctl_core(p, n, LCD300_IOC_SET_FHD_WB, &a, up);
	case LCD300_IOC_GET_FHD_WB32:
		ret = pip_ioctl_core(p, n, LCD300_IOC_GET_FHD_WB, &a, up);
		if (ret)
			return ret;
		c.fhd.enable = a.wb.enable;
		c.fhd.wb_lx = a.wb.wb_lx;
		c.fhd.wb_ty = a.wb.wb_ty;
		c.fhd.wb_rx = a.wb.wb_rx;
		c.fhd.wb_by = a.wb.wb_by;
		c.fhd.wb_width = a.wb.wb_width;
		c.fhd.wb_height = a.wb.wb_height;
		c.fhd.wb_ba = a.wb.wb_ba;
		return copy_to_user(up, &c.fhd, sizeof(c.fhd)) ? -EFAULT : 0;
	case LCD300_IOC_SET_WRITEBACK32:
		if (copy_from_user(&c.xm, up, sizeof(c.xm)))
			return -EFAULT;
		a.wbxm.enable = c.xm.enable;
		a.wbxm.reserved[0] = c.xm.reserved[0];
		a.wbxm.reserved[1] = c.xm.reserved[1];
		a.wbxm.ctrl3 = c.xm.ctrl3;
		a.wbxm.ctrl4 = c.xm.ctrl4;
		a.wbxm.wb_lx = c.xm.wb_lx;
		a.wbxm.wb_ty = c.xm.wb_ty;
		a.wbxm.wb_rx = c.xm.wb_rx;
		a.wbxm.wb_by = c.xm.wb_by;
		a.wbxm.wb_width = c.xm.wb_width;
		a.wbxm.wb_height = c.xm.wb_height;
		a.wbxm.fmt = c.xm.fmt;
		a.wbxm.wb_paddr = c.xm.wb_paddr;
		return pip_ioctl_core(p, n, LCD300_IOC_SET_WRITEBACK, &a, up);
	case LCD300_IOC_SET_WBADDR_EX32:
		if (copy_from_user(&c.wbx, up, sizeof(c.wbx)))
			return -EFAULT;
		wbx_from32(&a.wbx, &c.wbx);
		return pip_ioctl_core(p, n, LCD300_IOC_SET_WBADDR_EX, &a, up);
	case LCD300_IOC_GET_WBADDR_EX32:
		ret = pip_ioctl_core(p, n, LCD300_IOC_GET_WBADDR_EX, &a, up);
		if (ret)
			return ret;
		wbx_to32(&c.wbx, &a.wbx);
		return copy_to_user(up, &c.wbx, sizeof(c.wbx)) ? -EFAULT : 0;
	case LCD300_IOC_WB_52_32:
		if (copy_from_user(&c.job, up, sizeof(c.job)))
			return -EFAULT;
		wb_job_from32(&a.job, &c.job);
		return pip_ioctl_core(p, n, LCD300_IOC_WB_52, &a, up);
	case LCD300_IOC_WB_53_32:
		ret = pip_wb_job_get(p, &a.job);
		if (ret)
			return ret;
		wb_job_to32(&c.job, &a.job);
		return copy_to_user(up, &c.job, sizeof(c.job)) ? -EFAULT : 0;
	}
	return pip_ioctl(p, n, cmd, (unsigned long)up);
}
#endif

#if IS_ENABLED(CONFIG_FB)

struct pip_fb {
	struct pip *p;
	int n;
	u32 pseudo[16];
	void *map;		/* memremap of HDAL memory */
	phys_addr_t map_pa;	/* what map covers */
	size_t map_len;
};

static void set_bitfields(struct fb_var_screeninfo *v, int infmt)
{
	memset(&v->red, 0, sizeof(v->red) * 4);
	switch (infmt) {
	case LCD300_INFMT_ARGB1555:
		v->bits_per_pixel = 16;
		v->blue = (struct fb_bitfield){ 0, 5, 0 };
		v->green = (struct fb_bitfield){ 5, 5, 0 };
		v->red = (struct fb_bitfield){ 10, 5, 0 };
		v->transp = (struct fb_bitfield){ 15, 1, 0 };
		break;
	case LCD300_INFMT_RGB565:
		v->bits_per_pixel = 16;
		v->blue = (struct fb_bitfield){ 0, 5, 0 };
		v->green = (struct fb_bitfield){ 5, 6, 0 };
		v->red = (struct fb_bitfield){ 11, 5, 0 };
		break;
	case LCD300_INFMT_ARGB8888:
	case LCD300_INFMT_RGB888:
		v->bits_per_pixel = 32;
		v->blue = (struct fb_bitfield){ 0, 8, 0 };
		v->green = (struct fb_bitfield){ 8, 8, 0 };
		v->red = (struct fb_bitfield){ 16, 8, 0 };
		if (infmt == LCD300_INFMT_ARGB8888)
			v->transp = (struct fb_bitfield){ 24, 8, 0 };
		break;
	case LCD300_INFMT_RGB1BPP:
	case LCD300_INFMT_RGB2BPP:
	case LCD300_INFMT_RGB4BPP:
	case LCD300_INFMT_RGB8BPP:	/* palette indexes */
		v->bits_per_pixel = 1 << (infmt - LCD300_INFMT_RGB1BPP);
		v->red = v->green = v->blue = (struct fb_bitfield){ 0, v->bits_per_pixel, 0 };
		break;
	default:		/* YUV: 4:2:2 packed 16 bits, 4:2:0 shown as 8 */
		v->bits_per_pixel = infmt == LCD300_INFMT_YUV422 ? 16 : 8;
		break;
	}
}

static int pip_fb_visual(int infmt)
{
	return infmt >= LCD300_INFMT_RGB1BPP && infmt <= LCD300_INFMT_RGB8BPP ?
	       FB_VISUAL_PSEUDOCOLOR : FB_VISUAL_TRUECOLOR;
}

static int var_infmt(const struct fb_var_screeninfo *v, int cur)
{
	if (cur == LCD300_INFMT_YUV420 || cur == LCD300_INFMT_YUV422)
		return cur;	/* the video plane keeps its YUV format */
	switch (v->bits_per_pixel) {
	case 1:
		return LCD300_INFMT_RGB1BPP;
	case 2:
		return LCD300_INFMT_RGB2BPP;
	case 4:
		return LCD300_INFMT_RGB4BPP;
	case 8:
		return LCD300_INFMT_RGB8BPP;
	case 16:
		return v->green.length == 6 ? LCD300_INFMT_RGB565 : LCD300_INFMT_ARGB1555;
	case 32:
		return v->transp.length ? LCD300_INFMT_ARGB8888 : LCD300_INFMT_RGB888;
	default:
		return -EINVAL;
	}
}

static int pip_fb_check_var(struct fb_var_screeninfo *v, struct fb_info *info)
{
	struct pip_fb *f = info->par;
	struct pip_plane *pl = &f->p->plane[f->n];
	int infmt = var_infmt(v, pl->infmt);
	unsigned int bpp;

	if (infmt < 0)
		return -EINVAL;
	set_bitfields(v, infmt);
	l3_infmt(infmt, &bpp);
	if (!v->xres || !v->yres || v->xres > 4095 || v->yres > 4095)
		return -EINVAL;
	v->xres_virtual = v->xres;
	if (v->yres_virtual < v->yres)
		v->yres_virtual = v->yres;
	if (pl->len && (u64)v->xres * v->yres_virtual * bpp / 8 > pl->len)
		v->yres_virtual = v->yres;
	if (pl->len && (u64)v->xres * v->yres * bpp / 8 > pl->len)
		return -ENOMEM;
	v->xoffset = 0;
	if (v->yoffset + v->yres > v->yres_virtual)
		v->yoffset = 0;
	return 0;
}

static int pip_fb_set_par(struct fb_info *info)
{
	struct pip_fb *f = info->par;
	struct pip *p = f->p;
	struct pip_plane *pl = &p->plane[f->n];
	int infmt, ret;

	mutex_lock(&p->lock);
	infmt = var_infmt(&info->var, pl->infmt);
	if (infmt >= 0)
		pl->infmt = infmt;
	pl->src_w = info->var.xres;
	pl->src_h = info->var.yres;
	pl->yoffset = info->var.yoffset;
	info->fix.line_length = info->var.xres * info->var.bits_per_pixel / 8;
	info->fix.visual = pip_fb_visual(pl->infmt);
	ret = pip_plane_apply(p, f->n);
	mutex_unlock(&p->lock);
	return ret;
}

static int pip_fb_pan(struct fb_var_screeninfo *v, struct fb_info *info)
{
	struct pip_fb *f = info->par;
	struct pip *p = f->p;
	int ret;

	if (v->yoffset + info->var.yres > info->var.yres_virtual)
		return -EINVAL;
	mutex_lock(&p->lock);
	p->plane[f->n].yoffset = v->yoffset;
	ret = pip_plane_apply(p, f->n);
	mutex_unlock(&p->lock);
	return ret;
}

static int pip_fb_setcolreg(unsigned int regno, unsigned int r, unsigned int g, unsigned int b,
			    unsigned int transp, struct fb_info *info)
{
	struct pip_fb *f = info->par;
	const struct fb_var_screeninfo *v = &info->var;

	if (info->fix.visual == FB_VISUAL_PSEUDOCOLOR)	/* the hardware palette, RGB565 */
		return lcd310_set_palette(f->p->lcd, regno,
					  (r >> 11) << 11 | (g >> 10) << 5 | b >> 11);
	if (regno >= 16)
		return -EINVAL;
	f->pseudo[regno] = (r >> (16 - v->red.length)) << v->red.offset |
			   (g >> (16 - v->green.length)) << v->green.offset |
			   (b >> (16 - v->blue.length)) << v->blue.offset |
			   (v->transp.length ? ((1u << v->transp.length) - 1) << v->transp.offset : 0);
	return 0;
}

static int pip_fb_blank(int blank, struct fb_info *info)
{
	struct pip_fb *f = info->par;
	struct pip *p = f->p;

	mutex_lock(&p->lock);
	p->plane[f->n].state = blank == FB_BLANK_UNBLANK;
	pip_plane_apply(p, f->n);
	mutex_unlock(&p->lock);
	return 0;
}

static int pip_fb_ioctl(struct fb_info *info, unsigned int cmd, unsigned long arg)
{
	struct pip_fb *f = info->par;

	return pip_ioctl(f->p, f->n, cmd, arg);
}

#if NVT_HAVE_COMPAT
/* the core's fb_compat_ioctl hands the LCD300 commands here, without the fb lock */
static int pip_fb_compat_ioctl(struct fb_info *info, unsigned int cmd, unsigned long arg)
{
	struct pip_fb *f = info->par;
	int ret;

	lock_fb_info(info);
	ret = pip_compat_ioctl(f->p, f->n, cmd, arg);
	unlock_fb_info(info);
	return ret;
}
#endif

static int pip_fb_mmap(struct fb_info *info, struct vm_area_struct *vma)
{
	if (!info->fix.smem_len)
		return -ENOMEM;
	vma->vm_page_prot = pgprot_writecombine(vma->vm_page_prot);
	return vm_iomap_memory(vma, info->fix.smem_start, info->fix.smem_len);
}

/* the last reference (unregistered, no file open any more) */
static void pip_fb_destroy(struct fb_info *info)
{
	struct pip_fb *f = info->par;

	if (f->map)
		memunmap(f->map);
	framebuffer_release(info);
}

/* not const: fb_info.fbops is a plain pointer before Linux 5.6 (NA51068) */
static struct fb_ops pip_fb_ops = {
	.owner		= THIS_MODULE,
	.fb_check_var	= pip_fb_check_var,
	.fb_set_par	= pip_fb_set_par,
	.fb_setcolreg	= pip_fb_setcolreg,
	.fb_blank	= pip_fb_blank,
	.fb_pan_display	= pip_fb_pan,
	.fb_ioctl	= pip_fb_ioctl,
#if NVT_HAVE_COMPAT
	.fb_compat_ioctl = pip_fb_compat_ioctl,
#endif
	.fb_mmap	= pip_fb_mmap,
	.fb_destroy	= pip_fb_destroy,
};

/* the fb's description from the plane: after a mode, MP_INIT or format change */
void pip_fb_update(struct pip *p, int n)
{
	struct pip_plane *pl = &p->plane[n];
	struct fb_info *info = pl->fb;
	struct pip_fb *f;
	unsigned int bpp;

	if (!info)
		return;
	f = info->par;
	/*
	 * the HDAL's buffer stays mapped while it is the same: a mode, format
	 * or scale change does not move it, and mapping plane 0's (37 MB on
	 * the NBD80N32RA-KL-V3) again took 40-90 ms of the App's start-up each
	 * time (SET_INDIM_OTYPE, SET_DISPDEV, SET_INFMT, SET_CHSCALE)
	 */
	if (f->map && (pl->own || f->map_pa != pl->pa || f->map_len != pl->len)) {
		memunmap(f->map);
		f->map = NULL;
	}
	l3_infmt(pl->infmt, &bpp);
	info->fix.smem_start = pl->pa;
	info->fix.smem_len = pl->len;
	if (pl->own) {
		info->screen_base = pl->va;
	} else if (pl->pa && pl->len) {
		if (!f->map) {
			f->map = memremap(pl->pa, pl->len, MEMREMAP_WC);
			f->map_pa = pl->pa;
			f->map_len = pl->len;
		}
		info->screen_base = f->map;
	} else {
		info->screen_base = NULL;
	}
	info->screen_size = pl->len;
	set_bitfields(&info->var, pl->infmt);
	info->var.xres = info->var.xres_virtual = pl->src_w ? pl->src_w : 64;
	info->var.yres = pl->src_h ? pl->src_h : 64;
	info->var.yres_virtual = info->var.yres;
	if (pl->len && pl->src_w && bpp && pl->src_h)
		info->var.yres_virtual = max_t(u32, info->var.yres,
					       pl->len / (pl->src_w * bpp / 8 ? : 1));
	info->var.yoffset = pl->yoffset;
	info->fix.line_length = info->var.xres * info->var.bits_per_pixel / 8;
	info->fix.visual = pip_fb_visual(pl->infmt);
}

int pip_fb_init(struct pip *p)
{
	int n, ret;

	if (p->plane[0].fb)
		return 0;		/* registered already */
	for (n = 0; n < LCD300_PLANES; n++) {
		struct fb_info *info = framebuffer_alloc(sizeof(struct pip_fb), NULL);
		struct pip_fb *f;

		if (!info) {
			ret = -ENOMEM;
			goto err;
		}
		f = info->par;
		f->p = p;
		f->n = n;
		info->fbops = &pip_fb_ops;
		info->pseudo_palette = f->pseudo;
		info->flags = FBINFO_DEFAULT;
		snprintf(info->fix.id, sizeof(info->fix.id), "lcd300:0_fb%d", n);
		info->fix.type = FB_TYPE_PACKED_PIXELS;
		info->fix.ypanstep = 1;
		info->var.activate = FB_ACTIVATE_NOW;
		info->var.height = info->var.width = -1;
		mutex_lock(&p->lock);
		p->plane[n].fb = info;
		pip_fb_update(p, n);
		mutex_unlock(&p->lock);
		ret = register_framebuffer(info);
		if (ret) {
			mutex_lock(&p->lock);
			p->plane[n].fb = NULL;
			mutex_unlock(&p->lock);
			pip_fb_destroy(info);
			goto err;
		}
	}
	return 0;
err:
	pip_fb_exit(p);
	return ret;
}

/* fb_destroy frees each one when its last file is closed */
void pip_fb_exit(struct pip *p)
{
	struct fb_info *info[LCD300_PLANES];
	int n;

	mutex_lock(&p->lock);	/* pip_fb_update() no longer sees them */
	for (n = 0; n < LCD300_PLANES; n++) {
		info[n] = p->plane[n].fb;
		p->plane[n].fb = NULL;
	}
	mutex_unlock(&p->lock);
	for (n = 0; n < LCD300_PLANES; n++)
		if (info[n])
			unregister_framebuffer(info[n]);
}

#else /* !CONFIG_FB */

void pip_fb_update(struct pip *p, int n) { }
int pip_fb_init(struct pip *p)
{
	pr_info("flcd300-pip: kernel without CONFIG_FB: no /dev/fbN\n");
	return 0;
}
void pip_fb_exit(struct pip *p) { }

#endif
