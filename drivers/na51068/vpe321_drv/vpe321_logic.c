// SPDX-License-Identifier: GPL-2.0
/*
 * VPE321: job checks, register image and link list (see vpe321_logic.h).
 *
 * Written from the behaviour of the vendor's vpe321_drv.ko 0.1.18 (the
 * NT9832x SDK's build, as the Xiongmai NA51068 boards ship it): its job
 * structure is the SDK's GPL vpe321_drv.h, its register image the SDK's
 * vpe321_drv_config.h, and the list it writes for a job was recorded in
 * qemu-bench and is what tests/vpe321_test.c compares against. The
 * arithmetic (scaler steps, columns, crop under flips and rotation) is the
 * engine's contract and follows the vendor's; quirks that change what is
 * programmed are kept and marked "vendor:".
 */
#include "vpe321_logic.h"

void (*vpe321_log)(const char *fmt, ...);
#define LOG(...) do { if (vpe321_log) vpe321_log(__VA_ARGS__); } while (0)

/* ------------------------------------------------------------------ */
/* alignment tables (indexed by vpe321_src_type_t / vpe321_des_type_t) */

/* source: width / height of the frame, width / x of a column */
static const u8 src_w_align[13] = { 8, 16, 0, 0, 16, 16, 16, 16, 32, 0, 0, 0, 32 };
static const u8 src_h_align[13] = { 2, 16, 0, 0, 2, 16, 4, 2, 2, 0, 0, 0, 2 };
static const u8 col_x_align[13] = { 2, 2, 0, 0, 2, 2, 2, 2, 2, 0, 0, 0, 2 };
static const u8 col_w_align[13] = { 8, 8, 0, 0, 8, 8, 8, 8, 8, 0, 0, 0, 8 };

/* destination: frame width, height; window width / x; result width; pip w, h */
static const s8 des_w_align[6] = { 8, 16, 16, 16, 32, 32 };
static const s8 des_h_align[6] = { 2, 16, 2, 16, 2, 2 };
static const s8 out_w_align[6] = { 2, 16, 4, 16, 32, 32 };
static const s8 rlt_w_align[6] = { 2, 2, 4, 4, 4, 8 };
static const s8 pip_w_align[6] = { 2, -1, 4, -1, 32, 32 };	/* -1: no pip */
static const s8 pip_h_align[6] = { 2, -1, 2, -1, 2, 2 };

/* the pipe order of MRNR, TMNR and sharpen (vpe321_pipe_mode_t 0..5) */
static const u8 pipe_shp[6] = { 3, 2, 1, 1, 3, 2 };
static const u8 pipe_mrnr[6] = { 1, 1, 2, 3, 2, 3 };
static const u8 pipe_tmnr[6] = { 2, 3, 3, 2, 1, 1 };

/* horizontal averaging divisor by the downscale ratio, rounded up (1..7) */
static const u16 sca_hdiv[7] = { 0x1000, 0x800, 0x555, 0x400, 0x333, 0x2ab, 0x249 };

#ifndef max_t
#define max_t(t, a, b) ((t)(a) > (t)(b) ? (t)(a) : (t)(b))
#endif
#ifndef ALIGN
#define ALIGN(x, a) (((x) + (a) - 1) / (a) * (a))
#endif

static int vpe321_sca_columns(const struct vpe321_config_s *j, struct vpe321_cfg *c,
			      int r, int in_w, int a6, int a2, int *carry);
static void vpe321_pip_columns(const struct vpe321_config_s *j, struct vpe321_cfg *c, int r);
static void vpe321_sca_ratio(struct vpe321_cfg *c);
static int vpe321_columns_split(struct col_info_get_s *q, int x0, int w, int margin,
				int limit, int need);

static bool src_type_ok(u32 t)
{
	return t < 13 && src_w_align[t];
}

/* ------------------------------------------------------------------ */
/* checks of a job before it is configured (vpe321_drv_job_check)    */

static int check_func(const struct vpe321_config_s *j)
{
	u32 f = j->func_mode;
	int ret = 0;

	if (!src_type_ok(j->glb_img_info.src_type)) {
		LOG("vpe321: bad source type %u\n", j->glb_img_info.src_type);
		ret = -1;
	}
	if (f & FUNC_TMNR_EN) {
		const struct tmnr_dma_t *d = &j->tmnr_glb_param.dma;

		if (!d->tmnr_motr_addr || !d->tmnr_motw_addr) {
			LOG("vpe321: TMNR without motion buffers\n");
			ret = -1;
		}
		if ((f & FUNC_TMNR_RLT_EN) && (!d->refr_addr || !d->refw_addr)) {
			LOG("vpe321: TMNR without reference buffers\n");
			ret = -1;
		}
		if ((f & FUNC_TMNR_INFO_EN) && !d->tmnr_info_addr) {
			LOG("vpe321: TMNR without info buffer\n");
			ret = -1;
		}
	} else if (f & (FUNC_TMNR_RLT_EN | FUNC_TMNR_INFO_EN | FUNC_TMNR_REF_SCE_EN)) {
		LOG("vpe321: TMNR options without TMNR (0x%x)\n", f);
		ret = -1;
	}
	if (f & FUNC_MD_EN) {
		const struct md_param_s *md = &j->md_param;

		if (md->md_evt_duplicate != 1 && md->md_evt_duplicate != 2) {
			LOG("vpe321: MD event duplicate %u\n", md->md_evt_duplicate);
			return -1;
		}
		if (!md->md_dma.md_evt_dp0_addr ||
		    (md->md_evt_duplicate == 2 && !md->md_dma.md_evt_dp1_addr)) {
			LOG("vpe321: MD without event buffers\n");
			ret = -1;
		}
		if (!md->md_dma.md_star_addr || !md->md_dma.md_staw_addr ||
		    !md->md_dma.md_lv_addr) {
			LOG("vpe321: MD without status / level buffers\n");
			return -1;
		}
	}
	return ret;
}

static bool misaligned(u32 v, int a)
{
	return a <= 0 ? true : (v % (u32)a) != 0;
}

/*
 * vendor: the source window's alignment is checked once per column (and
 * printed as often); the rotated case checks width / x, the others
 * height / y, all with the column x alignment.
 */
static int check_align(const struct vpe321_config_s *j)
{
	const struct glb_img_info_s *g = &j->glb_img_info;
	bool rot = g->rotation == ROTATION_ROT_CLOCKWISE ||
		   g->rotation == ROTATION_ROT_COUNTERCLOCKWISE;
	u32 t = g->src_type;
	int wa = t < 13 ? src_w_align[t] : 0, ha = t < 13 ? src_h_align[t] : 0;
	int xa, pwa, ret = 0, r, d, c, dups = 0;
	/* largest pip alignments, -1: none; vendor: over all outputs so far */
	int pw = 0, ph = 0;

	if (!wa || !ha) {
		LOG("vpe321: source alignment of type %u unknown\n", t);
		ret = -1;
	}
	if (!g->src_width || !g->src_height || misaligned(g->src_width, wa) ||
	    misaligned(g->src_height, ha)) {
		LOG("vpe321: source %ux%u not %d/%d aligned\n", g->src_width,
		    g->src_height, wa, ha);
		ret = -1;
	}
	if (j->col_info.col_num > 7) {
		LOG("vpe321: %u columns\n", j->col_info.col_num + 1);
		ret = -1;
	}
	xa = t < 13 ? col_x_align[t] : 0;
	pwa = t < 13 ? col_w_align[t] : 0;
	if (!xa || !pwa) {
		LOG("vpe321: column alignment of type %u unknown\n", t);
		ret = -1;
	}
	for (c = 0; c < j->col_info.col_num + 1 && c < 8; c++) {
		const struct column_size_info_s *cs = &j->col_info.col_size_info[c];
		u32 lim = rot ? g->src_height : g->src_width;

		if (cs->proc_x_start + cs->proc_width > lim) {
			LOG("vpe321: column %d %u+%u beyond %u\n", c, cs->proc_x_start,
			    cs->proc_width, lim);
			ret = -1;
		}
		if (misaligned(cs->proc_width, pwa)) {
			LOG("vpe321: column %d width %u not %d aligned\n", c,
			    cs->proc_width, pwa);
			ret = -1;
		}
		if (misaligned(cs->proc_x_start, xa)) {
			LOG("vpe321: column %d x %u not %d aligned\n", c,
			    cs->proc_x_start, xa);
			ret = -1;
		}
		if (rot) {
			if (misaligned(g->src_in_w, xa) || misaligned(g->src_in_x, xa)) {
				LOG("vpe321: source window %u@%u not %d aligned\n",
				    g->src_in_w, g->src_in_x, xa);
				ret = -1;
			}
		} else if (misaligned(g->src_in_h, xa) || misaligned(g->src_in_y, xa)) {
			LOG("vpe321: source window %u@%u not %d aligned\n",
			    g->src_in_h, g->src_in_y, xa);
			ret = -1;
		}
	}
	if (g->src_in_x + g->src_in_w > g->src_width ||
	    g->src_in_y + g->src_in_h > g->src_height) {
		LOG("vpe321: source window outside the frame\n");
		ret = -1;
	}
	if (!g->src_addr) {
		LOG("vpe321: no source address\n");
		ret = -1;
	}
	for (r = 0; r < VPE321_MAX_IMG; r++) {
		const struct out_img_info_s *o = &j->out_img_info[r];
		const struct res_dim_info_s *m = &o->res_dim_info;

		if (!o->out_dup_num)
			continue;
		dups += o->out_dup_num;
		if (o->out_dup_num > ARRAY_SIZE(o->out_dup_info)) {
			LOG("vpe321: output %d has %u copies\n", r, o->out_dup_num);
			ret = -1;
			continue;	/* its copies are past out_dup_info[] */
		}
		if (!m->des_width || !m->des_height || !m->des_out_w || !m->des_out_h ||
		    m->des_out_x + m->des_out_w > m->des_width ||
		    m->des_out_y + m->des_out_h > m->des_height) {
			LOG("vpe321: output %d window outside its frame\n", r);
			ret = -1;
		}
		if (!m->des_rlt_w || !m->des_rlt_h ||
		    m->des_rlt_x + m->des_rlt_w > m->des_out_w ||
		    m->des_rlt_y + m->des_rlt_h > m->des_out_h) {
			LOG("vpe321: output %d result outside its window\n", r);
			ret = -1;
		}
		for (d = 0; d < o->out_dup_num; d++) {
			u32 dt = o->out_dup_info[d].des_type;
			int a, b;

			if (!o->out_dup_info[d].out_addr) {
				LOG("vpe321: output %d.%d has no address\n", r, d);
				ret = -1;
			}
			a = dt < 6 ? des_w_align[dt] : 0;
			b = dt < 6 ? des_h_align[dt] : 0;
			if (!a || !b || misaligned(m->des_width, a) ||
			    misaligned(m->des_height, b)) {
				LOG("vpe321: output %d.%d frame %ux%u not %d/%d aligned\n",
				    r, d, m->des_width, m->des_height, a, b);
				ret = -1;
			}
			a = dt < 6 ? out_w_align[dt] : 0;
			b = dt < 6 ? des_h_align[dt] : 0;
			if (misaligned(m->des_out_w, a) || misaligned(m->des_out_h, b)) {
				LOG("vpe321: output %d.%d window %ux%u not %d/%d aligned\n",
				    r, d, m->des_out_w, m->des_out_h, a, b);
				ret = -1;
			}
			if (misaligned(m->des_out_x, a) || misaligned(m->des_out_y, b)) {
				LOG("vpe321: output %d.%d window at %u,%u not %d/%d aligned\n",
				    r, d, m->des_out_x, m->des_out_y, a, b);
				ret = -1;
			}
			if (dt >= 6)
				continue;
			/* vendor: -1 (no pip for this type) wins over any size */
			if (pip_w_align[dt] < 0 || pw < 0)
				pw = -1;
			else if (pw < pip_w_align[dt])
				pw = pip_w_align[dt];
			if (pip_h_align[dt] < 0 || ph < 0)
				ph = -1;
			else if (ph < pip_h_align[dt])
				ph = pip_h_align[dt];
		}
		if (!pw || !ph) {
			LOG("vpe321: output %d pip alignment unknown\n", r);
			ret = -1;
		}
		if (pw == -1 || ph == -1) {
			if (m->hole_x || m->hole_y || m->hole_w || m->hole_h) {
				LOG("vpe321: output %d: no pip for its formats\n", r);
				ret = -1;
			}
		} else if (!pw || !ph || m->hole_w % pw || m->hole_h % ph) {
			LOG("vpe321: output %d pip %ux%u not %d/%d aligned\n", r,
			    m->hole_w, m->hole_h, pw, ph);
			ret = -1;
		}
		/* x / y take the same alignment; -1 passes only 0 */
		if (!pw || !ph || m->hole_x % (u32)pw || m->hole_y % (u32)ph) {
			LOG("vpe321: output %d pip at %u,%u not %d/%d aligned\n", r,
			    m->hole_x, m->hole_y, pw, ph);
			ret = -1;
		}
	}
	if (!dups) {
		LOG("vpe321: no output\n");
		ret = -1;
	}
	return ret;
}

