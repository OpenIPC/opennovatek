/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_kdrv_vpe: hardware-independent part. Job checks, the register
 * values of a job, scaling factors and the link-list encoding. Built into
 * the module and, on the host, into tests/kdrv_vpe_test.c.
 *
 * Register offsets and fields are NA51103's (docs/vpe.md says where each
 * one comes from). Written from that description; no vendor code.
 */
#ifndef _VPE_DRV_LOGIC_H_
#define _VPE_DRV_LOGIC_H_

#ifdef __KERNEL__
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/types.h>
#endif
#include <kdrv_videoprocess/kdrv_vpe.h>

/* ---- registers ---- */

#define VPE_REG_SIZE		0x1040

#define VPE_CTRL		0x000	/* [0] sw reset, [30] single fire, [31] list fire */
#define VPE_CTRL_START		(1u << 30)
#define VPE_CTRL_LL_FIRE	(1u << 31)
#define VPE_FUNC_EN		0x004	/* [3] sharpen, [4] mrnr, [5] tmnr, [15:8] mask windows */
#define VPE_FUNC_SHP		(1u << 3)
#define VPE_FUNC_MRNR		(1u << 4)
#define VPE_FUNC_TMNR		(1u << 5)
#define VPE_SRC_CTRL		0x008	/* see vpe_src_ctrl() */
#define VPE_SRC_SIZE		0x010	/* [13:0] width, [29:16] height */
#define VPE_PROC_SIZE		0x01C	/* [13:0] height, [28:16] width */
#define VPE_PROC_YSTART		0x020	/* [12:0] */
#define VPE_MRNR_C_DET_CB	0x130	/* [25:16] */
#define VPE_MRNR_C_DET_CR	0x138	/* [25:16] */
#define VPE_MRNR_Y_SMOOTH1	0x140	/* 8 bytes, 0x140..0x147 */
#define VPE_MRNR_Y_SMOOTH2	0x148	/* 8 bytes, 0x148..0x14f */
#define VPE_MRNR_NR_STR		0x168	/* [3:0] y1, [7:4] y2, [23:20] c */
#define VPE_SHP_EDGE_WEIGHT	0x240	/* [0] src sel, [15:8] th, [23:16] gain, [31:24] noise lvl */
#define VPE_SHP_STRENGTH	0x244	/* [7:0] edge1, [15:8] edge2, [23:16] flat */
#define VPE_SHP_CLIP		0x248	/* [7:0] coring, [15:8] blend, [23:16] bright, [31:24] dark */
#define VPE_SHP_NOISE_CURVE	0x24C	/* 17 bytes, 0x24c..0x25c[7:0] */
#define VPE_PALETTE(i)		(0x260 + 4 * (i))	/* [7:0] Y, [15:8] Cb, [23:16] Cr */
/*
 * The order of the optional stages (MRNR, TMNR, sharpen), a byte each
 * in 0x3C0: [7:4] the stage's place (1..3), [3:0] that place - 1; 0xFF a
 * stage that is not used. 0x3C4 [7:4]: how many are used. The vendor
 * writes both in every job (vpe_drv_pipe_proc: 0x00FFFFFF and 0 without
 * any stage); the engine's reset value 0 leaves it stalled in the first
 * job on silicon (NT98332), with no interrupt (qemu-bench ignores them).
 */
#define VPE_PIPE1		0x3C0
#define VPE_PIPE2		0x3C4
#define VPE_DMA_LL		0x300	/* list address, 0x304 [3:0] bits 35:32 */
#define VPE_DMA_LL_HI		0x304
#define VPE_DMA_SRC		0x308	/* source Y, 0x30c [3:0] bits 35:32 */
#define VPE_DMA_SRC_HI		0x30C
#define VPE_DMA_OUT(r)		(0x360 + 8 * (r))	/* output r frame Y; +4 bits 35:32 */
#define VPE_INT_STS		0x400	/* write 1 to clear */
#define VPE_INT_EN		0x404
#define VPE_INT_FRAME_END	(1u << 0)
#define VPE_INT_LL_ERR		(1u << 1)
#define VPE_INT_LL_END		(1u << 2)
#define VPE_INT_DMA0_ERR	(1u << 3)
#define VPE_INT_DMA1_ERR	(1u << 4)
#define VPE_LL_STS(id)		(0x490 + 4 * ((id) >> 3))	/* 4 bits a job id */

/* output (resolution) r blocks, r = 0..3 */
#define VPE_RES(r, o)		(0x500 + 0x80 * (r) + (o))
#define VPE_RES_CTRL		0x00	/* see vpe_res_ctrl() */
#define VPE_RES_SCA_H		0x08	/* [13:0] scaled height */
#define VPE_RES_DST_SIZE	0x0C	/* [13:0] frame width, [29:16] height */
#define VPE_RES_OUT_V		0x10	/* [12:0] window y, [29:16] height */
#define VPE_RES_RLT_V		0x14
#define VPE_RES_PIP_V		0x18
#define VPE_RES_SCA_CROP_V	0x1C
#define VPE_RES_SCA_CTRL	0x20	/* [1:0] y luma, [3:2] x luma, [5:4] y chroma, [7:6] x chroma, [8] */
#define VPE_RES_SCA_STEP	0x24	/* [15:0] h step, [31:16] v step (1.0 = 0x1000) */
#define VPE_RES_SCA_HFAC	0x28	/* [12:0] divisor, [23:16] averaging mask */
#define VPE_RES_SCA_VFAC	0x2C
#define VPE_RES_LPF_H		0x30	/* 0x30 [9:0] [25:16], 0x34 [9:0] [25:16] */
#define VPE_RES_LPF_V		0x38
#define VPE_RES_TC_CROP_V	0x40
#define VPE_RES_COL_SCA_W	0x50	/* column 0: [11:0] scaled width */
#define VPE_RES_COL_OUT	0x54	/* [12:0] x, [27:16] width */
#define VPE_RES_COL_RLT	0x58	/* [10:0] x, [27:16] width */
#define VPE_RES_COL_PIP	0x5C
#define VPE_RES_COL_SCA_CROP	0x60
#define VPE_RES_COL_TC_CROP	0x64	/* + [31] */
#define VPE_RES_COL_SCA_FAC	0x68	/* [17:0] initial phase */

/*
 * The column registers (0x550..0x568 of each output, 0x800..0x81c) hold
 * one column; a job of n columns is n list segments joined by NEXT
 * commands, each rewriting them.
 */
#define VPE_COL_PROC		0x800	/* [11:0] width, [28:16] x start */
#define VPE_COL_TMNR_REF_X	0x804	/* [12:0] reference read x, [28:16] reference write x */
#define VPE_COL_TMNR_REFW_CROP	0x808	/* [12:0] x, [27:16] width, [31] enable */
#define VPE_COL_X		0x818	/* [12:0] the column's x in the processed part ("colx") */

