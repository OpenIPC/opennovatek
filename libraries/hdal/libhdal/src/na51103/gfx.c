// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Open HDAL, NA51103: the 2D engines behind hd_gfx, through /dev/kflow_gfx:
 * the SSCA scaler (IOCTL_GFX_SCA) and the AGE (copy, rotate, rectangles,
 * lines: IOCTL_GFX_AGE_*). One ioctl carries every job of a call; the
 * kernel returns when all are done.
 *
 * What goes into the arrays is what Novatek's NA51103 library sends for the
 * same calls (checked with an ioctl trace of it): pictures as windows (the
 * address of the window's first pixel, its size, the picture's line
 * offset), formats as the engines name them, a fill colour as four bytes,
 * a 1-bit alpha's two values 0 and 0xff, blending only for a copy whose
 * alpha is 1 (source 1 over the destination, plain alpha blending).
 */
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>

#include "hdal_int.h"
#include "kapi.h"
#include "na51103.h"

static int gfx_fd = -1;

int hd_chip_gfx_open(void)
{
	gfx_syscaps_t caps;

	if (gfx_fd >= 0)
		return 0;
	gfx_fd = hd_sys_open("/dev/kflow_gfx", O_RDWR | O_SYNC);
	if (gfx_fd < 0)
		return -1;
	memset(&caps, 0, sizeof(caps));
	if (hd_chip_ioctl(gfx_fd, IOCTL_GFX_GET_SYSCAPS, &caps, 0) < 0) {
		hd_sys_close(gfx_fd);
		gfx_fd = -1;
		return -1;
	}
	return 0;
}

void hd_chip_gfx_close(void)
{
	if (gfx_fd >= 0)
		hd_sys_close(gfx_fd);
	gfx_fd = -1;
}

static int ssca_fmt(HD_VIDEO_PXLFMT f)
{
	switch ((UINT32)f) {
	case HD_VIDEO_PXLFMT_Y8:
		return GFX_SSCA_FMT_Y8;
	case 0x51101422:
		return GFX_SSCA_FMT_VYUY;
	case HD_VIDEO_PXLFMT_YUV422_ONE:
		return GFX_SSCA_FMT_UYVY;
	case 0x51102422:
		return GFX_SSCA_FMT_YUYV;
	case HD_VIDEO_PXLFMT_YUV420:
		return GFX_SSCA_FMT_420_VU;
	case HD_VIDEO_PXLFMT_ARGB8888:
		return GFX_SSCA_FMT_ARGB8888;
	case HD_VIDEO_PXLFMT_ARGB1555:
		return GFX_SSCA_FMT_ARGB1555;
	}
	return -1;
}

static UINT32 age_fmt(HD_VIDEO_PXLFMT f)
{
	switch ((UINT32)f) {
	case HD_VIDEO_PXLFMT_ARGB8888:
		return GFX_AGE_FMT_ARGB8888;
	case HD_VIDEO_PXLFMT_ARGB1555:
		return GFX_AGE_FMT_ARGB1555;
	case HD_VIDEO_PXLFMT_RGBA5551:
		return GFX_AGE_FMT_RGBA5551;
	case 0x21181888:			/* BGR888 */
		return GFX_AGE_FMT_BGR888;
	case HD_VIDEO_PXLFMT_RGB888:
		return GFX_AGE_FMT_RGB888;
	case HD_VIDEO_PXLFMT_RGB888_PLANAR:
		return GFX_AGE_FMT_R_G_B;
	case HD_VIDEO_PXLFMT_YUV444_ONE:
		return GFX_AGE_FMT_YUV444;
	case 0x51181444:			/* YUV444 + alpha */
		return GFX_AGE_FMT_YUV_A;
	case HD_VIDEO_PXLFMT_YUV420:
		return GFX_AGE_FMT_Y_VU_420;
	case HD_VIDEO_PXLFMT_Y8:
		return GFX_AGE_FMT_Y8;
	case HD_VIDEO_PXLFMT_YUV422_ONE:
	case HD_VIDEO_PXLFMT_YUV422:
		return GFX_AGE_FMT_UYVY;
	}
	return 0;
}

