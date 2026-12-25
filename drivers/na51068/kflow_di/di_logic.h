/* SPDX-License-Identifier: GPL-2.0 */
/*
 * kflow_di's hardware-independent part (host-buildable, tested by
 * tests/kflow_di_test.c): em properties to DEI321 job configurations, the
 * vendor's window checks, per-channel IQ parameters and their defaults,
 * TMNR motion thresholds, DI_IOC_GET_HW_SPEC_INFO.
 *
 * The same flow as NA51103's kflow_dei (../../na51103/kflow_dei/
 * dei_flow_logic.h: property walk, stripes, DIDN modes, IQ defaults,
 * motion thresholds -- one family of vendor code); what differs is the
 * engine's job (struct dei321_config_s), the six destination types, the
 * NA51068 vendor's alignment tables and limits (kflow_di.ko 1.1.6's .data,
 * checked with tools/di_ioctl and tests/di_selftest against it).
 */
#ifndef KFLOW_DI_LOGIC_H
#define KFLOW_DI_LOGIC_H

#ifndef HOST_TEST
#include <linux/string.h>
#include <linux/types.h>
#endif
#include <kflow_common/em.h>
#include <kflow_videoprocess/di_ioctl.h>
#include <kdrv_videoprocess/dei321_drv.h>

#define DI_STRIPE_W		960	/* the engine's widest window */
#define DI_MAX_STRIPES		4
#define DI_VAR_BUF_SIZE		0x1000	/* per stripe */
#define DI_MOTION_BUF_SIZE	0x200
#define DI_PMMB_BUF_SIZE	0x440
#define DI_GMM_BUF_SIZE		0xff00

#define DI_MAX_W		960	/* dei321_lmt.h */
#define DI_MAX_H		960

/* em buffer types (destination) */
#define DI_EM_YUV420		0x10
#define DI_EM_YUV420_SCE	0x11
#define DI_EM_YUV420_MB		0x12
#define DI_EM_YUV422		0x20
#define DI_EM_YUV422_SCE	0x21
#define DI_EM_YUV422_MB		0x22

#define DI_FUNC_TMNR		0x1
#define DI_FUNC_SPDI		0x2
#define DI_FUNC_TMDI		0x4
#define DI_ID_DIDN_MODE		0x703

/* source: only YUV422; interlace 0 progressive, 1/2 interleaved fields */
static inline int di_src_type(unsigned int em_fmt, unsigned int interlace)
{
	if (em_fmt != DI_EM_YUV422)
		return -1;
	if (interlace == 0)
		return SRC_TYPE_YUV422_PRO;
	if (interlace == 1 || interlace == 2)
		return SRC_TYPE_YUV422_INTER;
	return -1;
}

/* the vendor's di_uti_dst_img_fmt */
static inline int di_dst_type(unsigned int em_fmt)
{
	switch (em_fmt) {
	case DI_EM_YUV422:	return DES_TYPE_YUV422_PRO;
	case DI_EM_YUV422_MB:	return DES_TYPE_YUV422_MB;
	case DI_EM_YUV422_SCE:	return DES_TYPE_YUV422_YC;
	case DI_EM_YUV420:	return DES_TYPE_YUV420_PRO;
	case DI_EM_YUV420_MB:	return DES_TYPE_YUV420_MB;
	case DI_EM_YUV420_SCE:	return DES_TYPE_YUV420_YC;
	}
	return -1;
}

static inline bool di_dst_sce(int type)
{
	return type == DES_TYPE_YUV422_YC || type == DES_TYPE_YUV420_YC;
}

/* ---- a job's properties ---- */

struct di_win {
	unsigned short bg_w, bg_h, x, y, w, h;
};

struct di_vg_param {
	unsigned int src_fmt, dst_fmt;	/* em buffer types */
	struct di_win src, dst;
	unsigned int interlace;		/* ID_FRAME_INTERLACE */
	unsigned int func;		/* DI_FUNC_* from ID_DIDN_MODE */
};

