/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_kflow_vpe: hardware-independent part. em job properties to a
 * kdrv_vpe job, the per-fd settings of /dev/kflow_vpe, fd indexing, the
 * hardware information of VPE_IOC_GET_HW_SPEC_INFO. Built into the module
 * and, on the host, into tests/kflow_vpe_test.c.
 *
 * Written from the description in docs/vpe.md; no vendor code. The
 * default scaler and sharpen tables are the NA51068 SDK's GPL IQ defaults
 * (k_flow/source/kflow_videoprocess/vpe/iq_param/vpe_iq_def_sca.h,
 * vpe_iq_def_sharpen.h, Novatek).
 */
#ifndef _VPE_FLOW_LOGIC_H_
#define _VPE_FLOW_LOGIC_H_

#ifdef __KERNEL__
#include <linux/kernel.h>
#include <linux/string.h>
#endif
#include <kflow_common/em.h>
#include <kdrv_videoprocess/kdrv_vpe.h>
#include <kflow_videoprocess/vpe_ioctl.h>

/* ---- em property ids the scaler reads ---- */

#define VPE_PROP_SRC_FMT	0x001	/* [7:0] vpd buffer type, [15:8] sub-yuv type */
#define VPE_PROP_SRC_XY		0x002	/* x << 16 | y */
#define VPE_PROP_SRC_DIM	0x003	/* w << 16 | h */
#define VPE_PROP_SRC_BG_DIM	0x004
#define VPE_PROP_SRC_XY2	0x005
#define VPE_PROP_SRC_DIM2	0x006
#define VPE_PROP_SRC_TYPE	0x007	/* 0: UV swapped (usr_trigger_vpe uv_swap); em gives a decoder's jobs none */
#define VPE_PROP_DST_FMT	0x100
#define VPE_PROP_DST_XY		0x101
#define VPE_PROP_DST_DIM	0x102
#define VPE_PROP_DST_BG_DIM	0x103
#define VPE_PROP_DST_XY2	0x104
#define VPE_PROP_DST_DIM2	0x105
#define VPE_PROP_VPE_FEAT	0x300
#define VPE_PROP_HOLE_XY	0x301
#define VPE_PROP_HOLE_DIM	0x302
#define VPE_PROP_FLIP_ROT	0x403	/* flip << 4 | rotate (vpd enums) */
#define VPE_PROP_SUB_YUV	0x500
#define VPE_PROP_YUV_RANGE	0x512
#define VPE_PROP_SUB_BG_DIM	0x513
/*
 * hi << 16 | lo: the decoder's reduced copy is hi/lo of the picture
 * (kflow_videodec writes ratio | 1 << 16 for 1/2, 1/3, 1/4: as the
 * vendor's h26xdec_vg_callback); kept as sub_ratio = hi * 256 / lo.
 */
#define VPE_PROP_SUB_YUV_FRAC	0x517

#define VPE_HI(v)		((unsigned int)(v) >> 16)
#define VPE_LO(v)		((unsigned int)(v) & 0xffff)

/* vpd buffer types (include/kflow_common/usr.h) */
#define VPE_BUF_UNKNOWN		0x00
#define VPE_BUF_YUV420_SP	0x10
#define VPE_BUF_YUV420_SCE	0x11
#define VPE_BUF_YUV420_16X2	0x13
#define VPE_BUF_YUV422		0x20
#define VPE_BUF_MD		0x35

/* source buffer type to kdrv format; 0 (none) is a fill job, -1 unsupported */
static inline int vpe_src_img_fmt(unsigned int t)
{
	switch (t) {
	case VPE_BUF_YUV422:		return VPE_DRV_YUV422;
	case VPE_BUF_YUV420_SP:		return VPE_DRV_YUV420_SP;
	case VPE_BUF_YUV420_SCE:	return VPE_DRV_YUV420_SCE;
	case VPE_BUF_YUV420_16X2:	return VPE_DRV_YUV420_16X2;
	case VPE_BUF_UNKNOWN:		return VPE_DRV_FMT_NONE;
	default:			return -1;
	}
}

static inline int vpe_dst_img_fmt(unsigned int t)
{
	switch (t) {
	case VPE_BUF_YUV422:		return VPE_DRV_YUV422;
	case VPE_BUF_YUV420_SP:		return VPE_DRV_YUV420_SP;
	case VPE_BUF_YUV420_SCE:	return VPE_DRV_YUV420_SCE;
	default:			return -1;
	}
}

/* ---- per-fd settings (ioctl) and the global ones ---- */

#define VPE_MASK_NUM		8

struct vpe_fd_state {
	unsigned char used;		/* a setting was made since release */
	unsigned char pipe_mode;
	unsigned char shp_en;
	unsigned char shp_tune_out;
	sharpen_param_t shp;
	unsigned char mrnr_en;
	mrnr_param_t mrnr;
	unsigned char mrnr_edge_map[4];
	unsigned char tmnr_en;
	tmnr_param_t tmnr;
	fd_tmnr_map_idx_t tmnr_map;
	fd_tmnr_buf_info_t tmnr_buf;
	int yuv_range;			/* sca_range_t; VPE_RANGE_DISABLE: from the job */
	int uv_swap;
	fd_sca_buf_info_t wk_buf;
	mask_win_t mask_win[VPE_MASK_NUM];
	mask_param_t mask_param[VPE_MASK_NUM];
	mask_mosaic_block_t mosaic;
	pat_img_sel_info_t pat_sel;

