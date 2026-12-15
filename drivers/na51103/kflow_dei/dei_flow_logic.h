/* SPDX-License-Identifier: GPL-2.0 */
/*
 * kflow_dei's hardware-independent part: em job properties -> a job
 * description, stripes, per-channel IQ parameters (GMM, TMNR, DIE) with
 * their defaults, and the engine job configurations for open_kdrv_dei.
 * No kernel dependencies: tests/kflow_dei_test.c builds it on the host.
 * See docs/dei.md, "em properties" and "From a job to the engine".
 */
#ifndef KFLOW_DEI_FLOW_LOGIC_H
#define KFLOW_DEI_FLOW_LOGIC_H

#ifndef HOST_TEST
#include <linux/string.h>
#include <linux/types.h>
#endif
#include <kflow_common/em.h>
#include <kflow_videoprocess/di_ioctl.h>
#include <kdrv_videoprocess/kdrv_dei.h>

#define DEI_STRIPE_W		960	/* the engine's widest column (vendor DI_MAX_HSIZE) */
#define DEI_MAX_STRIPES		4	/* vendor SW_COL_MAX */
#define DEI_VAR_BUF_SIZE	0x1000	/* per stripe */
#define DEI_MOTION_BUF_SIZE	0x200
#define DEI_PMMB_BUF_SIZE	0x440
#define DEI_GMM_BUF_SIZE	0xff00

/* em buffer types (kflow_common/usr.h VPD_BUFTYPE_*) */
#define DEI_EM_YUV420		0x10
#define DEI_EM_YUV420_SCE	0x11
#define DEI_EM_YUV422		0x20
#define DEI_EM_YUV422_SCE	0x21
#define DEI_EM_DST_KEEP		0x35	/* passed through unconverted by the vendor */

/* ID_DIDN_MODE functions */
#define DEI_FUNC_TMNR		0x1
#define DEI_FUNC_SPDI		0x2
#define DEI_FUNC_TMDI		0x4
#define DEI_ID_DIDN_MODE	0x703

/*
 * source: only YUV422; interlace 0 -> two fields after each other, 1/2 ->
 * interleaved. Either way its heights are the frame's (two fields).
 */
static inline int dei_src_type(unsigned int em_fmt, unsigned int interlace)
{
	if (em_fmt != DEI_EM_YUV422)
		return -1;
	if (interlace == 0)
		return DEI_DRV_SRC_YUV422_PRO;
	if (interlace == 1 || interlace == 2)
		return DEI_DRV_SRC_YUV422_INTER;
	return -1;
}

static inline int dei_dst_type(unsigned int em_fmt)
{
	switch (em_fmt) {
	case DEI_EM_YUV422:	return DEI_DRV_DST_YUV422;
	case DEI_EM_YUV422_SCE:	return DEI_DRV_DST_YUV422_SCE;
	case DEI_EM_YUV420:	return DEI_DRV_DST_YUV420;
	case DEI_EM_YUV420_SCE:	return DEI_DRV_DST_YUV420_SCE;
	}
	return -1;
}

/* the vendor's dei_uti_get_dst_buf_sz: bytes of a destination picture */
static inline unsigned int dei_dst_buf_size(unsigned int w, unsigned int h, int type)
{
	unsigned int h2 = (h + 1) & ~1u;

	switch (type) {
	case DEI_DRV_DST_YUV422:	return h2 * ((w + 7) & ~7u) * 2;
	case DEI_DRV_DST_YUV422_SCE:	return h2 * ((w + 31) >> 5) * 0x30;
	case DEI_DRV_DST_YUV420:	return h2 * ((w + 15) & ~15u) * 3 >> 1;
	case DEI_DRV_DST_YUV420_SCE:	return h2 * ((((w + 31) >> 5) * 3 + 1) >> 1) * 0x30 >> 1;
	}
	return 0;
}

/* ---- a job's properties ---- */

struct dei_win {
	unsigned short bg_w, bg_h, x, y, w, h;
};

struct dei_vg_param {
	unsigned int src_fmt, dst_fmt;	/* em buffer types */
	struct dei_win src, dst;
	unsigned int interlace;		/* ID_FRAME_INTERLACE */
	unsigned int func;		/* DEI_FUNC_* from ID_DIDN_MODE */
};

#define DEI_PTY_ERR_SRC_FMT	-1
#define DEI_PTY_ERR_DST_FMT	-2
#define DEI_PTY_ERR_DIM		-3	/* a zero width or height */
#define DEI_PTY_ERR_INTERLACE	-4