int hd_chip_gfx_fmt_ok(int age, HD_VIDEO_PXLFMT f)
{
	return age ? age_fmt(f) != 0 : ssca_fmt(f) >= 0;
}

static HD_RESULT gfx_ioctl(unsigned long cmd, void *arg)
{
	if (gfx_fd < 0)
		return HD_ERR_INIT;
	if (hd_chip_ioctl(gfx_fd, cmd, arg, 0) < 0) {
		HDAL_ERR("kflow_gfx %#lx: %s", cmd, strerror(errno));
		return HD_ERR_NG;
	}
	return HD_OK;
}

static void ssca_img(gfx_ssca_img_t *k, const struct hd_gfx_win *w, unsigned int alpha)
{
	memset(k, 0, sizeof(*k));
	k->addr[0] = w->addr[0];
	k->addr[1] = w->addr[1];
	k->ddr_id = (uint8_t)w->ddr;
	k->width = (uint16_t)w->w;
	k->height = (uint16_t)w->h;
	k->lofs = (uint16_t)w->lofs[0];
	k->fmt = (unsigned int)ssca_fmt(w->fmt);
	k->alpha = (uint8_t)alpha;
}

HD_RESULT hd_chip_gfx_scale(const struct hd_gfx_win *in, const struct hd_gfx_win *out, unsigned int n)
{
	gfx_ssca_img_t *ki, *ko;
	gfx_ssca_ioc_t a;
	unsigned int i;
	HD_RESULT r;

	ki = calloc(n, sizeof(*ki));
	ko = calloc(n, sizeof(*ko));
	if (!ki || !ko) {
		free(ki);
		free(ko);
		return HD_ERR_NOMEM;
	}
	for (i = 0; i < n; i++) {
		ssca_img(&ki[i], &in[i], 0xff);
		ssca_img(&ko[i], &out[i], 0x80);	/* ARGB out: the alpha threshold */
	}
	a.job_num = n;
	a.p_in = (kulong)(uintptr_t)ki;
	a.p_out = (kulong)(uintptr_t)ko;
	r = gfx_ioctl(IOCTL_GFX_SCA, &a);
	free(ki);
	free(ko);
	return r;
}

/* the plane addresses and line offsets of a window as the AGE takes them */
static void age_planes(kulong *addr, uint16_t *lofs, const struct hd_gfx_win *w)
{
	addr[0] = w->addr[0];
	lofs[0] = (uint16_t)w->lofs[0];
	if (w->fmt == HD_VIDEO_PXLFMT_YUV420 || w->fmt == HD_VIDEO_PXLFMT_RGB888_PLANAR) {
		addr[1] = w->addr[1];
		lofs[1] = (uint16_t)w->lofs[1];
	}
	if (w->fmt == HD_VIDEO_PXLFMT_RGB888_PLANAR) {
		addr[2] = w->addr[2];
		lofs[2] = (uint16_t)w->lofs[2];
	}
}

/*
 * A fill colour as the engine's four bytes (B G R A). For ARGB1555 the
 * vendor library takes the colour's bytes 1..3 as G, R and A (each a 5-bit
 * value, shifted up) and byte 0 as a flag for B (0 or 0xff); kept so.
 */
static void age_color(uint8_t *d, HD_VIDEO_PXLFMT f, UINT32 c)
{
	if (f == HD_VIDEO_PXLFMT_ARGB1555) {
		d[0] = (c & 0xff) ? 0xff : 0;
		d[1] = (uint8_t)(((c >> 8) & 0xff) << 3);
		d[2] = (uint8_t)(((c >> 16) & 0xff) << 3);
		d[3] = (uint8_t)(((c >> 24) & 0xff) << 3);
	} else {
		d[0] = (uint8_t)c;
		d[1] = (uint8_t)(c >> 8);
		d[2] = (uint8_t)(c >> 16);
		d[3] = (uint8_t)(c >> 24);
	}
}

