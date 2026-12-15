/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_dei_motion on NA51068: one picture's DEI321 job (host-buildable,
 * tested by tests/dei_motion68_test.c). The same use of the engine as
 * NA51103's ../../na51103/dei_motion (docs/dei321.md, "Motion of
 * progressive pictures"): the luma plane handed over as a packed 4:2:2
 * frame of w / 2 pixels a line, interleaved, the window the frame's
 * height; TMNR reads the stream's reference and writes its result over it;
 * the motion map (DMA 0x16C) says which blocks moved.
 */
#ifndef DEI_MOTION68_LOGIC_H
#define DEI_MOTION68_LOGIC_H

#ifndef HOST_TEST
#include <linux/string.h>
#include <linux/types.h>
#endif
#include <kdrv_videoprocess/dei321_drv.h>
#include <kdrv_videoprocess/dei_motion_abi.h>

#define DM68_VAR_SZ	0x1000	/* TMNR variance: kflow_di's DI_VAR_BUF_SIZE */
#define DM68_MOT_SZ	0x200	/* TMNR motion map: DI_MOTION_BUF_SIZE */

/* the physical addresses of what a job reads and writes beside the picture */
struct dm68_bufs {
	u32 ref;		/* the reference, read and written in place */
	u32 var, mot;
	u32 dst;		/* written, never read: without it no map */
	int primed;		/* the reference holds the stream's last picture */
};

/* a buffer of `size` bytes at `pa` ends past 4 GiB (no wrap: size < 4 GiB) */
static inline int dm68_past_4g(u64 pa, u64 size)
{
	return pa > 0x100000000ull - size;
}

/* The request's checks: what the engine and the map can take. The
 * engine's buffer width (stride / 2) is a 13-bit field. */
static inline int dm68_check(const struct dei_motion_req *q)
{
	u64 ref_sz = (u64)q->stride * q->h, dst_sz = (u64)q->w * q->h;

	if (q->slot >= DEI_MOTION_SLOTS || !q->luma_pa || (q->luma_pa & 7) ||
	    q->w < 64 || q->w > 1920 || (q->w & 31) || q->h < 64 || q->h > 1088 || (q->h & 31) ||
	    q->stride < q->w || (q->stride & 7) || q->stride / 2 > 0x1fff ||
	    dm68_past_4g(q->luma_pa, ref_sz) ||
	    (q->ref_pa & 7) || dm68_past_4g(q->ref_pa, ref_sz) ||
	    (q->dst_pa & 7) || dm68_past_4g(q->dst_pa, dst_sz))
		return -1;
	return 0;
}

/* The nine block thresholds, as kflow_di computes them (from its buffer,
 * the window there; here the window's): a first column 100 engine pixels
 * wide, then 128; rows of 32 lines. */
static inline void dm68_motion_th(u16 th[9], unsigned int mult, unsigned int bg_w,
				  unsigned int bg_h)
{
	int i, r = ((int)bg_w - 100) % 128;
	unsigned int rw = r > 0 ? (unsigned int)r : 128;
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
	/* all but the first two fields are 12 bits: a larger factor stays at their top */
	for (i = 2; i < 9; i++)
		if (th[i] > 0xfff)
			th[i] = 0xfff;
}

/* The map's shape: rows of 32 lines; columns 200 luma pixels, then 256. */
static inline void dm68_map_shape(const struct dei_motion_req *q, unsigned int *rows,
				  unsigned int *cols)
{
	unsigned int ew = q->w / 2;

	*rows = (q->h + 31) / 32;
	*cols = 1 + (ew > 100 ? (ew - 100 + 127) / 128 : 0);
}

/* One picture's job. The deinterlacer's own parameters are those
 * NA51103's module runs with (its output is not read). */