	/* TMNR runtime: the previous source, the next job's reference */
	unsigned int ref_pa;		/* 0: none yet */
	unsigned int ref_ddr;
	unsigned short ref_bg_w, ref_bg_h;
	int ref_fmt;
	void *ref_handle;		/* its em buffer reservation, or NULL */
};

struct vpe_flow_global {
	palette_config_t palette[VPE_DRV_PALETTE_MAX];
	sca_info_set_t sca;
	pat_img_info_t pat_img[MAX_VPE_PATTERN_COUNT];
};

static const sca_info_set_t vpe_sca_default = {
	.sca_param = {
		{ { 0, 0, 0, 64 }, { 0, 0, 0, 64 } },	/* 1.00x */
		{ { 0, 0, 3, 58 }, { 0, 0, 3, 58 } },	/* 1.25x */
		{ { 0, 0, 7, 50 }, { 0, 0, 7, 50 } },
		{ { 0, 0, 11, 42 }, { 0, 0, 11, 42 } },
		{ { 0, 1, 13, 36 }, { 0, 1, 13, 36 } },	/* 2.00x */
		{ { 0, 1, 15, 32 }, { 0, 1, 15, 32 } },
		{ { 0, 2, 15, 30 }, { 0, 2, 15, 30 } },
		{ { 0, 3, 15, 28 }, { 0, 3, 15, 28 } },
		{ { 0, 4, 15, 26 }, { 0, 4, 15, 26 } },	/* 3.00x */
		{ { 1, 4, 15, 24 }, { 1, 4, 15, 24 } },
		{ { 1, 5, 15, 22 }, { 1, 5, 15, 22 } },
		{ { 2, 7, 14, 18 }, { 2, 7, 14, 18 } },
		{ { 3, 8, 13, 16 }, { 3, 8, 13, 16 } },	/* 4.00x */
		{ { 4, 8, 13, 14 }, { 4, 8, 13, 14 } },	/* 5x */
		{ { 4, 9, 12, 14 }, { 4, 9, 12, 14 } },
		{ { 6, 9, 11, 12 }, { 6, 9, 11, 12 } },
		{ { 6, 9, 11, 12 }, { 6, 9, 11, 12 } },	/* 8x */
	},
};

static const sharpen_param_t vpe_shp_default = {
	.edge_weight_src_sel = 0,
	.edge_weight_th = 2,
	.edge_weight_gain = 175,
	.noise_level = 0,
	.noise_curve = { 50, 50, 50, 48, 47, 44, 39, 38, 37, 36, 35, 35, 35, 35, 35, 35, 35 },
	.blend_inv_gamma = 64,
	.edge_sharp_str1 = 10,
	.edge_sharp_str2 = 10,
	.flat_sharp_str = 5,
	.coring_th = 0,
	.bright_halo_clip = 96,
	.dark_halo_clip = 96,
};

static inline void vpe_fd_state_init(struct vpe_fd_state *s)
{
	int i;

	memset(s, 0, sizeof(*s));
	s->shp = vpe_shp_default;
	s->yuv_range = VPE_RANGE_DISABLE;
	s->pat_sel.index = VPE_PATTERN_SEL_DISABLE;
	for (i = 0; i < VPE_MASK_NUM; i++) {
		s->mask_win[i].mask_idx = i;
		s->mask_param[i].mask_idx = i;
	}
}

static inline void vpe_flow_global_init(struct vpe_flow_global *g)
{
	int i;

	memset(g, 0, sizeof(*g));
	g->sca = vpe_sca_default;
	for (i = 0; i < VPE_DRV_PALETTE_MAX; i++) {
		g->palette[i].idx = i;
		g->palette[i].pal_config_y = 0x10;	/* black */
		g->palette[i].pal_config_cb = 0x80;
		g->palette[i].pal_config_cr = 0x80;
	}
}

/*
 * The channel index of a TYPE_VPE fd, as the vendor computes it
 * (chip * engines * minors + engine * minors + minor), or -1.
 */
static inline int vpe_fd_index(unsigned int fd, unsigned int chips, unsigned int engines,
			       unsigned int minors)
{
	unsigned int chip = EM_FD_CHIP(fd), eng = EM_FD_ENGINE(fd), minor = EM_FD_MINOR(fd);

	if (EM_FD_TYPE(fd) != TYPE_VPE || chip >= chips || eng >= engines || minor >= minors)
		return -1;
	return (int)(chip * engines * minors + eng * minors + minor);
}

/* ---- job properties ---- */

struct vpe_flow_job {
	unsigned int src_fmt, sub_fmt;
	unsigned int src_x, src_y, src_w, src_h, src_bg_w, src_bg_h;
	unsigned int src2_w, src2_h;
	unsigned int src_type;		/* 0xff: not given */
	unsigned int dst_fmt;		/* 0xffffffff: not given */
	unsigned int dst_x, dst_y, dst_w, dst_h, dst_bg_w, dst_bg_h;
	unsigned int dst2_w, dst2_h;
	unsigned int feat;
	unsigned int hole_x, hole_y, hole_w, hole_h;
	unsigned int flip, rot;		/* vpd enums */
	int yuv_range;			/* -1: not given */
	unsigned int sub_yuv, sub_bg_w, sub_bg_h;
	int from_dec;			/* em gives sub_yuv, 0 or 1, to a decoder's pictures only */
	unsigned int sub_ratio;		/* the reduced copy's size against the picture, 256 = 1:1 */
};