#define DI_PTY_ERR_SRC_FMT	-1
#define DI_PTY_ERR_DST_FMT	-2
#define DI_PTY_ERR_DIM		-3
#define DI_PTY_ERR_INTERLACE	-4
#define DI_PTY_ERR_WIDTH	-5	/* wider than max_h_size */
#define DI_PTY_ERR_ALIGN	-6
#define DI_PTY_ERR_BOUND	-7

static inline unsigned int di_didn_func(unsigned int didn)
{
	static const unsigned char di_map[3] = { 0, DI_FUNC_TMDI, DI_FUNC_SPDI };
	unsigned int di = (didn & 0xff) >> 4;

	return ((didn & 0xf) ? DI_FUNC_TMNR : 0) |
	       (di < 3 ? di_map[di] : DI_FUNC_TMDI | DI_FUNC_SPDI);
}

/* walk the input properties (the vendor's pty_tab: these ten ids) */
static inline int di_parse_props(const struct video_properties_t *props, struct di_vg_param *p)
{
	unsigned int i, id, v;

	memset(p, 0, sizeof(*p));
	for (i = 0; i < props->max_p_num && props->p[i].id; i++) {
		id = props->p[i].id;
		v = props->p[i].value;
		switch (id) {
		case ID_SRC_FMT:
			if (v != DI_EM_YUV422)
				return DI_PTY_ERR_SRC_FMT;
			p->src_fmt = v;
			break;
		case ID_SRC_XY:
			p->src.x = v >> 16;
			p->src.y = v & 0xffff;
			break;
		case ID_SRC_DIM:
			p->src.w = v >> 16;
			p->src.h = v & 0xffff;
			break;
		case ID_SRC_BG_DIM:
			p->src.bg_w = v >> 16;
			p->src.bg_h = v & 0xffff;
			break;
		case ID_DST_FMT:
			if (di_dst_type(v) < 0)
				return DI_PTY_ERR_DST_FMT;
			p->dst_fmt = v;
			break;
		case ID_DST_XY:
			p->dst.x = v >> 16;
			p->dst.y = v & 0xffff;
			break;
		case ID_DST_DIM:
			p->dst.w = v >> 16;
			p->dst.h = v & 0xffff;
			break;
		case ID_DST_BG_DIM:
			p->dst.bg_w = v >> 16;
			p->dst.bg_h = v & 0xffff;
			break;
		case ID_FRAME_INTERLACE:
			if ((int)v < 0)
				return DI_PTY_ERR_INTERLACE;
			p->interlace = v;
			break;
		case DI_ID_DIDN_MODE:
			p->func = di_didn_func(v);
			break;
		}
	}
	return 0;
}

static inline unsigned int di_stripes(unsigned int w)
{
	return (w + DI_STRIPE_W - 1) / DI_STRIPE_W;
}

static inline unsigned int di_stripe_w(unsigned int w, unsigned int i)
{
	unsigned int left = w > i * DI_STRIPE_W ? w - i * DI_STRIPE_W : 0;

	return left > DI_STRIPE_W ? DI_STRIPE_W : left;
}

/*
 * The vendor's window checks (di_roi_data_transform_process): its tables
 * give each source / destination type the alignment of the buffer (x, y
 * 1, w, h) and of the window (x, y, w, h); then the window inside the
 * buffer, nothing zero, and the destination window as high as the source
 * window (the engine does not scale; its width is the source stripe's, the
 * ID_DST_DIM width is not read). Per stripe.
 */
struct di_align {
	unsigned char bg_w, bg_h, x, y, w, h;
};

static inline const struct di_align *di_src_align(void)
{
	static const struct di_align a = { 4, 2, 4, 2, 16, 16 };	/* both types */

	return &a;
}