static inline unsigned int dei_didn_func(unsigned int didn)
{
	static const unsigned char di_map[3] = { 0, DEI_FUNC_TMDI, DEI_FUNC_SPDI };
	unsigned int di = (didn & 0xff) >> 4;

	return ((didn & 0xf) ? DEI_FUNC_TMNR : 0) |
	       (di < 3 ? di_map[di] : DEI_FUNC_TMDI | DEI_FUNC_SPDI);
}

/* walk the input properties (the vendor's dei_flow_to_vg_process) */
static inline int dei_parse_props(const struct video_properties_t *props, struct dei_vg_param *p)
{
	unsigned int i, id, v;

	memset(p, 0, sizeof(*p));
	for (i = 0; i < props->max_p_num && props->p[i].id; i++) {
		id = props->p[i].id;
		v = props->p[i].value;
		switch (id) {
		case ID_SRC_FMT:
			if (v != DEI_EM_YUV422)
				return DEI_PTY_ERR_SRC_FMT;
			p->src_fmt = v;
			break;
		case ID_SRC_XY:
			p->src.x = v >> 16;
			p->src.y = v & 0xffff;
			break;
		case ID_SRC_DIM:
			p->src.w = v >> 16;
			p->src.h = v & 0xffff;
			if (!p->src.w || !p->src.h)
				return DEI_PTY_ERR_DIM;
			break;
		case ID_SRC_BG_DIM:
			p->src.bg_w = v >> 16;
			p->src.bg_h = v & 0xffff;
			if (!p->src.bg_w || !p->src.bg_h)
				return DEI_PTY_ERR_DIM;
			break;
		case ID_DST_FMT:
			if (dei_dst_type(v) < 0)
				return DEI_PTY_ERR_DST_FMT;
			p->dst_fmt = v;
			break;
		case ID_DST_XY:
			p->dst.x = v >> 16;
			p->dst.y = v & 0xffff;
			break;
		case ID_DST_DIM:
			p->dst.w = v >> 16;
			p->dst.h = v & 0xffff;
			if (!p->dst.w || !p->dst.h)
				return DEI_PTY_ERR_DIM;
			break;
		case ID_DST_BG_DIM:
			p->dst.bg_w = v >> 16;
			p->dst.bg_h = v & 0xffff;
			if (!p->dst.bg_w || !p->dst.bg_h)
				return DEI_PTY_ERR_DIM;
			break;
		case ID_FRAME_INTERLACE:
			if ((int)v < 0)
				return DEI_PTY_ERR_INTERLACE;
			p->interlace = v;
			break;
		case DEI_ID_DIDN_MODE:
			p->func = dei_didn_func(v);
			break;
		}
	}
	return 0;
}

static inline unsigned int dei_stripes(unsigned int w)
{
	return (w + DEI_STRIPE_W - 1) / DEI_STRIPE_W;
}

/* width of stripe i of a w wide window */
static inline unsigned int dei_stripe_w(unsigned int w, unsigned int i)
{
	unsigned int left = w > i * DEI_STRIPE_W ? w - i * DEI_STRIPE_W : 0;

	return left > DEI_STRIPE_W ? DEI_STRIPE_W : left;
}

/* ---- per-channel IQ parameters ---- */

struct dei_iq {
	int gmm_en;			/* DI_IOC_*_GMM_ENABLE, default 0 */
	di_gmm_param_t gmm;
	int tmnr_en;			/* default 0: follow the job's DIDN mode */
	di_tmnr_param_t tmnr;
	int dif_en;			/* default 1 (no ioctl changes it) */
	di_die_param_t die;
};

static inline void dei_iq_default(struct dei_iq *q)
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

/* TMNR on for a job: enable 1 forces it on, 0 follows the job, else off */
static inline int dei_tmnr_on(int tmnr_en, unsigned int func)
{
	if (tmnr_en == 1)
		return 1;
	if (tmnr_en == 0)
		return !!(func & DEI_FUNC_TMNR);
	return 0;
}

/*
 * TMNR motion thresholds (top/nrm/bot rows x lft/nrm/rgt columns): the
 * pixel count of each block class times motion_th_mult percent. Blocks are
 * 128x32 with a 100-pixel first column; the last column and row are what
 * is left of the buffer size.
 */