/* reads the job's properties; returns 0, or -1 (msg says why) */
static inline int vpe_flow_parse(const struct video_property_t *p, unsigned int max,
				 struct vpe_flow_job *j, char *msg, int len)
{
	unsigned int i, v;

	memset(j, 0, sizeof(*j));
	j->src_type = 0xff;
	j->dst_fmt = 0xffffffff;
	j->yuv_range = -1;
	j->sub_ratio = 256;
	for (i = 0; i < max && p[i].id; i++) {
		v = p[i].value;
		switch (p[i].id) {
		case VPE_PROP_SRC_FMT:
			j->src_fmt = v & 0xff;
			j->sub_fmt = (v >> 8) & 0xff;
			break;
		case VPE_PROP_SRC_XY:	j->src_x = VPE_HI(v); j->src_y = VPE_LO(v); break;
		case VPE_PROP_SRC_DIM:	j->src_w = VPE_HI(v); j->src_h = VPE_LO(v); break;
		case VPE_PROP_SRC_BG_DIM: j->src_bg_w = VPE_HI(v); j->src_bg_h = VPE_LO(v); break;
		case VPE_PROP_SRC_DIM2:	j->src2_w = VPE_HI(v); j->src2_h = VPE_LO(v); break;
		case VPE_PROP_SRC_TYPE:	j->src_type = v & 0xff; break;
		case VPE_PROP_DST_FMT:	j->dst_fmt = v; break;
		case VPE_PROP_DST_XY:	j->dst_x = VPE_HI(v); j->dst_y = VPE_LO(v); break;
		case VPE_PROP_DST_DIM:	j->dst_w = VPE_HI(v); j->dst_h = VPE_LO(v); break;
		case VPE_PROP_DST_BG_DIM: j->dst_bg_w = VPE_HI(v); j->dst_bg_h = VPE_LO(v); break;
		case VPE_PROP_DST_DIM2:	j->dst2_w = VPE_HI(v); j->dst2_h = VPE_LO(v); break;
		case VPE_PROP_VPE_FEAT:	j->feat = v; break;
		case VPE_PROP_HOLE_XY:	j->hole_x = VPE_HI(v); j->hole_y = VPE_LO(v); break;
		case VPE_PROP_HOLE_DIM:	j->hole_w = VPE_HI(v); j->hole_h = VPE_LO(v); break;
		case VPE_PROP_FLIP_ROT:
			j->flip = (v >> 4) & 0xf;
			j->rot = v & 0xf;
			if (j->flip > 3 || j->rot > 2 || (j->flip && j->rot)) {
				snprintf(msg, len, "flip %u rotate %u", j->flip, j->rot);
				return -1;
			}
			break;
		case VPE_PROP_SUB_YUV:	j->sub_yuv = v & 0xff; j->from_dec = 1; break;
		case VPE_PROP_YUV_RANGE: j->yuv_range = (int)v; break;
		case VPE_PROP_SUB_BG_DIM: j->sub_bg_w = VPE_HI(v); j->sub_bg_h = VPE_LO(v); break;
		case VPE_PROP_SUB_YUV_FRAC:
			if (!VPE_LO(v)) {
				snprintf(msg, len, "sub_yuv_frac %#x", v);
				return -1;
			}
			j->sub_ratio = (VPE_HI(v) << 8) / VPE_LO(v);
			if (!j->sub_ratio)
				j->sub_ratio = 256;
			break;
		default:
			break;
		}
	}
	return 0;
}

/* the low-pass table entry for a scaling ratio (source / destination) */
static inline int vpe_sca_ratio_idx(unsigned int src, unsigned int dst)
{
	static const unsigned short r1000[VPE_SCA_RATIO_NUM] = {
		1000, 1250, 1500, 1750, 2000, 2250, 2500, 2750, 3000, 3250, 3500, 3750,
		4000, 5000, 6000, 7000, 8000 };
	unsigned int r;
	int i;

	if (!dst)
		return 0;
	r = src * 1000 / dst;
	for (i = VPE_SCA_RATIO_NUM - 1; i > 0; i--)
		if (r >= r1000[i])
			return i;
	return 0;
}

/* vpd/em yuv_range (or the ioctl's sca_range_t) to the kdrv conversion */
static inline enum vpe_drv_drt vpe_range_to_drt(int range)
{
	switch (range) {
	case VPE_RANGE_PC2TV:	return VPE_DRV_DRT_PC2TV;
	case VPE_RANGE_TV2PC:	return VPE_DRV_DRT_TV2PC;
	default:		return VPE_DRV_DRT_NONE;
	}
}

/*
 * A picture coordinate in the decoder's reduced copy: v * ratio / 256, as
 * the vendor's kflow_vpe (vpe_sca_data_transform_process: the sub_ratio
 * halfword times each value, >> 8).
 */