static inline const struct di_align *di_dst_align(int type)
{
	static const struct di_align a[DES_TYPE_MAX] = {
		[DES_TYPE_YUV422_PRO] = { 4, 2, 4, 2, 16, 16 },
		[DES_TYPE_YUV422_MB] = { 16, 16, 16, 16, 16, 16 },
		[DES_TYPE_YUV422_YC] = { 32, 2, 32, 2, 32, 16 },
		[DES_TYPE_YUV420_PRO] = { 8, 2, 8, 2, 16, 16 },
		[DES_TYPE_YUV420_MB] = { 16, 16, 16, 16, 16, 16 },
		[DES_TYPE_YUV420_YC] = { 32, 2, 32, 2, 32, 16 },
	};

	return type >= 0 && type < DES_TYPE_MAX ? &a[type] : NULL;
}

static inline bool di_aligned(unsigned int bg_w, unsigned int bg_h, unsigned int x,
			      unsigned int y, unsigned int w, unsigned int h,
			      const struct di_align *a)
{
	return !(bg_w % a->bg_w) && !(bg_h % a->bg_h) && !(x % a->x) && !(y % a->y) &&
	       !(w % a->w) && !(h % a->h);
}

/* stripe i of the job: 0 or DI_PTY_ERR_ALIGN / _BOUND */
static inline int di_check_stripe(const struct di_vg_param *p, unsigned int i)
{
	unsigned int sw = di_stripe_w(p->src.w, i);
	unsigned int sx = p->src.x + i * DI_STRIPE_W, dx = p->dst.x + i * DI_STRIPE_W;
	const struct di_align *da = di_dst_align(di_dst_type(p->dst_fmt));
	int ret = 0;

	if (!di_aligned(p->src.bg_w, p->src.bg_h, sx, p->src.y, sw, p->src.h, di_src_align()))
		ret = DI_PTY_ERR_ALIGN;
	if (!da || !di_aligned(p->dst.bg_w, p->dst.bg_h, dx, p->dst.y, sw, p->dst.h, da))
		ret = DI_PTY_ERR_ALIGN;
	if (!p->src.bg_w || !p->src.bg_h || !sw || !p->src.h ||
	    p->src.bg_w < sx + sw || p->src.bg_h < p->src.y + p->src.h)
		ret = DI_PTY_ERR_BOUND;
	if (!p->dst.bg_w || !p->dst.bg_h || p->src.h != p->dst.h ||
	    p->dst.bg_w < dx + sw || p->dst.bg_h < p->dst.y + p->dst.h)
		ret = DI_PTY_ERR_BOUND;
	return ret;
}

/* what a job needs beyond the properties; 0 or a DI_PTY_ERR_* */
static inline int di_check_param(const struct di_vg_param *p, unsigned int max_h_size)
{
	unsigned int i, n;
	int ret;

	if (p->src.w > max_h_size)
		return DI_PTY_ERR_WIDTH;
	if (di_src_type(p->src_fmt, p->interlace) < 0)
		return DI_PTY_ERR_SRC_FMT;
	if (di_dst_type(p->dst_fmt) < 0)
		return DI_PTY_ERR_DST_FMT;
	if (!p->src.w || !p->src.h)
		return DI_PTY_ERR_DIM;
	/* the engine's 13-bit sizes; the windows are checked inside them */
	if (p->src.bg_w > 0x1fff || p->src.bg_h > 0x1fff ||
	    p->dst.bg_w > 0x1fff || p->dst.bg_h > 0x1fff)
		return DI_PTY_ERR_BOUND;
	n = di_stripes(p->src.w);
	if (n > DI_MAX_STRIPES)
		return DI_PTY_ERR_WIDTH;
	for (i = 0; i < n; i++) {
		ret = di_check_stripe(p, i);
		if (ret)
			return ret;
	}
	return 0;
}

/* ---- per-channel IQ parameters ---- */

struct di_iq {
	int gmm_en;			/* DI_IOC_*_GMM_ENABLE, default 0 */
	di_gmm_param_t gmm;
	int tmnr_en;			/* default 0: follow the job's DIDN mode */
	di_tmnr_param_t tmnr;
	int dif_en;			/* default 1 (no ioctl changes it) */
	di_die_param_t die;
};

