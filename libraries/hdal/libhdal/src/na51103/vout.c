// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * NA51103: the displays. videoout device 0 is LCD310 ("lcd300" in the
 * driver's names: /dev/hdal_lcd300_0 for its set-up, /dev/fb0..2 for its
 * planes), device 1 is LCD210 ("lcd200": /dev/hdal_lcd200_0, /dev/fb3..5),
 * which drives the CVBS output through the TV encoder (or VGA).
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

/* ---- LCD310 ioctls (magic 'g') ---- */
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
#define LCD300_GET_MP		_IOR('g', 37, lcd300_mp_t)
#define LCD300_GET_MP_INIT_DONE	_IOR('g', 38, unsigned int)
#define LCD300_GET_CHSCALE	_IOWR('g', 38, unsigned int[7])
#define LCD300_SET_CHSCALE	_IOW('g', 39, unsigned int[7])

/* Xiongmai's write-back jobs of LCD310 (its flcd300-pip and the open one) */
typedef struct {
	int width, height;		/* the buffer */
	int ctrl3, reserved;
	int fmt;			/* 0 YUV 4:2:2 (U Y V Y), 1 YUV 4:2:0 (Y, then CrCb) */
	int valid;
	kulong paddr;
	int wb_lx, wb_ty, wb_rx, wb_by;	/* margins round the picture in the buffer */
} lcd300_wb_job_t;
KAPI_SIZE(lcd300_wb_job_t, 44, 48);
#define LCD300_WB_QUEUE		_IOW('g', 52, lcd300_wb_job_t)
#define LCD300_WB_TAKE		_IOW('g', 53, lcd300_wb_job_t)	/* (sic) _IOW: the finished job comes out */

/* ---- LCD210 ioctls (magic 'h') ---- */
typedef struct {
	int max_w, max_h, max_bpp, gui_pan_display;
	kulong buf_paddr;
	unsigned int buf_len;
	int reserved[5];
} lcd200_plane_t;

typedef struct {
	unsigned int indim, otype;
	int fb0_fb1_buf_share, homology;
	lcd200_plane_t plane[3];
	int reserved[5];
} lcd200_mp_t;
KAPI_SIZE(lcd200_mp_t, 168, 184);

#define LCD200_GET_INDIM_OTYPE	_IOR('h', 4, unsigned int[2])
#define LCD200_SET_INDIM_OTYPE	_IOW('h', 5, unsigned int[2])
#define LCD200_SET_COLOR_KEY	_IOW('h', 12, unsigned int[5])
#define LCD200_GET_INFMT	_IOR('h', 14, unsigned int)
#define LCD200_SET_INFMT	_IOW('h', 15, unsigned int)
#define LCD200_GET_PLANE_STATE	_IOR('h', 20, unsigned int)
#define LCD200_SET_PLANE_STATE	_IOW('h', 21, unsigned int)
#define LCD200_GET_BLENDING	_IOR('h', 28, unsigned int[2])
#define LCD200_SET_BLENDING	_IOW('h', 29, unsigned int[2])
#define LCD200_GET_INFO		_IOR('h', 31, unsigned int[5])
#define LCD200_SET_DISPDEV	_IOW('h', 32, unsigned int)
#define LCD200_SET_CHIPSTATE	_IOW('h', 33, unsigned int)
#define LCD200_SET_MP_INIT	_IOW('h', 35, lcd200_mp_t)
#define LCD200_GET_MP_INIT_DONE	_IOR('h', 37, unsigned int)
#define LCD200_GET_MP		_IOR('h', 38, unsigned int)	/* (sic) int-sized; the whole lcd200_mp comes back */

/* ---- HDMI transmitter and TV encoder (EDID) ---- */
#define HDMI_EDID_SIZE		0x1408
#define HDMI_IOC_GET_EDID	_IOC(_IOC_READ | _IOC_WRITE, 'i', 1, HDMI_EDID_SIZE)
#define HDMI_IOC_GET_SVD	_IOWR('i', 2, unsigned char[32])
#define HDMI_EDID_LEN_OFF	0x1204	/* in the edid_info: the raw EDID's length, then the EDID */
#define TVE_IOC_GET_VGA_I2C	_IOWR('t', 4, int)
#define I2C_SLAVE_FORCE		0x0706

static const char *const mp_dev[2] = { "/dev/hdal_lcd300_0", "/dev/hdal_lcd200_0" };

static struct lcd {
	int fb_fd[3];
	unsigned int mp_done;		/* the driver's MP init is done (kept once seen) */
	HD_VIDEOOUT_MODE cur;		/* the mode as last set or read (the vendor's device state) */
	HD_FB_ATTR attr[3];		/* as last set: the colour keys read back from here */
} lcd[2] = {
	{ .fb_fd = { -1, -1, -1 } }, { .fb_fd = { -1, -1, -1 } },
};

void nvt_vout_close(void)
{
	unsigned int l, p;

	for (l = 0; l < 2; l++)
		for (p = 0; p < 3; p++) {
			hd_sys_close(lcd[l].fb_fd[p]);
			lcd[l].fb_fd[p] = -1;
		}
}

static int mp_init_done(unsigned int l)
{
	unsigned int done = 0;
	int fd;

	if (l > 1)
		return 0;
	if (lcd[l].mp_done)
		return 1;
	fd = hd_sys_open(mp_dev[l], O_RDWR);
	if (fd < 0)
		return 0;
	if (hd_chip_ioctl(fd, l ? LCD200_GET_MP_INIT_DONE : LCD300_GET_MP_INIT_DONE, &done, 0) < 0)
		done = 0;
	hd_sys_close(fd);
	lcd[l].mp_done = done;
	return done != 0;
}

