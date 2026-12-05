// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * NA51103: the displays. videoout device 0 is LCD310 ("lcd300" in the
 * driver's names: /dev/hdal_lcd300_0 for its set-up, /dev/fb0..2 for its
 * planes), device 1 is LCD210 ("lcd200": /dev/hdal_lcd200_0, /dev/fb3..5).
 *
 * The display set-up (HD_VIDEOOUT_PARAM_DEV_CONFIG) is the driver's MP init:
 * mode, plane limits and plane memory; the frame buffers only appear after
 * it. Plane formats, enables, blending and scaling are ioctls on the frame
 * buffer of the plane. After any change the platform information is
 * refreshed (vpd re-reads the display state), as the graphs take the
 * display's sizes from it.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "hdal_int.h"
#include "na51103.h"

/* LCD310 ioctls (magic 'g') */
typedef struct {
	int max_w, max_h, max_bpp, gui_rld_enable, gui_pan_display;
	kulong buf_paddr;
	unsigned int buf_len;
	kulong rle_buf_paddr;
	unsigned int rle_buf_len, rle_buf_ratio, src_width, src_height;
	unsigned int reserved[3];
} lcd300_plane_t;

typedef struct {
	unsigned int indim, otype;
	lcd300_plane_t plane[3];
	unsigned int reserved[5];
} lcd300_mp_t;
KAPI_SIZE(lcd300_mp_t, 208, 272);

#define LCD300_GET_INDIM_OTYPE	_IOR('g', 4, unsigned int[2])
#define LCD300_SET_INDIM_OTYPE	_IOW('g', 5, unsigned int[2])
#define LCD300_SET_COLOR_KEY	_IOW('g', 12, unsigned int[5])
#define LCD300_GET_INFMT	_IOR('g', 14, unsigned int)
#define LCD300_SET_INFMT	_IOW('g', 15, unsigned int)
#define LCD300_GET_ALPHA_1555	_IOR('g', 16, unsigned int[2])
#define LCD300_SET_ALPHA_1555	_IOR('g', 17, unsigned int[2])	/* (sic) an _IOR number */
#define LCD300_GET_PLANE_STATE	_IOR('g', 20, unsigned int[3])
#define LCD300_SET_PLANE_STATE	_IOW('g', 21, unsigned int[3])
#define LCD300_GET_BLENDING	_IOR('g', 28, unsigned int[3])
#define LCD300_SET_BLENDING	_IOW('g', 29, unsigned int[3])
#define LCD300_SET_DISPDEV	_IOW('g', 32, unsigned int)
#define LCD300_SET_MP_INIT	_IOW('g', 35, lcd300_mp_t)
#define LCD300_GET_MP_INIT_DONE	_IOR('g', 38, unsigned int)
#define LCD300_SET_CHSCALE	_IOW('g', 39, unsigned int[7])

static int fb_fd[2][3] = { { -1, -1, -1 }, { -1, -1, -1 } };

void nvt_vout_close(void)
{
	unsigned int l, p;

	for (l = 0; l < 2; l++)
		for (p = 0; p < 3; p++) {
			hd_sys_close(fb_fd[l][p]);
			fb_fd[l][p] = -1;
		}
}

static int fb_open(unsigned int lcd)
{
	unsigned int p;
	char path[16];

	for (p = 0; p < 3; p++) {
		if (fb_fd[lcd][p] >= 0)
			continue;
		snprintf(path, sizeof(path), "/dev/fb%u", lcd * 3 + p);
		fb_fd[lcd][p] = hd_sys_open(path, O_RDWR);
		if (fb_fd[lcd][p] < 0)
			return -1;
	}
	return 0;
}

static int lcd_ioctl(unsigned int lcd, unsigned int fb, unsigned long cmd, void *arg)
{
	if (lcd > 1 || fb > 2)
		return -1;
	if (fb_fd[lcd][fb] < 0 && fb_open(lcd) < 0)
		return -1;
	return hd_sys_ioctl(fb_fd[lcd][fb], cmd, arg, 0);
}