/* the SDK's di_iq_def_*.h, as the vendor's GET ioctls return them */
static inline void di_iq_default(struct di_iq *q)
{
	static const di_gmm_param_t gmm = { 32, 32736, 7, 9, 11, 9, -8207 };
	static const di_tmnr_param_t tmnr = {
		1, 20, 12, 12, 3, 0, 5, 2, 64, 24, 5, 2, 8, 3, 16, 8, 0, 64, 1, 0, 0
	};
	static const di_die_param_t die = {
		1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1080, 0, 0, 40, 40, 10, 4, 16, 4, 8, 6,
		60, 20, 0, 0, 0, 0
	};

	memset(q, 0, sizeof(*q));
	q->gmm = gmm;
	q->tmnr = tmnr;
	q->dif_en = 1;
	q->die = die;
}

static inline int di_tmnr_on(int tmnr_en, unsigned int func)
{
	if (tmnr_en == 1)
		return 1;
	if (tmnr_en == 0)
		return !!(func & DI_FUNC_TMNR);
	return 0;
}

/*
 * TMNR motion thresholds (top/nrm/bot rows x lft/nrm/rgt columns): the
 * pixel count of each block class times motion_th_mult percent; 128x32
 * blocks with a 100-pixel first column, the last column and row what is
 * left of the buffer (the vendor's values in its lists, as NA51103's).
 */
static inline void di_tmnr_motion_th(u16 th[9], unsigned int mult, unsigned int bg_w,
				     unsigned int bg_h)
{
	int r = ((int)(bg_w & 0xffff) - 100) % 128;
	unsigned int rw = r ? (unsigned int)r : 128;
	unsigned int rh = (bg_h & 0x1f) ? (bg_h & 0x1f) : 32;

	th[0] = mult * 100 * 32 / 100;
	th[1] = mult * 128 * 32 / 100;
	th[2] = rw * mult * 32 / 100;
	th[3] = th[0];
	th[4] = th[1];
	th[5] = th[2];
	th[6] = rh * mult * 100 / 100;
	th[7] = rh * mult * 128 / 100;
	th[8] = rh * rw * mult / 100;
}

/* per-channel engine state buffers (physical addresses, per stripe) */
struct di_ch_bufs {
	unsigned int stripes;
	unsigned int var, motion, pmmb, gmm;	/* 0: not allocated */
};

/*
 * TMNR's reference: one buffer per channel, the first TMNR source of the
 * stream, reserved through em; cnt 0 none, 1 reserved (the job after it
 * writes its result there), 2 holding a result (read and rewritten).
 */
struct di_refs {
	unsigned int cnt;
	unsigned int addr[2][2];	/* [0] the buffer: top / bottom; [1] unused */
};

struct di_job_bufs {
	unsigned int src_pa;
	unsigned int dst_pa[2];		/* 0: channel off */
};

/*
 * Bytes of a destination picture: raster and MB as they are (the buffer
 * sizes are aligned by di_check_param()), the compressed types as
 * NA51103's vendor (dei_uti_get_dst_buf_sz, the same engine family).
 */
static inline unsigned int di_dst_buf_size(unsigned int w, unsigned int h, int type)
{
	unsigned int h2 = (h + 1) & ~1u;

	switch (type) {
	case DES_TYPE_YUV422_PRO:
	case DES_TYPE_YUV422_MB:	return h2 * ((w + 7) & ~7u) * 2;
	case DES_TYPE_YUV422_YC:	return h2 * ((w + 31) >> 5) * 0x30;
	case DES_TYPE_YUV420_PRO:
	case DES_TYPE_YUV420_MB:	return h2 * ((w + 15) & ~15u) * 3 >> 1;
	case DES_TYPE_YUV420_YC:	return h2 * ((((w + 31) >> 5) * 3 + 1) >> 1) * 0x30 >> 1;
	}
	return 0;
}

