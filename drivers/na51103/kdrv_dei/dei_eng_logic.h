/* SPDX-License-Identifier: GPL-2.0 */
/*
 * DEI register map, job -> register programming, parameter checks and the
 * link-list command format, free of kernel dependencies so
 * tests/kdrv_dei_test.c can run them against a fake register file.
 * See docs/dei.md.
 */
#ifndef KDRV_DEI_ENG_LOGIC_H
#define KDRV_DEI_ENG_LOGIC_H

#ifndef HOST_TEST
#include <linux/string.h>
#include <linux/types.h>
#endif
#include <kdrv_videoprocess/kdrv_dei.h>

/* ---- registers (byte offsets) ---- */

#define DEI_CTRL		0x000
#define   DEI_CTRL_LL_FIRE	(1u << 31)	/* run the link list at DEI_LL_ADDR */
#define   DEI_CTRL_FIRE		(1u << 30)	/* run the programmed job */
#define   DEI_CTRL_KEEP		0x3f000000u	/* bits 29:24 kept by a fire; 23:0 too */
#define DEI_GLB			0x004	/* function enables, enum dei_glb_bit */
#define DEI_FMT			0x008
#define   DEI_FMT_RLT_W		(1u << 0)
#define   DEI_FMT_DST_SCE	(1u << 1)	/* compressed destination */
#define   DEI_FMT_SRC_SHIFT	2		/* [3:2] enum dei_drv_src_fmt */
#define   DEI_FMT_REF_SHIFT	4		/* [5:4] enum dei_drv_ref_fmt */
#define   DEI_FMT_DST_420	(1u << 8)
#define   DEI_FMT_DST_MASK	0x1c2u		/* bits 1, 6, 7, 8 */
#define DEI_STATUS		0x01C	/* write back to clear */
#define   DEI_STS_FRAME_DONE	(1u << 0)
#define   DEI_STS_ERR1		(1u << 1)	/* logged by the vendor ISR, meaning unknown */
#define   DEI_STS_LL_DONE	(1u << 2)
#define   DEI_STS_ERR3		(1u << 3)	/* as bit 1 */
#define DEI_GMM_SC_TH		0x030
#define DEI_GMM_SC_W0		0x034
#define DEI_GMM_SC_W1		0x038
#define DEI_GMM_PRE_SC_W0	0x03C
#define DEI_GMM_PRE_SC_W1	0x040
#define DEI_PMMB_SC_W0		0x044
#define DEI_PMMB_SC_W1		0x048
#define DEI_GMM_ALPHA		0x04C
#define DEI_GMM_INIT		0x050
#define DEI_GMM_ACC		0x054
#define DEI_GMM_PRUNE		0x058
#define DEI_TMNR_VAR		0x070
#define DEI_TMNR_TRADE		0x074
#define DEI_TMNR_OFS		0x078
#define DEI_TMNR_MTH0		0x07C	/* top_lft | top_nrm << 16 */
#define DEI_TMNR_MTH1		0x080	/* top_rgt | nrm_lft << 16 (12 bits each) */
#define DEI_TMNR_MTH2		0x084	/* nrm_nrm | nrm_rgt << 16 */
#define DEI_TMNR_MTH3		0x088	/* bot_lft | bot_nrm << 16 */
#define DEI_TMNR_MTH4		0x08C	/* bot_rgt [11:0], DPR [31:16] */
#define DEI_DI_COLORKEY		0x0A0
#define DEI_DI_EN		0x0A4
#define DEI_DI_TH0		0x0A8
#define DEI_DI_TH1		0x0AC
#define DEI_DI_TH2		0x0B0
#define DEI_DI_ELA		0x0B4
#define DEI_DI_SC		0x0B8
#define DEI_DI_OSG0		0x0BC
#define DEI_DI_OSG1		0x0C0
#define DEI_DI_OSG2		0x0C4
#define DEI_DI_FCS		0x0C8
#define DEI_SRC_BG		0x110	/* w [12:0] | h [28:16]: buffer */
#define DEI_SRC_WIN		0x114	/* window size */
#define DEI_SRC_XY		0x118	/* window position */
#define DEI_REFR_BG		0x11C
#define DEI_REFR_WIN		0x120
#define DEI_REFR_XY		0x124
#define DEI_REFW_BG		0x128
#define DEI_REFW_WIN		0x12C
#define DEI_REFW_XY		0x130
#define DEI_DST_BG		0x134
#define DEI_DST_WIN		0x138
#define DEI_DST_XY		0x13C
#define DEI_DMA_ADDR(n)		(0x150 + 4 * (n))	/* bits 31:0 */
#define DEI_DMA_ADDR_HI(n)	(0x1D0 + 4 * (n))	/* [3:0] bits 35:32 */
#define DEI_BOUNDARY		0x190
#define DEI_LL_ADDR		DEI_DMA_ADDR(12)	/* 0x180 */
#define DEI_LL_ADDR_HI		DEI_DMA_ADDR_HI(12)	/* 0x200 */