static inline unsigned short vpe_scale_dim(unsigned int v, unsigned int ratio, unsigned int align)
{
	v = v * ratio / 256;
	return (unsigned short)(v & ~(align - 1));
}

/* ---- privacy mask: a quadrilateral to four lines ---- */

#define VPE_SLOPE_INF		0x271000	/* a vertical edge (10000 << 8) */

/*
 * Orders the four points around the leftmost one (by the slope from it,
 * y down) and returns the lines between consecutive points, a*x + b*y + c
 * with a = y0 - y1, b = x1 - x0, c = x0*y1 - y0*x1. div: the points are
 * scaled by div/256 first (a mask set on the full picture applied to
 * the decoder's reduced copy, div its sub_ratio). Returns -1 for points that do not make a
 * convex quadrilateral.
 */
static inline int vpe_mask_lines(const mask_win_t *w, unsigned int div,
				 struct vpe_drv_mask_line *l)
{
	int x[4], y[4], ord[4], sl[4], i, j, k, l0 = 0, sign = 0;

	if (!div)
		div = 256;
	for (i = 0; i < 4; i++) {
		if (w->point[i].x < -16384 || w->point[i].x > 16384 ||
		    w->point[i].y < -16384 || w->point[i].y > 16384)
			return -1;
		x[i] = w->point[i].x * (int)div / 256;
		y[i] = w->point[i].y * (int)div / 256;
		if (x[i] < x[l0])
			l0 = i;
	}
	for (i = 0, k = 0; i < 4; i++) {
		if (i == l0)
			continue;
		if (x[i] == x[l0]) {
			if (y[i] == y[l0])
				return -1;
			sl[k] = y[i] > y[l0] ? VPE_SLOPE_INF : -VPE_SLOPE_INF;
		} else {
			sl[k] = (y[i] - y[l0]) * 256 / (x[i] - x[l0]);
		}
		ord[k++] = i;
	}
	/* three points: sort by slope */
	for (i = 0; i < 3; i++)
		for (j = i + 1; j < 3; j++)
			if (sl[j] < sl[i]) {
				int t = sl[i]; sl[i] = sl[j]; sl[j] = t;
				t = ord[i]; ord[i] = ord[j]; ord[j] = t;
			}
	if (sl[0] == sl[1] || sl[1] == sl[2])
		return -1;
	ord[3] = ord[2];
	ord[2] = ord[1];
	ord[1] = ord[0];
	ord[0] = l0;
	for (i = 0; i < 4; i++) {
		int a = ord[i], b = ord[(i + 1) & 3], cc = ord[(i + 2) & 3];
		long long cross = (long long)(x[b] - x[a]) * (y[cc] - y[b]) -
				  (long long)(y[b] - y[a]) * (x[cc] - x[b]);
		int s = cross > 0 ? 1 : cross < 0 ? -1 : 0;

		if (!s || (sign && s != sign))
			return -1;
		sign = s;
	}
	for (i = 0; i < 4; i++) {
		int a = ord[i], b = ord[(i + 1) & 3];

		l[i].a = (short)(y[a] - y[b]);
		l[i].b = (short)(x[b] - x[a]);
		l[i].c = x[a] * y[b] - y[a] * x[b];
		l[i].outside = w->mask_area == VPE_MASK_OUTSIDE;
	}
	return 0;
}

/* ---- TMNR: the ioctl's parameters to the kdrv job ---- */

static inline void vpe_tmnr_from_param(struct vpe_drv_tmnr_param *t, const tmnr_param_t *p)
{
	int i;

	t->luma_en = p->luma_dn_en;
	t->chroma_en = p->chroma_dn_en;
	t->fcs_en = p->tmnr_fcs_en;
	t->nr_str_y_3d = p->nr_str_y_3d;
	t->nr_str_y_2d = p->nr_str_y_2d;
	t->nr_str_c_3d = p->nr_str_c_3d;
	t->nr_str_c_2d = p->nr_str_c_2d;
	t->blur_str_y = p->blur_str_y;
	t->center_wzero_y_2d = p->center_wzero_y_2d_en;
	t->center_wzero_y_3d = p->center_wzero_y_3d_en;
	t->small_vibrat_supp_y = p->small_vibrat_supp_y_en;
	t->tsupp_th_y = p->avoid_residue_th_y;
	t->tsupp_th_c = p->avoid_residue_th_c;
	t->mtn_th_y[0] = (unsigned char)p->motion_level_th_y_k1;
	t->mtn_th_y[1] = (unsigned char)p->motion_level_th_y_k2;
	t->mtn_th_c[0] = (unsigned char)p->motion_level_th_c_k1;
	t->mtn_th_c[1] = (unsigned char)p->motion_level_th_c_k2;
	for (i = 0; i < 8; i++) {
		t->y_base[i] = (unsigned short)p->y_base[i];
		t->y_std[i] = (unsigned short)p->y_std[i];
		t->y_coefa[i] = (unsigned short)p->y_coefa[i];
		t->y_coefb[i] = (unsigned short)p->y_coefb[i];
		t->cb_mean[i] = (unsigned short)p->cb_mean[i];
		t->cb_std[i] = (unsigned short)p->cb_std[i];
		t->cr_mean[i] = (unsigned short)p->cr_mean[i];
		t->cr_std[i] = (unsigned short)p->cr_std[i];
	}
	memcpy(t->lut_y_3d_1, p->lut_y_3d_1_th, 4);
	memcpy(t->lut_y_3d_2, p->lut_y_3d_2_th, 4);
	memcpy(t->lut_y_2d, p->lut_y_2d_th, 4);
	memcpy(t->lut_c_3d, p->lut_c_3d_th, 4);
	memcpy(t->lut_c_2d, p->lut_c_2d_th, 4);
	t->fcs_str = p->tmnr_fcs_str;
	t->fcs_th = p->tmnr_fcs_th;
	t->dither_en = p->dithering_en;
	t->dither_y = p->dithering_bit_y;
	t->dither_u = p->dithering_bit_u;
	t->dither_v = p->dithering_bit_v;
	t->ycc_comp_mode = p->err_compensate;
}

