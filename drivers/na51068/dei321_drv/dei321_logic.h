/* SPDX-License-Identifier: GPL-2.0 */
/*
 * DEI321 register map and link-list encoding (host-buildable, tested by
 * tests/dei321_test.c). Register fields as the vendor's dei321_drv.ko
 * programs them (its *_reg_def tables and the job writers; see
 * docs/dei321.md): every register of a block that has a field is written,
 * all byte enables, in block order ctl, GMM, TMNR, DI, ROI, DMA, boundary;
 * then the "next" or "end" command.
 */
#ifndef DEI321_LOGIC_H
#define DEI321_LOGIC_H

#ifdef HOST_TEST
#include <stddef.h>
#else
#include <linux/stddef.h>
#include <linux/types.h>
#endif
#include <kdrv_videoprocess/dei321_drv.h>

#define DEI321_GLOBAL		0x000	/* [31] fire the list at 0x180, [4] / [0] see the ISR */
#define DEI321_STATUS		0x01c	/* [0] frame done, [2] list done, [1] [3] errors */
#define DEI321_LLADDR		0x180
#define DEI321_IP_VERSION	0x0e4
#define DEI321_IP_INFO		0x0e8

#define DEI321_GLOBAL_LLFIRE	0x80000000u
#define DEI321_STS_DONE		0x5u
#define DEI321_STS_ERR		0xau

#define DEI321_CMD_WRITE(reg)	(0x8000f000u | (reg))	/* type 4, byte enables 0xf */
#define DEI321_CMD_NEXT(pa)	(0x20000000u | ((u32)(pa) >> 24))	/* type 1: run, go on */
#define DEI321_CMD_NEXT_LO(pa)	((u32)(pa) << 8)	/* job id 0 */
#define DEI321_CMD_END_LO	1u			/* type 0, job id 1 */

/* most commands one job takes: 57 writes and the next/end */
#define DEI321_JOB_CMDS		58

struct dei321_field {
	u16 reg;
	u8 shift, bits;
	u16 off;		/* in struct dei321_config_s */
	u8 size;		/* 1, 2 or 4 bytes */
};

#define DEI321_F(r, s, b, m) { (r), (s), (b), offsetof(struct dei321_config_s, m), \
			       sizeof(((struct dei321_config_s *)0)->m) }

static const struct dei321_field dei321_ctl_fields[] = {
	DEI321_F(0x004, 0, 1, glb_ctl.tmnr_en),
	DEI321_F(0x004, 1, 1, glb_ctl.spdi_en),
	DEI321_F(0x004, 2, 1, glb_ctl.tmndi_en),
	DEI321_F(0x004, 3, 1, glb_ctl.ch0_en),
	DEI321_F(0x004, 4, 1, glb_ctl.ch1_en),
	DEI321_F(0x004, 5, 1, glb_ctl.tmnr_learn_en),
	DEI321_F(0x004, 6, 1, glb_ctl.gmm_en),
	DEI321_F(0x004, 7, 1, glb_ctl.gmm_scene_change_en),
	DEI321_F(0x004, 8, 1, glb_ctl.pmmb_en),
	DEI321_F(0x004, 9, 1, glb_ctl.color_key_en),
	DEI321_F(0x004, 10, 1, glb_ctl.fcs_en),
	DEI321_F(0x008, 0, 1, glb_ctl.tmnr_rlt_w),
	DEI321_F(0x008, 1, 1, glb_ctl.dst_yc_compression_en),
	DEI321_F(0x008, 2, 2, glb_ctl.src_format),
	DEI321_F(0x008, 4, 2, glb_ctl.ref_format),
	DEI321_F(0x008, 6, 2, glb_ctl.des_format),
	DEI321_F(0x008, 8, 1, glb_ctl.des_yuv420),
};