static inline void dm68_build(struct dei321_config_s *c, const struct dei_motion_req *q,
			      const struct dm68_bufs *b)
{
	unsigned int bw = q->stride / 2, w = q->w / 2, h = q->h, line = bw * 2;
	struct roi_param_t *r = &c->roi_param;
	struct dma_param_t *d = &c->dma_param;
	struct glb_ctl_s *g = &c->glb_ctl;
	struct tmnr_param_t *t = &c->tmnr_param;
	struct di_param_t *p = &c->di_param;
	u16 th[9];

	memset(c, 0, sizeof(*c));
	c->src_type = SRC_TYPE_YUV422_INTER;
	c->ref_type = REF_TYPE_YUV422_INTER;
	c->des_type = DES_TYPE_YUV422_PRO;

	/* the frame's height: a field's processes the top half only (NA51103) */
	r->src_width = bw;
	r->src_height = h;
	r->src_in_width = w;
	r->src_in_height = h;
	r->refr_width = r->refw_width = bw;
	r->refr_height = r->refw_height = h;
	r->refr_in_width = r->refw_in_width = w;
	r->refr_in_height = r->refw_in_height = h;
	r->des_width = w;
	r->des_height = h;
	r->out_width = w;
	r->out_height = h;

	d->top_src_addr = (u32)q->luma_pa;
	d->bot_src_addr = (u32)q->luma_pa + line;
	/* the reference laid out as the source (stride x height bytes); a
	 * stream's first picture is its own reference */
	d->top_ref_w_addr = b->ref;
	d->bot_ref_w_addr = b->ref + line;
	if (b->primed) {
		d->top_ref_r_addr = d->top_ref_w_addr;
		d->bot_ref_r_addr = d->bot_ref_w_addr;
	} else {
		d->top_ref_r_addr = d->top_src_addr;
		d->bot_ref_r_addr = d->bot_src_addr;
	}
	d->var_addr = b->var;
	d->motion_addr = b->mot;
	d->des_ch0_res0_dp0_addr = b->dst;

	g->tmnr_en = 1;
	g->spdi_en = 1;
	g->ch0_en = 1;
	g->tmnr_learn_en = 1;
	g->tmnr_rlt_w = 1;

	t->y_var = q->y_var ? q->y_var : 8;
	t->cb_var = 12;
	t->cr_var = 12;
	t->k = 3;
	t->auto_recover = 1;
	t->rapid_recover = 1;
	t->trade_thres = 64;
	t->suppress_strength = 24;
	t->nf = 5;
	t->var_offset = 2;
	t->td_gmm_motion_th = 8;
	t->motion_var = 8;
	t->tmnr_fcs_th = 16;
	t->tmnr_fcs_weight = 8;
	/* the window's width: a padded buffer's would size the last column wrong */
	dm68_motion_th(th, q->mult ? q->mult : 1, w, h);
	t->motion_top_lft_th = th[0];
	t->motion_top_nrm_th = th[1];
	t->motion_top_rgt_th = th[2];
	t->motion_nrm_lft_th = th[3];
	t->motion_nrm_nrm_th = th[4];
	t->motion_nrm_rgt_th = th[5];
	t->motion_bot_lft_th = th[6];
	t->motion_bot_nrm_th = th[7];
	t->motion_bot_rgt_th = th[8];
	t->dpr_motion_th = 64;
	t->dpr_cnt_th = 1;

	p->top_motion_en = 1;
	p->bot_motion_en = 1;
	p->auto_th_en = 1;
	p->strong_md_en = 1;
	p->mmb_en = 1;
	p->smb_en = 1;
	p->emb_en = 1;
	p->lmb_en = 1;
	p->corner_detect_en = 1;
	p->strong_edge = 40;
	p->strong_md_th = 40;
	p->md_th = 10;
	p->line_admit = 4;
	p->lmb_th = 6;
	p->mmb_th = 16;
	p->smb_th = 4;
	p->emb_th = 8;
	p->ela_h_th = 60;
	p->ela_l_th = 20;
	p->mmb_scene_change_en = 1;
	p->mmb_scene_change_th = 1080;
}

#endif /* DEI_MOTION68_LOGIC_H */