/* the display's three frame buffers, open once its MP init is done */
static int fb_open(unsigned int l)
{
	unsigned int p;
	char path[16];

	if (l > 1 || !mp_init_done(l))
		return -1;
	for (p = 0; p < 3; p++) {
		if (lcd[l].fb_fd[p] >= 0)
			continue;
		snprintf(path, sizeof(path), "/dev/fb%u", l * 3 + p);
		lcd[l].fb_fd[p] = hd_sys_open(path, O_RDWR);
		if (lcd[l].fb_fd[p] < 0)
			return -1;
	}
	return 0;
}

/* the frame buffers, waiting for them up to 10 s (they appear after the MP init) */
static int fb_wait(unsigned int l)
{
	unsigned int tries;

	for (tries = 0; tries < 500 && fb_open(l) < 0; tries++)
		usleep(20000);
	return lcd[l].fb_fd[0] >= 0 && lcd[l].fb_fd[2] >= 0 ? 0 : -1;
}

static int lcd_ioctl(unsigned int l, unsigned int fb, unsigned long cmd, void *arg)
{
	if (l > 1 || fb > 2 || !mp_init_done(l))
		return -1;
	if (lcd[l].fb_fd[fb] < 0 && fb_wait(l) < 0)
		return -1;
	return hd_chip_ioctl(lcd[l].fb_fd[fb], cmd, arg, 0);
}

/* does the display exist (its first frame buffer), as the vendor checks before most parameters */
int hd_chip_vout_exists(unsigned int dev)
{
	int fd;

	if (dev > 1 || lcd[dev].fb_fd[0] >= 0)
		return 1;
	fd = hd_sys_open(dev ? "/dev/fb3" : "/dev/fb0", O_RDWR);
	if (fd < 0)
		return 0;
	hd_sys_close(fd);
	return 1;
}

static void module_init_done(void)
{
	int one = 1;

	if (g_nvt.module_init_done)
		return;
	g_nvt.module_init_done = 1;
	hd_chip_ioctl(g_nvt.vpd_fd, _IOWR('V', 77, int), &one, 0);
}

/* ---- HDAL modes <-> display input size / output timing ---- */

struct mode_map {
	unsigned int type, mode, otype, indim;	/* indim: when the HDAL input_dim is AUTO */
};

/* the HDAL output types of NA51103 beyond HD_COMMON_VIDEO_OUT_LCD */
#define OUT_BT1120	9
#define OUT_BT656	10

static const struct mode_map lcd300_modes[] = {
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
	{ HD_COMMON_VIDEO_OUT_HDMI, 0x3f, 32, 15 },	/* NA51103: 800x600 */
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
	{ HD_COMMON_VIDEO_OUT_VGA, 9, 3, 15 },		/* NA51103: 800x600 */
	{ OUT_BT1120, 0, 35, 5 },
	{ OUT_BT1120, 1, 37, 5 },
	{ OUT_BT1120, 2, 36, 5 },
	{ OUT_BT656, 100, 33, 5 },
	{ OUT_BT656, 101, 34, 5 },
};

static const struct mode_map lcd200_modes[] = {
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_720X480P60, 7, 0 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1280X720P60, 10, 5 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1920X1080P60, 13, 7 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1920X1080P30, 13, 7 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_720X576P50, 8, 1 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1024X768P60, 9, 3 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1280X1024P30, 11, 4 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1280X1024P60, 11, 4 },
	{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_HDMI_1600X1200P60, 12, 6 },
	{ HD_COMMON_VIDEO_OUT_VGA, HD_VIDEOOUT_VGA_1024X768, 2, 3 },
	{ HD_COMMON_VIDEO_OUT_VGA, HD_VIDEOOUT_VGA_1280X720, 3, 5 },
	{ HD_COMMON_VIDEO_OUT_VGA, HD_VIDEOOUT_VGA_1280X1024, 4, 4 },
	{ HD_COMMON_VIDEO_OUT_VGA, HD_VIDEOOUT_VGA_1600X1200, 5, 6 },
	{ HD_COMMON_VIDEO_OUT_VGA, HD_VIDEOOUT_VGA_1920X1080, 6, 7 },
	{ HD_COMMON_VIDEO_OUT_CVBS, HD_VIDEOOUT_CVBS_NTSC, 0, 0 },
	{ HD_COMMON_VIDEO_OUT_CVBS, HD_VIDEOOUT_CVBS_PAL, 1, 1 },
	{ HD_COMMON_VIDEO_OUT_LCD, 5, 15, 7 },
};

/* HDAL plane size -> the drivers' input sizes, and back */
static const unsigned char indim_to_lcd300[] = { 0, 2, 0, 1, 3, 15, 5, 4, 6, 7, 9, 8, 10, 11, 12, 13, 14 };
static const unsigned char lcd300_to_indim[] = { 2, 3, 1, 4, 7, 6, 8, 9, 11, 10, 12, 13, 14, 15, 16, 5, 0 };
static const unsigned char indim_to_lcd200[] = { 11, 2, 0, 1, 3, 11, 5, 4, 6, 11, 8, 7 };
static const unsigned char lcd200_to_indim[] = { 2, 3, 1, 4, 7, 6, 8, 11, 10, 0 };

/* the vendor's {output_type, mode} of each LCD310 / LCD210 output timing (read back) */
static const unsigned short lcd300_otype_mode[] = {
	0, 1, 0, 9, 1, 2, 3, 4, 5, 2, 0x11, 0x123, 4, 0x124, 0x127, 0x10, 0x128, 0x5f, 0x129, 6, 4, 8,
	0x3c, 0x3d, 0x3e, 3, 0x1f, 0x5e, 0x13, 0x20, 0x21, 0x22, 0x3f, 100, 101, 4, 2, 1, 3, 3, 3, 3, 3, 0,
};
static const unsigned short lcd200_otype_mode[] = {
	0, 1, 1, 2, 3, 4, 5, 2, 0x15, 0x123, 4, 0x125, 0x127, 0x10, 0x128, 3, 0xfffe,
};

