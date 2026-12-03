/* SPDX-License-Identifier: GPL-2.0 */
/* Deterministic VPE321 job generator, shared by the probe module and the host test. */
static u32 rs;
static u32 rnd(void)
{
	rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5;
	return rs;
}
static u32 rr(u32 lo, u32 hi) { return lo + rnd() % (hi - lo + 1); }
static u32 ra(u32 lo, u32 hi, u32 al) { return rr(lo / al, hi / al) * al; }

static void fill_rand(void *p, size_t len)
{
	u8 *b = p;
	while (len--)
		*b++ = rnd();
}

#define MEDIA 0x06600000u
static const int src_types[] = { 0, 1, 4, 5, 6, 7, 8, 12 };

static void gen(struct vpe321_config_s *c)
{
	struct glb_img_info_s *g = &c->glb_img_info;
	int r, d, feat = (kind & 2) && (rnd() & 1);
	u32 sw, sh;

	memset(c, 0, sizeof(*c));
	g->src_type = src_types[rnd() % ARRAY_SIZE(src_types)];
	g->rotation = (rnd() % 4) ? 0 : rr(1, 5);
	g->src_uv_swap = !(rnd() % 4);
	sw = (rnd() % 4) ? ra(64, 1920, 32) : ra(1920, 4096, 32);
	sh = ra(64, 1088, 16);
	if (kind & 8) {		/* wide pictures and outputs: columns */
		sw = ra(1536, 4096, 32);
		sh = ra(64, 2160, 16);
	}
	g->src_width = sw;
	g->src_height = sh;
	g->src_in_w = ra(64, sw, 16);
	g->src_in_h = ra(64, sh, 8);
	g->src_in_x = ra(0, sw - g->src_in_w, 16);
	g->src_in_y = ra(0, sh - g->src_in_h, 2);
	g->src_addr = MEDIA;
	for (r = 0; r < VPE321_MAX_IMG; r++) {
		struct out_img_info_s *o = &c->out_img_info[r];
		struct res_dim_info_s *dm = &o->res_dim_info;

		if (r && (rnd() % 3))
			continue;
		o->out_dup_num = (rnd() % 4) ? 1 : rr(1, 3);
		for (d = 0; d < o->out_dup_num; d++) {
			o->out_dup_info[d].des_type = (rnd() % 3) ? 0 : rr(0, 5);
			o->out_dup_info[d].out_addr = MEDIA + 0x800000 * (1 + r) + 0x200000 * d;
		}
		dm->des_width = (kind & 8) && (rnd() & 1) ? ra(1920, 3840, 32) : ra(64, 1920, 32);
		dm->des_height = ra(32, 1088, 16);
		dm->des_out_w = ra(64, dm->des_width, 32);
		dm->des_out_h = ra(32, dm->des_height, 16);
		dm->des_out_x = ra(0, dm->des_width - dm->des_out_w, 32);
		dm->des_out_y = ra(0, dm->des_height - dm->des_out_h, 16);
		if (rnd() % 3) {
			dm->des_rlt_w = dm->des_out_w;
			dm->des_rlt_h = dm->des_out_h;
		} else {
			dm->des_rlt_w = ra(32, dm->des_out_w, 16);
			dm->des_rlt_h = ra(16, dm->des_out_h, 8);
			dm->des_rlt_x = ra(0, dm->des_out_w - dm->des_rlt_w, 16);
			dm->des_rlt_y = ra(0, dm->des_out_h - dm->des_rlt_h, 8);
		}
		if (!(rnd() % 4) && dm->des_rlt_w >= 32) {
			int mb = 0;

			for (d = 0; d < o->out_dup_num; d++)
				mb |= o->out_dup_info[d].des_type == 1 || o->out_dup_info[d].des_type == 3;
			if (!mb || !(rnd() % 4)) {
				dm->hole_w = ra(32, dm->des_rlt_w, 32);
				dm->hole_h = ra(16, dm->des_rlt_h, 8);
				dm->hole_x = ra(0, dm->des_rlt_w - dm->hole_w, 32);
				dm->hole_y = ra(0, dm->des_rlt_h - dm->hole_h, 8);
			}
		}
		if (!(rnd() % 4)) {
			dm->sca_crop_w = ra(32, dm->des_out_w, 16);
			dm->sca_crop_h = ra(16, dm->des_out_h, 8);
			dm->sca_crop_x = ra(0, dm->des_out_w - dm->sca_crop_w, 16);
			dm->sca_crop_y = ra(0, dm->des_out_h - dm->sca_crop_h, 8);
		}
		if (!(rnd() % 3)) {
			o->res_sca_info.sca_iq_en = 1;
			o->res_sca_info.sca_y_luma_algo_en = rnd() & 3;
			o->res_sca_info.sca_x_luma_algo_en = rnd() & 3;
			o->res_sca_info.sca_y_chroma_algo_en = rnd() & 3;
			o->res_sca_info.sca_x_chroma_algo_en = rnd() & 3;
			o->res_sca_info.sca_map_sel = rnd() & 1;
			for (d = 0; d < 4; d++) {
				o->res_sca_info.sca_ceffH[d] = rnd() & 0x3FF;
				o->res_sca_info.sca_ceffV[d] = rnd() & 0x3FF;
			}
		}
		o->out_bg_sel = rnd() & 7;
		o->res_des_drt = !(rnd() % 4);
	}
	for (r = 0; r < 8; r++) {
		c->palette[r].pal_y = rnd() & 0xFF;
		c->palette[r].pal_cb = rnd() & 0xFF;
		c->palette[r].pal_cr = rnd() & 0xFF;
	}
	c->pipe_mode.mode = rnd() % 7;
	c->md_param.md_win_size = 16;
	c->tmnr_glb_param.param.ne_blk_sample_step = 1;
	if (!feat)
		return;
	c->func_mode = rnd() & 0xFF;
	if (kind & 4) {
		fill_rand(&c->tmnr_glb_param.param, sizeof(c->tmnr_glb_param.param));
		fill_rand(&c->mrnr_param, sizeof(c->mrnr_param));
		fill_rand(&c->sharpen_param, sizeof(c->sharpen_param));
		fill_rand(&c->edge_smooth_param, sizeof(c->edge_smooth_param));
		fill_rand(&c->md_param, sizeof(c->md_param));
		fill_rand(&c->mask_param, sizeof(c->mask_param));
	} else {
		struct tmnr_param_t *t = &c->tmnr_glb_param.param;

		t->luma_dn_en = rnd() & 1; t->chroma_dn_en = rnd() & 1;
		t->tmnr_fcs_en = rnd() & 1;
		t->nr_str_y_3d = rr(0, 32); t->nr_str_y_2d = rr(0, 32);
		t->nr_str_c_3d = rr(0, 32); t->nr_str_c_2d = rr(0, 32);
		t->blur_str_y = rr(0, 2);
		t->center_wzero_y_2d_en = rnd() & 1; t->center_wzero_y_3d_en = rnd() & 1;
		t->small_vibrat_supp_y_en = rnd() & 1;
		t->avoid_residue_th_y = rr(1, 4); t->avoid_residue_th_c = rr(1, 4);
		for (r = 0; r < 8; r++) {
			t->y_base[r] = rr(0, 16320); t->y_coefa[r] = rr(0, 48);
			t->y_coefb[r] = rr(0, 16320); t->y_std[r] = rr(0, 16320);
			t->cb_mean[r] = rr(0, 6375); t->cb_std[r] = rr(0, 6375);
			t->cr_mean[r] = rr(0, 6375); t->cr_std[r] = rr(0, 6375);
		}
		t->motion_level_th_y_k1 = rr(0, 16); t->motion_level_th_y_k2 = rr(17, 32);
		t->motion_level_th_c_k1 = rr(0, 16); t->motion_level_th_c_k2 = rr(17, 32);
		for (r = 0; r < 4; r++) {
			t->lut_y_3d_1_th[r] = rr(0, 127); t->lut_y_3d_2_th[r] = rr(0, 127);
			t->lut_y_2d_th[r] = rr(0, 127); t->lut_c_3d_th[r] = rr(0, 127);
			t->lut_c_2d_th[r] = rr(0, 127);
		}
		t->tmnr_fcs_str = rnd() & 15; t->tmnr_fcs_th = rnd();
		t->dithering_en = rnd() & 1; t->dithering_bit_y = rr(0, 7);
		t->dithering_bit_u = rr(0, 7); t->dithering_bit_v = rr(0, 7);
		t->err_compensate = rnd() & 1;
		t->ne_blk_sample_step = rr(1, 4);
		t->max_tmnr_info_xnum = rr(1, 64);
		t->max_blk_edgvar_y = rnd();
		t->refr_width = c->glb_img_info.src_in_w;
		t->refr_height = c->glb_img_info.src_in_h;
		t->refw_width = c->glb_img_info.src_in_w;
		t->refw_height = c->glb_img_info.src_in_h;
		t->tmnr_info_ynum = rr(1, 64); t->tmnr_info_yoft = rr(0, 16);
		t->display_motion_map_en = !(rnd() % 4);
		t->motion_map_channel = rnd() & 7;
		t->ref_as_src = !(rnd() % 4);
		t->status_ctrl = rnd() & 3;
		for (r = 0; r < 8; r++) {
			c->mrnr_param.t_y_edge_detection_l1[r] = rr(0, 1023);
			c->mrnr_param.t_y_edge_detection_l2[r] = rr(0, 1023);
			c->mrnr_param.t_y_edge_smoothing_l1[r] = rnd();
			c->mrnr_param.t_y_edge_smoothing_l2[r] = rnd();
		}
		c->mrnr_param.t_cb_edge_detection_l2_1 = rr(0, 1023);
		c->mrnr_param.t_cr_edge_detection_l2_1 = rr(0, 1023);
		c->mrnr_param.t_cb_edge_smoothing_1 = rnd();
		c->mrnr_param.t_cr_edge_smoothing_1 = rnd();
		c->mrnr_param.nr_strength_y[0] = rnd() & 15;
		c->mrnr_param.nr_strength_y[1] = rnd() & 15;
		c->mrnr_param.nr_strength_c_1 = rnd() & 15;
		fill_rand(&c->sharpen_param, sizeof(c->sharpen_param));
		c->sharpen_param.edge_weight_src_sel &= 1;
		c->sharpen_param.blend_inv_gamma &= 127;
		c->sharpen_param.sharpen_out_sel &= 1;
		fill_rand(&c->edge_smooth_param, sizeof(c->edge_smooth_param));
		c->edge_smooth_param.edge_smooth_out_sel &= 1;
		fill_rand(&c->md_param, sizeof(c->md_param));
		c->md_param.md_win_size = (rnd() & 1) ? 16 : 32;
		c->md_param.md_evt_duplicate = rr(1, 2);
		c->md_param.md_clr &= 1;
		fill_rand(&c->mask_param, sizeof(c->mask_param));
		c->mask_param.mask_en &= 1;
		c->mask_param.mask_bitmap_en &= 1;
	}
	c->tmnr_glb_param.dma.refr_addr = MEDIA + 0x5000000;
	c->tmnr_glb_param.dma.refw_addr = MEDIA + 0x5400000;
	c->tmnr_glb_param.dma.tmnr_info_addr = MEDIA + 0x5800000;
	c->tmnr_glb_param.dma.tmnr_motr_addr = MEDIA + 0x5900000;
	c->tmnr_glb_param.dma.tmnr_motw_addr = MEDIA + 0x5A00000;
	c->md_param.md_dma.md_evt_dp0_addr = MEDIA + 0x5B00000;
	c->md_param.md_dma.md_evt_dp1_addr = MEDIA + 0x5B40000;
	c->md_param.md_dma.md_star_addr = MEDIA + 0x5B80000;
	c->md_param.md_dma.md_staw_addr = MEDIA + 0x5C00000;
	c->md_param.md_dma.md_lv_addr = MEDIA + 0x5C80000;
	c->mask_param.mask_map_addr = MEDIA + 0x5D00000;
}