#define DEI_REG_SIZE		0x204	/* the vendor's register shadow */
#define DEI_REG_NUM		(DEI_REG_SIZE / 4)

/* DMA channels (DEI_DMA_ADDR index) */
enum dei_dma {
	DEI_DMA_SRC_TOP = 0, DEI_DMA_SRC_BOT,
	DEI_DMA_REFR_TOP, DEI_DMA_REFR_BOT,
	DEI_DMA_REFW_TOP, DEI_DMA_REFW_BOT,
	DEI_DMA_VAR, DEI_DMA_MOTION, DEI_DMA_PMMB, DEI_DMA_GMM,
	DEI_DMA_DST_CH0, DEI_DMA_DST_CH1,
	DEI_DMA_LL,
	DEI_DMA_NUM
};

/* DEI_GLB bits */
enum dei_glb_bit {
	DEI_GLB_TMNR = 0, DEI_GLB_SPDI, DEI_GLB_TMNDI, DEI_GLB_CH0, DEI_GLB_CH1,
	DEI_GLB_TMNR_LEARN, DEI_GLB_GMM, DEI_GLB_GMM_SC, DEI_GLB_PMMB,
	DEI_GLB_COLORKEY, DEI_GLB_FCS,
};

/* ---- link-list commands: 64 bits, low word first ---- */

#define DEI_LL_CMD_WRITE	0x8u	/* hi[31:28] */
#define DEI_LL_CMD_NEXT		0x2u
#define DEI_LL_CMD_END		0x0u
#define DEI_LL_BYTE_EN		0xF000u	/* hi[15:12]: all four bytes */
#define DEI_LL_BLK_CMDS		202	/* commands per block (vendor: 0x650 bytes) */
#define DEI_LL_BLK_SIZE		(DEI_LL_BLK_CMDS * 8)

static inline unsigned long long dei_ll_write(unsigned int off, unsigned int val)
{
	unsigned int hi = (DEI_LL_CMD_WRITE << 28) | DEI_LL_BYTE_EN | (off & 0xfff);

	return ((unsigned long long)hi << 32) | val;
}

/* continue at addr (byte address, 8-aligned, < 2^40); id [3:0] */
static inline unsigned long long dei_ll_next(unsigned long long addr, unsigned int id)
{
	unsigned int hi = (DEI_LL_CMD_NEXT << 28) | (unsigned int)((addr >> 24) & 0xffff);
	unsigned int lo = (unsigned int)((addr & 0xffffff) << 8) | (id & 0xf);

	return ((unsigned long long)hi << 32) | lo;
}

static inline unsigned long long dei_ll_end(unsigned int id)
{
	return id & 0xf;
}

/* the CTRL value that fires: keep bits 29:0, set one of 31/30 */
static inline unsigned int dei_ctrl_fire(unsigned int ctrl, int ll)
{
	return (ctrl & ~(DEI_CTRL_LL_FIRE | DEI_CTRL_FIRE)) |
	       (ll ? DEI_CTRL_LL_FIRE : DEI_CTRL_FIRE);
}

/* ---- register shadow ---- */

struct dei_regs {
	unsigned int v[DEI_REG_NUM];
	unsigned char dirty[DEI_REG_NUM];
};

static inline void dei_reg_set(struct dei_regs *r, unsigned int off, unsigned int val)
{
	r->v[off / 4] = val;
	r->dirty[off / 4] = 1;
}

/* update [lo+width-1:lo] of a register */
static inline void dei_reg_field(struct dei_regs *r, unsigned int off, unsigned int lo,
				 unsigned int width, unsigned int val)
{
	unsigned int mask = (width >= 32 ? 0xffffffffu : ((1u << width) - 1)) << lo;

	dei_reg_set(r, off, (r->v[off / 4] & ~mask) | ((val << lo) & mask));
}