static unsigned int lcd300_otype_type(unsigned int ot)
{
	if (ot <= 1)
		return HD_COMMON_VIDEO_OUT_CVBS;
	if ((ot >= 2 && ot <= 8) || (ot >= 19 && ot <= 21) || ot == 43)
		return HD_COMMON_VIDEO_OUT_VGA;
	if (ot == 33 || ot == 34)
		return OUT_BT656;
	if (ot >= 35 && ot <= 37)
		return OUT_BT1120;
	return HD_COMMON_VIDEO_OUT_HDMI;
}

static unsigned int lcd200_otype_type(unsigned int ot)
{
	if (ot <= 1)
		return HD_COMMON_VIDEO_OUT_CVBS;
	if ((ot >= 2 && ot <= 6) || ot == 16 || ot == 17)
		return HD_COMMON_VIDEO_OUT_VGA;
	return HD_COMMON_VIDEO_OUT_HDMI;
}

/* HDAL mode -> the display driver's {indim, otype} */
static int lcd_mode(unsigned int l, const HD_VIDEOOUT_MODE *m, unsigned int *indim, unsigned int *otype)
{
	const struct mode_map *t = l ? lcd200_modes : lcd300_modes;
	unsigned int i, n = l ? ARRAY_SIZE(lcd200_modes) : ARRAY_SIZE(lcd300_modes);
	unsigned int in = m->input_dim;

	if (l && m->output_type == HD_COMMON_VIDEO_OUT_TYPE_NONE) {
		*indim = *otype = 0;	/* LCD210 off */
		return 0;
	}
	for (i = 0; i < n; i++) {
		if (t[i].type != (unsigned int)m->output_type || t[i].mode != (unsigned int)m->output_mode.hdmi)
			continue;
		*otype = t[i].otype;
		if (!l) {
			int o = LCD300_OTYPE_TO_CHIP(*otype);

			if (o < 0)
				continue;	/* not on this chip */
			*otype = (unsigned int)o;
		}
		if (!in)
			*indim = t[i].indim;
		else if (l)
			*indim = in < sizeof(indim_to_lcd200) ? indim_to_lcd200[in] : 11;
		else
			*indim = in < sizeof(indim_to_lcd300) ? indim_to_lcd300[in] : 0x12;
		return 0;
	}
	return -1;
}

/* the display's current mode, read from its driver (types other than the known keep the mode) */
static int lcd_get_mode(unsigned int l, HD_VIDEOOUT_MODE *m)
{
	unsigned int v[2], type;

	if (lcd_ioctl(l, 0, l ? LCD200_GET_INDIM_OTYPE : LCD300_GET_INDIM_OTYPE, v) < 0)
		return -1;
	if (l) {
		m->input_dim = v[0] < sizeof(lcd200_to_indim) ? lcd200_to_indim[v[0]] : HD_VIDEOOUT_IN_AUTO;
		type = lcd200_otype_type(v[1]);
		m->output_type = type;
		m->output_mode.hdmi = v[1] < ARRAY_SIZE(lcd200_otype_mode) ? lcd200_otype_mode[v[1]] : 3;
	} else {
		v[1] = LCD300_OTYPE_FROM_CHIP(v[1]);
		m->input_dim = v[0] < sizeof(lcd300_to_indim) ? lcd300_to_indim[v[0]] : HD_VIDEOOUT_IN_AUTO;
		type = lcd300_otype_type(v[1]);
		m->output_type = type;
		m->output_mode.hdmi = v[1] < ARRAY_SIZE(lcd300_otype_mode) ? lcd300_otype_mode[v[1]] : 3;
	}
	return 0;
}

HD_RESULT hd_chip_vout_init(void)
{
	static const HD_VIDEOOUT_MODE def[2] = {
		{ HD_COMMON_VIDEO_OUT_HDMI, HD_VIDEOOUT_IN_1920x1080, { .hdmi = HD_VIDEOOUT_HDMI_1920X1080P30 } },
		{ HD_COMMON_VIDEO_OUT_CVBS, HD_VIDEOOUT_IN_720x480, { .hdmi = 2 } },
	};
	unsigned int l;

	module_init_done();
	nvt_env_update();
	for (l = 0; l < 2; l++) {
		lcd[l].cur = def[l];
		if (mp_init_done(l) && fb_open(l) == 0)
			lcd_get_mode(l, &lcd[l].cur);
	}
	return HD_OK;
}

/* the HDAL output-type mask -> the drivers' display device bits */
static unsigned int dispdev_bits(unsigned int l, unsigned int mask)
{
	unsigned int d = 0;

	if (mask & (1 << HD_COMMON_VIDEO_OUT_HDMI))
		d |= 0x1;
	if (mask & (1 << HD_COMMON_VIDEO_OUT_VGA))
		d |= 0x10;
	if (mask & (1 << HD_COMMON_VIDEO_OUT_CVBS))
		d |= 0x10000;
	if (mask & (1 << HD_COMMON_VIDEO_OUT_LCD))
		d |= l ? 0x200 : 0x400;
	if (mask & (1 << HD_COMMON_VIDEO_OUT_RGB888))
		d |= 0x100;
	return d;
}

/* the display devices once the MP init is done (11 tries 20 ms apart, as the vendor) */
static HD_RESULT set_dispdev(unsigned int l, unsigned int mask)
{
	unsigned int tries, d = dispdev_bits(l, mask);

	for (tries = 0; tries < 11 && !mp_init_done(l); tries++)
		usleep(20000);
	if (!mp_init_done(l))
		return HD_ERR_ALREADY_START;	/* (sic) the vendor's -27 */
	return lcd_ioctl(l, 0, l ? LCD200_SET_DISPDEV : LCD300_SET_DISPDEV, &d) < 0 ? HD_ERR_SYS : HD_OK;
}