/*
 * The job's buffers hold what the engine reads and writes (as NA51103's
 * dei_bufs_check): the source frame, bg_h lines of bg_w 4:2:2 pixels
 * (here bg_h is the frame's: interleaved, the fields are its alternate
 * lines; one after the other, two planes bg_w * bg_h bytes apart) and,
 * per enabled channel, a whole destination picture. p passed
 * di_check_param() (13-bit sizes: the products cannot wrap). NULL, or
 * what does not fit.
 */
static inline const char *di_bufs_check(const struct di_vg_param *p, const struct di_job_bufs *b,
					unsigned int src_size, const unsigned int dst_size[2])
{
	int dt = di_dst_type(p->dst_fmt), i;
	unsigned long long need;

	need = (unsigned long long)p->src.bg_w * p->src.bg_h * 2;
	if (need > src_size || b->src_pa + need > 0x100000000ull)
		return "source past its buffer";
	need = di_dst_buf_size(p->dst.bg_w, p->dst.bg_h, dt);
	for (i = 0; i < 2; i++)
		if (b->dst_pa[i] && (need > dst_size[i] || b->dst_pa[i] + need > 0x100000000ull))
			return "destination past its buffer";
	return NULL;
}

/*
 * The engine job of stripe i (the vendor's roi, tmnr, dif and gmm
 * data_transform steps, as its lists show them). p passed di_check_param().
 */