static int mp_init_done(void)
{
	unsigned int done = 0;
	int fd = hd_sys_open("/dev/hdal_lcd300_0", O_RDWR);

	if (fd < 0)
		return 0;
	if (hd_sys_ioctl(fd, LCD300_GET_MP_INIT_DONE, &done, 0) < 0)
		done = 0;
	hd_sys_close(fd);
	return done != 0;
}

static void module_init_done(void)
{
	int one = 1;

	if (g_nvt.module_init_done)
		return;
	g_nvt.module_init_done = 1;
	hd_sys_ioctl(g_nvt.vpd_fd, _IOWR('V', 77, int), &one, 0);
}

HD_RESULT hd_chip_vout_init(void)
{
	module_init_done();
	nvt_env_update();
	if (mp_init_done())
		fb_open(0);
	return HD_OK;
}

/* ---- HDAL modes <-> LCD310 input size / output timing ---- */

static const struct mode_map {
	unsigned int type, mode, otype, indim;
} lcd300_modes[] = {
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_720X480P60, 9, 0 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1280X720P60, 12, 5 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1920X1080P60, 15, 8 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_720X576P50, 10, 1 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1280X720P50, 28, 5 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1920X1080P50, 26, 8 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1920X1080P24, 29, 8 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1920X1080P25, 30, 8 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1920X1080P30, 31, 8 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1440X900P60, 22, 12 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1680X1050P60, 23, 13 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1920X1200P60, 24, 14 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_3840X2160P24, 17, 11 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_3840X2160P30, 17, 11 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_3840X2160P25, 27, 11 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1024X768P60, 11, 3 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1280X1024P30, 13, 4 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1280X1024P60, 13, 4 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1600X1200P30, 14, 6 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1600X1200P60, 14, 6 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_2560X1440P30, 16, 9 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_2560X1440P60, 18, 9 },
	{ HD_COMMON_VIDEO_OUT_VGA, HD_VIDEOOUT_VGA_720X480, 2, 0 },
	{ HD_COMMON_VIDEO_OUT_VGA, HD_VIDEOOUT_VGA_1024X768, 4, 3 },
	{ HD_COMMON_VIDEO_OUT_VGA, HD_VIDEOOUT_VGA_1280X720, 5, 5 },
	{ HD_COMMON_VIDEO_OUT_VGA, HD_VIDEOOUT_VGA_1280X1024, 6, 4 },
	{ HD_COMMON_VIDEO_OUT_VGA, HD_VIDEOOUT_VGA_1600X1200, 7, 6 },
	{ HD_COMMON_VIDEO_OUT_VGA, HD_VIDEOOUT_VGA_1920X1080, 8, 8 },
	{ HD_COMMON_VIDEO_OUT_VGA, HD_VIDEOOUT_VGA_1440X900, 19, 12 },
	{ HD_COMMON_VIDEO_OUT_VGA, HD_VIDEOOUT_VGA_1680X1050, 20, 13 },
	{ HD_COMMON_VIDEO_OUT_VGA, HD_VIDEOOUT_VGA_1920X1200, 21, 14 },
};

/* HDAL plane size -> LCD310 indim, and back */
static const unsigned char indim_to_lcd300[] = { 0, 2, 0, 1, 3, 15, 5, 4, 6, 7, 9, 8, 10, 11, 12, 13, 14 };
static const unsigned char lcd300_to_indim[] = { 2, 3, 1, 4, 7, 6, 8, 9, 11, 10, 12, 13, 14, 15, 16, 5, 0 };

static int lcd300_mode(const HD_VIDEOOUT_MODE *m, unsigned int *indim, unsigned int *otype)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(lcd300_modes); i++) {
		const struct mode_map *e = &lcd300_modes[i];

		if (e->type == m->output_type && e->mode == (unsigned int)m->output_mode.hdmi) {
			*otype = e->otype;
			*indim = m->input_dim && m->input_dim < ARRAY_SIZE(indim_to_lcd300) ?
				 indim_to_lcd300[m->input_dim] : e->indim;
			return 0;
		}
	}
	return -1;
}