/* TMNR */
#define VPE_TMNR_REFR_SIZE	0x014	/* [13:0] width, [29:16] height */
#define VPE_TMNR_REFW_SIZE	0x018
#define VPE_TMNR_REFW_YSTART	0x024	/* [12:0] */
#define VPE_TMNR_CTRL		0x170	/* see vpe_prog_tmnr() */
#define VPE_TMNR_MTN_TH		0x174	/* [7:0] y k1, [15:8] y k2, [23:16] c k1, [31:24] c k2 */
#define VPE_TMNR_DITHER		0x178	/* [4] en, [6:5] y, [9:8] u, [12:11] v */
#define VPE_TMNR_NR_STR		0x17C	/* [7:0] y 3d, [15:8] c 3d, [23:16] y 2d, [31:24] c 2d */
#define VPE_TMNR_Y_MODEL(i)	(0x180 + 8 * (i))	/* base | std << 16, +4 coefa | coefb << 16 */
#define VPE_TMNR_CB_MODEL(i)	(0x1C0 + 4 * (i))	/* mean | std << 16 */
#define VPE_TMNR_CR_MODEL(i)	(0x1E0 + 4 * (i))
#define VPE_TMNR_LUT_Y_2D	0x200	/* four bytes each */
#define VPE_TMNR_LUT_Y_3D_1	0x20C
#define VPE_TMNR_LUT_Y_3D_2	0x218
#define VPE_TMNR_LUT_C_2D	0x224
#define VPE_TMNR_SEED_Y		0x228	/* and 0x22c */
#define VPE_TMNR_LUT_C_3D	0x230
#define VPE_TMNR_FCS		0x234	/* [0] en, [7:4] strength, [15:8] threshold */
#define VPE_TMNR_REF_CTRL	0x238	/* [0] source as reference, [2:1] output filter, [3] YCC mode */
#define VPE_TMNR_SEED_C		0x23C
#define VPE_DMA_TMNR_REFR	0x310	/* +4 bits 35:32 */
#define VPE_DMA_TMNR_REFW	0x318
#define VPE_DMA_TMNR_MTN_R	0x320
#define VPE_DMA_TMNR_MTN_W	0x328
#define VPE_TMNR_YCC_QTBL	0xB88	/* 0xb88 a constant, 0xb8c..0xb98 16 bytes */

/* privacy mask */
#define VPE_MASK_MOSAIC		0xA00	/* [23:16] block width, [31:24] height */
#define VPE_MASK_WIN(k)		(0xA08 + 0x24 * (k))	/* [1:0] mosaic, [6:4] palette, [9:8] area, [24:16] 256 - alpha */
#define VPE_MASK_LINE(k, j)	(0xA0C + 0x24 * (k) + 8 * (j))	/* a | b << 16, +4 c[29:0] | outside << 30 */

/* ---- link list commands (64 bits: lo = value, hi = command) ---- */

#define VPE_LL_CMD_WRITE	0x8F000000u	/* | offset[12:0]; byte enables [27:24] */
#define VPE_LL_CMD_NEXT		0x20000000u	/* | next[39:32]... see vpe_ll_next() */
#define VPE_LL_CMD_END		0x00000000u

/* ---- formats ---- */

/* the SRC_CTRL [12:10] format code of an input format, -1 if not an input */
static inline int vpe_src_fmt_reg(enum vpe_drv_fmt f)
{
	switch (f) {
	case VPE_DRV_YUV422:		return 0;
	case VPE_DRV_YUV420_SP:		return 4;
	case VPE_DRV_YUV420_SCE:	return 3;
	case VPE_DRV_YUV420_16X2:	return 7;
	case VPE_DRV_FMT_NONE:		return 0;
	default:			return -1;
	}
}

/* the RES_CTRL [13:11] format code of an output format, -1 if not one */
static inline int vpe_dst_fmt_reg(enum vpe_drv_fmt f)
{
	switch (f) {
	case VPE_DRV_YUV422:		return 0;
	case VPE_DRV_YUV420_SP:		return 2;
	case VPE_DRV_YUV420_SCE:	return 3;
	case VPE_DRV_Y_SCE:		return 4;
	case VPE_DRV_YUV420_HEVC:	return 5;
	default:			return -1;
	}
}

static const unsigned char vpe_rot_reg[VPE_DRV_ROT_MAX] = { 0, 2, 3 };
static const unsigned char vpe_drt_reg[VPE_DRV_DRT_MAX] = { 0, 2, 3 };

/* ---- alignment tables (the vendor's, per format) ---- */

static const struct vpe_drv_src_align_info vpe_src_align_tab[] = {
	{ VPE_DRV_YUV422,	{ 1, 1, 8, 2 },  { 2, 2, 8, 2 } },
	{ VPE_DRV_YUV420_SP,	{ 1, 1, 16, 2 }, { 2, 2, 8, 2 } },
	{ VPE_DRV_YUV420_SCE,	{ 1, 1, 32, 2 }, { 2, 2, 8, 2 } },
	{ VPE_DRV_YUV420_16X2,	{ 1, 1, 16, 4 }, { 2, 2, 8, 2 } },
};

static const struct vpe_drv_dst_align_info vpe_dst_align_tab[] = {
	{ VPE_DRV_YUV422,	{ 1, 1, 8, 2 },  { 2, 2, 2, 2 },   { 2, 2, 2, 2 }, { 2, 2, 2, 2 } },
	{ VPE_DRV_YUV420_SP,	{ 1, 1, 16, 2 }, { 2, 2, 2, 2 },   { 2, 2, 2, 2 }, { 2, 2, 2, 2 } },
	{ VPE_DRV_YUV420_SCE,	{ 1, 1, 32, 2 }, { 32, 2, 32, 2 }, { 2, 2, 2, 2 }, { 32, 2, 32, 2 } },
	{ VPE_DRV_Y_SCE,	{ 1, 1, 16, 2 }, { 2, 2, 2, 2 },   { 2, 2, 2, 2 }, { 2, 2, 2, 2 } },
	{ VPE_DRV_YUV420_HEVC,	{ 1, 1, 32, 2 }, { 32, 2, 32, 2 }, { 2, 2, 2, 2 }, { 32, 2, 32, 2 } },
};

#define VPE_ARRAY_SIZE(a)	(int)(sizeof(a) / sizeof((a)[0]))

/* limits */
#define VPE_MIN_SRC		64	/* GET_HW_SPEC_INFO: source 64..8192 */
#define VPE_MAX_SRC		8192
#define VPE_MIN_RLT		64	/* the vendor refuses smaller results */
#define VPE_MAX_DST		8192

static inline const struct vpe_drv_src_align_info *vpe_src_align(enum vpe_drv_fmt f)
{
	int i;

	for (i = 0; i < VPE_ARRAY_SIZE(vpe_src_align_tab); i++)
		if (vpe_src_align_tab[i].fmt == f)
			return &vpe_src_align_tab[i];
	return NULL;
}

static inline const struct vpe_drv_dst_align_info *vpe_dst_align(enum vpe_drv_fmt f)
{
	int i;

	for (i = 0; i < VPE_ARRAY_SIZE(vpe_dst_align_tab); i++)
		if (vpe_dst_align_tab[i].fmt == f)
			return &vpe_dst_align_tab[i];
	return NULL;
}

static inline int vpe_aligned(unsigned int v, unsigned int a)
{
	return a <= 1 || v % a == 0;
}

static inline int vpe_roi_aligned(const struct vpe_drv_roi *r, const struct vpe_drv_roi *a)
{
	return vpe_aligned(r->x, a->x) && vpe_aligned(r->y, a->y) &&
	       vpe_aligned(r->w, a->w) && vpe_aligned(r->h, a->h);
}

/*
 * The engine's frame: the engine sees the whole source turned and
 * flipped, and the processed part, the columns and the scaler crops are
 * given in that picture -- the vendor's vpe_eng_column_sca_config: an H
 * flip's crop x is W - (x + w), a V flip's y H - (y + h), a clockwise
 * turn's (H - (y + h), x, h, w), a counter-clockwise one's (y, W - (x +
 * w), h, w); an output's scaler crop the same within the crop. The
 * columns are then planned left to right in that frame, so a flipped
 * job of several columns is mirrored as a whole.
 */
static inline void vpe_eng_rect(unsigned int rot, unsigned int flip, unsigned int W,
				unsigned int H, struct vpe_drv_roi *r)
{
	struct vpe_drv_roi o = *r;

	if (rot == VPE_DRV_ROT_CW) {
		r->x = H - o.y - o.h;
		r->y = o.x;
		r->w = o.h;
		r->h = o.w;
	} else if (rot == VPE_DRV_ROT_CCW) {
		r->x = o.y;
		r->y = W - o.x - o.w;
		r->w = o.h;
		r->h = o.w;
	} else {
		if (flip & VPE_DRV_FLIP_H)
			r->x = W - o.x - o.w;
		if (flip & VPE_DRV_FLIP_V)
			r->y = H - o.y - o.h;
	}
}

