/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_kflow_vpe (NA51068): the hardware-independent part. em job
 * properties to a VPE321 job (struct vpe321_config_s, the SDK's GPL
 * vpe321_drv.h), the per-fd settings of /dev/kflow_vpe (the SDK's GPL
 * vpe_ioctl.h), the hardware information. Built into the module and, on
 * the host, into tests/kflow_vpe68_test.c.
 *
 * Written from the behaviour of the vendor's kflow_vpe.ko 1.1.19: the jobs
 * it hands vpe321_drv were recorded (open_vpe321_drv dbg=2 under the stock
 * kflow_vpe, tests/kflow_vpe68_selftest's em jobs) and this builds the
 * same ones; see ../docs/vpe321.md. The IQ defaults are the SDK's GPL
 * iq_param headers (k_flow/source/kflow_videoprocess/vpe/iq_param,
 * Novatek). The property parsing and the per-fd layout follow
 * ../../na51103/kflow_vpe (same project).
 */
#ifndef VPE68_FLOW_H
#define VPE68_FLOW_H

#ifdef __KERNEL__
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/errno.h>
#else
#include <errno.h>
#endif
#include <kflow_common/em.h>
#include <kdrv_videoprocess/vpe321_drv.h>
#include <kflow_videoprocess/vpe_ioctl.h>

#define VPE68_HI(v)	((unsigned int)(v) >> 16)
#define VPE68_LO(v)	((unsigned int)(v) & 0xffff)
#define VPE68_MASKS	8
#define VPE68_PALETTE	8

/* ---- per-fd settings and the global ones ---- */

struct vpe68_fd {
	unsigned char used;
	unsigned char pipe_mode;
	unsigned char shp_en;
	unsigned char shp_out_sel;
	sharpen_param_t shp;
	edgesmooth_param_t es;		/* es.edge_smooth_en: on */
	unsigned char es_out_sel;
	unsigned char mrnr_en;
	mrnr_param_t mrnr;
	unsigned char tmnr_en;
	tmnr_param_t tmnr;
	fd_tmnr_map_idx_t tmnr_map;
	fd_tmnr_buf_info_t tmnr_buf;
	int yuv_range;			/* sca_range_t */
	fd_sca_buf_info_t wk_buf;
	mask_win_t mask_win[VPE68_MASKS];
	mask_param_t mask_param[VPE68_MASKS];
	mask_bitmap_t mask_bitmap;
	mask_mosaic_block_t mosaic;
	unsigned char mask_set;		/* a mask command was given: the fd's own masks */
	int mask_line[VPE68_MASKS][4][3];	/* a, b, c of a window's lines, kept */
	pat_img_sel_info_t pat_sel;
	unsigned char md_en;
	md_win_size_t md_win;
	md_buf_info_t md_buf;
	md_lv_vplane_info_t md_vplane;
	unsigned int md_param[MD_LV_MAX][VPE_IOC_MD_PARAM_MAX];	/* globals in [0] */
	unsigned int md_scene, md_tamper;	/* the last job's MD status */

	/* MD runtime (the vendor's md_setting_t) */
	unsigned int md_frame;			/* MD jobs: md2_upd_on every TIME_PERIOD */
	unsigned char md_clr;			/* PARAM_RST: the next job clears */
	md_region_info_t md_region;		/* the last finished job's windows */

	/* TMNR runtime: the previous source, the next job's reference */
	unsigned int ref_pa;
	unsigned short ref_w, ref_h;
	void *ref_handle;
	unsigned char mtn_init, mtn_r, mtn_w;	/* the motion buffers' turn */
};

struct vpe68_global {
	palette_config_t palette[VPE68_PALETTE];
	sca_info_set_t sca;
	pat_img_info_t pat_img[MAX_VPE_PATTERN_COUNT];
};

struct vpe68_ctx {
	unsigned int chips, engines, minors;
	struct vpe68_fd *fd;
	struct vpe68_global g;
};

/* the SDK's IQ defaults (iq_param/vpe_iq_def_*.h) */
static const sharpen_param_t vpe68_shp_def = {
	.edge_weight_src_sel = 0, .edge_weight_th = 2, .edge_weight_gain = 175,
	.noise_level = 0,
	.noise_curve = { 50, 50, 50, 48, 47, 44, 39, 38, 37, 36, 35, 35, 35, 35, 35, 35, 35 },
	.blend_inv_gamma = 64, .edge_sharp_str1 = 10, .edge_sharp_str2 = 10,
	.flat_sharp_str = 5, .coring_th = 0, .bright_halo_clip = 96, .dark_halo_clip = 96,
};

static const edgesmooth_param_t vpe68_es_def = {
	.edge_smooth_en = 1, .edge_smooth_y_edeng_th_lo = 10, .edge_smooth_y_edeng_th_hi = 70,
	.edge_smooth_y_ew_lo = 2, .edge_smooth_y_ew_hi = 32, .edge_smooth_y_edi_th = 31,
	.edge_smooth_y_ds_str = 5,
};

/* the edge-directed smoothing filter for each strength 0..7: fa, fb, fc */
static const unsigned char vpe68_es_str[8][3] = {
	{ 0, 0, 16 }, { 0, 1, 14 }, { 0, 2, 12 }, { 0, 3, 10 },
	{ 0, 4, 8 }, { 1, 4, 6 }, { 2, 4, 4 }, { 3, 3, 4 },
};

static const mrnr_param_t vpe68_mrnr_def = {
	.t_y_edge_detection = { { 161, 322, 483, 447, 419, 320, 195, 130 },
				{ 108, 215, 308, 272, 246, 185, 125, 100 } },
	.t_cb_edge_detection = 249, .t_cr_edge_detection = 249,
	.t_y_edge_smoothing = { { 66, 132, 161, 149, 140, 107, 80, 53 },
				{ 44, 88, 103, 91, 82, 62, 51, 41 } },
	.t_cb_edge_smoothing = 153, .t_cr_edge_smoothing = 153,
	.nr_strength_y = { 0, 0 }, .nr_strength_c = 10,
};

static const tmnr_param_t vpe68_tmnr_def = {
	.luma_dn_en = 1, .chroma_dn_en = 1, .tmnr_fcs_en = 0,
	.nr_str_y_3d = 8, .nr_str_y_2d = 16, .nr_str_c_3d = 16, .nr_str_c_2d = 16,
	.blur_str_y = 1, .center_wzero_y_2d_en = 1, .center_wzero_y_3d_en = 1,
	.small_vibrat_supp_y_en = 0, .avoid_residue_th_y = 2, .avoid_residue_th_c = 1,
	.y_base = { 146, 147, 107, 110, 102, 104, 104, 104 },
	.motion_level_th_y_k1 = 8, .motion_level_th_y_k2 = 8,
	.motion_level_th_c_k1 = 8, .motion_level_th_c_k2 = 8,
	.y_coefa = { 5, 5, 5, 5, 5, 5, 5, 5 },
	.y_coefb = { 27, 27, 20, 12, 7, 10, 10, 10 },
	.y_std = { 20, 70, 70, 70, 70, 50, 28, 18 },
	.cb_mean = { 33, 33, 34, 32, 29, 28, 28, 28 },
	.cb_std = { 10, 9, 10, 10, 9, 9, 9, 9 },
	.cr_mean = { 23, 23, 25, 23, 20, 20, 21, 21 },
	.cr_std = { 7, 7, 8, 7, 7, 7, 7, 7 },
	.lut_y_3d_1_th = { 11, 33, 55, 77 }, .lut_y_3d_2_th = { 40, 14, 7, 3 },
	.lut_y_2d_th = { 11, 33, 55, 77 }, .lut_c_3d_th = { 37, 19, 11, 7 },
	.lut_c_2d_th = { 11, 33, 55, 77 },
	.tmnr_fcs_str = 4, .tmnr_fcs_th = 32,
	.dithering_en = 1, .dithering_bit_y = 2, .dithering_bit_u = 1, .dithering_bit_v = 1,
	.err_compensate = 1,
};

/* scaler low-pass taps by ratio 1.00x .. 8.00x (SCA_COEFF_PARAM_T_DEF) */
static const signed char vpe68_sca_def[17][4] = {
	{ 0, 0, 0, 64 }, { 0, 0, 3, 58 }, { 0, 0, 7, 50 }, { 0, 0, 11, 42 },
	{ 0, 1, 13, 36 }, { 0, 1, 15, 32 }, { 0, 2, 15, 30 }, { 0, 3, 15, 28 },
	{ 0, 4, 15, 26 }, { 1, 4, 15, 24 }, { 1, 5, 15, 22 }, { 2, 7, 14, 18 },
	{ 3, 8, 13, 16 }, { 4, 8, 13, 14 }, { 4, 9, 12, 14 }, { 6, 9, 11, 12 },
	{ 6, 9, 11, 12 },
};
static const unsigned short vpe68_sca_ratio[17] = {
	1000, 1250, 1500, 1750, 2000, 2250, 2500, 2750, 3000, 3250, 3500, 3750,
	4000, 5000, 6000, 7000, 8000,
};

/* the background / mask palette the vendor starts with (Y, Cb, Cr) */
static const unsigned char vpe68_pal_def[VPE68_PALETTE][3] = {
	{ 16, 128, 128 }, { 235, 128, 128 }, { 82, 90, 240 }, { 41, 240, 110 },
	{ 210, 16, 146 }, { 81, 91, 81 }, { 81, 91, 161 }, { 105, 203, 63 },
};

/*
 * MD parameters: the vendor's defaults (kflow_vpe's parameter store);
 * the global ones are kept in level 0
 */
static inline int vpe68_md_global(unsigned int id)
{
	return id < VPE_IOC_MD_PARAM_LVL_ALPHA;
}

static inline void vpe68_md_defaults(struct vpe68_fd *f)
{
	static const unsigned int lv[VPE_IOC_MD_PARAM_MAX] = {
		[VPE_IOC_MD_PARAM_LVL_ALPHA] = 32,
		[VPE_IOC_MD_PARAM_LVL_ONE_MIN_ALPHA] = 0x7fe0,
		[VPE_IOC_MD_PARAM_LVL_INIT_WEIGHT] = 32,
		[VPE_IOC_MD_PARAM_LVL_TB] = 25,
		[VPE_IOC_MD_PARAM_LVL_SIGMA] = 25,
		[VPE_IOC_MD_PARAM_LVL_TG] = 9,
		[VPE_IOC_MD_PARAM_LVL_PRUNE] = 56,
		[VPE_IOC_MD_PARAM_LVL_LUMA_DIFF_THRES] = 150,
		[VPE_IOC_MD_PARAM_LVL_TEXT_DIFF_THRES] = 100,
		[VPE_IOC_MD_PARAM_LVL_TEXT_THRES] = 50,
		[VPE_IOC_MD_PARAM_LVL_TEXT_RATIO_THRES] = 100,
		[VPE_IOC_MD_PARAM_LVL_GM_MD2_THRES] = 50,
	};
	int l;

	for (l = 0; l < MD_LV_MAX; l++)
		memcpy(f->md_param[l], lv, sizeof(lv));
	f->md_param[0][VPE_IOC_MD_PARAM_TYPE] = 1;
	f->md_param[0][VPE_IOC_MD_PARAM_TIME_PERIOD] = 5;
	f->md_param[0][VPE_IOC_MD_PARAM_DXDY] = 8192 / (32 * 32);
	f->md_param[0][VPE_IOC_MD_PARAM_TBG] = 0x7332;
	f->md_param[0][VPE_IOC_MD_PARAM_SCENE_CHANGE_THRES] = 64;
	f->md_param[0][VPE_IOC_MD_PARAM_TAMPER_TYPE] = VPE_IOC_MD_TAMPER_TYPE_EDGE;
	f->md_param[0][VPE_IOC_MD_PARAM_TAMPER_EDGE_TEXT_THRES] = 50;
	f->md_param[0][VPE_IOC_MD_PARAM_TAMPER_EDGE_WIN_THRES] = 60;
	f->md_param[0][VPE_IOC_MD_PARAM_TAMPER_AVG_TEXT_THRES] = 80;
	f->md_param[0][VPE_IOC_MD_PARAM_TAMPER_AVG_WIN_THRES] = 70;
}

static inline void vpe68_fd_init(struct vpe68_fd *f)
{
	int i;

	memset(f, 0, sizeof(*f));
	f->shp_en = 1;
	f->shp = vpe68_shp_def;
	f->es = vpe68_es_def;
	f->mrnr = vpe68_mrnr_def;
	f->tmnr = vpe68_tmnr_def;
	f->yuv_range = VPE_RANGE_DISABLE;
	f->mosaic.mosaic_blkw = 8;
	f->mosaic.mosaic_blkh = 8;
	for (i = 0; i < VPE68_MASKS; i++)
		f->mask_param[i].alpha = 256;
	f->pat_sel.index = VPE_PATTERN_SEL_DISABLE;
	f->md_win.width = 32;
	f->md_win.height = 32;
	vpe68_md_defaults(f);
}

/* the settings an fd starts with (initialised once, then read only) */
static inline const struct vpe68_fd *vpe68_fd_default(void)
{
	static struct vpe68_fd def;
	static int done;

	if (!done) {
		vpe68_fd_init(&def);
		done = 1;
	}
	return &def;
}

static inline void vpe68_global_init(struct vpe68_global *g)
{
	int i;

	memset(g, 0, sizeof(*g));
	for (i = 0; i < VPE68_PALETTE; i++) {
		g->palette[i].idx = i;
		g->palette[i].pal_config_y = vpe68_pal_def[i][0];
		g->palette[i].pal_config_cb = vpe68_pal_def[i][1];
		g->palette[i].pal_config_cr = vpe68_pal_def[i][2];
	}
	for (i = 0; i < 17; i++) {
		sca_param_t *p = &g->sca.sca_1000x_param + i;

		memcpy(p->sca_ceffH, vpe68_sca_def[i], 4);
		memcpy(p->sca_ceffV, vpe68_sca_def[i], 4);
	}
}

/* the fd's index: chip * engines * minors + engine * minors + minor */
static inline struct vpe68_fd *vpe68_ctx_fd(struct vpe68_ctx *c, int fd)
{
	unsigned int chip = ((unsigned int)fd >> 16) & 0xf;
	unsigned int eng = ((unsigned int)fd >> 8) & 0xff;
	unsigned int minor = (unsigned int)fd & 0xff;

	if (!c->fd || ((unsigned int)fd >> 24) != TYPE_VPE || chip >= c->chips ||
	    eng >= c->engines || minor >= c->minors)
		return NULL;
	return &c->fd[(chip * c->engines + eng) * c->minors + minor];
}

/*
 * A mask window's four points to four lines a*x + b*y + c, as the
 * vendor's mask_corner_sorting(): the leftmost point (the first of equal
 * ones), the others by their slope from it ((dy << 8) / dx, a vertical
 * edge +-10000 << 8) from the largest down, the lines between consecutive
 * points: a = y0 - y1, b = x1 - x0, c = x0 * y1 - y0 * x1. -1 (and the
 * lines left as they were) for two equal slopes or a quadrilateral that
 * is not convex.
 */
static inline int vpe68_mask_lines(const mask_point_t *pt, int l[4][3])
{
	int x[4], y[4], sl[3], ix[3], ord[4], i, k = 0, left = 0;
	long long d1, d2, d3;

	for (i = 0; i < 4; i++) {
		x[i] = pt[i].x;
		y[i] = pt[i].y;
	}
	for (i = 1; i < 4; i++)
		if (x[i] < x[left])
			left = i;
	for (i = 0; i < 4; i++) {
		if (i == left)
			continue;
		if (x[i] == x[left]) {
			if (y[i] == y[left])
				return -1;
			sl[k] = y[i] > y[left] ? 0x271000 : -0x271000;
		} else {
			sl[k] = (y[i] - y[left]) * 256 / (x[i] - x[left]);	/* vendor: 32 bits */
		}
		ix[k++] = i;
	}
	/* vendor: the slopes compared before they are sorted */
	if (sl[0] == sl[1] || sl[1] == sl[2])
		return -1;
	{	/* insertion, largest first */
		int s2[3], i2[3], n = 0, j, m;

		for (i = 0; i < 3; i++) {
			for (j = 0; j < n && !(sl[i] > s2[j]); j++)
				;
			for (m = n; m > j; m--) {
				s2[m] = s2[m - 1];
				i2[m] = i2[m - 1];
			}
			s2[j] = sl[i];
			i2[j] = ix[i];
			n++;
		}
		ord[0] = left;
		ord[1] = i2[0];
		ord[2] = i2[1];
		ord[3] = i2[2];
	}
	/* vendor: refused when triangle (0, 1, 3) is larger than (0, 1, 2) and (0, 2, 3) */
	d1 = (long long)x[ord[0]] * y[ord[1]] - (long long)y[ord[0]] * x[ord[1]] +
	     (long long)x[ord[1]] * y[ord[2]] - (long long)y[ord[1]] * x[ord[2]] +
	     (long long)x[ord[2]] * y[ord[0]] - (long long)y[ord[2]] * x[ord[0]];
	d2 = (long long)x[ord[0]] * y[ord[2]] - (long long)y[ord[0]] * x[ord[2]] +
	     (long long)x[ord[2]] * y[ord[3]] - (long long)y[ord[2]] * x[ord[3]] +
	     (long long)x[ord[3]] * y[ord[0]] - (long long)y[ord[3]] * x[ord[0]];
	d3 = (long long)x[ord[0]] * y[ord[1]] - (long long)y[ord[0]] * x[ord[1]] +
	     (long long)x[ord[1]] * y[ord[3]] - (long long)y[ord[1]] * x[ord[3]] +
	     (long long)x[ord[3]] * y[ord[0]] - (long long)y[ord[3]] * x[ord[0]];
	if (d1 < 0)
		d1 = -d1;
	if (d2 < 0)
		d2 = -d2;
	if (d3 < 0)
		d3 = -d3;
	if (d3 > d1 + d2)
		return -1;
	for (i = 0; i < 4; i++) {
		int a = ord[i], b = ord[(i + 1) & 3];

		l[i][0] = y[a] - y[b];
		l[i][1] = x[b] - x[a];
		l[i][2] = x[a] * y[b] - y[a] * x[b];
	}
	return 0;
}

/* ---- em job properties ---- */

struct vpe68_job {
	unsigned int src_fmt;
	unsigned int src_x, src_y, src_w, src_h, src_bg_w, src_bg_h;
	unsigned int src_type;		/* 0xff: not given */
	unsigned int dst_fmt;		/* 0xffffffff: not given */
	unsigned int dst_x, dst_y, dst_w, dst_h, dst_bg_w, dst_bg_h;
	unsigned int dst2_x, dst2_y, dst2_w, dst2_h;
	unsigned int src2_x, src2_y, src2_w, src2_h;	/* the second picture's part */
	unsigned int feat;
	unsigned int hole_x, hole_y, hole_w, hole_h;
	unsigned int flip, rot;
	int yuv_range;			/* -1: not given */
};

/* vpd buffer type to the VPE321 source / destination type; -1 unsupported */
static inline int vpe68_src_type(unsigned int t)
{
	switch (t) {
	case 0x10: return SRC_TYPE_YUV420;
	case 0x11: return SRC_TYPE_SCE_YUV420;
	case 0x12: return SRC_TYPE_YUV420_MB;
	case 0x13: return SRC_TYPE_HEVC;
	case 0x14: return SRC_TYPE_MCP100;
	case 0x20: return SRC_TYPE_YUV422;
	case 0x21: return SRC_TYPE_SCE_YUV422;
	case 0x22: return SRC_TYPE_YUV422_MB;
	default: return -1;
	}
}

static inline int vpe68_dst_type(unsigned int t)
{
	switch (t) {
	case 0x10: return DES_TYPE_YUV420;
	case 0x11: return DES_TYPE_SCE_YUV420;
	case 0x12: return DES_TYPE_YUV420_MB;
	case 0x20: return DES_TYPE_YUV422;
	case 0x21: return DES_TYPE_SCE_YUV422;
	case 0x22: return DES_TYPE_YUV422_MB;
	default: return -1;
	}
}

/* reads the job's properties (the vendor's checks); 0 or -1 (msg says why) */
static inline int vpe68_parse(const struct video_property_t *p, unsigned int max,
			      struct vpe68_job *j, char *msg, int len)
{
	unsigned int i, v;

	memset(j, 0, sizeof(*j));
	j->src_type = 0xff;
	j->dst_fmt = 0xffffffff;
	j->yuv_range = -1;
	for (i = 0; i < max && p[i].id; i++) {
		v = p[i].value;
		switch (p[i].id) {
		case 0x001:
			if (vpe68_src_type(v) < 0)
				goto bad;
			j->src_fmt = v;
			break;
		case 0x002: j->src_x = VPE68_HI(v); j->src_y = VPE68_LO(v); break;
		case 0x003:
			j->src_w = VPE68_HI(v); j->src_h = VPE68_LO(v);
			if (!j->src_w || !j->src_h)
				goto bad;
			break;
		case 0x004:
			j->src_bg_w = VPE68_HI(v); j->src_bg_h = VPE68_LO(v);
			if (!j->src_bg_w || !j->src_bg_h)
				goto bad;
			break;
		case 0x005: j->src2_x = VPE68_HI(v); j->src2_y = VPE68_LO(v); break;
		case 0x006:
			j->src2_w = VPE68_HI(v); j->src2_h = VPE68_LO(v);
			if (!j->src2_w || !j->src2_h)
				goto bad;
			break;
		case 0x104: j->dst2_x = VPE68_HI(v); j->dst2_y = VPE68_LO(v); break;
		case 0x007: j->src_type = v & 0xff; break;
		case 0x100:
			if (vpe68_dst_type(v) < 0)
				goto bad;
			j->dst_fmt = v;
			break;
		case 0x101: j->dst_x = VPE68_HI(v); j->dst_y = VPE68_LO(v); break;
		case 0x102:
			j->dst_w = VPE68_HI(v); j->dst_h = VPE68_LO(v);
			if (!j->dst_w || !j->dst_h)
				goto bad;
			break;
		case 0x103:
			j->dst_bg_w = VPE68_HI(v); j->dst_bg_h = VPE68_LO(v);
			if (!j->dst_bg_w || !j->dst_bg_h)
				goto bad;
			break;
		case 0x105:
			j->dst2_w = VPE68_HI(v); j->dst2_h = VPE68_LO(v);
			if (!j->dst2_w || !j->dst2_h)
				goto bad;
			break;
		case 0x300: j->feat = v; break;
		case 0x301: j->hole_x = VPE68_HI(v); j->hole_y = VPE68_LO(v); break;
		case 0x302:
			j->hole_w = VPE68_HI(v); j->hole_h = VPE68_LO(v);
			if (!j->hole_w || !j->hole_h)
				goto bad;
			break;
		case 0x403:
			j->flip = (v & 0xff) >> 4;
			j->rot = v & 0xf;
			if (j->flip > 3 || j->rot > 2 || (j->flip && j->rot))
				goto bad;
			break;
		case 0x512:
			if (v > 2)
				goto bad;
			j->yuv_range = v == 1 ? VPE_RANGE_PC2TV : v == 2 ? VPE_RANGE_TV2PC : 0;
			break;
		case 0x513:
			if (!VPE68_HI(v) || !VPE68_LO(v))
				goto bad;
			break;
		default:
			break;
		}
		continue;
bad:
		snprintf(msg, len, "property %#x = %#x", p[i].id, v);
		return -1;
	}
	return 0;
}

/* ---- alignment the vendor checks (its per-format tables) ---- */

struct vpe68_align { unsigned short x, y, w, h; };

/* source frame and window, per vpe321_src_type_t */
static inline int vpe68_src_align(int t, struct vpe68_align *bg, struct vpe68_align *crop)
{
	static const struct { signed char t; struct vpe68_align bg; } tab[] = {
		{ SRC_TYPE_YUV422, { 1, 1, 8, 2 } }, { SRC_TYPE_YUV422_MB, { 1, 1, 16, 16 } },
		{ SRC_TYPE_YUV420, { 1, 1, 16, 2 } }, { SRC_TYPE_YUV420_MB, { 1, 1, 16, 16 } },
		{ SRC_TYPE_HEVC, { 1, 1, 16, 4 } }, { SRC_TYPE_SCE_YUV422, { 1, 1, 32, 2 } },
		{ SRC_TYPE_SCE_YUV420, { 1, 1, 32, 2 } }, { SRC_TYPE_MCP100, { 1, 1, 16, 2 } },
	};
	unsigned int i;

	for (i = 0; i < sizeof(tab) / sizeof(tab[0]); i++) {
		if (tab[i].t != t)
			continue;
		*bg = tab[i].bg;
		crop->x = 2; crop->y = 2; crop->w = 8; crop->h = 2;
		return 0;
	}
	return -1;
}

/* destination frame, window, result, hole, per vpe321_des_type_t */
static inline int vpe68_dst_align(int t, struct vpe68_align a[4])
{
	static const struct vpe68_align tab[6][4] = {
		{ { 1, 1, 8, 2 }, { 2, 2, 2, 2 }, { 2, 2, 2, 2 }, { 2, 2, 2, 2 } },
		{ { 1, 1, 16, 16 }, { 16, 16, 16, 16 }, { 2, 2, 2, 2 }, { 1, 1, 1, 1 } },
		{ { 1, 1, 16, 2 }, { 4, 2, 4, 2 }, { 2, 2, 4, 2 }, { 4, 2, 4, 2 } },
		{ { 1, 1, 16, 16 }, { 16, 16, 16, 16 }, { 2, 2, 4, 2 }, { 1, 1, 1, 1 } },
		{ { 1, 1, 32, 2 }, { 32, 2, 32, 2 }, { 2, 2, 4, 2 }, { 32, 2, 32, 2 } },
		{ { 1, 1, 32, 2 }, { 32, 2, 32, 2 }, { 2, 2, 8, 2 }, { 32, 2, 32, 2 } },
	};

	if (t < 0 || t > 5)
		return -1;
	memcpy(a, tab[t], sizeof(tab[t]));
	return 0;
}

static inline int vpe68_misaligned(unsigned int x, unsigned int y, unsigned int w,
				   unsigned int h, const struct vpe68_align *a)
{
	return (x % a->x) || (y % a->y) || (w % a->w) || (h % a->h);
}

/* the low-pass taps' index for a ratio (src / dst, x1000): the first >= */
static inline int vpe68_ratio_idx(unsigned int src, unsigned int dst)
{
	unsigned int r;
	int i;

	if (!dst || dst >= src)
		return 0;
	r = src * 1000 / dst;
	for (i = 0; i < 17; i++)
		if (vpe68_sca_ratio[i] >= r)
			return i;
	return 16;
}

/* TMNR / MD statistics block step for a source window (the vendor's) */
static inline unsigned int vpe68_isqrt(unsigned int v)
{
	unsigned int r = 0, b = 1u << 30;

	while (b > v)
		b >>= 2;
	while (b) {
		if (v >= r + b) {
			v -= r + b;
			r = (r >> 1) + b;
		} else {
			r >>= 1;
		}
		b >>= 2;
	}
	return r;
}

static inline unsigned int vpe68_ne_step(unsigned int w, unsigned int h)
{
	unsigned int v = ((h >> 1) * (w >> 1)) >> 11;

	return vpe68_isqrt(v ? v : 1);
}

typedef int (*vpe68_get_fn)(u32 handle, u32 parm, struct col_info_get_s *q);

/* the bytes of a w x h picture of source type t, uncompressed (an SCE one's bound) */
static inline unsigned long long vpe68_src_bytes(int t, unsigned int w, unsigned int h)
{
	unsigned long long n = (unsigned long long)w * h;

	return t == SRC_TYPE_YUV422 || t == SRC_TYPE_YUV422_MB || t == SRC_TYPE_SCE_YUV422 ?
	       n * 2 : n * 3 / 2;
}

/*
 * One em job to one VPE321 job (one output, one copy). st: the fd's
 * settings (NULL: the defaults). Returns 0, or -1 with msg.
 */
/*
 * The bitmap masks (the vendor's mask_data_transform_process): with the
 * default bitmap or a window in a bitmap mode, the map's address and
 * sizes (in entries) go to the job, and bitmap_step from the ratio of
 * the processed width (height when turned) to the map's: 0 up to 2, 1 up
 * to 4, 2 up to 8, 3 up to 16 -- an entry 2^(1 + step) pixels square,
 * the map tall enough. Otherwise every bitmap mode is turned off.
 */
static inline void vpe68_bitmap(const struct vpe68_fd *st, const struct glb_img_info_s *gi,
				struct vpe321_config_s *c)
{
	struct mask_param_s *m = &c->mask_param;
	const mask_bitmap_t *b = &st->mask_bitmap;
	int rot = gi->rotation == ROTATION_ROT_CLOCKWISE ||
		  gi->rotation == ROTATION_ROT_COUNTERCLOCKWISE;
	unsigned int w = rot ? gi->src_in_h : gi->src_in_w, h = rot ? gi->src_in_w : gi->src_in_h;
	unsigned int ratio, step, i, used = m->mask_bitmap_en;

	for (i = 0; i < VPE68_MASKS; i++)
		used |= m->mask_num[i].mask_bitmap;
	if (!used)
		return;
	ratio = b->bitmap_width ? 100 * w / b->bitmap_width : ~0u;
	step = ratio <= 200 ? 0 : ratio <= 400 ? 1 : ratio <= 800 ? 2 : ratio <= 1600 ? 3 : 4;
	if (!b->bitmap_addr || step > 3 || !b->bitmap_height ||
	    h > (2u << step) * b->bitmap_height) {
		m->mask_bitmap_en = 0;
		for (i = 0; i < VPE68_MASKS; i++)
			m->mask_num[i].mask_bitmap = 0;
		return;
	}
	m->bitmap_step = step;
	m->bitmap_width = b->bitmap_width;
	m->bitmap_height = b->bitmap_height;
	m->mask_map_addr = b->bitmap_addr;
	m->mask_chip_id = b->bitmap_ddr_id;
}

/* the level map: 8 column blocks of 32 bytes x rows */
#define VPE68_MD_COLS		8

static inline unsigned int vpe68_md_cols(const struct vpe321_config_s *c)
{
	return c->col_info.col_num > 7 ? 1 : c->col_info.col_num + 1;	/* 99: one column */
}

/*
 * The level map of a job (the vendor's md_cal_lv_map): 2 bits a window,
 * 16 to a little-endian word, column c's block at c * 32 * rows; each
 * valid window of the level "vplane" (x, y, w, h in a vw x vh plane)
 * covers the windows [W x / vw, W (x + w) / vw) x [Y y / vh, Y (y + h) /
 * vh). The columns' windows follow each other (the vendor took the
 * column's first window from md_win_x_start_num, the previous column's
 * count: wrong for three columns and more).
 */
static inline void vpe68_md_lv_map(const struct vpe68_fd *st, const struct vpe321_config_s *c,
				   unsigned char *map)
{
	const md_lv_vplane_info_t *v = &st->md_vplane;
	unsigned int W = c->md_param.md_win_width_num, Y = c->md_param.md_win_y_num;
	unsigned int ncol = vpe68_md_cols(c), k, i, x, y, n;

	memset(map, 0, VPE68_MD_COLS * 32 * Y);
	if (!v->width || !v->height)
		return;
	for (i = 0; i < MD_VPLANE_WIN_MAX; i++) {
		unsigned int x0, x1, y0, y1;

		if (!v->win[i].valid || !v->win[i].w || !v->win[i].h ||
		    v->win[i].x + v->win[i].w > v->width || v->win[i].y + v->win[i].h > v->height)
			continue;
		x0 = W * v->win[i].x / v->width;
		x1 = W * (v->win[i].x + v->win[i].w) / v->width;
		y0 = Y * v->win[i].y / v->height;
		y1 = Y * (v->win[i].y + v->win[i].h) / v->height;
		for (y = y0; y < y1; y++)
			for (x = x0, n = 0, k = 0; x < x1 && k < ncol; ) {
				unsigned int cnt = c->col_info.col_size_info[k].md_win_x_num;
				unsigned char *w;

				if (x >= n + cnt) {
					n += cnt;
					k++;
					continue;
				}
				w = map + (k * Y + y) * 32 + (x - n) / 16 * 4;
				w[(x - n) % 16 / 4] = (w[(x - n) % 16 / 4] & ~(3u << ((x - n) % 4 * 2))) |
						      (v->win[i].lv & 3) << ((x - n) % 4 * 2);
				x++;
			}
	}
}

/*
 * Motion detection in a job (the vendor's md_main_job_process and
 * md_data_transform_process): the source crop in windows of 16 or 32,
 * width / win across and height / win down from 0; the columns' windows
 * are vpe321_drv's (kdrv_vpe321_get); md_clr once after a PARAM_RST;
 * md2_upd_on every TIME_PERIOD-th job; the events to the fd's event
 * buffer, the statistics read and written in place in its statistics
 * buffer. A buffer missing, misaligned or too small leaves MD out of the
 * job (the vendor's md_chk_buf_info). The level map is the job's own,
 * placed once the chain is built (vpe68_md_place()).
 */
static inline void vpe68_md_job(const struct vpe68_fd *st, const struct glb_img_info_s *gi,
				struct vpe321_config_s *c)
{
	struct vpe68_fd *rt = (struct vpe68_fd *)st;	/* its runtime part */
	struct md_param_s *md = &c->md_param;
	const md_buf_info_t *b = &st->md_buf;
	unsigned int win = st->md_win.width == 16 ? 16 : 32, W, Y, l, period;
	const unsigned int *g = st->md_param[0];

	W = gi->src_in_w / win;
	Y = gi->src_in_h / win;
	if (!W || !Y || W > 255 || Y > 255 ||
	    !b->evt_buf.p_addr || (b->evt_buf.p_addr & 15) || b->evt_buf.size < (int)(Y * 256) ||
	    !b->sta_buf.p_addr || (b->sta_buf.p_addr & 15) ||
	    b->sta_buf.size < (int)(Y * 32 * W))
		return;
	c->func_mode |= FUNC_MD_EN;
	md->md_win_size = win == 32;
	md->md_win_width_num = W;
	md->md_win_y = 0;
	md->md_win_y_num = Y;
	md->md_dxdy = g[VPE_IOC_MD_PARAM_DXDY];
	md->md_tbg = g[VPE_IOC_MD_PARAM_TBG];
	md->md_scene_change_th = g[VPE_IOC_MD_PARAM_SCENE_CHANGE_THRES];
	md->md_tamper_type = g[VPE_IOC_MD_PARAM_TAMPER_TYPE];
	md->md_tamper_edg_tex = g[VPE_IOC_MD_PARAM_TAMPER_EDGE_TEXT_THRES];
	md->md_tamper_edg_th = g[VPE_IOC_MD_PARAM_TAMPER_EDGE_WIN_THRES];
	md->md_tamper_avg_tex = g[VPE_IOC_MD_PARAM_TAMPER_AVG_TEXT_THRES];
	md->md_tamper_avg_th = g[VPE_IOC_MD_PARAM_TAMPER_AVG_WIN_THRES];
	for (l = 0; l < MD_LV_MAX; l++) {
		const unsigned int *p = st->md_param[l];
		struct md_lv_s *d = &md->md_lv[l];

		d->alpha = p[VPE_IOC_MD_PARAM_LVL_ALPHA];
		d->one_min_alpha = p[VPE_IOC_MD_PARAM_LVL_ONE_MIN_ALPHA];
		d->init_weight = p[VPE_IOC_MD_PARAM_LVL_INIT_WEIGHT];
		d->model_update = p[VPE_IOC_MD_PARAM_LVL_MODEL_UPDATE];
		d->tb = p[VPE_IOC_MD_PARAM_LVL_TB];
		d->sigma = p[VPE_IOC_MD_PARAM_LVL_SIGMA];
		d->tg = p[VPE_IOC_MD_PARAM_LVL_TG];
		d->prune = p[VPE_IOC_MD_PARAM_LVL_PRUNE];
		d->lum_diff_th = p[VPE_IOC_MD_PARAM_LVL_LUMA_DIFF_THRES];
		d->tex_diff_th = p[VPE_IOC_MD_PARAM_LVL_TEXT_DIFF_THRES];
		d->tex_ratio_th = p[VPE_IOC_MD_PARAM_LVL_TEXT_RATIO_THRES];
		d->gm_md2_th = p[VPE_IOC_MD_PARAM_LVL_GM_MD2_THRES];
		d->tex_th = p[VPE_IOC_MD_PARAM_LVL_TEXT_THRES];
	}
	md->md_clr = rt->md_clr;
	rt->md_clr = 0;
	period = g[VPE_IOC_MD_PARAM_TIME_PERIOD] ? g[VPE_IOC_MD_PARAM_TIME_PERIOD] : 1;
	md->md2_upd_on = ++rt->md_frame % period == 0;
	md->md_evt_duplicate = 1;
	md->md_dma.md_evt_dp0_addr = b->evt_buf.p_addr;
	md->md_dma.md_evt_dp0_chip_id = b->evt_buf.ddr_id;
	md->md_dma.md_star_addr = md->md_dma.md_staw_addr = b->sta_buf.p_addr;
	md->md_dma.md_starw_chip_id = b->sta_buf.ddr_id;
	md->md_dma.md_lv_addr = 0;		/* vpe68_md_place() */
}

/*
 * The bytes of an MD job's level map, whole cache lines: a map is
 * cleaned to memory on its own.
 */
static inline unsigned int vpe68_md_lv_size(const struct vpe321_config_s *c)
{
	return (VPE68_MD_COLS * 32 * c->md_param.md_win_y_num + 63) & ~63u;
}

/*
 * An MD job's level map into its own buffer (va, pa: vpe68_md_lv_size()
 * bytes), from its fd's level vplane. Each job has its own until it has
 * finished: the vendor keeps one per fd and writes it when the settings
 * change, so a chain with several MD jobs of an fd, or another chain
 * built while one is on the engine, would write a map the engine has
 * not read yet.
 */
static inline void vpe68_md_place(const struct vpe68_fd *st, struct vpe321_config_s *c,
				  unsigned char *va, unsigned int pa)
{
	c->md_param.md_dma.md_lv_addr = pa;
	vpe68_md_lv_map(st, c, va);
}

/* a finished job's MD: its status and windows, for MD_STS_INFO / MD_EVT_INFO */
static inline void vpe68_md_done(struct vpe68_fd *f, const struct vpe321_config_s *c)
{
	const struct md_param_s *md = &c->md_param;
	md_region_info_t *r;
	unsigned int k, ncol = vpe68_md_cols(c);

	if (!f || !(c->func_mode & FUNC_MD_EN))
		return;
	r = &f->md_region;
	if (c->job_status == STATUS_DONE) {
		f->md_scene = md->md_scene_status;
		f->md_tamper = md->md_tamper_status;
	}
	memset(r, 0, sizeof(*r));
	r->img_width = c->glb_img_info.src_in_w;
	r->img_height = c->glb_img_info.src_in_h;
	r->win_size.width = r->win_size.height = md->md_win_size ? 32 : 16;
	r->win_width_num = md->md_win_width_num;
	r->col_num = ncol - 1;
	r->win_y = md->md_win_y;
	r->win_y_num = md->md_win_y_num;
	for (k = 0; k < ncol && k < MD_COL_MAX; k++) {
		r->win_x[k] = c->col_info.col_size_info[k].md_win_x;
		r->win_x_num[k] = c->col_info.col_size_info[k].md_win_x_num;
		r->win_x_start_num[k] = c->col_info.col_size_info[k].md_win_x_start_num;
	}
}

#ifndef VPE68_NOW
#define VPE68_NOW()	0u
#endif

static inline int vpe68_build(const struct vpe68_job *j, const struct video_buf_t *in,
			      const struct video_buf_t *out, const struct vpe68_fd *st,
			      const struct vpe68_global *g, vpe68_get_fn get,
			      struct col_info_get_s *q, struct vpe321_config_s *c,
			      char *msg, int len)
{
	struct glb_img_info_s *gi = &c->glb_img_info;
	struct out_img_info_s *o = &c->out_img_info[0];
	struct res_dim_info_s *m = &o->res_dim_info;
	struct vpe68_align sa_bg = { 1, 1, 1, 1 }, sa_crop = { 1, 1, 1, 1 }, da[4];
	unsigned int dfmt_t, rlt_x = 0, rlt_y = 0, rlt_w, rlt_h, i, k;
	const pat_img_info_t *pat;
	int pip, hole, mtn_r = 0, mtn_w = 0;
	unsigned int t0_iw = 0, t0_ih = 0, t0_ow = 0, t0_oh = 0;	/* output 0's taps, if not its own */
	int st_type, dt;

	if (!st)
		st = vpe68_fd_default();
	memset(c, 0, sizeof(*c));
	st_type = vpe68_src_type(j->src_fmt);
	if (!in || !in->addr_pa || !in->size || st_type < 0) {
		snprintf(msg, len, "source format %#x / buffer", j->src_fmt);
		return -1;
	}
	if (!out || !out->addr_pa || !out->size) {
		snprintf(msg, len, "no output buffer");
		return -1;
	}
	dfmt_t = j->dst_fmt != 0xffffffff ? j->dst_fmt : (unsigned int)out->btype;
	dt = vpe68_dst_type(dfmt_t);
	if (dt < 0) {
		snprintf(msg, len, "destination format %#x", dfmt_t);
		return -1;
	}

	/* the source */
	vpe68_src_align(st_type, &sa_bg, &sa_crop);
	if (vpe68_misaligned(0, 0, j->src_bg_w, j->src_bg_h, &sa_bg) ||
	    vpe68_misaligned(j->src_x, j->src_y, j->src_w, j->src_h, &sa_crop)) {
		snprintf(msg, len, "source %ux%u %ux%u@%u,%u misaligned", j->src_bg_w,
			 j->src_bg_h, j->src_w, j->src_h, j->src_x, j->src_y);
		return -1;
	}
	gi->src_type = st_type;
	gi->src_addr = in->addr_pa;
	gi->src_width = j->src_bg_w;
	gi->src_height = j->src_bg_h;
	gi->src_in_x = j->src_x;
	gi->src_in_y = j->src_y;
	gi->src_in_w = j->src_w;
	gi->src_in_h = j->src_h;
	/* a 4:2:0 source given as "type 0" has its chroma in V, U order */
	gi->src_uv_swap = st_type == SRC_TYPE_YUV420 && j->src_type == 0;
	if (j->rot)
		gi->rotation = j->rot == 1 ? ROTATION_ROT_COUNTERCLOCKWISE : ROTATION_ROT_CLOCKWISE;
	else if (j->flip)
		gi->rotation = j->flip == 1 ? ROTATION_ROT_VFLIP : j->flip == 2 ?
			       ROTATION_ROT_HFLIP : ROTATION_ROT_VFLIP_HFLIP;

	/*
	 * A hole is where a second picture (DST_XY2 / DST_DIM2) goes; the
	 * vendor refuses a hole without one.
	 */
	pat = st->pat_sel.index < MAX_VPE_PATTERN_COUNT ? &g->pat_img[st->pat_sel.index] : NULL;
	if (pat && (!pat->buf_addr || !pat->width || !pat->height || vpe68_src_type(pat->type) < 0))
		pat = NULL;
	if (pat && pat->buf_size < vpe68_src_bytes(vpe68_src_type(pat->type), pat->width,
						   pat->height)) {
		snprintf(msg, len, "pattern %u: %ux%u in %u bytes", st->pat_sel.index,
			 pat->width, pat->height, pat->buf_size);
		return -1;
	}
	/*
	 * vendor: TMNR's turn of the motion buffers is taken before the
	 * scaler's checks (a job they refuse takes it too); a pattern image
	 * drops it, as turning TMNR off does
	 */
	if (st->tmnr_en) {
		struct vpe68_fd *rt = (struct vpe68_fd *)st;

		if (pat) {
			rt->mtn_init = 0;
			rt->ref_pa = 0;
		} else {
			if (!rt->mtn_init) {
				rt->mtn_init = 1;
				rt->mtn_r = 1;
				rt->mtn_w = 0;
			}
			mtn_r = rt->mtn_r;
			mtn_w = rt->mtn_w;
			rt->mtn_r = rt->mtn_w;
			rt->mtn_w ^= 1;
		}
	}
	pip = j->dst2_w && j->dst2_h;
	hole = j->hole_w && j->hole_h;
	if (hole && !pip && !pat) {
		snprintf(msg, len, "hole %ux%u without a second picture", j->hole_w, j->hole_h);
		return -1;
	}
	/* the output: window, result region (keeping the aspect ratio on request) */
	rlt_w = j->dst_w;
	rlt_h = j->dst_h;
	if (j->feat & 0xf00) {
		unsigned int sw = j->src_w, sh = j->src_h, fw, fh;

		fw = (rlt_h * sw / sh) & ~3u;
		fh = (rlt_w * sh / sw) & ~1u;
		if (rlt_w < fw) {
			rlt_y = ((rlt_h - fh) >> 1) & ~1u;
			rlt_h = fh;
			o->out_bg_sel = (j->feat & 0xfffff) >> 12;
		} else if (fh > rlt_h) {
			rlt_x = ((rlt_w - fw) >> 1) & ~1u;
			rlt_w = fw;
			o->out_bg_sel = (j->feat & 0xfffff) >> 12;
		}
		/* vendor: an exact fit keeps the window and drops the colour */
	}
	/*
	 * a pattern image selected for the fd (VPE_IOC_SET_PATTERN_SEL, the
	 * vendor's sca_set_pat_info): it is the source, all of it or its
	 * crop, scaled into a part of the window given in percent (aligned
	 * as a result region; flush right / bottom when it reaches 100), the
	 * rest of the window in the selection's background colour
	 */
	if (pat) {
		const pat_img_sel_info_t *ps = &st->pat_sel;
		struct vpe68_align ra[4];

		vpe68_dst_align(dt, ra);
		rlt_w = j->dst_w * ps->w / 100;
		rlt_h = j->dst_h * ps->h / 100;
		if (rlt_w < 64 || rlt_h < 32) {
			snprintf(msg, len, "pattern %u: %ux%u < 64x32", ps->index, rlt_w, rlt_h);
			return -1;
		}
		rlt_w &= ~(ra[2].w - 1u);
		rlt_h &= ~(ra[2].h - 1u);
		rlt_x = (j->dst_w * ps->x / 100) & ~(ra[2].x - 1u);
		rlt_y = (j->dst_h * ps->y / 100) & ~(ra[2].y - 1u);
		if (ps->x + ps->w == 100)
			rlt_x = j->dst_w - rlt_w;
		if (ps->y + ps->h == 100)
			rlt_y = j->dst_h - rlt_h;
		o->out_bg_sel = ps->bg_color_sel;
		gi->src_type = vpe68_src_type(pat->type);
		gi->src_addr = pat->buf_addr;
		gi->src_width = pat->width;
		gi->src_height = pat->height;
		gi->src_uv_swap = 0;
		gi->rotation = ROTATION_ROT_BYPASS;	/* vendor: a pattern is not turned */
		if (ps->crop_en == VPE_PATTERN_CROP_ENABLE) {
			gi->src_in_x = ps->crop_x;
			gi->src_in_y = ps->crop_y;
			gi->src_in_w = ps->crop_w;
			gi->src_in_h = ps->crop_h;
		} else {
			gi->src_in_x = gi->src_in_y = 0;
			gi->src_in_w = pat->width;
			gi->src_in_h = pat->height;
		}
	}
	/*
	 * beyond 8x the vendor scales in two passes through SCA_WK_BUF: not
	 * done here (refused, as the vendor does without a working buffer)
	 */
	{
		int rot = j->rot && !pat;	/* as the engine turns it: a pattern is not */
		unsigned int sw = rot ? gi->src_in_h : gi->src_in_w, sh = rot ? gi->src_in_w : gi->src_in_h;

		if (sw * 8 < rlt_w || sh * 8 < rlt_h || rlt_w * 8 < sw || rlt_h * 8 < sh) {
			snprintf(msg, len, "scaling %ux%u to %ux%u is over 8x", sw, sh, rlt_w, rlt_h);
			return -1;
		}
	}
	vpe68_dst_align(dt, da);
	if (j->dst_x + j->dst_w > j->dst_bg_w || j->dst_y + j->dst_h > j->dst_bg_h ||
	    rlt_x + rlt_w > j->dst_w || rlt_y + rlt_h > j->dst_h || rlt_w < 64 || rlt_h < 32 ||
	    vpe68_misaligned(0, 0, j->dst_bg_w, j->dst_bg_h, &da[0]) ||
	    vpe68_misaligned(j->dst_x, j->dst_y, j->dst_w, j->dst_h, &da[1]) ||
	    vpe68_misaligned(rlt_x, rlt_y, rlt_w, rlt_h, &da[2])) {
		snprintf(msg, len, "destination %ux%u window %ux%u@%u,%u result %ux%u@%u,%u",
			 j->dst_bg_w, j->dst_bg_h, j->dst_w, j->dst_h, j->dst_x, j->dst_y,
			 rlt_w, rlt_h, rlt_x, rlt_y);
		return -1;
	}
	o->out_dup_num = 1;
	o->out_dup_info[0].des_type = dt;
	o->out_dup_info[0].out_addr = out->addr_pa;
	m->des_width = j->dst_bg_w;
	m->des_height = j->dst_bg_h;
	m->des_out_x = j->dst_x;
	m->des_out_y = j->dst_y;
	m->des_out_w = j->dst_w;
	m->des_out_h = j->dst_h;
	m->des_rlt_x = rlt_x;
	m->des_rlt_y = rlt_y;
	m->des_rlt_w = rlt_w;
	m->des_rlt_h = rlt_h;
	/*
	 * picture in picture (the vendor's): the engine reads the source
	 * from its origin to the farther corner of the two parts; output 0
	 * takes the first part (the job's crop) into the window, minus the
	 * hole (at its place in the window), output 1 the second part
	 * (SRC_XY2 / SRC_DIM2; without it all that is read) into the second
	 * window of the same frame
	 */
	if (pip || (hole && pat)) {
		struct out_img_info_s *o1 = &c->out_img_info[1];
		struct res_dim_info_s *m1 = &o1->res_dim_info;

		/* vendor: with a pattern image the second output is made but off */
		o1->out_dup_info[0].des_type = dt;
		o1->out_dup_info[0].out_addr = out->addr_pa;
		m1->des_width = j->dst_bg_w;
		m1->des_height = j->dst_bg_h;
		m1->des_out_x = j->dst2_x;
		m1->des_out_y = j->dst2_y;
		m1->des_out_w = m1->des_rlt_w = j->dst2_w;
		m1->des_out_h = m1->des_rlt_h = j->dst2_h;
		if (pat) {	/* vendor: the second part's crop too (a turned job drops it) */
			m1->sca_crop_x = j->src2_x;
			m1->sca_crop_y = j->src2_y;
			m1->sca_crop_w = j->src2_w;
			m1->sca_crop_h = j->src2_h;
		}
	}
	if (pip && !pat && j->rot && j->src2_w && j->src2_h) {
		/* vendor: a turned job with a second part keeps only that, output 0 off */
		if (j->src2_h * 8 < j->dst2_w || j->src2_w * 8 < j->dst2_h ||
		    j->dst2_w * 8 < j->src2_h || j->dst2_h * 8 < j->src2_w) {
			snprintf(msg, len, "picture in picture: %ux%u turned to %ux%u is over 8x",
				 j->src2_w, j->src2_h, j->dst2_w, j->dst2_h);
			return -1;
		}
		/* its taps still for what both parts read into its window */
		t0_iw = j->src_x + j->src_w > j->src2_x + j->src2_w ?
			j->src_x + j->src_w : j->src2_x + j->src2_w;
		t0_ih = j->src_y + j->src_h > j->src2_y + j->src2_h ?
			j->src_y + j->src_h : j->src2_y + j->src2_h;
		t0_iw = (t0_iw + sa_crop.h - 1) / sa_crop.h * sa_crop.h;
		t0_ih = (t0_ih + sa_crop.w - 1) / sa_crop.w * sa_crop.w;
		t0_ow = m->des_out_w;
		t0_oh = m->des_out_h;
		gi->src_in_x = j->src2_x;
		gi->src_in_y = j->src2_y;
		gi->src_in_w = j->src2_w;
		gi->src_in_h = j->src2_h;
		memset(o, 0, sizeof(*o));
		c->out_img_info[1].out_dup_num = 1;
	} else if (pip && !pat) {
		struct out_img_info_s *o1 = &c->out_img_info[1];
		struct res_dim_info_s *m1 = &o1->res_dim_info;

		gi->src_in_x = gi->src_in_y = 0;
		gi->src_in_w = j->src_x + j->src_w > j->src2_x + j->src2_w ?
			       j->src_x + j->src_w : j->src2_x + j->src2_w;
		gi->src_in_h = j->src_y + j->src_h > j->src2_y + j->src2_h ?
			       j->src_y + j->src_h : j->src2_y + j->src2_h;
		if (j->rot) {	/* vendor: turned, the lines read are whole crop widths */
			gi->src_in_w = (gi->src_in_w + sa_crop.h - 1) / sa_crop.h * sa_crop.h;
			gi->src_in_h = (gi->src_in_h + sa_crop.w - 1) / sa_crop.w * sa_crop.w;
		}
		/* vendor: the second picture within 8x of its part, or turned of all that is read */
		if ((j->src2_w && j->src2_h) || j->rot) {
			unsigned int sw = j->src2_w ? j->src2_w : gi->src_in_h;
			unsigned int sh = j->src2_w ? j->src2_h : gi->src_in_w;

			if (sw * 8 < j->dst2_w || sh * 8 < j->dst2_h ||
			    j->dst2_w * 8 < sw || j->dst2_h * 8 < sh) {
				snprintf(msg, len, "picture in picture: %ux%u to %ux%u is over 8x",
					 sw, sh, j->dst2_w, j->dst2_h);
				return -1;
			}
		}
		m->sca_crop_x = j->src_x;
		m->sca_crop_y = j->src_y;
		m->sca_crop_w = j->src_w;
		m->sca_crop_h = j->src_h;
		if (j->hole_w && j->hole_h) {
			/* the hole is a part of the window (where the second picture goes) */
			if (j->hole_x < j->dst_x || j->hole_y < j->dst_y ||
			    j->hole_x + j->hole_w > j->dst_x + j->dst_w ||
			    j->hole_y + j->hole_h > j->dst_y + j->dst_h) {
				snprintf(msg, len, "hole %ux%u@%u,%u outside the window %ux%u@%u,%u",
					 j->hole_w, j->hole_h, j->hole_x, j->hole_y,
					 j->dst_w, j->dst_h, j->dst_x, j->dst_y);
				return -1;
			}
			m->hole_x = j->hole_x - j->dst_x;
			m->hole_y = j->hole_y - j->dst_y;
			m->hole_w = j->hole_w;
			m->hole_h = j->hole_h;
		}
		o1->out_dup_num = 1;
		m1->sca_crop_x = j->src2_x;
		m1->sca_crop_y = j->src2_y;
		m1->sca_crop_w = j->src2_w;
		m1->sca_crop_h = j->src2_h;
	}
	/*
	 * YUV range conversion, on every output: the job's (0 none, 1 PC to
	 * TV, 2 TV to PC), unless VPE_IOC_SET_SCA_YUV_RANGE set another
	 */
	{
		int range = j->yuv_range > 0 ? j->yuv_range : 0;

		if (st->yuv_range != VPE_RANGE_DISABLE)
			range = st->yuv_range;
		for (i = 0; i < VPE321_MAX_IMG; i++)
			c->out_img_info[i].res_des_drt = range;
	}

	/*
	 * the scaler's taps for the window's ratio (the first table entry >=
	 * it), from what the engine reads (vendor), for each output with a
	 * window
	 */
	for (k = 0; k < 2; k++) {
		const sca_param_t *sp = &g->sca.sca_1000x_param;
		const struct res_dim_info_s *mk = &c->out_img_info[k].res_dim_info;
		struct res_sca_info_s *s = &c->out_img_info[k].res_sca_info;
		int hi, vi;

		if (!k && t0_ow) {
			hi = vpe68_ratio_idx(t0_iw, t0_ow);
			vi = vpe68_ratio_idx(t0_ih, t0_oh);
		} else if (mk->des_out_w && mk->des_out_h) {
			hi = vpe68_ratio_idx(gi->src_in_w, mk->des_out_w);
			vi = vpe68_ratio_idx(gi->src_in_h, mk->des_out_h);
		} else {
			continue;
		}
		s->sca_iq_en = 1;
		s->sca_y_luma_algo_en = g->sca.sca_y_luma_algo_en;
		s->sca_x_luma_algo_en = g->sca.sca_x_luma_algo_en;
		s->sca_y_chroma_algo_en = g->sca.sca_y_chroma_algo_en;
		s->sca_x_chroma_algo_en = g->sca.sca_x_chroma_algo_en;
		s->sca_map_sel = g->sca.sca_map_sel;
		for (i = 0; i < 4; i++) {
			s->sca_ceffH[i] = (u16)(s16)sp[hi].sca_ceffH[i];
			s->sca_ceffV[i] = (u16)(s16)sp[vi].sca_ceffV[i];
		}
	}

	/* columns, from vpe321_drv */
	memset(q, 0, sizeof(*q));
	q->src_width = gi->src_width;
	q->src_height = gi->src_height;
	q->src_in_width = gi->src_in_w;
	q->src_in_height = gi->src_in_h;
	q->src_in_x = gi->src_in_x;
	q->src_in_y = gi->src_in_y;
	q->out_width[0] = m->des_out_w;
	q->des_dup_num[0] = o->out_dup_num;
	q->des_type[0][0] = o->out_dup_info[0].des_type;
	if (pip && !pat) {
		q->out_width[1] = c->out_img_info[1].res_dim_info.des_out_w;
		q->des_dup_num[1] = 1;
		q->des_type[1][0] = dt;
	}
	q->md_win_size = st->md_win.width == st->md_win.height && st->md_win.width == 32;
	q->rotation = gi->rotation;
	q->src_type = gi->src_type;
	q->ne_blk_sample_step = vpe68_ne_step(j->src_w, j->src_h);	/* vendor: the job's, even for a pattern */
	if (get(0, 0, q)) {
		snprintf(msg, len, "columns of %ux%u", gi->src_in_w, gi->src_in_h);
		return -1;
	}
	c->col_info.col_num = q->col_num;
	memcpy(c->col_info.col_size_info, q->col_size_info, sizeof(q->col_size_info));

	/* IQ: sharpen and edge smoothing by default, MRNR on request */
	if (st->shp_en)
		c->func_mode |= FUNC_SHP_EN;
	c->sharpen_param.edge_weight_src_sel = st->shp.edge_weight_src_sel;
	c->sharpen_param.edge_weight_th = st->shp.edge_weight_th;
	c->sharpen_param.edge_weight_gain = st->shp.edge_weight_gain;
	c->sharpen_param.noise_level = st->shp.noise_level;
	memcpy(c->sharpen_param.noise_curve, st->shp.noise_curve, 17);
	c->sharpen_param.blend_inv_gamma = st->shp.blend_inv_gamma;
	c->sharpen_param.edge_sharp_str1 = st->shp.edge_sharp_str1;
	c->sharpen_param.edge_sharp_str2 = st->shp.edge_sharp_str2;
	c->sharpen_param.flat_sharp_str = st->shp.flat_sharp_str;
	c->sharpen_param.coring_th = st->shp.coring_th;
	c->sharpen_param.bright_halo_clip = st->shp.bright_halo_clip;
	c->sharpen_param.dark_halo_clip = st->shp.dark_halo_clip;
	c->sharpen_param.sharpen_out_sel = st->shp_out_sel;
	if (st->es.edge_smooth_en) {
		const edgesmooth_param_t *e = &st->es;
		struct edge_smooth_param_s *d = &c->edge_smooth_param;
		unsigned int hi = e->edge_smooth_y_edeng_th_hi, s = e->edge_smooth_y_ds_str & 7;

		if (hi <= e->edge_smooth_y_edeng_th_lo)
			hi = e->edge_smooth_y_edeng_th_lo + 1;
		c->func_mode |= FUNC_EDGE_SMOOTH_EN;
		d->edge_smooth_out_sel = st->es_out_sel;
		d->edeng_th_lo = e->edge_smooth_y_edeng_th_lo;
		d->edeng_th_hi = e->edge_smooth_y_edeng_th_hi;
		d->ew_lo = e->edge_smooth_y_ew_lo;
		d->ew_hi = e->edge_smooth_y_ew_hi;
		d->ew_slope = ((int)e->edge_smooth_y_ew_hi - (int)e->edge_smooth_y_ew_lo) * 8 /
			      (int)(hi - e->edge_smooth_y_edeng_th_lo);
		d->edi_th = e->edge_smooth_y_edi_th;
		d->mask_th_cnt = 9;
		d->ds_fa = vpe68_es_str[s][0];
		d->ds_fb = vpe68_es_str[s][1];
		d->ds_fc = vpe68_es_str[s][2];
	}
	for (i = 0; i < 8; i++) {
		c->mrnr_param.t_y_edge_detection_l1[i] = st->mrnr.t_y_edge_detection[0][i];
		c->mrnr_param.t_y_edge_detection_l2[i] = st->mrnr.t_y_edge_detection[1][i];
		c->mrnr_param.t_y_edge_smoothing_l1[i] = st->mrnr.t_y_edge_smoothing[0][i];
		c->mrnr_param.t_y_edge_smoothing_l2[i] = st->mrnr.t_y_edge_smoothing[1][i];
	}
	c->mrnr_param.t_cb_edge_detection_l2_1 = st->mrnr.t_cb_edge_detection;
	c->mrnr_param.t_cr_edge_detection_l2_1 = st->mrnr.t_cr_edge_detection;
	c->mrnr_param.t_cb_edge_smoothing_1 = st->mrnr.t_cb_edge_smoothing;
	c->mrnr_param.t_cr_edge_smoothing_1 = st->mrnr.t_cr_edge_smoothing;
	c->mrnr_param.nr_strength_y[0] = st->mrnr.nr_strength_y[0];
	c->mrnr_param.nr_strength_y[1] = st->mrnr.nr_strength_y[1];
	c->mrnr_param.nr_strength_c_1 = st->mrnr.nr_strength_c;
	if (st->mrnr_en)
		c->func_mode |= FUNC_MRNR_EN;

	/*
	 * TMNR (the vendor's tmnr_data_transform_process()): the fd's
	 * parameters; the reference is the fd's previous source of the same
	 * size, or the source itself (then "reference as source", status 3,
	 * no strengths); the two motion buffers take turns, read one, write
	 * the other. Not for a pattern image.
	 */
	if (st->tmnr_en && !pat) {
		struct vpe68_fd *rt = (struct vpe68_fd *)st;	/* its runtime part */
		struct tmnr_param_t *t = &c->tmnr_glb_param.param;
		struct tmnr_dma_t *d = &c->tmnr_glb_param.dma;
		const tmnr_param_t *p = &st->tmnr;
		int rot = gi->rotation == ROTATION_ROT_CLOCKWISE ||
			  gi->rotation == ROTATION_ROT_COUNTERCLOCKWISE;

		c->func_mode |= FUNC_TMNR_EN;
		if ((gi->src_type & ~4u) == 8)
			c->func_mode |= FUNC_TMNR_REF_SCE_EN;
		t->luma_dn_en = p->luma_dn_en;
		t->chroma_dn_en = p->chroma_dn_en;
		t->tmnr_fcs_en = p->tmnr_fcs_en;
		t->nr_str_y_3d = p->nr_str_y_3d;
		t->nr_str_y_2d = p->nr_str_y_2d;
		t->nr_str_c_3d = p->nr_str_c_3d;
		t->nr_str_c_2d = p->nr_str_c_2d;
		t->blur_str_y = p->blur_str_y;
		t->center_wzero_y_2d_en = p->center_wzero_y_2d_en;
		t->center_wzero_y_3d_en = p->center_wzero_y_3d_en;
		t->small_vibrat_supp_y_en = p->small_vibrat_supp_y_en;
		t->avoid_residue_th_y = p->avoid_residue_th_y;
		t->avoid_residue_th_c = p->avoid_residue_th_c;
		t->motion_level_th_y_k1 = p->motion_level_th_y_k1;
		t->motion_level_th_y_k2 = p->motion_level_th_y_k2;
		t->motion_level_th_c_k1 = p->motion_level_th_c_k1;
		t->motion_level_th_c_k2 = p->motion_level_th_c_k2;
		for (i = 0; i < 8; i++) {
			t->y_base[i] = p->y_base[i];
			t->y_coefa[i] = p->y_coefa[i];
			t->y_coefb[i] = p->y_coefb[i];
			t->y_std[i] = p->y_std[i];
			t->cb_mean[i] = p->cb_mean[i];
			t->cb_std[i] = p->cb_std[i];
			t->cr_mean[i] = p->cr_mean[i];
			t->cr_std[i] = p->cr_std[i];
		}
		memcpy(t->lut_y_3d_1_th, p->lut_y_3d_1_th, 4);
		memcpy(t->lut_y_3d_2_th, p->lut_y_3d_2_th, 4);
		memcpy(t->lut_y_2d_th, p->lut_y_2d_th, 4);
		memcpy(t->lut_c_3d_th, p->lut_c_3d_th, 4);
		memcpy(t->lut_c_2d_th, p->lut_c_2d_th, 4);
		t->tmnr_fcs_str = p->tmnr_fcs_str;
		t->tmnr_fcs_th = p->tmnr_fcs_th;
		t->dithering_en = p->dithering_en;
		t->dithering_bit_y = p->dithering_bit_y;
		t->dithering_bit_u = p->dithering_bit_u;
		t->dithering_bit_v = p->dithering_bit_v;
		t->err_compensate = p->err_compensate;
		t->display_motion_map_en = st->tmnr_map.map_en;
		t->motion_map_channel = st->tmnr_map.map_idx;
		t->max_blk_edgvar_y = 80;
		t->refr_width = t->refw_width = rot ? gi->src_height : gi->src_width;
		t->refr_height = t->refw_height = rot ? gi->src_width : gi->src_height;
		d->refr_addr = rt->ref_pa && rt->ref_w == gi->src_width &&
			       rt->ref_h == gi->src_height ? rt->ref_pa : gi->src_addr;
		if (d->refr_addr == gi->src_addr) {
			t->ref_as_src = 1;
			t->status_ctrl = 3;
			t->nr_str_y_3d = t->nr_str_y_2d = 0;
			t->nr_str_c_3d = t->nr_str_c_2d = 0;
		}
		d->tmnr_motr_addr = st->tmnr_buf.pbuf_addr[mtn_r];
		d->tmnr_motw_addr = st->tmnr_buf.pbuf_addr[mtn_w];
		rt->ref_pa = gi->src_addr;
		rt->ref_w = gi->src_width;
		rt->ref_h = gi->src_height;
	}

	/*
	 * masks: the mosaic block and every window's alpha, even when off;
	 * with the fd's own masks (vendor: a mask command allocated them)
	 * every window as the vendor's mask_data_transform_process() copies
	 * it, enabled or not: 256 - alpha, the area, its lines as they were
	 * last made, "outside" on each line of an outside window
	 */
	c->mask_param.mosaic_blkw = st->mosaic.mosaic_blkw;
	c->mask_param.mosaic_blkh = st->mosaic.mosaic_blkh;
	for (i = 0; i < VPE68_MASKS; i++)
		c->mask_param.mask_num[i].mask_alpha = st->mask_param[i].alpha;
	if (st->mask_set) {
		c->mask_param.mask_bitmap_en = st->mask_bitmap.bitmap_en;
		c->mask_param.mask_bitmap_did = st->mask_bitmap.bitmap_did;
		c->mask_param.mask_en = 0;
		for (i = 0; i < VPE68_MASKS; i++) {
			const mask_win_t *w = &st->mask_win[i];
			const mask_param_t *mp = &st->mask_param[i];
			struct mask_num_s *n = &c->mask_param.mask_num[i];
			int k;

			if (w->enable)
				c->mask_param.mask_en |= 1u << i;
			n->mask_did = mp->mosaic_en;
			n->mask_bitmap = mp->bitmap;
			n->mask_pal_sel = mp->pal_sel;
			n->mask_line_hit_op = w->mask_area;
			n->mask_alpha = 256 - mp->alpha;
			for (k = 0; k < 4; k++) {
				n->mask_line[k].mask_line_coeffa = st->mask_line[i][k][0];
				n->mask_line[k].mask_line_coeffb = st->mask_line[i][k][1];
				n->mask_line[k].mask_line_coeffc = st->mask_line[i][k][2];
				n->mask_line[k].mask_line_comp = w->mask_area == VPE_MASK_OUTSIDE;
			}
		}
	}

	for (i = 0; i < VPE68_PALETTE; i++) {
		c->palette[i].pal_y = g->palette[i].pal_config_y;
		c->palette[i].pal_cb = g->palette[i].pal_config_cb;
		c->palette[i].pal_cr = g->palette[i].pal_config_cr;
	}
	if (st->mask_set)
		vpe68_bitmap(st, gi, c);
	if (st->md_en)
		vpe68_md_job(st, gi, c);
	return 0;
}

/* ---- VPE_IOC_GET_HW_SPEC_INFO: limits and alignments of two formats ---- */

static inline int vpe68_hw_info(vpe_hw_info_t *h)
{
	struct vpe68_align bg, crop, d[4];
	int st = vpe68_src_type(h->src_fmt), dt = vpe68_dst_type(h->dst_fmt);

	if (st < 0 || dt < 0 || vpe68_src_align(st, &bg, &crop) || vpe68_dst_align(dt, d))
		return -1;
	h->src.min_w = 64;
	h->src.min_h = 64;
	h->src.max_w = 0x1000;
	h->src.max_h = 0x1000;
	h->src.bg_w = bg.w;
	if (!(h->feature & VPE_FEATURE_ROT)) {
		h->src.bg_h = bg.h;
		h->src.x = crop.x;
		h->src.y = crop.y;
		h->src.w = crop.w;
		h->src.h = crop.h;
	} else {	/* vendor: these, as it returns them */
		h->src.bg_h = bg.w;
		h->src.x = crop.y;
		h->src.y = crop.x;
		h->src.w = crop.w;
		h->src.h = crop.w;
	}
	h->dst.min_w = 64;
	h->dst.min_h = 32;
	h->dst.max_w = 0x1000;
	h->dst.max_h = 0x1000;
	h->dst.bg_w = d[0].w;
	h->dst.bg_h = d[0].h;
	h->dst.x = d[1].x;
	h->dst.y = d[1].y;
	h->dst.w = d[1].w;
	h->dst.h = d[1].h;
	h->dst.hole_x = d[3].x;
	h->dst.hole_y = d[3].y;
	h->dst.hole_w = d[3].w;
	h->dst.hole_h = d[3].h;
	return 0;
}

/* ---- /dev/kflow_vpe commands on the settings ---- */

#define VPE68_IOC_NR(cmd)	((cmd) & 0xff)
#define VPE68_IOC_TYPE(cmd)	(((cmd) >> 8) & 0xff)
#define VPE68_IOC_IS_GET(cmd)	((((cmd) >> 30) & 3) == 3)	/* _IOWR */
#define VPE68_IOC_IS_SET(cmd)	((((cmd) >> 30) & 3) == 1)	/* _IOW */

/* the bytes each command carries (its structure; 0: no such command) */
static inline unsigned int vpe68_ioc_size(unsigned int nr)
{
	switch (nr) {
	case 100: return sizeof(fd_pipe_mode_t);
	case 111: case 121: case 130: case 210: return sizeof(fd_en_info_t);
	case 132: return sizeof(fd_sharpen_out_t);
	case 112: return sizeof(fd_mrnr_param_t);
	case 122: return sizeof(fd_tmnr_param_t);
	case 123: return sizeof(fd_tmnr_map_idx_t);
	case 126: return sizeof(fd_tmnr_buf_info_t);
	case 131: return sizeof(fd_sharpen_param_t);
	case 140: return sizeof(sca_info_set_t);
	case 141: return sizeof(fd_edgesmooth_param_t);
	case 180: return sizeof(fd_sca_buf_info_t);
	case 181: return sizeof(fd_sca_yuv_range_t);
	case 200: return sizeof(palette_config_t);
	case 201: return sizeof(mask_win_t);
	case 202: return sizeof(mask_param_t);
	case 203: return sizeof(mask_bitmap_t);
	case 204: return sizeof(mask_mosaic_block_t);
	case 207: return sizeof(pat_img_info_t);
	case 208: return sizeof(pat_img_sel_info_t);
	case 211: return sizeof(md_win_size_t);
	case 212: return sizeof(md_buf_info_t);
	case 213: return sizeof(md_evt_info_t);
	case 214: return sizeof(md_sts_info_t);
	case 215: return sizeof(md_param_info_t);
	case 216: return sizeof(md_lv_vplane_info_t);
	case 217: return sizeof(init_info_t);
	case 219: return sizeof(vpe_hw_info_t);
	case 220: case 221: case 222: case 225: case 226: return sizeof(int32_t);
	default: return 0;
	}
}

/*
 * A set command that hands kflow_vpe physical addresses for the engine to
 * read or write (a pattern image, TMNR's motion buffers, the scaler's
 * working buffer): /dev/kflow_vpe takes it only with CAP_SYS_RAWIO, as
 * /dev/mem; clearing them (0) is free.
 */
static inline int vpe68_ioc_phys(unsigned int nr, const void *arg)
{
	switch (nr) {
	case 126: {
		const fd_tmnr_buf_info_t *p = arg;

		return p->pbuf_addr[0] || p->pbuf_addr[1];
	}
	case 180: return ((const fd_sca_buf_info_t *)arg)->pbuf_addr != 0;
	case 207: return ((const pat_img_info_t *)arg)->buf_addr != 0;
	default: return 0;
	}
}

/*
 * A built job the engine did not take: its source is not TMNR's reference
 * for the fd's next job (that one starts again from its own source, as
 * after TMNR is turned on). The motion buffers' turn stays taken (vendor).
 */
static inline void vpe68_unref(struct vpe68_fd *f, const struct vpe321_config_s *c)
{
	if (f && (c->func_mode & FUNC_TMNR_EN) && f->ref_pa == c->glb_img_info.src_addr)
		f->ref_pa = 0;
}

/*
 * One command on arg (a kernel copy of vpe68_ioc_size() bytes; a get fills
 * it in). 0 or a negative errno; INIT / UNINIT are the module's.
 */
static inline int vpe68_ctl(struct vpe68_ctx *x, unsigned int cmd, void *arg)
{
	unsigned int nr = VPE68_IOC_NR(cmd);
	int get = VPE68_IOC_IS_GET(cmd), set = VPE68_IOC_IS_SET(cmd), fd;
	struct vpe68_fd *s;

	if (VPE68_IOC_TYPE(cmd) != VPE_IOC_MAGIC || (!get && !set) || !vpe68_ioc_size(nr))
		return -EINVAL;
	if (nr == 219)	/* vendor: 1 when it knows the formats */
		return get && !vpe68_hw_info(arg) ? 1 : -EPERM;
	if (nr == 217 || nr == 218)
		return -ENOTTY;
	switch (nr) {	/* the global settings */
	case 140:
		if (get)
			memcpy((char *)arg + 4, (char *)&x->g.sca + 4, sizeof(sca_info_set_t) - 4);
		else
			memcpy((char *)&x->g.sca + 4, (char *)arg + 4, sizeof(sca_info_set_t) - 4);
		return 0;
	case 200: {
		palette_config_t *p = arg;

		if (p->idx >= VPE68_PALETTE)
			return -EINVAL;
		if (get)
			*p = x->g.palette[p->idx];
		else
			x->g.palette[p->idx] = *p;
		return 0;
	}
	case 207: {
		pat_img_info_t *p = arg;
		unsigned int i = p->index;

		if (i >= MAX_VPE_PATTERN_COUNT)
			return -EINVAL;
		if (get) {
			*p = x->g.pat_img[i];
			p->index = i;
		} else {
			x->g.pat_img[i] = *p;
		}
		return 0;
	}
	default:
		break;
	}
	fd = *(int *)arg;	/* per fd from here: the fd is the first word */
	s = vpe68_ctx_fd(x, fd);
	if (!s)
		return -EINVAL;
	if (set)
		s->used = 1;
	switch (nr) {
	case 100: {
		fd_pipe_mode_t *p = arg;

		if (get) {
			p->mode = (int8_t)s->pipe_mode;
		} else {
			if (p->mode < 0 || p->mode > 5)
				return -EINVAL;
			s->pipe_mode = p->mode;
		}
		return 0;
	}
	case 111: case 121: case 130: case 210: {
		fd_en_info_t *p = arg;
		unsigned char *v = nr == 111 ? &s->mrnr_en : nr == 121 ? &s->tmnr_en :
				   nr == 130 ? &s->shp_en : &s->md_en;

		if (get) {
			p->enable = *v;
		} else {
			*v = !!p->enable;
			if (nr == 121 && !*v) {	/* vendor: references and turns dropped */
				s->mtn_init = 0;
				s->ref_pa = 0;
			}
		}
		return 0;
	}
	case 132: {
		fd_sharpen_out_t *p = arg;

		if (get) {
			p->out_sel = s->shp_out_sel;
		} else {
			if (p->out_sel < 0 || p->out_sel > 1)
				return -EINVAL;
			s->shp_out_sel = p->out_sel;
		}
		return 0;
	}
	case 112: {
		fd_mrnr_param_t *p = arg;

		if (get)
			p->param = s->mrnr;
		else
			s->mrnr = p->param;
		return 0;
	}
	case 122: {
		fd_tmnr_param_t *p = arg;

		if (get)
			p->param = s->tmnr;
		else
			s->tmnr = p->param;
		return 0;
	}
	case 123: {
		fd_tmnr_map_idx_t *p = arg;

		if (get) {
			p->map_en = s->tmnr_map.map_en;
			p->map_idx = s->tmnr_map.map_idx;
		} else {
			if (p->map_idx < 0 || p->map_idx > 2)
				return -EINVAL;
			s->tmnr_map = *p;
		}
		return 0;
	}
	case 126: {
		fd_tmnr_buf_info_t *p = arg;

		if (get) {
			*p = s->tmnr_buf;
			p->fd = fd;
		} else {
			s->tmnr_buf = *p;
		}
		return 0;
	}
	case 131: {
		fd_sharpen_param_t *p = arg;

		if (get) {
			p->param = s->shp;
		} else {
			if (p->param.edge_weight_src_sel > 1 || p->param.blend_inv_gamma > 128)
				return -EINVAL;
			s->shp = p->param;
		}
		return 0;
	}
	case 141: {
		fd_edgesmooth_param_t *p = arg;

		if (get)
			p->param = s->es;
		else
			s->es = p->param;
		return 0;
	}
	case 180: {
		fd_sca_buf_info_t *p = arg;

		if (get) {
			if (!s->wk_buf.pbuf_addr)
				return -EPERM;	/* vendor: none set yet */
			*p = s->wk_buf;
			p->fd = fd;
		} else {
			s->wk_buf = *p;
		}
		return 0;
	}
	case 181: {
		fd_sca_yuv_range_t *p = arg;

		if (get) {
			p->yuv_range = (sca_range_t)s->yuv_range;
		} else {
			if ((int)p->yuv_range < 0 || p->yuv_range >= VPE_RANGE_MAXTYPE)
				return -EINVAL;
			s->yuv_range = p->yuv_range;
		}
		return 0;
	}
	case 201: case 202: {
		int i = ((int *)arg)[1];

		if (i < 0 || i >= VPE68_MASKS)
			return -EINVAL;
		if (!get)
			s->mask_set = 1;
		if (nr == 201) {
			if (get) {
				*(mask_win_t *)arg = s->mask_win[i];
			} else {
				s->mask_win[i] = *(mask_win_t *)arg;
				/* vendor: lines made now, kept when a later window is refused */
				if (s->mask_win[i].enable &&
				    vpe68_mask_lines(s->mask_win[i].point, s->mask_line[i]))
					s->mask_win[i].enable = 0;
			}
		} else {
			if (get)
				*(mask_param_t *)arg = s->mask_param[i];
			else if (((mask_param_t *)arg)->alpha < 0 ||
				 ((mask_param_t *)arg)->alpha > 256)
				return -EINVAL;	/* the engine takes 256 - alpha */
			else
				s->mask_param[i] = *(mask_param_t *)arg;
		}
		return 0;
	}
	case 203:
		if (get) {
			*(mask_bitmap_t *)arg = s->mask_bitmap;
		} else {
			s->mask_bitmap = *(mask_bitmap_t *)arg;
			s->mask_set = 1;
		}
		return 0;
	case 204:
		if (get) {
			*(mask_mosaic_block_t *)arg = s->mosaic;
		} else {
			s->mosaic = *(mask_mosaic_block_t *)arg;
			s->mask_set = 1;
		}
		return 0;
	case 208: {
		pat_img_sel_info_t *p = arg;

		if (get) {
			*p = s->pat_sel;
			p->fd = fd;
		} else {
			if (p->index != VPE_PATTERN_SEL_DISABLE && p->index >= MAX_VPE_PATTERN_COUNT)
				return -EINVAL;
			s->pat_sel = *p;
		}
		return 0;
	}
	case 211: {
		md_win_size_t *p = arg;

		if (!set || p->width != p->height || (p->width != 16 && p->width != 32))
			return -EINVAL;
		s->md_win = *p;
		s->md_param[0][VPE_IOC_MD_PARAM_DXDY] = 8192 / (p->width * p->height);
		return 0;
	}
	case 212:
		if (!set)
			return -EINVAL;
		s->md_buf = *(md_buf_info_t *)arg;
		return 0;
	case 213: {
		md_evt_info_t *p = arg;

		if (!get)
			return -EINVAL;
		/*
		 * the windows of the fd's last finished MD job and its event
		 * buffer (the map itself is read there); the vendor polls up
		 * to 200 ms for a first job, this answers at once
		 */
		p->region = s->md_region;
		p->region.win_size.fd = p->fd;
		p->evt_buf.ddr_id = s->md_buf.evt_buf.ddr_id;
		p->evt_buf.p_addr = s->md_buf.evt_buf.p_addr;
		p->evt_buf.size = s->md_buf.evt_buf.size;
		p->timestamp = VPE68_NOW();
		return 0;
	}
	case 214: {
		md_sts_info_t *p = arg;

		if (!get)
			return -EINVAL;
		p->value = p->id == VPE_IOC_MD_STS_TAMPER ? s->md_tamper : s->md_scene;
		return 0;
	}
	case 215: {
		md_param_info_t *p = arg;

		unsigned int l;

		if (p->level >= MD_LV_MAX || (unsigned int)p->id >= VPE_IOC_MD_PARAM_MAX)
			return -EINVAL;
		l = vpe68_md_global(p->id) ? 0 : p->level;
		if (get) {
			p->value = s->md_param[l][p->id];
		} else if (p->id == VPE_IOC_MD_PARAM_RST) {
			s->md_clr = !!p->value;		/* the next job clears */
		} else if (p->id == VPE_IOC_MD_PARAM_TYPE) {
			if (p->value != 1)
				return -EINVAL;		/* the vendor takes type 1 only */
		} else {
			s->md_param[l][p->id] = p->value;
		}
		return 0;
	}
	case 216:
		if (get)
			*(md_lv_vplane_info_t *)arg = s->md_vplane;
		else
			s->md_vplane = *(md_lv_vplane_info_t *)arg;
		return 0;
	case 220: case 221: case 222: case 225: case 226: {
		/* forget the fd's settings of a block */
		const struct vpe68_fd *d = vpe68_fd_default();

		if (!set)
			return -EINVAL;
		if (nr == 220) {
			s->mrnr_en = 0;
			s->mrnr = d->mrnr;
		} else if (nr == 221) {
			s->tmnr_en = 0;
			s->tmnr = d->tmnr;
			memset(&s->tmnr_buf, 0, sizeof(s->tmnr_buf));
			memset(&s->tmnr_map, 0, sizeof(s->tmnr_map));
		} else if (nr == 222) {
			s->shp_en = d->shp_en;
			s->shp = d->shp;
			s->shp_out_sel = 0;
		} else if (nr == 225) {
			memcpy(s->mask_win, d->mask_win, sizeof(d->mask_win));
			memcpy(s->mask_param, d->mask_param, sizeof(d->mask_param));
			s->mosaic = d->mosaic;
			memset(&s->mask_bitmap, 0, sizeof(s->mask_bitmap));
		} else {
			s->md_en = 0;
			s->md_win = d->md_win;
			memset(&s->md_buf, 0, sizeof(s->md_buf));
			memcpy(s->md_param, d->md_param, sizeof(d->md_param));
			memset(&s->md_region, 0, sizeof(s->md_region));
			s->md_frame = 0;
			s->md_clr = 0;
		}
		return 0;
	}
	default:
		return -EINVAL;	/* TMNR_STA_*: no handler (the vendor's has none either) */
	}
}

#endif