static const struct dei321_field dei321_gmm_fields[] = {
	DEI321_F(0x030, 0, 16, gmm_param.gmm_scene_change_th),
	DEI321_F(0x034, 0, 32, gmm_param.gmm_scene_change_w0),
	DEI321_F(0x038, 0, 32, gmm_param.gmm_scene_change_w1),
	DEI321_F(0x03c, 0, 32, gmm_param.pre_gmm_scene_change_w0),
	DEI321_F(0x040, 0, 32, gmm_param.pre_gmm_scene_change_w1),
	DEI321_F(0x044, 0, 32, gmm_param.pmmb_scene_change_w0),
	DEI321_F(0x048, 0, 32, gmm_param.pmmb_scene_change_w1),
	DEI321_F(0x04c, 0, 16, gmm_param.gmm_alpha),
	DEI321_F(0x04c, 16, 15, gmm_param.gmm_one_min_alpha),
	DEI321_F(0x050, 0, 8, gmm_param.gmm_init_val),
	DEI321_F(0x050, 8, 4, gmm_param.gmm_tb),
	DEI321_F(0x050, 12, 5, gmm_param.gmm_sigma),
	DEI321_F(0x054, 0, 28, gmm_param.gmm_alpha_accuracy),
	DEI321_F(0x054, 28, 4, gmm_param.gmm_tg),
	DEI321_F(0x058, 0, 18, gmm_param.gmm_prune),
};

static const struct dei321_field dei321_tmnr_fields[] = {
	DEI321_F(0x070, 0, 8, tmnr_param.y_var),
	DEI321_F(0x070, 8, 8, tmnr_param.cb_var),
	DEI321_F(0x070, 16, 8, tmnr_param.cr_var),
	DEI321_F(0x070, 24, 4, tmnr_param.k),
	DEI321_F(0x070, 28, 1, tmnr_param.td_gmm_motion_en),
	DEI321_F(0x070, 30, 1, tmnr_param.auto_recover),
	DEI321_F(0x070, 31, 1, tmnr_param.rapid_recover),
	DEI321_F(0x074, 0, 8, tmnr_param.trade_thres),
	DEI321_F(0x074, 8, 8, tmnr_param.suppress_strength),
	DEI321_F(0x074, 24, 8, tmnr_param.nf),
	DEI321_F(0x078, 0, 4, tmnr_param.var_offset),
	DEI321_F(0x078, 4, 4, tmnr_param.td_gmm_motion_th),
	DEI321_F(0x078, 8, 8, tmnr_param.motion_var),
	DEI321_F(0x078, 16, 8, tmnr_param.tmnr_fcs_th),
	DEI321_F(0x078, 24, 5, tmnr_param.tmnr_fcs_weight),
	DEI321_F(0x078, 31, 1, tmnr_param.tmnr_fcs_en),
	DEI321_F(0x07c, 0, 16, tmnr_param.motion_top_lft_th),
	DEI321_F(0x07c, 16, 16, tmnr_param.motion_top_nrm_th),
	DEI321_F(0x080, 0, 12, tmnr_param.motion_top_rgt_th),
	DEI321_F(0x080, 16, 12, tmnr_param.motion_nrm_lft_th),
	DEI321_F(0x084, 0, 12, tmnr_param.motion_nrm_nrm_th),
	DEI321_F(0x084, 16, 12, tmnr_param.motion_nrm_rgt_th),
	DEI321_F(0x088, 0, 12, tmnr_param.motion_bot_lft_th),
	DEI321_F(0x088, 16, 12, tmnr_param.motion_bot_nrm_th),
	DEI321_F(0x08c, 0, 12, tmnr_param.motion_bot_rgt_th),
	DEI321_F(0x08c, 16, 8, tmnr_param.dpr_motion_th),
	DEI321_F(0x08c, 24, 4, tmnr_param.dpr_cnt_th),
	DEI321_F(0x08c, 30, 1, tmnr_param.dpr_mode),
	DEI321_F(0x08c, 31, 1, tmnr_param.dpr_en),
};