/* the source crop in the engine's frame (as given without a source) */
static inline struct vpe_drv_roi vpe_eng_crop(const struct vpe_drv_in_info *in)
{
	struct vpe_drv_roi r = in->crop;

	if (in->fmt != VPE_DRV_FMT_NONE)
		vpe_eng_rect(in->rot, in->flip, in->bg.w, in->bg.h, &r);
	return r;
}

/* the effective rectangles of an output: defaults filled in */
struct vpe_out_geo {
	struct vpe_drv_roi sca_crop;	/* in the engine frame's crop */
	struct vpe_drv_roi win;		/* in the frame */
	struct vpe_drv_roi rlt;		/* in window coordinates */
	struct vpe_drv_roi pip;		/* in window coordinates, w = 0: none */
};

static inline void vpe_out_geometry(const struct vpe_drv_in_info *in,
				    const struct vpe_drv_out_info *o, struct vpe_out_geo *g)
{
	g->sca_crop = o->sca_crop;
	if (!g->sca_crop.w || !g->sca_crop.h) {
		g->sca_crop.x = g->sca_crop.y = 0;
		g->sca_crop.w = in->crop.w;
		g->sca_crop.h = in->crop.h;
	}
	if (in->fmt != VPE_DRV_FMT_NONE)
		vpe_eng_rect(in->rot, in->flip, in->crop.w, in->crop.h, &g->sca_crop);
	g->win = o->win;
	g->rlt = o->rlt;
	if (!g->rlt.w || !g->rlt.h) {
		g->rlt.x = g->rlt.y = 0;
		g->rlt.w = g->win.w;
		g->rlt.h = g->win.h;
	}
	g->pip = o->pip;
	if (!g->pip.w || !g->pip.h)
		memset(&g->pip, 0, sizeof(g->pip));
}

/* ---- scaling factors ---- */

/* 4.12 step from n source to m destination pixels, rounded; 0x1000 = 1:1 */
static inline unsigned int vpe_sca_step(unsigned int n, unsigned int m)
{
	if (n < 2 || m < 2)
		return 0x1000;
	return ((n - 1) * 0x1000 + (m - 1) / 2) / (m - 1);
}

/*
 * Downscaling averages pixels: per step range a divisor (0x1000 / the
 * number of pixels averaged) and a mask of the taps used. The tables are
 * the vendor's (horizontal, and vertical outside its 4:2:0 chroma mode).
 */
static inline unsigned int vpe_sca_div(unsigned int step)
{
	if (step <= 0x1000) return 0x1000;
	if (step <= 0x2000) return 0x800;
	if (step <= 0x3000) return 0x555;
	if (step <= 0x4000) return 0x400;
	if (step <= 0x5000) return 0x333;
	if (step <= 0x6000) return 0x2ab;
	if (step <= 0x7000) return 0x249;
	return 0x200;
}

static inline unsigned int vpe_sca_h_mask(unsigned int step)
{
	if (step <= 0x1000) return 0x08;
	if (step <= 0x2000) return 0x18;
	if (step < 0x3000) return 0x38;
	if (step == 0x3000) return 0x1c;
	if (step <= 0x4000) return 0x3c;
	if (step < 0x5000) return 0x7c;
	if (step == 0x5000) return 0x3e;
	if (step <= 0x6000) return 0x7e;
	if (step < 0x7000) return 0xfe;
	if (step == 0x7000) return 0x7f;
	return 0xff;
}


/* ---- columns ---- */

#define VPE_COL_MAX_W		2048	/* source pixels a column processes */
#define VPE_COL_MAX_ROT_H	512	/* rotated: source lines a column processes */
#define VPE_MAX_COLS		32

struct vpe_col {
	unsigned short s0, sw;		/* source x (in the crop) and width, with margins */
	unsigned short k0, kw;		/* the scaler's input in the column: what o0..o0+ow maps to */
	unsigned short o0, ow;		/* window x (in the window) and width */
	unsigned int phase;		/* 4.12 position of o0 from k0 (< 1 pixel) */
};

struct vpe_plan {
	int n;
	struct vpe_col col[VPE_MAX_COLS];
};

/* the first enabled output, or -1 */
static inline int vpe_first_out(const struct vpe_drv_job_cfg *c)
{
	int r;

	for (r = 0; r < VPE_DRV_OUT_MAX; r++)
		if (c->out[r].en)
			return r;
	return -1;
}

/*
 * Splits the job into columns: one if the source crop fits a column,
 * else the window of the (single) output is cut into n parts of equal
 * width (aligned); each part reads the source it maps to plus a margin
 * for the scaler's taps (s0, sw), its scaler input crop is the mapped
 * part (k0, kw) and its phase the fraction of a pixel o0 starts at.
 * Returns 0, or -1 with msg.
 */
static inline int vpe_col_plan(const struct vpe_drv_job_cfg *c, struct vpe_plan *pl,
			       char *msg, int len)
{
	const struct vpe_drv_in_info *in = &c->in;
	const struct vpe_drv_out_info *o;
	struct vpe_drv_roi ec = vpe_eng_crop(in);
	unsigned int sw, ww, step, margin, align, n, k, maxw = VPE_COL_MAX_W;
	int r = vpe_first_out(c);

	pl->n = 1;
	memset(&pl->col[0], 0, sizeof(pl->col[0]));
	if (r < 0) {
		snprintf(msg, len, "no output enabled");
		return -1;
	}
	o = &c->out[r];
	sw = in->fmt == VPE_DRV_FMT_NONE ? o->win.w : ec.w;
	pl->col[0].sw = sw;
	pl->col[0].ow = o->win.w;
	/* turned, a column is a band of at most 512 source lines */
	if (in->fmt != VPE_DRV_FMT_NONE && in->rot != VPE_DRV_ROT_NONE)
		maxw = VPE_COL_MAX_ROT_H;
	if (sw <= maxw)
		return 0;
	for (k = r + 1; k < VPE_DRV_OUT_MAX; k++)
		if (c->out[k].en) {
			snprintf(msg, len, "a source of %u needs columns: one output only", sw);
			return -1;
		}
	if (in->fmt != VPE_DRV_FMT_NONE &&
	    ((o->sca_crop.w && o->sca_crop.w != in->crop.w) ||
	     (o->sca_crop.h && o->sca_crop.h != in->crop.h))) {
		snprintf(msg, len, "a source of %u needs columns: no scaler crop", sw);
		return -1;
	}
	ww = o->win.w;
	step = vpe_sca_step(sw, ww);
	margin = in->fmt == VPE_DRV_FMT_NONE ? 0 : 16 * ((step + 0xfff) >> 12);
	if (margin > 48)
		margin = 48;
	align = (o->fmt == VPE_DRV_YUV420_SCE || o->fmt == VPE_DRV_YUV420_HEVC) ? 32 : 16;
	for (n = (sw + maxw - 2 * margin - 1) / (maxw - 2 * margin);
	     n <= VPE_MAX_COLS; n++) {
		unsigned int part = (ww / n) & ~(align - 1), o0 = 0;
		int ok = part >= 64;

		for (k = 0; ok && k < n; k++) {
			struct vpe_col *col = &pl->col[k];
			unsigned int o1 = k == n - 1 ? ww : o0 + part;
			unsigned long long a = (unsigned long long)o0 * step;
			unsigned long long b = (unsigned long long)(o1 - 1) * step;
			unsigned int s0 = (unsigned int)(a >> 12), s1 = (unsigned int)((b + 0xfff) >> 12) + 1;
			unsigned int k0 = s0, k1 = s1 > sw ? sw : s1;

			s0 = s0 > margin ? (s0 - margin) & ~7u : 0;
			s1 += margin;
			if (s1 > sw)
				s1 = sw;
			s1 = s0 + ((s1 - s0 + 7) & ~7u);
			if (s1 > sw)
				s1 = sw;
			if (s1 - s0 > maxw) {
				ok = 0;
				break;
			}
			col->s0 = s0;
			col->sw = s1 - s0;
			col->k0 = k0 - s0;
			col->kw = k1 - k0;
			col->o0 = o0;
			col->ow = o1 - o0;
			col->phase = (unsigned int)(a - ((unsigned long long)k0 << 12));
			o0 = o1;
		}
		if (ok) {
			pl->n = n;
			return 0;
		}
	}
	snprintf(msg, len, "cannot split %u into columns of %u", sw, maxw);
	return -1;
}