static HD_RESULT lcd300_dev_config(HD_VIDEOOUT_DEVNVR_CONFIG *c)
{
	lcd300_mp_t mp;
	unsigned int p;
	int fd;

	fd = hd_sys_open(mp_dev[0], O_RDWR);
	if (fd < 0)
		return HD_ERR_SYS;
	memset(&mp, 0, sizeof(mp));
	if (lcd_mode(0, &c->mode, &mp.indim, &mp.otype) < 0) {
		hd_sys_close(fd);
		return HD_ERR_SYS;
	}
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
	if (hd_chip_ioctl(fd, LCD300_SET_MP_INIT, &mp, 0) < 0) {
		hd_sys_close(fd);
		return HD_ERR_SYS;
	}
	hd_sys_close(fd);
	if (!c->chip_state)
		return HD_OK;
	return set_dispdev(0, c->homology | 1 << c->mode.output_type);
}

/* LCD210: no DDR ids, run-length buffers or homology; then its chip state on fb3 */
static HD_RESULT lcd200_dev_config(HD_VIDEOOUT_DEVNVR_CONFIG *c)
{
	lcd200_mp_t mp;
	unsigned int p, state;
	int fd;

	fd = hd_sys_open(mp_dev[1], O_RDWR);
	if (fd < 0)
		return HD_ERR_SYS;
	memset(&mp, 0, sizeof(mp));
	if (lcd_mode(1, &c->mode, &mp.indim, &mp.otype) < 0) {
		hd_sys_close(fd);
		return HD_ERR_SYS;
	}
	for (p = 0; p < 3; p++) {
		mp.plane[p].max_w = c->plane[p].max_w;
		mp.plane[p].max_h = c->plane[p].max_h;
		mp.plane[p].max_bpp = c->plane[p].max_bpp;
		mp.plane[p].buf_paddr = c->plane[p].buf_paddr;
		mp.plane[p].buf_len = c->plane[p].buf_len;
	}
	if (hd_chip_ioctl(fd, LCD200_SET_MP_INIT, &mp, 0) < 0) {
		hd_sys_close(fd);
		return HD_ERR_SYS;
	}
	state = c->chip_state;
	if (lcd_ioctl(1, 0, LCD200_SET_CHIPSTATE, &state) < 0) {
		hd_sys_close(fd);
		return HD_ERR_SYS;
	}
	hd_sys_close(fd);
	if (!state)
		return HD_OK;
	return set_dispdev(1, c->homology | 1 << c->mode.output_type);
}

HD_RESULT hd_chip_vout_set_dev_config(unsigned int dev, HD_VIDEOOUT_DEV_CONFIG *cfg)
{
	HD_VIDEOOUT_DEVNVR_CONFIG *c = &cfg->devnvr_cfg;
	HD_RESULT r;

	if (dev > 1)
		return HD_ERR_NOT_SUPPORT;
	if (hd_chip_vout_exists(dev))
		return HD_ERR_NG;		/* already set up (as the vendor: only once) */
	r = dev ? lcd200_dev_config(c) : lcd300_dev_config(c);
	if (r == HD_ERR_SYS && !mp_init_done(dev))
		return r;			/* the MP init itself failed */
	lcd[dev].cur = c->mode;
	if (fb_wait(dev) < 0)
		return HD_ERR_NG;
	module_init_done();
	if (nvt_env_update() < 0)
		return HD_ERR_NG;
	return r;
}

/*
 * DEV_CONFIG read back: LCD310's MP set-up (the mode from its output timing,
 * with that timing's own input size); LCD210's is read and not returned, as
 * the vendor's.
 */
HD_RESULT hd_chip_vout_get_dev_config(unsigned int dev, HD_VIDEOOUT_DEV_CONFIG *cfg)
{
	static const struct { unsigned char type, dim; unsigned short mode; } ot[] = {
		{ 5, 2, 0 }, { 5, 3, 1 }, { 4, 2, 0 }, { 0, 0, 0 }, { 4, 4, 1 }, { 4, 6, 2 }, { 4, 7, 3 },
		{ 4, 8, 4 }, { 4, 11, 5 }, { 3, 2, 2 }, { 3, 3, 0x11 }, { 3, 4, 0x123 }, { 3, 6, 4 },
		{ 3, 7, 0x125 }, { 3, 8, 0x127 }, { 3, 11, 0x10 }, { 3, 10, 0x128 }, { 3, 13, 0x5f },
		{ 3, 10, 0x129 }, { 3, 14, 0x3c }, { 3, 15, 0x3d }, { 3, 16, 0x3e }, { 3, 14, 0x3c },
		{ 3, 15, 0x3d }, { 3, 16, 0x3e }, { 0, 0, 0 }, { 3, 11, 0x1f }, { 3, 13, 0x5e },
		{ 3, 6, 0x13 }, { 3, 11, 0x20 }, { 3, 11, 0x21 }, { 3, 11, 0x22 }, { 3, 5, 0x3f },
		{ 10, 6, 100 }, { 10, 6, 101 }, { 9, 6, 0 }, { 9, 6, 2 }, { 9, 6, 1 },
	};
	HD_VIDEOOUT_DEVNVR_CONFIG *c = &cfg->devnvr_cfg;
	union {
		lcd300_mp_t m3;
		lcd200_mp_t m2;
	} u;
	unsigned int p;
	int fd, r;

	if (dev > 1)
		return HD_ERR_NOT_SUPPORT;
	fd = hd_sys_open(mp_dev[dev], O_RDWR);
	if (fd < 0)
		return HD_ERR_SYS;
	memset(&u, 0, sizeof(u));
	r = hd_chip_ioctl(fd, dev ? LCD200_GET_MP : LCD300_GET_MP, &u, sizeof(u));
	hd_sys_close(fd);
	if (r < 0)
		return HD_ERR_SYS;
	if (dev)
		return HD_OK;
	c->homology = u.m3.reserved[0];
	c->chip_state = u.m3.reserved[1];
	for (p = 0; p < 3; p++) {
		c->plane[p].max_w = u.m3.plane[p].max_w;
		c->plane[p].max_h = u.m3.plane[p].max_h;
		c->plane[p].max_bpp = u.m3.plane[p].max_bpp;
		c->plane[p].gui_rld_enable = u.m3.plane[p].gui_rld_enable;
		c->plane[p].ddr_id = u.m3.plane[p].reserved[0];
		c->plane[p].buf_paddr = u.m3.plane[p].buf_paddr;
		c->plane[p].buf_len = u.m3.plane[p].buf_len;
		c->plane[p].rle_buf_paddr = u.m3.plane[p].rle_buf_paddr;
		c->plane[p].rle_buf_len = u.m3.plane[p].rle_buf_len;
	}
	u.m3.otype = LCD300_OTYPE_FROM_CHIP(u.m3.otype);
	if (u.m3.otype >= ARRAY_SIZE(ot) || !ot[u.m3.otype].type)
		return HD_ERR_SYS;
	c->mode.output_type = ot[u.m3.otype].type;
	c->mode.input_dim = ot[u.m3.otype].dim;
	c->mode.output_mode.hdmi = ot[u.m3.otype].mode;
	return HD_OK;
}