int vpe321_job_check(const struct vpe321_config_s *job)
{
	int ret = check_func(job);

	return ret ? ret : check_align(job);
}

/* ------------------------------------------------------------------ */
/* job -> register image                                               */

/* the output copies' formats: des_type -> (yuv420, 16x16 tiles, SCE) */
static void config_outputs(const struct vpe321_config_s *j, struct vpe321_cfg *c)
{
	u32 t = j->glb_img_info.src_type;
	int r, d;

	/* vendor: kept from the previous job of the list for another type */
	if (t < 13 && ((1u << t) & 0xf3)) {
		c->glo_ctl.src_format = t;
	} else if (t == SRC_TYPE_SCE_YUV420) {
		c->glo_ctl.src_sced_en = 1;
		c->glo_ctl.src_format = 4;
	} else if (t == SRC_TYPE_SCE_YUV422) {
		c->glo_ctl.src_sced_en = 1;
		c->glo_ctl.src_format = 0;
	}
	for (r = 0; r < VPE321_MAX_IMG; r++) {
		const struct out_img_info_s *o = &j->out_img_info[r];
		struct res_ctl_cfg_s *rc = &c->res[r].res_ctl;

		rc->des_duplicate = o->out_dup_num;
		rc->des_drt = o->res_des_drt;
		for (d = 0; d < o->out_dup_num && d < 3; d++) {
			u32 dt = o->out_dup_info[d].des_type;

			rc->des_dp_chrw[d] = 1;
			if (dt > 5)
				continue;
			rc->des_yuv420 = dt == 2 || dt == 3 || dt == 5;
			rc->des_dp_format[d] = dt == 1 || dt == 3;
			rc->des_dp_scee_en[d] = dt >= 4;
		}
	}
}

static void config_ctl(const struct vpe321_config_s *j, struct vpe321_cfg *c)
{
	struct glo_ctl_cfg_s *g = &c->glo_ctl;
	struct pip_ctl_cfg_s *p = &c->pip_ctl;
	u32 f = j->func_mode, m = j->pipe_mode.mode;
	int r;

	g->ref_format = 4;
	g->rot_en = 0;
	g->rot_dir = 0;
	g->col_num = j->col_info.col_num;
	g->src_v_flip = 0;
	g->src_h_flip = 0;
	if (m < 6) {
		p->shp_ppi_idx = pipe_shp[m] - 1;
		p->shp_ppo_idx = pipe_shp[m];
		p->mrnr_ppi_idx = pipe_mrnr[m] - 1;
		p->mrnr_ppo_idx = pipe_mrnr[m];
		p->tmnr_ppi_idx = pipe_tmnr[m] - 1;
		p->tmnr_ppo_idx = pipe_tmnr[m];
		p->src_ppo_idx = 0;
		p->sca_ppi_idx = 3;
	} else if (m == PIPE_NULL) {
		p->shp_ppi_idx = p->shp_ppo_idx = 0xf;
		p->mrnr_ppi_idx = p->mrnr_ppo_idx = 0xf;
		p->tmnr_ppi_idx = p->tmnr_ppo_idx = 0xf;
		p->src_ppo_idx = 0;
		p->sca_ppi_idx = 0;
	} else {
		p->shp_ppi_idx = p->mrnr_ppi_idx = p->tmnr_ppi_idx = -1;
		p->shp_ppo_idx = p->mrnr_ppo_idx = p->tmnr_ppo_idx = 0;
		p->src_ppo_idx = 0;
		p->sca_ppi_idx = 3;
	}
	switch (j->glb_img_info.rotation) {
	case ROTATION_ROT_BYPASS:
		g->rot_en = 1;
		break;
	case ROTATION_ROT_CLOCKWISE:
		g->rot_en = 1;
		g->rot_dir = 2;
		break;
	case ROTATION_ROT_COUNTERCLOCKWISE:
		g->rot_en = 1;
		g->rot_dir = 3;
		break;
	case ROTATION_ROT_VFLIP:
		g->rot_en = 1;
		g->src_v_flip = 1;
		break;
	case ROTATION_ROT_HFLIP:
		g->rot_en = 1;
		g->src_h_flip = 1;
		break;
	case ROTATION_ROT_VFLIP_HFLIP:
		g->rot_en = 1;
		g->src_v_flip = 1;
		g->src_h_flip = 1;
		break;
	default:
		break;
	}
	g->src_type = j->glb_img_info.src_type;
	if (j->glb_img_info.src_type < 8) {
		g->src_sced_en = 0;
		g->src_format = j->glb_img_info.src_type;
	} else {
		g->src_sced_en = 1;
		g->src_format = j->glb_img_info.src_type - 8;
	}
	g->src_uv_swap = j->glb_img_info.src_uv_swap;
	if (f & FUNC_TMNR_EN) {
		g->tmnr_en = 1;
		g->tmnr_rlt_w = !!(f & FUNC_TMNR_RLT_EN);
		g->tmnr_info_w = !!(f & FUNC_TMNR_INFO_EN);
		g->tmnr_refr_dec_en = g->tmnr_refw_enc_en = !!(f & FUNC_TMNR_REF_SCE_EN);
		g->display_motion_map_en = j->tmnr_glb_param.param.display_motion_map_en;
		g->motion_map_channel = j->tmnr_glb_param.param.motion_map_channel;
	} else {
		g->tmnr_en = 0;
		g->tmnr_rlt_w = g->tmnr_info_w = 0;
		g->tmnr_refr_dec_en = g->tmnr_refw_enc_en = 0;
		g->motion_map_channel = 0;
		g->refr_near_empt_th = g->refw_near_full_th = 0;
		g->display_motion_map_en = 0;
	}
	if (f & FUNC_MRNR_EN) {
		g->mrnr_en = 1;
		/* vendor: decided by output 0's direction alone */
		if (c->res[0].res_ctl.des_drt == 2) {
			g->src_drt = 2;
			for (r = 0; r < 4; r++)
				c->res[r].res_ctl.des_drt = 0;
		} else if (c->res[0].res_ctl.des_drt == 0) {
			g->src_drt = 2;
			for (r = 0; r < 4; r++)
				c->res[r].res_ctl.des_drt = 3;
		}
	} else {
		g->mrnr_en = 0;
		g->src_drt = 0;
	}
	if (f & FUNC_SHP_EN) {
		g->sharpen_en = 1;
		g->sharpen_out_sel = j->sharpen_param.sharpen_out_sel;
	} else {
		g->sharpen_en = 0;
	}
	g->md_en = !!(f & FUNC_MD_EN);
	g->md_evt_duplicate = j->md_param.md_evt_duplicate;
	g->mask_bitmap_en = j->mask_param.mask_bitmap_en;
	g->mask_en = j->mask_param.mask_en;
	g->edge_smooth_en = !!(f & FUNC_EDGE_SMOOTH_EN);
	g->edge_smooth_out_sel = j->edge_smooth_param.edge_smooth_out_sel;
}

/*
 * vpe321_drv_get_align(): per output copy, the alignments of the frame (0
 * width, 1 height), window (2 width, 3 height), result (6 width).
 */
static int out_align(u32 des_type, int what)
{
	if (des_type > 5)
		return 0;
	switch (what) {
	case 0:
		return des_w_align[des_type];
	case 1: case 3: case 5:
		return des_h_align[des_type];
	case 2: case 4:
		return out_w_align[des_type];
	case 6:
		return rlt_w_align[des_type];
	case 7:
		return 2;
	default:
		return 0;
	}
}

static int div_s(int a, int b)
{
	return b ? a / b : 0;
}

static int mod_s(int a, int b)
{
	return b ? a % b : 0;
}

/*
 * The scaler of each output, single column: the result region is scaled
 * from the source window (or the output's crop), padded to 4 pixels.
 */