static inline unsigned int dei_wh(unsigned int a, unsigned int b)
{
	return (a & 0x1fff) | ((b & 0x1fff) << 16);
}

/* ---- parameter checks (the vendor's alignment tables, dei_drv_chk_roi) ---- */

struct dei_align {
	unsigned short bg_w, bg_h, x, y, w, h;
};

static const struct dei_align dei_src_align = { 4, 2, 4, 2, 16, 16 };
static const struct dei_align dei_dst_align[DEI_DRV_DST_MAX] = {
	[DEI_DRV_DST_YUV422]	 = { 8, 2, 4, 2, 16, 16 },
	[DEI_DRV_DST_YUV422_SCE] = { 32, 2, 32, 2, 32, 16 },
	[DEI_DRV_DST_YUV420]	 = { 16, 2, 8, 2, 16, 16 },
	[DEI_DRV_DST_YUV420_SCE] = { 32, 2, 32, 2, 32, 16 },
};

/*
 * Destination format bits of register 0x008. The vendor converts
 * enum dei_drv_dst_fmt to its dei321 codes {0, 2, 3, 5} (422, 422 YC,
 * 420, 420 YC) and those to bit 1 (compressed) and bit 8 (4:2:0).
 */
static inline unsigned int dei_dst_fmt_bits(unsigned int fmt)
{
	return ((fmt == DEI_DRV_DST_YUV422_SCE || fmt == DEI_DRV_DST_YUV420_SCE) ?
		DEI_FMT_DST_SCE : 0) | (fmt >= DEI_DRV_DST_YUV420 ? DEI_FMT_DST_420 : 0);
}

#define DEI_ERR_SRC_FMT		-1
#define DEI_ERR_SRC_ALIGN	-2
#define DEI_ERR_SRC_BOUND	-3
#define DEI_ERR_DST_FMT		-4
#define DEI_ERR_DST_ALIGN	-5
#define DEI_ERR_DST_BOUND	-6
#define DEI_ERR_REF_FMT		-7
#define DEI_ERR_ADDR		-8

static inline int dei_chk_align(const struct dei_drv_img *i, const struct dei_align *a)
{
	return (i->bg_w % a->bg_w) || (i->bg_h % a->bg_h) || (i->x % a->x) ||
	       (i->y % a->y) || (i->w % a->w) || (i->h % a->h);
}

/* window inside the buffer, nothing empty, 13-bit fields */
static inline int dei_chk_bound(const struct dei_drv_img *i)
{
	return !i->bg_w || !i->bg_h || !i->w || !i->h ||
	       i->x + i->w > i->bg_w || i->y + i->h > i->bg_h || i->bg_w > 0x1fff ||
	       i->bg_h > 0x1fff;
}

static inline int dei_chk_cfg(const struct dei_drv_job_cfg *c)
{
	if (c->src.fmt >= DEI_DRV_SRC_MAX)
		return DEI_ERR_SRC_FMT;
	if (dei_chk_align(&c->src, &dei_src_align))
		return DEI_ERR_SRC_ALIGN;
	if (dei_chk_bound(&c->src))
		return DEI_ERR_SRC_BOUND;
	if (c->dst.fmt >= DEI_DRV_DST_MAX)
		return DEI_ERR_DST_FMT;
	if (dei_chk_align(&c->dst, &dei_dst_align[c->dst.fmt]))
		return DEI_ERR_DST_ALIGN;
	if (dei_chk_bound(&c->dst))
		return DEI_ERR_DST_BOUND;
	if (c->tmnr.en && c->ref_r.fmt >= DEI_DRV_REF_MAX)
		return DEI_ERR_REF_FMT;
	if (!c->src.addr[0] || (!c->ch_en[0] && !c->ch_en[1]) ||
	    (c->ch_en[0] && !c->dst.addr[0]) || (c->ch_en[1] && !c->dst.addr[1]))
		return DEI_ERR_ADDR;
	return 0;
}

/* ---- job -> registers (the vendor's roi, tmnr, gmm and dif steps) ---- */