HD_RESULT hd_chip_vout_get_mode(unsigned int dev, HD_VIDEOOUT_MODE *m)
{
	HD_VIDEOOUT_MODE cur;

	if (dev > 1)
		return HD_ERR_NOT_SUPPORT;
	cur = lcd[dev].cur;
	if (lcd_get_mode(dev, &cur) < 0)
		return HD_ERR_NOT_SUPPORT;
	lcd[dev].cur.output_type = cur.output_type;
	lcd[dev].cur.input_dim = cur.input_dim;
	/* only the timings of these types are a mode (the vendor leaves the others as they were) */
	if (cur.output_type == HD_COMMON_VIDEO_OUT_HDMI || cur.output_type == HD_COMMON_VIDEO_OUT_VGA ||
	    cur.output_type == HD_COMMON_VIDEO_OUT_CVBS ||
	    (!dev && (cur.output_type == OUT_BT1120 || cur.output_type == OUT_BT656)))
		lcd[dev].cur.output_mode = cur.output_mode;
	*m = lcd[dev].cur;
	return HD_OK;
}

/* the display's lines (VPD_DRAW_LINE) go when its mode is set, as the vendor's */
static HD_RESULT clear_draw_lines(unsigned int dev)
{
	unsigned char line[VPD_LINE_SIZE];
	vpd_draw_lines_t d;

	memset(&d, 0, sizeof(d));
	d.lines = (kulong)(uintptr_t)line;
	d.line_nu = 1;
	d.lcd_id = dev;
	if (hd_chip_ioctl(g_nvt.vpd_fd, VPD_GET_DRAW_LINE, &d, 0) < 0 || !d.line_nu)
		return HD_OK;
	memset(&d, 0, sizeof(d));
	d.lcd_id = dev;
	return hd_chip_ioctl(g_nvt.vpd_fd, VPD_DRAW_LINE, &d, 0) < 0 ? HD_ERR_NG : HD_OK;
}

/*
 * A display's clear windows must be done before its mode changes: up to five
 * looks at VPD_GET_CLEAR_STATE 100 ms apart (as the vendor, the fifth look
 * fails even when it finds the display ready).
 */
static HD_RESULT wait_clear_done(unsigned int dev)
{
	vpd_get_clr_win_t g;
	unsigned int i;

	for (i = 1;; i++) {
		memset(&g, 0, sizeof(g));
		g.lcd_vch = dev;
		g.clrwin_stat = -1;
		if (hd_chip_ioctl(g_nvt.vpd_fd, VPD_GET_CLEAR_STATE, &g, 0) < 0)
			return HD_ERR_NG;
		if (i == 5)
			return HD_ERR_NG;	/* (the vendor's wait says -15, its MODE -10) */
		if (g.clrwin_stat == 1)
			return HD_OK;
		usleep(100000);
	}
}

HD_RESULT hd_chip_vout_set_mode(unsigned int dev, const HD_VIDEOOUT_MODE *m)
{
	struct lcd *d = &lcd[dev < 2 ? dev : 0];
	unsigned int v[2];
	HD_RESULT r;

	if (dev < 2 && clear_draw_lines(dev) != HD_OK)
		return HD_ERR_NG;
	if (!m->input_dim)
		return HD_OK;
	switch ((unsigned int)m->output_type) {
	case HD_COMMON_VIDEO_OUT_HDMI: case HD_COMMON_VIDEO_OUT_VGA: case HD_COMMON_VIDEO_OUT_CVBS:
	case HD_COMMON_VIDEO_OUT_LCD: case OUT_BT1120: case OUT_BT656:
		break;
	default:
		return HD_ERR_NOT_SUPPORT;
	}
	if (dev > 1)
		return HD_ERR_NOT_SUPPORT;
	if (d->cur.output_type == m->output_type && d->cur.input_dim == m->input_dim &&
	    d->cur.output_mode.hdmi == m->output_mode.hdmi)
		return HD_OK;
	d->cur = *m;
	r = wait_clear_done(dev);
	if (r != HD_OK)
		return r;
	if (lcd_mode(dev, m, &v[0], &v[1]) < 0)
		return HD_ERR_NOT_SUPPORT;
	if (lcd_ioctl(dev, 0, dev ? LCD200_SET_INDIM_OTYPE : LCD300_SET_INDIM_OTYPE, v) < 0)
		return HD_ERR_NG;
	return nvt_env_update() < 0 ? HD_ERR_NG : HD_OK;
}