static int config_sca(const struct vpe321_config_s *j, struct vpe321_cfg *c)
{
	const struct glb_img_info_s *g = &j->glb_img_info;
	int rot = c->glo_ctl.rot_dir, ncol = c->glo_ctl.col_num, r, k;
	int in_w, in_h;		/* vendor: a crop's size carries to later outputs */
	int carry = 0;		/* vendor: so does a column split's running width */

	c->glo_sz.presca_merge_width = g->src_width;
	c->glo_sz.src_width = g->src_width;
	c->glo_sz.src_height = g->src_height;
	if (!rot) {
		c->glo_sz.proc_y_start = c->glo_ctl.src_v_flip ?
			g->src_height - g->src_in_h - g->src_in_y : g->src_in_y;
		c->glo_sz.proc_height = g->src_in_h;
		in_w = g->src_in_w;
		in_h = g->src_in_h;
	} else {
		c->glo_sz.proc_height = g->src_in_w;
		c->glo_sz.proc_y_start = rot == 2 ? g->src_in_x :
			g->src_width - (g->src_in_w + g->src_in_x);
		in_w = g->src_in_h;
		in_h = g->src_in_w;
	}
	for (k = 0; k <= ncol && k < 8; k++) {
		const struct column_size_info_s *cs = &j->col_info.col_size_info[k];

		c->col_sz[k].proc_width = cs->proc_width;
		c->col_sz[k].proc_x_start = cs->proc_x_start;
		c->col_sz[k].col_x_start = cs->col_x_start;
		c->col_sz[k].refr_x_start = cs->refr_x_start;
		c->col_sz[k].refw_x_start = cs->refw_x_start;
		c->col_sz[k].refw_crop_width = cs->refw_crop_width;
	}
	for (r = 0; r < VPE321_MAX_IMG; r++) {
		const struct out_img_info_s *o = &j->out_img_info[r];
		const struct res_dim_info_s *m = &o->res_dim_info;
		const struct res_sca_info_s *si = &o->res_sca_info;
		struct res_cfg_s *rc = &c->res[r];
		struct res_col_size_cfg_s *c0 = &rc->res_col_size[0];
		int a6 = 0, a7 = 0, a2 = 0, a3 = 0, d, h;

		rc->res_ctl.sca_en = 0;
		rc->res_ctl.tc_en = 1;
		if (!o->out_dup_num)
			goto pip;
		for (d = 0; d < o->out_dup_num; d++) {
			u32 dt = o->out_dup_info[d].des_type;

			a6 = max_t(int, a6, out_align(dt, 6));
			a7 = max_t(int, a7, out_align(dt, 7));
			a2 = max_t(int, a2, out_align(dt, 2));
			a3 = max_t(int, a3, out_align(dt, 3));
		}
		if (!a3 || !a2) {
			LOG("vpe321: output %d alignment unknown\n", r);
			return -1;
		}
		rc->res_ctl.sca_en = 1;
		rc->res_ctl.out_bg_sel = o->out_bg_sel;
		rc->res_size.des_width = m->des_width;
		rc->res_size.des_height = m->des_height;
		if (!ncol && m->sca_crop_w && m->sca_crop_h) {
			in_w = rot ? m->sca_crop_h : m->sca_crop_w;
			in_h = rot ? m->sca_crop_w : m->sca_crop_h;
		}
		if (in_w == m->des_rlt_w && in_h == m->des_rlt_h) {
			rc->res_ctl.sca_bypass_en = 1;
			rc->res_sca.sca_hstep = 0x400;
			rc->res_sca.sca_vstep = 0x400;
		} else {
			rc->res_ctl.sca_bypass_en = 0;
			rc->res_sca.sca_hstep = div_s(in_w << 10, m->des_rlt_w);
			rc->res_sca.sca_vstep = div_s(in_h << 10, m->des_rlt_h);
		}
		if (ncol) {
			if (vpe321_sca_columns(j, c, r, in_w, a6, a2, &carry) < 0)
				return -1;
			h = div_s(c->glo_sz.proc_height << 10, rc->res_sca.sca_vstep);
			h -= mod_s(h, a7);
			if (m->des_out_h < h)
				h = m->des_out_h;
			rc->res_size.sca_height = h;
		} else {
			c0->sca_width = ALIGN(m->des_rlt_w, 4);
			rc->res_size.sca_height = m->des_rlt_h;
			c0->out_width = m->des_out_w;
			c0->out_x_start = m->des_out_x;
			c0->rlt_width = m->des_rlt_w;
			c0->rlt_x_start = m->des_rlt_x;
			c0->tc_crop_x_start = 0;
			c0->tc_crop_width = m->des_rlt_w;
			c->col_sz[0].col_x_start = 0;
			h = rc->res_size.sca_height;
		}
		rc->res_size.rlt_height = h;
		if (rc->res_ctl.tc_en)
			rc->res_tc.tc_crop_height = h;
		rc->res_tc.tc_crop_y_start = 0;
		rc->res_size.rlt_y_start = m->des_rlt_y;
		rc->res_size.out_height = m->des_out_h;
		rc->res_size.out_y_start = m->des_out_y;
		if (!ncol) {
			int pw = c->col_sz[0].proc_width, ph = c->glo_sz.proc_height;
			int vf = c->glo_ctl.src_v_flip, hf = c->glo_ctl.src_h_flip;

			if (!m->sca_crop_w || !m->sca_crop_h) {
				rc->res_ctl.sca_crop_en = 0;
				c0->sca_crop_width = 0;
				rc->res_sca_crop.sca_crop_height = 0;
				c0->sca_crop_x_start = 0;
				rc->res_sca_crop.sca_crop_y_start = 0;
			} else if (!rot) {
				rc->res_ctl.sca_crop_en = 1;
				/* the crop is in source order: mirror it with the source */
				if (!hf && !vf) {
					c0->sca_crop_x_start = m->sca_crop_x;
					rc->res_sca_crop.sca_crop_y_start = m->sca_crop_y;
				} else if (!hf && vf == 1) {
					c0->sca_crop_x_start = m->sca_crop_x;
					rc->res_sca_crop.sca_crop_y_start =
						ph - m->sca_crop_y - m->sca_crop_h;
				} else if (hf == 1 && !vf) {
					c0->sca_crop_x_start = pw - m->sca_crop_x - m->sca_crop_w;
					rc->res_sca_crop.sca_crop_y_start = m->sca_crop_y;
				} else {
					c0->sca_crop_x_start = pw - m->sca_crop_x - m->sca_crop_w;
					rc->res_sca_crop.sca_crop_y_start =
						ph - m->sca_crop_y - m->sca_crop_h;
				}
				c0->sca_crop_width = m->sca_crop_w;
				rc->res_sca_crop.sca_crop_height = m->sca_crop_h;
			} else {
				rc->res_ctl.sca_crop_en = 1;
				if (rot == 2) {
					c0->sca_crop_x_start = pw - m->sca_crop_y - m->sca_crop_h;
					rc->res_sca_crop.sca_crop_y_start = m->sca_crop_x;
				} else {
					c0->sca_crop_x_start = m->sca_crop_y;
					rc->res_sca_crop.sca_crop_y_start =
						ph - m->sca_crop_x - m->sca_crop_w;
				}
				c0->sca_crop_width = m->sca_crop_h;
				rc->res_sca_crop.sca_crop_height = m->sca_crop_w;
			}
		}
pip:
		if (ncol) {
			vpe321_pip_columns(j, c, r);
		} else if (m->hole_w && m->hole_h) {
			c0->pip_width = m->hole_w;
			rc->res_size.pip_height = m->hole_h;
			c0->pip_x_start = m->hole_x;
			rc->res_size.pip_y_start = m->hole_y;
		} else {
			c0->pip_width = 0;
			c0->pip_x_start = 0;
			rc->res_size.pip_height = 0;
			rc->res_size.pip_y_start = 0;
		}
		if (si->sca_iq_en) {
			rc->res_sca.sca_iq_en = 1;
			rc->res_sca.sca_y_luma_algo_en = si->sca_y_luma_algo_en;
			rc->res_sca.sca_x_luma_algo_en = si->sca_x_luma_algo_en;
			rc->res_sca.sca_y_chroma_algo_en = si->sca_y_chroma_algo_en;
			rc->res_sca.sca_x_chroma_algo_en = si->sca_x_chroma_algo_en;
			rc->res_sca.sca_map_sel = si->sca_map_sel;
			for (d = 0; d < 4; d++) {
				rc->res_sca.coeffHorizontal[d] = si->sca_ceffH[d];
				rc->res_sca.coeffVertical[d] = si->sca_ceffV[d];
			}
		} else {
			rc->res_sca.sca_iq_en = 0;
		}
	}
	vpe321_sca_ratio(c);
	return 0;
}

/* the low-pass coefficients for a step (4 per direction, 10-bit signed) */
static void sca_coef(int step, int *coef)
{
	static const s8 tab[5][4] = {
		{ 0, 0, 0, 64 },	/* up to 1:1 */
		{ -5, -2, 21, 36 },	/* to 2:1 */
		{ -3, 4, 18, 26 },	/* to 3:1 */
		{ -1, 7, 16, 20 },	/* to 4:1 */
		{ 4, 9, 12, 14 },	/* beyond */
	};
	int k = step <= 0x400 ? 0 : step <= 0x800 ? 1 : step <= 0xc00 ? 2 :
		step <= 0x1000 ? 3 : 4, i;

	for (i = 0; i < 4; i++)
		coef[i] = tab[k][i];
}

/* the averaging taps for a ratio (x 10000) */
static int sca_avg_mask(u32 q, bool half)
{
	if (half) {	/* 4:2:0 vertical: the chroma rows are half */
		if (q - 1 < 10000) return 8;
		if (q - 10001 < 4999) return 0x38;
		if (q == 15000) return 0x1c;
		if (q - 15001 < 5000) return 0x3c;
		if (q - 20001 < 4999) return 0x7c;
		if (q == 25000) return 0x3e;
		if (q - 25001 < 5000) return 0x7e;
		if (q - 30001 < 4999) return 0xfe;
		if (q == 35000) return 0x7f;
		return 0xff;
	}
	if (q - 1 < 10000) return 8;
	if (q - 10001 < 10000) return 0x18;
	if (q - 20001 < 9999) return 0x38;
	if (q == 30000) return 0x1c;
	if (q - 30001 < 10000) return 0x3c;
	if (q - 40001 < 9999) return 0x7c;
	if (q == 50000) return 0x3e;
	if (q - 50001 < 10000) return 0x7e;
	if (q - 60001 < 9999) return 0xfe;
	if (q == 70000) return 0x7f;
	return 0xff;
}

static int sca_vdiv(u32 q, bool half)
{
	static const u32 lim[7] = { 10000, 20000, 30000, 40000, 50000, 60000, 70000 };
	static const u16 div[8] = { 0x1000, 0x800, 0x555, 0x400, 0x333, 0x2ab, 0x249, 0x200 };
	int i;

	if (half) {
		if (q - 1 < 10000) return 0x1000;
		if (q - 10001 < 5000) return 0x555;
		if (q - 15001 < 5000) return 0x400;
		if (q - 20001 < 5000) return 0x333;
		if (q - 25001 < 5000) return 0x2ab;
		if (q - 30001 < 5000) return 0x249;
		return 0x200;
	}
	for (i = 0; i < 7; i++)
		if (q - (i ? lim[i - 1] + 1 : 1) < 10000)
			return div[i];
	return 0x200;
}