/*
 * Checks a job as the hardware needs it and plans its columns; on failure
 * returns -1 and puts the reason in msg.
 */
static inline int vpe_job_check_plan(const struct vpe_drv_job_cfg *c, struct vpe_plan *pl,
				     char *msg, int len)
{
	const struct vpe_drv_in_info *in = &c->in;
	const struct vpe_drv_src_align_info *sa = NULL;
	int r, k, outs = 0;

#define VPE_FAIL(...) do { snprintf(msg, len, __VA_ARGS__); return -1; } while (0)
	if (in->fmt != VPE_DRV_FMT_NONE) {
		sa = vpe_src_align(in->fmt);
		if (!sa)
			VPE_FAIL("source format %d not supported", in->fmt);
		if (!in->y_addr)
			VPE_FAIL("no source address");
		if (in->bg.w < VPE_MIN_SRC || in->bg.h < VPE_MIN_SRC ||
		    in->bg.w > VPE_MAX_SRC || in->bg.h > VPE_MAX_SRC)
			VPE_FAIL("source %ux%u outside %u..%u", in->bg.w, in->bg.h,
				 VPE_MIN_SRC, VPE_MAX_SRC);
		if (!in->crop.w || !in->crop.h ||
		    in->crop.x + in->crop.w > in->bg.w || in->crop.y + in->crop.h > in->bg.h)
			VPE_FAIL("source crop (%u,%u %ux%u) outside %ux%u", in->crop.x, in->crop.y,
				 in->crop.w, in->crop.h, in->bg.w, in->bg.h);
		if (!vpe_aligned(in->bg.w, sa->bg.w) || !vpe_aligned(in->bg.h, sa->bg.h))
			VPE_FAIL("source %ux%u not aligned to %u/%u", in->bg.w, in->bg.h,
				 sa->bg.w, sa->bg.h);
		if (!vpe_roi_aligned(&in->crop, &sa->crop))
			VPE_FAIL("source crop (%u,%u %ux%u) not aligned", in->crop.x, in->crop.y,
				 in->crop.w, in->crop.h);
		if (in->rot >= VPE_DRV_ROT_MAX || in->drt >= VPE_DRV_DRT_MAX || in->flip > 3)
			VPE_FAIL("rot %d drt %d flip %u", in->rot, in->drt, in->flip);
		if (in->rot != VPE_DRV_ROT_NONE && in->flip)
			VPE_FAIL("rotation and flip together");
		if (in->uv_swap && in->fmt == VPE_DRV_YUV422)
			VPE_FAIL("uv swap with a 4:2:2 source");
	}
	for (r = 0; r < VPE_DRV_OUT_MAX; r++) {
		const struct vpe_drv_out_info *o = &c->out[r];
		const struct vpe_drv_dst_align_info *da;
		struct vpe_out_geo g;

		if (!o->en)
			continue;
		outs++;
		da = vpe_dst_align(o->fmt);
		if (!da)
			VPE_FAIL("out%d: format %d not supported", r, o->fmt);
		if (!o->y_addr)
			VPE_FAIL("out%d: no address", r);
		vpe_out_geometry(in, o, &g);
		if (!o->bg.w || !o->bg.h || o->bg.w > VPE_MAX_DST || o->bg.h > VPE_MAX_DST)
			VPE_FAIL("out%d: frame %ux%u", r, o->bg.w, o->bg.h);
		if (!g.win.w || !g.win.h || g.win.x + g.win.w > o->bg.w ||
		    g.win.y + g.win.h > o->bg.h)
			VPE_FAIL("out%d: bg(%u %u) < win(%u %u %u %u)", r, o->bg.w, o->bg.h,
				 g.win.x, g.win.y, g.win.w, g.win.h);
		if (g.rlt.x + g.rlt.w > g.win.w || g.rlt.y + g.rlt.h > g.win.h)
			VPE_FAIL("out%d: win(%u %u) < rlt(%u %u %u %u)", r, g.win.w, g.win.h,
				 g.rlt.x, g.rlt.y, g.rlt.w, g.rlt.h);
		if (g.rlt.w < VPE_MIN_RLT || g.rlt.h < VPE_MIN_RLT)
			VPE_FAIL("out%d: rlt(%u %u) < min size(%u %u)", r, g.rlt.w, g.rlt.h,
				 VPE_MIN_RLT, VPE_MIN_RLT);
		if (g.pip.w && (g.pip.x + g.pip.w > g.win.w || g.pip.y + g.pip.h > g.win.h))
			VPE_FAIL("out%d: win(%u %u) < pip(%u %u %u %u)", r, g.win.w, g.win.h,
				 g.pip.x, g.pip.y, g.pip.w, g.pip.h);
		if (sa && (o->sca_crop.w && o->sca_crop.h) &&
		    (o->sca_crop.x + o->sca_crop.w > in->crop.w ||
		     o->sca_crop.y + o->sca_crop.h > in->crop.h))
			VPE_FAIL("out%d: src crop(%u %u) < sca_in_crop(%u %u %u %u)", r,
				 in->crop.w, in->crop.h, o->sca_crop.x, o->sca_crop.y,
				 o->sca_crop.w, o->sca_crop.h);
		if (!vpe_aligned(o->bg.w, da->bg.w) || !vpe_aligned(o->bg.h, da->bg.h))
			VPE_FAIL("out%d: frame %ux%u not aligned to %u/%u", r, o->bg.w, o->bg.h,
				 da->bg.w, da->bg.h);
		if (!vpe_roi_aligned(&g.win, &da->dest) || !vpe_roi_aligned(&g.rlt, &da->rlt) ||
		    (g.pip.w && !vpe_roi_aligned(&g.pip, &da->hole)))
			VPE_FAIL("out%d: window/result/hole not aligned", r);
		if (o->out_bg_sel >= VPE_DRV_PALETTE_MAX || o->drt >= VPE_DRV_DRT_MAX)
			VPE_FAIL("out%d: bg_sel %u drt %d", r, o->out_bg_sel, o->drt);
	}
	if (!outs)
		VPE_FAIL("no output enabled");
	if (vpe_col_plan(c, pl, msg, len))
		return -1;
	if (c->tmnr.en && in->fmt != VPE_DRV_FMT_NONE) {
		const struct vpe_drv_tmnr_param *t = &c->tmnr;

		if (!t->mtn_addr || t->mtn_size < vpe_tmnr_mtn_size(vpe_eng_crop(in).h, pl->n))
			VPE_FAIL("tmnr: motion buffer %u < %u", t->mtn_addr ? t->mtn_size : 0,
				 vpe_tmnr_mtn_size(vpe_eng_crop(in).h, pl->n));
		if (!t->src_as_ref && !t->refr_addr)
			VPE_FAIL("tmnr: no reference");
		if (t->refw_en && !t->refw_addr)
			VPE_FAIL("tmnr: reference write without an address");
		if (in->rot != VPE_DRV_ROT_NONE)
			VPE_FAIL("tmnr with rotation");
	}
	for (k = 0; k < VPE_DRV_MASK_MAX; k++) {
		const struct vpe_drv_mask_win *m = &c->mask.win[k];

		if (m->en && (m->pal_sel >= VPE_DRV_PALETTE_MAX || m->area > 2 || m->alpha > 256))
			VPE_FAIL("mask %d: palette %u area %u alpha %u", k, m->pal_sel, m->area,
				 m->alpha);
	}
#undef VPE_FAIL
	return 0;
}