static inline void dei_set_dma(struct dei_regs *r, unsigned int n, unsigned int addr)
{
	dei_reg_set(r, DEI_DMA_ADDR(n), addr);
	dei_reg_field(r, DEI_DMA_ADDR_HI(n), 0, 4, 0);	/* 32-bit physical addresses */
}

static inline void dei_set_glb(struct dei_regs *r, unsigned int bit, unsigned int on)
{
	dei_reg_field(r, DEI_GLB, bit, 1, !!on);
}

static inline void dei_set_win(struct dei_regs *r, unsigned int bg, const struct dei_drv_img *i)
{
	dei_reg_set(r, bg, dei_wh(i->bg_w, i->bg_h));
	dei_reg_set(r, bg + 4, dei_wh(i->w, i->h));
	dei_reg_set(r, bg + 8, dei_wh(i->x, i->y));
}

static inline void dei_prog_roi(struct dei_regs *r, const struct dei_drv_job_cfg *c)
{
	dei_reg_field(r, DEI_FMT, DEI_FMT_SRC_SHIFT, 2, c->src.fmt);
	dei_set_win(r, DEI_SRC_BG, &c->src);
	dei_set_dma(r, DEI_DMA_SRC_TOP, c->src.addr[0]);
	dei_set_dma(r, DEI_DMA_SRC_BOT, c->src.addr[1]);

	dei_reg_set(r, DEI_FMT, (r->v[DEI_FMT / 4] & ~DEI_FMT_DST_MASK) |
		    dei_dst_fmt_bits(c->dst.fmt));
	dei_set_win(r, DEI_DST_BG, &c->dst);
	dei_set_dma(r, DEI_DMA_DST_CH0, c->dst.addr[0]);
	dei_set_dma(r, DEI_DMA_DST_CH1, c->dst.addr[1]);
	dei_set_glb(r, DEI_GLB_CH0, c->ch_en[0]);
	dei_set_glb(r, DEI_GLB_CH1, c->ch_en[1]);
}

static inline void dei_prog_tmnr(struct dei_regs *r, const struct dei_drv_job_cfg *c)
{
	const struct dei_drv_tmnr *t = &c->tmnr;
	const unsigned short *m = t->motion_th;

	dei_set_glb(r, DEI_GLB_TMNR, t->en);
	if (!t->en)
		return;
	dei_set_win(r, DEI_REFR_BG, &c->ref_r);
	dei_set_win(r, DEI_REFW_BG, &c->ref_w);
	dei_reg_field(r, DEI_FMT, DEI_FMT_REF_SHIFT, 2, c->ref_r.fmt);

	dei_reg_set(r, DEI_TMNR_VAR, (r->v[DEI_TMNR_VAR / 4] & 0x20000000u) |
		    t->y_var | (t->cb_var << 8) | (t->cr_var << 16) | ((t->k & 0xf) << 24) |
		    ((t->td_gmm_motion_en & 1u) << 28) | ((t->auto_recover & 1u) << 30) |
		    ((t->rapid_recover & 1u) << 31));
	dei_reg_set(r, DEI_TMNR_TRADE, (r->v[DEI_TMNR_TRADE / 4] & 0x00ff0000u) |
		    t->trade_thres | (t->suppress_strength << 8) | ((unsigned int)t->nf << 24));
	dei_reg_set(r, DEI_TMNR_OFS, (r->v[DEI_TMNR_OFS / 4] & 0x60000000u) |
		    (t->var_offset & 0xf) | ((t->td_gmm_motion_th & 0xf) << 4) |
		    (t->motion_var << 8) | (t->fcs_th << 16) | ((t->fcs_weight & 0x1f) << 24) |
		    ((t->fcs_en & 1u) << 31));
	dei_reg_set(r, DEI_TMNR_MTH0, m[0] | ((unsigned int)m[1] << 16));
	dei_reg_set(r, DEI_TMNR_MTH1, (r->v[DEI_TMNR_MTH1 / 4] & 0xf000f000u) |
		    (m[2] & 0xfff) | ((m[3] & 0xfffu) << 16));
	dei_reg_set(r, DEI_TMNR_MTH2, (r->v[DEI_TMNR_MTH2 / 4] & 0xf000f000u) |
		    (m[4] & 0xfff) | ((m[5] & 0xfffu) << 16));
	dei_reg_set(r, DEI_TMNR_MTH3, (r->v[DEI_TMNR_MTH3 / 4] & 0xf000f000u) |
		    (m[6] & 0xfff) | ((m[7] & 0xfffu) << 16));
	dei_reg_set(r, DEI_TMNR_MTH4, (r->v[DEI_TMNR_MTH4 / 4] & 0x30000000u) |
		    (m[8] & 0xfff) | (t->dpr_motion_th << 16) | ((t->dpr_cnt_th & 0xf) << 24) |
		    ((t->dpr_mode & 1u) << 30) | ((t->dpr_en & 1u) << 31));
	dei_set_glb(r, DEI_GLB_TMNDI, t->tmndi_en);
	dei_set_glb(r, DEI_GLB_TMNR_LEARN, t->learn_en);
	dei_reg_field(r, DEI_FMT, 0, 1, t->rlt_w);
	dei_set_dma(r, DEI_DMA_REFR_TOP, c->ref_r.addr[0]);
	dei_set_dma(r, DEI_DMA_REFR_BOT, c->ref_r.addr[1]);
	dei_set_dma(r, DEI_DMA_REFW_TOP, c->ref_w.addr[0]);
	dei_set_dma(r, DEI_DMA_REFW_BOT, c->ref_w.addr[1]);
	dei_set_dma(r, DEI_DMA_VAR, t->var_addr);
	dei_set_dma(r, DEI_DMA_MOTION, t->motion_addr);
}