/*
 * 0x0c8: the vendor's table puts all five FCS fields at [11:8] (a copy and
 * paste slip: they are OR'ed together); the layout here is NA51103's DEI,
 * the same register file (its docs/dei.md). kflow_di never sets them, so
 * the stock stack writes 0 either way.
 */
static const struct dei321_field dei321_di_fields[] = {
	DEI321_F(0x0a0, 0, 8, di_param.colorkey_y_pat),
	DEI321_F(0x0a4, 0, 1, di_param.top_motion_en),
	DEI321_F(0x0a4, 1, 1, di_param.bot_motion_en),
	DEI321_F(0x0a4, 2, 1, di_param.auto_th_en),
	DEI321_F(0x0a4, 3, 1, di_param.strong_md_en),
	DEI321_F(0x0a4, 4, 1, di_param.mmb_en),
	DEI321_F(0x0a4, 5, 1, di_param.smb_en),
	DEI321_F(0x0a4, 6, 1, di_param.emb_en),
	DEI321_F(0x0a4, 7, 1, di_param.lmb_en),
	DEI321_F(0x0a4, 8, 1, di_param.corner_detect_en),
	DEI321_F(0x0a4, 9, 1, di_param.di_gmm_motion_en),
	DEI321_F(0x0a4, 16, 1, di_param.all_motion),
	DEI321_F(0x0a4, 17, 1, di_param.all_static),
	DEI321_F(0x0a8, 0, 8, di_param.strong_edge),
	DEI321_F(0x0a8, 8, 8, di_param.strong_md_th),
	DEI321_F(0x0a8, 16, 8, di_param.md_th),
	DEI321_F(0x0ac, 0, 4, di_param.line_admit),
	DEI321_F(0x0ac, 8, 8, di_param.lmb_th),
	DEI321_F(0x0b0, 0, 8, di_param.mmb_th),
	DEI321_F(0x0b0, 8, 8, di_param.smb_th),
	DEI321_F(0x0b0, 16, 8, di_param.emb_th),
	DEI321_F(0x0b4, 0, 8, di_param.ela_h_th),
	DEI321_F(0x0b4, 8, 8, di_param.ela_l_th),
	DEI321_F(0x0b8, 0, 1, di_param.osg_top_en),
	DEI321_F(0x0b8, 1, 1, di_param.osg_bot_en),
	DEI321_F(0x0b8, 2, 1, di_param.mmb_scene_change_en),
	DEI321_F(0x0b8, 16, 16, di_param.mmb_scene_change_th),
	DEI321_F(0x0bc, 0, 8, di_param.osg_ct),
	DEI321_F(0x0bc, 8, 8, di_param.osg_nw),
	DEI321_F(0x0bc, 16, 12, di_param.osg_cs),
	DEI321_F(0x0c0, 0, 8, di_param.osg_edge),
	DEI321_F(0x0c0, 8, 8, di_param.osg_a),
	DEI321_F(0x0c0, 16, 8, di_param.osg_logo_th),
	DEI321_F(0x0c4, 0, 4, di_param.osg_nl),
	DEI321_F(0x0c4, 8, 4, di_param.osg_nh),
	DEI321_F(0x0c8, 0, 1, di_param.fcs_ymotion_en),
	DEI321_F(0x0c8, 1, 1, di_param.fcs_cmp_rej_en),
	DEI321_F(0x0c8, 2, 1, di_param.fcs_polar_judge_en),
	DEI321_F(0x0c8, 8, 8, di_param.fcs_cmp_rej_th),
	DEI321_F(0x0c8, 16, 8, di_param.fcs_rej_en),
};