static inline int vpe_job_check(const struct vpe_drv_job_cfg *c, char *msg, int len)
{
	struct vpe_plan pl;

	return vpe_job_check_plan(c, &pl, msg, len);
}

/* ---- register programming ---- */

struct vpe_reg_write {
	unsigned int off;
	unsigned int val;
};

#define VPE_MAX_WRITES		1024

/* the writes of a job; segment k (column k) starts at w[seg[k]] */
struct vpe_prog {
	struct vpe_reg_write w[VPE_MAX_WRITES];
	int n;
	int nseg;
	int seg[VPE_MAX_COLS + 1];
	int overflow;
};

static inline void vpe_wr(struct vpe_prog *p, unsigned int off, unsigned int val)
{
	if (p->n < VPE_MAX_WRITES) {
		p->w[p->n].off = off;
		p->w[p->n].val = val;
		p->n++;
	} else {
		p->overflow = 1;
	}
}

static inline unsigned int vpe_pack(unsigned int lo, unsigned int lo_mask,
				    unsigned int hi, unsigned int hi_mask)
{
	return (lo & lo_mask) | ((hi & hi_mask) << 16);
}

static inline unsigned int vpe_src_ctrl(const struct vpe_drv_job_cfg *c)
{
	const struct vpe_drv_in_info *in = &c->in;
	const struct vpe_drv_tmnr_param *t = &c->tmnr;
	unsigned int v = (unsigned int)(vpe_src_fmt_reg(in->fmt) & 7) << 10;

	if (in->fmt == VPE_DRV_FMT_NONE)
		return v;
	v |= (unsigned int)vpe_rot_reg[in->rot] << 4;
	v |= (unsigned int)vpe_drt_reg[in->drt] << 20;
	/*
	 * The decoder's compressed reduced copy reaches the engine with its
	 * chroma the other way round from its 16x2 picture and the display
	 * (NV21; NT98332 board: a world map's oceans orange in the tiles
	 * that scale the copy, blue in those that scale the full picture),
	 * so a SCE source has the swap turned over.
	 */
	v |= (unsigned int)((in->uv_swap ^ (in->fmt == VPE_DRV_YUV420_SCE)) & 1) << 24;
	v |= (in->flip & VPE_DRV_FLIP_V ? 1u : 0u) << 27;
	v |= (in->flip & VPE_DRV_FLIP_H ? 1u : 0u) << 28;
	v |= (unsigned int)(c->shp.en && c->shp.tune_out) << 17;
	if (t->en) {
		v |= (t->refw_en ? 1u : 0u) << 0;
		v |= (!t->src_as_ref && t->refr_addr ? 1u : 0u) << 2;
		v |= (t->ref_compress ? 3u : 0u) << 6;
		v |= (t->map_en ? 1u : 0u) << 18;
		v |= (unsigned int)(t->map_ch & 7) << 29;
	}
	return v;
}

/*
 * Output control: [0] [2] [3] on for an enabled output (the vendor sets
 * these three for every output it uses, [1] clear), [9:8] range
 * conversion, [13:11] format, [18:16] background palette index.
 */
static inline unsigned int vpe_res_ctrl(const struct vpe_drv_out_info *o)
{
	if (!o->en)
		return 0;
	return 0xd | (unsigned int)vpe_drt_reg[o->drt] << 8 |
	       (unsigned int)(vpe_dst_fmt_reg(o->fmt) & 7) << 11 |
	       (unsigned int)(o->out_bg_sel & 7) << 16;
}

static inline unsigned int vpe_lpf_pair(short a, short b)
{
	return ((unsigned int)a & 0x3ff) | (((unsigned int)b & 0x3ff) << 16);
}

static inline unsigned int vpe_bytes4(const unsigned char *b)
{
	return b[0] | (unsigned int)b[1] << 8 | (unsigned int)b[2] << 16 | (unsigned int)b[3] << 24;
}

static inline unsigned int vpe_u16pair(unsigned short lo, unsigned short hi)
{
	return lo | (unsigned int)hi << 16;
}

/* the horizontal and vertical source sizes the scaler maps to the window */
static inline void vpe_sca_src(const struct vpe_drv_job_cfg *c, const struct vpe_out_geo *g,
			       unsigned int *sw, unsigned int *sh)
{
	if (c->in.fmt == VPE_DRV_FMT_NONE) {
		*sw = g->win.w;
		*sh = g->win.h;
	} else {	/* the engine frame's: turned already */
		*sw = g->sca_crop.w;
		*sh = g->sca_crop.h;
	}
}

/* the per-job (not per-column) registers of output r */
static inline void vpe_prog_out(struct vpe_prog *p, const struct vpe_drv_job_cfg *c, int r)
{
	const struct vpe_drv_out_info *o = &c->out[r];
	struct vpe_out_geo g;
	unsigned int sw, sh, hs, vs;

	vpe_out_geometry(&c->in, o, &g);
	vpe_sca_src(c, &g, &sw, &sh);
	hs = vpe_sca_step(sw, g.win.w);
	vs = vpe_sca_step(sh, g.win.h);

	vpe_wr(p, VPE_RES(r, VPE_RES_SCA_CTRL), (o->sca_y_luma_algo & 3) |
	       (o->sca_x_luma_algo & 3) << 2 | (o->sca_y_chroma_algo & 3) << 4 |
	       (o->sca_x_chroma_algo & 3) << 6);
	vpe_wr(p, VPE_RES(r, VPE_RES_LPF_H), vpe_lpf_pair(o->lpf_h[0], o->lpf_h[1]));
	vpe_wr(p, VPE_RES(r, VPE_RES_LPF_H + 4), vpe_lpf_pair(o->lpf_h[2], o->lpf_h[3]));
	vpe_wr(p, VPE_RES(r, VPE_RES_LPF_V), vpe_lpf_pair(o->lpf_v[0], o->lpf_v[1]));
	vpe_wr(p, VPE_RES(r, VPE_RES_LPF_V + 4), vpe_lpf_pair(o->lpf_v[2], o->lpf_v[3]));
	vpe_wr(p, VPE_RES(r, VPE_RES_SCA_CROP_V),
	       vpe_pack(g.sca_crop.y, 0x1fff, g.sca_crop.h, 0x3fff));
	vpe_wr(p, VPE_RES(r, VPE_RES_SCA_H), g.win.h & 0x3fff);
	vpe_wr(p, VPE_RES(r, VPE_RES_DST_SIZE), vpe_pack(o->bg.w, 0x3fff, o->bg.h, 0x3fff));
	vpe_wr(p, VPE_RES(r, VPE_RES_OUT_V), vpe_pack(g.win.y, 0x1fff, g.win.h, 0x3fff));
	vpe_wr(p, VPE_RES(r, VPE_RES_RLT_V), vpe_pack(g.rlt.y, 0x1fff, g.rlt.h, 0x3fff));
	/* the part of the result kept: all of it, as the vendor's lists
	 * have it (the result's rows); 0 keeps nothing, and on silicon the
	 * engine then ends its jobs without writing a pixel */
	vpe_wr(p, VPE_RES(r, VPE_RES_TC_CROP_V), vpe_pack(g.rlt.y, 0x1fff, g.rlt.h, 0x3fff));
	vpe_wr(p, VPE_RES(r, VPE_RES_PIP_V), vpe_pack(g.pip.y, 0x1fff, g.pip.h, 0x3fff));
	vpe_wr(p, VPE_RES(r, VPE_RES_SCA_STEP), (hs & 0xffff) | (vs & 0xffff) << 16);
	vpe_wr(p, VPE_RES(r, VPE_RES_SCA_HFAC), vpe_sca_div(hs) | vpe_sca_h_mask(hs) << 16);
	vpe_wr(p, VPE_RES(r, VPE_RES_SCA_VFAC), vpe_sca_div(vs) | vpe_sca_h_mask(vs) << 16);
	vpe_wr(p, VPE_RES(r, VPE_RES_CTRL), vpe_res_ctrl(o));
	vpe_wr(p, VPE_DMA_OUT(r), o->y_addr);
	vpe_wr(p, VPE_DMA_OUT(r) + 4, 0);
}