/* steps, coefficients, divisors and taps of every used output */
static void vpe321_sca_ratio(struct vpe321_cfg *c)
{
	int r;

	for (r = 0; r < 4; r++) {
		struct res_cfg_s *rc = &c->res[r];
		struct res_sca_cfg_s *s = &rc->res_sca;
		u32 w, h, sw, sh, q, n;

		if (!rc->res_ctl.sca_en)
			continue;
		if (rc->res_ctl.sca_crop_en) {
			w = rc->res_col_size[0].sca_crop_width;
			h = rc->res_sca_crop.sca_crop_height;
		} else {
			w = c->col_sz[0].proc_width;
			h = c->glo_sz.proc_height;
		}
		if (!rc->res_ctl.sca_bypass_en) {
			sw = rc->res_col_size[0].sca_width;
			sh = rc->res_size.sca_height;
			if (!c->glo_ctl.col_num) {
				s->sca_hstep = sw ? (w << 10) / sw : 0;
				s->sca_vstep = sh ? (h << 10) / sh : 0;
			}
			if (!s->sca_iq_en) {
				sca_coef(s->sca_hstep, s->coeffHorizontal);
				sca_coef(s->sca_vstep, s->coeffVertical);
			}
		} else {
			rc->res_col_size[0].sca_width = sw = w;
			rc->res_size.sca_height = sh = h;
			s->sca_hstep = s->sca_vstep = 0x400;
			if (!s->sca_iq_en) {
				sca_coef(0x400, s->coeffHorizontal);
				sca_coef(0x400, s->coeffVertical);
			}
		}
		n = sw ? (w + sw - 1) / sw : 0;
		s->sca_hsca_divisor = n - 1 < 7 ? sca_hdiv[n - 1] : 0x200;
		q = sh ? h * 10000 / sh : 0;
		s->sca_vsca_divisor = sca_vdiv(q, rc->res_ctl.des_yuv420 == 1);
		s->sca_vavg_pxl_msk = sca_avg_mask(q, rc->res_ctl.des_yuv420 == 1);
		q = sw ? w * 10000 / sw : 0;
		s->sca_havg_pxl_msk = sca_avg_mask(q, false);
	}
}

static void config_pal(const struct vpe321_config_s *j, struct vpe321_cfg *c)
{
	int i;

	for (i = 0; i < 8; i++) {
		c->palette[i].pal_y = j->palette[i].pal_y;
		c->palette[i].pal_cb = j->palette[i].pal_cb;
		c->palette[i].pal_cr = j->palette[i].pal_cr;
	}
}

static void config_mrnr(const struct vpe321_config_s *j, struct vpe321_cfg *c)
{
	const struct mrnr_param_s *p = &j->mrnr_param;
	int i;

	for (i = 0; i < 8; i++) {
		c->mrnr.t_y_edge_detection_l1[i] = p->t_y_edge_detection_l1[i];
		c->mrnr.t_y_edge_detection_l2[i] = p->t_y_edge_detection_l2[i];
		c->mrnr.t_y_edge_smoothing_l1[i] = p->t_y_edge_smoothing_l1[i];
		c->mrnr.t_y_edge_smoothing_l2[i] = p->t_y_edge_smoothing_l2[i];
	}
	c->mrnr.t_cb_edge_detection_l2_1 = p->t_cb_edge_detection_l2_1;
	c->mrnr.t_cr_edge_detection_l2_1 = p->t_cr_edge_detection_l2_1;
	c->mrnr.t_cb_edge_smoothing_1 = p->t_cb_edge_smoothing_1;
	c->mrnr.t_cr_edge_smoothing_1 = p->t_cr_edge_smoothing_1;
	c->mrnr.nr_strength_y[0] = p->nr_strength_y[0];
	c->mrnr.nr_strength_y[1] = p->nr_strength_y[1];
	c->mrnr.nr_strength_c_1 = p->nr_strength_c_1;
}

static void config_shp(const struct vpe321_config_s *j, struct vpe321_cfg *c)
{
	const struct sharpen_param_s *p = &j->sharpen_param;
	const struct edge_smooth_param_s *e = &j->edge_smooth_param;
	int i;

	c->sharpen.edge_weight_src_sel = p->edge_weight_src_sel;
	c->sharpen.edge_weight_th = p->edge_weight_th;
	c->sharpen.edge_weight_gain = p->edge_weight_gain;
	c->sharpen.noise_level = p->noise_level;
	for (i = 0; i < 17; i++)
		c->sharpen.noise_curve[i] = p->noise_curve[i];
	c->sharpen.blend_inv_gamma = p->blend_inv_gamma;
	c->sharpen.edge_sharp_str1 = p->edge_sharp_str1;
	c->sharpen.edge_sharp_str2 = p->edge_sharp_str2;
	c->sharpen.flat_sharp_str = p->flat_sharp_str;
	c->sharpen.coring_th = p->coring_th;
	c->sharpen.bright_halo_clip = p->bright_halo_clip;
	c->sharpen.dark_halo_clip = p->dark_halo_clip;
	c->edge_smooth.edeng_th_lo = e->edeng_th_lo;
	c->edge_smooth.edeng_th_hi = e->edeng_th_hi;
	c->edge_smooth.ew_lo = e->ew_lo;
	c->edge_smooth.ew_hi = e->ew_hi;
	c->edge_smooth.ew_slope = e->ew_slope;
	c->edge_smooth.edi_th = e->edi_th;
	c->edge_smooth.mask_th_cnt = e->mask_th_cnt;
	c->edge_smooth.ds_fa = e->ds_fa;
	c->edge_smooth.ds_fb = e->ds_fb;
	c->edge_smooth.ds_fc = e->ds_fc;
}

/* the reference compression tables (TMNR on an SCE reference) */
static const u16 ycc_qtbl_enc[16][3] = {
	{ 0x1249, 0xbb4, 0x748 }, { 0xe39, 0x8e8, 0x5a6 }, { 0xccd, 0x808, 0x51f },
	{ 0xba3, 0x750, 0x4ae }, { 0x9d9, 0x635, 0x3f3 }, { 0x925, 0x5c5, 0x3a4 },
	{ 0x800, 0x50f, 0x336 }, { 0x71c, 0x480, 0x2d9 }, { 0x666, 0x40e, 0x28f },
	{ 0x5d1, 0x3b1, 0x253 }, { 0x4ec, 0x31a, 0x1f9 }, { 0x492, 0x2e2, 0x1d5 },
	{ 0x400, 0x287, 0x199 }, { 0x38e, 0x240, 0x16d }, { 0x333, 0x207, 0x148 },
	{ 0x249, 0x173, 0xea },
};
static const u16 ycc_qtbl_dec[16][3] = {
	{ 0x1c, 0x23, 0x2d }, { 0x24, 0x2e, 0x3a }, { 0x28, 0x33, 0x40 },
	{ 0x2c, 0x38, 0x46 }, { 0x34, 0x42, 0x53 }, { 0x38, 0x47, 0x5a },
	{ 0x40, 0x51, 0x66 }, { 0x48, 0x5b, 0x73 }, { 0x50, 0x65, 0x80 },
	{ 0x58, 0x6f, 0x8d }, { 0x68, 0x84, 0xa6 }, { 0x70, 0x8e, 0xb3 },
	{ 0x80, 0xa2, 0xcd }, { 0x90, 0xb6, 0xe6 }, { 0xa0, 0xca, 0x100 },
	{ 0xe0, 0x11b, 0x166 },
};
static const u16 ycc_dct_dcmax[16] = {
	0x124, 0xe3, 0xcc, 0xba, 0x9d, 0x92, 0x80, 0x72,
	0x66, 0x5d, 0x4f, 0x49, 0x40, 0x39, 0x33, 0x25,
};

static void config_tmnr(const struct vpe321_config_s *j, struct vpe321_cfg *c,
			const u32 seed[3])
{
	const struct tmnr_param_t *p = &j->tmnr_glb_param.param;
	struct tmnr_cfg_s *t = &c->tmnr;
	int i, k;

	t->luma_dn_en = p->luma_dn_en;
	t->chroma_dn_en = p->chroma_dn_en;
	t->small_vibrat_supp_y_en = p->small_vibrat_supp_y_en;
	t->center_wzero_y_2d_en = p->center_wzero_y_2d_en;
	t->center_wzero_y_3d_en = p->center_wzero_y_3d_en;
	t->blur_str_y = p->blur_str_y;
	t->avoid_residue_th_y = p->avoid_residue_th_y;
	t->avoid_residue_th_c = p->avoid_residue_th_c;
	t->ne_blk_sample_step = p->ne_blk_sample_step;
	t->max_blk_edgvar_y = p->max_blk_edgvar_y;
	t->motion_level_th_y_k1 = p->motion_level_th_y_k1;
	t->motion_level_th_y_k2 = p->motion_level_th_y_k2;
	t->motion_level_th_c_k1 = p->motion_level_th_c_k1;
	t->motion_level_th_c_k2 = p->motion_level_th_c_k2;
	t->tmnr_3d_out = 0;
	t->tmnr_2d_out = 0;
	t->nr_str_y_3d = p->nr_str_y_3d;
	t->nr_str_c_3d = p->nr_str_c_3d;
	t->nr_str_y_2d = p->nr_str_y_2d;
	t->nr_str_c_2d = p->nr_str_c_2d;
	for (i = 0; i < 8; i++) {
		t->y_channel[i].base = p->y_base[i];
		t->y_channel[i].std = p->y_std[i];
		t->y_channel[i].coefa = p->y_coefa[i];
		t->y_channel[i].coefb = p->y_coefb[i];
		t->cb_channel[i].mean = p->cb_mean[i];
		t->cb_channel[i].std = p->cb_std[i];
		t->cr_channel[i].mean = p->cr_mean[i];
		t->cr_channel[i].std = p->cr_std[i];
	}
	for (i = 0; i < 4; i++) {
		t->lut_y_2d_th[i] = p->lut_y_2d_th[i];
		t->lut_y_3d1_th[i] = p->lut_y_3d_1_th[i];
		t->lut_y_3d2_th[i] = p->lut_y_3d_2_th[i];
		t->lut_c_2d_th[i] = p->lut_c_2d_th[i];
		t->lut_c_3d_th[i] = p->lut_c_3d_th[i];
	}
	t->tmnr_fcs_en = p->tmnr_fcs_en;
	t->tmnr_fcs_str = p->tmnr_fcs_str;
	t->tmnr_fcs_th = p->tmnr_fcs_th;
	c->glo_sz.refr_width = p->refr_width;
	c->glo_sz.refr_height = p->refr_height;
	c->glo_sz.refw_width = p->refw_width;
	c->glo_sz.refw_height = p->refw_height;
	c->glo_sz.tmnr_info_ynum = p->tmnr_info_ynum;
	c->glo_sz.tmnr_info_yoft = p->tmnr_info_yoft;
	for (k = 0; k <= j->col_info.col_num && k < 8; k++) {
		const struct column_size_info_s *cs = &j->col_info.col_size_info[k];
		struct col_sz_cfg_s *cz = &c->col_sz[k];

		/* vendor: a column's reference crop the scaler set is kept */
		if (!k || !cz->refw_crop_width) {
			cz->refr_x_start = cs->refr_x_start;
			cz->refw_x_start = cs->refw_x_start;
			cz->refw_crop_width = cs->refw_crop_width;
		}
		cz->refw_crop_x_start = cs->refw_crop_x_start;
		cz->tmnr_info_xnum = cs->tmnr_info_xnum;
		cz->tmnr_info_xoft = cs->tmnr_info_xoft;
	}
	t->tmnr_dithering_en = p->dithering_en;
	t->tmnr_dithering_bit_y = p->dithering_bit_y > 3 ? 3 : p->dithering_bit_y;
	t->tmnr_dithering_bit_u = p->dithering_bit_u > 3 ? 3 : p->dithering_bit_u;
	t->tmnr_dithering_bit_v = p->dithering_bit_v > 3 ? 3 : p->dithering_bit_v;
	t->tmnr_ref_as_src = p->ref_as_src;
	t->tmnr_status_ctrl = p->status_ctrl;
	t->tmnr_err_compensate = p->err_compensate;
	t->tmnr_seed_y_odd = seed[0];
	t->tmnr_seed_y_even = seed[1];
	t->tmnr_seed_c = seed[2];
	c->glo_ctl.tmnr_rlt_r = !t->tmnr_ref_as_src;
	for (i = 0; i < 16; i++) {
		for (k = 0; k < 3; k++) {
			t->tmnr_ycc_qtbl_enc[i][k] = ycc_qtbl_enc[i][k];
			t->tmnr_ycc_qtbl_dec[i][k] = ycc_qtbl_dec[i][k];
		}
		t->tmnr_ycc_dct_dcmax[i] = ycc_dct_dcmax[i];
	}
}