/* plane format: HDAL pixel format <-> LCD310 input format */
static const struct fmt_map { UINT32 hd; unsigned int lcd; } lcd300_fmts[] = {
	{ HD_VIDEO_PXLFMT_YUV422_ONE, 0 }, { HD_VIDEO_PXLFMT_YUV422_PLANAR, 2 }, { HD_VIDEO_PXLFMT_YUV422_NVX3, 2 },
	{ HD_VIDEO_PXLFMT_YUV420, 3 }, { HD_VIDEO_PXLFMT_YUV420_NVX3, 5 }, { HD_VIDEO_PXLFMT_ARGB8888, 6 },
	{ HD_VIDEO_PXLFMT_ARGB8888_RLE, 7 }, { HD_VIDEO_PXLFMT_RGB888, 8 }, { HD_VIDEO_PXLFMT_RGB888_RLE, 9 },
	{ HD_VIDEO_PXLFMT_RGB565, 10 }, { HD_VIDEO_PXLFMT_RGB565_RLE, 11 }, { HD_VIDEO_PXLFMT_ARGB1555, 12 },
	{ HD_VIDEO_PXLFMT_ARGB1555_RLE, 13 }, { HD_VIDEO_PXLFMT_RGBA5551, 14 }, { HD_VIDEO_PXLFMT_RGBA5551_RLE, 15 },
	{ HD_VIDEO_PXLFMT_I1, 16 }, { HD_VIDEO_PXLFMT_I2, 17 }, { HD_VIDEO_PXLFMT_I4, 18 }, { HD_VIDEO_PXLFMT_I8, 19 },
};

/* LCD210: the same in its own numbers (RGB888 in 32 bits is 2; 9 is a format it has not) */
static const struct fmt_map lcd200_fmts[] = {
	{ HD_VIDEO_PXLFMT_YUV422_ONE, 0 }, { HD_VIDEO_PXLFMT_ARGB8888, 1 }, { HD_VIDEO_PXLFMT_RGB888, 2 },
	{ HD_VIDEO_PXLFMT_RGB565, 3 }, { HD_VIDEO_PXLFMT_ARGB1555, 4 }, { HD_VIDEO_PXLFMT_I1, 5 },
	{ HD_VIDEO_PXLFMT_I2, 6 }, { HD_VIDEO_PXLFMT_I4, 7 }, { HD_VIDEO_PXLFMT_I8, 8 },
	{ HD_VIDEO_PXLFMT_RGB888_RLE, 9 },
};

HD_RESULT hd_chip_vout_fb_fmt(unsigned int dev, HD_FB_FMT *f, int set)
{
	const struct fmt_map *t = dev ? lcd200_fmts : lcd300_fmts;
	unsigned int v, i, n = dev ? ARRAY_SIZE(lcd200_fmts) : ARRAY_SIZE(lcd300_fmts);

	if (dev > 1 || (unsigned int)f->fb_id > 2)
		return HD_ERR_NOT_SUPPORT;
	if (!set) {
		if (lcd_ioctl(dev, f->fb_id, dev ? LCD200_GET_INFMT : LCD300_GET_INFMT, &v) < 0)
			return HD_ERR_SYS;
		for (i = 0; i < n; i++)
			if (t[i].lcd == v) {
				f->fmt = t[i].hd;
				return HD_OK;
			}
		return HD_ERR_NOT_SUPPORT;
	}
	for (i = 0; i < n; i++)
		if (t[i].hd == (UINT32)f->fmt)
			break;
	if (i == n)
		return HD_ERR_SYS;
	v = t[i].lcd;
	/* LCD210: planes 0 and 1 take YUV422, RGB565, ARGB1555 and 8-bit palette pictures only */
	if (dev && (v == 9 || (f->fb_id < 2 && v != 0 && v != 3 && v != 4 && v != 8)))
		return HD_ERR_NOT_SUPPORT;
	if (lcd_ioctl(dev, f->fb_id, dev ? LCD200_SET_INFMT : LCD300_SET_INFMT, &v) < 0)
		return HD_ERR_SYS;
	return nvt_env_update() < 0 ? HD_ERR_NG : HD_OK;
}

HD_RESULT hd_chip_vout_fb_enable(unsigned int dev, HD_FB_ENABLE *e, int set)
{
	unsigned int st[3], en;

	if (dev > 1 || (unsigned int)e->fb_id > 2)
		return HD_ERR_NOT_SUPPORT;
	if (dev) {
		/* LCD210: one state a plane; plane 0 (the video) is always on */
		if (!set) {
			if (lcd_ioctl(1, e->fb_id, LCD200_GET_PLANE_STATE, &en) < 0)
				return HD_ERR_SYS;
			e->enable = en;
			return HD_OK;
		}
		if (e->fb_id == HD_FB0)
			return HD_OK;
		en = e->enable & 0xff;
		if (en > 1)
			return HD_ERR_NOT_SUPPORT;
		return lcd_ioctl(1, e->fb_id, LCD200_SET_PLANE_STATE, &en) < 0 ? HD_ERR_SYS : HD_OK;
	}
	if (lcd_ioctl(0, e->fb_id, LCD300_GET_PLANE_STATE, st) < 0)
		return HD_ERR_SYS;
	if (!set) {
		e->enable = st[e->fb_id];
		return HD_OK;
	}
	st[e->fb_id] = e->enable & 0xff;
	return lcd_ioctl(0, e->fb_id, LCD300_SET_PLANE_STATE, st) < 0 ? HD_ERR_SYS : HD_OK;
}

static int set_color_key(unsigned int dev, const HD_FB_ATTR *a)
{
	unsigned int ck[5] = { a->fb_id, a->colorkey_en, a->r_ckey, a->g_ckey, a->b_ckey };

	return lcd_ioctl(dev, a->fb_id, dev ? LCD200_SET_COLOR_KEY : LCD300_SET_COLOR_KEY, ck);
}

/*
 * FB_ATTR: LCD310 blends and keys every plane; LCD210 blends planes 0 and 1
 * (its two weights, plane 1 in the first word) and keys planes 1 and 2. The
 * colour key is not read back from the driver: get returns the last set.
 */