static inline void di_build_cfg(struct dei321_config_s *c, const struct di_vg_param *p,
				const struct di_job_bufs *b, const struct di_iq *q,
				const struct di_ch_bufs *cb, const struct di_refs *refs,
				unsigned int i)
{
	unsigned int sw = di_stripe_w(p->src.w, i);
	int st = di_src_type(p->src_fmt, p->interlace);
	struct roi_param_t *r = &c->roi_param;
	struct dma_param_t *d = &c->dma_param;
	struct glb_ctl_s *g = &c->glb_ctl;
	u16 th[9];

	memset(c, 0, sizeof(*c));
	c->src_type = st;
	c->ref_type = st;
	c->des_type = di_dst_type(p->dst_fmt);

	r->src_width = p->src.bg_w;
	r->src_height = p->src.bg_h;
	r->src_in_width = sw;
	r->src_in_height = p->src.h;
	r->src_in_stx = p->src.x + i * DI_STRIPE_W;
	r->src_in_sty = p->src.y;
	r->des_width = p->dst.bg_w;
	r->des_height = p->dst.bg_h;
	r->out_width = sw;
	r->out_height = p->dst.h;
	r->out_stx = p->dst.x + i * DI_STRIPE_W;
	r->out_sty = p->dst.y;

	/* the bottom field: a plane after the top one, or the next line */
	d->top_src_addr = b->src_pa;
	d->bot_src_addr = b->src_pa + (st == SRC_TYPE_YUV422_PRO ?
				       (unsigned int)p->src.bg_w * p->src.bg_h :
				       (unsigned int)p->src.bg_w * 2);
	d->des_ch0_res0_dp0_addr = b->dst_pa[0];
	d->des_ch1_res0_dp0_addr = b->dst_pa[1];
	g->ch0_en = !!b->dst_pa[0];
	g->ch1_en = !!b->dst_pa[1];
	g->spdi_en = 1;

	/* TMNR, with the previous frames as references */
	if (di_tmnr_on(q->tmnr_en, p->func) && cb->var && cb->motion && i < cb->stripes) {
		const di_tmnr_param_t *tp = &q->tmnr;
		struct tmnr_param_t *t = &c->tmnr_param;

		/* the reference windows are the source's (the vendor sets all three) */
		r->refr_width = r->refw_width = r->src_width;
		r->refr_height = r->refw_height = r->src_height;
		r->refr_in_width = r->refw_in_width = r->src_in_width;
		r->refr_in_height = r->refw_in_height = r->src_in_height;
		r->refr_in_stx = r->refw_in_stx = r->src_in_stx;
		r->refr_in_sty = r->refw_in_sty = r->src_in_sty;
		g->tmnr_en = 1;
		g->tmndi_en = !!(p->func & DI_FUNC_TMDI);
		g->tmnr_learn_en = tp->tmnr_learn_en;
		/* the reference buffer: none yet, holding no result yet, holding it */
		g->tmnr_rlt_w = refs->cnt > 0;
		d->top_ref_r_addr = refs->cnt > 1 ? refs->addr[0][0] : d->top_src_addr;
		d->bot_ref_r_addr = refs->cnt > 1 ? refs->addr[0][1] : d->bot_src_addr;
		d->top_ref_w_addr = refs->cnt > 0 ? refs->addr[0][0] : 0;
		d->bot_ref_w_addr = refs->cnt > 0 ? refs->addr[0][1] : 0;
		d->var_addr = cb->var + i * DI_VAR_BUF_SIZE;
		d->motion_addr = cb->motion + i * DI_MOTION_BUF_SIZE;
		t->y_var = tp->y_var;
		t->cb_var = tp->cb_var;
		t->cr_var = tp->cr_var;
		t->k = tp->k;
		t->auto_recover = 1;
		t->rapid_recover = 1;
		t->trade_thres = tp->trade_thres;
		t->suppress_strength = tp->suppress_strength;
		t->nf = tp->nf;
		t->var_offset = tp->var_offset;
		t->td_gmm_motion_th = 8;
		t->motion_var = tp->motion_var;
		t->tmnr_fcs_th = tp->tmnr_fcs_th;
		t->tmnr_fcs_weight = tp->tmnr_fcs_weight;
		t->tmnr_fcs_en = tp->tmnr_fcs_en;
		di_tmnr_motion_th(th, tp->motion_th_mult, p->src.bg_w, p->src.bg_h);
		t->motion_top_lft_th = th[0];
		t->motion_top_nrm_th = th[1];
		t->motion_top_rgt_th = th[2];
		t->motion_nrm_lft_th = th[3];
		t->motion_nrm_nrm_th = th[4];
		t->motion_nrm_rgt_th = th[5];
		t->motion_bot_lft_th = th[6];
		t->motion_bot_nrm_th = th[7];
		t->motion_bot_rgt_th = th[8];
		t->dpr_motion_th = tp->dpr_motion_th;
		t->dpr_cnt_th = tp->dpr_cnt_th;
		t->dpr_mode = tp->dpr_mode;
		t->dpr_en = tp->dpr_en;
	} else {
		/* without TMNR the vendor still describes both references as the source */
		r->refr_width = r->refw_width = r->src_width;
		r->refr_height = r->refw_height = r->src_height;
		r->refr_in_width = r->refw_in_width = r->src_in_width;
		r->refr_in_height = r->refw_in_height = r->src_in_height;
		r->refr_in_stx = r->refw_in_stx = r->src_in_stx;
		r->refr_in_sty = r->refw_in_sty = r->src_in_sty;
	}

	/* GMM: scene change on, its threshold and weights left 0 (as the vendor) */
	if (q->gmm_en && cb->gmm && i < cb->stripes) {
		const di_gmm_param_t *gp = &q->gmm;

		g->gmm_en = 1;
		g->gmm_scene_change_en = 1;
		d->gmm_addr = cb->gmm + i * DI_GMM_BUF_SIZE;
		c->gmm_param.gmm_alpha = gp->gmm_alpha;
		c->gmm_param.gmm_one_min_alpha = gp->gmm_one_min_alpha;
		c->gmm_param.gmm_init_val = gp->gmm_init_val;
		c->gmm_param.gmm_tb = gp->gmm_tb;
		c->gmm_param.gmm_sigma = gp->gmm_sigma;
		c->gmm_param.gmm_tg = gp->gmm_tg;
		c->gmm_param.gmm_alpha_accuracy = gp->gmm_alpha * 0x1fff;
		c->gmm_param.gmm_prune = gp->gmm_prune;
	}

	/* deinterlace: the DIE parameters */
	if (q->dif_en) {
		const di_die_param_t *e = &q->die;
		struct di_param_t *dp = &c->di_param;

		dp->top_motion_en = e->top_motion_en;
		dp->bot_motion_en = e->bot_motion_en;
		dp->auto_th_en = e->auto_th_en;
		dp->strong_md_en = e->strong_md_en;
		dp->mmb_en = e->mmb_en;
		dp->smb_en = e->smb_en;
		dp->emb_en = e->emb_en;
		dp->lmb_en = e->lmb_en;
		dp->corner_detect_en = e->corner_detect_en;
		dp->di_gmm_motion_en = e->di_gmm_motion_en;
		dp->all_motion = e->all_motion;
		dp->all_static = e->all_static;
		dp->strong_edge = e->strong_edge;
		dp->strong_md_th = e->strong_md_th;
		dp->md_th = e->md_th;
		dp->line_admit = e->line_admit;
		dp->lmb_th = e->lmb_th;
		dp->mmb_th = e->mmb_th;
		dp->smb_th = e->smb_th;
		dp->emb_th = e->emb_th;
		dp->ela_h_th = e->ela_h_th;
		dp->ela_l_th = e->ela_l_th;
		dp->mmb_scene_change_en = e->mmb_scene_change_en;
		dp->mmb_scene_change_th = e->mmb_scene_change_th;
		c->boundary_param.ch0_row1_status_ctrl = e->ch0_row1_status_ctrl;
		c->boundary_param.ch1_row1_status_ctrl = e->ch1_row1_status_ctrl;
		c->boundary_param.ch0_last_status_ctrl = e->ch0_last_row_status_ctrl;
		c->boundary_param.ch1_last_status_ctrl = e->ch1_last_row_status_ctrl;
		if (e->pmmb_en && cb->pmmb && i < cb->stripes) {
			g->pmmb_en = 1;
			d->pmmb_addr = cb->pmmb + i * DI_PMMB_BUF_SIZE;
		}
		/* emb and pmmb need mmb */
		if (!dp->mmb_en && (dp->emb_en || g->pmmb_en))
			dp->mmb_en = 1;
	}
}

