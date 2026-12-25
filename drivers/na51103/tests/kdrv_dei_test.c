// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_kdrv_dei: parameter checks, job -> register
 * programming (expected values worked out from the vendor's
 * dei_eng_set_*_buf_reg field layouts, docs/dei.md) and the link-list
 * command encoding (the qemu-bench nvt-engine decoder's view of it).
 */
#include "host.h"
#include "../kdrv_dei/dei_eng_logic.h"

#define R(off)		(r.v[(off) / 4])
#define DIRTY(off)	(r.dirty[(off) / 4])

static struct dei_regs r;

/*
 * a 720x480 interleaved frame (two 240-line fields) into a 720x480 YUV420
 * frame: source heights are the frame's, as the engine reads them
 */
static void base_cfg(struct dei_drv_job_cfg *c)
{
	memset(c, 0, sizeof(*c));
	c->src.fmt = DEI_DRV_SRC_YUV422_INTER;
	c->src.addr[0] = 0x09600000;
	c->src.addr[1] = 0x09600000 + 720 * 2;
	c->src.bg_w = 720;
	c->src.bg_h = 480;
	c->src.w = 720;
	c->src.h = 480;
	c->dst.fmt = DEI_DRV_DST_YUV420;
	c->dst.addr[0] = 0x09700000;
	c->dst.bg_w = 720;
	c->dst.bg_h = 480;
	c->dst.w = 720;
	c->dst.h = 480;
	c->ch_en[0] = 1;
	c->di.spdi_en = 1;
}

static void test_checks(void)
{
	struct dei_drv_job_cfg c;

	base_cfg(&c);
	CHECK_EQ(dei_chk_cfg(&c), 0);
	c.src.fmt = 2;
	CHECK_EQ(dei_chk_cfg(&c), DEI_ERR_SRC_FMT);
	base_cfg(&c);
	c.src.x = 2;		/* x must be a multiple of 4 */
	CHECK_EQ(dei_chk_cfg(&c), DEI_ERR_SRC_ALIGN);
	base_cfg(&c);
	c.src.x = 16;		/* window past the buffer */
	CHECK_EQ(dei_chk_cfg(&c), DEI_ERR_SRC_BOUND);
	base_cfg(&c);
	c.dst.fmt = DEI_DRV_DST_YUV420_SCE;	/* bg_w 720 is not 32-aligned */
	CHECK_EQ(dei_chk_cfg(&c), DEI_ERR_DST_ALIGN);
	base_cfg(&c);
	c.dst.fmt = 4;
	CHECK_EQ(dei_chk_cfg(&c), DEI_ERR_DST_FMT);
	base_cfg(&c);
	c.dst.h = 0;
	CHECK_EQ(dei_chk_cfg(&c), DEI_ERR_DST_BOUND);
	base_cfg(&c);
	c.dst.addr[0] = 0;
	CHECK_EQ(dei_chk_cfg(&c), DEI_ERR_ADDR);
	base_cfg(&c);
	c.ch_en[0] = 0;
	CHECK_EQ(dei_chk_cfg(&c), DEI_ERR_ADDR);
	base_cfg(&c);
	CHECK_EQ(dei_prog_job(&r, &c), 0);
	c.src.bg_w = 0;
	CHECK(dei_prog_job(&r, &c) < 0);
	CHECK_EQ(DIRTY(DEI_GLB), 0);	/* nothing programmed for a refused job */
}

static void test_roi(void)
{
	struct dei_drv_job_cfg c;
	int i, n = 0;

	base_cfg(&c);
	c.src.x = 4;
	c.src.y = 2;
	c.src.w = 704;
	c.src.h = 448;
	CHECK_EQ(dei_prog_job(&r, &c), 0);
	CHECK_EQ(R(DEI_SRC_BG), 720 | (480 << 16));	/* the frame, not a field */
	CHECK_EQ(R(DEI_SRC_WIN), 704 | (448 << 16));
	CHECK_EQ(R(DEI_SRC_XY), 4 | (2 << 16));
	CHECK_EQ(R(DEI_DST_BG), 720 | (480 << 16));
	CHECK_EQ(R(DEI_DST_WIN), 720 | (480 << 16));
	CHECK_EQ(R(DEI_DST_XY), 0);
	CHECK_EQ(R(DEI_DMA_ADDR(DEI_DMA_SRC_TOP)), 0x09600000);
	CHECK_EQ(R(DEI_DMA_ADDR(DEI_DMA_SRC_BOT)), 0x09600000 + 1440);
	CHECK_EQ(R(DEI_DMA_ADDR(DEI_DMA_DST_CH0)), 0x09700000);
	CHECK(DIRTY(DEI_DMA_ADDR_HI(DEI_DMA_DST_CH0)));
	CHECK_EQ(R(DEI_DMA_ADDR_HI(DEI_DMA_DST_CH0)), 0);
	/* 0x150 + 4 * 10 = 0x178, its bits 35:32 at 0x1F8 */
	CHECK_EQ(DEI_DMA_ADDR(DEI_DMA_DST_CH0), 0x178);
	CHECK_EQ(DEI_DMA_ADDR_HI(DEI_DMA_DST_CH0), 0x1F8);
	CHECK_EQ(DEI_LL_ADDR, 0x180);
	CHECK_EQ(DEI_LL_ADDR_HI, 0x200);
	/* src interlaced (1 << 2), dst 4:2:0 (bit 8), ch0 + spdi */
	CHECK_EQ(R(DEI_FMT), 0x104);
	CHECK_EQ(R(DEI_GLB), (1 << DEI_GLB_SPDI) | (1 << DEI_GLB_CH0));
	/* TMNR and GMM off: their registers stay out of the list */
	CHECK_EQ(DIRTY(DEI_TMNR_VAR), 0);
	CHECK_EQ(DIRTY(DEI_GMM_ALPHA), 0);
	CHECK_EQ(DIRTY(DEI_REFR_BG), 0);
	CHECK_EQ(DIRTY(DEI_LL_ADDR), 0);
	for (i = 0; i < DEI_REG_NUM; i++)
		n += r.dirty[i];
	CHECK(n > 20 && n < DEI_LL_BLK_CMDS - 1);

	/* destination formats: bit 1 compressed, bit 8 4:2:0 */
	CHECK_EQ(dei_dst_fmt_bits(DEI_DRV_DST_YUV422), 0);
	CHECK_EQ(dei_dst_fmt_bits(DEI_DRV_DST_YUV422_SCE), 0x002);
	CHECK_EQ(dei_dst_fmt_bits(DEI_DRV_DST_YUV420), 0x100);
	CHECK_EQ(dei_dst_fmt_bits(DEI_DRV_DST_YUV420_SCE), 0x102);
	c.dst.fmt = DEI_DRV_DST_YUV422_SCE;
	c.dst.bg_w = 736;
	c.dst.w = 704;
	c.ch_en[1] = 1;
	c.dst.addr[1] = 0x09800000;
	CHECK_EQ(dei_prog_job(&r, &c), 0);
	CHECK_EQ(R(DEI_FMT), 0x006);
	CHECK_EQ(R(DEI_GLB), (1 << DEI_GLB_SPDI) | (1 << DEI_GLB_CH0) | (1 << DEI_GLB_CH1));
	CHECK_EQ(R(DEI_DMA_ADDR(DEI_DMA_DST_CH1)), 0x09800000);
}

static void test_tmnr_gmm(void)
{
	struct dei_drv_job_cfg c;
	struct dei_drv_tmnr *t = &c.tmnr;
	int i;

	base_cfg(&c);
	t->en = 1;
	t->tmndi_en = 1;
	t->learn_en = 1;
	t->rlt_w = 1;
	c.ref_r = c.src;
	c.ref_r.addr[0] = 0x09400000;
	c.ref_r.addr[1] = 0x09400000 + 1440;
	c.ref_w = c.src;
	c.ref_w.addr[0] = 0x09200000;
	t->var_addr = 0x0a000000;
	t->motion_addr = 0x0a001000;
	t->y_var = 20;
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
	t->fcs_th = 16;
	t->fcs_weight = 8;
	for (i = 0; i < 9; i++)
		t->motion_th[i] = 0x100 + i;
	t->dpr_motion_th = 64;
	t->dpr_cnt_th = 1;
	t->dpr_en = 1;
	c.gmm.en = 1;
	c.gmm.scene_change_en = 1;
	c.gmm.buf_addr = 0x0b000000;
	c.gmm.alpha = 32;
	c.gmm.one_min_alpha = 32736;
	c.gmm.init_val = 7;
	c.gmm.tb = 9;
	c.gmm.sigma = 11;
	c.gmm.tg = 9;
	c.gmm.alpha_accuracy = 32 * 0x1fff;
	c.gmm.prune = -8207;
	CHECK_EQ(dei_prog_job(&r, &c), 0);

	CHECK_EQ(R(DEI_GLB), (1 << DEI_GLB_TMNR) | (1 << DEI_GLB_SPDI) | (1 << DEI_GLB_TMNDI) |
		 (1 << DEI_GLB_CH0) | (1 << DEI_GLB_TMNR_LEARN) | (1 << DEI_GLB_GMM) |
		 (1 << DEI_GLB_GMM_SC));
	CHECK_EQ(R(DEI_FMT), 0x104 | DEI_FMT_RLT_W | (1 << DEI_FMT_REF_SHIFT));
	CHECK_EQ(R(DEI_TMNR_VAR), 20 | (12 << 8) | (12 << 16) | (3 << 24) | (1u << 30) | (1u << 31));
	CHECK_EQ(R(DEI_TMNR_TRADE), 64 | (24 << 8) | (5 << 24));
	CHECK_EQ(R(DEI_TMNR_OFS), 2 | (8 << 4) | (8 << 8) | (16 << 16) | (8 << 24));
	CHECK_EQ(R(DEI_TMNR_MTH0), 0x100 | (0x101 << 16));
	CHECK_EQ(R(DEI_TMNR_MTH1), 0x102 | (0x103 << 16));
	CHECK_EQ(R(DEI_TMNR_MTH2), 0x104 | (0x105 << 16));
	CHECK_EQ(R(DEI_TMNR_MTH3), 0x106 | (0x107 << 16));
	CHECK_EQ(R(DEI_TMNR_MTH4), 0x108 | (64 << 16) | (1 << 24) | (1u << 31));
	CHECK_EQ(R(DEI_REFR_BG), 720 | (480 << 16));
	CHECK_EQ(R(DEI_REFW_WIN), 720 | (480 << 16));
	CHECK_EQ(R(DEI_DMA_ADDR(DEI_DMA_REFR_TOP)), 0x09400000);
	CHECK_EQ(R(DEI_DMA_ADDR(DEI_DMA_REFR_BOT)), 0x09400000 + 1440);
	CHECK_EQ(R(DEI_DMA_ADDR(DEI_DMA_REFW_TOP)), 0x09200000);
	CHECK_EQ(R(DEI_DMA_ADDR(DEI_DMA_VAR)), 0x0a000000);
	CHECK_EQ(R(DEI_DMA_ADDR(DEI_DMA_MOTION)), 0x0a001000);

	CHECK_EQ(R(DEI_GMM_ALPHA), 32 | (32736 << 16));
	CHECK_EQ(R(DEI_GMM_INIT), 7 | (9 << 8) | (11 << 12));
	CHECK_EQ(R(DEI_GMM_ACC), (32 * 0x1fff) | (9u << 28));
	CHECK_EQ(R(DEI_GMM_PRUNE), (unsigned int)-8207 & 0x3ffff);
	CHECK_EQ(R(DEI_DMA_ADDR(DEI_DMA_GMM)), 0x0b000000);
}

static void test_di(void)
{
	struct dei_drv_job_cfg c;
	struct dei_drv_di *d = &c.di;

	base_cfg(&c);
	d->top_motion_en = d->bot_motion_en = d->auto_th_en = d->strong_md_en = 1;
	d->mmb_en = d->smb_en = d->emb_en = d->lmb_en = 1;
	d->corner_detect_en = d->gmm_motion_en = 1;
	d->strong_edge = 40;
	d->strong_md_th = 40;
	d->md_th = 10;
	d->line_admit = 4;
	d->lmb_th = 6;
	d->mmb_th = 16;
	d->smb_th = 4;
	d->emb_th = 8;
	d->ela_h_th = 60;
	d->ela_l_th = 20;
	d->mmb_scene_change_en = 1;
	d->mmb_scene_change_th = 1080;
	d->pmmb_en = 1;
	d->pmmb_addr = 0x0c000000;
	d->boundary[0] = 1;
	d->boundary[3] = 3;
	CHECK_EQ(dei_prog_job(&r, &c), 0);
	CHECK_EQ(R(DEI_DI_EN), 0x3ff);
	CHECK_EQ(R(DEI_DI_TH0), 40 | (40 << 8) | (10 << 16));
	CHECK_EQ(R(DEI_DI_TH1), 4 | (6 << 8));
	CHECK_EQ(R(DEI_DI_TH2), 16 | (4 << 8) | (8 << 16));
	CHECK_EQ(R(DEI_DI_ELA), 60 | (20 << 8));
	CHECK_EQ(R(DEI_DI_SC), 4 | (1080u << 16));
	CHECK_EQ(R(DEI_BOUNDARY), 1 | (3 << 6));
	CHECK_EQ(R(DEI_DMA_ADDR(DEI_DMA_PMMB)), 0x0c000000);
	CHECK(R(DEI_GLB) & (1 << DEI_GLB_PMMB));
	d->all_motion = 1;
	d->all_static = 1;
	CHECK_EQ(dei_prog_job(&r, &c), 0);
	CHECK_EQ(R(DEI_DI_EN), 0x303ff);
}

/* decode a list the way qemu-bench's nvt-engine does */
static void test_ll(void)
{
	struct dei_drv_job_cfg c;
	unsigned long long cmd[DEI_LL_BLK_CMDS];
	unsigned int hi, lo, regs2[DEI_REG_NUM];
	int n, i;

	CHECK_EQ(dei_ll_write(0x178, 0x09700000), 0x8000F17809700000ull);
	CHECK_EQ(dei_ll_end(0), 0);
	/* next: hi[15:0] = addr[39:24], lo[31:8] = addr[23:0], lo[3:0] id */
	CHECK_EQ(dei_ll_next(0x9612345678ull, 1), 0x2000961234567801ull);
	hi = (unsigned int)(dei_ll_next(0x0a5b0650, 0) >> 32);
	lo = (unsigned int)dei_ll_next(0x0a5b0650, 0);
	CHECK_EQ(((unsigned long long)(hi & 0xffff) << 24) | (lo >> 8), 0x0a5b0650);
	CHECK_EQ(hi >> 28, DEI_LL_CMD_NEXT);

	CHECK_EQ(dei_ctrl_fire(0x3f00ff00, 1), 0xbf00ff00);
	CHECK_EQ(dei_ctrl_fire(0xc0000001, 0), 0x40000001);
	CHECK_EQ(dei_ctrl_fire(0x40000000, 1), 0x80000000);

	base_cfg(&c);
	CHECK_EQ(dei_prog_job(&r, &c), 0);
	n = dei_ll_emit(&r, cmd, DEI_LL_BLK_CMDS);
	CHECK(n > 0);
	cmd[n] = dei_ll_end(0);
	memset(regs2, 0, sizeof(regs2));
	for (i = 0; i <= n; i++) {
		hi = (unsigned int)(cmd[i] >> 32);
		lo = (unsigned int)cmd[i];
		if (hi >> 28 == DEI_LL_CMD_END)
			break;
		CHECK_EQ(hi >> 28, DEI_LL_CMD_WRITE);
		CHECK_EQ(hi & 0xf000, 0xf000);
		CHECK((hi & 0xffc) < DEI_REG_SIZE);
		CHECK((hi & 0xffc) != DEI_CTRL && (hi & 0xffc) != DEI_STATUS);
		regs2[(hi & 0xffc) / 4] = lo;
	}
	CHECK_EQ(i, n);
	for (i = 0; i < DEI_REG_NUM; i++)
		if (r.dirty[i])
			CHECK_EQ(regs2[i], r.v[i]);
	/* a block too small fails cleanly */
	CHECK_EQ(dei_ll_emit(&r, cmd, 4), -1);
	/* the biggest job still fits a block with its closing command */
	memset(&r, 0, sizeof(r));
	for (i = 0; i < DEI_REG_NUM; i++)
		r.dirty[i] = 1;
	CHECK_EQ(dei_ll_emit(&r, cmd, DEI_LL_BLK_CMDS), DEI_REG_NUM);
	CHECK_EQ(DEI_LL_BLK_SIZE, 0x650);
}

static void test_bscore(void)
{
	struct dei_drv_job_cfg c;

	base_cfg(&c);
	CHECK_EQ(dei_job_bscore(&c), 720 * 480 >> 10);
}

int main(void)
{
	test_checks();
	test_roi();
	test_tmnr_gmm();
	test_di();
	test_ll();
	test_bscore();
	TEST_DONE();
}