HD_RESULT hd_chip_vout_set_dev_config(unsigned int dev, HD_VIDEOOUT_DEV_CONFIG *cfg)
{
	HD_VIDEOOUT_DEVNVR_CONFIG *c = &cfg->devnvr_cfg;
	lcd300_mp_t mp;
	unsigned int p, tries, devs = 0;
	int fd;

	if (dev != 0)
		return HD_ERR_NOT_SUPPORT;	/* LCD210 set-up: not done yet */
	if (fb_open(0) == 0)
		return HD_ERR_NG;		/* already set up (as the vendor: only once) */
	memset(&mp, 0, sizeof(mp));
	if (lcd300_mode(&c->mode, &mp.indim, &mp.otype) < 0)
		return HD_ERR_PARAM;
	for (p = 0; p < 3; p++) {
		mp.plane[p].max_w = c->plane[p].max_w;
		mp.plane[p].max_h = c->plane[p].max_h;
		mp.plane[p].max_bpp = c->plane[p].max_bpp;
		mp.plane[p].gui_rld_enable = c->plane[p].gui_rld_enable;
		mp.plane[p].buf_paddr = c->plane[p].buf_paddr;
		mp.plane[p].buf_len = c->plane[p].buf_len;
		mp.plane[p].rle_buf_paddr = c->plane[p].rle_buf_paddr;
		mp.plane[p].rle_buf_len = c->plane[p].rle_buf_len;
		mp.plane[p].rle_buf_ratio = p == 1 ? 50 : 0;
		mp.plane[p].reserved[0] = c->plane[p].ddr_id;
	}
	mp.reserved[0] = c->homology;
	mp.reserved[1] = c->chip_state;
	fd = hd_sys_open("/dev/hdal_lcd300_0", O_RDWR);
	if (fd < 0)
		return HD_ERR_SYS;
	if (hd_sys_ioctl(fd, LCD300_SET_MP_INIT, &mp, 0) < 0) {
		hd_sys_close(fd);
		return HD_ERR_SYS;
	}
	hd_sys_close(fd);
	if (c->chip_state) {
		unsigned int mask = (unsigned int)c->homology | (1u << c->mode.output_type);

		c->homology = mask;	/* as the vendor: written back */
		for (tries = 0; tries < 11 && !mp_init_done(); tries++)
			usleep(20000);
		if (mask & (1 << HD_COMMON_VIDEO_OUT_HDMI))
			devs |= 0x1;
		if (mask & (1 << HD_COMMON_VIDEO_OUT_VGA))
			devs |= 0x10;
		if (mask & (1 << HD_COMMON_VIDEO_OUT_CVBS))
			devs |= 0x10000;
		if (mask & (1 << HD_COMMON_VIDEO_OUT_LCD))
			devs |= 0x400;
		if (mask & (1 << HD_COMMON_VIDEO_OUT_RGB888))
			devs |= 0x100;
	}
	for (tries = 0; tries < 500 && fb_open(0) < 0; tries++)
		usleep(20000);
	if (fb_fd[0][0] < 0)
		return HD_ERR_NG;
	if (devs)
		lcd_ioctl(0, 0, LCD300_SET_DISPDEV, &devs);
	module_init_done();
	nvt_env_update();
	return HD_OK;
}