static inline void dei_tmnr_motion_th(unsigned short th[9], unsigned int mult,
				      unsigned int bg_w, unsigned int bg_h)
{
	int r = ((int)(bg_w & 0xffff) - 100) % 128;
	unsigned int rw = r ? (unsigned int)r : 128;
	unsigned int rh = (bg_h & 0x1f) ? (bg_h & 0x1f) : 32;

	if (r < 0)
		rw = (unsigned int)r;	/* as the vendor: a negative remainder wraps */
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
struct dei_ch_bufs {
	unsigned int stripes;		/* how many stripes they cover */
	unsigned int var, motion, pmmb, gmm;	/* 0: not allocated */
};

/* the two previous source frames, for TMNR */
struct dei_refs {
	unsigned int cnt;
	unsigned int addr[2][2];	/* [0] n-1, [1] n-2; top/bottom field */
};

/* job inputs that are not properties */
struct dei_job_bufs {
	unsigned int src_pa;
	unsigned int dst_pa[2];		/* 0: channel off */
};

/*
 * The job's buffers hold what the engine reads and writes: the source frame
 * and, per enabled channel, a whole destination picture (the vendor's
 * dei_uti_get_dst_buf_sz). NULL, or what does not fit.
 *
 * Source heights are the frame's (both fields), for either source type:
 * the engine reads h / 2 lines of each field (measured on the NT98332: a
 * field height deinterlaces the top half of the picture only), and the
 * vendor puts type 0's bottom field at bg_w * bg_h bytes, half of a
 * bg_w x bg_h 4:2:2 frame. So the source is bg_h lines of bg_w 4:2:2
 * pixels: interleaved, or two bg_h / 2-line fields one after the other.
 */
static inline const char *dei_bufs_check(const struct dei_vg_param *p,
					 const struct dei_job_bufs *b, unsigned int src_size,
					 const unsigned int dst_size[2])
{
	int dt = dei_dst_type(p->dst_fmt), i;
	unsigned long long need;

	/* the engine's 13-bit sizes (dei_chk_bound): the products below cannot wrap */
	if (p->src.bg_w > 0x1fff || p->src.bg_h > 0x1fff ||
	    p->dst.bg_w > 0x1fff || p->dst.bg_h > 0x1fff)
		return "picture past 8191 x 8191";
	need = (unsigned long long)p->src.bg_w * p->src.bg_h * 2;
	if (need > src_size || b->src_pa + need > 0x100000000ull)
		return "source past its buffer";
	need = dei_dst_buf_size(p->dst.bg_w, p->dst.bg_h, dt);
	for (i = 0; i < 2; i++)
		if (b->dst_pa[i] && (need > dst_size[i] || b->dst_pa[i] + need > 0x100000000ull))
			return "destination past its buffer";
	return NULL;
}

/*
 * The engine configuration of stripe i (the vendor's roi, tmnr, gmm and
 * dif data_transform steps). p was checked by dei_check_param().
 */
static inline void dei_build_cfg(struct dei_drv_job_cfg *c, const struct dei_vg_param *p,
				 const struct dei_job_bufs *b, const struct dei_iq *q,
				 const struct dei_ch_bufs *cb, const struct dei_refs *refs,
				 unsigned int i)
{
	unsigned int sw = dei_stripe_w(p->src.w, i);
	unsigned int src_type = dei_src_type(p->src_fmt, p->interlace);
	const struct dei_win *s = &p->src;
	struct dei_drv_tmnr *t = &c->tmnr;
	struct dei_drv_di *d = &c->di;

	memset(c, 0, sizeof(*c));
	c->src.fmt = src_type;
	c->src.addr[0] = b->src_pa;
	c->src.addr[1] = b->src_pa + (src_type == DEI_DRV_SRC_YUV422_PRO ?
				      (unsigned int)s->bg_w * s->bg_h : (unsigned int)s->bg_w * 2);
	c->src.bg_w = s->bg_w;
	c->src.bg_h = s->bg_h;
	c->src.x = s->x + i * DEI_STRIPE_W;
	c->src.y = s->y;
	c->src.w = sw;
	c->src.h = s->h;

	c->dst.fmt = dei_dst_type(p->dst_fmt);
	c->dst.addr[0] = b->dst_pa[0];
	c->dst.addr[1] = b->dst_pa[1];
	c->ch_en[0] = !!b->dst_pa[0];
	c->ch_en[1] = !!b->dst_pa[1];
	c->dst.bg_w = p->dst.bg_w;
	c->dst.bg_h = p->dst.bg_h;
	c->dst.x = p->dst.x + i * DEI_STRIPE_W;
	c->dst.y = p->dst.y;
	c->dst.w = sw;		/* the engine does not scale */
	c->dst.h = p->dst.h;

	/* TMNR, with the previous frames as references */
	if (dei_tmnr_on(q->tmnr_en, p->func) && cb->var && cb->motion && i < cb->stripes) {
		const di_tmnr_param_t *tp = &q->tmnr;

		t->en = 1;
		t->tmndi_en = !!(p->func & DEI_FUNC_TMDI);
		t->learn_en = tp->tmnr_learn_en;
		c->ref_r = c->src;
		c->ref_w = c->src;
		c->ref_r.addr[0] = refs->cnt > 0 ? refs->addr[0][0] : c->src.addr[0];
		c->ref_r.addr[1] = refs->cnt > 0 ? refs->addr[0][1] : c->src.addr[1];
		c->ref_w.addr[0] = refs->cnt > 1 ? refs->addr[1][0] : 0;
		c->ref_w.addr[1] = refs->cnt > 1 ? refs->addr[1][1] : 0;
		t->rlt_w = refs->cnt > 1;
		t->var_addr = cb->var + i * DEI_VAR_BUF_SIZE;
		t->motion_addr = cb->motion + i * DEI_MOTION_BUF_SIZE;
		t->y_var = tp->y_var;
		t->cb_var = tp->cb_var;
		t->cr_var = tp->cr_var;
		t->k = tp->k;
		t->td_gmm_motion_en = 0;
		t->auto_recover = 1;
		t->rapid_recover = 1;
		t->trade_thres = tp->trade_thres;
		t->suppress_strength = tp->suppress_strength;
		t->nf = tp->nf;
		t->var_offset = tp->var_offset;
		t->td_gmm_motion_th = 8;
		t->motion_var = tp->motion_var;
		t->fcs_th = tp->tmnr_fcs_th;
		t->fcs_weight = tp->tmnr_fcs_weight;
		t->fcs_en = tp->tmnr_fcs_en;
		dei_tmnr_motion_th(t->motion_th, tp->motion_th_mult, s->bg_w, s->bg_h);
		t->dpr_motion_th = tp->dpr_motion_th;
		t->dpr_cnt_th = tp->dpr_cnt_th;
		t->dpr_mode = tp->dpr_mode;
		t->dpr_en = tp->dpr_en;
	}

	/* GMM */
	if (q->gmm_en && cb->gmm && i < cb->stripes) {
		const di_gmm_param_t *g = &q->gmm;

		c->gmm.en = 1;
		c->gmm.scene_change_en = 1;
		c->gmm.buf_addr = cb->gmm + i * DEI_GMM_BUF_SIZE;
		c->gmm.alpha = g->gmm_alpha;
		c->gmm.one_min_alpha = g->gmm_one_min_alpha;
		c->gmm.init_val = g->gmm_init_val;
		c->gmm.tb = g->gmm_tb;
		c->gmm.sigma = g->gmm_sigma;
		c->gmm.tg = g->gmm_tg;
		c->gmm.alpha_accuracy = g->gmm_alpha * 0x1fff;
		c->gmm.prune = g->gmm_prune;
	}

	/* deinterlace: spatial always on, the rest per the DIE parameters */
	d->spdi_en = 1;
	if (q->dif_en) {
		const di_die_param_t *e = &q->die;

		d->top_motion_en = e->top_motion_en;
		d->bot_motion_en = e->bot_motion_en;
		d->auto_th_en = e->auto_th_en;
		d->strong_md_en = e->strong_md_en;
		d->mmb_en = e->mmb_en;
		d->smb_en = e->smb_en;
		d->emb_en = e->emb_en;
		d->lmb_en = e->lmb_en;
		d->corner_detect_en = e->corner_detect_en;
		d->gmm_motion_en = e->di_gmm_motion_en;
		d->all_motion = e->all_motion;
		d->all_static = e->all_static;
		d->strong_edge = e->strong_edge;
		d->strong_md_th = e->strong_md_th;
		d->md_th = e->md_th;
		d->line_admit = e->line_admit;
		d->lmb_th = e->lmb_th;
		d->mmb_th = e->mmb_th;
		d->smb_th = e->smb_th;
		d->emb_th = e->emb_th;
		d->ela_h_th = e->ela_h_th;
		d->ela_l_th = e->ela_l_th;
		d->mmb_scene_change_en = e->mmb_scene_change_en;
		d->mmb_scene_change_th = e->mmb_scene_change_th;
		d->boundary[0] = e->ch0_row1_status_ctrl;
		d->boundary[1] = e->ch1_row1_status_ctrl;
		d->boundary[2] = e->ch0_last_row_status_ctrl;
		d->boundary[3] = e->ch1_last_row_status_ctrl;
		if (e->pmmb_en && cb->pmmb && i < cb->stripes) {
			d->pmmb_en = 1;
			d->pmmb_addr = cb->pmmb + i * DEI_PMMB_BUF_SIZE;
		}
		/* emb and pmmb need mmb (the vendor forces it with a warning) */
		if (!d->mmb_en && (d->emb_en || d->pmmb_en))
			d->mmb_en = 1;
	}
}

/* what a job needs beyond the properties; 0 or a DEI_PTY_ERR_* */
static inline int dei_check_param(const struct dei_vg_param *p)
{
	if (dei_src_type(p->src_fmt, p->interlace) < 0)
		return DEI_PTY_ERR_SRC_FMT;
	if (dei_dst_type(p->dst_fmt) < 0)
		return DEI_PTY_ERR_DST_FMT;
	if (!p->src.w || !p->src.h || !p->src.bg_w || !p->src.bg_h ||
	    !p->dst.h || !p->dst.bg_w || !p->dst.bg_h)
		return DEI_PTY_ERR_DIM;
	if (dei_stripes(p->src.w) > DEI_MAX_STRIPES)
		return DEI_PTY_ERR_DIM;
	/*
	 * the engine does not scale: a destination window taller than the
	 * source (a field height against a frame) leaves rows unwritten
	 */
	if (p->src.h != p->dst.h)
		return DEI_PTY_ERR_DIM;
	return 0;
}

/*
 * What the channel's TMNR references must share with a job to be read as
 * its previous frames: the window, the source type and the buffer size
 * (the reference ports take the job's bg_w as their stride).
 */
static inline unsigned long long dei_ref_key(const struct dei_vg_param *p)
{
	return p->src.w | (unsigned long long)p->src.h << 16 |
	       (unsigned long long)p->src.bg_w << 32 | (unsigned long long)p->src.bg_h << 48 |
	       (dei_src_type(p->src_fmt, p->interlace) == DEI_DRV_SRC_YUV422_INTER ? 1ull << 15 : 0);
}

/* ---- DI_IOC_GET_HW_SPEC_INFO (the vendor's dei_roi_get_hw_info) ---- */

static inline void dei_hw_info(di_hw_info_t *h)
{
	/* destination alignments per type: bg_w, bg_h, x, y, w, h */
	static const unsigned char dst_al[4][6] = {
		{ 8, 2, 4, 2, 16, 16 }, { 32, 2, 32, 2, 32, 16 },
		{ 16, 2, 8, 2, 16, 16 }, { 32, 2, 32, 2, 32, 16 },
	};
	int dt;

	h->src_valid = 1;
	h->dst_valid = 1;
	if (dei_src_type(h->src_fmt, h->feature) < 0) {
		h->src_valid = 0;
	} else {
		/* as the vendor fills it from its table (bg_h and y look swapped) */
		h->src.bg_w = 4;
		h->src.bg_h = 4;
		h->src.x = 2;
		h->src.y = 4;
		h->src.w = 16;
		h->src.h = 16;
		h->src.min_w = 64;
		h->src.min_h = 32;
		h->src.max_w = DEI_STRIPE_W;
		h->src.max_h = 4096;
	}
	dt = dei_dst_type(h->dst_fmt);
	if (dt < 0) {
		h->dst_valid = 0;
	} else {
		h->dst.bg_w = dst_al[dt][0];
		h->dst.bg_h = dst_al[dt][1];
		h->dst.x = dst_al[dt][2];
		h->dst.y = dst_al[dt][3];
		h->dst.w = dst_al[dt][4];
		h->dst.h = dst_al[dt][5];
		h->dst.min_w = (dt == DEI_DRV_DST_YUV422_SCE || dt == DEI_DRV_DST_YUV420_SCE) ?
			       160 : 64;
		h->dst.min_h = 48;
		h->dst.max_w = DEI_STRIPE_W;
		h->dst.max_h = 4096;
	}
	if (h->src.min_w < h->dst.min_w)
		h->src.min_w = h->dst.min_w;
}

#endif /* KFLOW_DEI_FLOW_LOGIC_H */