static void config_md(const struct vpe321_config_s *j, struct vpe321_cfg *c)
{
	const struct md_param_s *p = &j->md_param;
	struct motion_detection_cfg_s *m = &c->motion_detection;
	int i;

	c->glo_sz.md_win_width_num = p->md_win_width_num;
	c->glo_sz.md_win_y = p->md_win_y;
	c->glo_sz.md_win_y_num = p->md_win_y_num;
	m->md_dxdy = p->md_dxdy;
	m->md_tbg = p->md_tbg;
	m->md_win_size = p->md_win_size;
	m->md2_upd_type = p->md2_upd_type;
	m->md2_upd_on = p->md2_upd_on;
	m->md_time_period = p->md_time_period;
	m->md_tamper_type = p->md_tamper_type;
	m->md_scene_change_th = p->md_scene_change_th;
	m->md_tamper_edg_tex = p->md_tamper_edg_tex;
	m->md_tamper_edg_th = p->md_tamper_edg_th;
	m->md_tamper_avg_tex = p->md_tamper_avg_tex;
	m->md_tamper_avg_th = p->md_tamper_avg_th;
	for (i = 0; i < 4; i++) {
		const struct md_lv_s *s = &p->md_lv[i];
		struct md_lv_cfg_s *d = &m->md_lv[i];

		d->alpha = s->alpha;
		d->one_min_alpha = s->one_min_alpha;
		d->model_update = s->model_update;
		d->tb = s->tb;
		d->sigma = s->sigma;
		d->tg = s->tg;
		d->prune = s->prune;
		d->lum_diff_th = s->lum_diff_th;
		d->tex_diff_th = s->tex_diff_th;
		d->tex_ratio_th = s->tex_ratio_th;
		d->gm_md2_th = s->gm_md2_th;
		d->tex_th = s->tex_th;
		d->init_weight = s->init_weight;
	}
	for (i = 0; i <= j->col_info.col_num && i < 8; i++) {
		const struct column_size_info_s *cs = &j->col_info.col_size_info[i];

		c->col_sz[i].md_win_x = cs->md_win_x;
		c->col_sz[i].md_win_x_num = cs->md_win_x_num;
		c->col_sz[i].md_win_x_start_num = cs->md_win_x_start_num;
	}
}

static void config_mask(const struct vpe321_config_s *j, struct vpe321_cfg *c)
{
	const struct mask_param_s *p = &j->mask_param;
	int i, k;

	c->mask.mask_bitmap_did = p->mask_bitmap_did;
	c->mask.bitmap_step = p->bitmap_step;
	c->mask.mosaic_blkw = p->mosaic_blkw;
	c->mask.mosaic_blkh = p->mosaic_blkh;
	c->mask.bitmap_width = p->bitmap_width;
	c->mask.bitmap_height = p->bitmap_height;
	for (i = 0; i < 8; i++) {
		const struct mask_num_s *s = &p->mask_num[i];
		struct mask_num_cfg_s *d = &c->mask.mask_num[i];

		d->mask_did = s->mask_did;
		d->mask_bitmap = s->mask_bitmap;
		d->mask_pal_sel = s->mask_pal_sel;
		d->mask_line_hit_op = s->mask_line_hit_op;
		d->mask_alpha = s->mask_alpha;
		for (k = 0; k < 4; k++) {
			d->mask_line[k].mask_line_coeffa = s->mask_line[k].mask_line_coeffa;
			d->mask_line[k].mask_line_coeffb = s->mask_line[k].mask_line_coeffb;
			d->mask_line[k].mask_line_coeffc = s->mask_line[k].mask_line_coeffc;
			d->mask_line[k].mask_line_comp = s->mask_line[k].mask_line_comp;
		}
	}
}

static void config_dma(const struct vpe321_config_s *j, struct vpe321_cfg *c)
{
	const struct tmnr_dma_t *t = &j->tmnr_glb_param.dma;
	const struct md_dma_s *m = &j->md_param.md_dma;
	int r, d;

	c->dma.src_addr = j->glb_img_info.src_addr;
	for (r = 0; r < 4; r++)
		for (d = 0; d < j->out_img_info[r].out_dup_num && d < 3; d++)
			c->dma.des_res_dp_addr[r][d] = j->out_img_info[r].out_dup_info[d].out_addr;
	if (!c->glo_ctl.tmnr_en) {
		c->dma.tmnr_motr_addr = c->dma.tmnr_motw_addr = 0;
		c->dma.refr_addr = c->dma.refw_addr = 0;
		c->dma.tmnr_info_addr = 0;
	} else {
		c->dma.refr_addr = t->refr_addr;
		c->dma.refw_addr = c->glo_ctl.tmnr_rlt_w ? t->refw_addr : 0;
		c->dma.tmnr_motr_addr = t->tmnr_motr_addr;
		c->dma.tmnr_motw_addr = t->tmnr_motw_addr;
		c->dma.tmnr_info_addr = c->glo_ctl.tmnr_info_w ? t->tmnr_info_addr : 0;
	}
	if (!c->glo_ctl.md_en) {
		c->dma.md_evt_dp_addr[0] = c->dma.md_evt_dp_addr[1] = 0;
		c->dma.md_star_addr = c->dma.md_staw_addr = c->dma.md_lv_addr = 0;
	} else {
		c->dma.md_evt_dp_addr[0] = m->md_evt_dp0_addr;
		c->dma.md_evt_dp_addr[1] = m->md_evt_dp1_addr;
		c->dma.md_star_addr = m->md_star_addr;
		c->dma.md_staw_addr = m->md_staw_addr;
		c->dma.md_lv_addr = m->md_lv_addr;
	}
	c->dma.mask_map_addr = j->mask_param.mask_map_addr;
}

/* ------------------------------------------------------------------ */
/* checks of the register image (vpe321_hw_check_align)               */

static int hw_check(const struct vpe321_cfg *c)
{
	int fmt = c->glo_ctl.src_format, sced = c->glo_ctl.src_sced_en;
	int wa = 0, ha = 0, ret = 0, r, k, d, dups = 0;
	bool fmt_ok = true;

	switch (fmt) {
	case 0:
		wa = sced ? 32 : 8;
		ha = 2;
		break;
	case 1: case 5:
		wa = 16;
		ha = 16;
		break;
	case 4: case 7:
		wa = sced ? 32 : 16;
		ha = 2;
		break;
	case 6:
		wa = 16;
		ha = 4;
		break;
	default:
		fmt_ok = false;
		LOG("vpe321: source format %d\n", fmt);
		ret = -1;
	}
	if (!c->glo_sz.src_width || !c->glo_sz.src_height || !wa || !ha ||
	    c->glo_sz.src_width % wa || c->glo_sz.src_height % ha) {
		LOG("vpe321: source %dx%d not %d/%d aligned\n", c->glo_sz.src_width,
		    c->glo_sz.src_height, wa, ha);
		ret = -1;
	}
	if (c->glo_ctl.col_num > 7) {
		LOG("vpe321: %d columns\n", c->glo_ctl.col_num + 1);
		ret = -1;
	}
	if (!fmt_ok) {
		LOG("vpe321: column alignment unknown\n");
		ret = -1;
	}
	for (k = 0; k <= c->glo_ctl.col_num && k < 8; k++) {
		const struct col_sz_cfg_s *cz = &c->col_sz[k];

		if (cz->proc_x_start + cz->proc_width > c->glo_sz.src_width) {
			LOG("vpe321: column %d beyond the source\n", k);
			ret = -1;
		}
		if (!fmt_ok || cz->proc_width % 8) {
			LOG("vpe321: column %d width %d\n", k, cz->proc_width);
			ret = -1;
		}
		if (!fmt_ok || cz->proc_x_start % 2) {
			LOG("vpe321: column %d x %d\n", k, cz->proc_x_start);
			ret = -1;
		}
	}
	if (!c->dma.src_addr) {
		LOG("vpe321: no source address\n");
		ret = -1;
	}
	for (r = 0; r < 4; r++) {
		const struct res_cfg_s *rc = &c->res[r];
		const struct res_size_cfg_s *z = &rc->res_size;
		int n = rc->res_ctl.des_duplicate;

		if (!rc->res_ctl.sca_en)
			continue;
		if (n) {
			dups += n;
			if (n > 3) {
				LOG("vpe321: output %d has %d copies\n", r, n);
				ret = -1;
			}
		}
		if (!z->des_width || !z->des_height) {
			LOG("vpe321: output %d frame %dx%d\n", r, z->des_width, z->des_height);
			ret = -1;
		}
		if (!z->out_height || z->out_y_start + z->out_height > z->des_height) {
			LOG("vpe321: output %d window rows\n", r);
			ret = -1;
		}
		if (!z->rlt_height || z->rlt_y_start + z->rlt_height > z->out_height) {
			LOG("vpe321: output %d result rows\n", r);
			ret = -1;
		}
		for (k = 0; k <= c->glo_ctl.col_num && k < 8; k++) {
			const struct res_col_size_cfg_s *cc = &rc->res_col_size[k];

			if (!cc->out_width || cc->out_x_start + cc->out_width > z->des_width) {
				LOG("vpe321: output %d column %d window\n", r, k);
				ret = -1;
			}
			if (!k && (!rc->res_col_size[0].rlt_width ||
				   rc->res_col_size[0].rlt_x_start + rc->res_col_size[0].rlt_width >
				   rc->res_col_size[0].out_width)) {
				LOG("vpe321: output %d result columns\n", r);
				ret = -1;
			}
			if (cc->pip_width && cc->pip_x_start + cc->pip_width > cc->out_width) {
				LOG("vpe321: output %d column %d pip\n", r, k);
				ret = -1;
			}
		}
		for (d = 0; d < n; d++) {
			/* vendor: copy d is checked against column d's window */
			const struct res_col_size_cfg_s *cc = &rc->res_col_size[d < 8 ? d : 7];
			int fa, fb, wa2, xa;

			if (!c->dma.des_res_dp_addr[r][d < 3 ? d : 2]) {
				LOG("vpe321: output %d.%d has no address\n", r, d);
				ret = -1;
			}
			if (rc->res_ctl.des_dp_scee_en[d < 3 ? d : 2]) {
				fa = 32; fb = 2; wa2 = 32; xa = 32;
			} else if (!rc->res_ctl.des_yuv420) {
				int t = rc->res_ctl.des_dp_format[d < 3 ? d : 2] ? 1 : 0;

				fa = des_w_align[t]; fb = des_h_align[t];
				wa2 = out_w_align[t]; xa = out_w_align[t];
			} else if (!rc->res_ctl.des_dp_format[d < 3 ? d : 2]) {
				fa = 16; fb = 2; wa2 = 4; xa = 4;
			} else {
				fa = 16; fb = 16; wa2 = 16; xa = 16;
			}
			if (z->des_width % fa || z->des_height % fb) {
				LOG("vpe321: output %d.%d frame not %d/%d aligned\n", r, d, fa, fb);
				ret = -1;
			}
			if (cc->out_width % wa2 || z->out_height % fb) {
				LOG("vpe321: output %d.%d window not %d/%d aligned\n", r, d, wa2, fb);
				ret = -1;
			}
			if (cc->out_x_start % xa || z->out_y_start % fb) {
				LOG("vpe321: output %d.%d window place not %d/%d aligned\n",
				    r, d, xa, fb);
				ret = -1;
			}
		}
	}
	if (!dups) {
		LOG("vpe321: no output\n");
		ret = -1;
	}
	return ret;
}