HD_RESULT hd_chip_vout_get_mode(unsigned int dev, HD_VIDEOOUT_MODE *m)
{
	unsigned int v[2], i;

	if (dev != 0)
		return HD_ERR_NOT_SUPPORT;
	if (lcd_ioctl(0, 0, LCD300_GET_INDIM_OTYPE, v) < 0)
		return HD_ERR_NG;
	m->input_dim = v[0] < ARRAY_SIZE(lcd300_to_indim) ? lcd300_to_indim[v[0]] : HD_VIDEOOUT_IN_AUTO;
	for (i = 0; i < ARRAY_SIZE(lcd300_modes); i++) {
		if (lcd300_modes[i].otype == v[1]) {
			m->output_type = lcd300_modes[i].type;
			m->output_mode.hdmi = lcd300_modes[i].mode;
			return HD_OK;
		}
	}
	m->output_type = HD_COMMON_VIDEO_OUT_HDMI;
	return HD_OK;
}

HD_RESULT hd_chip_vout_set_mode(unsigned int dev, const HD_VIDEOOUT_MODE *m)
{
	unsigned int v[2];

	if (dev != 0)
		return HD_ERR_NOT_SUPPORT;
	if (!m->input_dim)
		return HD_OK;
	if (lcd300_mode(m, &v[0], &v[1]) < 0)
		return HD_ERR_NG;
	if (lcd_ioctl(0, 0, LCD300_SET_INDIM_OTYPE, v) < 0)
		return HD_ERR_NG;
	return nvt_env_update() < 0 ? HD_ERR_NG : HD_OK;
}

/* plane format: HDAL pixel format <-> LCD310 input format */
static const struct { UINT32 hd; unsigned int lcd; } lcd300_fmts[] = {
	{ HD_VIDEO_PXLFMT_YUV422_ONE, 0 }, { HD_VIDEO_PXLFMT_YUV422_PLANAR, 2 }, { HD_VIDEO_PXLFMT_YUV422_NVX3, 2 },
	{ HD_VIDEO_PXLFMT_YUV420, 3 }, { HD_VIDEO_PXLFMT_YUV420_NVX3, 5 }, { HD_VIDEO_PXLFMT_ARGB8888, 6 },
	{ HD_VIDEO_PXLFMT_ARGB8888_RLE, 7 }, { HD_VIDEO_PXLFMT_RGB888, 8 }, { HD_VIDEO_PXLFMT_RGB888_RLE, 9 },
	{ HD_VIDEO_PXLFMT_RGB565, 10 }, { HD_VIDEO_PXLFMT_RGB565_RLE, 11 }, { HD_VIDEO_PXLFMT_ARGB1555, 12 },
	{ HD_VIDEO_PXLFMT_ARGB1555_RLE, 13 }, { HD_VIDEO_PXLFMT_RGBA5551, 14 }, { HD_VIDEO_PXLFMT_RGBA5551_RLE, 15 },
	{ HD_VIDEO_PXLFMT_I1, 16 }, { HD_VIDEO_PXLFMT_I2, 17 }, { HD_VIDEO_PXLFMT_I4, 18 }, { HD_VIDEO_PXLFMT_I8, 19 },
};

HD_RESULT hd_chip_vout_fb_fmt(unsigned int dev, HD_FB_FMT *f, int set)
{
	unsigned int v, i;

	if (dev != 0 || (unsigned int)f->fb_id > 2)
		return HD_ERR_NOT_SUPPORT;
	if (!set) {
		if (lcd_ioctl(0, f->fb_id, LCD300_GET_INFMT, &v) < 0)
			return HD_ERR_SYS;
		for (i = 0; i < ARRAY_SIZE(lcd300_fmts); i++)
			if (lcd300_fmts[i].lcd == v) {
				f->fmt = lcd300_fmts[i].hd;
				return HD_OK;
			}
		return HD_ERR_NG;
	}
	for (i = 0; i < ARRAY_SIZE(lcd300_fmts); i++)
		if (lcd300_fmts[i].hd == (UINT32)f->fmt)
			break;
	if (i == ARRAY_SIZE(lcd300_fmts))
		return HD_ERR_SYS;
	v = lcd300_fmts[i].lcd;
	if (lcd_ioctl(0, f->fb_id, LCD300_SET_INFMT, &v) < 0)
		return HD_ERR_SYS;
	return nvt_env_update() < 0 ? HD_ERR_NG : HD_OK;
}