/* the fd's stored reference fits this job (same picture geometry and format) */
static inline int vpe_tmnr_ref_ok(const struct vpe_fd_state *st, const struct vpe_drv_in_info *in)
{
	return st->ref_pa && st->ref_bg_w == in->bg.w && st->ref_bg_h == in->bg.h &&
	       st->ref_fmt == (int)in->fmt;
}

/* ---- pattern image (VPE_IOC_SET_PATTERN_IMAGE/_SEL) ---- */

/* the pattern selected for an fd, or NULL */
static inline const pat_img_info_t *vpe_pattern(const struct vpe_fd_state *st,
						const struct vpe_flow_global *g)
{
	const pat_img_info_t *pi;

	if (!st || st->pat_sel.index >= MAX_VPE_PATTERN_COUNT)
		return NULL;
	pi = &g->pat_img[st->pat_sel.index];
	return pi->buf_addr && pi->width && pi->height ? pi : NULL;
}

/*
 * Replaces the job's source by the pattern image and its window by the
 * selected part (in percent) of the frame. Returns 0, or -1 with msg.
 */
static inline int vpe_pattern_apply(const pat_img_sel_info_t *ps, const pat_img_info_t *pi,
				    struct vpe_drv_job_cfg *c, char *msg, int len)
{
	struct vpe_drv_in_info *in = &c->in;
	struct vpe_drv_out_info *o = &c->out[0];
	unsigned int a = (o->fmt == VPE_DRV_YUV420_SCE) ? 32 : 2, x, y, w, h;
	int fmt = vpe_src_img_fmt(pi->type);

	if (fmt < 0 || fmt == VPE_DRV_FMT_NONE) {
		snprintf(msg, len, "pattern %u: format %#x", ps->index, pi->type);
		return -1;
	}
	memset(in, 0, sizeof(*in));
	in->fmt = (enum vpe_drv_fmt)fmt;
	in->ddr_id = (unsigned char)pi->ddr_id;
	in->y_addr = (unsigned int)pi->buf_addr;	/* below 4 GiB: vpe_pa_ok() when set */
	in->bg.w = pi->width;
	in->bg.h = pi->height;
	if (ps->crop_en == VPE_PATTERN_CROP_ENABLE) {
		in->crop.x = ps->crop_x;
		in->crop.y = ps->crop_y;
		in->crop.w = ps->crop_w;
		in->crop.h = ps->crop_h;
	} else {
		in->crop.w = pi->width;
		in->crop.h = pi->height;
	}
	x = (o->bg.w * ps->x / 100) & ~(a - 1);
	y = (o->bg.h * ps->y / 100) & ~1u;
	w = (o->bg.w * ps->w / 100) & ~(a - 1);
	h = (o->bg.h * ps->h / 100) & ~1u;
	if (ps->x + ps->w == 100)
		x = o->bg.w - w;	/* flush right */
	if (ps->y + ps->h == 100)
		y = o->bg.h - h;
	if (w < 64 || h < 64) {
		snprintf(msg, len, "pattern %u: window %ux%u < 64x64", ps->index, w, h);
		return -1;
	}
	o->win.x = x;
	o->win.y = y;
	o->win.w = w;
	o->win.h = h;
	memset(&o->pip, 0, sizeof(o->pip));
	memset(&o->rlt, 0, sizeof(o->rlt));
	o->out_bg_sel = ps->bg_color_sel & 7;
	return 0;
}

/*
 * Bytes of a whole bg_w x bg_h picture in a raster format (the engine
 * addresses chroma from the frame size), 0 for the compressed ones (SCE,
 * Y-SCE, 420HEVC), whose length the flow does not know.
 */
static inline unsigned long long vpe_fmt_bytes(enum vpe_drv_fmt f, unsigned int w, unsigned int h)
{
	switch (f) {
	case VPE_DRV_YUV422:		return (unsigned long long)w * h * 2;
	case VPE_DRV_YUV420_SP:
	case VPE_DRV_YUV420_16X2:	return (unsigned long long)w * h * 3 / 2;
	default:			return 0;
	}
}

/* a picture at addr fits the buffer of size bytes (and below 4 GiB) */
static inline int vpe_buf_fits(enum vpe_drv_fmt f, unsigned int w, unsigned int h,
			       unsigned int addr, unsigned int size)
{
	unsigned long long n = vpe_fmt_bytes(f, w, h);

	return !n || (n <= size && (unsigned long long)addr + n <= 0x100000000ull);
}