HD_RESULT hd_chip_vout_fb_attr(unsigned int dev, HD_FB_ATTR *a, int set)
{
	unsigned int al[2], bl[3];
	HD_FB_ATTR *s;

	if (dev > 1 || (unsigned int)a->fb_id > 2)
		return HD_ERR_NOT_SUPPORT;
	s = &lcd[dev].attr[a->fb_id];
	if (set)
		*s = *a;
	if (dev) {
		if (a->fb_id > HD_FB1)
			return set && set_color_key(1, a) < 0 ? HD_ERR_SYS : HD_OK;
		memset(bl, 0, sizeof(bl));
		if (lcd_ioctl(1, a->fb_id, LCD200_GET_BLENDING, bl) < 0)
			return HD_ERR_SYS;
		if (!set) {
			a->alpha_blend = bl[a->fb_id ? 0 : 1];
			a->colorkey_en = s->colorkey_en;
			a->r_ckey = s->r_ckey;
			a->g_ckey = s->g_ckey;
			a->b_ckey = s->b_ckey;
			return HD_OK;
		}
		bl[a->fb_id ? 0 : 1] = a->alpha_blend;
		if (lcd_ioctl(1, a->fb_id, LCD200_SET_BLENDING, bl) < 0)
			return HD_ERR_SYS;
		return a->fb_id == HD_FB1 && set_color_key(1, a) < 0 ? HD_ERR_SYS : HD_OK;
	}
	if (lcd_ioctl(0, a->fb_id, LCD300_GET_ALPHA_1555, al) < 0)
		return HD_ERR_SYS;
	if (!set) {
		a->alpha_1555 = al[1];
		if (lcd_ioctl(0, a->fb_id, LCD300_GET_BLENDING, bl) < 0)
			return HD_ERR_SYS;
		a->alpha_blend = bl[a->fb_id];
		a->colorkey_en = s->colorkey_en;
		a->r_ckey = s->r_ckey;
		a->g_ckey = s->g_ckey;
		a->b_ckey = s->b_ckey;
		return HD_OK;
	}
	al[1] = a->alpha_1555;
	if (lcd_ioctl(0, a->fb_id, LCD300_SET_ALPHA_1555, al) < 0 ||
	    lcd_ioctl(0, a->fb_id, LCD300_GET_BLENDING, bl) < 0)
		return HD_ERR_SYS;
	bl[a->fb_id] = a->alpha_blend;
	if (lcd_ioctl(0, a->fb_id, LCD300_SET_BLENDING, bl) < 0 || set_color_key(0, a) < 0)
		return HD_ERR_SYS;
	return HD_OK;
}

/* FB_DIM: LCD310 scales each plane; LCD210 has no plane scaler (its size is read back only) */
HD_RESULT hd_chip_vout_fb_dim(unsigned int dev, HD_FB_DIM *d, int set)
{
	unsigned int cs[7], info[5];

	if (dev > 1 || (unsigned int)d->fb_id > 2)
		return HD_ERR_NOT_SUPPORT;
	if (dev) {
		if (set)	/* as the vendor: the platform information refreshed, nothing set */
			return nvt_env_update() < 0 ? HD_ERR_NG : HD_OK;
		if (lcd_ioctl(1, d->fb_id, LCD200_GET_INFO, info) < 0)
			return HD_ERR_SYS;
		d->input_dim.w = info[1];
		d->input_dim.h = info[2];
		d->output_rect.w = info[3];
		d->output_rect.h = info[4];
		return HD_OK;
	}
	if (!set) {
		memset(cs, 0, sizeof(cs));
		cs[0] = d->fb_id;
		if (lcd_ioctl(0, d->fb_id, LCD300_GET_CHSCALE, cs) < 0)
			return HD_ERR_SYS;
		d->input_dim.w = cs[1];
		d->input_dim.h = cs[2];
		d->output_rect.w = cs[3];
		d->output_rect.h = cs[4];
		d->output_rect.x = cs[5];
		d->output_rect.y = cs[6];
		return HD_OK;
	}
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
 * the picture's user address (vpd scales it into the display's frames).
 */
HD_RESULT hd_chip_vout_clear_win(unsigned int dev, const HD_VIDEOOUT_CLEAR_WIN *cw)
{
	const vpd_lcd_sys_info_t *li;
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
	if (hd_chip_ioctl(g_nvt.vpd_fd, VPD_GET_USR_VA_INFO, &q, 0) < 0 || hd_chip_ddr_of_pa(q.pa, &ddr) < 0)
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
	return hd_chip_ioctl(g_nvt.vpd_fd, VPD_CLEAR_WINDOW, &c, 0) < 0 ? HD_ERR_NG : HD_OK;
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
	if (dev < 2) {
		HD_VIDEOOUT_MODE m;

		if (hd_chip_vout_get_mode(dev, &m) != HD_OK)
			return HD_ERR_NOT_SUPPORT;
	}
	return HD_OK;
}

/* ---- EDID ---- */

static HD_RESULT hdmi_edid(HD_VIDEOOUT_EDID_DATA *e)
{
	static unsigned char info[HDMI_EDID_SIZE];
	unsigned char vic[32];
	unsigned int len, i, n;
	HD_RESULT r = HD_ERR_SYS;
	int fd = -1, tries;

	for (tries = 0; tries < 4 && fd < 0; tries++) {
		fd = hd_sys_open("/dev/hdmi20", O_RDWR);
		if (fd < 0 && tries < 3)
			usleep(30000);
	}
	if (fd < 0)
		return HD_ERR_TIMEDOUT;
	if (hd_chip_ioctl(fd, HDMI_IOC_GET_EDID, info, sizeof(info)) < 0)
		goto out;
	memcpy(&len, info + HDMI_EDID_LEN_OFF, sizeof(len));
	if (len > e->edid_data_len || len > sizeof(info) - HDMI_EDID_LEN_OFF - 4)
		goto out;
	if (len)
		memcpy(e->p_edid_data, info + HDMI_EDID_LEN_OFF + 4, len);
	e->edid_data_len = len;
	memset(vic, 0, sizeof(vic));
	if (hd_chip_ioctl(fd, HDMI_IOC_GET_SVD, vic, 0) < 0 || e->video_id_len < 32)
		goto out;
	for (n = 0, i = 0; i < 32 && vic[i]; i++)
		e->p_video_id[n++] = vic[i];
	e->video_id_len = n;
	r = HD_OK;
out:
	hd_sys_close(fd);
	return r;
}