/* ------------------------------------------------------------------ */
/* register image -> link list                                         */

static int ll_put(struct vpe321_ll *ll, u32 reg, u32 val)
{
	if (ll->n + 2 > ll->max)
		return -2;
	ll->w[ll->n++] = val;
	ll->w[ll->n++] = VPE321_LL_WRITE(reg);
	return 0;
}

/*
 * Every register in [from, to) that has fields in tab, built from the ints
 * at base (in table order: the vendor's), written at off + register.
 */
static int emit(struct vpe321_ll *ll, const struct vpe321_fld *tab, int n,
		const s32 *base, u32 off, u32 from, u32 to)
{
	u32 a;
	int i;

	for (a = from; a < to; a += 4) {
		u32 v = 0;
		bool hit = false;

		for (i = 0; i < n; i++) {
			u32 mask;

			if (tab[i].reg != a)
				continue;
			mask = tab[i].width < 32 ? (1u << tab[i].width) - 1 : ~0u;
			if (tab[i].src >= 0)
				v |= ((u32)base[tab[i].src] & mask) << tab[i].lsb;
			hit = true;
		}
		if (hit && ll_put(ll, off + a, v))
			return -2;
	}
	return 0;
}

#define EMIT(tab, base, off, from, to) \
	do { int _e = emit(ll, vpe321_##tab##_flds, ARRAY_SIZE(vpe321_##tab##_flds), \
			   (const s32 *)(base), off, from, to); if (_e) return _e; } while (0)

static u32 res_base(int r)
{
	return r < 2 ? 0x500 + 0x80 * r : 0xc00 + 0x80 * (r - 2);
}

static u32 res_col_base(int r)
{
	return r < 2 ? 0x600 + 0x100 * r : 0xd00 + 0x100 * (r - 2);
}

static int emit_job(const struct vpe321_cfg *c, struct vpe321_ll *ll)
{
	const s32 *w = (const s32 *)c;
	int r, k, i;
	u32 a;

	EMIT(ctl_global, w, 0, 0x004, 0x010);
	EMIT(glo_size, w, 0, 0x010, 0x030);
	EMIT(ctl_pipe, w, 0, 0x3c0, 0x3cc);
	for (r = 0; r < 4; r++) {
		const struct res_cfg_s *rc = &c->res[r];
		u32 b = res_base(r);

		EMIT(res_ctl, rc, b, 0x00, 0x08);
		EMIT(res_size, rc, b, 0x08, 0x1c);
		EMIT(sca, rc, b, 0x20, 0x40);
		EMIT(res_tc, rc, b, 0x40, 0x44);
		EMIT(res_sca_crop, rc, b, 0x1c, 0x20);
		for (a = 0; a < 0x18; a += 4)
			for (k = 0; k < 8; k++)
				EMIT(res_col_size, &rc->res_col_size[k],
				     res_col_base(r) + 0x20 * k, a, a + 4);
	}
	for (k = 0; k < 8; k++)
		EMIT(col_size, &c->col_sz[k], 0x800 + 0x20 * k, 0x00, 0x20);
	EMIT(pal, w, 0, 0x260, 0x280);
	if (c->glo_ctl.mrnr_en)
		EMIT(mrnr, w, 0, 0x0f0, 0x16c);
	if (c->glo_ctl.sharpen_en) {
		EMIT(shp, w, 0, 0x240, 0x260);
		EMIT(edge_smooth, w, 0, 0x3d0, 0x3dc);
	}
	if (c->glo_ctl.tmnr_en) {
		const struct tmnr_cfg_s *t = &c->tmnr;

		EMIT(tmnr, w, 0, 0x170, 0x240);
		for (i = 0; i < 16; i++) {
			if (ll_put(ll, 0xf10 + 8 * i, (t->tmnr_ycc_qtbl_enc[i][0] & 0x1fff) +
				   t->tmnr_ycc_qtbl_enc[i][1] * 0x10000) ||
			    ll_put(ll, 0xf14 + 8 * i, t->tmnr_ycc_qtbl_enc[i][2] & 0x7ff) ||
			    ll_put(ll, 0xfc0 + 8 * i, (t->tmnr_ycc_qtbl_dec[i][0] & 0x3ff) +
				   t->tmnr_ycc_qtbl_dec[i][1] * 0x10000) ||
			    ll_put(ll, 0xfc4 + 8 * i, t->tmnr_ycc_qtbl_dec[i][2] & 0x3ff))
				return -2;
		}
		for (i = 0; i < 8; i++)
			if (ll_put(ll, 0xf90 + 4 * i, (t->tmnr_ycc_dct_dcmax[2 * i] & 0x1ff) +
				   t->tmnr_ycc_dct_dcmax[2 * i + 1] * 0x10000))
				return -2;
	} else {
		EMIT(tmnr, w, 0, 0x178, 0x17c);
	}
	if (c->glo_ctl.md_en)
		EMIT(md, w, 0, 0x280, 0x2d4);
	if (c->glo_ctl.mask_en || c->glo_ctl.mask_bitmap_en)
		EMIT(mask, w, 0, 0xa00, 0xb28);
	EMIT(dma, w, 0, 0x300, 0x384);
	return 0;
}

int vpe321_job_build(struct vpe321_cfg *c, const struct vpe321_config_s *j,
		     struct vpe321_ll *ll, const u32 seed[3])
{
	config_outputs(j, c);
	config_ctl(j, c);
	config_sca(j, c);
	config_pal(j, c);
	if (c->glo_ctl.mrnr_en)
		config_mrnr(j, c);
	if (c->glo_ctl.sharpen_en)
		config_shp(j, c);
	if (c->glo_ctl.tmnr_en) {
		config_tmnr(j, c, seed);
	} else {
		c->tmnr.tmnr_dithering_en = 0;
		c->tmnr.tmnr_dithering_bit_y = 0;
		c->tmnr.tmnr_dithering_bit_u = 0;
		c->tmnr.tmnr_dithering_bit_v = 0;
	}
	if (c->glo_ctl.md_en)
		config_md(j, c);
	if (c->glo_ctl.mask_en || c->glo_ctl.mask_bitmap_en)
		config_mask(j, c);
	config_dma(j, c);
	/* a compressed reference is read in 32-pixel units */
	if (c->glo_ctl.tmnr_refr_dec_en && (j->glb_img_info.src_in_x & 0x1f)) {
		LOG("vpe321: source x %u not 32 aligned for an SCE reference\n",
		    j->glb_img_info.src_in_x);
		return -1;
	}
	if (hw_check(c))
		return -1;
	return emit_job(c, ll);
}

/* ------------------------------------------------------------------ */
/* columns (kdrv_vpe321_get)                                           */

int vpe321_column_cal(struct col_info_get_s *q)
{
	int rot, x0, w, margin = 0x30, limit, r, d, need;
	int md_win = q->md_win_size ? 32 : 16;	/* vendor: any size is 32 */
	int step2 = q->ne_blk_sample_step * 2;
	struct column_size_info_s *cs = q->col_size_info;

	switch (q->rotation) {
	case ROTATION_ROT_CLOCKWISE:
		rot = 2;
		x0 = q->src_height - (q->src_in_height + q->src_in_y);
		break;
	case ROTATION_ROT_COUNTERCLOCKWISE:
		rot = 3;
		x0 = q->src_in_y;
		break;
	case ROTATION_ROT_HFLIP:
	case ROTATION_ROT_VFLIP_HFLIP:
		rot = 0;
		x0 = q->src_width - (q->src_in_width + q->src_in_x);
		break;
	default:
		rot = 0;
		x0 = q->src_in_x;
		break;
	}
	for (r = 0; r < VPE321_MAX_IMG; r++)
		for (d = 0; d < 3; d++)
			if (q->des_type[r][d] == DES_TYPE_SCE_YUV422 ||
			    q->des_type[r][d] == DES_TYPE_SCE_YUV420)
				margin = 0x40;
	if (q->src_type == SRC_TYPE_SCE_YUV422 || q->src_type == SRC_TYPE_SCE_YUV420) {
		margin = 0x40;
		limit = rot ? 0x1c0 : 0x7c0;
	} else {
		limit = rot ? 0x200 - margin : 0x7c0;
	}
	need = rot ? q->src_in_height > 0x200 : q->src_in_width > 0x800;
	for (r = 0; r < VPE321_MAX_IMG; r++)
		if (q->out_width[r] > 0x800)
			need |= 2;
	w = rot ? q->src_in_height : q->src_in_width;
	if (!need) {
		q->col_num = 0;
		cs[0].proc_x_start = x0;
		cs[0].proc_width = w;
		cs[0].refw_crop_width = w;
		cs[0].refr_x_start = cs[0].refw_x_start = cs[0].refw_crop_x_start = 0;
		cs[0].tmnr_info_xnum = div_s(w, step2);
		cs[0].tmnr_info_xoft = 0;
		cs[0].md_win_x = 0;
		cs[0].md_win_x_num = w / md_win;
		cs[0].md_win_x_start_num = 0;
		cs[0].col_x_start = 0;
		return 0;
	}
	return vpe321_columns_split(q, x0, w, margin, limit, need);
}