static const struct dei321_field dei321_roi_fields[] = {
	DEI321_F(0x110, 0, 13, roi_param.src_width),
	DEI321_F(0x110, 16, 13, roi_param.src_height),
	DEI321_F(0x114, 0, 13, roi_param.src_in_width),
	DEI321_F(0x114, 16, 13, roi_param.src_in_height),
	DEI321_F(0x118, 0, 13, roi_param.src_in_stx),
	DEI321_F(0x118, 16, 13, roi_param.src_in_sty),
	DEI321_F(0x11c, 0, 13, roi_param.refr_width),
	DEI321_F(0x11c, 16, 13, roi_param.refr_height),
	DEI321_F(0x120, 0, 13, roi_param.refr_in_width),
	DEI321_F(0x120, 16, 13, roi_param.refr_in_height),
	DEI321_F(0x124, 0, 13, roi_param.refr_in_stx),
	DEI321_F(0x124, 16, 13, roi_param.refr_in_sty),
	DEI321_F(0x128, 0, 13, roi_param.refw_width),
	DEI321_F(0x128, 16, 13, roi_param.refw_height),
	DEI321_F(0x12c, 0, 13, roi_param.refw_in_width),
	DEI321_F(0x12c, 16, 13, roi_param.refw_in_height),
	DEI321_F(0x130, 0, 13, roi_param.refw_in_stx),
	DEI321_F(0x130, 16, 13, roi_param.refw_in_sty),
	DEI321_F(0x134, 0, 13, roi_param.des_width),
	DEI321_F(0x134, 16, 13, roi_param.des_height),
	DEI321_F(0x138, 0, 13, roi_param.out_width),
	DEI321_F(0x138, 16, 13, roi_param.out_height),
	DEI321_F(0x13c, 0, 13, roi_param.out_stx),
	DEI321_F(0x13c, 16, 13, roi_param.out_sty),
};

static const struct dei321_field dei321_dma_fields[] = {
	DEI321_F(0x150, 0, 32, dma_param.top_src_addr),
	DEI321_F(0x154, 0, 32, dma_param.bot_src_addr),
	DEI321_F(0x158, 0, 32, dma_param.top_ref_r_addr),
	DEI321_F(0x15c, 0, 32, dma_param.bot_ref_r_addr),
	DEI321_F(0x160, 0, 32, dma_param.top_ref_w_addr),
	DEI321_F(0x164, 0, 32, dma_param.bot_ref_w_addr),
	DEI321_F(0x168, 0, 32, dma_param.var_addr),
	DEI321_F(0x16c, 0, 32, dma_param.motion_addr),
	DEI321_F(0x170, 0, 32, dma_param.pmmb_addr),
	DEI321_F(0x174, 0, 32, dma_param.gmm_addr),
	DEI321_F(0x178, 0, 32, dma_param.des_ch0_res0_dp0_addr),
	DEI321_F(0x17c, 0, 32, dma_param.des_ch1_res0_dp0_addr),
};

static const struct dei321_field dei321_boundary_fields[] = {
	DEI321_F(0x190, 0, 2, boundary_param.ch0_row1_status_ctrl),
	DEI321_F(0x190, 2, 2, boundary_param.ch1_row1_status_ctrl),
	DEI321_F(0x190, 4, 2, boundary_param.ch0_last_status_ctrl),
	DEI321_F(0x190, 6, 2, boundary_param.ch1_last_status_ctrl),
};

#undef DEI321_F

static const struct {
	const struct dei321_field *f;
	unsigned int n;
} dei321_blocks[] = {
#define DEI321_B(t) { t, sizeof(t) / sizeof(t[0]) }
	DEI321_B(dei321_ctl_fields),
	DEI321_B(dei321_gmm_fields),
	DEI321_B(dei321_tmnr_fields),
	DEI321_B(dei321_di_fields),
	DEI321_B(dei321_roi_fields),
	DEI321_B(dei321_dma_fields),
	DEI321_B(dei321_boundary_fields),
#undef DEI321_B
};

static inline u32 dei321_field_get(const struct dei321_config_s *c, const struct dei321_field *f)
{
	const u8 *p = (const u8 *)c + f->off;
	u32 v;

	if (f->size == 1)
		v = *p;
	else if (f->size == 2)
		v = *(const u16 *)p;
	else
		v = *(const u32 *)p;
	return f->bits >= 32 ? v : v & ((1u << f->bits) - 1);
}