HD_RESULT hd_chip_vout_fb_enable(unsigned int dev, HD_FB_ENABLE *e, int set)
{
	unsigned int st[3];

	if (dev != 0 || (unsigned int)e->fb_id > 2)
		return HD_ERR_NOT_SUPPORT;
	if (lcd_ioctl(0, e->fb_id, LCD300_GET_PLANE_STATE, st) < 0)
		return HD_ERR_SYS;
	if (!set) {
		e->enable = st[e->fb_id];
		return HD_OK;
	}
	st[e->fb_id] = e->enable ? 1 : 0;
	return lcd_ioctl(0, e->fb_id, LCD300_SET_PLANE_STATE, st) < 0 ? HD_ERR_SYS : HD_OK;
}

HD_RESULT hd_chip_vout_fb_attr(unsigned int dev, HD_FB_ATTR *a, int set)
{
	unsigned int al[2], bl[3], ck[5];

	if (dev != 0 || (unsigned int)a->fb_id > 2)
		return HD_ERR_NOT_SUPPORT;
	if (lcd_ioctl(0, a->fb_id, LCD300_GET_ALPHA_1555, al) < 0 ||
	    lcd_ioctl(0, a->fb_id, LCD300_GET_BLENDING, bl) < 0)
		return HD_ERR_SYS;
	if (!set) {
		a->alpha_1555 = al[1];
		a->alpha_blend = bl[a->fb_id];
		return HD_OK;
	}
	al[1] = a->alpha_1555;
	bl[a->fb_id] = a->alpha_blend;
	ck[0] = a->fb_id;
	ck[1] = a->colorkey_en;
	ck[2] = a->r_ckey;
	ck[3] = a->g_ckey;
	ck[4] = a->b_ckey;
	if (lcd_ioctl(0, a->fb_id, LCD300_SET_ALPHA_1555, al) < 0 ||
	    lcd_ioctl(0, a->fb_id, LCD300_SET_BLENDING, bl) < 0 ||
	    lcd_ioctl(0, a->fb_id, LCD300_SET_COLOR_KEY, ck) < 0)
		return HD_ERR_SYS;
	return HD_OK;
}

HD_RESULT hd_chip_vout_fb_dim(unsigned int dev, HD_FB_DIM *d, int set)
{
	unsigned int cs[7];

	if (dev != 0 || !set || (unsigned int)d->fb_id > 2)
		return HD_ERR_NOT_SUPPORT;
	cs[0] = d->fb_id;
	cs[1] = d->input_dim.w;
	cs[2] = d->input_dim.h;
	cs[3] = d->output_rect.w;
	cs[4] = d->output_rect.h;
	cs[5] = d->output_rect.x;
	cs[6] = d->output_rect.y;
	if (lcd_ioctl(0, d->fb_id, LCD300_SET_CHSCALE, cs) < 0)
		return HD_ERR_SYS;
	return nvt_env_update() < 0 ? HD_ERR_NG : HD_OK;
}

/*
 * CLEAR_WIN as the vendor library does it: checks, then VPD_CLEAR_WINDOW with
 * the picture's user address (vpd copies it into the display's frames).
 */