/* a span [x, x + w) of window coordinates cut to the column; x relative to it */
static inline void vpe_cut(unsigned int x, unsigned int w, const struct vpe_col *col,
			   unsigned int *cx, unsigned int *cw)
{
	unsigned int a = x > col->o0 ? x : col->o0;
	unsigned int b = x + w < col->o0 + col->ow ? x + w : col->o0 + col->ow;

	if (!w || b <= a) {
		*cx = *cw = 0;
		return;
	}
	*cx = a - col->o0;
	*cw = b - a;
}

/* the column registers of column k */
static inline void vpe_prog_col(struct vpe_prog *p, const struct vpe_drv_job_cfg *c,
				const struct vpe_plan *pl, int k)
{
	const struct vpe_col *col = &pl->col[k];
	const struct vpe_drv_in_info *in = &c->in;
	struct vpe_drv_roi ec = vpe_eng_crop(in);
	unsigned int sx = in->fmt == VPE_DRV_FMT_NONE ? col->s0 : ec.x + col->s0;
	int r;

	vpe_wr(p, VPE_COL_PROC, vpe_pack(col->sw, 0xfff, sx, 0x1fff));
	/* the column's x in the processed part (the vendor's "colx") */
	vpe_wr(p, VPE_COL_X, col->s0 & 0x1fff);
	if (c->tmnr.en && in->fmt != VPE_DRV_FMT_NONE) {
		unsigned int rows = (ec.h + 7) >> 3;

		vpe_wr(p, VPE_COL_TMNR_REF_X, vpe_pack(sx, 0x1fff, col->s0, 0x1fff));
		vpe_wr(p, VPE_COL_TMNR_REFW_CROP, vpe_pack(0, 0x1fff, col->sw, 0xfff) | 1u << 31);
		vpe_wr(p, VPE_DMA_TMNR_MTN_R, c->tmnr.mtn_addr + k * rows * 32);
		vpe_wr(p, VPE_DMA_TMNR_MTN_R + 4, 0);
		vpe_wr(p, VPE_DMA_TMNR_MTN_W, c->tmnr.mtn_addr + k * rows * 32);
		vpe_wr(p, VPE_DMA_TMNR_MTN_W + 4, 0);
	}
	for (r = 0; r < VPE_DRV_OUT_MAX; r++) {
		const struct vpe_drv_out_info *o = &c->out[r];
		struct vpe_out_geo g;
		struct vpe_col one;
		unsigned int rx, rw, px, pw, cx, cw;

		if (!o->en)
			continue;
		vpe_out_geometry(in, o, &g);
		one = *col;
		cx = g.sca_crop.x;
		cw = g.sca_crop.w;
		if (pl->n == 1) {
			one.o0 = 0;
			one.ow = g.win.w;
		} else {
			cx = col->k0;
			cw = col->kw;
		}
		vpe_cut(g.rlt.x, g.rlt.w, &one, &rx, &rw);
		vpe_cut(g.pip.x, g.pip.w, &one, &px, &pw);
		vpe_wr(p, VPE_RES(r, VPE_RES_COL_SCA_CROP), vpe_pack(cx, 0x7ff, cw, 0xfff));
		vpe_wr(p, VPE_RES(r, VPE_RES_COL_SCA_W), one.ow & 0xfff);
		vpe_wr(p, VPE_RES(r, VPE_RES_COL_SCA_FAC), pl->n == 1 ? 0 : col->phase & 0x3ffff);
		vpe_wr(p, VPE_RES(r, VPE_RES_COL_OUT),
		       vpe_pack(g.win.x + one.o0, 0x1fff, one.ow, 0xfff));
		vpe_wr(p, VPE_RES(r, VPE_RES_COL_RLT), vpe_pack(rx, 0x7ff, rw, 0xfff));
		vpe_wr(p, VPE_RES(r, VPE_RES_COL_TC_CROP), vpe_pack(rx, 0x7ff, rw, 0xfff));
		vpe_wr(p, VPE_RES(r, VPE_RES_COL_PIP), vpe_pack(px, 0x7ff, pw, 0xfff));
	}
}

/* the fixed YCC quantisation table of the reference compression */
static const unsigned char vpe_tmnr_qtbl[16] = {
	1, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 19 };

static inline void vpe_prog_tmnr(struct vpe_prog *p, const struct vpe_drv_job_cfg *c,
				 unsigned int seed)
{
	const struct vpe_drv_tmnr_param *t = &c->tmnr;
	const struct vpe_drv_in_info *in = &c->in;
	int i;

	vpe_wr(p, VPE_TMNR_CTRL, (t->luma_en & 1) | (t->chroma_en & 1) << 1 |
	       (t->small_vibrat_supp_y & 1) << 2 | (t->center_wzero_y_2d & 1) << 3 |
	       (t->center_wzero_y_3d & 1) << 4 | (t->blur_str_y & 3) << 6 |
	       (t->tsupp_th_y & 0xf) << 8 | (t->tsupp_th_c & 0xfu) << 12 |
	       1u << 16 | 0x28u << 24);	/* block sample step 1, max block edge 40: the vendor's */
	vpe_wr(p, VPE_TMNR_MTN_TH, vpe_bytes4((const unsigned char[4]){ t->mtn_th_y[0],
		t->mtn_th_y[1], t->mtn_th_c[0], t->mtn_th_c[1] }));
	vpe_wr(p, VPE_TMNR_DITHER, (t->dither_en & 1) << 4 | (t->dither_y & 3) << 5 |
	       (t->dither_u & 3) << 8 | (t->dither_v & 3) << 11);
	vpe_wr(p, VPE_TMNR_NR_STR, vpe_bytes4((const unsigned char[4]){ t->nr_str_y_3d,
		t->nr_str_c_3d, t->nr_str_y_2d, t->nr_str_c_2d }));
	for (i = 0; i < 8; i++) {
		vpe_wr(p, VPE_TMNR_Y_MODEL(i), vpe_u16pair(t->y_base[i], t->y_std[i]));
		vpe_wr(p, VPE_TMNR_Y_MODEL(i) + 4, vpe_u16pair(t->y_coefa[i], t->y_coefb[i]));
		vpe_wr(p, VPE_TMNR_CB_MODEL(i), vpe_u16pair(t->cb_mean[i], t->cb_std[i]));
		vpe_wr(p, VPE_TMNR_CR_MODEL(i), vpe_u16pair(t->cr_mean[i], t->cr_std[i]));
	}
	vpe_wr(p, VPE_TMNR_LUT_Y_2D, vpe_bytes4(t->lut_y_2d));
	vpe_wr(p, VPE_TMNR_LUT_Y_3D_1, vpe_bytes4(t->lut_y_3d_1));
	vpe_wr(p, VPE_TMNR_LUT_Y_3D_2, vpe_bytes4(t->lut_y_3d_2));
	vpe_wr(p, VPE_TMNR_LUT_C_2D, vpe_bytes4(t->lut_c_2d));
	vpe_wr(p, VPE_TMNR_LUT_C_3D, vpe_bytes4(t->lut_c_3d));
	vpe_wr(p, VPE_TMNR_SEED_Y, seed);
	vpe_wr(p, VPE_TMNR_SEED_Y + 4, seed * 2654435761u);
	vpe_wr(p, VPE_TMNR_SEED_C, seed ^ 0x5a5a5a5a);
	vpe_wr(p, VPE_TMNR_FCS, (t->fcs_en & 1) | (t->fcs_str & 0xf) << 4 |
	       (unsigned int)t->fcs_th << 8);
	vpe_wr(p, VPE_TMNR_REF_CTRL, (t->src_as_ref & 1) | (t->out_spec_filter & 3) << 1 |
	       (t->ycc_comp_mode ? 1u : 0u) << 3);
	vpe_wr(p, VPE_TMNR_YCC_QTBL, 0x75614e3a);
	for (i = 0; i < 16; i += 4)
		vpe_wr(p, VPE_TMNR_YCC_QTBL + 4 + i, vpe_bytes4(&vpe_tmnr_qtbl[i]));
	vpe_wr(p, VPE_TMNR_REFR_SIZE, vpe_pack(vpe_eng_crop(in).w, 0x3fff, vpe_eng_crop(in).h,
					       0x3fff));
	vpe_wr(p, VPE_TMNR_REFW_SIZE, vpe_pack(vpe_eng_crop(in).w, 0x3fff, vpe_eng_crop(in).h,
					       0x3fff));
	vpe_wr(p, VPE_TMNR_REFW_YSTART, 0);
	vpe_wr(p, VPE_DMA_TMNR_REFR, t->src_as_ref ? in->y_addr : t->refr_addr);
	vpe_wr(p, VPE_DMA_TMNR_REFR + 4, 0);
	vpe_wr(p, VPE_DMA_TMNR_REFW, t->refw_en ? t->refw_addr : 0);
	vpe_wr(p, VPE_DMA_TMNR_REFW + 4, 0);
}