/*
 * Splits a picture wider than the engine's line (2048 pixels, 512 rotated,
 * or a destination wider than 2048) into columns that overlap by a margin
 * (48 pixels, 64 when SCE is involved): each column but the last is
 * `limit' pixels, and the next starts 2 margins before its end, moved left
 * so that every output's share of the column is aligned. The last column
 * takes the rest, widened to the left to an 8 (32) multiple.
 */
static int vpe321_columns_split(struct col_info_get_s *q, int x0, int w, int margin,
				int limit, int need)
{
	struct column_size_info_s *cs = q->col_size_info;
	int md_win = q->md_win_size ? 32 : 16, step2 = q->ne_blk_sample_step * 2;
	int maxout = 0, oalign = 0, k = 0, rest = w, prev_end = 0, base = 0, r, d;
	bool last;

	for (r = 0; r < VPE321_MAX_IMG; r++)
		if (q->out_width[r] > 0x800 && q->out_width[r] > maxout)
			maxout = q->out_width[r];
	if (need == 2)
		limit = div_s(w << 11, maxout);
	else if (need == 3 && div_s(w << 11, maxout) <= limit)
		limit = div_s(w << 11, maxout);
	limit &= margin == 0x40 ? ~0x1f : ~7;

	/* the first column is always a split one: limit < w */
	last = false;
	for (;;) {
		struct column_size_info_s *c = &cs[k];
		int end, n0;

		if (!last) {
			c->proc_width = limit;
			if (k == 7)
				return -2;
			if (!k)
				c->proc_x_start = x0;
			for (r = 0; r < VPE321_MAX_IMG; r++) {
				int ow = q->out_width[r], share, ovl, next;

				if (!ow)
					continue;
				share = ow * limit / w;
				/* vendor: one copy past the used ones is taken too */
				for (d = 0; d < 3 && d <= q->des_dup_num[r]; d++) {
					int a = q->des_type[r][d] < 6 ?
						out_w_align[q->des_type[r][d]] : 0;

					if (oalign < a)
						oalign = a;
				}
				if (!oalign) {
					LOG("vpe321: column alignment unknown\n");
					return -1;
				}
				ovl = div_s((k ? margin << 11 : margin << 10),
					    div_s(w << 10, ow));
				next = c->proc_x_start + limit - 2 * margin;
				if ((share - ovl) % oalign) {
					next -= (share - ovl) % oalign * w / ow;
					if (next & 1)
						next--;
				}
				if (!r || !cs[k + 1].proc_x_start)
					cs[k + 1].proc_x_start = next;
				else if (next < cs[k + 1].proc_x_start)
					/* vendor: the column's own x is added */
					cs[k + 1].proc_x_start = c->proc_x_start + next;
			}
			n0 = cs[k + 1].proc_x_start - c->proc_x_start;
			rest = rest < n0 ? 0 : rest - n0;
		} else {
			int a = margin == 0x40 ? 32 : 8, part;

			part = w + x0 - c->proc_x_start;
			c->proc_width = part;
			if (part % a) {
				c->proc_x_start = c->proc_x_start - a + part % a;
				c->proc_width = part / a * a + a;
			}
			rest = 0;
		}
		/* the column's references, TMNR info and MD windows */
		c->col_x_start = c->proc_x_start;
		if (!k) {
			cs[0].refr_x_start = cs[0].refw_x_start = cs[0].refw_crop_x_start = 0;
		} else {
			int rx = c->proc_x_start - x0;

			c->refw_crop_x_start = margin;
			c->refw_x_start = rx + margin;
			c->refr_x_start = rx & 0xf ? rx & ~0xf : rx;
		}
		c->refw_crop_width = c->proc_width - margin;
		end = c->proc_width + base - 1;
		if (rest)
			end -= margin;
		n0 = div_s(prev_end, step2) + (mod_s(prev_end, step2) ? 1 : 0);
		c->tmnr_info_xoft = (step2 * n0 - base) / 2;
		c->tmnr_info_xnum = div_s(end, step2) + 1 - n0;
		n0 = prev_end / md_win + (prev_end % md_win ? 1 : 0);
		c->md_win_x = n0 * md_win - base;
		c->md_win_x_num = end / md_win + 1 - n0;
		if (!k) {
			cs[0].md_win_x_start_num = 0;
			if (!rest) {
				q->col_num = 99;	/* vendor: one column is "failed" */
				return 0;
			}
		} else {
			/* vendor: the previous column's count, not a sum */
			c->md_win_x_start_num = cs[k - 1].md_win_x_num;
			if (!rest) {
				q->col_num = k;
				return 0;
			}
			if (k == 7) {
				q->col_num = 8;
				return 0;
			}
		}
		base = end - margin;
		prev_end = end;
		k++;
		last = rest <= limit;
	}
}

/* integer division by 1024 rounding toward zero, as the vendor's shifts */
static int div1k(int v)
{
	return v < 0 ? (v + 0x3ff) >> 10 : v >> 10;
}

static int align_up(int v, int a)
{
	return v % a ? v / a * a + a : v;
}

/*
 * The first time a column needs a scaler crop, the columns before it get
 * one of their full scaled width.
 */
static void col_crop_on(struct res_cfg_s *rc, int k)
{
	int i;

	if (rc->res_ctl.sca_crop_en)
		return;
	rc->res_ctl.sca_crop_en = 1;
	for (i = 0; i < k; i++)
		rc->res_col_size[i].sca_crop_width = rc->res_col_size[i].sca_width;
}

/*
 * One output's share of each column (the multi-column scaler setup):
 * window part, result part, scaled width, the source start and the
 * initial phase. Two cases, as the vendor: the result fills the window,
 * or it is a smaller region inside it. *carry is the vendor's running
 * window width, which it keeps across outputs.
 */