HD_RESULT hd_chip_vout_clear_win(unsigned int dev, const HD_VIDEOOUT_CLEAR_WIN *cw)
{
	const vpd_lcd_sys_info_t *li = nvt_lcd(dev);
	vpd_get_usr_va_info_t q;
	vpd_clr_win_t c;
	unsigned int ddr;
	HD_VIDEO_PXLFMT fmt = cw->in_fmt;

	if (fmt != HD_VIDEO_PXLFMT_YUV420 && fmt != HD_VIDEO_PXLFMT_YUV422_ONE)
		fmt = HD_VIDEO_PXLFMT_YUV422_ONE;
	if (dev >= 2 && cw->mode == HD_ACTIVE_BY_APPLY)
		return HD_ERR_NG;
	if (cw->input_dim.w < 64 || cw->input_dim.h < 32 || !cw->output_rect.w || !cw->output_rect.h ||
	    cw->output_rect.w / cw->input_dim.w > 8)
		return HD_ERR_NOT_SUPPORT;
	if (!cw->buf)
		return HD_ERR_NULL_PTR;
	memset(&q, 0, sizeof(q));
	q.va = (kulong)(uintptr_t)cw->buf;
	if (hd_sys_ioctl(g_nvt.vpd_fd, VPD_GET_USR_VA_INFO, &q, 0) < 0 || hd_chip_ddr_of_pa(q.pa, &ddr) < 0)
		return HD_ERR_PARAM;	/* the picture must be in HDAL memory */
	nvt_env_update();
	li = nvt_lcd(dev);
	if (cw->output_rect.x + cw->output_rect.w > li->desk_res.width ||
	    cw->output_rect.y + cw->output_rect.h > li->desk_res.height ||
	    cw->output_rect.x + cw->output_rect.w > li->fb0_win.width ||
	    cw->output_rect.y + cw->output_rect.h > li->fb0_win.height)
		return HD_ERR_NG;
	if ((unsigned int)cw->mode > HD_ACTIVE_IMMEDIATELY)
		return HD_ERR_NOT_SUPPORT;
	memset(&c, 0, sizeof(c));
	c.in_width = cw->input_dim.w;
	c.in_height = cw->input_dim.h;
	c.in_fmt = fmt == HD_VIDEO_PXLFMT_YUV420 ? 0x10 : 0x20;
	c.in_buf = (kulong)(uintptr_t)cw->buf;
	c.lcd_vch = dev;
	c.out_x = cw->output_rect.x;
	c.out_y = cw->output_rect.y;
	c.out_w = cw->output_rect.w;
	c.out_h = cw->output_rect.h;
	c.mode = cw->mode;
	return hd_sys_ioctl(g_nvt.vpd_fd, VPD_CLEAR_WINDOW, &c, 0) < 0 ? HD_ERR_NG : HD_OK;
}

void hd_chip_vout_plane_dim(unsigned int dev, UINT32 *w, UINT32 *h)
{
	*w = nvt_lcd(dev)->fb0_win.width;
	*h = nvt_lcd(dev)->fb0_win.height;
}

HD_RESULT hd_chip_vout_syscaps(unsigned int dev, HD_VIDEOOUT_SYSCAPS *c)
{
	const vpd_lcd_sys_info_t *li;
	unsigned int f;

	if (dev >= HD_VIDEOOUT_DEVS)
		return HD_ERR_DEV;
	nvt_env_update();
	li = nvt_lcd(dev);
	c->dev_id = HD_DAL_VIDEOOUT(dev);
	c->chip_id = (li->word[0] & 0x3f) >> 4;
	c->max_in_count = HD_VIDEOOUT_MAX_IN;
	c->max_out_count = 1;
	f = li->lcd_fmt;
	c->out_caps[0] = f == 0x20 ? HD_VIDEO_CAPS_YUV422 : f == 0x10 ? HD_VIDEO_CAPS_YUV420 :
			 f == 0x11 ? (HD_VIDEO_CAPS_YUV420 | HD_VIDEO_CAPS_COMPRESS) :
			 f == 0x21 ? (HD_VIDEO_CAPS_YUV422 | HD_VIDEO_CAPS_COMPRESS) : 0;
	c->output_dim.w = li->output_type.width;
	c->output_dim.h = li->output_type.height;
	c->input_dim.w = li->desk_res.width;
	c->input_dim.h = li->desk_res.height;
	c->fps = nvt_lcd_fps(dev);
	c->max_out_stamp = 0;
	c->max_out_stamp_ex = 0x1000;
	c->max_out_mask = 0;
	c->max_out_mask_ex = 0x800;
	return HD_OK;
}