/*
 * Builds the kdrv job of one em job. in/out: the job's buffer 0 (and
 * in1: buffer 1, the decoder's sub picture); fd state may be NULL.
 * Returns 0, or -1 with msg.
 */
static inline int vpe_flow_build(const struct vpe_flow_job *j, const struct video_buf_t *in0,
				 const struct video_buf_t *in1, const struct video_buf_t *out0,
				 const struct vpe_fd_state *st, const struct vpe_flow_global *g,
				 struct vpe_drv_job_cfg *c, char *msg, int len)
{
	struct vpe_drv_in_info *in = &c->in;
	struct vpe_drv_out_info *o = &c->out[0];
	const pat_img_info_t *pattern;
	unsigned int dfmt_t, keep, sw, sh, in_size = 0;
	int fmt, i, hi, vi;

	memset(c, 0, sizeof(*c));
	fmt = vpe_src_img_fmt(j->src_fmt);
	if (fmt < 0) {
		snprintf(msg, len, "source format %#x not supported", j->src_fmt);
		return -1;
	}
	if (fmt != VPE_DRV_FMT_NONE && (!in0 || !in0->addr_pa))
		fmt = VPE_DRV_FMT_NONE;		/* no source buffer: fill */
	in->fmt = (enum vpe_drv_fmt)fmt;
	if (in->fmt != VPE_DRV_FMT_NONE) {
		in->ddr_id = in0->ddr_id;
		in->y_addr = in0->addr_pa;
		in_size = in0->size;
		in->bg.w = j->src_bg_w;
		in->bg.h = j->src_bg_h;
		in->crop.x = j->src_x;
		in->crop.y = j->src_y;
		in->crop.w = j->src_w ? j->src_w : j->src_bg_w;
		in->crop.h = j->src_h ? j->src_h : j->src_bg_h;
		if (j->sub_yuv && in1 && in1->addr_pa) {
			/* the decoder's reduced copy */
			int sfmt = vpe_src_img_fmt(j->sub_fmt ? j->sub_fmt : j->src_fmt);

			if (sfmt < 0 || sfmt == VPE_DRV_FMT_NONE) {
				snprintf(msg, len, "sub-yuv format %#x", j->sub_fmt);
				return -1;
			}
			in->fmt = (enum vpe_drv_fmt)sfmt;
			in->ddr_id = in1->ddr_id;
			in->y_addr = in1->addr_pa;
			in_size = in1->size;
			in->bg.w = j->sub_bg_w ? j->sub_bg_w : vpe_scale_dim(j->src_bg_w, j->sub_ratio, 2);
			in->bg.h = j->sub_bg_h ? j->sub_bg_h : vpe_scale_dim(j->src_bg_h, j->sub_ratio, 2);
			in->crop.x = vpe_scale_dim(in->crop.x, j->sub_ratio, 2);
			in->crop.y = vpe_scale_dim(in->crop.y, j->sub_ratio, 2);
			in->crop.w = vpe_scale_dim(in->crop.w, j->sub_ratio, 8);
			in->crop.h = vpe_scale_dim(in->crop.h, j->sub_ratio, 2);
		}
		in->flip = (j->flip & 1 ? VPE_DRV_FLIP_V : 0) | (j->flip & 2 ? VPE_DRV_FLIP_H : 0);
		in->rot = j->rot == 1 ? VPE_DRV_ROT_CCW : j->rot == 2 ? VPE_DRV_ROT_CW :
			  VPE_DRV_ROT_NONE;
		/*
		 * Measured on the NT98332 board, whose frames are NV21: the
		 * decoder's plain picture (H.264) and its compressed reduced
		 * copy have their chroma the other way round, H.265's 16x2
		 * picture has not. A swap the fd asks for is on top of that.
		 */
		in->uv_swap = j->src_type == 0 ||
			      (j->from_dec && in->fmt != VPE_DRV_YUV420_16X2);
		if (st && st->uv_swap)
			in->uv_swap = j->from_dec ? !in->uv_swap : 1;
		if (in->fmt == VPE_DRV_YUV422)
			in->uv_swap = 0;
		if (st && st->yuv_range != VPE_RANGE_DISABLE)
			in->drt = vpe_range_to_drt(st->yuv_range);
		else if (j->yuv_range >= 0)
			in->drt = vpe_range_to_drt(j->yuv_range);
	}

	if (!out0 || !out0->addr_pa) {
		snprintf(msg, len, "no output buffer");
		return -1;
	}
	dfmt_t = j->dst_fmt != 0xffffffff ? j->dst_fmt : (unsigned int)out0->btype;
	fmt = vpe_dst_img_fmt(dfmt_t);
	if (fmt < 0) {
		snprintf(msg, len, "destination format %#x not supported", dfmt_t);
		return -1;
	}
	o->en = 1;
	o->fmt = (enum vpe_drv_fmt)fmt;
	o->ddr_id = out0->ddr_id;
	o->y_addr = out0->addr_pa;
	o->bg.w = j->dst_bg_w;
	o->bg.h = j->dst_bg_h;
	o->win.x = j->dst_x;
	o->win.y = j->dst_y;
	o->win.w = j->dst_w ? j->dst_w : j->dst_bg_w;
	o->win.h = j->dst_h ? j->dst_h : j->dst_bg_h;
	o->out_bg_sel = (j->feat >> 12) & 7;