/*
 * The driver's own fields from the job's types (the vendor's
 * dei321_drv_ctl_config): source and reference format only for a known
 * type; the destination type picks the format (0 raster, 2 MB), 4:2:0 and
 * compression. An unknown destination type leaves them as they are.
 */
static inline void dei321_set_formats(struct dei321_config_s *c)
{
	static const u8 des[DES_TYPE_MAX][3] = {	/* format, yuv420, yc */
		[DES_TYPE_YUV422_PRO] = { 0, 0, 0 },
		[DES_TYPE_YUV422_MB] = { 2, 0, 0 },
		[DES_TYPE_YUV422_YC] = { 0, 0, 1 },
		[DES_TYPE_YUV420_PRO] = { 0, 1, 0 },
		[DES_TYPE_YUV420_MB] = { 2, 1, 0 },
		[DES_TYPE_YUV420_YC] = { 0, 1, 1 },
	};

	if ((unsigned int)c->src_type < SRC_TYPE_MAX)
		c->glb_ctl.src_format = c->src_type;
	if ((unsigned int)c->ref_type < REF_TYPE_MAX)
		c->glb_ctl.ref_format = c->ref_type;
	if ((unsigned int)c->des_type < DES_TYPE_MAX) {
		c->glb_ctl.des_format = des[c->des_type][0];
		c->glb_ctl.des_yuv420 = des[c->des_type][1];
		c->glb_ctl.dst_yc_compression_en = des[c->des_type][2];
	}
}

/*
 * A job's register writes as list commands, two words each (value, then
 * the command), into cmd[]; returns the number of words. Registers are
 * written in address order within a block; one without fields is skipped.
 */
static inline unsigned int dei321_job_cmds(const struct dei321_config_s *c, u32 *cmd)
{
	unsigned int b, i, n = 0;
	u32 reg, v;
	bool any;

	for (b = 0; b < sizeof(dei321_blocks) / sizeof(dei321_blocks[0]); b++) {
		const struct dei321_field *f = dei321_blocks[b].f;
		unsigned int nf = dei321_blocks[b].n;
		u32 first = f[0].reg, last = f[nf - 1].reg;

		for (reg = first; reg <= last; reg += 4) {
			v = 0;
			any = false;
			for (i = 0; i < nf; i++) {
				if (f[i].reg != reg)
					continue;
				v |= dei321_field_get(c, &f[i]) << f[i].shift;
				any = true;
			}
			if (!any)
				continue;
			cmd[n++] = v;
			cmd[n++] = DEI321_CMD_WRITE(reg);
		}
	}
	return n;
}

/* the job's last command: continue with the list at next_pa, or the end */
static inline void dei321_job_link(u32 *cmd, u32 next_pa)
{
	if (next_pa) {
		cmd[0] = DEI321_CMD_NEXT_LO(next_pa);
		cmd[1] = DEI321_CMD_NEXT(next_pa);
	} else {
		cmd[0] = DEI321_CMD_END_LO;
		cmd[1] = 0;
	}
}

/*
 * The vendor's utilization (/proc/kdrv_dei321/util): the busy share of a
 * window of at least 5 s, in percent; 0 until a window has closed.
 */
struct dei321_util {
	unsigned long win_start, busy_start, busy;	/* jiffies */
	unsigned int percent;
};

static inline void dei321_util_fire(struct dei321_util *u, unsigned long now)
{
	u->busy_start = now;
	if (!u->win_start) {
		u->win_start = now;
		u->busy = 0;
	}
}

static inline void dei321_util_done(struct dei321_util *u, unsigned long now, unsigned long hz)
{
	unsigned long el;

	if (now > u->busy_start)
		u->busy += now - u->busy_start;
	if (now >= u->win_start) {
		el = now - u->win_start;
		if (el < 5 * hz)
			return;
		u->percent = (unsigned int)(100 * u->busy / el);
	}
	u->win_start = 0;
	u->busy = 0;
}

#endif /* DEI321_LOGIC_H */