/*
 * A mask line a x + b y + c of the source picture in the engine's frame,
 * so a mask stays on what it covers when the job turns or flips: H flip x
 * = W - x', V flip y = H - y', clockwise (x, y) = (y', H - x'),
 * counter-clockwise (W - y', x').
 */
static inline void vpe_eng_line(const struct vpe_drv_in_info *in, int *a, int *b, int *c)
{
	int W = in->bg.w, H = in->bg.h, a0 = *a, b0 = *b;

	if (in->fmt == VPE_DRV_FMT_NONE)
		return;
	if (in->rot == VPE_DRV_ROT_CW) {
		*a = -b0;
		*b = a0;
		*c += b0 * H;
	} else if (in->rot == VPE_DRV_ROT_CCW) {
		*a = b0;
		*b = -a0;
		*c += a0 * W;
	} else {
		if (in->flip & VPE_DRV_FLIP_H) {
			*a = -*a;
			*c += a0 * W;
		}
		if (in->flip & VPE_DRV_FLIP_V) {
			*b = -*b;
			*c += b0 * H;
		}
	}
}

static inline void vpe_prog_mask(struct vpe_prog *p, const struct vpe_drv_job_cfg *c,
				 unsigned int *en)
{
	const struct vpe_drv_mask_param *m = &c->mask;
	int k, j;

	*en = 0;
	for (k = 0; k < VPE_DRV_MASK_MAX; k++)
		if (m->win[k].en)
			*en |= 1u << k;
	if (!*en)
		return;
	vpe_wr(p, VPE_MASK_MOSAIC, (unsigned int)m->mosaic_blk_w << 16 |
	       (unsigned int)m->mosaic_blk_h << 24);
	for (k = 0; k < VPE_DRV_MASK_MAX; k++) {
		const struct vpe_drv_mask_win *w = &m->win[k];

		if (!w->en)
			continue;
		vpe_wr(p, VPE_MASK_WIN(k), (w->mosaic_en & 3) | (w->pal_sel & 7) << 4 |
		       (w->area & 3) << 8 | ((256u - w->alpha) & 0x1ff) << 16);
		for (j = 0; j < 4; j++) {
			const struct vpe_drv_mask_line *l = &w->line[j];
			int a = l->a, b = l->b, cc = l->c;

			vpe_eng_line(&c->in, &a, &b, &cc);
			vpe_wr(p, VPE_MASK_LINE(k, j), vpe_u16pair((unsigned short)a,
								    (unsigned short)b));
			vpe_wr(p, VPE_MASK_LINE(k, j) + 4, ((unsigned int)cc & 0x3fffffff) |
			       (unsigned int)(l->outside & 3) << 30);
		}
	}
}

/*
 * The register writes of a job, segment by segment (one per column); the
 * list end interrupt is enabled at the end of the first. seed: the TMNR
 * dithering seed. Returns the number of writes, or -1 (too many).
 */
/*
 * VPE_PIPE1/2 for the stages on in func: places in the order MRNR, TMNR,
 * sharpen. Only the order without stages is the vendor's as recorded;
 * with stages it follows the vendor's code for the default pipe mode,
 * not tried on silicon.
 */
/*
 * Each column's writes in ascending register order, one per register
 * (its last value), as the vendor emits them: it walks a dirty flag per
 * register word (vpe_drv_flow_proc). In place; the segments move with
 * the merged writes.
 */
static inline void vpe_prog_sort(struct vpe_prog *p)
{
	int k, i, j, out = 0;

	for (k = 0; k < p->nseg; k++) {
		int a = p->seg[k], b = k + 1 < p->nseg ? p->seg[k + 1] : p->n;
		int start = out;

		for (i = a + 1; i < b; i++) {	/* stable insertion sort */
			struct vpe_reg_write t = p->w[i];

			for (j = i; j > a && p->w[j - 1].off > t.off; j--)
				p->w[j] = p->w[j - 1];
			p->w[j] = t;
		}
		for (i = a; i < b; i++) {
			if (out > start && p->w[out - 1].off == p->w[i].off)
				p->w[out - 1].val = p->w[i].val;	/* the later value */
			else
				p->w[out++] = p->w[i];
		}
		p->seg[k] = start;
	}
	p->n = out;
	p->seg[p->nseg] = out;
}

static inline void vpe_pipe_order(struct vpe_prog *p, unsigned int func)
{
	static const unsigned int stage[3] = { VPE_FUNC_MRNR, VPE_FUNC_TMNR, VPE_FUNC_SHP };
	unsigned int v = 0, n = 0;
	int i;

	for (i = 0; i < 3; i++) {
		unsigned int b = 0xff;

		if (func & stage[i]) {
			n++;
			b = n << 4 | (n - 1);
		}
		v |= b << (8 * i);
	}
	vpe_wr(p, VPE_PIPE1, v);
	vpe_wr(p, VPE_PIPE2, n << 4);
}

static inline int vpe_job_program(const struct vpe_drv_job_cfg *c, const struct vpe_plan *pl,
				  struct vpe_prog *p, unsigned int seed)
{
	const struct vpe_drv_in_info *in = &c->in;
	unsigned int func = 0, ch, cy, mask_en = 0;
	int r, i, k, tmnr = c->tmnr.en && in->fmt != VPE_DRV_FMT_NONE;