static void columns(struct vpe321_config_s *c,
		    int (*get)(u32, u32, struct col_info_get_s *))
{
	struct col_info_get_s *q = GEN_ZALLOC(sizeof(*q));
	struct glb_img_info_s *g = &c->glb_img_info;
	int r, d, ret;

	if (!q)
		return;
	q->src_width = g->src_width;
	q->src_height = g->src_height;
	q->src_in_width = g->src_in_w;
	q->src_in_height = g->src_in_h;
	q->src_in_x = g->src_in_x;
	q->src_in_y = g->src_in_y;
	for (r = 0; r < VPE321_MAX_IMG; r++) {
		struct out_img_info_s *o = &c->out_img_info[r];

		q->out_width[r] = o->res_dim_info.des_out_w;
		q->des_dup_num[r] = o->out_dup_num;
		for (d = 0; d < 3; d++)
			q->des_type[r][d] = o->out_dup_info[d].des_type;
	}
	q->md_win_size = c->md_param.md_win_size;
	q->rotation = g->rotation;
	q->src_type = g->src_type;
	q->ne_blk_sample_step = c->tmnr_glb_param.param.ne_blk_sample_step;
	ret = get(0, 0, q);
	c->col_info.col_num = q->col_num;
	memcpy(c->col_info.col_size_info, q->col_size_info, sizeof(q->col_size_info));
	GEN_PRINT("G ret=%d col=%u", ret, q->col_num);
	for (r = 0; r < 8 && r <= q->col_num && q->col_num != 99; r++) {
		struct column_size_info_s *s = &q->col_size_info[r];

		GEN_PRINT(" [%u %u %u %u %u %u %u %u %u %u %u %u %u]", s->proc_width,
			s->proc_x_start, s->refr_x_start, s->refw_x_start,
			s->refw_crop_x_start, s->refw_crop_width, s->tmnr_info_xnum,
			s->tmnr_info_xoft, s->md_win_x, s->md_win_x_num,
			s->md_win_x_start_num, s->vc_idx_mode, s->col_x_start);
	}
	GEN_PRINT("\n");
	GEN_FREE(q);
}