	/* vpe_feat [11:8]: keep the source's aspect ratio inside the window */
	keep = (j->feat >> 8) & 0xf;
	if (keep && in->fmt != VPE_DRV_FMT_NONE && in->crop.w && in->crop.h) {
		unsigned int ww = o->win.w, wh = o->win.h;
		unsigned int fw = (wh * in->crop.w / in->crop.h) & ~3u;
		unsigned int fh = (ww * in->crop.h / in->crop.w) & ~1u;

		if (ww > fw) {
			o->win.w = fw;
			o->win.x += ((ww - fw) >> 1) & ~1u;
		} else if (wh > fh) {
			o->win.h = fh;
			o->win.y += ((wh - fh) >> 1) & ~1u;
		}
	}

	/* a hole (frame coordinates) inside the window */
	if (j->hole_w && j->hole_h && j->hole_x >= o->win.x && j->hole_y >= o->win.y) {
		o->pip.x = j->hole_x - o->win.x;
		o->pip.y = j->hole_y - o->win.y;
		o->pip.w = j->hole_w;
		o->pip.h = j->hole_h;
	}

	/* a pattern image selected for the fd replaces the source and window */
	pattern = vpe_pattern(st, g);
	if (pattern && vpe_pattern_apply(&st->pat_sel, pattern, c, msg, len))
		return -1;
	if (pattern)
		in_size = pattern->buf_size;

	/*
	 * The engine reads and writes whole frames' planes: they fit their
	 * buffers (a pattern image set without its size is taken as it is).
	 */
	if (in->fmt != VPE_DRV_FMT_NONE && !(pattern && !in_size) &&
	    !vpe_buf_fits(in->fmt, in->bg.w, in->bg.h, in->y_addr, in_size)) {
		snprintf(msg, len, "source %ux%u fmt %d past its buffer 0x%x+%u", in->bg.w,
			 in->bg.h, in->fmt, in->y_addr, in_size);
		return -1;
	}
	if (!vpe_buf_fits(o->fmt, o->bg.w, o->bg.h, o->y_addr, out0->size)) {
		snprintf(msg, len, "frame %ux%u fmt %d past its buffer 0x%x+%u", o->bg.w,
			 o->bg.h, o->fmt, o->y_addr, out0->size);
		return -1;
	}

	/* scaler filters from the ratio */
	sw = in->rot ? in->crop.h : in->crop.w;
	sh = in->rot ? in->crop.w : in->crop.h;
	hi = vpe_sca_ratio_idx(sw, o->win.w);
	vi = vpe_sca_ratio_idx(sh, o->win.h);
	o->sca_y_luma_algo = g->sca.sca_y_luma_algo_en & 3;
	o->sca_x_luma_algo = g->sca.sca_x_luma_algo_en & 3;
	o->sca_y_chroma_algo = g->sca.sca_y_chroma_algo_en & 3;
	o->sca_x_chroma_algo = g->sca.sca_x_chroma_algo_en & 3;
	for (i = 0; i < VPE_DRV_LPF_TAPS; i++) {
		o->lpf_h[i] = g->sca.sca_param[hi].sca_ceffH[i];
		o->lpf_v[i] = g->sca.sca_param[vi].sca_ceffV[i];
	}

	for (i = 0; i < VPE_DRV_PALETTE_MAX; i++) {
		c->palette[i].pal_y = g->palette[i].pal_config_y;
		c->palette[i].pal_cb = g->palette[i].pal_config_cb;
		c->palette[i].pal_cr = g->palette[i].pal_config_cr;
	}