	p->n = 0;
	p->nseg = 0;
	p->overflow = 0;
	p->seg[p->nseg++] = 0;
	r = vpe_first_out(c);
	if (in->fmt == VPE_DRV_FMT_NONE) {
		/* no source: the "picture" is the first enabled window */
		ch = c->out[r].win.h;
		cy = 0;
	} else {
		struct vpe_drv_roi ec = vpe_eng_crop(in);

		ch = ec.h;
		cy = ec.y;
	}
	if (c->shp.en)
		func |= VPE_FUNC_SHP;
	if (c->mrnr.en)
		func |= VPE_FUNC_MRNR;
	if (tmnr)
		func |= VPE_FUNC_TMNR;
	vpe_prog_mask(p, c, &mask_en);
	func |= mask_en << 8;
	vpe_wr(p, VPE_FUNC_EN, func);
	vpe_pipe_order(p, func);
	vpe_wr(p, VPE_SRC_CTRL, vpe_src_ctrl(c));
	if (in->fmt == VPE_DRV_FMT_NONE)
		vpe_wr(p, VPE_SRC_SIZE, vpe_pack(c->out[r].win.w, 0x3fff, ch, 0x3fff));
	else
		vpe_wr(p, VPE_SRC_SIZE, vpe_pack(in->bg.w, 0x3fff, in->bg.h, 0x3fff));
	/* the processed part: all columns' width ("pre-scaler merge width") */
	vpe_wr(p, VPE_PROC_SIZE, vpe_pack(ch, 0x3fff, in->fmt == VPE_DRV_FMT_NONE ?
					  c->out[r].win.w : vpe_eng_crop(in).w, 0x1fff));
	vpe_wr(p, VPE_PROC_YSTART, (cy & 0x1fff) | (tmnr ? (cy & 0x1fffu) << 16 : 0));
	vpe_wr(p, VPE_DMA_SRC, in->fmt == VPE_DRV_FMT_NONE ? 0 : in->y_addr);
	vpe_wr(p, VPE_DMA_SRC_HI, 0);
	for (i = 0; i < VPE_DRV_PALETTE_MAX; i++)
		vpe_wr(p, VPE_PALETTE(i), c->palette[i].pal_y |
		       (unsigned int)c->palette[i].pal_cb << 8 |
		       (unsigned int)c->palette[i].pal_cr << 16);
	if (c->shp.en) {
		const struct vpe_drv_shp_param *s = &c->shp;

		vpe_wr(p, VPE_SHP_EDGE_WEIGHT, (s->edge_weight_src_sel & 1) |
		       (unsigned int)s->edge_weight_th << 8 |
		       (unsigned int)s->edge_weight_gain << 16 |
		       (unsigned int)s->noise_level << 24);
		vpe_wr(p, VPE_SHP_STRENGTH, s->edge_sharp_str1 |
		       (unsigned int)s->edge_sharp_str2 << 8 | (unsigned int)s->flat_sharp_str << 16);
		vpe_wr(p, VPE_SHP_CLIP, s->coring_th | (unsigned int)s->blend_inv_gamma << 8 |
		       (unsigned int)s->bright_halo_clip << 16 |
		       (unsigned int)s->dark_halo_clip << 24);
		for (i = 0; i < 16; i += 4)
			vpe_wr(p, VPE_SHP_NOISE_CURVE + i, vpe_bytes4(&s->noise_curve[i]));
		vpe_wr(p, VPE_SHP_NOISE_CURVE + 16, s->noise_curve[16]);
	}
	if (c->mrnr.en) {
		const struct vpe_drv_mrnr_param *m = &c->mrnr;

		vpe_wr(p, VPE_MRNR_C_DET_CB, (m->t_cb_edge_detection & 0x3ffu) << 16);
		vpe_wr(p, VPE_MRNR_C_DET_CR, (m->t_cr_edge_detection & 0x3ffu) << 16);
		vpe_wr(p, VPE_MRNR_Y_SMOOTH1, vpe_bytes4(&m->t_y_edge_smoothing[0][0]));
		vpe_wr(p, VPE_MRNR_Y_SMOOTH1 + 4, vpe_bytes4(&m->t_y_edge_smoothing[0][4]));
		vpe_wr(p, VPE_MRNR_Y_SMOOTH2, vpe_bytes4(&m->t_y_edge_smoothing[1][0]));
		vpe_wr(p, VPE_MRNR_Y_SMOOTH2 + 4, vpe_bytes4(&m->t_y_edge_smoothing[1][4]));
		vpe_wr(p, VPE_MRNR_NR_STR, (m->nr_strength_y[0] & 0xf) |
		       (m->nr_strength_y[1] & 0xf) << 4 | (m->nr_strength_c & 0xfu) << 20);
	}
	if (tmnr)
		vpe_prog_tmnr(p, c, seed);
	for (r = 0; r < VPE_DRV_OUT_MAX; r++) {
		if (c->out[r].en)
			vpe_prog_out(p, c, r);
		else
			vpe_wr(p, VPE_RES(r, VPE_RES_CTRL), 0);
	}
	vpe_wr(p, VPE_INT_EN, VPE_INT_LL_END);
	for (k = 0; k < pl->n; k++) {
		if (k)
			p->seg[p->nseg++] = p->n;
		vpe_prog_col(p, c, pl, k);
	}
	p->seg[p->nseg] = p->n;
	if (p->overflow)
		return -1;
	vpe_prog_sort(p);
	return p->n;
}

/* ---- link list encoding: buf holds (lo, hi) word pairs ---- */

static inline void vpe_ll_write(unsigned int *e, unsigned int off, unsigned int val)
{
	e[0] = val;
	e[1] = VPE_LL_CMD_WRITE | (off & 0x1fff);
}

static inline void vpe_ll_end(unsigned int *e, unsigned int job_id)
{
	e[0] = job_id & 0xf;
	e[1] = VPE_LL_CMD_END;
}

/* continue at pa (16-byte aligned, 40 bits) */
static inline void vpe_ll_next(unsigned int *e, unsigned long long pa, unsigned int job_id)
{
	e[0] = (unsigned int)(pa << 8) | (job_id & 0xf);
	e[1] = VPE_LL_CMD_NEXT | (unsigned int)((pa >> 24) & 0xffff);
}

/* the address a NEXT command continues at */
static inline unsigned long long vpe_ll_next_addr(const unsigned int *e)
{
	return ((unsigned long long)(e[1] & 0xffff) << 24) | (e[0] >> 8);
}

#define VPE_LL_ENTRIES		(VPE_MAX_WRITES + 2 * VPE_MAX_COLS + 2)

/*
 * Encodes the segments: writes, then a NEXT (id = the column) to the
 * following 16-byte aligned entry, and an END (id = job_id) after the
 * last. base_pa is where buf is for the engine (16-byte aligned).
 * Returns the entries used, -1 if max is too small.
 */
static inline int vpe_ll_build(const struct vpe_prog *p, unsigned int job_id,
			       unsigned int *buf, int max, unsigned long long base_pa)
{
	int e = 0, k, i;

	for (k = 0; k < p->nseg; k++) {
		int a = p->seg[k], b = k + 1 < p->nseg ? p->seg[k + 1] : p->n;

		if (e + (b - a) + 2 > max)
			return -1;
		for (i = a; i < b; i++, e++)
			vpe_ll_write(&buf[2 * e], p->w[i].off, p->w[i].val);
		if (k + 1 < p->nseg) {
			int next = (e + 2) & ~1;

			vpe_ll_next(&buf[2 * e], base_pa + 8ull * next, k);
			if (next == e + 2) {	/* the skipped entry: an unread filler */
				buf[2 * (e + 1)] = 0;
				buf[2 * (e + 1) + 1] = 0;
			}
			e = next;
		}
	}
	if (e + 1 > max)
		return -1;
	vpe_ll_end(&buf[2 * e], job_id);
	return e + 1;
}

#endif /* _VPE_DRV_LOGIC_H_ */