static inline void dei_prog_gmm(struct dei_regs *r, const struct dei_drv_job_cfg *c)
{
	const struct dei_drv_gmm *g = &c->gmm;

	dei_set_glb(r, DEI_GLB_GMM, g->en);
	if (!g->en)
		return;
	dei_set_glb(r, DEI_GLB_GMM_SC, g->scene_change_en);
	dei_reg_field(r, DEI_GMM_SC_TH, 0, 16, g->scene_change_th);
	dei_reg_set(r, DEI_GMM_ALPHA, (r->v[DEI_GMM_ALPHA / 4] & 0x80000000u) | g->alpha |
		    ((g->one_min_alpha & 0x7fffu) << 16));
	dei_reg_set(r, DEI_GMM_INIT, (r->v[DEI_GMM_INIT / 4] & 0xfffe0000u) | g->init_val |
		    ((g->tb & 0xf) << 8) | ((g->sigma & 0x1f) << 12));
	dei_reg_set(r, DEI_GMM_ACC, (g->alpha_accuracy & 0x0fffffffu) | ((unsigned int)g->tg << 28));
	dei_reg_field(r, DEI_GMM_PRUNE, 0, 18, (unsigned int)g->prune);
	dei_reg_set(r, DEI_GMM_SC_W0, g->sc_w[0]);
	dei_reg_set(r, DEI_GMM_SC_W1, g->sc_w[1]);
	dei_reg_set(r, DEI_GMM_PRE_SC_W0, g->pre_sc_w[0]);
	dei_reg_set(r, DEI_GMM_PRE_SC_W1, g->pre_sc_w[1]);
	dei_reg_set(r, DEI_PMMB_SC_W0, g->pmmb_sc_w[0]);
	dei_reg_set(r, DEI_PMMB_SC_W1, g->pmmb_sc_w[1]);
	dei_set_dma(r, DEI_DMA_GMM, g->buf_addr);
}