	if (st && in->fmt != VPE_DRV_FMT_NONE) {
		if (st->shp_en) {
			const sharpen_param_t *s = &st->shp;

			c->shp.en = 1;
			c->shp.tune_out = st->shp_tune_out;
			c->shp.edge_weight_src_sel = s->edge_weight_src_sel;
			c->shp.edge_weight_th = s->edge_weight_th;
			c->shp.edge_weight_gain = s->edge_weight_gain;
			c->shp.noise_level = s->noise_level;
			memcpy(c->shp.noise_curve, s->noise_curve, sizeof(c->shp.noise_curve));
			c->shp.blend_inv_gamma = s->blend_inv_gamma;
			c->shp.edge_sharp_str1 = s->edge_sharp_str1;
			c->shp.edge_sharp_str2 = s->edge_sharp_str2;
			c->shp.flat_sharp_str = s->flat_sharp_str;
			c->shp.coring_th = s->coring_th;
			c->shp.bright_halo_clip = s->bright_halo_clip;
			c->shp.dark_halo_clip = s->dark_halo_clip;
		}
		if (st->mrnr_en) {
			c->mrnr.en = 1;
			c->mrnr.t_cb_edge_detection = st->mrnr.t_cb_edge_detection & 0x3ff;
			c->mrnr.t_cr_edge_detection = st->mrnr.t_cr_edge_detection & 0x3ff;
			memcpy(c->mrnr.t_y_edge_smoothing, st->mrnr.t_y_edge_smoothing,
			       sizeof(c->mrnr.t_y_edge_smoothing));
			c->mrnr.nr_strength_y[0] = st->mrnr.nr_strength_y[0];
			c->mrnr.nr_strength_y[1] = st->mrnr.nr_strength_y[1];
			c->mrnr.nr_strength_c = st->mrnr.nr_strength_c;
		}
		if (st->tmnr_en && !pattern && st->tmnr_buf.pbuf_addr && st->tmnr_buf.pbuf_size) {
			struct vpe_drv_tmnr_param *t = &c->tmnr;

			vpe_tmnr_from_param(t, &st->tmnr);
			t->en = 1;
			t->mtn_addr = (unsigned int)st->tmnr_buf.pbuf_addr;	/* vpe_pa_ok() when set */
			t->mtn_size = st->tmnr_buf.pbuf_size;
			t->map_en = st->tmnr_map.map_en ? 1 : 0;
			t->map_ch = (unsigned char)st->tmnr_map.map_idx;
			t->ref_compress = in->fmt == VPE_DRV_YUV420_SCE;
			if (vpe_tmnr_ref_ok(st, in)) {
				t->refr_addr = st->ref_pa;
			} else {
				/* no reference yet: the source, no temporal filtering */
				t->src_as_ref = 1;
				t->out_spec_filter = 3;
				t->nr_str_y_3d = t->nr_str_y_2d = 0;
				t->nr_str_c_3d = t->nr_str_c_2d = 0;
			}
		}
		if (!pattern) {
			unsigned int div = j->sub_yuv && in1 && in1->addr_pa ? j->sub_ratio : 256;

			c->mask.mosaic_blk_w = (unsigned char)st->mosaic.mosaic_blkw;
			c->mask.mosaic_blk_h = (unsigned char)st->mosaic.mosaic_blkh;
			for (i = 0; i < VPE_MASK_NUM; i++) {
				const mask_win_t *mw = &st->mask_win[i];
				const mask_param_t *mp = &st->mask_param[i];
				struct vpe_drv_mask_win *m = &c->mask.win[i];

				if (!mw->enable || vpe_mask_lines(mw, div, m->line))
					continue;
				m->en = 1;
				m->mosaic_en = mp->mosaic_en ? 1 : 0;
				m->pal_sel = (unsigned char)(mp->pal_sel & 7);
				m->area = (unsigned char)mw->mask_area;
				m->alpha = (unsigned short)(mp->alpha > 256 ? 256 : mp->alpha);
			}
		}
	}
	return 0;
}

/* ---- VPE_IOC_GET_HW_SPEC_INFO ---- */

/* the tables are kdrv_vpe's (vpe_drv_sca_get_src_align_tab and _dst_) */
static inline int vpe_hw_info(vpe_hw_info_t *h, const struct vpe_drv_src_align_info *stab,
			      int sn, const struct vpe_drv_dst_align_info *dtab, int dn)
{
	const struct vpe_drv_src_align_info *sa = NULL;
	const struct vpe_drv_dst_align_info *da = NULL;
	int f, i;

	memset(&h->src, 0, sizeof(h->src));
	memset(&h->dst, 0, sizeof(h->dst));
	h->src_valid = h->dst_valid = 0;
	f = vpe_src_img_fmt(h->src_fmt);
	for (i = 0; f >= 0 && stab && i < sn; i++)
		if ((int)stab[i].fmt == f)
			sa = &stab[i];
	if (sa) {
		h->src_valid = 1;
		h->src.bg_w = sa->bg.w;
		h->src.bg_h = sa->bg.h;
		if (h->feature & VPE_FEATURE_ROT) {
			/* rotated: as the vendor reports it (bg_h and h from the widths) */
			h->src.min_w = h->src.min_h = 64;
			h->src.max_w = h->src.max_h = 4096;
			h->src.bg_h = sa->bg.w;
			h->src.x = sa->crop.y;
			h->src.y = sa->crop.x;
			h->src.w = sa->crop.w;
			h->src.h = sa->crop.w;
		} else {
			h->src.min_w = h->src.min_h = 64;
			h->src.max_w = h->src.max_h = 8192;
			h->src.x = sa->crop.x;
			h->src.y = sa->crop.y;
			h->src.w = sa->crop.w;
			h->src.h = sa->crop.h;
		}
	}
	f = vpe_dst_img_fmt(h->dst_fmt);
	for (i = 0; f >= 0 && dtab && i < dn; i++)
		if ((int)dtab[i].fmt == f)
			da = &dtab[i];
	if (da) {
		h->dst_valid = 1;
		h->dst.min_w = h->dst.min_h = 64;
		h->dst.max_w = h->dst.max_h = 8192;
		h->dst.bg_w = da->bg.w;
		h->dst.bg_h = da->bg.h;
		h->dst.x = da->dest.x;
		h->dst.y = da->dest.y;
		h->dst.w = da->dest.w;
		h->dst.h = da->dest.h;
		h->dst.hole_x = da->hole.x;
		h->dst.hole_y = da->hole.y;
		h->dst.hole_w = da->hole.w;
		h->dst.hole_h = da->hole.h;
	}
	return 1;
}

#endif /* _VPE_FLOW_LOGIC_H_ */