/* VGA: the monitor's DDC is an I2C bus the TV encoder driver names */
static HD_RESULT vga_edid(HD_VIDEOOUT_EDID_DATA *e)
{
	char path[24];
	int fd, bus = -2;
	ssize_t n;

	fd = hd_sys_open("/dev/tve100", O_RDWR);
	if (fd < 0)
		return HD_ERR_SYS;
	if (hd_chip_ioctl(fd, TVE_IOC_GET_VGA_I2C, &bus, 0) < 0) {
		hd_sys_close(fd);
		return HD_ERR_SYS;
	}
	hd_sys_close(fd);
	if (bus < 0)
		return HD_ERR_NO_CONFIG;
	snprintf(path, sizeof(path), "/dev/i2c-%d", bus);
	fd = hd_sys_open(path, O_RDWR);
	if (fd < 0)
		return HD_ERR_FAIL;
	if (hd_chip_ioctl(fd, I2C_SLAVE_FORCE, (void *)(uintptr_t)0x50, 0) < 0) {
		hd_sys_close(fd);
		return HD_ERR_FAIL;
	}
	n = hd_sys_read(fd, e->p_edid_data, e->edid_data_len);
	hd_sys_close(fd);
	/* as the vendor: a failing read is reported and taken; a short one fails */
	if (n < 0) {
		HDAL_ERR("VGA EDID: read %s: %s", path, strerror(errno));
		return HD_OK;
	}
	return (size_t)n == e->edid_data_len ? HD_OK : HD_ERR_FAIL;
}

HD_RESULT hd_chip_vout_edid(unsigned int dev, HD_VIDEOOUT_EDID_DATA *e)
{
	HD_VIDEOOUT_DEV_CONFIG cfg;
	HD_RESULT r;

	if ((e->edid_data_len && !e->p_edid_data) || (e->video_id_len && !e->p_video_id))
		return HD_ERR_INV;
	if (e->interface_id != HD_COMMON_VIDEO_OUT_HDMI && e->interface_id != HD_COMMON_VIDEO_OUT_VGA)
		return HD_ERR_NOT_SUPPORT;
	/*
	 * LCD210 drives the VGA DAC, not HDMI (the vendor checks it against
	 * memory its DEV_CONFIG read-back leaves unset: it refuses HDMI there and
	 * goes on for VGA)
	 */
	if (dev == 1)
		return e->interface_id == HD_COMMON_VIDEO_OUT_VGA ? vga_edid(e) : HD_ERR_NOT_SUPPORT;
	memset(&cfg, 0, sizeof(cfg));
	r = hd_chip_vout_get_dev_config(dev, &cfg);
	if (r != HD_OK)
		return r;
	/* the display must have that output (its type, or its homology mask) */
	if (!cfg.devnvr_cfg.mode.output_type)
		return HD_ERR_NOT_SUPPORT;
	if ((UINT32)cfg.devnvr_cfg.mode.output_type != e->interface_id &&
	    !((cfg.devnvr_cfg.homology >> e->interface_id) & 1))
		return HD_ERR_NOT_SUPPORT;
	return e->interface_id == HD_COMMON_VIDEO_OUT_HDMI ? hdmi_edid(e) : vga_edid(e);
}

/* ---- write-back ---- */

/*
 * HD_VIDEOOUT_PARAM_WRITEBACK_BUF (get, display 0): one picture of what
 * LCD310 shows (the desktop, all planes, scaled to the frame's size) into
 * the caller's frame (phy_addr[0], dim, pxlfmt YUV420 or YUV422), through
 * the driver's write-back jobs: queued for the next frame end, taken when
 * finished. The vendor NA51103 library answers -10 (its write-back is
 * libvendor_media's, to LCD210); this is the NA51068 headers' "get with the
 * control path, HD_VIDEO_FRAME", e.g. to encode the display (a "zero
 * channel").
 */
HD_RESULT hd_chip_vout_writeback(unsigned int dev, HD_VIDEO_FRAME *f, INT32 wait_ms)
{
	lcd300_wb_job_t j;
	unsigned int tries;

	if (dev != 0)
		return HD_ERR_NOT_SUPPORT;
	if (!f->phy_addr[0] || !f->dim.w || !f->dim.h || (f->dim.w & 1))
		return HD_ERR_PARAM;
	if ((UINT32)f->pxlfmt != HD_VIDEO_PXLFMT_YUV420 && (UINT32)f->pxlfmt != HD_VIDEO_PXLFMT_YUV422_ONE)
		return HD_ERR_PARAM;
	memset(&j, 0, sizeof(j));
	j.width = f->dim.w;
	j.height = f->dim.h;
	j.fmt = (UINT32)f->pxlfmt == HD_VIDEO_PXLFMT_YUV420;
	j.valid = 1;
	j.paddr = f->phy_addr[0];
	if (lcd_ioctl(0, 0, LCD300_WB_QUEUE, &j) < 0)
		return HD_ERR_SYS;
	/* the driver waits up to a second a look; a job taken is not this one only if another was queued */
	for (tries = 0; tries < (unsigned int)(wait_ms < 0 ? 10 : wait_ms / 1000 + 1); tries++) {
		memset(&j, 0, sizeof(j));
		if (lcd_ioctl(0, 0, LCD300_WB_TAKE, &j) < 0) {
			if (errno == ENOENT)
				continue;
			return HD_ERR_SYS;
		}
		if (j.paddr != f->phy_addr[0])
			continue;
		f->sign = MAKEFOURCC('V', 'F', 'R', 'M');
		f->timestamp = hd_gettime_us();
		f->count++;
		if (!f->loff[0])
			f->loff[0] = f->dim.w;
		if (!f->loff[1])
			f->loff[1] = f->dim.w;
		if (!f->phy_addr[1])
			f->phy_addr[1] = f->phy_addr[0] + f->dim.w * f->dim.h;
		return HD_OK;
	}
	return HD_ERR_TIMEDOUT;
}