static int vpe321_sca_columns(const struct vpe321_config_s *j, struct vpe321_cfg *c,
			      int r, int in_w, int a6, int a2, int *carry)
{
	const struct res_dim_info_s *m = &j->out_img_info[r].res_dim_info;
	struct res_cfg_s *rc = &c->res[r];
	struct res_col_size_cfg_s *cc = rc->res_col_size;
	struct col_sz_cfg_s *cz = c->col_sz;
	int ncol = c->glo_ctl.col_num, hstep = rc->res_sca.sca_hstep, k, d, mg;
	int rlt_s = m->des_rlt_x + m->des_out_x, rlt_e = rlt_s + m->des_rlt_w;

	rc->res_ctl.sca_crop_en = 0;
	mg = 0x30;
	for (d = 0; d < 3; d++)
		if (rc->res_ctl.des_dp_scee_en[d])
			mg = 0x40;
	if (c->glo_ctl.src_sced_en)
		mg = 0x40;

	if (m->des_rlt_w < m->des_out_w || m->des_rlt_h < m->des_out_h) {
		int ratio = div_s(in_w << 10, m->des_out_w);

		for (k = 0; k <= ncol; k++) {
			struct res_col_size_cfg_s *p = &cc[k];
			int cs, ce, w, tcx, x, h2, x0q, ph, dd, sum;
			bool starts = false;

			p->out_width = cz[k].proc_width * m->des_out_w / in_w;
			if (!k) {
				w = p->out_width - div_s(mg << 10, ratio);
				p->out_width = w - mod_s(w, a2);
				p->out_x_start = m->des_out_x;
			} else if (k == ncol) {
				if (!*carry) {
					w = m->des_out_w - cc[k - 1].out_width - cc[k - 1].out_x_start +
					    cc[0].out_x_start;
					p->out_width = w - mod_s(w, a2);
					p->out_x_start = cc[k - 1].out_x_start + cc[k - 1].out_width;
				} else {
					w = m->des_out_w - *carry - cc[k - 1].out_x_start +
					    cc[0].out_x_start;
					p->out_width = w - mod_s(w, a2);
					p->out_x_start = *carry + cc[k - 1].out_x_start;
				}
			} else {
				w = p->out_width - div_s(mg << 11, ratio);
				p->out_width = w - mod_s(w, a2);
				if (!*carry)
					*carry = cc[k - 1].out_width;
				p->out_x_start = cc[k - 1].out_x_start + *carry;
			}
			cs = p->out_x_start;
			ce = cs + p->out_width;
			*carry = p->out_width;
			if (rlt_s < ce && rlt_s >= cs && !(rlt_s == cs && ce <= rlt_s)) {
				/* the result region starts in this column */
				int rw;

				p->rlt_x_start = rlt_s - cs;
				if (ce < rlt_e) {
					rw = *carry - p->rlt_x_start;
					if (rw % a6) {
						rw = rw / a6 * a6 + a6;
						p->rlt_width = rw;
						if (*carry < p->rlt_x_start + rw)
							/* vendor: the window grows, the carry stays */
							p->out_width = align_up(p->rlt_x_start + rw, a2);
						else
							*carry = 0;
					} else {
						p->rlt_width = rw;
						*carry = 0;
					}
				} else {
					rw = m->des_rlt_w;
					p->rlt_width = rw;
					*carry = 0;
				}
				p->tc_crop_width = rw;
				p->tc_crop_x_start = 0;
				tcx = 0;
				starts = true;
			} else {
				if (rlt_s <= cs) {
					/* it started before: up to its end here, or all */
					if (rlt_e < ce) {
						if (cs < rlt_e) {
							p->rlt_x_start = 0;
							p->rlt_width = align_up(rlt_e - cs, a6);
							*carry = p->rlt_width;
						} else {
							*carry = p->rlt_width;
						}
					} else {
						p->rlt_width = *carry;
						p->rlt_x_start = 0;
					}
				} else if (cs < rlt_e && rlt_e <= ce) {
					p->rlt_x_start = 0;
					p->rlt_width = align_up(rlt_e - cs, a6);
					*carry = p->rlt_width;
				} else {
					*carry = p->rlt_width;	/* vendor: whatever was there */
				}
				p->tc_crop_width = *carry;
				tcx = div_s(mg << 10, hstep);
				if (tcx & 1)
					tcx++;
				p->tc_crop_x_start = tcx;
				*carry = 0;
			}
			sum = tcx + p->tc_crop_width;
			p->sca_width = align_up(sum, 8);
			cz[k].proc_width = div1k(hstep * sum);
			if (cz[k].proc_width & 7)
				cz[k].proc_width = ((hstep * sum < 0 ? hstep * sum + 0x1fff :
						     hstep * sum) >> 13) * 8 + 8;
			if (starts) {
				cz[k].proc_x_start = j->glb_img_info.src_in_x;
			} else {
				int t = hstep * ((p->out_x_start - cc[0].out_x_start) -
						 cc[0].rlt_x_start - p->tc_crop_x_start) + hstep / 2 - 0x200;
				int xs = 0, q16 = 0, odd = 0;

				x = t < 0 ? (t + 0x3ff) >> 10 : t >> 10;
				h2 = div1k(hstep / 2 - 0x200);
				if (x < 0) {
					x0q = 0;
					if (h2 >= 0) {
						if (c->glo_sz.src_width - 1 < h2)
							h2 = j->glb_img_info.src_in_w - 1;
						q16 = h2 << 10;
						cz[k].proc_x_start = 0;
						h2 = 0 - h2;
					} else {
						cz[k].proc_x_start = 0;
						h2 = 0;
					}
					xs = 0;
				} else {
					if (c->glo_sz.src_width - 1 < x)
						x = j->glb_img_info.src_in_w - 1;
					x0q = x << 10;
					odd = x & 1;
					if (h2 < 0) {
						h2 = 0;
					} else {
						if (c->glo_sz.src_width - 1 < h2)
							h2 = j->glb_img_info.src_in_w - 1;
						q16 = h2 << 10;
					}
					h2 = x - h2;
					xs = odd ? x & ~1 : x;
					cz[k].proc_x_start = xs;
				}
				ph = (t - x0q) - ((hstep / 2 - 0x200) - q16);
				cz[k].proc_x_start = xs + cz[0].proc_x_start;
				if (in_w < cz[k].proc_x_start + cz[k].proc_width)
					cz[k].proc_x_start = in_w - cz[k].proc_width;
				p->sca_hstep_oft = ph;
				dd = h2 - cz[k].proc_x_start + cz[0].proc_x_start;
				if (dd < 1) {
					if (dd)
						p->sca_hstep_oft = ph + dd * 0x400;
				} else {
					col_crop_on(rc, k);
					p->sca_crop_x_start = dd;
					p->sca_crop_width = cz[k].proc_x_start + cz[k].proc_width - dd;
				}
			}
			if (!p->rlt_width) {
				p->tc_crop_x_start = 0;
				p->tc_crop_skip = 1;
				p->sca_hstep_oft = 0;
				p->tc_crop_width = 0x20;
				p->rlt_width = 0x20;
				p->sca_width = 0x20;
				cz[k].proc_width = 0x20;
				cz[k].proc_x_start = 0;
			}
			if (!k)
				cz[0].col_x_start = 0;
			else if (cz[0].proc_x_start <= cz[k].proc_x_start)
				cz[k].col_x_start = cz[k].proc_x_start - cz[0].proc_x_start;
		}
	} else {
		for (k = 0; k <= ncol; k++) {
			struct res_col_size_cfg_s *p = &cc[k];
			const struct column_size_info_s *js = &j->col_info.col_size_info[k];
			int cs, ce, w, rw;

			w = cz[k].proc_width * m->des_rlt_w / in_w;
			if (!k) {
				w -= div_s(mg << 10, hstep);
				p->out_width = w - mod_s(w, a2);
				p->out_x_start = m->des_out_x;
			} else if (k == ncol) {
				w = m->des_out_w - cc[k - 1].out_width - cc[k - 1].out_x_start +
				    cc[0].out_x_start;
				p->out_x_start = cc[k - 1].out_width + cc[k - 1].out_x_start;
				p->out_width = w - mod_s(w, a2);
			} else {
				w -= div_s(mg << 11, hstep);
				p->out_x_start = cc[k - 1].out_x_start + cc[k - 1].out_width;
				p->out_width = w - mod_s(w, a2);
			}
			p->sca_width = align_up(div_s(cz[k].proc_width << 10, hstep), 8);
			cs = p->out_x_start;
			ce = cs + p->out_width;
			if (rlt_s < cs || (ce <= rlt_s && rlt_s <= cs)) {
				if (rlt_e < ce) {
					if (cs < rlt_e) {
						rw = rlt_e - cs;
						p->rlt_width = rw;
						p->rlt_x_start = 0;
					} else {
						rw = p->rlt_width;
					}
				} else {
					p->rlt_x_start = 0;
					p->rlt_width = p->out_width;
					rw = p->out_width;
				}
			} else if (rlt_s < ce) {
				p->rlt_x_start = rlt_s - cs;
				rw = ce < rlt_e ? p->out_width - p->rlt_x_start : m->des_rlt_w;
				p->rlt_width = rw;
			} else if (cs < rlt_e && rlt_e <= ce) {
				rw = rlt_e - cs;
				p->rlt_width = rw;
				p->rlt_x_start = 0;
			} else {
				rw = p->rlt_width;
			}
			if (!rw) {
				p->rlt_x_start = p->out_width;
				p->tc_crop_width = 4;
			} else {
				p->tc_crop_width = rw;
			}
			if (!k) {
				p->tc_crop_x_start = 0;
				cz[0].col_x_start = 0;
				continue;
			}
			{
				int old = cz[k].proc_x_start, tcx, t, x, xq, h2, h2q, al, dd, ph;

				tcx = div_s(mg << 10, hstep);
				if (tcx & 1)
					tcx++;
				p->tc_crop_x_start = tcx;
				if (old) {
					t = hstep * ((cs - cc[0].out_x_start) - tcx) + hstep / 2 - 0x200;
					x = div1k(t);
					if (x < 0) {
						x = 0;
						xq = 0;
					} else {
						if (c->glo_sz.src_width - 1 < x)
							x = j->glb_img_info.src_in_w - 1;
						xq = x << 10;
					}
					h2 = div1k(hstep / 2 - 0x200);
					if (h2 < 0) {
						h2 = 0;
						h2q = 0;
					} else {
						if (c->glo_sz.src_width - 1 < h2)
							h2 = j->glb_img_info.src_in_w - 1;
						h2q = h2 << 10;
					}
					al = c->glo_ctl.tmnr_refr_dec_en ? 32 : 8;
					if (x < old - cz[0].proc_x_start || old % al) {
						int xa = x - x % al;

						if (x % al)
							cz[k].proc_width = align_up(old - cz[0].proc_x_start -
										    xa + cz[k].proc_width, 8);
						cz[k].proc_x_start = cz[0].proc_x_start + xa;
						p->sca_width = align_up(div_s(cz[k].proc_width << 10, hstep), 8);
					} else {
						old = 0;
					}
					ph = (t - xq) - ((hstep / 2 - 0x200) - h2q);
					p->sca_hstep_oft = ph;
					dd = (x - h2) - cz[k].proc_x_start + cz[0].proc_x_start;
					if (dd < 1) {
						if (dd)
							p->sca_hstep_oft = ph + dd * 0x400;
					} else {
						col_crop_on(rc, k);
						p->sca_crop_x_start = dd;
						p->sca_crop_width = cz[k].proc_x_start + cz[k].proc_width - dd;
					}
					if (old) {
						int rx = js->refr_x_start - (old - cz[k].proc_x_start);
						int wx = js->refw_x_start - (old - cz[k].proc_x_start);
						int cw = cz[k].proc_width - mg;

						cz[k].refr_x_start = align_up(rx, al);
						cz[k].refw_x_start = align_up(wx, al);
						cz[k].refw_crop_width = cw - mod_s(cw, al);
					}
				}
				if (cz[0].proc_x_start <= cz[k].proc_x_start)
					cz[k].col_x_start = cz[k].proc_x_start - cz[0].proc_x_start;
			}
		}
	}
	/* a last column wider than 2048 output pixels is split once more */
	k = c->glo_ctl.col_num;
	if (k && cc[k].out_width > 0x800 && k < 7) {
		struct res_col_size_cfg_s *n = &cc[k + 1];

		cc[k].out_width = 0x800;
		c->glo_ctl.col_num = k + 1;
		cz[k + 1].proc_width = cz[k].proc_width;
		cz[k + 1].proc_x_start = cz[k].proc_x_start;
		n->sca_width = cc[k].sca_width;
		n->out_width = m->des_out_w - 0x800 - cc[k].out_x_start + cc[0].out_x_start;
		n->tc_crop_x_start = 0;
		n->rlt_width = 0;
		n->tc_crop_width = 4;
		n->out_x_start = cc[k].out_x_start + 0x800;
		n->rlt_x_start = n->out_width;
		if (cz[0].proc_x_start <= cz[k + 1].proc_x_start)
			cz[k + 1].col_x_start = cz[k + 1].proc_x_start - cz[0].proc_x_start;
	}
	return 0;
}

/* the pip (hole) part of each column */
static void vpe321_pip_columns(const struct vpe321_config_s *j, struct vpe321_cfg *c, int r)
{
	const struct res_dim_info_s *m = &j->out_img_info[r].res_dim_info;
	struct res_cfg_s *rc = &c->res[r];
	int ncol = c->glo_ctl.col_num, k;

	if (m->hole_w && m->hole_h) {
		int hs = m->hole_x + rc->res_col_size[0].out_x_start, he = hs + m->hole_w;

		for (k = 0; k <= ncol && k < 8; k++) {
			struct res_col_size_cfg_s *p = &rc->res_col_size[k];
			int cs = p->out_x_start, ce = cs + p->out_width;

			if (hs < cs || (ce <= hs && hs <= cs)) {
				if (he < ce) {
					if (cs < he) {
						p->pip_x_start = 0;
						p->pip_width = he - cs;
					}
				} else {
					p->pip_x_start = 0;
					p->pip_width = p->out_width;
				}
			} else if (hs < ce) {
				p->pip_x_start = hs - cs;
				p->pip_width = ce < he ? p->out_width - p->pip_x_start : m->hole_w;
			} else if (cs < he && he <= ce) {
				p->pip_x_start = 0;
				p->pip_width = he - cs;
			}
		}
		rc->res_size.pip_height = m->hole_h;
		rc->res_size.pip_y_start = m->hole_y;
	} else {
		for (k = 0; k <= ncol && k < 8; k++) {
			rc->res_col_size[k].pip_width = 0;
			rc->res_col_size[k].pip_x_start = 0;
		}
		rc->res_size.pip_height = 0;
		rc->res_size.pip_y_start = 0;
	}
}