HD_RESULT hd_chip_gfx_age(enum hd_gfx_age_op op, const struct hd_gfx_age_job *j, unsigned int n)
{
	static const unsigned long cmd[] = {
		[HD_GFX_AGE_COPY] = IOCTL_GFX_AGE_COPY,
		[HD_GFX_AGE_RECT] = IOCTL_GFX_AGE_DRAW_RECT,
		[HD_GFX_AGE_LINE] = IOCTL_GFX_AGE_DRAW_LINE,
		[HD_GFX_AGE_ROTATE] = IOCTL_GFX_AGE_ROTATE,
	};
	gfx_age_src1_t *s1;
	gfx_age_src2_t *s2;
	gfx_age_blend_t *bl;
	gfx_age_dst_t *d;
	gfx_age_ioc_t a;
	unsigned int i;
	HD_RESULT r = HD_ERR_NOMEM;

	s1 = calloc(n, sizeof(*s1));
	s2 = calloc(n, sizeof(*s2));
	bl = calloc(n, sizeof(*bl));
	d = calloc(n, sizeof(*d));
	if (!s1 || !s2 || !bl || !d)
		goto out;
	for (i = 0; i < n; i++) {
		const struct hd_gfx_age_job *x = &j[i];

		if (x->src1) {
			s1[i].en = 1;
			age_planes(s1[i].addr, s1[i].lofs, &x->s1);
			s1[i].ddr_id = (uint8_t)x->s1.ddr;
			s1[i].width = (uint16_t)x->s1.w;
			s1[i].height = (uint16_t)x->s1.h;
			s1[i].fmt = age_fmt(x->s1.fmt);
			if (x->rot_mode) {
				s1[i].op = 1;
				s1[i].mode = x->rot_mode;
			}
			if (x->s1.fmt == HD_VIDEO_PXLFMT_ARGB1555)
				s1[i].alpha[1] = 0xff;	/* A = 0: transparent, 1: opaque */
		}
		if (x->pattern) {
			s2[i].en = 1;
			s2[i].pat_en = 1;
			s2[i].width = (uint16_t)x->s2.w;
			s2[i].height = (uint16_t)x->s2.h;
			s2[i].fmt = age_fmt(x->s2.fmt);
			s2[i].lofs[0] = (uint16_t)x->s2.lofs[0];
			if (x->s2.fmt == HD_VIDEO_PXLFMT_YUV420)
				s2[i].lofs[1] = (uint16_t)x->s2.lofs[1];
			age_color(s2[i].data, x->s2.fmt, x->color);
			s2[i].ext[1] = 0xff;
		} else if (x->blend) {
			/* source 2: the destination itself, source 1 blended over it */
			s2[i].en = 1;
			age_planes(s2[i].addr, s2[i].lofs, &x->d);
			s2[i].ddr_id = (uint8_t)x->d.ddr;
			s2[i].width = (uint16_t)x->s1.w;
			s2[i].height = (uint16_t)x->s1.h;
			s2[i].fmt = age_fmt(x->d.fmt);
			bl[i].en = 1;
			bl[i].mode = 2;
		}
		age_planes(d[i].addr, d[i].lofs, &x->d);
		d[i].ddr_id = (uint8_t)x->d.ddr;
		d[i].fmt = age_fmt(x->d.fmt);
	}
	a.job_num = n;
	a.p_src1 = (kulong)(uintptr_t)s1;
	a.p_src2 = (kulong)(uintptr_t)s2;
	a.p_blend = (kulong)(uintptr_t)bl;
	a.p_dst = (kulong)(uintptr_t)d;
	r = gfx_ioctl(cmd[op], &a);
out:
	free(s1);
	free(s2);
	free(bl);
	free(d);
	return r;
}