/* ---- DI_IOC_GET_HW_SPEC_INFO (the vendor's di_roi_get_hw_info) ---- */

/*
 * The vendor's answers for a YUV422 source (either feature): the minimum is
 * the TMNR one, 144 (160 for a compressed destination) x 48, the maximum
 * 960 x 960 (dei321_lmt.h) on both sides; the source alignments come out
 * of its table as 4/4/2/4/16/16 (bg_h and x read one entry off), the
 * destination's as its table has them. An unknown destination type leaves
 * the destination part 0.
 */
static inline void di_hw_info(di_hw_info_t *h)
{
	int dt = di_dst_type(h->dst_fmt);
	const struct di_align *a = di_dst_align(dt);
	unsigned short min_w = dt >= 0 && di_dst_sce(dt) ? 160 : 144;

	memset(&h->src, 0, sizeof(h->src));
	memset(&h->dst, 0, sizeof(h->dst));
	h->src.min_w = min_w;
	h->src.min_h = 48;
	h->src.max_w = DI_MAX_W;
	h->src.max_h = DI_MAX_H;
	h->src.bg_w = 4;
	h->src.bg_h = 4;
	h->src.x = 2;
	h->src.y = 4;
	h->src.w = 16;
	h->src.h = 16;
	if (!a)
		return;
	h->dst.min_w = min_w;
	h->dst.min_h = 48;
	h->dst.max_w = DI_MAX_W;
	h->dst.max_h = DI_MAX_H;
	h->dst.bg_w = a->bg_w;
	h->dst.bg_h = a->bg_h;
	h->dst.x = a->x;
	h->dst.y = a->y;
	h->dst.w = a->w;
	h->dst.h = a->h;
}

#endif /* KFLOW_DI_LOGIC_H */