static inline void dei_prog_di(struct dei_regs *r, const struct dei_drv_job_cfg *c)
{
	const struct dei_drv_di *d = &c->di;

	dei_reg_field(r, DEI_DI_COLORKEY, 0, 8, d->colorkey_en);	/* as the vendor */
	dei_reg_set(r, DEI_DI_EN, (r->v[DEI_DI_EN / 4] & 0xfffcfc00u) |
		    (d->top_motion_en & 1u) | ((d->bot_motion_en & 1u) << 1) |
		    ((d->auto_th_en & 1u) << 2) | ((d->strong_md_en & 1u) << 3) |
		    ((d->mmb_en & 1u) << 4) | ((d->smb_en & 1u) << 5) | ((d->emb_en & 1u) << 6) |
		    ((d->lmb_en & 1u) << 7) | ((d->corner_detect_en & 1u) << 8) |
		    ((d->gmm_motion_en & 1u) << 9) | ((d->all_motion & 1u) << 16) |
		    ((d->all_static & 1u) << 17));
	dei_reg_set(r, DEI_DI_TH0, (r->v[DEI_DI_TH0 / 4] & 0xff000000u) | d->strong_edge |
		    (d->strong_md_th << 8) | (d->md_th << 16));
	dei_reg_set(r, DEI_DI_TH1, (r->v[DEI_DI_TH1 / 4] & 0xffff00f0u) | (d->line_admit & 0xf) |
		    (d->lmb_th << 8));
	dei_reg_set(r, DEI_DI_TH2, (r->v[DEI_DI_TH2 / 4] & 0xff000000u) | d->mmb_th |
		    (d->smb_th << 8) | (d->emb_th << 16));
	dei_reg_field(r, DEI_DI_ELA, 0, 16, d->ela_h_th | (d->ela_l_th << 8));
	dei_reg_set(r, DEI_DI_SC, (r->v[DEI_DI_SC / 4] & 0xfff8u) | (d->osg_top_en & 1u) |
		    ((d->osg_bot_en & 1u) << 1) | ((d->mmb_scene_change_en & 1u) << 2) |
		    ((unsigned int)d->mmb_scene_change_th << 16));
	dei_reg_set(r, DEI_DI_OSG0, (r->v[DEI_DI_OSG0 / 4] & 0xf0000000u) | d->osg_ct |
		    (d->osg_nw << 8) | (d->osg_cs << 16));
	dei_reg_set(r, DEI_DI_OSG1, (r->v[DEI_DI_OSG1 / 4] & 0xff000000u) | d->osg_edge |
		    (d->osg_a << 8) | (d->osg_logo_th << 16));
	dei_reg_set(r, DEI_DI_OSG2, (r->v[DEI_DI_OSG2 / 4] & 0xfffff0f0u) | (d->osg_nl & 0xf) |
		    ((d->osg_nh & 0xfu) << 8));
	dei_reg_set(r, DEI_DI_FCS, (r->v[DEI_DI_FCS / 4] & 0xff0000f8u) |
		    (d->fcs_ymotion_en & 1u) | ((d->fcs_cmp_rej_en & 1u) << 1) |
		    ((d->fcs_polar_judge_en & 1u) << 2) | (d->fcs_cmp_rej_th << 8) |
		    (d->fcs_rej_en << 16));
	dei_set_glb(r, DEI_GLB_SPDI, d->spdi_en);
	dei_set_glb(r, DEI_GLB_FCS, d->fcs_en);
	dei_set_glb(r, DEI_GLB_COLORKEY, d->colorkey_en);
	dei_set_glb(r, DEI_GLB_PMMB, d->pmmb_en);
	dei_set_dma(r, DEI_DMA_PMMB, d->pmmb_addr);
	dei_reg_set(r, DEI_BOUNDARY, (d->boundary[0] & 3) | ((d->boundary[1] & 3) << 2) |
		    ((d->boundary[2] & 3) << 4) | ((d->boundary[3] & 3u) << 6));
}

/*
 * Check a job and fill a cleared shadow with its registers. Like the
 * vendor, registers of a function that is off are not written at all.
 */
static inline int dei_prog_job(struct dei_regs *r, const struct dei_drv_job_cfg *c)
{
	int ret = dei_chk_cfg(c);

	memset(r, 0, sizeof(*r));
	if (ret)
		return ret;
	dei_prog_roi(r, c);
	dei_prog_tmnr(r, c);
	dei_prog_gmm(r, c);
	dei_prog_di(r, c);
	return 0;
}

/*
 * The job's register writes as link-list commands, in register order,
 * leaving room for the closing next/end command. Returns the count, or -1
 * if cap is too small.
 */
static inline int dei_ll_emit(const struct dei_regs *r, unsigned long long *cmd, int cap)
{
	int i, n = 0;

	for (i = 0; i < DEI_REG_NUM; i++) {
		if (!r->dirty[i])
			continue;
		if (n + 1 >= cap)
			return -1;
		cmd[n++] = dei_ll_write(i * 4, r->v[i]);
	}
	return n;
}

/* the vendor's load estimate of a head: sum of window w*h >> 10 */
static inline unsigned int dei_job_bscore(const struct dei_drv_job_cfg *c)
{
	return ((unsigned int)c->src.w * c->src.h) >> 10;
}

#endif /* KDRV_DEI_ENG_LOGIC_H */
